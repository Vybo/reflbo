#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ha_fields.h"

/*
 * HA's field list (D48, spec §12.12): the fields a blueprint in Home Assistant defines, in the page's file format
 * (ha_fields.h), each with up to 4 places in the presets, retained on reflbo/<id>/fields/ha. Pure C on cJSON,
 * host-buildable.
 *
 *   { "schema": 1, "fields": [ { "key": "outside", "topic": "reflbo/reflbo-bb94/ha/outside", "kind": "number",
 *     "label": "Outside", "unit": "°C", "precision": 1,
 *     "place": [ { "preset": "home", "slot": "s2", "show": "chart", "span_s": 86400 },
 *                { "preset": "grid", "cell": 3, "show": "gauge", "min": -20, "max": 40 } ] } ] }
 */

#define HA_PLACES_MAX 4         /* a field's */
#define HA_PRESET_ID_MAX 16     /* a preset's id with its terminator: UI_PRESET_ID_LEN */
#define HA_SLOT_LEN 8           /* a fixed layout's slot name: 1-7 of a-z and 0-9 */
#define HA_CELLS_MAX 24         /* a split preset's cells: UI_SPLIT_CELLS */
#define HA_SPAN_MAX_S 86400     /* a chart's longest span; ui_visual_span_ok() has the exact rule */

typedef enum {
    HA_SHOW_VALUE,
    HA_SHOW_CHART,
    HA_SHOW_BAR,
    HA_SHOW_RING,
    HA_SHOW_GAUGE,
} ha_show_t;

typedef struct ha_place {
    char key[HA_KEY_LEN];          /* the field's */
    char preset[HA_PRESET_ID_MAX]; /* the preset's id */
    char slot[HA_SLOT_LEN];        /* a fixed layout's slot, as presets.json names it; "" for a cell */
    uint8_t cell;                  /* a split preset's cell, 1-24; 0 for a slot */
    uint8_t show;                  /* ha_show_t */
    bool has_min, has_max;         /* a visual's own range, in the field's unit */
    float min, max;
    uint32_t span_s;               /* a chart's; 0: the board's default for HA's charts */
} ha_place_t;

typedef struct {
    ha_fields_t fields;
    uint16_t place_count;
    ha_place_t place[HA_FIELDS_MAX * HA_PLACES_MAX]; /* in the fields' order */
} ha_list_t;

/* Parses and checks the list; an empty payload is an empty list (the automation went). False with the reason in
 * `err` for a structural error, which refuses the list whole; *out then unspecified. */
bool ha_list_from_json(const char *json, ha_list_t *out, char *err, size_t err_size);
/* The list as the page reads it back: the fields in the page's format, each with its places, and `note` (what the
 * last list left out, or why it was refused) unless NULL or "". 0 if it doesn't fit. */
size_t ha_list_to_json(const ha_list_t *l, const char *note, char *out, size_t size);
/* What NVS keeps of the list that went in last: never 0, NVS's "none". */
uint32_t ha_list_hash(const char *payload, size_t len);
/* The page's fields, then HA's: one of HA's whose key a page field has, or past the 32nd, is left out. Bit i of
 * `*from_ha` marks out->field[i] as HA's. Returns how many were left out, the first of them and why in `why`. */
int ha_fields_merge(const ha_fields_t *page, const ha_fields_t *ha, ha_fields_t *out, uint32_t *from_ha, char *why,
                    size_t why_size);
