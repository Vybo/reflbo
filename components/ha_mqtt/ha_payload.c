#define _POSIX_C_SOURCE 200809L /* gmtime_r() on the host; mktime() follows TZ */

#include "ha_payload.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "timekeeping_iso.h"
#include "util_crc32.h"
#include "util_json.h"

#define MAX_DEPTH 16 /* a payload nested deeper is never parsed (AGENTS.md gotcha 30) */
#define MODEL "ESP32-S3-RLCD-4.2"
#define MANUFACTURER "Waveshare"

void ha_topic(char *out, size_t size, const char *id, const char *leaf)
{
    snprintf(out, size, "reflbo/%s/%s", id, leaf);
}

const char *const ha_sync_modes[HA_SYNC_MODES] = { "times", "interval", "always", "manual" };

bool ha_cmd_preset_id(const char *id, const char *topic, size_t len, char *out, size_t size)
{
    char prefix[HA_TOPIC_MAX];
    ha_topic(prefix, sizeof(prefix), id, "cmd/in_cycle/");
    size_t p = strlen(prefix);
    if (len <= p || len - p >= HA_PRESET_ID_LEN || len - p >= size || memcmp(topic, prefix, p) != 0 ||
        memchr(topic + p, '/', len - p) != NULL) {
        return false;
    }
    memcpy(out, topic + p, len - p);
    out[len - p] = '\0';
    return true;
}

ha_cmd_t ha_cmd_parse(const char *id, const char *topic, size_t len)
{
    char prefix[HA_TOPIC_MAX], preset[HA_PRESET_ID_LEN];
    ha_topic(prefix, sizeof(prefix), id, "cmd/");
    size_t p = strlen(prefix);
    if (len <= p || memcmp(topic, prefix, p) != 0) {
        return HA_CMD_NONE;
    }
    if (ha_cmd_preset_id(id, topic, len, preset, sizeof(preset))) {
        return HA_CMD_IN_CYCLE;
    }
    static const struct {
        const char *name;
        ha_cmd_t cmd;
    } k_cmds[] = { { "preset", HA_CMD_PRESET },
                   { "next", HA_CMD_NEXT },
                   { "sync", HA_CMD_SYNC },
                   { "message", HA_CMD_MESSAGE },
                   { "cycle", HA_CMD_CYCLE },
                   { "cycle_s", HA_CMD_CYCLE_S },
                   { "sync_mode", HA_CMD_SYNC_MODE },
                   { "sync_interval", HA_CMD_SYNC_INTERVAL },
                   { "quiet", HA_CMD_QUIET },
                   { "schedule", HA_CMD_SCHEDULE },
                   { "display_min", HA_CMD_DISPLAY_MIN } };
    for (size_t i = 0; i < sizeof(k_cmds) / sizeof(k_cmds[0]); i++) {
        if (len - p == strlen(k_cmds[i].name) && memcmp(topic + p, k_cmds[i].name, len - p) == 0) {
            return k_cmds[i].cmd;
        }
    }
    return HA_CMD_NONE;
}

bool ha_cmd_press(const char *payload, size_t len)
{
    return len == 5 && memcmp(payload, "PRESS", 5) == 0;
}

bool ha_cmd_switch(const char *payload, size_t len, bool *on)
{
    if (len == 2 && memcmp(payload, "ON", 2) == 0) {
        *on = true;
        return true;
    }
    if (len == 3 && memcmp(payload, "OFF", 3) == 0) {
        *on = false;
        return true;
    }
    return false;
}

bool ha_cmd_number(const char *payload, size_t len, int min, int max, int *out)
{
    char text[24];
    if (len == 0 || len >= sizeof(text)) {
        return false;
    }
    size_t i = payload[0] == '-' ? 1 : 0, digits = 0, dots = 0;
    for (; i < len; i++) { /* a plain decimal: no hex, exponent, spaces, "nan" or "inf" */
        if (payload[i] == '.') {
            dots++;
        } else if (payload[i] >= '0' && payload[i] <= '9') {
            digits++;
        } else {
            return false;
        }
    }
    if (digits == 0 || dots > 1) {
        return false;
    }
    memcpy(text, payload, len);
    text[len] = '\0';
    double v = strtod(text, NULL);
    v = v < 0 ? -floor(-v + 0.5) : floor(v + 0.5);
    *out = v < min ? min : v > max ? max : (int)v;
    return true;
}

int ha_cmd_option(const char *payload, size_t len, const char *const options[], int count)
{
    for (int i = 0; i < count; i++) {
        if (strlen(options[i]) == len && memcmp(payload, options[i], len) == 0) {
            return i;
        }
    }
    return -1;
}

/* `len` bytes of `text`, control characters as spaces, cut at a character to fit `size`. */
static void copy_cut(const char *text, size_t len, char *out, size_t size)
{
    size_t n = len;
    if (n >= size) {
        n = size - 1;
        while (n > 0 && ((unsigned char)text[n] & 0xC0) == 0x80) { /* text[n] continues a sequence */
            n--;
        }
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)text[i];
        out[i] = c < ' ' || c == 0x7F ? ' ' : (char)c;
    }
    out[n] = '\0';
}

void ha_message_text(const char *payload, size_t len, char *out, size_t size)
{
    copy_cut(payload, len, out, size < HA_MESSAGE_LEN ? size : HA_MESSAGE_LEN);
}

const char *ha_action_payload(bool boot, ha_press_t press)
{
    static const char *const k_payloads[2][3] = {
        { "key_short", "key_double", "key_long" },
        { "boot_short", "boot_double", "boot_long" },
    };
    return (unsigned)press < 3 ? k_payloads[boot ? 1 : 0][press] : NULL;
}

/* A number as field `f` keeps it: rounded to its precision, or to its own decimals up to 3; fewer when
 * the value with them doesn't fit an int32. */
static bool scale_number(const ha_field_t *f, double v, ha_value_t *out)
{
    if (!isfinite(v)) {
        return false;
    }
    int d = f->precision;
    if (f->precision == HA_PRECISION_AUTO) {
        for (d = 0; d < 3; d++) {
            double x = v * pow(10, d);
            if (fabs(x - round(x)) < 1e-6) {
                break;
            }
        }
    }
    for (; d >= 0; d--) {
        double x = round(v * pow(10, d)); /* half away from zero */
        if (fabs(x) <= 2147483647.0) {
            out->number = (int32_t)x;
            out->decimals = (uint8_t)d;
            return true;
        }
    }
    return false;
}

/* A string holding a number, all of it: " 21.5 " yes, "21.5 °C" no. */
static bool number_text(const char *s, double *v)
{
    char *end;
    *v = strtod(s, &end);
    if (end == s) {
        return false;
    }
    while (isspace((unsigned char)*end)) {
        end++;
    }
    return *end == '\0';
}

/* HA's words for no value (D40), exact as it writes them. */
static bool no_value_text(const char *s)
{
    return s[0] == '\0' || strcmp(s, "unknown") == 0 || strcmp(s, "unavailable") == 0;
}

/* A date alone, YYYY-MM-DD, as HA's date sensors write it (D40): its local midnight; false for another form or a day
 * that doesn't exist. */
static bool date_text(const char *s, time_t *out)
{
    int y, m, d, n = 0;
    if (strlen(s) != 10 || sscanf(s, "%4d-%2d-%2d%n", &y, &m, &d, &n) != 3 || n != 10 || s[4] != '-' ||
        s[7] != '-' || y < 1970) {
        return false;
    }
    struct tm tm = { .tm_year = y - 1900, .tm_mon = m - 1, .tm_mday = d, .tm_isdst = -1 };
    *out = mktime(&tm);
    return *out != (time_t)-1 && tm.tm_year == y - 1900 && tm.tm_mon == m - 1 && tm.tm_mday == d; /* no 30 Feb */
}

/* A time from text: ISO 8601 with its zone, a date alone (its local midnight, `*date_only` set), or a number of
 * seconds or ms since 1970 from 2001 on. */
static bool time_text(const char *s, uint32_t *out, bool *date_only)
{
    time_t t;
    double v;
    *date_only = date_text(s, &t);
    if (*date_only || timekeeping_parse_iso8601(s, &t)) {
        v = (double)t;
    } else if (!number_text(s, &v) || v < 1e9) {
        return false;
    } else if (v > 1e11) {
        v /= 1000.0;
    }
    if (v <= 0 || v >= 4294967296.0) {
        return false;
    }
    *out = (uint32_t)v;
    return true;
}

/* A text's state as its words (D40): the state's label, else `alt`'s and `alt` (a boolean's on or off for its true or
 * false), else the state as it came. A label applies once. */
static void label_text(const ha_field_t *f, const char *state, const char *alt, ha_value_t *out)
{
    const char *label = ha_field_state_label(f, state);
    if (label == NULL && alt != NULL) {
        state = alt;
        label = ha_field_state_label(f, alt);
    }
    const char *shown = label != NULL ? label : state;
    copy_cut(shown, strlen(shown), out->text, sizeof(out->text));
}

static bool from_item(const ha_field_t *f, const cJSON *item, ha_value_t *out)
{
    if (cJSON_IsNull(item) || (cJSON_IsString(item) && no_value_text(item->valuestring))) {
        out->none = true;
        return true;
    }
    if (f->kind == HA_KIND_TIME) {
        char text[24];
        if (cJSON_IsNumber(item)) {
            snprintf(text, sizeof(text), "%.0f", item->valuedouble);
        }
        return (cJSON_IsString(item) || cJSON_IsNumber(item)) &&
               time_text(cJSON_IsString(item) ? item->valuestring : text, &out->time, &out->date_only);
    }
    if (f->kind == HA_KIND_NUMBER) {
        double v;
        if (cJSON_IsNumber(item)) {
            v = item->valuedouble;
        } else if (cJSON_IsBool(item)) {
            v = cJSON_IsTrue(item) ? 1 : 0;
        } else if (!cJSON_IsString(item) || !number_text(item->valuestring, &v)) {
            return false;
        }
        return scale_number(f, v, out);
    }
    char text[32];
    if (cJSON_IsString(item)) {
        label_text(f, item->valuestring, NULL, out);
    } else if (cJSON_IsNumber(item)) {
        snprintf(text, sizeof(text), "%.15g", item->valuedouble);
        label_text(f, text, NULL, out);
    } else if (cJSON_IsBool(item)) { /* Zigbee2MQTT's contact, occupancy: true or false's label, else on or off's */
        label_text(f, cJSON_IsTrue(item) ? "true" : "false", cJSON_IsTrue(item) ? "on" : "off", out);
    } else {
        return false; /* null, an object or a list */
    }
    return out->text[0] != '\0';
}

bool ha_value_parse(const ha_field_t *f, const char *payload, size_t len, ha_value_t *out)
{
    memset(out, 0, sizeof(*out));
    out->kind = f->kind;
    char *text = malloc(len + 1);
    if (text == NULL) {
        return false;
    }
    memcpy(text, payload, len);
    text[len] = '\0';
    char *start = text, *end = text + len; /* the payload without the space around it */
    while (start < end && isspace((unsigned char)*start)) {
        start++;
    }
    while (end > start && isspace((unsigned char)end[-1])) {
        *--end = '\0';
    }
    bool ok = false;
    cJSON *root = util_json_depth(start) <= MAX_DEPTH ? cJSON_ParseWithOpts(start, NULL, true) : NULL;
    if (no_value_text(start)) {
        out->none = ok = true; /* HA's unknown or unavailable, or nothing: an empty retained message (D40) */
    } else if (f->json_path[0] != '\0') {
        const cJSON *item = root;
        char path[HA_PATH_LEN];
        snprintf(path, sizeof(path), "%s", f->json_path);
        for (char *key = strtok(path, "."); key != NULL && item != NULL; key = strtok(NULL, ".")) {
            item = cJSON_IsObject(item) ? cJSON_GetObjectItemCaseSensitive(item, key) : NULL;
        }
        ok = item != NULL && from_item(f, item, out);
    } else if (root != NULL && !(f->kind == HA_KIND_TEXT && cJSON_IsNumber(root))) {
        ok = from_item(f, root, out); /* a JSON number, string or boolean */
    } else if (f->kind == HA_KIND_TIME) {
        ok = time_text(start, &out->time, &out->date_only);
    } else if (f->kind == HA_KIND_NUMBER) {
        double v;
        ok = number_text(start, &v) && scale_number(f, v, out);
    } else { /* plain text as it came, a number's too ("1.10", "0123"), as its state's words if it has them (D40) */
        char state[HA_TEXT_LEN];
        copy_cut(start, strlen(start), state, sizeof(state));
        label_text(f, state, NULL, out);
        ok = out->text[0] != '\0';
    }
    cJSON_Delete(root);
    free(text);
    return ok;
}

static void add_tenths(cJSON *o, const char *key, bool has, int32_t hundredths)
{
    if (has) {
        cJSON_AddNumberToObject(o, key, lround(hundredths / 10.0) / 10.0);
    } else {
        cJSON_AddNullToObject(o, key);
    }
}

/* A UTC time as ISO 8601, or null for 0 (none). */
static void add_time(cJSON *o, const char *key, uint32_t utc)
{
    if (utc == 0) {
        cJSON_AddNullToObject(o, key);
        return;
    }
    time_t t = (time_t)utc;
    struct tm tm;
    char iso[24];
    gmtime_r(&t, &tm);
    strftime(iso, sizeof(iso), "%Y-%m-%dT%H:%M:%SZ", &tm);
    cJSON_AddStringToObject(o, key, iso);
}

size_t ha_state_json(const ha_state_t *s, char *out, size_t size)
{
    cJSON *o = cJSON_CreateObject();
    add_tenths(o, "temp", s->has_temp, s->temp_c100);
    add_tenths(o, "hum", s->has_hum, s->hum_pct100);
    if (s->has_battery) {
        cJSON_AddNumberToObject(o, "bat_pct", s->bat_pct);
        cJSON_AddNumberToObject(o, "bat_v", lround(s->bat_mv / 10.0) / 100.0);
    } else {
        cJSON_AddNullToObject(o, "bat_pct");
        cJSON_AddNullToObject(o, "bat_v");
    }
    cJSON_AddStringToObject(o, "charging", s->charging != NULL ? s->charging : "unknown");
    if (s->has_rssi) {
        cJSON_AddNumberToObject(o, "rssi", s->rssi);
    } else {
        cJSON_AddNullToObject(o, "rssi");
    }
    cJSON_AddStringToObject(o, "preset", s->preset_id != NULL ? s->preset_id : "");
    cJSON_AddStringToObject(o, "preset_name", s->preset_name != NULL ? s->preset_name : "");
    add_time(o, "last_sync", s->last_sync);
    cJSON_AddBoolToObject(o, "sync_problem", s->sync_problem);
    cJSON_AddStringToObject(o, "sync_error", s->sync_error != NULL && s->sync_error[0] ? s->sync_error : "none");
    add_time(o, "last_ok_sync", s->last_ok_sync);
    add_time(o, "next_sync", s->next_sync);
    if (s->has_settings) { /* D47: what HA's switches, numbers and select show */
        cJSON_AddBoolToObject(o, "cycle", s->cycle);
        cJSON_AddNumberToObject(o, "cycle_s", s->cycle_s);
        cJSON *ids = cJSON_AddArrayToObject(o, "cycle_presets");
        for (int i = 0; i < s->cycle_count; i++) {
            cJSON_AddItemToArray(ids, cJSON_CreateString(s->cycle_presets[i]));
        }
        cJSON_AddStringToObject(o, "sync_mode", s->sync_mode != NULL ? s->sync_mode : ha_sync_modes[0]);
        cJSON_AddNumberToObject(o, "sync_interval_min", s->sync_interval_min);
        cJSON_AddBoolToObject(o, "quiet", s->quiet);
        cJSON_AddBoolToObject(o, "schedule", s->schedule);
        cJSON_AddNumberToObject(o, "display_min", s->display_min);
    }
    cJSON_AddStringToObject(o, "fw", s->fw != NULL ? s->fw : "");
    cJSON_AddNumberToObject(o, "uptime_s", s->uptime_s);
    bool ok = size > 0 && cJSON_PrintPreallocated(o, out, (int)size, false);
    cJSON_Delete(o);
    return ok ? strlen(out) : 0;
}

bool ha_sync_error(const char *const names[], const char *const details[], const bool failed[], int count, char *out,
                   size_t size)
{
    static const char k_more[] = "\xE2\x80\xA6"; /* … */
    size_t n = 0;
    bool any = false;
    out[0] = '\0';
    for (int i = 0; i < count; i++) {
        if (!failed[i]) {
            continue;
        }
        char step[64];
        snprintf(step, sizeof(step), "%s%s%s%s", any ? "; " : "", names[i], details[i][0] ? ": " : "", details[i]);
        any = true;
        size_t len = strlen(step);
        if (n + len + 1 > size) { /* the rest doesn't fit: an ellipsis where it would go */
            if (n + sizeof(k_more) <= size) {
                memcpy(out + n, k_more, sizeof(k_more));
            }
            return true;
        }
        memcpy(out + n, step, len + 1);
        n += len;
    }
    if (!any) {
        snprintf(out, size, "%s", "none");
    }
    return any;
}

uint32_t ha_expire_after_s(uint32_t expected_s)
{
    return expected_s == 0 ? 0 : 2 * expected_s + 600;
}

typedef enum { E_SENSOR, E_BINARY, E_SELECT, E_BUTTON, E_NOTIFY, E_TRIGGER } entity_kind_t;

/* spec §12.3, in the order the configs go out. */
static const struct {
    entity_kind_t kind;
    const char *object; /* the config's topic and unique id */
    const char *name;   /* a sensor's, select's, button's or notify entity's name; a trigger's type */
    const char *value;  /* a sensor's key in the state; a button's command; a trigger's payload */
    const char *device_class; /* a sensor's, NULL for a text; a trigger's subtype */
    const char *unit;
    bool diagnostic;
} k_entities[] = {
    { E_SENSOR, "temperature", "Temperature", "temp", "temperature", "\xC2\xB0" "C", false },
    { E_SENSOR, "humidity", "Humidity", "hum", "humidity", "%", false },
    { E_SENSOR, "battery", "Battery", "bat_pct", "battery", "%", false },
    { E_SENSOR, "charging", "Charging", "charging", "enum", NULL, false },
    { E_SENSOR, "battery_voltage", "Battery voltage", "bat_v", "voltage", "V", true },
    { E_SENSOR, "rssi", "Wi-Fi signal", "rssi", "signal_strength", "dBm", true },
    { E_SENSOR, "last_sync", "Last sync", "last_sync", "timestamp", NULL, true },
    { E_BINARY, "sync_problem", "Sync problem", "sync_problem", "problem", NULL, true }, /* D41 */
    { E_SENSOR, "sync_error", "Sync error", "sync_error", NULL, NULL, true },
    { E_SENSOR, "last_ok_sync", "Last successful sync", "last_ok_sync", "timestamp", NULL, true },
    { E_SENSOR, "next_sync", "Next sync", "next_sync", "timestamp", NULL, true },
    { E_SELECT, "preset", "Preset", NULL, NULL, NULL, false },
    { E_BUTTON, "sync_now", "Sync now", "sync", NULL, NULL, false },
    { E_BUTTON, "next_preset", "Next preset", "next", NULL, NULL, false },
    { E_NOTIFY, "message", "Message", "message", NULL, NULL, false },
    { E_TRIGGER, "key_short", "button_short_press", "key_short", "button_1", NULL, false },
    { E_TRIGGER, "key_double", "button_double_press", "key_double", "button_1", NULL, false },
    { E_TRIGGER, "key_long", "button_long_press", "key_long", "button_1", NULL, false },
    { E_TRIGGER, "boot_short", "button_short_press", "boot_short", "button_2", NULL, false },
    { E_TRIGGER, "boot_double", "button_double_press", "boot_double", "button_2", NULL, false },
    { E_TRIGGER, "boot_long", "button_long_press", "boot_long", "button_2", NULL, false },
};

#define BASE_COUNT ((int)(sizeof(k_entities) / sizeof(k_entities[0])))

/* D47: the settings HA changes, after the entities above, then a switch for each preset (spec §12.3). */
typedef enum { S_SWITCH, S_NUMBER, S_SELECT } setting_kind_t;
static const struct {
    setting_kind_t kind;
    const char *object, *name;
    const char *key; /* in the state */
    const char *cmd; /* cmd/<cmd> */
    const char *unit;
    int min, max;
} k_settings[] = {
    { S_SWITCH, "auto_cycle", "Auto-cycle", "cycle", "cycle", NULL, 0, 0 },
    { S_NUMBER, "cycle_interval", "Cycle interval", "cycle_s", "cycle_s", "s", HA_CYCLE_MIN_S, HA_CYCLE_MAX_S },
    { S_SELECT, "sync_mode", "Sync mode", "sync_mode", "sync_mode", NULL, 0, 0 },
    { S_NUMBER, "sync_interval", "Sync interval", "sync_interval_min", "sync_interval", "min", HA_SYNC_INTERVAL_MIN,
      HA_SYNC_INTERVAL_MAX },
    { S_SWITCH, "quiet_hours", "Quiet hours", "quiet", "quiet", NULL, 0, 0 },
    { S_SWITCH, "schedule", "Schedule", "schedule", "schedule", NULL, 0, 0 },
    { S_NUMBER, "display_update", "Display update", "display_min", "display_min", "min", HA_DISPLAY_MIN, HA_DISPLAY_MAX },
};
_Static_assert(sizeof(k_entities) / sizeof(k_entities[0]) + sizeof(k_settings) / sizeof(k_settings[0]) == HA_DISC_FIXED,
               "HA_DISC_FIXED counts every config but the presets' switches");

static void add_device(cJSON *o, const ha_disc_t *d)
{
    cJSON *dev = cJSON_AddObjectToObject(o, "device");
    cJSON *ids = cJSON_AddArrayToObject(dev, "identifiers");
    cJSON_AddItemToArray(ids, cJSON_CreateString(d->id));
    cJSON_AddStringToObject(dev, "name", d->id);
    cJSON_AddStringToObject(dev, "model", MODEL);
    cJSON_AddStringToObject(dev, "manufacturer", MANUFACTURER);
    cJSON_AddStringToObject(dev, "sw_version", d->fw);
}

int ha_disc_count(const ha_disc_t *d)
{
    int n = d->preset_ids != NULL ? d->preset_count : 0;
    return HA_DISC_FIXED + (n < 0 ? 0 : n > HA_PRESETS_MAX ? HA_PRESETS_MAX : n);
}

bool ha_disc_cycle_topic(const ha_disc_t *d, const char *preset_id, char *topic, size_t size)
{
    int n = snprintf(topic, size, "%s/switch/%s/in_cycle_%s/config", d->prefix, d->id, preset_id);
    return n > 0 && (size_t)n < size;
}

/* Setting `s` of k_settings, or with `s` past them preset `s - count`'s switch: a config entity under the device. */
static bool setting_message(const ha_disc_t *d, int s, char *topic, size_t topic_size, char *payload,
                            size_t payload_size)
{
    int count = (int)(sizeof(k_settings) / sizeof(k_settings[0]));
    char object[32], name[48], text[HA_TOPIC_MAX], cmd[HA_TOPIC_MAX];
    setting_kind_t kind;
    if (s < count) {
        kind = k_settings[s].kind;
        snprintf(object, sizeof(object), "%s", k_settings[s].object);
        snprintf(name, sizeof(name), "%s", k_settings[s].name);
        snprintf(cmd, sizeof(cmd), "cmd/%s", k_settings[s].cmd);
    } else {
        const char *pid = d->preset_ids[s - count];
        kind = S_SWITCH;
        snprintf(object, sizeof(object), "in_cycle_%s", pid);
        snprintf(name, sizeof(name), "In the cycle: %s", d->presets[s - count]);
        snprintf(cmd, sizeof(cmd), "cmd/in_cycle/%s", pid);
    }
    static const char *const k_components[] = { "switch", "number", "select" };
    int n = snprintf(topic, topic_size, "%s/%s/%s/%s/config", d->prefix, k_components[kind], d->id, object);
    if (n < 0 || (size_t)n >= topic_size) {
        return false;
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", name);
    snprintf(text, sizeof(text), "%s_%s", d->id, object);
    cJSON_AddStringToObject(o, "unique_id", text);
    ha_topic(text, sizeof(text), d->id, "state");
    cJSON_AddStringToObject(o, "state_topic", text);
    if (s >= count) { /* the state lists the presets in the cycle by id */
        snprintf(text, sizeof(text), "{{ 'ON' if '%s' in value_json.cycle_presets else 'OFF' }}", d->preset_ids[s - count]);
    } else if (kind == S_SWITCH) {
        snprintf(text, sizeof(text), "{{ 'ON' if value_json.%s else 'OFF' }}", k_settings[s].key);
    } else {
        snprintf(text, sizeof(text), "{{ value_json.%s }}", k_settings[s].key);
    }
    cJSON_AddStringToObject(o, "value_template", text);
    ha_topic(text, sizeof(text), d->id, cmd);
    cJSON_AddStringToObject(o, "command_topic", text);
    if (kind == S_NUMBER) {
        cJSON_AddNumberToObject(o, "min", k_settings[s].min);
        cJSON_AddNumberToObject(o, "max", k_settings[s].max);
        cJSON_AddNumberToObject(o, "step", 1);
        cJSON_AddStringToObject(o, "mode", "box");
        cJSON_AddStringToObject(o, "unit_of_measurement", k_settings[s].unit);
    } else if (kind == S_SELECT) {
        cJSON_AddItemToObject(o, "options", cJSON_CreateStringArray(ha_sync_modes, HA_SYNC_MODES));
    }
    cJSON_AddStringToObject(o, "entity_category", "config");
    cJSON_AddNumberToObject(o, "qos", 1); /* commands wait in the persistent session (spec §12.4) */
    add_device(o, d);
    bool ok = payload_size > 0 && cJSON_PrintPreallocated(o, payload, (int)payload_size, false);
    cJSON_Delete(o);
    return ok;
}

static const char *component(entity_kind_t kind)
{
    static const char *const k_components[] = { "sensor", "binary_sensor", "select", "button", "notify",
                                                "device_automation" };
    return k_components[kind];
}

bool ha_disc_message(const ha_disc_t *d, int i, char *topic, size_t topic_size, char *payload,
                     size_t payload_size)
{
    if (i < 0 || i >= ha_disc_count(d)) {
        return false;
    }
    if (i >= BASE_COUNT) {
        return setting_message(d, i - BASE_COUNT, topic, topic_size, payload, payload_size);
    }
    entity_kind_t kind = k_entities[i].kind;
    int n = snprintf(topic, topic_size, "%s/%s/%s/%s/config", d->prefix, component(kind), d->id, k_entities[i].object);
    if (n < 0 || (size_t)n >= topic_size) {
        return false;
    }
    char text[HA_TOPIC_MAX];
    cJSON *o = cJSON_CreateObject();
    if (kind == E_TRIGGER) {
        cJSON_AddStringToObject(o, "automation_type", "trigger");
        ha_topic(text, sizeof(text), d->id, "action");
        cJSON_AddStringToObject(o, "topic", text);
        cJSON_AddStringToObject(o, "type", k_entities[i].name);
        cJSON_AddStringToObject(o, "subtype", k_entities[i].device_class);
        cJSON_AddStringToObject(o, "payload", k_entities[i].value);
    } else {
        cJSON_AddStringToObject(o, "name", k_entities[i].name);
        snprintf(text, sizeof(text), "%s_%s", d->id, k_entities[i].object);
        cJSON_AddStringToObject(o, "unique_id", text);
    }
    if (kind == E_SENSOR || kind == E_BINARY || kind == E_SELECT) {
        ha_topic(text, sizeof(text), d->id, "state");
        cJSON_AddStringToObject(o, "state_topic", text);
        if (kind == E_BINARY) { /* the state's boolean as the ON and OFF a binary sensor reads */
            snprintf(text, sizeof(text), "{{ 'ON' if value_json.%s else 'OFF' }}", k_entities[i].value);
        } else {
            snprintf(text, sizeof(text), "{{ value_json.%s }}", kind == E_SELECT ? "preset_name" : k_entities[i].value);
        }
        cJSON_AddStringToObject(o, "value_template", text);
    }
    if (kind == E_SENSOR || kind == E_BINARY) { /* a binary sensor expires too: else it says "no problem" for good */
        if (k_entities[i].device_class != NULL) {
            cJSON_AddStringToObject(o, "device_class", k_entities[i].device_class);
        }
        if (k_entities[i].unit != NULL) {
            cJSON_AddStringToObject(o, "unit_of_measurement", k_entities[i].unit);
            cJSON_AddStringToObject(o, "state_class", "measurement");
        }
        if (k_entities[i].device_class != NULL && strcmp(k_entities[i].device_class, "enum") == 0) {
            const char *options[] = { "unknown", "discharging", "charging", "full" };
            cJSON_AddItemToObject(o, "options", cJSON_CreateStringArray(options, 4));
        }
        if (k_entities[i].diagnostic) {
            cJSON_AddStringToObject(o, "entity_category", "diagnostic");
        }
        if (d->expire_after_s != 0) {
            cJSON_AddNumberToObject(o, "expire_after", d->expire_after_s);
        }
    }
    if (kind == E_SELECT || kind == E_BUTTON || kind == E_NOTIFY) {
        snprintf(text, sizeof(text), "cmd/%s", kind == E_SELECT ? "preset" : k_entities[i].value);
        char cmd[HA_TOPIC_MAX];
        ha_topic(cmd, sizeof(cmd), d->id, text);
        cJSON_AddStringToObject(o, "command_topic", cmd);
        if (kind == E_SELECT) {
            cJSON *options = cJSON_AddArrayToObject(o, "options");
            for (int p = 0; p < d->preset_count; p++) {
                cJSON_AddItemToArray(options, cJSON_CreateString(d->presets[p]));
            }
        }
        if (kind == E_BUTTON) {
            cJSON_AddStringToObject(o, "payload_press", "PRESS");
        }
        cJSON_AddNumberToObject(o, "qos", 1); /* commands wait in the persistent session (spec §12.4) */
    }
    add_device(o, d);
    bool ok = payload_size > 0 && cJSON_PrintPreallocated(o, payload, (int)payload_size, false);
    cJSON_Delete(o);
    return ok;
}

uint32_t ha_disc_hash(const ha_disc_t *d)
{
    char *topic = malloc(HA_TOPIC_MAX), *payload = malloc(HA_PAYLOAD_MAX); /* not for long: no static */
    uint32_t crc = 0;
    if (d->broker != NULL) {
        crc = util_crc32(crc, d->broker, strlen(d->broker) + 1);
    }
    for (int i = 0; topic != NULL && payload != NULL && i < ha_disc_count(d); i++) {
        if (ha_disc_message(d, i, topic, HA_TOPIC_MAX, payload, HA_PAYLOAD_MAX)) {
            crc = util_crc32(crc, topic, strlen(topic) + 1);
            crc = util_crc32(crc, payload, strlen(payload) + 1);
        }
    }
    if (topic == NULL || payload == NULL) {
        crc = 0; /* no memory: never the hash of what went out, so the configs go out again */
    }
    free(topic);
    free(payload);
    return crc;
}
