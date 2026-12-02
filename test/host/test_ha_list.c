#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "ha_list.h"
#include "unity.h"

/* HA's field list (D48, spec §12.12): the blueprint's fields, with the page's rules, and where each shows. */

static ha_list_t s_l;
static char s_err[128];

void setUp(void)
{
    memset(&s_l, 0xAA, sizeof(s_l));
    s_err[0] = '\0';
}

void tearDown(void) {}

static bool parse(const char *json)
{
    return ha_list_from_json(json, &s_l, s_err, sizeof(s_err));
}

static void test_fields_and_their_places(void)
{
    const char *json =
        "{\"schema\":1,\"fields\":["
        "{\"key\":\"outside\",\"topic\":\"reflbo/reflbo-bb94/ha/outside\",\"kind\":\"number\",\"label\":\"Outside\","
        "\"unit\":\"\\u00b0C\",\"precision\":1,\"place\":[{\"preset\":\"home\",\"slot\":\"s2\",\"show\":\"chart\","
        "\"span_s\":7200},{\"preset\":\"grid\",\"cell\":3,\"show\":\"gauge\",\"min\":-20,\"max\":40}]},"
        "{\"key\":\"door\",\"topic\":\"reflbo/reflbo-bb94/ha/door\",\"kind\":\"text\",\"label\":\"Door\","
        "\"place\":[{\"preset\":\"home\",\"slot\":\"s3\"}]},"
        "{\"key\":\"washer\",\"topic\":\"reflbo/reflbo-bb94/ha/washer\",\"kind\":\"text\"}]}";
    TEST_ASSERT_TRUE_MESSAGE(parse(json), s_err);
    TEST_ASSERT_EQUAL_UINT8(3, s_l.fields.count);
    TEST_ASSERT_EQUAL_STRING("outside", s_l.fields.field[0].key);
    TEST_ASSERT_EQUAL_UINT8(1, s_l.fields.field[0].precision);
    TEST_ASSERT_EQUAL_UINT16(3, s_l.place_count);
    const ha_place_t *p = &s_l.place[0];
    TEST_ASSERT_EQUAL_STRING("outside", p->key);
    TEST_ASSERT_EQUAL_STRING("home", p->preset);
    TEST_ASSERT_EQUAL_STRING("s2", p->slot);
    TEST_ASSERT_EQUAL_UINT8(0, p->cell);
    TEST_ASSERT_EQUAL_UINT8(HA_SHOW_CHART, p->show);
    TEST_ASSERT_EQUAL_UINT32(7200, p->span_s);
    TEST_ASSERT_FALSE(p->has_min || p->has_max);
    p = &s_l.place[1];
    TEST_ASSERT_EQUAL_STRING("grid", p->preset);
    TEST_ASSERT_EQUAL_STRING("", p->slot);
    TEST_ASSERT_EQUAL_UINT8(3, p->cell);
    TEST_ASSERT_EQUAL_UINT8(HA_SHOW_GAUGE, p->show);
    TEST_ASSERT_TRUE(p->has_min && p->has_max);
    TEST_ASSERT_EQUAL_FLOAT(-20.0f, p->min);
    TEST_ASSERT_EQUAL_FLOAT(40.0f, p->max);
    p = &s_l.place[2];
    TEST_ASSERT_EQUAL_STRING("door", p->key);
    TEST_ASSERT_EQUAL_UINT8(HA_SHOW_VALUE, p->show); /* a value by default */
    TEST_ASSERT_EQUAL_UINT32(0, p->span_s);         /* none given: the board's default for HA's charts */
}

/* No fields at all is a list too: HA's fields and placements go. So is an empty payload (the automation went). */
static void test_an_empty_list_clears(void)
{
    TEST_ASSERT_TRUE_MESSAGE(parse("{\"schema\":1,\"fields\":[]}"), s_err);
    TEST_ASSERT_EQUAL_UINT8(0, s_l.fields.count);
    TEST_ASSERT_EQUAL_UINT16(0, s_l.place_count);
    TEST_ASSERT_TRUE_MESSAGE(parse(""), s_err);
    TEST_ASSERT_EQUAL_UINT8(0, s_l.fields.count);
    TEST_ASSERT_EQUAL_UINT16(0, s_l.place_count);
}

/* A structural error refuses the list whole and says why, as the page's file does (spec §12.5). */
static void test_a_bad_list_is_refused_with_the_reason(void)
{
#define F(place) "{\"schema\":1,\"fields\":[{\"key\":\"t\",\"topic\":\"x/t\",\"kind\":\"number\",\"place\":" place "}]}"
    static const struct {
        const char *json;
        const char *err;
    } k_cases[] = {
        { F("{}"), "field t: place must be a list" },
        { F("[1]"), "field t: a place must be an object" },
        { F("[{\"slot\":\"s1\"},{\"slot\":\"s2\"},{\"slot\":\"s3\"},{\"slot\":\"s4\"},{\"slot\":\"s5\"}]"),
          "field t: at most 4 places" },
        { F("[{\"preset\":\"Home\",\"slot\":\"s1\"}]"), "field t: a place's preset is an id: a-z, 0-9, - or _" },
        { F("[{\"preset\":\"home\"}]"), "field t: a place names a slot or a cell" },
        { F("[{\"preset\":\"home\",\"slot\":\"s1\",\"cell\":2}]"), "field t: a place names a slot or a cell" },
        { F("[{\"preset\":\"home\",\"slot\":\"s 1\"}]"), "field t: a slot is 1-7 characters of a-z and 0-9" },
        { F("[{\"preset\":\"home\",\"cell\":25}]"), "field t: a cell is 1 to 24" },
        { F("[{\"preset\":\"home\",\"cell\":0}]"), "field t: a cell is 1 to 24" },
        { F("[{\"preset\":\"home\",\"slot\":\"s1\",\"show\":\"pie\"}]"),
          "field t: show is value, chart, bar, ring or gauge" },
        { F("[{\"preset\":\"home\",\"slot\":\"s1\",\"show\":\"chart\",\"span_s\":5}]"),
          "field t: a chart's span_s is 10 to 86400" },
        { F("[{\"preset\":\"home\",\"slot\":\"s1\",\"show\":\"bar\",\"min\":5,\"max\":5}]"),
          "field t: min must be below max" },
        { F("[{\"preset\":\"home\",\"slot\":\"s1\",\"show\":\"bar\",\"min\":\"5\"}]"), "field t: min is a number" },
        { "{\"schema\":1,\"fields\":[{\"key\":\"T\",\"topic\":\"x/t\"}]}",
          "field 1: a key is 1-23 characters of a-z, 0-9 or _" },
        { "not json", "not valid JSON" },
    };
#undef F
    for (size_t i = 0; i < sizeof(k_cases) / sizeof(k_cases[0]); i++) {
        TEST_ASSERT_FALSE_MESSAGE(parse(k_cases[i].json), k_cases[i].json);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(k_cases[i].err, s_err, k_cases[i].json);
    }
}

/* Spec §12.12: the page's fields first, then HA's; HA's whose key a page field has, or past the 32nd, are left out.
 * The mask marks the merged fields that came from HA. */
static void test_the_page_fields_come_first(void)
{
    static ha_fields_t page, ha, out;
    memset(&page, 0, sizeof(page));
    memset(&ha, 0, sizeof(ha));
    static const char *const k_page[] = { "a", "b" }, *const k_ha[] = { "b", "c" };
    for (int i = 0; i < 2; i++) {
        snprintf(page.field[page.count++].key, HA_KEY_LEN, "%s", k_page[i]);
        snprintf(ha.field[ha.count++].key, HA_KEY_LEN, "%s", k_ha[i]);
    }
    char why[96];
    uint32_t mask = 0;
    TEST_ASSERT_EQUAL_INT(1, ha_fields_merge(&page, &ha, &out, &mask, why, sizeof(why)));
    TEST_ASSERT_EQUAL_UINT8(3, out.count);
    TEST_ASSERT_EQUAL_STRING("a", out.field[0].key);
    TEST_ASSERT_EQUAL_STRING("b", out.field[1].key);
    TEST_ASSERT_EQUAL_STRING("c", out.field[2].key);
    TEST_ASSERT_EQUAL_HEX32(1u << 2, mask);
    TEST_ASSERT_EQUAL_STRING("b: the page has it", why);
    memset(&page, 0, sizeof(page));
    for (int i = 0; i < 30; i++) {
        snprintf(page.field[page.count++].key, HA_KEY_LEN, "p%d", i);
    }
    memset(&ha, 0, sizeof(ha));
    for (int i = 0; i < 5; i++) {
        snprintf(ha.field[ha.count++].key, HA_KEY_LEN, "h%d", i);
    }
    TEST_ASSERT_EQUAL_INT(3, ha_fields_merge(&page, &ha, &out, &mask, why, sizeof(why)));
    TEST_ASSERT_EQUAL_UINT8(HA_FIELDS_MAX, out.count);
    TEST_ASSERT_EQUAL_HEX32(3u << 30, mask);
    TEST_ASSERT_EQUAL_STRING("h2: past the 32nd field", why); /* the first one left out */
}

/* The list's hash: the same list again writes nothing (spec §12.12). */
static void test_the_hash_follows_the_payload(void)
{
    const char *a = "{\"schema\":1,\"fields\":[]}";
    TEST_ASSERT_EQUAL_UINT32(ha_list_hash(a, strlen(a)), ha_list_hash(a, strlen(a)));
    TEST_ASSERT_NOT_EQUAL(ha_list_hash(a, strlen(a)), ha_list_hash("{\"schema\":1}", 12));
    TEST_ASSERT_NOT_EQUAL(0, ha_list_hash("", 0)); /* never NVS's "none" */
}

/* The list as the page reads it back: the fields in the page's file format, each with its places. */
static void test_the_list_round_trips(void)
{
    const char *json = "{\"schema\":1,\"fields\":[{\"key\":\"outside\",\"topic\":\"t/o\",\"kind\":\"number\","
                       "\"place\":[{\"preset\":\"home\",\"cell\":2,\"show\":\"ring\",\"max\":100}]}]}";
    TEST_ASSERT_TRUE_MESSAGE(parse(json), s_err);
    static char out[2048];
    TEST_ASSERT_TRUE(ha_list_to_json(&s_l, NULL, out, sizeof(out)) > 0);
    TEST_ASSERT_NULL(strstr(out, "note"));
    static ha_list_t back;
    TEST_ASSERT_TRUE_MESSAGE(ha_list_from_json(out, &back, s_err, sizeof(s_err)), out);
    TEST_ASSERT_EQUAL_UINT16(1, back.place_count);
    TEST_ASSERT_EQUAL_UINT8(2, back.place[0].cell);
    TEST_ASSERT_EQUAL_UINT8(HA_SHOW_RING, back.place[0].show);
    TEST_ASSERT_TRUE(back.place[0].has_max && !back.place[0].has_min);
    TEST_ASSERT_EQUAL_FLOAT(100.0f, back.place[0].max);
    TEST_ASSERT_EQUAL_STRING("outside", back.fields.field[0].key);
}

/* What the last list left out, for the page (spec §12.12): a note beside the fields, JSON-escaped. */
static void test_the_list_carries_a_note(void)
{
    TEST_ASSERT_TRUE_MESSAGE(parse("{\"schema\":1,\"fields\":[]}"), s_err);
    static char out[512];
    const char *note = "list refused: field t: \"x\" isn't a key";
    TEST_ASSERT_TRUE(ha_list_to_json(&s_l, note, out, sizeof(out)) > 0);
    cJSON *root = cJSON_Parse(out);
    TEST_ASSERT_NOT_NULL_MESSAGE(root, out);
    TEST_ASSERT_EQUAL_STRING(note, cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "note")));
    TEST_ASSERT_EQUAL_INT(0, cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(root, "fields")));
    cJSON_Delete(root);
    TEST_ASSERT_TRUE(ha_list_to_json(&s_l, "", out, sizeof(out)) > 0);
    TEST_ASSERT_NULL(strstr(out, "note"));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_fields_and_their_places);
    RUN_TEST(test_an_empty_list_clears);
    RUN_TEST(test_a_bad_list_is_refused_with_the_reason);
    RUN_TEST(test_the_page_fields_come_first);
    RUN_TEST(test_the_hash_follows_the_payload);
    RUN_TEST(test_the_list_round_trips);
    RUN_TEST(test_the_list_carries_a_note);
    return UNITY_END();
}
