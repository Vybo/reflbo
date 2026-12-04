#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app_internal.h"
#include "diag.h"
#include "esp_console.h"
#include "esp_log.h"
#include "lang.h"
#include "netmgr.h"
#include "timekeeping.h"
#include "ui_fields.h"
#include "ui_layout.h"
#include "util_time.h"

/* `field`, `preset` and the others (spec §15): inspect the dashboard and inject test data on the device. */

static const char *TAG = "app_cmds";

static int usage(const char *text)
{
    printf("usage: %s\n", text);
    return 1;
}

static void print_value(const char *id, const ui_value_t *v)
{
    const char *state = v->state == UI_VALUE_FRESH ? "fresh" : v->state == UI_VALUE_STALE ? "stale" : "missing";
    printf("%-13s %-7s %s%s%s", id, state, v->text, v->unit[0] ? " " : "", v->unit);
    if (v->extra[0]) {
        printf(" (%s)", v->extra);
    }
    if (v->state == UI_VALUE_STALE) {
        printf(", %lu s old", (unsigned long)v->age_s);
    }
    if (v->trend) {
        printf(", %s", v->trend > 0 ? "rising" : "falling");
    }
    printf("\n");
}

static void print_field(const ui_context_t *ctx, ui_field_id_t field)
{
    ui_value_t v;
    ui_resolve(ctx, field, &v);
    print_value(ui_field_info(field)->id, &v);
}

/* mqtt.<key> (spec §12.5): store entry `i`, whether a preset shows it or not. */
static void print_mqtt(const ui_context_t *ctx, int i)
{
    ui_value_t v = { 0 };
    ui_mqtt_value(ctx, i, &v);
    char id[8 + HA_KEY_LEN];
    snprintf(id, sizeof(id), "mqtt.%s", ctx->mqtt->entry[i].key);
    print_value(id, &v);
}

/* The words from argv[from] on, one space between them: a message or a text value needs no quotes. */
static void join_args(int argc, char **argv, int from, char *out, size_t size)
{
    size_t at = 0;
    out[0] = '\0';
    for (int i = from; i < argc && at < size; i++) {
        at += (size_t)snprintf(out + at, size - at, "%s%s", i > from ? " " : "", argv[i]);
    }
}

/* `field get|set|clear mqtt.<key>`: a value as its topic would bring it (spec §15). */
static int mqtt_field(ui_context_t *ctx, int argc, char **argv, const char *usage_text)
{
    const char *key = argv[2] + 5;
    int i = ha_store_find(ctx->mqtt, key);
    if (i < 0) {
        printf("field: no MQTT field \"%s\" (see `mqtt status`)\n", key);
        return 1;
    }
    if (argc == 3 && strcmp(argv[1], "get") == 0) {
        print_mqtt(ctx, i);
        return 0;
    }
    if (argc >= 4 && strcmp(argv[1], "set") == 0) {
        char text[256], err[80];
        join_args(argc, argv, 3, text, sizeof(text));
        if (!app_mqtt_set_value(key, text, err, sizeof(err))) {
            printf("field: %s\n", err);
            return 1;
        }
    } else if (argc == 3 && strcmp(argv[1], "clear") == 0) {
        app_mqtt_clear_value(key);
    } else {
        return usage(usage_text);
    }
    app_ui_render();
    app_ui_context(ctx);
    print_mqtt(ctx, i);
    return 0;
}

/* Datastore units per console unit: 0.01 °C, 0.01 %, %, 0.1 d. */
static int scale(ds_field_t field)
{
    return field == DS_BAT_LEVEL ? 1 : field == DS_BAT_DAYS ? 10 : 100;
}

static int field_body(int argc, char **argv)
{
    static const char *const k_usage = "field list | field get <id> | field set <id> <value> | field clear <id>";
    ui_context_t ctx;
    app_ui_context(&ctx);
    if (argc == 2 && strcmp(argv[1], "list") == 0) {
        for (int f = UI_FIELD_NONE + 1; f < UI_FIELD_COUNT; f++) {
            print_field(&ctx, (ui_field_id_t)f);
        }
        for (int i = 0; i < ctx.mqtt->count; i++) {
            print_mqtt(&ctx, i);
        }
        return 0;
    }
    if (argc < 3) {
        return usage(k_usage);
    }
    if (strncmp(argv[2], "mqtt.", 5) == 0) {
        return mqtt_field(&ctx, argc, argv, k_usage);
    }
    ui_field_id_t field = ui_field_by_name(argv[2]);
    if (field == UI_FIELD_NONE) {
        printf("field: no field \"%s\" (see `field list`)\n", argv[2]);
        return 1;
    }
    if (argc == 3 && strcmp(argv[1], "get") == 0) {
        print_field(&ctx, field);
        return 0;
    }
    if (field == UI_FIELD_HA_MESSAGE && argc >= 3 && (strcmp(argv[1], "set") == 0 || strcmp(argv[1], "clear") == 0)) {
        char text[256] = ""; /* spec §12.7: as Home Assistant's would come, a banner too */
        if (strcmp(argv[1], "set") == 0) {
            join_args(argc, argv, 3, text, sizeof(text));
        }
        app_mqtt_set_message(text);
        app_ui_render();
        app_ui_context(&ctx);
        print_field(&ctx, field);
        return 0;
    }
    int ds_field = ui_field_info(field)->ds_field;
    bool set = argc == 4 && strcmp(argv[1], "set") == 0;
    bool clear = argc == 3 && strcmp(argv[1], "clear") == 0;
    if (!set && !clear) {
        return usage(k_usage);
    }
    if (ds_field < 0) {
        printf("field: %s follows the clock and can't be set\n", argv[2]);
        return 1;
    }
    if (set) {
        char *end;
        double value = strtod(argv[3], &end);
        if (end == argv[3] || *end != '\0' || !(value >= -100000.0 && value <= 100000.0)) { /* NaN and inf too */
            return usage(k_usage);
        }
        long scaled = (long)(value * scale((ds_field_t)ds_field) + (value < 0 ? -0.5 : 0.5));
        ds_set(app_ds(), (ds_field_t)ds_field, (int32_t)scaled, ctx.now);
    } else {
        ds_clear(app_ds(), (ds_field_t)ds_field);
    }
    app_ui_render();
    app_ui_context(&ctx);
    print_field(&ctx, field);
    return 0;
}

/* A preset's cycle window and whether it is open now (spec §5.4, §15, D41); nothing without one. */
static void print_window(const ui_preset_t *pr)
{
    if (pr->window.days == 0) {
        return;
    }
    const settings_t *set = app_settings();
    char text[48], state[48];
    ui_window_text(&pr->window, text, sizeof(text));
    ui_window_state_text(&pr->window, timekeeping_valid() ? time(NULL) : 0, set->lat_e4, set->lon_e4, state,
                         sizeof(state));
    printf("    window %s: %s\n", text, state);
}

static int preset_body(int argc, char **argv)
{
    static const char *const k_usage = "preset list | preset set <id> | preset window <id> <from> <until> [days] | "
                                       "preset window <id> off  (from, until: HH:MM, sunrise or sunset, +-1-180 "
                                       "minutes; days: bit 0 Monday, default 127)";
    ui_presets_t *p = app_presets();
    if (argc == 2 && strcmp(argv[1], "list") == 0) {
        for (int i = 0; i < p->count; i++) {
            const ui_preset_t *pr = &p->presets[i];
            printf("%c %-15s %-23s %-8s%s\n", i == p->active ? '*' : ' ', pr->id, pr->name,
                   ui_layout((ui_layout_id_t)pr->layout)->id, pr->in_cycle ? "" : " (not in the cycle)");
            print_window(pr);
        }
        printf("auto-cycle %s, every %u s\n", p->cycle_enabled ? "on" : "off", (unsigned)p->cycle_interval_s);
        return 0;
    }
    if (argc == 3 && strcmp(argv[1], "set") == 0) {
        int index = ui_presets_find(p, argv[2]);
        if (index < 0) {
            printf("preset: no preset \"%s\" (see `preset list`)\n", argv[2]);
            return 1;
        }
        app_ui_select(index, true);
        printf("preset: %s\n", p->presets[index].id);
        return 0;
    }
    if ((argc == 4 || argc == 5 || argc == 6) && strcmp(argv[1], "window") == 0) {
        int index = ui_presets_find(p, argv[2]);
        if (index < 0) {
            printf("preset: no preset \"%s\" (see `preset list`)\n", argv[2]);
            return 1;
        }
        ui_preset_t *pr = &p->presets[index];
        if (argc == 4 && strcmp(argv[3], "off") == 0) {
            pr->window = (ui_window_t){ 0 };
        } else if (argc >= 5) {
            char *end = NULL;
            long days = argc == 6 ? strtol(argv[5], &end, 0) : 0x7F;
            if (argc == 6 && (*end != '\0' || days < 0 || days > 0x7F)) {
                days = -1; /* ui_window_make() names the rule */
            }
            char why[96];
            if (!ui_window_make(argv[3], argv[4], (int)days, &pr->window, why, sizeof(why))) {
                printf("preset: %s\n", why);
                return 1;
            }
        } else {
            return usage(k_usage);
        }
        app_ui_save_presets(); /* as the web page saves it (spec §15) */
        if (pr->window.days == 0) {
            printf("preset: %s has no window: always in the cycle\n", pr->id);
        } else {
            printf("preset: %s\n", pr->id);
            print_window(pr);
        }
        return 0;
    }
    return usage(k_usage);
}

/* `mqtt status` (spec §15). */
static int mqtt_body(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "status") == 0) {
        app_mqtt_print_status();
        return 0;
    }
    return usage("mqtt status");
}

static int cmd_mqtt(int argc, char **argv)
{
    return diag_on_owner(mqtt_body, argc, argv);
}

static int cmd_field(int argc, char **argv)
{
    return diag_on_owner(field_body, argc, argv);
}

static int cmd_preset(int argc, char **argv)
{
    return diag_on_owner(preset_body, argc, argv);
}

/* `night <minutes>` (spec §9.1): night sleep now, for measuring what it saves. */
static int night_body(int argc, char **argv)
{
    static const char *const k_usage = "night <minutes, 1-1440>";
    char *end;
    long minutes = argc == 2 ? strtol(argv[1], &end, 10) : 0;
    if (argc != 2 || *end != '\0' || minutes < 1 || minutes > 1440) {
        return usage(k_usage);
    }
    time_t until = time(NULL) + minutes * 60;
    until += (60 - until % 60) % 60; /* the RTC alarm fires on whole minutes */
    struct tm local;
    localtime_r(&until, &local);
    char text[48];
    snprintf(text, sizeof(text), "%s %02d:%02d", lang_str(lang_get(app_settings()->language), LS_T_NIGHT_UNTIL),
             local.tm_hour, local.tm_min);
    app_ui_start_night(until);
    app_ui_toast(text);
    printf("night: until %02d:%02d local; the board sleeps in 3 s, even while a PC is attached, and the console "
           "drops\n",
           local.tm_hour, local.tm_min);
    return 0;
}

static int cmd_night(int argc, char **argv)
{
    return diag_on_owner(night_body, argc, argv);
}

/* "22:30" -> minutes after midnight, or -1. */
static int parse_hhmm(const char *s)
{
    int h, m;
    char tail;
    if (strlen(s) != 5 || sscanf(s, "%2d:%2d%c", &h, &m, &tail) != 2 || h < 0 || h > 23 || m < 0 || m > 59) {
        return -1;
    }
    return h * 60 + m;
}

static void print_schedule(const ui_presets_t *p)
{
    printf("schedule %s, %d of %d entries\n", p->schedule.enabled ? "on" : "off", p->schedule.count, UI_SCHEDULE_MAX);
    for (int i = 0; i < p->schedule.count; i++) {
        const ui_schedule_entry_t *e = &p->schedule.entries[i];
        printf("%d: %02d:%02d days 0x%02x ", i + 1, e->at_min / 60, e->at_min % 60, e->days);
        if (e->action == UI_SCHED_NIGHT) {
            printf("night until %02d:%02d\n", e->until_min / 60, e->until_min % 60);
        } else {
            printf("preset %s\n", p->presets[e->preset].id);
        }
    }
}

/* `schedule` (spec §5.7: until the M4 web UI, presets.json or the console sets the entries). */
static int schedule_body(int argc, char **argv)
{
    static const char *const k_usage = "schedule list | on | off | clear | add <HH:MM> preset <id> [days] | "
                                       "add <HH:MM> night <HH:MM> [days]  (days: bit 0 Monday, default 127)";
    ui_presets_t *p = app_presets();
    if (argc == 2 && strcmp(argv[1], "list") == 0) {
        print_schedule(p);
        return 0;
    }
    if (argc == 2 && (strcmp(argv[1], "on") == 0 || strcmp(argv[1], "off") == 0)) {
        p->schedule.enabled = strcmp(argv[1], "on") == 0;
        app_state()->sched_checked = time(NULL);
    } else if (argc == 2 && strcmp(argv[1], "clear") == 0) {
        p->schedule.count = 0;
    } else if ((argc == 5 || argc == 6) && strcmp(argv[1], "add") == 0) {
        if (p->schedule.count >= UI_SCHEDULE_MAX) {
            printf("schedule: full (%d entries)\n", UI_SCHEDULE_MAX);
            return 1;
        }
        ui_schedule_entry_t e = { .days = 0x7F };
        int at = parse_hhmm(argv[2]);
        char *end = NULL;
        long days = argc == 6 ? strtol(argv[5], &end, 0) : 0x7F;
        if (at < 0 || (argc == 6 && (*end != '\0' || days < 0 || days > 0x7F))) {
            return usage(k_usage);
        }
        e.at_min = (uint16_t)at;
        e.days = (uint8_t)days;
        if (strcmp(argv[3], "preset") == 0) {
            int index = ui_presets_find(p, argv[4]);
            if (index < 0) {
                printf("schedule: no preset \"%s\" (see `preset list`)\n", argv[4]);
                return 1;
            }
            e.action = UI_SCHED_PRESET;
            e.preset = (uint8_t)index;
        } else if (strcmp(argv[3], "night") == 0 && parse_hhmm(argv[4]) >= 0) {
            if (parse_hhmm(argv[4]) == at) {
                printf("schedule: a night must end at another time than it starts\n");
                return 1;
            }
            e.action = UI_SCHED_NIGHT;
            e.until_min = (uint16_t)parse_hhmm(argv[4]);
        } else {
            return usage(k_usage);
        }
        p->schedule.entries[p->schedule.count++] = e;
    } else {
        return usage(k_usage);
    }
    if (app_ui_save_presets() != ESP_OK) {
        printf("schedule: changed for this session, not saved\n");
    }
    print_schedule(p);
    return 0;
}

static int cmd_schedule(int argc, char **argv)
{
    return diag_on_owner(schedule_body, argc, argv);
}

/* `wifi status | scan` (spec §15). netmgr is thread-safe: this runs on the console task, so a
 * scan doesn't hold up the app task. */
static int cmd_wifi(int argc, char **argv)
{
    static const char *const k_usage = "wifi status | wifi scan  (Wi-Fi is on in config mode: `btn boot long`)";
    if (app_net_init() != ESP_OK) {
        printf("wifi: the Wi-Fi manager didn't start\n");
        return 1;
    }
    if (argc == 2 && strcmp(argv[1], "status") == 0) {
        static netmgr_status_t st;
        static netmgr_list_t saved;
        static const char *const k_states[] = { "off", "joining", "on a network", "AP only" };
        netmgr_status(&st);
        netmgr_networks(&saved);
        printf("state %s%s\n", k_states[st.state], st.ap_on && st.state != NETMGR_AP ? ", AP too" : "");
        if (st.state == NETMGR_STATION) {
            printf("network \"%s\", %s, %d dBm\n", st.ssid, st.ip[0] ? st.ip : "no address yet", st.rssi);
        }
        if (st.ap_on) {
            printf("AP %s, %u client(s)\n", st.ap_ssid, st.ap_clients);
        }
        printf("host %s.local\n", st.host);
        printf("%d saved network(s)%s", saved.count, saved.count ? ":" : "");
        for (int i = 0; i < saved.count; i++) {
            printf(" \"%s\"", saved.nets[i].ssid);
        }
        printf("\n");
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "scan") == 0) {
        static netmgr_ap_t aps[NETMGR_SCAN_MAX];
        int n = netmgr_scan(aps, NETMGR_SCAN_MAX);
        if (n == 0) {
            printf("wifi: nothing found; Wi-Fi is on only in config mode\n");
        }
        for (int i = 0; i < n; i++) {
            printf("%4d dBm %s %s\n", aps[i].rssi, aps[i].open ? "open" : "WPA ", aps[i].ssid);
        }
        return 0;
    }
    return usage(k_usage);
}

static void print_time(const char *label, time_t t)
{
    if (t == 0) {
        printf("%s none\n", label);
        return;
    }
    struct tm local;
    localtime_r(&t, &local);
    char text[32];
    strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local);
    printf("%s %s\n", label, text);
}

/* `sync now | status` (spec §15). */
static int sync_body(int argc, char **argv)
{
    static const char *const k_usage = "sync now [<step>] | sync status";
    if (argc == 3 && strcmp(argv[1], "now") == 0) { /* D49: one step on its own */
        sync_step_t step = sync_step_from_name(argv[2]);
        const char *why = step == SYNC_STEP_COUNT ? "no such step: time, weather, air, radar, solar, energy, pc or mqtt"
                                                  : NULL;
        esp_err_t err = why != NULL ? ESP_ERR_INVALID_ARG : app_sync_alone(step, &why);
        printf("sync: %s%s\n", err == ESP_OK ? argv[2] : "",
               err == ESP_OK                  ? " alone started; `sync status` follows it"
               : err == ESP_ERR_INVALID_ARG   ? why
               : err == ESP_ERR_NOT_FOUND     ? "no Wi-Fi network saved"
               : err == ESP_ERR_INVALID_STATE ? "one runs already, the battery is critical, or the device is on its own "
                                                "network only"
                                              : esp_err_to_name(err));
        return err == ESP_OK ? 0 : 1;
    }
    if (argc == 2 && strcmp(argv[1], "now") == 0) {
        esp_err_t err = app_sync_now();
        printf("sync: %s\n", err == ESP_OK                  ? "started; `sync status` follows it"
                              : err == ESP_ERR_NOT_FOUND     ? "no Wi-Fi network saved"
                              : err == ESP_ERR_INVALID_STATE ? "one runs already, or the battery is critical"
                                                             : esp_err_to_name(err));
        return err == ESP_OK ? 0 : 1;
    }
    if (argc == 2 && strcmp(argv[1], "status") == 0) {
        static const char *const k_modes[] = { "times", "interval", "always", "manual" };
        const settings_t *s = app_settings();
        printf("mode %s", k_modes[s->sync_mode <= SETTINGS_SYNC_MANUAL ? s->sync_mode : 0]);
        if (s->sync_mode == SETTINGS_SYNC_TIMES) {
            for (int i = 0; i < s->sync_time_count; i++) {
                printf(" %02d:%02d", s->sync_times[i] / 60, s->sync_times[i] % 60);
            }
        } else if (s->sync_mode == SETTINGS_SYNC_INTERVAL) {
            printf(" every %u min", s->sync_interval_min);
        }
        printf("; quiet hours %02d:%02d-%02d:%02d %s; expected every %lu s\n", s->quiet_from / 60, s->quiet_from % 60,
               s->quiet_to / 60, s->quiet_to % 60, s->quiet ? "on" : "off", (unsigned long)app_sync_expected_s());
        const app_sync_state_t *st = &app_state()->sync;
        if (app_sync_alone_running() >= 0) {
            printf("running: %s alone\n", sync_step_name((sync_step_t)app_sync_alone_running()));
        } else if (app_sync_active()) {
            printf("running: %s%s\n", app_sync_refreshing() ? "radar refresh, " : "",
                   sync_running() ? sync_step_name(sync_step()) : "applying its report");
        }
        print_time("last", st->last_at);
        print_time("last ok", st->ok_at);
        if (st->last_at != 0) {
            static const char *const k_results[] = { "skipped", "ok", "failed", "kept" };
            for (int i = 0; i < SYNC_STEP_COUNT; i++) {
                printf("  %-8s %s%s%s\n", sync_step_name((sync_step_t)i),
                       k_results[st->last_result[i] <= SYNC_STEP_KEPT ? st->last_result[i] : 0],
                       st->last_detail[i][0] != '\0' ? ": " : "", st->last_detail[i]);
            }
        }
        for (int i = 0; i < SYNC_STEP_COUNT; i++) { /* D49: the runs alone since boot */
            const app_sync_alone_t *a = app_sync_alone_last((sync_step_t)i);
            if (a->at != 0) {
                static const char *const k_alone[] = { "skipped", "ok", "failed", "kept" };
                struct tm tm;
                time_t at = (time_t)a->at;
                localtime_r(&at, &tm);
                printf("  %-8s alone %s%s%s at %02d:%02d\n", sync_step_name((sync_step_t)i),
                       k_alone[a->result <= SYNC_STEP_KEPT ? a->result : 0], a->detail[0] ? ": " : "", a->detail,
                       tm.tm_hour, tm.tm_min);
            }
        }
        print_time(st->due.retry ? "next (a retry)" : "next", st->due.at);
        return 0;
    }
    return usage(k_usage);
}

/* `history status | save` (D50, spec §5.3, §15): the charts' history and its files. */
static int history_body(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "save") == 0) {
        printf("history: %d series saved\n", app_history_save());
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "status") == 0) {
        app_history_status();
        return 0;
    }
    return usage("history status | history save");
}

static int cmd_history(int argc, char **argv)
{
    return diag_on_owner(history_body, argc, argv);
}

static int cmd_sync(int argc, char **argv)
{
    return diag_on_owner(sync_body, argc, argv);
}

/* `pc status | demo on | demo off` (spec §12a.4, §15, M7): never the token. */
static int pc_body(int argc, char **argv)
{
    static const char *const k_usage = "pc status | pc demo on | pc demo off";
    if (argc == 3 && strcmp(argv[1], "demo") == 0 && (strcmp(argv[2], "on") == 0 || strcmp(argv[2], "off") == 0)) {
        app_pc_demo(strcmp(argv[2], "on") == 0);
        printf("pc: the sample PC %s\n", strcmp(argv[2], "on") == 0 ? "shows" : "is gone");
        return 0;
    }
    if (argc != 2 || strcmp(argv[1], "status") != 0) {
        return usage(k_usage);
    }
    const settings_t *set = app_settings();
    app_pc_status_t s;
    app_pc_status(&s);
    char state[48];
    app_pc_state_text(state, sizeof(state));
    printf("pc: %s, %s:%u every %u ms, token %s\n", set->pc_enabled ? "on" : "off",
           set->pc_host[0] ? set->pc_host : "(no address)", set->pc_port, set->pc_interval_ms,
           app_secret_set(SETTINGS_SECRET_PC_TOKEN) ? "set" : "not set");
    printf("  session: %s%s%s\n", state, s.session && s.connected ? ", connected" : "",
           s.set_always ? ", switched to always" : "");
    if (s.session) {
        printf("  preset %s, HWiNFO %s, %u readings, the last %lu ms ago\n", s.preset[0] ? s.preset : "(none)",
               pc_hwinfo_name(s.hwinfo), s.readings, (unsigned long)s.age_ms);
    } else {
        printf("  catalogue: %u readings%s\n", s.readings, s.readings ? " (cached)" : "");
    }
    if (s.why[0]) {
        printf("  last trouble: %s\n", s.why);
    }
    const app_sync_state_t *sync = &app_state()->sync;
    static const char *const k_results[] = { "not run", "ok", "failed", "kept" };
    uint8_t r = sync->last_result[SYNC_STEP_PC];
    printf("  last PC step: %s%s%s\n", k_results[r < 4 ? r : 0], sync->last_detail[SYNC_STEP_PC][0] ? ": " : "",
           sync->last_detail[SYNC_STEP_PC]);
    print_time("  last session ended", s.since);
    return 0;
}

static int cmd_pc(int argc, char **argv)
{
    return diag_on_owner(pc_body, argc, argv);
}

/* `radar status | loop` (spec §15, M6). */
static int radar_body(int argc, char **argv)
{
    static const char *const k_usage = "radar status | radar loop";
    if (argc == 2 && strcmp(argv[1], "status") == 0) {
        app_radar_status_t r;
        app_radar_status(&r);
        printf("weather: %s, %u frame%s kept\n", r.source == RADAR_SOURCE_CHMU ? "ChMU" : "RainViewer", r.frames,
               r.frames == 1 ? "" : "s");
        print_time("  newest", (time_t)r.frame_at);
        print_time("  fetched", r.fetched_at);
        if (r.fetched_at != 0 && !r.ok) {
            printf("  failed: %s\n", r.detail);
        }
        app_flights_status_t f;
        app_flights_status(&f);
        printf("flights: %s, %u aircraft%s%s\n", f.on ? "polling" : "off", f.aircraft,
               f.failed ? ", the last poll failed: " : "", f.failed ? f.error : "");
        print_time("  updated", f.updated);
        if (f.routes_paused_until != 0) {
            print_time("  routes paused until", f.routes_paused_until); /* adsb.lol asked for it */
        }
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "loop") == 0) {
        const ui_presets_t *p = app_presets();
        if (p->presets[p->active].layout != UI_LAYOUT_RADAR) {
            printf("radar: the loop plays on the Radar layout\n");
            return 1;
        }
        bool ok = app_radar_loop_start();
        printf("radar: %s\n", ok ? "the loop plays" : "fewer than two frames: sync mode always keeps the hour");
        return ok ? 0 : 1;
    }
    return usage(k_usage);
}

static int cmd_radar(int argc, char **argv)
{
    return diag_on_owner(radar_body, argc, argv);
}

/* "18.4 kWh", or "-" for a day without one. */
static void print_wh(const char *label, uint32_t wh)
{
    if (wh == SOLAR_WH_NONE) {
        printf(" %s -", label);
    } else {
        uint32_t tenths = wh / 100 + (wh % 100 >= 50); /* rounded, as the panel shows it */
        printf(" %s %lu.%lu kWh", label, (unsigned long)(tenths / 10), (unsigned long)(tenths % 10));
    }
}

/* `solar status | demo on | demo off` (spec §15, M6d): never a key. */
static int solar_body(int argc, char **argv)
{
    static const char *const k_usage = "solar status | solar demo on | solar demo off";
    if (argc == 3 && strcmp(argv[1], "demo") == 0 && (strcmp(argv[2], "on") == 0 || strcmp(argv[2], "off") == 0)) {
        app_solar_demo(strcmp(argv[2], "on") == 0);
        app_ui_render();
        printf("solar: the sample day %s\n", strcmp(argv[2], "on") == 0 ? "shows" : "is gone");
        return 0;
    }
    if (argc != 2 || strcmp(argv[1], "status") != 0) {
        return usage(k_usage);
    }
    static const char *const k_sources[] = { "off", "open-meteo", "forecast-solar", "solcast" };
    const settings_t *set = app_settings();
    const app_solar_state_t *s = app_solar_state();
    printf("forecast: %s%s\n", k_sources[set->solar_source <= SETTINGS_SOLAR_SOLCAST ? set->solar_source : 0],
           s->demo ? " (the sample day shows)" : "");
    print_time("  fetched", (time_t)s->forecast.fetched);
    if (s->forecast.day != 0) {
        int y, m, d;
        util_civil_from_days(s->forecast.day, &y, &m, &d);
        printf("  from %04d-%02d-%02d:", y, m, d);
        print_wh("first", s->forecast.wh[0]);
        print_wh("next", s->forecast.wh[1]);
        print_wh("after", s->forecast.wh[2]);
        printf("\n");
    }
    print_time("  last step", (time_t)s->forecast_tried);
    if (s->forecast_kept[0] != '\0') {
        printf("  kept: %s\n", s->forecast_kept);
    }
    if (s->forecast_error[0] != '\0') {
        printf("  last call's error: %s\n", s->forecast_error);
    }
    if (set->solar_source == SETTINGS_SOLAR_SOLCAST) {
        print_time("  Solcast asked", (time_t)s->solcast_asked);
        printf("  its sites: %u\n", s->solcast_sites);
    }
    static const char *const k_energy[] = { "off", "solax", "solax-dev", "mqtt" };
    printf("energy: %s, battery %s\n", k_energy[set->energy_source <= SETTINGS_ENERGY_MQTT ? set->energy_source : 0],
           set->energy_battery == SETTINGS_BATTERY_ON ? "on" : set->energy_battery == SETTINGS_BATTERY_OFF ? "off"
                                                                                                          : "auto");
    const energy_reading_t *r = &s->reading;
    print_time("  reading", (time_t)r->at);
    if (r->at != 0) {
        printf("  solar %ld W, grid %ld W, home %ld W, battery %ld W at %d %%, inverter type %u\n", (long)r->pv_w,
               (long)r->grid_w, (long)r->load_w, (long)r->bat_w, r->soc, r->inverter);
        int32_t day = energy_reading_day(r);
        uint32_t out = energy_to_grid_wh(&s->day, r, day), in = energy_from_grid_wh(&s->day, r, day);
        printf("  its day:");
        print_wh("produced", r->yield_wh == ENERGY_WH_NONE ? SOLAR_WH_NONE : r->yield_wh);
        print_wh("to the grid", out == ENERGY_WH_NONE ? SOLAR_WH_NONE : out);
        print_wh("from it", in == ENERGY_WH_NONE ? SOLAR_WH_NONE : in);
        printf("\n");
        if (r->today) {
            printf("  its day's totals: the source's own\n");
        } else {
            print_time("  midnight's reading", (time_t)s->day.base_at);
        }
    }
    if (set->energy_source == SETTINGS_ENERGY_MQTT) { /* D40 */
        static const char *const k_names[SETTINGS_EM_COUNT] = { "solar",  "grid",     "home",    "battery",
                                                                "charge", "produced", "to grid", "from grid" };
        printf("  from MQTT:");
        for (int i = 0; i < SETTINGS_EM_COUNT; i++) {
            printf("%s %s %s", i > 0 ? "," : "", k_names[i], set->energy_mqtt[i][0] ? set->energy_mqtt[i] : "-");
        }
        printf("; + %s, battery + %s, counters %s\n", set->energy_grid_export ? "export" : "import",
               set->energy_bat_discharge ? "discharging" : "charging",
               set->energy_lifetime ? "since installation" : "today's");
    }
    if (set->energy_source == SETTINGS_ENERGY_SOLAX_DEV) {
        const energy_dev_site_t *site = &s->site;
        if (site->plant_id[0] != '\0') {
            printf("  plant %s (%s): inverter %s, battery %s, meter %s\n", site->plant_id,
                   site->business == 4 ? "commercial" : "residential", site->sn[0][0] ? site->sn[0] : "none",
                   site->sn[1][0] ? site->sn[1] : "none", site->sn[2][0] ? site->sn[2] : "none");
        } else {
            printf("  plant: not found yet\n");
        }
        print_time("  token until", (time_t)app_solar_dev_token_until()); /* never the token */
    }
    print_time("  last step", (time_t)s->energy_tried);
    if (s->energy_error[0] != '\0') {
        printf("  error: %s\n", s->energy_error);
    }
    return 0;
}

static int cmd_solar(int argc, char **argv)
{
    return diag_on_owner(solar_body, argc, argv);
}

/* `energy raw` (D37): the Developer API's last data replies, to check its fields and signs; never the token's. */
static int energy_body(int argc, char **argv)
{
    static const char *const k_names[SYNC_ENERGY_RAW_COUNT] = { "inverter", "battery", "meter", "statistics" };
    if (argc != 2 || strcmp(argv[1], "raw") != 0) {
        return usage("energy raw");
    }
    if (sync_running()) {
        printf("energy: a sync is running; ask again after it\n");
        return 1;
    }
    for (int i = 0; i < SYNC_ENERGY_RAW_COUNT; i++) {
        const char *raw = sync_energy_raw(i);
        printf("%s: %s\n", k_names[i], raw[0] != '\0' ? raw : "-");
    }
    return 0;
}

static int cmd_energy(int argc, char **argv)
{
    return diag_on_owner(energy_body, argc, argv);
}

void app_register_commands(void)
{
    const esp_console_cmd_t cmds[] = {
        { .command = "field", .help = "field list | get <id> | set <id> <value> | clear <id>", .func = &cmd_field },
        { .command = "preset", .help = "preset list | set <id> | window <id> <from> <until> [days] | window <id> off",
          .func = &cmd_preset },
        { .command = "night", .help = "night <minutes>: night sleep now (spec §9.1)", .func = &cmd_night },
        { .command = "schedule", .help = "schedule list | on | off | clear | add <HH:MM> preset <id> [days] | "
                                         "add <HH:MM> night <HH:MM> [days]", .func = &cmd_schedule },
        { .command = "wifi", .help = "wifi status | scan", .func = &cmd_wifi },
        { .command = "sync", .help = "sync now | status (spec §9.3)", .func = &cmd_sync },
        { .command = "history", .help = "history status | save: the charts' history in flash (D50)", .func = &cmd_history },
        { .command = "radar", .help = "radar status | loop (spec §11.2, §11.3)", .func = &cmd_radar },
        { .command = "solar", .help = "solar status | demo on | demo off (spec §11.5, §11.6)", .func = &cmd_solar },
        { .command = "energy", .help = "energy raw: SolaX's last replies (D37)", .func = &cmd_energy },
        { .command = "pc", .help = "pc status | demo on | demo off (spec §12a)", .func = &cmd_pc },
        { .command = "mqtt", .help = "mqtt status (spec §12)", .func = &cmd_mqtt },
    };
    for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        esp_err_t err = esp_console_cmd_register(&cmds[i]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "%s: %s", cmds[i].command, esp_err_to_name(err));
        }
    }
}
