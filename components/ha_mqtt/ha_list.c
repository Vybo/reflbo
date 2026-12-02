#include "ha_list.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "util_crc32.h"

static const char *const k_shows[] = { [HA_SHOW_VALUE] = "value", [HA_SHOW_CHART] = "chart", [HA_SHOW_BAR] = "bar",
                                       [HA_SHOW_RING] = "ring", [HA_SHOW_GAUGE] = "gauge" };

static bool fail(char *err, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, size, fmt, ap);
    va_end(ap);
    return false;
}

/* `s` is 1 to max-1 characters, each a-z, 0-9 or one of `extra`. */
static bool word_ok(const char *s, size_t max, const char *extra)
{
    size_t n = strlen(s);
    if (n == 0 || n >= max) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (c != '\0' && strchr(extra, c) != NULL))) {
            return false;
        }
    }
    return true;
}

static bool limit(const cJSON *place, const char *name, bool *has, float *out, const char *key, char *err,
                  size_t size)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(place, name);
    *has = false;
    if (v == NULL || cJSON_IsNull(v)) {
        return true;
    }
    if (!cJSON_IsNumber(v)) {
        return fail(err, size, "field %s: %s is a number", key, name);
    }
    *has = true;
    *out = (float)v->valuedouble;
    return true;
}

static bool parse_place(const cJSON *item, const char *key, ha_place_t *out, char *err, size_t size)
{
    if (!cJSON_IsObject(item)) {
        return fail(err, size, "field %s: a place must be an object", key);
    }
    memset(out, 0, sizeof(*out));
    snprintf(out->key, sizeof(out->key), "%s", key);
    const cJSON *preset = cJSON_GetObjectItemCaseSensitive(item, "preset");
    const cJSON *slot = cJSON_GetObjectItemCaseSensitive(item, "slot");
    const cJSON *cell = cJSON_GetObjectItemCaseSensitive(item, "cell");
    const cJSON *show = cJSON_GetObjectItemCaseSensitive(item, "show");
    const cJSON *span = cJSON_GetObjectItemCaseSensitive(item, "span_s");
    if (!cJSON_IsString(preset) || !word_ok(preset->valuestring, HA_PRESET_ID_MAX, "-_")) {
        return fail(err, size, "field %s: a place's preset is an id: a-z, 0-9, - or _", key);
    }
    if ((slot == NULL) == (cell == NULL)) {
        return fail(err, size, "field %s: a place names a slot or a cell", key);
    }
    snprintf(out->preset, sizeof(out->preset), "%s", preset->valuestring);
    if (slot != NULL) {
        if (!cJSON_IsString(slot) || !word_ok(slot->valuestring, HA_SLOT_LEN, "")) {
            return fail(err, size, "field %s: a slot is 1-7 characters of a-z and 0-9", key);
        }
        snprintf(out->slot, sizeof(out->slot), "%s", slot->valuestring);
    } else {
        if (!cJSON_IsNumber(cell) || cell->valuedouble != (double)cell->valueint || cell->valueint < 1 ||
            cell->valueint > HA_CELLS_MAX) {
            return fail(err, size, "field %s: a cell is 1 to %d", key, HA_CELLS_MAX);
        }
        out->cell = (uint8_t)cell->valueint;
    }
    if (show != NULL && !cJSON_IsNull(show)) {
        int found = -1;
        for (int i = 0; cJSON_IsString(show) && i < (int)(sizeof(k_shows) / sizeof(k_shows[0])); i++) {
            found = strcmp(show->valuestring, k_shows[i]) == 0 ? i : found;
        }
        if (found < 0) {
            return fail(err, size, "field %s: show is value, chart, bar, ring or gauge", key);
        }
        out->show = (uint8_t)found;
    }
    if (span != NULL && !cJSON_IsNull(span)) {
        if (!cJSON_IsNumber(span) || span->valuedouble < 10 || span->valuedouble > HA_SPAN_MAX_S) {
            return fail(err, size, "field %s: a chart's span_s is 10 to %d", key, HA_SPAN_MAX_S);
        }
        out->span_s = (uint32_t)span->valuedouble;
    }
    if (!limit(item, "min", &out->has_min, &out->min, key, err, size) ||
        !limit(item, "max", &out->has_max, &out->max, key, err, size)) {
        return false;
    }
    if (out->has_min && out->has_max && !(out->min < out->max)) {
        return fail(err, size, "field %s: min must be below max", key);
    }
    return true;
}

bool ha_list_from_json(const char *json, ha_list_t *out, char *err, size_t err_size)
{
    memset(out, 0, sizeof(*out));
    if (json == NULL || json[0] == '\0') {
        return true; /* the automation went: no fields, no places */
    }
    if (!ha_fields_from_json(json, &out->fields, err, err_size)) { /* the page's rules; it nests 5 levels here */
        return false;
    }
    cJSON *root = cJSON_Parse(json);
    if (root == NULL) {
        return fail(err, err_size, "not valid JSON");
    }
    bool ok = true;
    const cJSON *fields = cJSON_GetObjectItemCaseSensitive(root, "fields");
    const cJSON *item;
    int n = 0;
    cJSON_ArrayForEach(item, fields)
    {
        const char *key = out->fields.field[n++].key;
        const cJSON *places = cJSON_GetObjectItemCaseSensitive(item, "place");
        if (places == NULL || cJSON_IsNull(places)) {
            continue;
        }
        if (!cJSON_IsArray(places)) {
            ok = fail(err, err_size, "field %s: place must be a list", key);
            break;
        }
        if (cJSON_GetArraySize(places) > HA_PLACES_MAX) {
            ok = fail(err, err_size, "field %s: at most %d places", key, HA_PLACES_MAX);
            break;
        }
        const cJSON *place;
        cJSON_ArrayForEach(place, places)
        {
            ok = parse_place(place, key, &out->place[out->place_count], err, err_size);
            if (!ok) {
                break;
            }
            out->place_count++;
        }
        if (!ok) {
            break;
        }
    }
    cJSON_Delete(root);
    return ok;
}

size_t ha_list_to_json(const ha_list_t *l, const char *note, char *out, size_t size)
{
    if (ha_fields_to_json(&l->fields, out, size) == 0) {
        return 0;
    }
    cJSON *root = cJSON_Parse(out);
    if (root == NULL) {
        return 0;
    }
    const cJSON *fields = cJSON_GetObjectItemCaseSensitive(root, "fields");
    cJSON *item;
    int n = 0;
    cJSON_ArrayForEach(item, fields)
    {
        const char *key = l->fields.field[n++].key;
        cJSON *places = NULL;
        for (int i = 0; i < l->place_count; i++) {
            const ha_place_t *p = &l->place[i];
            if (strcmp(p->key, key) != 0) {
                continue;
            }
            places = places != NULL ? places : cJSON_AddArrayToObject(item, "place");
            cJSON *o = cJSON_CreateObject();
            cJSON_AddStringToObject(o, "preset", p->preset);
            if (p->slot[0]) {
                cJSON_AddStringToObject(o, "slot", p->slot);
            } else {
                cJSON_AddNumberToObject(o, "cell", p->cell);
            }
            cJSON_AddStringToObject(o, "show", k_shows[p->show]);
            if (p->has_min) {
                cJSON_AddNumberToObject(o, "min", p->min);
            }
            if (p->has_max) {
                cJSON_AddNumberToObject(o, "max", p->max);
            }
            if (p->span_s != 0) {
                cJSON_AddNumberToObject(o, "span_s", p->span_s);
            }
            cJSON_AddItemToArray(places, o);
        }
    }
    if (note != NULL && note[0] != '\0') {
        cJSON_AddStringToObject(root, "note", note);
    }
    bool ok = cJSON_PrintPreallocated(root, out, (int)size, false);
    cJSON_Delete(root);
    return ok ? strlen(out) : 0;
}

uint32_t ha_list_hash(const char *payload, size_t len)
{
    uint32_t h = util_crc32(0x4841u, payload, len); /* seeded: an empty payload has a hash too */
    return h != 0 ? h : 1;
}

int ha_fields_merge(const ha_fields_t *page, const ha_fields_t *ha, ha_fields_t *out, uint32_t *from_ha, char *why,
                    size_t why_size)
{
    *out = *page;
    *from_ha = 0;
    int dropped = 0;
    why[0] = '\0';
    for (int i = 0; i < ha->count; i++) {
        const char *reason = ha_fields_find(page, ha->field[i].key) >= 0 ? "the page has it"
                             : out->count >= HA_FIELDS_MAX               ? "past the 32nd field"
                                                                         : NULL;
        if (reason != NULL) {
            if (dropped++ == 0) {
                snprintf(why, why_size, "%s: %s", ha->field[i].key, reason);
            }
            continue;
        }
        *from_ha |= 1u << out->count;
        out->field[out->count++] = ha->field[i];
    }
    return dropped;
}
