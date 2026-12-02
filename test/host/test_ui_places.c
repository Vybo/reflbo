#include <stdio.h>
#include <string.h>

#include "ha_list.h"
#include "ui_fields.h"
#include "ui_preset.h"
#include "unity.h"

/* HA's placements (D48, spec §12.12): a field from HA's list in a preset's slot or cell, as a value or a visual, with
 * the editor's checks; the slots HA stops placing emptied. */

static ui_presets_t s_p;
static char s_why[96];

/* "home" on the classic layout; "tall" a split preset whose first cell is 400×23 (rows 1/4, then 1/3), too low for
 * any visual but a bar. */
static const char *const k_doc =
    "{\"schema\":1,\"active\":\"home\",\"cycle\":{\"enabled\":false,\"interval_s\":60},\"presets\":["
    "{\"id\":\"home\",\"name\":\"Home\",\"layout\":\"classic\",\"slots\":{\"s1\":\"env.temp\"}},"
    "{\"id\":\"tall\",\"name\":\"Tall\",\"layout\":\"split\",\"split\":{\"split\":\"rows\",\"ratio\":\"1/4\","
    "\"a\":{\"split\":\"rows\",\"ratio\":\"1/3\",\"a\":{},\"b\":{}},\"b\":{}}}]}";

void setUp(void)
{
    char err[128];
    TEST_ASSERT_TRUE_MESSAGE(ui_presets_from_json(k_doc, &s_p, err, sizeof(err)), err);
    s_why[0] = '\0';
}

void tearDown(void) {}

static ha_place_t place(const char *key, const char *preset, const char *slot, int cell, ha_show_t show)
{
    ha_place_t p;
    memset(&p, 0, sizeof(p));
    snprintf(p.key, sizeof(p.key), "%s", key);
    snprintf(p.preset, sizeof(p.preset), "%s", preset);
    snprintf(p.slot, sizeof(p.slot), "%s", slot);
    p.cell = (uint8_t)cell;
    p.show = (uint8_t)show;
    return p;
}

static int slot_of(const char *name)
{
    return ui_slot_by_name(ui_layout(UI_LAYOUT_CLASSIC), name);
}

static void test_a_chart_in_a_slot_and_a_value_in_a_cell(void)
{
    ha_place_t now[] = { place("outside", "home", "s2", 0, HA_SHOW_CHART), place("door", "tall", "", 2, HA_SHOW_VALUE) };
    int refused = -1;
    TEST_ASSERT_TRUE(ui_presets_apply_places(&s_p, NULL, 0, now, 2, &refused, s_why, sizeof(s_why)));
    TEST_ASSERT_EQUAL_INT(0, refused);
    char name[32];
    ui_presets_field_name(&s_p, (ui_field_id_t)s_p.presets[0].slots[slot_of("s2")], name, sizeof(name));
    TEST_ASSERT_EQUAL_STRING("mqtt.outside", name);
    const ui_visual_t *vis = ui_presets_visual(&s_p, 0, slot_of("s2"));
    TEST_ASSERT_NOT_NULL(vis);
    TEST_ASSERT_EQUAL_UINT8(UI_VIS_CHART, vis->as);
    TEST_ASSERT_EQUAL_UINT32(86400, vis->span_s); /* HA's values come about once a sync: a day by default */
    TEST_ASSERT_EQUAL_UINT8(UI_LIMIT_AUTO, vis->min_mode);
    ui_presets_field_name(&s_p, (ui_field_id_t)s_p.presets[1].slots[1], name, sizeof(name));
    TEST_ASSERT_EQUAL_STRING("mqtt.door", name);
    TEST_ASSERT_NULL(ui_presets_visual(&s_p, 1, 1));
    ui_presets_field_name(&s_p, (ui_field_id_t)s_p.presets[0].slots[slot_of("s1")], name, sizeof(name));
    TEST_ASSERT_EQUAL_STRING("env.temp", name); /* what HA doesn't place stays */
    /* the same placements again change nothing: presets.json isn't written */
    TEST_ASSERT_FALSE(ui_presets_apply_places(&s_p, now, 2, now, 2, &refused, s_why, sizeof(s_why)));
}

/* A visual's own range and a chart's span from HA; a span ui_visual_span_ok() refuses leaves that place out. */
static void test_a_visual_takes_its_range_and_span(void)
{
    ha_place_t now[] = { place("power", "home", "s3", 0, HA_SHOW_GAUGE), place("co2", "home", "s4", 0, HA_SHOW_CHART) };
    now[0].has_min = now[0].has_max = true;
    now[0].min = 0.0f;
    now[0].max = 7.0f;
    now[1].span_s = 5000; /* neither up to an hour from the values nor whole hours */
    int refused = 0;
    TEST_ASSERT_TRUE(ui_presets_apply_places(&s_p, NULL, 0, now, 2, &refused, s_why, sizeof(s_why)));
    TEST_ASSERT_EQUAL_INT(1, refused);
    TEST_ASSERT_EQUAL_STRING("co2 in home s4: a chart's span is 10 s to 1 h, or whole hours to 24 h", s_why);
    const ui_visual_t *vis = ui_presets_visual(&s_p, 0, slot_of("s3"));
    TEST_ASSERT_NOT_NULL(vis);
    TEST_ASSERT_EQUAL_UINT8(UI_VIS_GAUGE, vis->as);
    TEST_ASSERT_EQUAL_UINT8(UI_LIMIT_VALUE, vis->min_mode);
    TEST_ASSERT_EQUAL_FLOAT(7.0f, vis->max);
    TEST_ASSERT_EQUAL(UI_FIELD_NONE, s_p.presets[0].slots[slot_of("s4")]);
}

/* What can't be placed is left out with the first reason: an unknown preset, slot or cell, a visual with no room. */
static void test_a_place_that_cannot_be_is_left_out(void)
{
    static const struct {
        ha_place_t p;
        const char *why;
    } k_cases[] = {
        { { "a", "nowhere", "s1", 0, HA_SHOW_VALUE, false, false, 0, 0, 0 }, "a in nowhere: no such preset" },
        { { "a", "home", "s9", 0, HA_SHOW_VALUE, false, false, 0, 0, 0 }, "a in home s9: no such slot" },
        { { "a", "home", "", 2, HA_SHOW_VALUE, false, false, 0, 0, 0 }, "a in home cell 2: home isn't split" },
        { { "a", "tall", "", 4, HA_SHOW_VALUE, false, false, 0, 0, 0 }, "a in tall cell 4: it has 3 cells" },
        { { "a", "tall", "s1", 0, HA_SHOW_VALUE, false, false, 0, 0, 0 }, "a in tall s1: tall is split, name a cell" },
        { { "a", "tall", "", 1, HA_SHOW_GAUGE, false, false, 0, 0, 0 }, "a in tall cell 1: a gauge needs more room" },
    };
    for (size_t i = 0; i < sizeof(k_cases) / sizeof(k_cases[0]); i++) {
        setUp();
        int refused = 0;
        TEST_ASSERT_FALSE(ui_presets_apply_places(&s_p, NULL, 0, &k_cases[i].p, 1, &refused, s_why, sizeof(s_why)));
        TEST_ASSERT_EQUAL_INT(1, refused);
        TEST_ASSERT_EQUAL_STRING(k_cases[i].why, s_why);
    }
}

/* A slot HA no longer places is emptied, its visual with it; one changed since to another field stays as it is. */
static void test_a_slot_no_longer_placed_is_emptied(void)
{
    ha_place_t before[] = { place("outside", "home", "s2", 0, HA_SHOW_CHART), place("door", "home", "s3", 0, HA_SHOW_VALUE) };
    int refused = 0;
    TEST_ASSERT_TRUE(ui_presets_apply_places(&s_p, NULL, 0, before, 2, &refused, s_why, sizeof(s_why)));
    s_p.presets[0].slots[slot_of("s3")] = UI_FIELD_ENV_HUM; /* someone put another field there */
    TEST_ASSERT_TRUE(ui_presets_apply_places(&s_p, before, 2, NULL, 0, &refused, s_why, sizeof(s_why)));
    TEST_ASSERT_EQUAL(UI_FIELD_NONE, s_p.presets[0].slots[slot_of("s2")]);
    TEST_ASSERT_NULL(ui_presets_visual(&s_p, 0, slot_of("s2")));
    TEST_ASSERT_EQUAL(UI_FIELD_ENV_HUM, s_p.presets[0].slots[slot_of("s3")]);
}

/* A place moved to another slot leaves the old one empty in the same pass. */
static void test_a_moved_place_leaves_its_old_slot(void)
{
    ha_place_t before[] = { place("outside", "home", "s2", 0, HA_SHOW_VALUE) };
    ha_place_t now[] = { place("outside", "home", "s4", 0, HA_SHOW_VALUE) };
    int refused = 0;
    TEST_ASSERT_TRUE(ui_presets_apply_places(&s_p, NULL, 0, before, 1, &refused, s_why, sizeof(s_why)));
    TEST_ASSERT_TRUE(ui_presets_apply_places(&s_p, before, 1, now, 1, &refused, s_why, sizeof(s_why)));
    TEST_ASSERT_EQUAL(UI_FIELD_NONE, s_p.presets[0].slots[slot_of("s2")]);
    TEST_ASSERT_NOT_EQUAL(UI_FIELD_NONE, s_p.presets[0].slots[slot_of("s4")]);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_chart_in_a_slot_and_a_value_in_a_cell);
    RUN_TEST(test_a_visual_takes_its_range_and_span);
    RUN_TEST(test_a_place_that_cannot_be_is_left_out);
    RUN_TEST(test_a_slot_no_longer_placed_is_emptied);
    RUN_TEST(test_a_moved_place_leaves_its_old_slot);
    return UNITY_END();
}
