#include <stdio.h>
#include <string.h>

#include "ha_list.h"
#include "ui_fields.h"
#include "ui_layout.h"
#include "ui_preset.h"
#include "ui_split.h"
#include "ui_visual.h"

/* HA's placements (D48, spec §12.12): a field from HA's list in a preset's slot or cell, as the editor would put it. */

#define HA_CHART_SPAN_S 86400 /* HA's values come about once a sync: a chart of a day */

static const char *const k_visuals[] = { [HA_SHOW_CHART] = "a chart", [HA_SHOW_BAR] = "a bar",
                                         [HA_SHOW_RING] = "a ring", [HA_SHOW_GAUGE] = "a gauge" };
static const ui_vis_as_t k_as[] = { [HA_SHOW_VALUE] = UI_VIS_VALUE, [HA_SHOW_CHART] = UI_VIS_CHART,
                                    [HA_SHOW_BAR] = UI_VIS_BAR,     [HA_SHOW_RING] = UI_VIS_RING,
                                    [HA_SHOW_GAUGE] = UI_VIS_GAUGE };

/* "outside in home s2", "outside in tall cell 2", or with the preset alone. */
static void where(const ha_place_t *pl, bool slot, char *out, size_t size)
{
    if (!slot) {
        snprintf(out, size, "%s in %s", pl->key, pl->preset);
    } else if (pl->slot[0]) {
        snprintf(out, size, "%s in %s %s", pl->key, pl->preset, pl->slot);
    } else {
        snprintf(out, size, "%s in %s cell %d", pl->key, pl->preset, pl->cell);
    }
}

/* The preset and slot (or cell) `pl` names, with its rectangle; false and why for one that isn't there or can't take
 * an MQTT field. */
static bool locate(const ui_presets_t *ps, const ha_place_t *pl, int *preset, int *slot, gfx_rect_t *rect,
                   const char **why)
{
    *preset = ui_presets_find(ps, pl->preset);
    if (*preset < 0) {
        *why = "no such preset";
        return false;
    }
    const ui_preset_t *p = &ps->presets[*preset];
    static char text[48];
    if (p->layout == UI_LAYOUT_SPLIT) {
        ui_split_geometry_t g;
        if (pl->slot[0]) {
            snprintf(text, sizeof(text), "%s is split, name a cell", p->id);
            *why = text;
            return false;
        }
        if (!ui_split_layout(p->split, ui_split_area(), &g) || pl->cell > g.cells) {
            snprintf(text, sizeof(text), "it has %d cell%s", g.cells, g.cells == 1 ? "" : "s");
            *why = text;
            return false;
        }
        *slot = pl->cell - 1;
        *rect = g.cell[*slot];
        if (ui_split_field_size(UI_FK_NUMBER, rect->w, rect->h) < 0 && ui_split_field_size(UI_FK_TEXT, rect->w, rect->h) < 0) {
            *why = "the cell is too small for a field";
            return false;
        }
        return true;
    }
    const ui_layout_t *layout = ui_layout((ui_layout_id_t)p->layout);
    if (pl->cell != 0) {
        snprintf(text, sizeof(text), "%s isn't split", p->id);
        *why = text;
        return false;
    }
    *slot = layout != NULL ? ui_slot_by_name(layout, pl->slot) : -1;
    if (*slot < 0) {
        *why = "no such slot";
        return false;
    }
    *rect = layout->slots[*slot].rect;
    if (!(layout->slots[*slot].kinds & (UI_KIND(UI_FK_NUMBER) | UI_KIND(UI_FK_TEXT)))) {
        *why = "the slot takes neither numbers nor texts";
        return false;
    }
    return true;
}

static bool same_place(const ha_place_t *a, const ha_place_t *b)
{
    return strcmp(a->preset, b->preset) == 0 && strcmp(a->slot, b->slot) == 0 && a->cell == b->cell;
}

static bool placed_now(const ha_place_t *now, int now_count, const ha_place_t *b)
{
    for (int i = 0; i < now_count; i++) {
        if (same_place(&now[i], b)) {
            return true;
        }
    }
    return false;
}

/* The slot still shows `key`'s field: HA's to empty. */
static bool shows_key(const ui_presets_t *ps, int preset, int slot, const char *key)
{
    char name[5 + HA_KEY_LEN];
    ui_presets_field_name(ps, (ui_field_id_t)ps->presets[preset].slots[slot], name, sizeof(name));
    return strncmp(name, "mqtt.", 5) == 0 && strcmp(name + 5, key) == 0;
}

/* One place, or false with why. */
static bool apply_one(ui_presets_t *ps, const ha_place_t *pl, const char **why)
{
    int preset, slot;
    gfx_rect_t rect;
    if (!locate(ps, pl, &preset, &slot, &rect, why)) {
        return false;
    }
    ui_visual_t vis = { .as = (uint8_t)k_as[pl->show] };
    if (pl->show != HA_SHOW_VALUE) {
        static char text[40];
        if (!ui_visual_fits((ui_vis_as_t)vis.as, rect.w, rect.h)) {
            snprintf(text, sizeof(text), "%s needs more room", k_visuals[pl->show]);
            *why = text;
            return false;
        }
        bool chart = pl->show == HA_SHOW_CHART;
        vis.span_s = chart ? (pl->span_s != 0 ? pl->span_s : HA_CHART_SPAN_S) : 0;
        if (chart && !ui_visual_span_ok(vis.span_s)) {
            *why = "a chart's span is 10 s to 1 h, or whole hours to 24 h";
            return false;
        }
        vis.min_mode = (uint8_t)(pl->has_min ? UI_LIMIT_VALUE : chart ? UI_LIMIT_AUTO : UI_LIMIT_FIELD);
        vis.max_mode = (uint8_t)(pl->has_max ? UI_LIMIT_VALUE : chart ? UI_LIMIT_AUTO : UI_LIMIT_FIELD);
        vis.min = pl->min;
        vis.max = pl->max;
        vis.numbers = chart;
    }
    char name[5 + HA_KEY_LEN];
    snprintf(name, sizeof(name), "mqtt.%s", pl->key);
    ui_field_id_t field = ui_presets_field_by_name(ps, name);
    if (field == UI_FIELD_NONE) {
        *why = "the presets name 32 MQTT fields already";
        return false;
    }
    if (!ui_presets_set_visual(ps, preset, slot, pl->show == HA_SHOW_VALUE ? NULL : &vis)) {
        *why = "the presets have no room for another visual";
        return false;
    }
    ps->presets[preset].slots[slot] = (uint8_t)field;
    return true;
}

bool ui_presets_apply_places(ui_presets_t *ps, const ha_place_t *before, int before_count, const ha_place_t *now,
                             int now_count, int *refused, char *why, size_t why_size)
{
    static ui_presets_t was; /* the app task's alone: no copy of this size on its stack */
    was = *ps;
    *refused = 0;
    why[0] = '\0';
    for (int i = 0; i < before_count; i++) { /* the slots HA stops placing, while they still show its field */
        int preset, slot;
        gfx_rect_t rect;
        const char *ignored;
        if (!placed_now(now, now_count, &before[i]) && locate(ps, &before[i], &preset, &slot, &rect, &ignored) &&
            shows_key(ps, preset, slot, before[i].key)) {
            ps->presets[preset].slots[slot] = UI_FIELD_NONE;
            ui_presets_set_visual(ps, preset, slot, NULL);
        }
    }
    for (int i = 0; i < now_count; i++) {
        const char *reason = NULL;
        if (!apply_one(ps, &now[i], &reason)) {
            if ((*refused)++ == 0) {
                char at[64];
                where(&now[i], strcmp(reason, "no such preset") != 0, at, sizeof(at));
                snprintf(why, why_size, "%s: %s", at, reason);
            }
        }
    }
    return memcmp(&was, ps, sizeof(was)) != 0;
}
