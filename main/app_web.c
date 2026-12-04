#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app_internal.h"
#include "cJSON.h"
#include "display.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "netmgr.h"
#include "sensors.h"
#include "storage_backup.h"
#include "timekeeping.h"
#include "ui_catalog.h"
#include "ui_dashboard.h"
#include "util_time.h"
#include "webui.h"

/* The web configurator's API (spec §10.3), apart from what webui answers itself (the password,
 * Wi-Fi, OTA and the system actions). Every call runs on the app task, which owns this state. */

static const char *TAG = "app_web";

#define MIN_EPOCH 1577836800 /* 2020-01-01: a phone's clock is at least this */
#define MAX_EPOCH              4102444799 /* 2099-12-31 23:59:59: the RTC's last second */

static void reply_error(webui_reply_t *reply, uint8_t *out, size_t size, int status, const char *message)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "error", message);
    reply->status = cJSON_PrintPreallocated(o, (char *)out, (int)size, false) ? status : 500;
    reply->len = reply->status == status ? strlen((char *)out) : 0;
    reply->type = "application/json";
    cJSON_Delete(o);
}

/* Prints `o` into the reply and frees it. */
static void reply_cjson(webui_reply_t *reply, uint8_t *out, size_t size, cJSON *o)
{
    if (cJSON_PrintPreallocated(o, (char *)out, (int)size, false)) {
        reply->status = 200;
        reply->len = strlen((char *)out);
        reply->type = "application/json";
    } else {
        reply_error(reply, out, size, 500, "the reply doesn't fit");
    }
    cJSON_Delete(o);
}

/* A JSON text written by one of the codecs; 0 bytes means it didn't fit. */
static void reply_text(webui_reply_t *reply, uint8_t *out, size_t size, size_t len)
{
    if (len == 0) {
        reply_error(reply, out, size, 500, "the reply doesn't fit");
        return;
    }
    reply->status = 200;
    reply->len = len;
    reply->type = "application/json";
}

static const char *battery_state_name(uint8_t state)
{
    static const char *const k_names[] = { "unknown", "discharging", "charging", "full" };
    return state < sizeof(k_names) / sizeof(k_names[0]) ? k_names[state] : "unknown";
}

static const char *net_state_name(netmgr_state_t state)
{
    switch (state) {
    case NETMGR_JOINING:
        return "joining";
    case NETMGR_STATION:
        return "station";
    case NETMGR_AP:
        return "ap";
    default:
        return "off";
    }
}

/* A datastore value in its unit (0.01 °C, 0.01 %, 0.1 d) as a JSON number, or null. */
static void add_value(cJSON *o, const char *key, ds_field_t field, double scale)
{
    ds_entry_t e;
    if (ds_get(app_ds(), field, &e) && e.updated != 0) {
        cJSON_AddNumberToObject(o, key, e.value / scale);
    } else {
        cJSON_AddNullToObject(o, key);
    }
}

static void get_status(uint8_t *out, size_t size, webui_reply_t *reply)
{
    const app_ui_state_t *st = app_state();
    const esp_app_desc_t *app = esp_app_get_description();
    netmgr_status_t net;
    netmgr_status(&net);
    uint8_t mac[6] = { 0 };
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    char text[40];
    cJSON *o = cJSON_CreateObject();

    cJSON *dev = cJSON_AddObjectToObject(o, "device");
    cJSON_AddStringToObject(dev, "id", net.host);
    snprintf(text, sizeof(text), "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    cJSON_AddStringToObject(dev, "mac", text);
    cJSON_AddStringToObject(dev, "firmware", app->version);
    cJSON_AddNumberToObject(dev, "uptime_s", (double)(app_uptime_ms() / 1000));
    cJSON_AddNumberToObject(dev, "free_heap", esp_get_free_heap_size());
    cJSON_AddStringToObject(dev, "language", st->settings.language);

    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    cJSON *t = cJSON_AddObjectToObject(o, "time");
    cJSON_AddBoolToObject(t, "valid", timekeeping_valid());
    cJSON_AddNumberToObject(t, "epoch", (double)now);
    strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%S", &local);
    cJSON_AddStringToObject(t, "local", text);
    cJSON_AddStringToObject(t, "tz_iana", st->settings.tz_iana);
    cJSON_AddStringToObject(t, "tz_posix", st->settings.tz_posix);

    cJSON *bat = cJSON_AddObjectToObject(o, "battery");
    ds_entry_t e;
    if (ds_get(app_ds(), DS_BAT_LEVEL, &e) && e.updated != 0) {
        cJSON_AddNumberToObject(bat, "percent", e.value);
        cJSON_AddNumberToObject(bat, "mv", e.mv);
        cJSON_AddStringToObject(bat, "state", battery_state_name(e.bat_state));
    }
    add_value(bat, "days_left", DS_BAT_DAYS, 10.0);
    cJSON_AddBoolToObject(bat, "critical", st->critical);
    const battery_learn_t *l = sensors_learn(); /* D21 */
    cJSON *learn = cJSON_AddObjectToObject(bat, "learn");
    cJSON_AddStringToObject(learn, "state", battery_learn_state_name(battery_learn_state(l)));
    cJSON_AddNumberToObject(learn, "hours", battery_learn_hours(l));

    cJSON *env = cJSON_AddObjectToObject(o, "sensors");
    add_value(env, "temp_c", DS_ENV_TEMP, 100.0);
    add_value(env, "hum_pct", DS_ENV_HUM, 100.0);
    if (ds_get(app_ds(), DS_ENV_TEMP, &e) && e.updated != 0 && now >= (time_t)e.updated) {
        cJSON_AddNumberToObject(env, "age_s", (double)(now - (time_t)e.updated));
    }

    cJSON *wifi = cJSON_AddObjectToObject(o, "wifi");
    cJSON_AddStringToObject(wifi, "state", net_state_name(net.state));
    cJSON_AddStringToObject(wifi, "ssid", net.ssid);
    cJSON_AddStringToObject(wifi, "ip", net.ip);
    cJSON_AddNumberToObject(wifi, "rssi", net.rssi);
    cJSON_AddBoolToObject(wifi, "ap_on", net.ap_on);
    cJSON_AddStringToObject(wifi, "ap_ssid", net.ap_ssid);
    cJSON_AddNumberToObject(wifi, "ap_clients", net.ap_clients);

    /* spec §10.3, M5: the sync, the RTC's trim and the forecast's age */
    cJSON *sync = cJSON_AddObjectToObject(o, "sync");
    static const char *const k_modes[] = { "times", "interval", "always", "manual" };
    cJSON_AddStringToObject(sync, "mode", k_modes[st->settings.sync_mode <= SETTINGS_SYNC_MANUAL
                                                       ? st->settings.sync_mode : 0]);
    bool running = app_sync_running(); /* a radar refresh isn't a sync (spec §9.3) */
    cJSON_AddBoolToObject(sync, "running", running);
    if (running) {
        cJSON_AddStringToObject(sync, "step", sync_step_name(sync_step()));
    }
    if (st->sync.last_at != 0) {
        cJSON *last = cJSON_AddObjectToObject(sync, "last");
        cJSON_AddNumberToObject(last, "at", st->sync.last_at);
        cJSON *steps = cJSON_AddObjectToObject(last, "steps");
        static const char *const k_results[] = { "skipped", "ok", "failed", "kept" };
        for (int i = 0; i < SYNC_STEP_COUNT; i++) {
            uint8_t r = st->sync.last_result[i];
            cJSON_AddStringToObject(steps, sync_step_name((sync_step_t)i), k_results[r <= SYNC_STEP_KEPT ? r : 0]);
        }
        cJSON *details = cJSON_AddObjectToObject(last, "details"); /* why a step failed, kept or was skipped */
        for (int i = 0; i < SYNC_STEP_COUNT; i++) {
            if (st->sync.last_detail[i][0] != '\0') {
                cJSON_AddStringToObject(details, sync_step_name((sync_step_t)i), st->sync.last_detail[i]);
            }
        }
        cJSON_AddBoolToObject(last, "ok", !sync_report_failed(st->sync.last_result)); /* the Energy step aside, D36 */
        if (st->sync.last_failed_step < SYNC_STEP_COUNT) {
            cJSON_AddStringToObject(last, "failed", sync_step_name((sync_step_t)st->sync.last_failed_step));
            cJSON_AddStringToObject(last, "detail", st->sync.last_detail[st->sync.last_failed_step]);
        }
    }
    /* D49: each step's last run alone since boot, the one running, and the steps that can't run alone now */
    static const char *const k_alone_results[] = { "skipped", "ok", "failed", "kept" };
    cJSON *alone = cJSON_AddObjectToObject(sync, "alone");
    cJSON *refused = cJSON_AddObjectToObject(sync, "alone_refused");
    sync_alone_ctx_t ctx;
    app_sync_alone_ctx(&ctx);
    for (int i = 0; i < SYNC_STEP_COUNT; i++) {
        const app_sync_alone_t *a = app_sync_alone_last((sync_step_t)i);
        if (a->at != 0) {
            cJSON *one = cJSON_AddObjectToObject(alone, sync_step_name((sync_step_t)i));
            cJSON_AddStringToObject(one, "result", k_alone_results[a->result <= SYNC_STEP_KEPT ? a->result : 0]);
            cJSON_AddStringToObject(one, "detail", a->detail);
            cJSON_AddNumberToObject(one, "at", a->at);
        }
        const char *why = sync_alone_refusal((sync_step_t)i, &ctx);
        if (why != NULL) {
            cJSON_AddStringToObject(refused, sync_step_name((sync_step_t)i), why);
        }
    }
    if (app_sync_alone_running() >= 0) {
        cJSON_AddStringToObject(sync, "alone_running", sync_step_name((sync_step_t)app_sync_alone_running()));
    }
    if (st->sync.due.at != 0) {
        cJSON_AddNumberToObject(sync, "next", (double)st->sync.due.at);
        cJSON_AddBoolToObject(sync, "next_retry", st->sync.due.retry);
    }
    const ds_weather_t *w = ds_weather(app_ds());
    if (w != NULL) {
        cJSON_AddNumberToObject(sync, "weather_at", w->fetched);
    }
    const ds_air_t *a = ds_air(app_ds());
    if (a != NULL) {
        cJSON_AddNumberToObject(sync, "air_at", a->fetched);
    }
    const rtc_trim_t *trim = timekeeping_trim();
    cJSON *rtc = cJSON_AddObjectToObject(t, "rtc");
    cJSON_AddNumberToObject(rtc, "trim_steps", trim->offset);
    if (trim->drift_ppb != TRIM_NO_DRIFT) {
        cJSON_AddNumberToObject(rtc, "drift_s_per_day", timekeeping_trim_drift_s10_per_day(trim) / 10.0);
    }

    /* spec §10.3, M6: the weather radar's frames and the flight radar's polls */
    app_radar_status_t rs;
    app_radar_status(&rs);
    cJSON *radar = cJSON_AddObjectToObject(o, "radar");
    cJSON *weather = cJSON_AddObjectToObject(radar, "weather");
    cJSON_AddStringToObject(weather, "source", rs.source == RADAR_SOURCE_CHMU ? "chmu" : "rainviewer");
    cJSON_AddNumberToObject(weather, "frames", rs.frames);
    if (rs.frame_at != 0) {
        cJSON_AddNumberToObject(weather, "frame_at", rs.frame_at);
    }
    if (rs.fetched_at != 0) {
        cJSON_AddNumberToObject(weather, "fetched_at", (double)rs.fetched_at);
        if (!rs.ok) {
            cJSON_AddStringToObject(weather, "error", rs.detail);
        }
    }
    app_flights_status_t fs;
    app_flights_status(&fs);
    cJSON *flights = cJSON_AddObjectToObject(radar, "flights");
    cJSON_AddBoolToObject(flights, "on", fs.on);
    cJSON_AddNumberToObject(flights, "aircraft", fs.aircraft);
    if (fs.updated != 0) {
        cJSON_AddNumberToObject(flights, "updated", (double)fs.updated);
    }
    cJSON_AddBoolToObject(flights, "failed", fs.failed);
    if (fs.failed && fs.error[0] != '\0') {
        cJSON_AddStringToObject(flights, "error", fs.error);
    }
    if (fs.routes_paused_until != 0) {
        cJSON_AddNumberToObject(flights, "routes_paused_until", (double)fs.routes_paused_until);
    }

    /* spec §10.3, M6d: the PV forecast and the house's energy, never a key */
    const app_solar_state_t *ss = app_solar_state();
    static const char *const k_solar[] = { "off", "open-meteo", "forecast-solar", "solcast" };
    cJSON *solar = cJSON_AddObjectToObject(o, "solar");
    uint8_t src = st->settings.solar_source;
    cJSON_AddStringToObject(solar, "source", k_solar[src <= SETTINGS_SOLAR_SOLCAST ? src : 0]);
    if (ss->forecast.fetched != 0) {
        cJSON_AddNumberToObject(solar, "fetched_at", ss->forecast.fetched);
    }
    if (ss->forecast.day != 0) {
        int y, m, d;
        util_civil_from_days(ss->forecast.day, &y, &m, &d);
        char day[16];
        snprintf(day, sizeof(day), "%04d-%02d-%02d", y, m, d);
        cJSON_AddStringToObject(solar, "day", day); /* the local day of its first quarter hours */
    }
    if (ss->forecast_tried != 0) {
        cJSON_AddNumberToObject(solar, "tried_at", ss->forecast_tried);
    }
    if (ss->forecast_error[0] != '\0') {
        cJSON_AddStringToObject(solar, "error", ss->forecast_error); /* the last call's */
    }
    if (ss->forecast_kept[0] != '\0') {
        cJSON_AddStringToObject(solar, "kept", ss->forecast_kept);
    }
    if (src == SETTINGS_SOLAR_SOLCAST && ss->solcast_asked != 0) { /* when its budget lets the next step ask */
        cJSON_AddNumberToObject(solar, "next_at", (double)ss->solcast_asked + solar_solcast_wait_s(ss->solcast_sites));
    }
    if (ss->demo) {
        cJSON_AddBoolToObject(solar, "demo", true);
    }
    cJSON *energy = cJSON_AddObjectToObject(o, "energy");
    static const char *const k_energy[] = { "off", "solax", "solax-dev", "mqtt" };
    uint8_t esrc = st->settings.energy_source;
    cJSON_AddStringToObject(energy, "source", k_energy[esrc <= SETTINGS_ENERGY_MQTT ? esrc : 0]);
    if (ss->reading.at != 0) {
        cJSON_AddNumberToObject(energy, "reading_at", ss->reading.at);
    }
    if (ss->energy_tried != 0) {
        cJSON_AddNumberToObject(energy, "tried_at", ss->energy_tried);
    }
    if (ss->energy_error[0] != '\0') {
        cJSON_AddStringToObject(energy, "error", ss->energy_error);
    }
    if (esrc == SETTINGS_ENERGY_SOLAX_DEV && ss->site.plant_id[0] != '\0') {
        cJSON_AddStringToObject(energy, "plant", ss->site.plant_id); /* the Developer API's, found once (D37) */
    }
    /* spec §10.3, M8: MQTT, the last sync's session, sync mode `always`'s connection and a test's result */
    app_mqtt_status_t ms;
    app_mqtt_status(&ms);
    cJSON *mqtt = cJSON_AddObjectToObject(o, "mqtt");
    cJSON_AddBoolToObject(mqtt, "enabled", ms.on);
    cJSON_AddBoolToObject(mqtt, "keep", ms.keeping);
    cJSON_AddBoolToObject(mqtt, "connected", ms.client.connected);
    cJSON_AddBoolToObject(mqtt, "password_set", ms.password_set);
    if (ms.keeping && !ms.client.connected && ms.client.detail[0] != '\0') {
        cJSON_AddStringToObject(mqtt, "detail", ms.client.detail);
    }
    uint8_t mr = st->sync.last_at != 0 ? st->sync.last_result[SYNC_STEP_MQTT] : SYNC_STEP_NOT_RUN;
    if (mr != SYNC_STEP_NOT_RUN) {
        cJSON *last = cJSON_AddObjectToObject(mqtt, "last");
        cJSON_AddNumberToObject(last, "at", st->sync.last_at);
        cJSON_AddStringToObject(last, "result", mr == SYNC_STEP_OK ? "ok" : "failed");
        if (mr == SYNC_STEP_FAILED) {
            cJSON_AddStringToObject(last, "detail", st->sync.last_detail[SYNC_STEP_MQTT]);
        }
    }
    if (ms.client.test_running || ms.client.test_done) {
        cJSON *test = cJSON_AddObjectToObject(mqtt, "test");
        cJSON_AddBoolToObject(test, "running", ms.client.test_running);
        if (!ms.client.test_running) {
            cJSON_AddBoolToObject(test, "ok", ms.client.test_ok);
            if (!ms.client.test_ok) {
                cJSON_AddStringToObject(test, "detail", ms.client.test_detail);
            }
        }
    }

    const ui_preset_t *active = &app_presets()->presets[app_presets()->active];
    cJSON *preset = cJSON_AddObjectToObject(o, "preset");
    cJSON_AddStringToObject(preset, "active", active->id);
    cJSON_AddStringToObject(preset, "name", active->name);
    cJSON_AddBoolToObject(preset, "cycle", app_presets()->cycle_enabled);
    reply_cjson(reply, out, size, o);
}

/* The framebuffer the previews draw into; the display's own stays as it is. */
static gfx_fb_t *preview_fb(void)
{
    static gfx_fb_t fb;
    static uint8_t *buf;
    if (buf == NULL) {
        buf = heap_caps_malloc(gfx_fb_size(400, 300), MALLOC_CAP_SPIRAM);
        if (buf == NULL) {
            return NULL;
        }
        gfx_fb_init(&fb, buf, 400, 300);
    }
    return &fb;
}

static void reply_bmp(const gfx_fb_t *fb, uint8_t *out, size_t size, webui_reply_t *reply)
{
    size_t n = fb != NULL ? gfx_bmp_encode(fb, out, size) : 0;
    if (n == 0) {
        reply_error(reply, out, size, 500, "no image");
        return;
    }
    reply->status = 200;
    reply->len = n;
    reply->type = "image/bmp";
}

/* GET /api/preview.bmp?preset=<id>: a saved preset. POST: a presets document from the editor,
 * validated like presets.json, and ?preset=<id> in it (default: its active one). */
static void preview(const char *method, const char *query, const char *body, uint8_t *out, size_t size,
                    webui_reply_t *reply)
{
    EXT_RAM_BSS_ATTR static ui_presets_t doc; /* scratch buffers in PSRAM (AGENTS.md §8) */
    char id[UI_PRESET_ID_LEN] = "", err[UI_PRESET_ERR_LEN];
    const char *eq = strstr(query, "preset=");
    if (eq != NULL) {
        snprintf(id, sizeof(id), "%.*s", (int)strcspn(eq + 7, "&"), eq + 7);
    }
    if (strcmp(method, "POST") == 0) {
        if (!ui_presets_from_json(body, &doc, err, sizeof(err))) {
            reply_error(reply, out, size, 400, err);
            return;
        }
    } else {
        doc = *app_presets();
    }
    int index = id[0] ? ui_presets_find(&doc, id) : doc.active;
    if (index < 0) {
        reply_error(reply, out, size, 404, "no such preset");
        return;
    }
    gfx_fb_t *fb = preview_fb();
    if (fb != NULL) {
        app_radar_prepare(&doc.presets[index]); /* its map, and the frame from its file if PSRAM has none */
        ui_context_t ctx;
        app_ui_context(&ctx);
        ctx.pc_ids = doc.pc_ids; /* M7: the previewed file's own PC readings */
        ui_titles_t titles;
        ui_presets_titles(&doc, index, &titles);
        ctx.mqtt_keys = &doc.mqtt; /* the posted document's own keys (spec §12.5) */
        ui_draw_dashboard(fb, &ctx, &doc.presets[index], &titles);
    }
    reply_bmp(fb, out, size, reply);
}

static bool json_number(const cJSON *o, const char *key, double *out)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsNumber(v)) {
        return false;
    }
    *out = v->valuedouble;
    return true;
}

/* POST /api/time (spec §10.3): {"epoch": <UTC seconds>, "tz_iana": ..., "tz_posix": ...}, the
 * zone optional. The app task notices the jump and schedules again (main/app.c). */
static void set_time(const char *body, uint8_t *out, size_t size, webui_reply_t *reply)
{
    cJSON *in = cJSON_Parse(body);
    double epoch = 0;
    const cJSON *iana = cJSON_GetObjectItemCaseSensitive(in, "tz_iana");
    const cJSON *posix = cJSON_GetObjectItemCaseSensitive(in, "tz_posix");
    bool zone = cJSON_IsString(iana) && cJSON_IsString(posix);
    if (!json_number(in, "epoch", &epoch) || epoch < MIN_EPOCH || epoch > MAX_EPOCH) {
        reply_error(reply, out, size, 400, "epoch: UTC seconds between 2020 and 2099");
    } else if (zone && (strlen(iana->valuestring) >= SETTINGS_TZ_IANA_LEN || iana->valuestring[0] == '\0' ||
                        strlen(posix->valuestring) >= SETTINGS_TZ_POSIX_LEN || posix->valuestring[0] == '\0')) {
        reply_error(reply, out, size, 400, "tz_iana and tz_posix: a zone name and its POSIX rule");
    } else if (timekeeping_set_utc((time_t)epoch) != ESP_OK) {
        reply_error(reply, out, size, 500, "the RTC didn't take the time");
    } else {
        if (zone) {
            app_ui_set_zone(iana->valuestring, posix->valuestring);
        }
        ESP_LOGI(TAG, "time set from the web UI%s", zone ? ", with the zone" : "");
        cJSON *o = cJSON_CreateObject();
        cJSON_AddBoolToObject(o, "ok", true);
        reply_cjson(reply, out, size, o);
    }
    cJSON_Delete(in);
}

/* POST /api/battery/learn (D21): {"start": true} arms learning from the next full discharge,
 * {"stop": true} ends it. */
/* POST /api/sync's {"step": "<name>"} (D49), or NULL for Sync now: no body, or no step in it. */
static const char *body_step(const char *body)
{
    static char step[16];
    cJSON *in = body != NULL && body[0] != '\0' ? cJSON_Parse(body) : NULL;
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(in, "step");
    bool has = cJSON_IsString(v);
    snprintf(step, sizeof(step), "%s", has ? v->valuestring : "");
    cJSON_Delete(in);
    return has ? step : NULL;
}

/* D49 (spec §9.3): the step alone, or why not. */
static void sync_alone(const char *name, uint8_t *out, size_t size, webui_reply_t *reply)
{
    sync_step_t step = sync_step_from_name(name);
    if (step == SYNC_STEP_COUNT || step == SYNC_STEP_WIFI) {
        reply_error(reply, out, size, 400, step == SYNC_STEP_WIFI ? "Wi-Fi joins for every step" : "no such step");
        return;
    }
    const char *why = NULL;
    esp_err_t e = app_sync_alone(step, &why);
    if (e == ESP_OK) {
        reply_text(reply, out, size,
                   (size_t)snprintf((char *)out, size, "{\"started\":true,\"step\":\"%s\"}", sync_step_name(step)));
        reply->status = 202; /* the page follows it in GET /api/status */
        return;
    }
    reply_error(reply, out, size, 409,
                e == ESP_ERR_INVALID_ARG     ? why
                : e == ESP_ERR_NOT_FOUND     ? "no Wi-Fi network is saved"
                : e == ESP_ERR_INVALID_STATE ? "not now: a sync runs, the battery is critical, or the device is on its "
                                               "own network only"
                                             : "it didn't start");
}

static void learn(const char *body, uint8_t *out, size_t size, webui_reply_t *reply)
{
    cJSON *in = cJSON_Parse(body);
    bool start = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(in, "start"));
    bool stop = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(in, "stop"));
    cJSON_Delete(in);
    if (start == stop) {
        reply_error(reply, out, size, 400, "send {\"start\": true} or {\"stop\": true}");
        return;
    }
    if (start && !timekeeping_valid()) {
        reply_error(reply, out, size, 409, "set the clock first");
        return;
    }
    app_ui_learn(start);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "state", battery_learn_state_name(battery_learn_state(sensors_learn())));
    reply_cjson(reply, out, size, o);
}

/* A backup of the largest files restores: settings.json up to the 4 KB app_ui.c keeps, presets.json and
 * mqtt_fields.json up to their own limits, and the bundle around them; and of the deepest, as each limit leaves room
 * for the next. */
_Static_assert(SETTINGS_FILE_MAX + UI_PRESETS_JSON_MAX + HA_FIELDS_JSON_MAX + 512 <= WEBUI_BODY_MAX,
               "a backup of the largest files fits a request");
_Static_assert(UI_JSON_MAX_DEPTH + 2 <= BACKUP_MAX_DEPTH, "a backup holds the deepest presets.json");
_Static_assert(BACKUP_MAX_DEPTH <= WEBUI_JSON_MAX_DEPTH, "the web server passes the deepest backup");

static const char *step_result_name(uint8_t r)
{
    static const char *const k_results[] = { "not run", "ok", "failed", "kept" };
    return k_results[r < 4 ? r : 0];
}

/* GET /api/pc (spec §10.3, M7): the session now, the PC's catalogue, the last PC step and Test; never the token. */
static void pc_state(uint8_t *out, size_t size, webui_reply_t *reply)
{
    app_pc_status_t s;
    app_pc_status(&s);
    const settings_t *set = app_settings();
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "enabled", set->pc_enabled);
    cJSON_AddBoolToObject(o, "session", s.session);
    cJSON_AddBoolToObject(o, "connected", s.connected);
    cJSON_AddBoolToObject(o, "demo", s.demo);
    cJSON_AddBoolToObject(o, "set_always", s.set_always);
    cJSON_AddStringToObject(o, "name", s.name);
    cJSON_AddStringToObject(o, "hwinfo", pc_hwinfo_name(s.hwinfo));
    cJSON_AddStringToObject(o, "preset", s.preset);
    cJSON_AddNumberToObject(o, "since", (double)s.since);
    cJSON_AddNumberToObject(o, "age_ms", s.age_ms);
    cJSON_AddStringToObject(o, "trouble", s.why);
    const ui_pc_t *view = app_pc_ui();
    cJSON *list = cJSON_AddArrayToObject(o, "catalog");
    for (int i = 0; view->catalog != NULL && i < view->catalog->count; i++) {
        const pc_reading_t *r = &view->catalog->r[i];
        cJSON *e = cJSON_CreateObject();
        cJSON_AddStringToObject(e, "id", r->id);
        cJSON_AddStringToObject(e, "label", r->label);
        cJSON_AddStringToObject(e, "unit", r->unit);
        cJSON_AddItemToArray(list, e);
    }
    const app_sync_state_t *sync = &app_state()->sync;
    cJSON *step = cJSON_AddObjectToObject(o, "step");
    cJSON_AddNumberToObject(step, "at", sync->last_at);
    cJSON_AddStringToObject(step, "result", step_result_name(sync->last_result[SYNC_STEP_PC]));
    cJSON_AddStringToObject(step, "detail", sync->last_detail[SYNC_STEP_PC]);
    const app_pc_test_t *t = app_pc_last_test();
    cJSON *test = cJSON_AddObjectToObject(o, "test");
    cJSON_AddNumberToObject(test, "at", (double)t->at);
    cJSON_AddStringToObject(test, "result", step_result_name(t->result));
    cJSON_AddStringToObject(test, "detail", t->detail);
    cJSON_AddBoolToObject(o, "testing", app_sync_active() && sync_step() == SYNC_STEP_PC);
    reply_cjson(reply, out, size, o);
}

/* GET /api/backup (spec §14.4): the /cfg files as the firmware would save them now. */
static void backup(uint8_t *out, size_t size, webui_reply_t *reply)
{
    EXT_RAM_BSS_ATTR static char settings[SETTINGS_FILE_MAX];
    EXT_RAM_BSS_ATTR static char presets[UI_PRESETS_JSON_MAX];
    EXT_RAM_BSS_ATTR static char fields[HA_FIELDS_JSON_MAX];
    netmgr_status_t net;
    netmgr_status(&net);
    backup_file_t files[] = {
        { "settings.json", app_ui_saved_settings_json(settings, sizeof(settings)) ? settings : NULL },
        { "presets.json", app_ui_saved_presets_json(presets, sizeof(presets)) ? presets : NULL },
        { "mqtt_fields.json", app_mqtt_fields_json(fields, sizeof(fields)) ? fields : NULL }, /* M8 */
    };
    reply_text(reply, out, size, backup_build(files, sizeof(files) / sizeof(files[0]), net.host,
                                              esp_app_get_description()->version, (char *)out, size));
}

/* GET /api/settings (spec §10.3): the file's settings, and which keys are set, never the keys. */
static void get_settings(uint8_t *out, size_t size, webui_reply_t *reply)
{
    EXT_RAM_BSS_ATTR static char text[SETTINGS_FILE_MAX];
    cJSON *o = app_ui_settings_json(text, sizeof(text)) > 0 ? cJSON_Parse(text) : NULL;
    if (!cJSON_IsObject(o)) {
        cJSON_Delete(o);
        reply_error(reply, out, size, 500, "the settings don't print");
        return;
    }
    cJSON *keys = cJSON_AddObjectToObject(cJSON_GetObjectItemCaseSensitive(o, "solar"), "keys");
    cJSON_AddBoolToObject(keys, "fs_key", app_secret_set(SETTINGS_SECRET_FS_KEY));
    cJSON_AddBoolToObject(keys, "solcast_key", app_secret_set(SETTINGS_SECRET_SOLCAST_KEY));
    cJSON_AddNumberToObject(keys, "solcast_sites", app_secret_set(SETTINGS_SECRET_SOLCAST_SITE1) +
                                                       app_secret_set(SETTINGS_SECRET_SOLCAST_SITE2));
    cJSON_AddBoolToObject(cJSON_AddObjectToObject(cJSON_GetObjectItemCaseSensitive(o, "pc"), "keys"), "token",
                          app_secret_set(SETTINGS_SECRET_PC_TOKEN)); /* M7 */
    keys = cJSON_AddObjectToObject(cJSON_GetObjectItemCaseSensitive(o, "energy"), "keys");
    cJSON_AddBoolToObject(keys, "solax_token", app_secret_set(SETTINGS_SECRET_SOLAX_TOKEN));
    cJSON_AddBoolToObject(keys, "solax_sn", app_secret_set(SETTINGS_SECRET_SOLAX_SN));
    cJSON_AddBoolToObject(keys, "solax_client_id", app_secret_set(SETTINGS_SECRET_SOLAX_CLIENT_ID));
    cJSON_AddBoolToObject(keys, "solax_client_secret", app_secret_set(SETTINGS_SECRET_SOLAX_CLIENT_SECRET));
    keys = cJSON_AddObjectToObject(cJSON_GetObjectItemCaseSensitive(o, "mqtt"), "keys");
    cJSON_AddBoolToObject(keys, "password", app_secret_set(SETTINGS_SECRET_MQTT_PASS)); /* never the password */
    reply_cjson(reply, out, size, o);
}

/* PATCH /api/settings (spec §10.3, §14.3): the keys to NVS `secrets`, the rest merged into the file; a second
 * Forecast.Solar plane without a key is refused (spec §11.5). */
static void patch_settings(const char *body, uint8_t *out, size_t size, webui_reply_t *reply)
{
    EXT_RAM_BSS_ATTR static char clean[SETTINGS_FILE_MAX], base[SETTINGS_FILE_MAX], merged[SETTINGS_FILE_MAX];
    EXT_RAM_BSS_ATTR static settings_secrets_t secrets;
    EXT_RAM_BSS_ATTR static settings_t next;
    char err[112] = "the settings don't fit";
    bool ok = settings_take_secrets(body, clean, sizeof(clean), &secrets, err, sizeof(err)) > 0 &&
              app_ui_settings_json(base, sizeof(base)) > 0 &&
              settings_patch(base, clean, merged, sizeof(merged), err, sizeof(err)) > 0 &&
              settings_from_json(merged, app_settings(), &next, err, sizeof(err));
    bool fs_key = secrets.given[SETTINGS_SECRET_FS_KEY] ? secrets.value[SETTINGS_SECRET_FS_KEY][0] != '\0'
                                                         : app_secret_set(SETTINGS_SECRET_FS_KEY);
    ok = ok && settings_check_solar(&next, fs_key, err, sizeof(err)) &&
         app_ui_patch_settings(clean, err, sizeof(err)) == ESP_OK;
    esp_err_t saved = ok ? app_secrets_apply(&secrets) : ESP_OK;
    bool broker_pass = secrets.given[SETTINGS_SECRET_MQTT_PASS];
    memset(&secrets, 0, sizeof(secrets)); /* the keys stay in NVS alone */
    if (!ok) {
        reply_error(reply, out, size, 400, err);
    } else if (saved != ESP_OK) {
        reply_error(reply, out, size, 500, "the keys weren't saved");
    } else {
        if (broker_pass) {
            app_mqtt_password_changed(); /* a kept connection logs in again with it (M8) */
        }
        get_settings(out, size, reply);
    }
}

/* POST /api/restore: every file is checked before any is replaced. */
static void restore(const char *body, uint8_t *out, size_t size, webui_reply_t *reply)
{
    EXT_RAM_BSS_ATTR static char buf[WEBUI_BODY_MAX];
    EXT_RAM_BSS_ATTR static ui_presets_t presets;
    EXT_RAM_BSS_ATTR static ha_fields_t fields;
    backup_file_t files[8];
    char err[UI_PRESET_ERR_LEN + 24]; /* a file's name before its reason: "mqtt_fields.json: " the longest (M8) */
    int n = backup_split(body, files, 8, buf, sizeof(buf), err, sizeof(err));
    if (n < 0) {
        reply_error(reply, out, size, 400, err);
        return;
    }
    const char *settings = NULL, *presets_text = NULL, *fields_text = NULL;
    cJSON *skipped = cJSON_CreateArray();
    for (int i = 0; i < n; i++) {
        if (strcmp(files[i].name, "settings.json") == 0) {
            settings = files[i].text;
        } else if (strcmp(files[i].name, "presets.json") == 0) {
            presets_text = files[i].text;
        } else if (strcmp(files[i].name, "mqtt_fields.json") == 0) {
            fields_text = files[i].text;
        } else {
            cJSON_AddItemToArray(skipped, cJSON_CreateString(files[i].name)); /* from a later firmware */
        }
    }
    char why[UI_PRESET_ERR_LEN];
    EXT_RAM_BSS_ATTR static char clean[SETTINGS_FILE_MAX];
    EXT_RAM_BSS_ATTR static settings_secrets_t dropped;
    EXT_RAM_BSS_ATTR static settings_t next;
    bool settings_ok = true;
    if (settings != NULL) { /* a key a bundle carries never reaches the file (spec §14.4) */
        settings_ok = settings_take_secrets(settings, clean, sizeof(clean), &dropped, why, sizeof(why)) > 0 &&
                      settings_from_json(clean, app_settings(), &next, why, sizeof(why));
        memset(&dropped, 0, sizeof(dropped));
        settings = clean;
    }
    if (!settings_ok) {
        snprintf(err, sizeof(err), "settings.json: %s", why);
    } else if (presets_text != NULL && !ui_presets_from_json(presets_text, &presets, why, sizeof(why))) {
        snprintf(err, sizeof(err), "presets.json: %s", why);
    } else if (fields_text != NULL && !ha_fields_from_json(fields_text, &fields, why, sizeof(why))) {
        snprintf(err, sizeof(err), "mqtt_fields.json: %s", why);
    } else {
        err[0] = '\0';
    }
    if (err[0] != '\0') {
        cJSON_Delete(skipped);
        reply_error(reply, out, size, 400, err);
        return;
    }
    esp_err_t e = settings != NULL ? app_ui_replace_settings(settings, why, sizeof(why)) : ESP_OK;
    if (e == ESP_OK && presets_text != NULL) {
        e = app_ui_replace_presets(&presets);
    }
    if (e == ESP_OK && fields_text != NULL) {
        e = app_mqtt_replace_fields(&fields);
    }
    if (e != ESP_OK) {
        cJSON_Delete(skipped);
        reply_error(reply, out, size, 500, "saving failed; some files may be restored");
        return;
    }
    ESP_LOGI(TAG, "restored %d file(s)", n - cJSON_GetArraySize(skipped));
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    cJSON_AddItemToObject(o, "skipped", skipped);
    cJSON *notes = cJSON_AddArrayToObject(o, "notes"); /* what waits: keys never come with a bundle (spec §14.4) */
    if (settings != NULL && !settings_check_solar(&next, app_secret_set(SETTINGS_SECRET_FS_KEY), why, sizeof(why))) {
        char note[sizeof(why) + 56]; /* the reason and the 52 characters after it */
        snprintf(note, sizeof(note), "%s: the forecast uses the first plane until one is set", why);
        cJSON_AddItemToArray(notes, cJSON_CreateString(note));
    }
    reply_cjson(reply, out, size, o);
}

void app_web_api(const char *method, const char *path, const char *query, const char *body, uint8_t *out,
                 size_t size, webui_reply_t *reply)
{
    EXT_RAM_BSS_ATTR static ui_presets_t presets;
    EXT_RAM_BSS_ATTR static ha_fields_t mqtt_fields;
    char err[UI_PRESET_ERR_LEN]; /* a preset's reason, or mqtt_fields.json's (up to 95 bytes, M8) */
    bool get = strcmp(method, "GET") == 0;
    if (strcmp(path, "/api/status") == 0 && get) {
        get_status(out, size, reply);
    } else if (strcmp(path, "/api/settings") == 0 && get) {
        get_settings(out, size, reply);
    } else if (strcmp(path, "/api/settings") == 0 && strcmp(method, "PATCH") == 0) {
        patch_settings(body, out, size, reply);
    } else if (strcmp(path, "/api/layouts") == 0 && get) {
        reply_text(reply, out, size, ui_catalog_layouts_json((char *)out, size));
    } else if (strcmp(path, "/api/fields") == 0 && get) {
        ui_context_t ctx;
        app_ui_context(&ctx);
        reply_text(reply, out, size, ui_catalog_fields_json(&ctx, (char *)out, size));
    } else if (strcmp(path, "/api/presets") == 0 && get) {
        reply_text(reply, out, size, ui_presets_to_json(app_presets(), (char *)out, size));
    } else if (strcmp(path, "/api/presets") == 0 && strcmp(method, "PUT") == 0) {
        if (!ui_presets_from_json(body, &presets, err, sizeof(err))) {
            reply_error(reply, out, size, 400, err);
        } else if (app_ui_replace_presets(&presets) != ESP_OK) {
            reply_error(reply, out, size, 500, "presets.json wasn't saved");
        } else {
            reply_text(reply, out, size, ui_presets_to_json(app_presets(), (char *)out, size));
        }
    } else if (strcmp(path, "/api/preview.bmp") == 0 && (get || strcmp(method, "POST") == 0)) {
        preview(method, query, body, out, size, reply);
    } else if (strcmp(path, "/api/screenshot.bmp") == 0 && get) {
        reply_bmp(display_fb(), out, size, reply);
    } else if (strcmp(path, "/api/time") == 0 && strcmp(method, "POST") == 0) {
        set_time(body, out, size, reply);
    } else if (strcmp(path, "/api/battery/learn") == 0 && strcmp(method, "POST") == 0) {
        learn(body, out, size, reply);
    } else if (strcmp(path, "/api/sync") == 0 && strcmp(method, "POST") == 0 && body_step(body) != NULL) {
        sync_alone(body_step(body), out, size, reply); /* D49: one step on its own */
    } else if (strcmp(path, "/api/sync") == 0 && strcmp(method, "POST") == 0) { /* spec §10.3, M5 */
        esp_err_t e = app_sync_now();
        if (e == ESP_OK) {
            reply_text(reply, out, size, (size_t)snprintf((char *)out, size, "{\"started\":true}"));
            reply->status = 202; /* the page follows it in GET /api/status */
        } else {
            reply_error(reply, out, size, 409,
                        e == ESP_ERR_NOT_FOUND       ? "no Wi-Fi network is saved"
                        : e == ESP_ERR_INVALID_STATE ? "not now: a sync runs, the battery is critical, or the device "
                                                       "is on its own network only"
                                                     : "the sync didn't start");
        }
    } else if (strcmp(path, "/api/solar/check") == 0 && strcmp(method, "POST") == 0) { /* spec §10.3, M6d */
        esp_err_t e = app_sync_check();
        if (e == ESP_OK) {
            reply_text(reply, out, size, (size_t)snprintf((char *)out, size, "{\"started\":true}"));
            reply->status = 202; /* the page follows it in GET /api/status */
        } else {
            reply_error(reply, out, size, 409,
                        e == ESP_ERR_NOT_FOUND       ? "no Wi-Fi network is saved"
                        : e == ESP_ERR_INVALID_ARG   ? "nothing to check: the forecast and the house's energy are off"
                        : e == ESP_ERR_INVALID_STATE ? "not now: a sync runs, the battery is critical, or the device "
                                                       "is on its own network only"
                                                     : "the check didn't start");
        }
    } else if (strcmp(path, "/api/pc") == 0 && get) { /* spec §10.3, M7 */
        pc_state(out, size, reply);
    } else if (strcmp(path, "/api/pc/test") == 0 && strcmp(method, "POST") == 0) {
        esp_err_t e = app_sync_pc_test();
        if (e == ESP_OK) {
            reply_text(reply, out, size, (size_t)snprintf((char *)out, size, "{\"started\":true}"));
            reply->status = 202; /* the page follows it in GET /api/pc */
        } else {
            reply_error(reply, out, size, 409,
                        e == ESP_ERR_NOT_FOUND       ? "no Wi-Fi network is saved"
                        : e == ESP_ERR_INVALID_ARG   ? "nothing to test: PC stats are off or the PC has no address"
                        : e == ESP_ERR_INVALID_STATE ? "not now: a sync runs, the battery is critical, or the device "
                                                       "is on its own network only"
                                                     : "the test didn't start");
        }
    } else if (strcmp(path, "/api/mqtt_fields") == 0 && get) { /* spec §10.3, M8 */
        reply_text(reply, out, size, app_mqtt_fields_json((char *)out, size));
    } else if (strcmp(path, "/api/mqtt_fields_ha") == 0 && get) { /* spec §12.12, D48: read-only, HA sends it */
        reply_text(reply, out, size, app_mqtt_ha_json((char *)out, size));
    } else if (strcmp(path, "/api/mqtt_fields") == 0 && strcmp(method, "PUT") == 0) {
        if (!ha_fields_from_json(body, &mqtt_fields, err, sizeof(err))) {
            reply_error(reply, out, size, 400, err);
        } else if (app_mqtt_replace_fields(&mqtt_fields) != ESP_OK) {
            reply_error(reply, out, size, 500, "mqtt_fields.json wasn't saved");
        } else {
            reply_text(reply, out, size, app_mqtt_fields_json((char *)out, size));
        }
    } else if (strcmp(path, "/api/mqtt/test") == 0 && strcmp(method, "POST") == 0) {
        esp_err_t e = app_mqtt_test();
        if (e == ESP_OK) {
            reply_text(reply, out, size, (size_t)snprintf((char *)out, size, "{\"started\":true}"));
            reply->status = 202; /* the page follows it in GET /api/status */
        } else {
            reply_error(reply, out, size, 409,
                        e == ESP_ERR_INVALID_ARG     ? "save the broker's host first"
                        : e == ESP_ERR_INVALID_STATE ? "the device is on its own network only: it reaches the broker "
                                                       "from yours"
                                                     : "the test didn't start");
        }
    } else if (strcmp(path, "/api/backup") == 0 && get) {
        backup(out, size, reply);
    } else if (strcmp(path, "/api/restore") == 0 && strcmp(method, "POST") == 0) {
        restore(body, out, size, reply);
    } else {
        reply_error(reply, out, size, 404, "no such API");
    }
}
