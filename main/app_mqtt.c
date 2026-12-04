#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app.h"
#include "app_internal.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "energy_mqtt.h"
#include "ha_list.h"
#include "ha_mqtt.h"
#include "ha_session.h"
#include "ha_store.h"
#include "lang.h"
#include "netmgr.h"
#include "storage.h"
#include "sync_plan.h"
#include "timekeeping.h"
#include "ui_preset.h"

/* MQTT and Home Assistant on the app's side (spec §12, D32): the client's hooks, the sync's step, sync mode
 * `always`'s connection and its state, the mapped fields' values and the message, the key presses HA hears,
 * and what the status bar and Info say about them. It belongs to the app task, but for the hooks, which run
 * on the client's and the sync's tasks and hand over to it. */

static const char *TAG = "app_mqtt";

_Static_assert(HA_PASS_LEN >= SETTINGS_SECRET_LEN, "the broker's password fits the client's");

#define CHECK_MS 30000        /* sync mode `always`: how often the state is looked at (spec §12.9) */
#define RESUBSCRIBE_MS 300000 /* sync mode `always`: the retained values again, with the 5-min state */
#define ENERGY_LIVE_MS 60000  /* D40: in sync mode `always`, the house's reading at most once a minute */

_Static_assert((int)SETTINGS_EM_COUNT == (int)ENERGY_MQTT_COUNT, "energy.mqtt maps the reading's values");

static bool s_started;           /* the client's task runs */
static ha_conn_t s_conn;         /* the next session's: set on the app task as a sync starts */
static bool s_keeping;           /* sync mode `always` keeps the client */
static const sync_report_t *volatile s_so_far; /* D41: the running sync's report, during its MQTT step */

static void publish_state(int64_t now);
static void on_list(const char *payload, size_t len);
static int64_t s_command_ms; /* app_uptime_ms() of the last command applied */

int64_t app_mqtt_last_command_ms(void)
{
    return s_command_ms;
}
static bool s_energy_pending;    /* sync mode `always`: a value of the house's energy came since its last reading */
static int64_t s_energy_ms;      /* app_uptime_ms() of that reading; 0 for none */
static int64_t s_published_ms = -1;
static int64_t s_check_ms;
static int64_t s_resubscribe_ms;
static bool s_state_now;         /* a command changed the state: it goes out at once (spec §12.4) */
EXT_RAM_BSS_ATTR static char s_published[HA_STATE_MAX]; /* the last state that went out, its uptime left out */

/* The values and the message through deep sleep (spec §12.5): in RTC slow memory, which the solar state left for RTC
 * FAST (spec §6, M8); its own seal (ha_store_seal()). */
static RTC_DATA_ATTR ha_store_t s_store;
_Static_assert(sizeof(ha_store_t) <= 4096, "the MQTT values' RTC block is at most 4 KB");
EXT_RAM_BSS_ATTR static ha_fields_t s_fields; /* the page's and HA's merged, read once a boot when something needs them */
EXT_RAM_BSS_ATTR static ha_fields_t s_page;   /* the page's own (mqtt_fields.json) */
EXT_RAM_BSS_ATTR static ha_list_t s_ha;       /* HA's list and its places (D48, mqtt_fields_ha.json) */
static uint32_t s_ha_hash;                    /* of HA's list as it came; 0 for none */
static uint32_t s_from_ha;                    /* bit i: s_fields.field[i] is HA's */
static char s_ha_left[112];                   /* the HA fields the merge left out, for the page and the console */
static char s_ha_note[144];                   /* the last list from HA: why it was refused, or the places it left out */
static SemaphoreHandle_t s_list_lock;         /* s_list_in: the client's task writes, the app task reads */
EXT_RAM_BSS_ATTR static char s_list_in[8193];
static size_t s_list_len;
EXT_RAM_BSS_ATTR static char s_fields_json[HA_FIELDS_JSON_MAX];
static bool s_fields_loaded, s_fields_sent;

/* Values from the client's task wait here for the app task, so a burst of retained values draws once. */
typedef struct {
    char key[HA_KEY_LEN];
    ha_value_t v;
} staged_t;
static SemaphoreHandle_t s_stage_lock;
EXT_RAM_BSS_ATTR static staged_t s_staged[HA_FIELDS_MAX];
static int s_staged_count;
static bool s_drain_posted;

static const char *bat_state_name(uint8_t state)
{
    static const char *const k_names[] = { "unknown", "discharging", "charging", "full" };
    return state < sizeof(k_names) / sizeof(k_names[0]) ? k_names[state] : "unknown";
}

static void device_id(char *out, size_t size)
{
    uint8_t mac[6] = { 0 };
    esp_read_mac(mac, ESP_MAC_WIFI_STA); /* spec §5.5 */
    snprintf(out, size, "reflbo-%02x%02x", mac[4], mac[5]);
}

bool app_mqtt_on(void)
{
    const settings_t *s = app_settings();
    return s->mqtt_enabled && s->mqtt_host[0] != '\0';
}

/* The connection's settings, with the password from NVS `secrets` (spec §12.1, §14.2): NVS is up, as Wi-Fi is. */
static void make_conn(ha_conn_t *c)
{
    const settings_t *s = app_settings();
    memset(c, 0, sizeof(*c));
    device_id(c->id, sizeof(c->id));
    snprintf(c->host, sizeof(c->host), "%s", s->mqtt_host);
    c->port = s->mqtt_port;
    snprintf(c->user, sizeof(c->user), "%s", s->mqtt_user);
    c->discovery = s->mqtt_discovery;
    app_secret_get(SETTINGS_SECRET_MQTT_PASS, c->password, sizeof(c->password));
}

/* What HA's sensors expire by (spec §12.3): the sync's interval, or in sync mode `always` 10 min and the
 * longest span Wi-Fi is off, quiet hours or a night of the schedule. */
static uint32_t expected_s(void)
{
    const settings_t *s = app_settings();
    sync_schedule_t q = { .quiet = s->quiet, .quiet_from = s->quiet_from, .quiet_to = s->quiet_to };
    uint32_t quiet = sync_quiet_span_s(&q), night = ui_schedule_longest_night_s(&app_presets()->schedule);
    return ha_expected_s(s->sync_mode == SETTINGS_SYNC_ALWAYS, app_sync_expected_s(), quiet > night ? quiet : night);
}

static bool parse_fields(const char *text, void *ctx)
{
    char err[96];
    if (!ha_fields_from_json(text, ctx, err, sizeof(err))) {
        ESP_LOGW(TAG, "%s: %s", STORAGE_MQTT_FIELDS_PATH, err);
        return false;
    }
    return true;
}

static bool parse_ha_list(const char *text, void *ctx)
{
    char err[96];
    if (!ha_list_from_json(text, ctx, err, sizeof(err))) {
        ESP_LOGW(TAG, "%s: %s", STORAGE_MQTT_FIELDS_HA_PATH, err);
        return false;
    }
    s_ha_hash = ha_list_hash(text, strlen(text)); /* the file is the list as it came */
    return true;
}

/* The page's fields, then HA's (D48): into s_fields, which the store and the client follow. */
static void merge_fields(void)
{
    char why[64];
    int dropped = ha_fields_merge(&s_page, &s_ha.fields, &s_fields, &s_from_ha, why, sizeof(why));
    s_ha_left[0] = '\0';
    if (dropped > 0) {
        snprintf(s_ha_left, sizeof(s_ha_left), "%d of its fields left out (%s)", dropped, why);
        ESP_LOGW(TAG, "%d of HA's fields left out (%s)", dropped, why);
    }
}

/* The mappings in /fs/cfg/mqtt_fields.json and HA's in mqtt_fields_ha.json (spec §12.5, §12.12), once a boot; none
 * for a file missing or invalid. */
static void load_fields(void)
{
    if (s_fields_loaded) {
        return;
    }
    s_fields_loaded = true;
    bool from_backup = false;
    esp_err_t err = storage_init(); /* not mounted yet after a routine deep-sleep wake */
    if (err == ESP_OK) {
        err = storage_load(STORAGE_MQTT_FIELDS_PATH, s_fields_json, sizeof(s_fields_json), parse_fields, &s_page,
                           &from_backup);
    }
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "%d MQTT fields%s", s_page.count, from_backup ? ", from the backup" : "");
    } else {
        memset(&s_page, 0, sizeof(s_page)); /* a failed parse may have left it half-written */
        if (err != ESP_ERR_NOT_FOUND) {
            ESP_LOGW(TAG, "MQTT fields: %s; none", esp_err_to_name(err));
        }
    }
    err = storage_ready() ? storage_load(STORAGE_MQTT_FIELDS_HA_PATH, s_fields_json, sizeof(s_fields_json),
                                         parse_ha_list, &s_ha, &from_backup)
                          : ESP_ERR_INVALID_STATE;
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "%d fields from Home Assistant", s_ha.fields.count);
    } else {
        memset(&s_ha, 0, sizeof(s_ha));
        s_ha_hash = 0;
    }
    merge_fields();
}

void app_mqtt_boot(bool warm)
{
    if (warm && ha_store_valid(&s_store)) {
        return; /* a routine wake reads no file: the mappings load when a sync or the console needs them */
    }
    if (warm) {
        ESP_LOGW(TAG, "the MQTT values' RTC block is invalid; starting it again");
    }
    ha_store_init(&s_store);
    load_fields();
    ha_store_rebuild(&s_store, &s_fields);
}

void app_mqtt_seal(void)
{
    ha_store_seal(&s_store);
}

void app_mqtt_clock_moved(int64_t delta_s)
{
    ha_store_shift_time(&s_store, delta_s); /* values that came before a sync set the clock keep their age */
}

const ha_store_t *app_mqtt_store(void)
{
    uint32_t expected = expected_s(); /* spec §12.5: twice the expected interval; never stale in manual mode */
    ha_store_set_default_ttl(&s_store, expected <= UINT32_MAX / 2 ? expected * 2 : UINT32_MAX);
    return &s_store;
}

/* The state (spec §12.2) as it is now; the strings point into the app's state. */
/* The sync's status (D41, spec §12.2): the running sync's steps before this one, or the last sync's. Its times only
 * on a clock that is right. */
static void state_sync_status(const app_ui_state_t *st, ha_state_t *out)
{
    const sync_report_t *so_far = s_so_far;
    const uint8_t *result = so_far != NULL ? so_far->result : st->sync.last_result;
    const char (*detail)[SYNC_DETAIL_LEN] = so_far != NULL ? so_far->detail : st->sync.last_detail;
    static char error[HA_SYNC_ERROR_LEN];
    const char *names[SYNC_STEP_MQTT], *details[SYNC_STEP_MQTT];
    bool failed[SYNC_STEP_MQTT];
    for (int i = 0; i < SYNC_STEP_MQTT; i++) {
        names[i] = sync_step_name((sync_step_t)i);
        details[i] = detail[i];
        failed[i] = (so_far != NULL || st->sync.last_at != 0) && result[i] == SYNC_STEP_FAILED;
    }
    out->sync_problem = ha_sync_error(names, details, failed, SYNC_STEP_MQTT, error, sizeof(error));
    out->sync_error = error;
    if (!timekeeping_valid()) {
        return;
    }
    out->last_sync = (uint32_t)app_sync_started_at();
    out->last_ok_sync = (uint32_t)(so_far != NULL && !sync_report_failed(so_far->result) ? app_sync_started_at()
                                                                                          : app_sync_ok_at());
    out->next_sync = (uint32_t)app_sync_next_at();
}

static void build_state(ha_state_t *out)
{
    const app_ui_state_t *st = app_state();
    *out = (ha_state_t){ .charging = "unknown", .fw = esp_app_get_description()->version,
                         .uptime_s = (uint32_t)(app_uptime_ms() / 1000) };
    ds_entry_t e;
    if (ds_get(app_ds(), DS_ENV_TEMP, &e) && e.updated != 0) {
        out->has_temp = true;
        out->temp_c100 = e.value;
    }
    if (ds_get(app_ds(), DS_ENV_HUM, &e) && e.updated != 0) {
        out->has_hum = true;
        out->hum_pct100 = e.value;
    }
    if (ds_get(app_ds(), DS_BAT_LEVEL, &e) && e.updated != 0) {
        out->has_battery = true;
        out->bat_pct = e.value;
        out->bat_mv = e.mv;
        out->charging = bat_state_name(e.bat_state);
    }
    if (app_net_ready()) {
        netmgr_status_t ns;
        netmgr_status(&ns);
        if (ns.state == NETMGR_STATION) {
            out->has_rssi = true;
            out->rssi = ns.rssi;
        }
    }
    const ui_presets_t *presets = app_presets();
    const ui_preset_t *p = &presets->presets[presets->active];
    out->preset_id = p->id;
    out->preset_name = p->name;
    static const char *in_cycle[UI_PRESET_MAX]; /* D47: the settings HA changes */
    out->cycle_count = 0;
    for (int i = 0; i < presets->count; i++) {
        if (presets->presets[i].in_cycle) {
            in_cycle[out->cycle_count++] = presets->presets[i].id;
        }
    }
    const settings_t *set = app_settings();
    out->has_settings = true;
    out->cycle = presets->cycle_enabled;
    out->cycle_s = presets->cycle_interval_s;
    out->cycle_presets = in_cycle;
    out->sync_mode = ha_sync_modes[set->sync_mode < HA_SYNC_MODES ? set->sync_mode : 0];
    out->sync_interval_min = set->sync_interval_min;
    out->quiet = set->quiet;
    out->schedule = presets->schedule.enabled;
    out->display_min = set->display_every_min;
    state_sync_status(st, out);
}

/* On the app task, for the client's task (ha_hooks_t.payloads): the state and every discovery config. */
static void fill_payloads(void *arg)
{
    ha_payloads_t *out = arg;
    ha_state_t state;
    build_state(&state);
    if (ha_state_json(&state, out->state, sizeof(out->state)) == 0) { /* cut short, HA would read none of it */
        ESP_LOGE(TAG, "the state doesn't fit: left out");
        out->state[0] = '\0';
    }
    const ui_presets_t *p = app_presets();
    const char *names[UI_PRESET_MAX], *ids[UI_PRESET_MAX];
    for (int i = 0; i < p->count; i++) {
        names[i] = p->presets[i].name;
        ids[i] = p->presets[i].id; /* D47: each preset's switch */
    }
    char id[16], broker[SETTINGS_HOST_LEN + 8];
    device_id(id, sizeof(id));
    snprintf(broker, sizeof(broker), "%s:%u", app_settings()->mqtt_host, app_settings()->mqtt_port);
    ha_disc_t d = { .id = id, .prefix = app_settings()->mqtt_prefix, .fw = esp_app_get_description()->version,
                    .expire_after_s = ha_expire_after_s(expected_s()), .presets = names, .preset_ids = ids,
                    .preset_count = p->count, .broker = broker };
    out->count = ha_disc_count(&d);
    for (int i = 0; i < out->count; i++) {
        if (!ha_disc_message(&d, i, out->topic[i], sizeof(out->topic[i]), out->payload[i], sizeof(out->payload[i]))) {
            ESP_LOGE(TAG, "discovery config %d doesn't fit: left out", i);
            out->topic[i][0] = '\0';
        }
    }
    out->disc_hash = ha_disc_hash(&d);
}

static bool on_payloads(ha_payloads_t *out)
{
    return app_execute(fill_payloads, out) == ESP_OK;
}

typedef struct {
    ha_cmd_t cmd;
    char preset[HA_PRESET_ID_LEN]; /* cmd/in_cycle/<id>'s (D47) */
    bool press;                /* the payload is a button's PRESS */
    bool fits;                 /* the whole payload is in `text` */
    char text[HA_MESSAGE_LEN]; /* a preset's id or name, or the message */
} command_t;

/* spec §12.4: on the app task, in the order the commands came. */
_Static_assert(SETTINGS_SYNC_TIMES == 0 && SETTINGS_SYNC_INTERVAL == 1 && SETTINGS_SYNC_ALWAYS == 2 &&
                   SETTINGS_SYNC_MANUAL == 3 && HA_SYNC_MODES == 4,
               "ha_sync_modes names sync.mode's values in their order");
_Static_assert(HA_PRESETS_MAX == UI_PRESET_MAX && HA_PRESET_ID_LEN == UI_PRESET_ID_LEN, "HA sees every preset");

/* D47 (spec §12.4): a setting from HA, through the page's own path; true if it changed. Each payload that doesn't read
 * is logged and ignored. */
static bool patch(const char *json)
{
    char err[112];
    esp_err_t e = app_ui_patch_settings(json, err, sizeof(err)); /* checks, saves, a PC session's end (D45) */
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "%s: %s", json, err);
    }
    return e == ESP_OK;
}

static bool apply_presets(const ui_presets_t *next)
{
    EXT_RAM_BSS_ATTR static ui_presets_t now;
    now = *app_presets();
    if (memcmp(&now, next, sizeof(now)) == 0) {
        return false; /* the same: no write */
    }
    app_ui_replace_presets(next);
    return true;
}

static bool apply_setting(const command_t *c)
{
    const settings_t *set = app_settings();
    EXT_RAM_BSS_ATTR static ui_presets_t next;
    next = *app_presets();
    bool on = false;
    int n = 0;
    char json[96];
    const char *text = c->text;
    size_t len = strlen(text);
    switch (c->cmd) {
    case HA_CMD_CYCLE:
    case HA_CMD_QUIET:
    case HA_CMD_SCHEDULE:
    case HA_CMD_IN_CYCLE:
        if (!ha_cmd_switch(text, len, &on)) {
            ESP_LOGW(TAG, "command %d: \"%s\" isn't ON or OFF; ignored", c->cmd, text);
            return false;
        }
        break;
    case HA_CMD_CYCLE_S:
    case HA_CMD_SYNC_INTERVAL:
    case HA_CMD_DISPLAY_MIN: {
        static const int k_min[] = { HA_CYCLE_MIN_S, HA_SYNC_INTERVAL_MIN, HA_DISPLAY_MIN };
        static const int k_max[] = { HA_CYCLE_MAX_S, HA_SYNC_INTERVAL_MAX, HA_DISPLAY_MAX };
        int k = c->cmd == HA_CMD_CYCLE_S ? 0 : c->cmd == HA_CMD_SYNC_INTERVAL ? 1 : 2;
        if (!ha_cmd_number(text, len, k_min[k], k_max[k], &n)) {
            ESP_LOGW(TAG, "command %d: \"%s\" isn't a number; ignored", c->cmd, text);
            return false;
        }
        break;
    }
    case HA_CMD_SYNC_MODE:
        n = ha_cmd_option(text, len, ha_sync_modes, HA_SYNC_MODES);
        if (n < 0) {
            ESP_LOGW(TAG, "cmd/sync_mode: no option \"%s\"; ignored", text);
            return false;
        }
        break;
    default:
        return false;
    }
    ESP_LOGI(TAG, "command %d%s%s: %s", c->cmd, c->preset[0] ? " for " : "", c->preset, text);
    switch (c->cmd) {
    case HA_CMD_CYCLE:
        if (next.cycle_enabled == on) {
            return false;
        }
        app_ui_set_cycle(on); /* as the menu's Auto-cycle: saved, the interval from now */
        return true;
    case HA_CMD_CYCLE_S:
        next.cycle_interval_s = (uint16_t)n;
        return apply_presets(&next);
    case HA_CMD_SCHEDULE:
        next.schedule.enabled = on;
        return apply_presets(&next);
    case HA_CMD_IN_CYCLE: {
        int i = ui_presets_find(&next, c->preset);
        if (i < 0) {
            ESP_LOGW(TAG, "cmd/in_cycle: no preset \"%s\"; ignored", c->preset);
            return false;
        }
        next.presets[i].in_cycle = on;
        return apply_presets(&next);
    }
    case HA_CMD_SYNC_MODE:
        if (set->sync_mode == n) {
            return false;
        }
        snprintf(json, sizeof(json), "{\"sync\":{\"mode\":\"%s\"}}", ha_sync_modes[n]);
        return patch(json);
    case HA_CMD_SYNC_INTERVAL:
        if (set->sync_interval_min == n) {
            return false;
        }
        snprintf(json, sizeof(json), "{\"sync\":{\"interval_min\":%d}}", n);
        return patch(json);
    case HA_CMD_QUIET:
        if (set->quiet == on) {
            return false;
        }
        snprintf(json, sizeof(json), "{\"sync\":{\"quiet\":{\"enabled\":%s}}}", on ? "true" : "false");
        return patch(json);
    case HA_CMD_DISPLAY_MIN:
        if (set->display_every_min == n) {
            return false;
        }
        snprintf(json, sizeof(json), "{\"display\":{\"update_min\":%d}}", n);
        return patch(json);
    default:
        return false;
    }
}

static void apply_command(void *arg)
{
    command_t *c = arg;
    s_command_ms = app_uptime_ms(); /* Wi-Fi a change takes away waits for the new state (app_sync_wifi_check()) */
    const ui_presets_t *p = app_presets();
    bool always = app_settings()->sync_mode == SETTINGS_SYNC_ALWAYS;
    if ((c->cmd == HA_CMD_NEXT || c->cmd == HA_CMD_SYNC) && !c->press) {
        ESP_LOGW(TAG, "command %d: \"%s\" isn't PRESS; ignored", c->cmd, c->text);
    } else if (c->cmd == HA_CMD_PRESET) {
        int i = c->fits ? ui_presets_lookup(p, c->text) : -1;
        if (i < 0) {
            ESP_LOGW(TAG, "cmd/preset: no preset \"%s\"; ignored", c->text);
        } else {
            ESP_LOGI(TAG, "cmd/preset: %s", p->presets[i].id);
            app_ui_select(i, true); /* saved like a manual switch */
            s_state_now = true;
        }
    } else if (c->cmd == HA_CMD_NEXT) {
        app_ui_select(ui_presets_next(p, always), true); /* as KEY short (D32) */
        ESP_LOGI(TAG, "cmd/next: %s", p->presets[p->active].id);
        s_state_now = true;
    } else if (c->cmd == HA_CMD_SYNC) {
        if (app_sync_active()) { /* one that waited while the board slept comes in a sync (D32) */
            ESP_LOGI(TAG, "cmd/sync: a sync runs; ignored");
        } else if (!always) {
            ESP_LOGI(TAG, "cmd/sync: only in sync mode always; ignored");
        } else {
            esp_err_t err = app_sync_now();
            ESP_LOGI(TAG, "cmd/sync: %s", err == ESP_OK ? "a sync starts" : esp_err_to_name(err));
        }
    } else if (c->cmd == HA_CMD_MESSAGE) {
        ha_store_set_message(&s_store, c->text, time(NULL));
        ESP_LOGI(TAG, "cmd/message: %s", c->text[0] != '\0' ? c->text : "cleared");
        app_ui_render();
    } else if (apply_setting(c)) {
        s_state_now = true;
    }
    if (s_state_now && s_keeping) {
        /* sync mode `always`: at once, before a change that leaves it (the mode, quiet hours) drops the client at the
         * next tick, whose REQ_DROP the client then takes after this publish (D47 review); a sync's session
         * publishes it at its end */
        ha_mqtt_status_t hs;
        ha_mqtt_status(&hs);
        if (hs.connected) {
            publish_state(app_uptime_ms());
        } else {
            s_check_ms = 0;
        }
    }
    free(c);
}

static void on_command(ha_cmd_t cmd, const char *preset, const char *payload, size_t len)
{
    command_t *c = calloc(1, sizeof(*c));
    if (c == NULL) {
        ESP_LOGW(TAG, "no memory: command %d dropped", cmd);
        return;
    }
    c->cmd = cmd;
    snprintf(c->preset, sizeof(c->preset), "%s", preset);
    c->press = ha_cmd_press(payload, len);
    if (cmd == HA_CMD_MESSAGE) {
        ha_message_text(payload, len, c->text, sizeof(c->text)); /* cut at a character (spec §12.7) */
        c->fits = true;
    } else {
        c->fits = len < sizeof(c->text);
        snprintf(c->text, sizeof(c->text), "%.*s", (int)(c->fits ? len : sizeof(c->text) - 1), payload);
    }
    if (app_post(apply_command, c) != ESP_OK) {
        ESP_LOGW(TAG, "the app is busy: command %d dropped", cmd);
        free(c);
    }
}

/* The house's reading from the mapped values (D40, spec §12.11), on the app task, which owns the store. */
static bool energy_reading(energy_reading_t *out, char *detail, size_t size)
{
    const settings_t *s = app_settings();
    energy_mqtt_value_t v[ENERGY_MQTT_COUNT];
    time_t now = time(NULL);
    for (int i = 0; i < ENERGY_MQTT_COUNT; i++) {
        v[i] = (energy_mqtt_value_t){ .unit = "" };
        v[i].fresh = ha_store_number(&s_store, s->energy_mqtt[i], now, &v[i].value, &v[i].unit, &v[i].at);
    }
    energy_mqtt_signs_t signs = { .grid_export = s->energy_grid_export, .bat_discharge = s->energy_bat_discharge,
                                  .lifetime = s->energy_lifetime };
    return energy_mqtt_reading(v, &signs, out, detail, size);
}

typedef struct {
    energy_reading_t *out;
    char *detail;
    size_t size;
    bool ok;
} energy_call_t;

static void energy_on_app(void *arg)
{
    energy_call_t *c = arg;
    c->ok = energy_reading(c->out, c->detail, c->size);
}

bool app_mqtt_energy(energy_reading_t *out, char *detail, size_t size) /* on the sync's task */
{
    energy_call_t c = { .out = out, .detail = detail, .size = size };
    return app_execute(energy_on_app, &c) == ESP_OK && c.ok;
}

/* One of the house's values among `batch` (D40): the energy's source is MQTT, and a key it names came. */
static bool energy_value(const staged_t *batch, int n)
{
    const settings_t *s = app_settings();
    for (int i = 0; s->energy_source == SETTINGS_ENERGY_MQTT && i < n; i++) {
        for (int k = 0; k < SETTINGS_EM_COUNT; k++) {
            if (s->energy_mqtt[k][0] != '\0' && strcmp(s->energy_mqtt[k], batch[i].key) == 0) {
                return true;
            }
        }
    }
    return false;
}

/* On the app task: the values that came since the last time, then one render if any shows differently. */
static void drain_values(void *arg)
{
    (void)arg;
    EXT_RAM_BSS_ATTR static staged_t batch[HA_FIELDS_MAX];
    xSemaphoreTake(s_stage_lock, portMAX_DELAY);
    int n = s_staged_count;
    memcpy(batch, s_staged, (size_t)n * sizeof(batch[0]));
    s_staged_count = 0;
    s_drain_posted = false;
    xSemaphoreGive(s_stage_lock);
    time_t now = time(NULL);
    bool changed = false;
    for (int i = 0; i < n; i++) {
        changed |= ha_store_set(&s_store, ha_store_find(&s_store, batch[i].key), &batch[i].v, now);
    }
    if (n > 0) {
        app_pc_feed_mqtt(); /* a chart's point each time a value comes, the same one too (D44) */
    }
    s_energy_pending |= s_keeping && energy_value(batch, n); /* app_mqtt_tick() reads it (spec §12.11) */
    if (changed) {
        app_ui_render();
    }
}

/* Values staged with no drain on its way, its post having failed (a busy app queue): the caller takes them, as no
 * value may come to try again before the session ends (M8 review). */
static bool staged_waiting(void)
{
    if (s_stage_lock == NULL) {
        return false; /* the client never started: nothing staged */
    }
    xSemaphoreTake(s_stage_lock, portMAX_DELAY);
    bool waiting = s_staged_count > 0 && !s_drain_posted;
    xSemaphoreGive(s_stage_lock);
    return waiting;
}

static void on_value(const char *key, const ha_value_t *v)
{
    xSemaphoreTake(s_stage_lock, portMAX_DELAY);
    int i = 0;
    while (i < s_staged_count && strcmp(s_staged[i].key, key) != 0) {
        i++;
    }
    if (i == s_staged_count && i < HA_FIELDS_MAX) {
        snprintf(s_staged[i].key, sizeof(s_staged[i].key), "%s", key);
        s_staged_count++;
    }
    if (i < HA_FIELDS_MAX) {
        s_staged[i].v = *v; /* the latest one wins */
    }
    bool post = !s_drain_posted;
    s_drain_posted = true;
    xSemaphoreGive(s_stage_lock);
    if (post && app_post(drain_values, NULL) != ESP_OK) {
        xSemaphoreTake(s_stage_lock, portMAX_DELAY);
        s_drain_posted = false; /* the next value tries again */
        xSemaphoreGive(s_stage_lock);
        ESP_LOGW(TAG, "the app is busy: the values wait");
    }
}

static void status_changed(void *arg)
{
    (void)arg;
    app_ui_render(); /* the status bar's mark (spec §5.2) */
}

static void on_status(void)
{
    app_post(status_changed, NULL);
}

/* The client's task, once, and the mappings it subscribes to, once a boot. */
static void start(void)
{
    if (!s_started) {
        static const ha_hooks_t k_hooks = { .command = on_command, .value = on_value, .list = on_list,
                                            .status = on_status, .payloads = on_payloads };
        s_stage_lock = s_stage_lock != NULL ? s_stage_lock : xSemaphoreCreateMutex();
        s_list_lock = s_list_lock != NULL ? s_list_lock : xSemaphoreCreateMutex();
        esp_err_t err = s_stage_lock != NULL && s_list_lock != NULL ? ha_mqtt_init(&k_hooks) : ESP_ERR_NO_MEM;
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "the client didn't start: %s", esp_err_to_name(err));
            return;
        }
        s_started = true;
    }
    if (!s_fields_sent) {
        load_fields();
        ha_mqtt_set_fields(&s_fields);
        s_fields_sent = true;
    }
}

void app_mqtt_prepare(void)
{
    start();
    make_conn(&s_conn);
}

/* On the sync's task. The report so far is the state's sync status (D41): the app task reads it when the client asks
 * for the payloads, while this task waits in the session and the steps before it are done. */
esp_err_t app_mqtt_sync_step(const sync_report_t *so_far, int budget_ms, char *detail, size_t size)
{
    if (!s_started) {
        snprintf(detail, size, "no client");
        return ESP_FAIL;
    }
    s_so_far = so_far;
    esp_err_t err = ha_mqtt_session(&s_conn, budget_ms, detail, size);
    s_so_far = NULL;
    if (staged_waiting()) {
        app_execute(drain_values, NULL); /* before the board sleeps with them */
    }
    return err;
}

/* Sync mode `always`: the state when it is due, or at once after a command (s_state_now), on the kept client. */
static void publish_state(int64_t now)
{
    ha_state_t state;
    build_state(&state);
    EXT_RAM_BSS_ATTR static char json[HA_STATE_MAX], same[HA_STATE_MAX];
    ha_state_t still = state;
    still.uptime_s = 0;
    still.has_rssi = false; /* the signal jitters: it goes out with the 5-min state, not as a change */
    ha_state_json(&still, same, sizeof(same));
    bool changed = strcmp(same, s_published) != 0;
    if (s_state_now || ha_state_due(changed, s_published_ms < 0 ? -1 : (now - s_published_ms) / 1000)) {
        if (ha_state_json(&state, json, sizeof(json)) > 0) {
            ha_mqtt_publish_state(json);
        } else {
            ESP_LOGE(TAG, "the state doesn't fit: left out");
        }
        memcpy(s_published, same, sizeof(s_published));
        s_published_ms = now;
        s_state_now = false;
    }
}

/* Sync mode `always` (spec §12.9): connected while it keeps Wi-Fi on the network; the state on a change, at
 * most every 30 s, at once after a command, and every 5 min, with the retained values again. */
void app_mqtt_tick(void)
{
    if (staged_waiting()) {
        drain_values(NULL); /* sync mode `always`: a value whose drain couldn't be posted */
    }
    bool want = app_mqtt_on() && app_sync_lan_ui();
    if (want && !s_keeping) {
        start();
        if (!s_started) {
            return; /* no memory for the client: the next tick tries again */
        }
        ha_conn_t c;
        make_conn(&c);
        ha_mqtt_keep(&c);
        s_keeping = true;
        s_published_ms = -1;
        s_state_now = false;
        s_resubscribe_ms = app_uptime_ms() + RESUBSCRIBE_MS; /* connecting subscribes */
        ESP_LOGI(TAG, "sync mode always: connecting to %s", c.host);
    } else if (!want && s_keeping) {
        ha_mqtt_drop();
        s_keeping = false;
        ESP_LOGI(TAG, "sync mode always: disconnected");
    }
    int64_t now = app_uptime_ms();
    if (s_energy_pending && (s_energy_ms == 0 || now - s_energy_ms >= ENERGY_LIVE_MS)) { /* D40 */
        s_energy_pending = false;
        s_energy_ms = now;
        energy_reading_t r;
        char why[SYNC_DETAIL_LEN];
        bool ok = energy_reading(&r, why, sizeof(why));
        app_solar_reading_done(ok ? &r : NULL, ok ? NULL : why); /* also the chart's measured bars */
        app_ui_render();
    }
    if (!s_keeping || now < s_check_ms) {
        return;
    }
    s_check_ms = now + CHECK_MS;
    ha_mqtt_status_t hs;
    ha_mqtt_status(&hs);
    if (!hs.connected) {
        return;
    }
    if (now >= s_resubscribe_ms) {
        ha_mqtt_resubscribe(); /* a value that doesn't change stays fresh */
        s_resubscribe_ms = now + RESUBSCRIBE_MS;
    }
    publish_state(now);
}

int64_t app_mqtt_deadline_ms(void)
{
    int64_t energy = s_energy_pending ? s_energy_ms + ENERGY_LIVE_MS : 0;
    int64_t check = s_keeping ? s_check_ms : 0;
    return energy != 0 && (check == 0 || energy < check) ? energy : check;
}

void app_mqtt_settings_changed(const settings_t *before)
{
    const settings_t *s = app_settings();
    if (before->mqtt_discovery && !s->mqtt_discovery) {
        ha_mqtt_forget_discovery(); /* on again, it goes out again (spec §12.3) */
    }
    bool moved = before->mqtt_enabled != s->mqtt_enabled || strcmp(before->mqtt_host, s->mqtt_host) != 0 ||
                 before->mqtt_port != s->mqtt_port || strcmp(before->mqtt_user, s->mqtt_user) != 0 ||
                 before->mqtt_discovery != s->mqtt_discovery || strcmp(before->mqtt_prefix, s->mqtt_prefix) != 0;
    if (moved && s_keeping) {
        ha_mqtt_drop(); /* the next tick connects with the new settings */
        s_keeping = false;
    }
}

void app_mqtt_password_changed(void)
{
    if (s_keeping) {
        ha_mqtt_drop();
        s_keeping = false;
    }
}

/* spec §12.8: while connected, a dashboard gesture goes to HA too; at other times nothing is sent. */
void app_mqtt_key(board_button_t button, gesture_t gesture)
{
    if (!s_started || gesture < GESTURE_SHORT || gesture > GESTURE_LONG) {
        return;
    }
    ha_press_t press = gesture == GESTURE_SHORT ? HA_PRESS_SHORT : gesture == GESTURE_DOUBLE ? HA_PRESS_DOUBLE
                                                                                          : HA_PRESS_LONG;
    ha_mqtt_publish_action(ha_action_payload(button == BOARD_BUTTON_BOOT, press));
}

bool app_mqtt_banner(void)
{
    return ha_store_banner(&s_store, time(NULL));
}

void app_mqtt_dismiss(void)
{
    ha_store_dismiss(&s_store);
    ESP_LOGI(TAG, "KEY short: the message's banner dismissed");
}

void app_mqtt_set_message(const char *text)
{
    char clean[HA_MESSAGE_LEN];
    ha_message_text(text, strlen(text), clean, sizeof(clean));
    ha_store_set_message(&s_store, clean, time(NULL));
}

/* As a payload would bring it at the mapping's path (spec §15): the console's `field set mqtt.<key>`. */
bool app_mqtt_set_value(const char *key, const char *text, char *err, size_t size)
{
    load_fields();
    int m = ha_fields_find(&s_fields, key), i = ha_store_find(&s_store, key);
    if (m < 0 || i < 0) {
        snprintf(err, size, "no MQTT field \"%s\" (see `mqtt status`)", key);
        return false;
    }
    ha_field_t f = s_fields.field[m];
    f.json_path[0] = '\0';
    ha_value_t v;
    if (!ha_value_parse(&f, text, strlen(text), &v)) {
        snprintf(err, size, "mqtt.%s takes a %s", key, ha_kind_name(f.kind));
        return false;
    }
    ha_store_set(&s_store, i, &v, time(NULL));
    app_pc_feed_mqtt(); /* a chart's point, as a payload brings one (D44) */
    return true;
}

bool app_mqtt_clear_value(const char *key)
{
    return ha_store_clear(&s_store, ha_store_find(&s_store, key));
}

void app_mqtt_status(app_mqtt_status_t *out)
{
    memset(out, 0, sizeof(*out));
    out->on = app_mqtt_on();
    out->keeping = s_keeping;
    out->password_set = app_secret_set(SETTINGS_SECRET_MQTT_PASS);
    ha_mqtt_status(&out->client);
}

size_t app_mqtt_fields_json(char *out, size_t size)
{
    load_fields();
    return ha_fields_to_json(&s_page, out, size); /* the page's own: HA's come apart (app_mqtt_ha_json()) */
}

/* What HA's list left out, or why the last one was refused: "" when nothing. */
static const char *ha_note(void)
{
    static char note[sizeof(s_ha_left) + sizeof(s_ha_note) + 2];
    snprintf(note, sizeof(note), "%s%s%s", s_ha_note, s_ha_note[0] && s_ha_left[0] ? "; " : "", s_ha_left);
    return note;
}

size_t app_mqtt_ha_json(char *out, size_t size)
{
    load_fields();
    return ha_list_to_json(&s_ha, ha_note(), out, size);
}

/* On the app task (D48, spec §12.12): HA's field list, as it came. The same list again writes nothing; a new one is
 * saved, merged after the page's fields, subscribed in the same session, and its places put in the presets. */
static void apply_list(void *arg)
{
    (void)arg;
    EXT_RAM_BSS_ATTR static char text[sizeof(s_list_in)];
    EXT_RAM_BSS_ATTR static ha_list_t next, before;
    EXT_RAM_BSS_ATTR static ui_presets_t presets;
    xSemaphoreTake(s_list_lock, portMAX_DELAY);
    size_t len = s_list_len;
    memcpy(text, s_list_in, len);
    xSemaphoreGive(s_list_lock);
    text[len] = '\0';
    load_fields();
    uint32_t hash = ha_list_hash(text, len);
    char err[96];
    if (hash == s_ha_hash) {
        ha_mqtt_list_done(); /* the same list: nothing to write */
        return;
    }
    if (!ha_list_from_json(text, &next, err, sizeof(err))) {
        snprintf(s_ha_note, sizeof(s_ha_note), "its last list was refused: %s", err); /* the one before stays */
        ESP_LOGW(TAG, "HA's field list refused: %s", err);
        ha_mqtt_list_done();
        return;
    }
    esp_err_t e = storage_init();
    if (e == ESP_OK) {
        e = storage_write_atomic(STORAGE_MQTT_FIELDS_HA_PATH, text, len); /* an empty file is an empty list */
    }
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "%s: %s; HA's fields kept until a restart", STORAGE_MQTT_FIELDS_HA_PATH, esp_err_to_name(e));
    }
    before = s_ha;
    s_ha = next;
    s_ha_hash = hash;
    merge_fields();
    ha_store_rebuild(&s_store, &s_fields);
    if (s_started) {
        ha_mqtt_set_fields(&s_fields); /* the session's collect subscribes to them at once */
    }
    presets = *app_presets();
    int refused = 0;
    if (ui_presets_apply_places(&presets, before.place, before.place_count, s_ha.place, s_ha.place_count, &refused,
                                err, sizeof(err))) {
        app_ui_replace_presets(&presets); /* saved, and drawn */
    }
    s_ha_note[0] = '\0';
    if (refused > 0) {
        snprintf(s_ha_note, sizeof(s_ha_note), "%d of its places left out (%s)", refused, err);
        ESP_LOGW(TAG, "%d of HA's places left out (%s)", refused, err);
    }
    ESP_LOGI(TAG, "HA's field list: %d fields, %d places", s_ha.fields.count, s_ha.place_count);
    ha_mqtt_list_done();
    app_ui_render();
}

/* On the app task: a list too long to take, by its length. */
static void list_too_long(void *arg)
{
    snprintf(s_ha_note, sizeof(s_ha_note), "its last list was refused: %u bytes, at most %u",
             (unsigned)(uintptr_t)arg, (unsigned)sizeof(s_list_in) - 1);
    ha_mqtt_list_done();
}

/* On the client's task: HA's list, copied for the app task, the latest one winning. */
static void on_list(const char *payload, size_t len)
{
    if (payload == NULL || len >= sizeof(s_list_in)) {
        ESP_LOGW(TAG, "HA's field list: %u bytes is too long; ignored", (unsigned)len);
        if (app_post(list_too_long, (void *)(uintptr_t)len) != ESP_OK) {
            ha_mqtt_list_done();
        }
        return;
    }
    xSemaphoreTake(s_list_lock, portMAX_DELAY);
    memcpy(s_list_in, payload, len);
    s_list_len = len;
    xSemaphoreGive(s_list_lock);
    if (app_post(apply_list, NULL) != ESP_OK) {
        ESP_LOGW(TAG, "the app is busy: HA's field list waits for the next session");
        ha_mqtt_list_done();
    }
}

/* PUT /api/mqtt_fields, a restore (spec §12.5): saved, then the values, the client and the screen follow. */
esp_err_t app_mqtt_replace_fields(const ha_fields_t *f)
{
    load_fields(); /* HA's, to merge with */
    size_t n = ha_fields_to_json(f, s_fields_json, sizeof(s_fields_json));
    esp_err_t err = n == 0 ? ESP_ERR_INVALID_SIZE : storage_init();
    if (err == ESP_OK) {
        err = storage_write_atomic(STORAGE_MQTT_FIELDS_PATH, s_fields_json, n);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "saving the MQTT fields: %s", esp_err_to_name(err));
        return err;
    }
    if (f != &s_page) {
        s_page = *f;
    }
    merge_fields();
    ha_store_rebuild(&s_store, &s_fields); /* a key with the same kind keeps its value */
    s_fields_sent = s_started;
    if (s_started) {
        ha_mqtt_set_fields(&s_fields); /* a kept connection subscribes to them at once */
    }
    ESP_LOGI(TAG, "%d MQTT fields saved", s_page.count);
    app_ui_render();
    return ESP_OK;
}

/* POST /api/mqtt/test (spec §10.3): the saved broker, from the owner's network. */
esp_err_t app_mqtt_test(void)
{
    if (app_settings()->mqtt_host[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    netmgr_status_t ns;
    netmgr_status(&ns);
    if (ns.state != NETMGR_STATION || ns.ip[0] == '\0') {
        return ESP_ERR_INVALID_STATE;
    }
    start();
    if (!s_started) {
        return ESP_FAIL;
    }
    ha_conn_t c;
    make_conn(&c);
    ha_mqtt_test(&c);
    return ESP_OK;
}

bool app_mqtt_failed(void)
{
    if (!app_mqtt_on()) {
        return false;
    }
    if (s_keeping) {
        ha_mqtt_status_t hs;
        ha_mqtt_status(&hs);
        return !hs.connected && hs.detail[0] != '\0'; /* down after a failure, not while connecting */
    }
    return app_state()->sync.last_at != 0 && app_state()->sync.last_result[SYNC_STEP_MQTT] == SYNC_STEP_FAILED;
}

void app_mqtt_summary(char *out, size_t size)
{
    const lang_t *lang = lang_get(app_settings()->language);
    const app_sync_state_t *st = &app_state()->sync;
    if (!app_mqtt_on()) {
        snprintf(out, size, "%s", lang_str(lang, LS_OFF));
        return;
    }
    if (s_keeping) {
        ha_mqtt_status_t hs;
        ha_mqtt_status(&hs);
        snprintf(out, size, "%s",
                 hs.connected ? lang_str(lang, LS_MQTT_CONNECTED) : hs.detail[0] ? hs.detail : "\xE2\x80\xA6");
        return;
    }
    uint8_t r = st->last_at != 0 ? st->last_result[SYNC_STEP_MQTT] : SYNC_STEP_NOT_RUN;
    if (r == SYNC_STEP_NOT_RUN) {
        snprintf(out, size, "%s", lang_str(lang, LS_SYNC_NEVER));
        return;
    }
    time_t at = st->last_at;
    struct tm local;
    localtime_r(&at, &local);
    char when[12];
    const char *suffix;
    lang_format_time(local.tm_hour, local.tm_min, 0, app_settings()->clock_24h, false, when, sizeof(when), &suffix);
    snprintf(out, size, "%s%s%s %s", when, suffix[0] ? " " : "", suffix,
             r == SYNC_STEP_OK ? "OK" : st->last_detail[SYNC_STEP_MQTT]);
}

/* `mqtt status` (spec §15): the settings, the client, the last session, the mappings and the message. */
void app_mqtt_print_status(void)
{
    const settings_t *s = app_settings();
    printf("mqtt %s, broker %s:%u, user \"%s\", password %s, discovery %s (prefix %s)\n",
           s->mqtt_enabled ? "on" : "off", s->mqtt_host[0] ? s->mqtt_host : "-", s->mqtt_port, s->mqtt_user,
           app_secret_set(SETTINGS_SECRET_MQTT_PASS) ? "set" : "none", s->mqtt_discovery ? "on" : "off",
           s->mqtt_prefix);
    ha_mqtt_status_t hs;
    ha_mqtt_status(&hs);
    char summary[48];
    app_mqtt_summary(summary, sizeof(summary));
    printf("client: %s, %s%s%s; last: %s\n",
           !s_started  ? "not started"
           : s_keeping ? "kept connected (sync mode always)"
                       : "a session in each sync",
           hs.connected ? "connected" : "not connected", hs.detail[0] ? ": " : "", hs.detail, summary);
    if (hs.test_running || hs.test_done) {
        printf("test: %s%s\n", hs.test_running ? "running" : hs.test_ok ? "connected" : "failed: ",
               hs.test_running || hs.test_ok ? "" : hs.test_detail);
    }
    load_fields();
    const ha_store_t *st = app_mqtt_store();
    printf("%d of %d fields mapped, %d from Home Assistant with %d places; values stale by default after %lu s%s\n",
           s_fields.count, HA_FIELDS_MAX, __builtin_popcount(s_from_ha), s_ha.place_count,
           (unsigned long)st->default_ttl_s, st->default_ttl_s == 0 ? " (never)" : "");
    if (ha_note()[0]) {
        printf("Home Assistant's list: %s\n", ha_note());
    }
    time_t now = time(NULL);
    for (int i = 0; i < s_fields.count; i++) {
        const ha_field_t *f = &s_fields.field[i];
        printf("  mqtt.%-23s %-6s %s%s%s%s: ", f->key, ha_kind_name(f->kind), f->topic, f->json_path[0] ? " at " : "",
               f->json_path, s_from_ha & (1u << i) ? " (HA)" : "");
        int k = ha_store_find(st, f->key);
        if (k < 0 || st->entry[k].updated == 0) {
            printf("no value\n");
            continue;
        }
        const ha_entry_t *e = &st->entry[k];
        char value[HA_TEXT_LEN];
        if (e->none) { /* D40: HA's unknown or unavailable, or an empty payload */
            snprintf(value, sizeof(value), "none");
        } else if (e->kind == HA_KIND_NUMBER) {
            lang_format_decimal(lang_get("en"), e->number, e->decimals, value, sizeof(value));
        } else if (e->kind == HA_KIND_TIME) {
            time_t t = (time_t)e->time;
            struct tm local;
            localtime_r(&t, &local);
            strftime(value, sizeof(value), "%Y-%m-%d %H:%M", &local);
        } else {
            snprintf(value, sizeof(value), "%s", e->text); /* a state's label already (D40) */
        }
        printf("%s%s%s, %lu s old%s\n", value, e->unit[0] ? " " : "", e->unit,
               (unsigned long)(now > (time_t)e->updated ? now - (time_t)e->updated : 0),
               ha_store_freshness(st, k, now) == HA_STALE ? ", stale" : "");
    }
    uint32_t disc = ha_mqtt_discovery_hash();
    printf("discovery: %s", disc != 0 ? "sent, hash " : "not sent yet\n");
    if (disc != 0) {
        printf("%08lx\n", (unsigned long)disc);
    }
    if (st->message_at == 0) {
        printf("message: none\n");
    } else {
        printf("message: \"%s\", %lu s old, banner %s\n", st->message,
               (unsigned long)(now > (time_t)st->message_at ? now - (time_t)st->message_at : 0),
               ha_store_banner(st, now) ? "shown" : st->message_dismissed ? "dismissed" : "over");
    }
}
