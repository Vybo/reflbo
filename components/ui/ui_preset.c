#include "ui_preset.h"

#include <stdio.h>
#include <string.h>

#include "ha_fields.h"
#include "ui_fields.h"

static ui_preset_t make(const char *id, const char *name, ui_layout_id_t layout, bool in_cycle,
                        const ui_field_id_t slots[UI_SLOT_MAX])
{
    ui_preset_t p = { .layout = (uint8_t)layout, .in_cycle = in_cycle, .stale_policy = UI_STALE_STALE,
                      .status_battery = UI_STATUS_BAT_PERCENT };
    snprintf(p.id, sizeof(p.id), "%s", id);
    snprintf(p.name, sizeof(p.name), "%s", name);
    for (int i = 0; i < UI_SLOT_MAX; i++) {
        p.slots[i] = (uint8_t)slots[i];
    }
    return p;
}

void ui_presets_defaults(ui_presets_t *p)
{
    memset(p, 0, sizeof(*p));
    p->presets[0] = make("home", "Home", UI_LAYOUT_CLASSIC, true,
                         (ui_field_id_t[UI_SLOT_MAX]){ UI_FIELD_TIME_CLOCK, UI_FIELD_DATE_DAY, UI_FIELD_ENV_TEMP,
                                                       UI_FIELD_ENV_HUM, UI_FIELD_MOON_PHASE, UI_FIELD_BAT_LEVEL });
    p->presets[1] = make("indoor", "Indoor", UI_LAYOUT_GRID, true,
                         (ui_field_id_t[UI_SLOT_MAX]){ UI_FIELD_ENV_TEMP, UI_FIELD_ENV_HUM, UI_FIELD_ENV_DEW,
                                                       UI_FIELD_ENV_TEMP_MIN, UI_FIELD_ENV_TEMP_MAX,
                                                       UI_FIELD_BAT_DAYS });
    p->presets[2] = make("weather", "Weather", UI_LAYOUT_WEATHER, true, /* in the cycle since M5 brings its data */
                         (ui_field_id_t[UI_SLOT_MAX]){ UI_FIELD_WX_NOW, UI_FIELD_WX_TODAY, UI_FIELD_WX_HOURLY,
                                                       UI_FIELD_ENV_TEMP, UI_FIELD_ENV_HUM, UI_FIELD_NONE });
    p->presets[3] = make("focus", "Focus clock", UI_LAYOUT_FOCUS, true,
                         (ui_field_id_t[UI_SLOT_MAX]){ UI_FIELD_TIME_CLOCK, UI_FIELD_DATE_DAY, UI_FIELD_ENV_TEMP,
                                                       UI_FIELD_NONE, UI_FIELD_NONE, UI_FIELD_NONE });
    p->presets[1].status_clock = true; /* data first: the time goes to the status bar */
    p->presets[2].status_clock = true;
    p->count = 4;
    p->active = 0;
    p->cycle_enabled = false;
    p->cycle_interval_s = 60;
    ui_presets_offer_builtins(p); /* the radars (M6), Solar and Energy (M6d) */
}

/* The built-ins added after M5, whose layouts have no slots: the two radars (D28) in the cycle, Solar and Energy
 * (D35, D36) outside it; Solar's cycle window runs from sunrise to sunset (M6e, D41). */
static const struct {
    uint8_t bit;
    const char *id, *name;
    ui_layout_id_t layout;
    bool in_cycle, daylight;
} k_offered[] = {
    { UI_OFFERED_RAIN, "rain", "Rain radar", UI_LAYOUT_RADAR, true, false },
    { UI_OFFERED_FLIGHTS, "flights", "Flights", UI_LAYOUT_FLIGHTS, true, false },
    { UI_OFFERED_SOLAR, "solar", "Solar", UI_LAYOUT_SOLAR, false, true },
    { UI_OFFERED_ENERGY, "energy", "Energy", UI_LAYOUT_ENERGY, false, false },
    { UI_OFFERED_PC, "pc", "PC", UI_LAYOUT_PC, false, false }, /* M7: filled from the first catalogue */
};

bool ui_presets_offer_builtins(ui_presets_t *p)
{
    bool changed = false;
    for (size_t i = 0; i < sizeof(k_offered) / sizeof(k_offered[0]); i++) {
        if (p->offered & k_offered[i].bit) {
            continue;
        }
        if (ui_presets_find(p, k_offered[i].id) < 0 && p->count < UI_PRESET_MAX) {
            ui_preset_t *added = &p->presets[p->count++];
            *added = make(k_offered[i].id, k_offered[i].name, k_offered[i].layout, k_offered[i].in_cycle,
                          (ui_field_id_t[UI_SLOT_MAX]){ UI_FIELD_NONE });
            added->status_clock = true; /* the view fills the screen: the time goes to the status bar */
            if (k_offered[i].daylight) {
                added->window = (ui_window_t){ .days = 0x7F, .from = UI_BOUND_SUNRISE, .until = UI_BOUND_SUNSET };
            }
        }
        p->offered |= k_offered[i].bit;
        changed = true;
    }
    return changed;
}

int ui_preset_slots(const ui_preset_t *p)
{
    if (p->layout == UI_LAYOUT_SPLIT) {
        int nodes = ui_split_nodes(p->split);
        return nodes > 0 ? (nodes + 1) / 2 : 0; /* a tree of n cells has 2n - 1 nodes */
    }
    const ui_layout_t *layout = ui_layout((ui_layout_id_t)p->layout);
    return layout != NULL ? layout->slot_count : 0;
}

int ui_presets_find(const ui_presets_t *p, const char *id)
{
    for (int i = 0; id != NULL && i < p->count; i++) {
        if (strcmp(p->presets[i].id, id) == 0) {
            return i;
        }
    }
    return -1;
}

int ui_presets_lookup(const ui_presets_t *p, const char *text)
{
    for (int i = 0; text != NULL && text[0] != '\0' && i < p->count; i++) {
        if (strcmp(p->presets[i].name, text) == 0) {
            return i;
        }
    }
    return ui_presets_find(p, text);
}

int ui_presets_next(const ui_presets_t *p, bool always)
{
    return ui_presets_cycle_next(p, always, 0, 0, 0);
}

int ui_presets_cycle_next(const ui_presets_t *p, bool always, time_t now, int32_t lat_e4, int32_t lon_e4)
{
    for (int step = 1; step < p->count; step++) {
        int i = (p->active + step) % p->count;
        const ui_preset_t *q = &p->presets[i];
        if (q->in_cycle && (always || q->layout != UI_LAYOUT_FLIGHTS) &&
            (now == 0 || ui_window_open(&q->window, now, lat_e4, lon_e4, NULL))) {
            return i;
        }
    }
    return p->active;
}

/* ---- the presets' own titles (spec §5.4, D42) ---- */

/* The text's length of the record at `at`, or -1 where the records end: an empty text, or none whole. */
static int record_len(const uint8_t *pool, size_t at)
{
    if (at + 3 > UI_TITLES_BYTES) {
        return -1;
    }
    size_t n = strnlen((const char *)pool + at + 2, UI_TITLES_BYTES - at - 2);
    return n == 0 || at + 2 + n >= UI_TITLES_BYTES ? -1 : (int)n;
}

/* The bytes of `text` a title keeps: at most UI_TITLE_LEN - 1, cut where a letter starts (not inside "ř"). */
static size_t title_bytes(const char *text)
{
    size_t n = strnlen(text, UI_TITLE_LEN);
    if (n >= UI_TITLE_LEN) {
        n = UI_TITLE_LEN - 1;
        while (n > 0 && ((unsigned char)text[n] & 0xC0) == 0x80) { /* text[n] continues a letter */
            n--;
        }
    }
    return n;
}

ui_field_id_t ui_presets_pc_field(ui_presets_t *p, const char *id)
{
    if (!pc_id_valid(id)) {
        return UI_FIELD_NONE;
    }
    for (int n = 0; n < UI_PC_FIELDS; n++) {
        if (p->pc_ids[n][0] == '\0') {
            snprintf(p->pc_ids[n], sizeof(p->pc_ids[n]), "%s", id); /* a new entry */
            return (ui_field_id_t)(UI_FIELD_PC_FIRST + n);
        }
        if (strcmp(p->pc_ids[n], id) == 0) {
            return (ui_field_id_t)(UI_FIELD_PC_FIRST + n);
        }
    }
    return UI_FIELD_NONE;
}

/* mqtt.<key> (spec §12.5): the key's entry in the presets' table, or a new one; UI_FIELD_NONE for a key outside
 * the rule or a 33rd key. */
static ui_field_id_t mqtt_field(ui_presets_t *p, const char *key)
{
    if (!ha_key_valid(key)) {
        return UI_FIELD_NONE;
    }
    for (int k = 0; k < p->mqtt.count; k++) {
        if (strcmp(p->mqtt.key[k], key) == 0) {
            return (ui_field_id_t)(UI_FIELD_MQTT + k);
        }
    }
    if (p->mqtt.count >= UI_MQTT_KEYS) {
        return UI_FIELD_NONE;
    }
    snprintf(p->mqtt.key[p->mqtt.count], HA_KEY_LEN, "%s", key);
    return (ui_field_id_t)(UI_FIELD_MQTT + p->mqtt.count++);
}

ui_field_id_t ui_presets_field_by_name(ui_presets_t *p, const char *name)
{
    if (name != NULL && strncmp(name, "pc.", 3) == 0) {
        return ui_presets_pc_field(p, name + 3);
    }
    if (name != NULL && strncmp(name, "mqtt.", 5) == 0) {
        return mqtt_field(p, name + 5);
    }
    return ui_field_by_name(name);
}

ui_field_id_t ui_presets_find_field(const ui_presets_t *p, const char *name)
{
    if (name != NULL && strncmp(name, "pc.", 3) == 0) {
        for (int n = 0; n < UI_PC_FIELDS && p->pc_ids[n][0] != '\0'; n++) {
            if (strcmp(p->pc_ids[n], name + 3) == 0) {
                return (ui_field_id_t)(UI_FIELD_PC_FIRST + n);
            }
        }
        return UI_FIELD_NONE;
    }
    if (name != NULL && strncmp(name, "mqtt.", 5) == 0) {
        for (int k = 0; k < p->mqtt.count; k++) {
            if (strcmp(p->mqtt.key[k], name + 5) == 0) {
                return (ui_field_id_t)(UI_FIELD_MQTT + k);
            }
        }
        return UI_FIELD_NONE;
    }
    return ui_field_by_name(name);
}

size_t ui_presets_field_name(const ui_presets_t *p, ui_field_id_t field, char *out, size_t size)
{
    return ui_field_name(p->pc_ids, &p->mqtt, field, out, size);
}

const ui_visual_t *ui_presets_visual(const ui_presets_t *p, int preset, int slot)
{
    for (int i = 0; i < p->visual_count; i++) {
        if (p->visuals[i].preset == preset && p->visuals[i].slot == slot) {
            return &p->visuals[i].vis;
        }
    }
    return NULL;
}

bool ui_presets_set_visual(ui_presets_t *p, int preset, int slot, const ui_visual_t *vis)
{
    if (preset < 0 || preset >= UI_PRESET_MAX || slot < 0 || slot >= UI_SLOT_MAX) {
        return false;
    }
    int key = preset * UI_SLOT_MAX + slot, at = 0;
    while (at < p->visual_count && p->visuals[at].preset * UI_SLOT_MAX + p->visuals[at].slot < key) {
        at++;
    }
    bool here = at < p->visual_count && p->visuals[at].preset == preset && p->visuals[at].slot == slot;
    if (vis == NULL || vis->as == UI_VIS_VALUE) {
        if (here) {
            memmove(&p->visuals[at], &p->visuals[at + 1], (size_t)(p->visual_count - at - 1) * sizeof(p->visuals[0]));
            p->visual_count--;
            memset(&p->visuals[p->visual_count], 0, sizeof(p->visuals[0]));
        }
        return true;
    }
    if (!here) {
        if (p->visual_count >= UI_VISUALS_MAX) {
            return false;
        }
        memmove(&p->visuals[at + 1], &p->visuals[at], (size_t)(p->visual_count - at) * sizeof(p->visuals[0]));
        p->visual_count++;
    }
    p->visuals[at] = (ui_visual_entry_t){ .preset = (uint8_t)preset, .slot = (uint8_t)slot, .vis = *vis };
    return true;
}

bool ui_presets_fill_pc(ui_presets_t *p, const pc_catalog_t *cat)
{
    int i = ui_presets_find(p, "pc");
    if (i < 0 || p->presets[i].layout != UI_LAYOUT_PC || cat->count == 0) {
        return false;
    }
    ui_preset_t *pc = &p->presets[i];
    const ui_layout_t *layout = ui_layout(UI_LAYOUT_PC);
    for (int s = 0; s < layout->slot_count; s++) {
        if (pc->slots[s] != UI_FIELD_NONE) {
            return false;
        }
    }
    bool changed = false;
    for (int s = 0; s < layout->slot_count && s < cat->count; s++) {
        ui_field_id_t f = ui_presets_pc_field(p, cat->r[s].id);
        ui_visual_t vis = { .as = s < 4 ? UI_VIS_CHART : UI_VIS_BAR, .span_s = UI_SPAN_DEFAULT_S, .numbers = s < 4 };
        if (f == UI_FIELD_NONE || !ui_presets_set_visual(p, i, s, &vis)) {
            break; /* the tables are full: the rest stay empty */
        }
        pc->slots[s] = (uint8_t)f;
        changed = true;
    }
    return changed;
}

int ui_presets_chart_fields(const ui_presets_t *p, char names[UI_HIST_SERIES][UI_HIST_NAME_LEN])
{
    int n = 0;
    for (int i = 0; i < p->visual_count && n < UI_HIST_SERIES; i++) {
        const ui_visual_entry_t *e = &p->visuals[i];
        if (e->vis.as != UI_VIS_CHART || e->preset >= p->count) {
            continue;
        }
        char name[UI_HIST_NAME_LEN];
        if (ui_presets_field_name(p, (ui_field_id_t)p->presets[e->preset].slots[e->slot], name, sizeof(name)) == 0) {
            continue;
        }
        bool seen = false;
        for (int k = 0; k < n && !seen; k++) {
            seen = strcmp(names[k], name) == 0;
        }
        if (!seen) {
            memcpy(names[n++], name, sizeof(name));
        }
    }
    return n;
}

const char *ui_presets_title(const ui_presets_t *p, int preset, int slot)
{
    int n;
    for (size_t at = 0; (n = record_len(p->titles, at)) >= 0; at += 3 + (size_t)n) {
        if (p->titles[at] == preset && p->titles[at + 1] == slot) {
            return (const char *)p->titles + at + 2;
        }
    }
    return NULL;
}

bool ui_presets_set_title(ui_presets_t *p, int preset, int slot, const char *text)
{
    if (preset < 0 || preset >= UI_PRESET_MAX || slot < 0 || slot >= UI_SLOT_MAX) {
        return false;
    }
    int key = preset * UI_SLOT_MAX + slot, n;
    size_t at = 0, used = 0, old = 0;
    for (size_t i = 0; (n = record_len(p->titles, i)) >= 0; i += 3 + (size_t)n) {
        int k = p->titles[i] * UI_SLOT_MAX + p->titles[i + 1];
        if (k < key) {
            at = i + 3 + (size_t)n;
        } else if (k == key) {
            old = 3 + (size_t)n;
        }
        used = i + 3 + (size_t)n;
    }
    size_t len = text != NULL ? title_bytes(text) : 0, add = len ? 3 + len : 0;
    if (used - old + add > UI_TITLES_BYTES) {
        return false;
    }
    memmove(p->titles + at + add, p->titles + at + old, used - at - old);
    if (add) {
        p->titles[at] = (uint8_t)preset;
        p->titles[at + 1] = (uint8_t)slot;
        memcpy(p->titles + at + 2, text, len);
        p->titles[at + 2 + len] = 0;
    }
    if (old > add) { /* what moved down leaves zeros behind, so the records end where they do */
        memset(p->titles + used - (old - add), 0, old - add);
    }
    return true;
}

void ui_presets_titles(const ui_presets_t *p, int preset, ui_titles_t *out)
{
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < p->visual_count; i++) {
        if (p->visuals[i].preset == preset && p->visuals[i].slot < UI_SLOT_MAX) {
            out->visual[p->visuals[i].slot] = &p->visuals[i].vis;
        }
    }
    int n;
    for (size_t at = 0; (n = record_len(p->titles, at)) >= 0; at += 3 + (size_t)n) {
        if (p->titles[at] == preset && p->titles[at + 1] < UI_SLOT_MAX) {
            out->text[p->titles[at + 1]] = (const char *)p->titles + at + 2;
        }
    }
}
