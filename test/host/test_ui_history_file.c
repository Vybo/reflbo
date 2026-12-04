#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ui_history.h"
#include "ui_history_file.h"
#include "unity.h"

/* D50 (spec §5.3): a series as a file, with UTC times, and the file's past back into a series after a restart, a
 * night's deep sleep or a power-off. */

#define MIN_MS 60000u
#define HOUR_MS 3600000u
#define T0 1796378400000LL /* 2026-12-04 10:00 UTC */

static ui_series_t *s_a, *s_b;
static uint8_t *s_file;
static ui_history_t s_h;

static ui_series_t *take(void)
{
    return calloc(1, sizeof(ui_series_t));
}

static void give(ui_series_t *s)
{
    free(s);
}

/* A series named `name`, fresh as ui_history_track() hands it out. */
static ui_series_t *fresh(const char *name)
{
    ui_history_init_lazy(&s_h, take, give);
    const char *names[] = { name };
    ui_history_track(&s_h, names, 1);
    return ui_history_find(&s_h, name);
}

void setUp(void)
{
    s_file = malloc(UI_HIST_FILE_MAX);
}

void tearDown(void)
{
    const char *none[] = { NULL };
    ui_history_track(&s_h, none, 0);
    free(s_a);
    free(s_b);
    s_a = s_b = NULL;
    free(s_file);
}

/* Values a minute apart, the last at `last_ms`. */
static void minutes_of(ui_series_t *s, uint32_t last_ms, int count, float first)
{
    for (int i = 0; i < count; i++) {
        ui_series_push(s, last_ms - (uint32_t)(count - 1 - i) * MIN_MS, first + (float)i);
    }
}

static int columns_with_values(const ui_series_t *s, uint32_t now_ms, uint32_t span_ms, int width)
{
    ui_hist_column_t cols[120];
    memset(cols, 0, sizeof(cols));
    return ui_series_columns(s, now_ms, span_ms, width, 0, width, cols);
}

static void test_a_series_round_trips(void)
{
    s_a = calloc(1, sizeof(ui_series_t));
    strcpy(s_a->name, "mqtt.qingping_co2");
    minutes_of(s_a, 1000000, 10, 500.0f);
    size_t len = ui_series_to_file(s_a, 1000000, T0, s_file, UI_HIST_FILE_MAX);
    TEST_ASSERT_TRUE(len > 0);
    s_b = calloc(1, sizeof(ui_series_t));
    strcpy(s_b->name, "mqtt.qingping_co2");
    TEST_ASSERT_TRUE(ui_series_from_file(s_b, s_file, len, 50000, T0 + HOUR_MS)); /* a reboot an hour later */
    TEST_ASSERT_EQUAL_UINT16(10, s_b->count);
    /* the newest value is an hour old now, the oldest an hour and 9 minutes */
    int newest = (s_b->head + UI_HIST_VALUES - 1) % UI_HIST_VALUES;
    TEST_ASSERT_EQUAL_FLOAT(509.0f, s_b->v[newest]);
    TEST_ASSERT_EQUAL_UINT32(HOUR_MS, 50000u - s_b->t_ms[newest]);
    TEST_ASSERT_TRUE(s_b->mcount >= 9); /* the finished minutes came back */
    TEST_ASSERT_TRUE(columns_with_values(s_b, 50000, 2 * HOUR_MS, 120) >= 9); /* a 2 h chart draws them */
}

/* Only the last 24 h, and nothing from after the new now (a clock set back). */
static void test_older_than_a_day_and_the_future_are_left_out(void)
{
    s_a = calloc(1, sizeof(ui_series_t));
    strcpy(s_a->name, "env.temp");
    uint32_t now = 100u * HOUR_MS;
    ui_series_push(s_a, now - 25u * HOUR_MS, 1.0f);
    ui_series_push(s_a, now - 10u * MIN_MS, 2.0f);
    size_t len = ui_series_to_file(s_a, now, T0, s_file, UI_HIST_FILE_MAX);
    TEST_ASSERT_TRUE(len > 0);
    s_b = calloc(1, sizeof(ui_series_t));
    strcpy(s_b->name, "env.temp");
    TEST_ASSERT_TRUE(ui_series_from_file(s_b, s_file, len, 5000, T0 + MIN_MS));
    TEST_ASSERT_EQUAL_UINT16(1, s_b->count);
    TEST_ASSERT_EQUAL_FLOAT(2.0f, s_b->v[(s_b->head + UI_HIST_VALUES - 1) % UI_HIST_VALUES]);
    free(s_b);
    s_b = calloc(1, sizeof(ui_series_t));
    strcpy(s_b->name, "env.temp");
    TEST_ASSERT_TRUE(ui_series_from_file(s_b, s_file, len, 5000, T0 - 20 * (int64_t)MIN_MS)); /* 20 min back */
    TEST_ASSERT_EQUAL_UINT16(0, s_b->count); /* the 10-min-old value would be in the future */
}

static void test_a_bad_file_is_refused(void)
{
    s_a = calloc(1, sizeof(ui_series_t));
    strcpy(s_a->name, "env.temp");
    minutes_of(s_a, 1000000, 5, 20.0f);
    size_t len = ui_series_to_file(s_a, 1000000, T0, s_file, UI_HIST_FILE_MAX);
    s_b = calloc(1, sizeof(ui_series_t));
    strcpy(s_b->name, "env.temp");
    ui_series_t before = *s_b;
    uint8_t *bad = malloc(len);
    struct {
        size_t at;
        uint8_t xor;
        size_t len;
    } k_cases[] = { { len / 2, 0x01, len }, { 0, 0x20, len }, { 4, 0x02, len }, { 0, 0, len - 3 } };
    for (size_t i = 0; i < sizeof(k_cases) / sizeof(k_cases[0]); i++) {
        memcpy(bad, s_file, len);
        bad[k_cases[i].at] ^= k_cases[i].xor;
        TEST_ASSERT_FALSE_MESSAGE(ui_series_from_file(s_b, bad, k_cases[i].len, 5000, T0), "a damaged file");
        TEST_ASSERT_EQUAL_MEMORY(&before, s_b, sizeof(before));
    }
    strcpy(s_b->name, "env.hum"); /* another series' file */
    before = *s_b;
    TEST_ASSERT_FALSE(ui_series_from_file(s_b, s_file, len, 5000, T0));
    TEST_ASSERT_EQUAL_MEMORY(&before, s_b, sizeof(before));
    free(bad);
}

/* What a series took since the boot stays after the restored past, with a break between. */
static void test_the_past_goes_before_what_came_since(void)
{
    s_a = calloc(1, sizeof(ui_series_t));
    strcpy(s_a->name, "env.temp");
    minutes_of(s_a, 1000000, 5, 20.0f);
    size_t len = ui_series_to_file(s_a, 1000000, T0, s_file, UI_HIST_FILE_MAX);
    s_b = calloc(1, sizeof(ui_series_t));
    strcpy(s_b->name, "env.temp");
    minutes_of(s_b, 3 * MIN_MS, 3, 30.0f); /* 3 values since a boot 30 min after the save */
    TEST_ASSERT_TRUE(ui_series_from_file(s_b, s_file, len, 3 * MIN_MS, T0 + 30 * (int64_t)MIN_MS));
    TEST_ASSERT_EQUAL_UINT16(5 + 1 + 3, s_b->count);
    float want[] = { 20, 21, 22, 23, 24, NAN, 30, 31, 32 };
    uint32_t last_age = 0xFFFFFFFFu;
    for (int k = 0; k < 9; k++) {
        int i = (s_b->head + UI_HIST_VALUES - 9 + k) % UI_HIST_VALUES;
        if (isnan(want[k])) {
            TEST_ASSERT_TRUE(isnan(s_b->v[i]));
        } else {
            TEST_ASSERT_EQUAL_FLOAT(want[k], s_b->v[i]);
        }
        uint32_t a = 3 * MIN_MS - s_b->t_ms[i];
        TEST_ASSERT_TRUE_MESSAGE(a <= last_age, "in time order");
        last_age = a;
    }
    TEST_ASSERT_TRUE(columns_with_values(s_b, 3 * MIN_MS, HOUR_MS, 60) >= 7);
}

static void test_no_valid_clock_saves_nothing(void)
{
    s_a = calloc(1, sizeof(ui_series_t));
    strcpy(s_a->name, "env.temp");
    minutes_of(s_a, 1000000, 3, 20.0f);
    TEST_ASSERT_EQUAL_size_t(0, ui_series_to_file(s_a, 1000000, 1000, s_file, UI_HIST_FILE_MAX)); /* 1970 */
    TEST_ASSERT_EQUAL_size_t(0, ui_series_to_file(s_a, 1000000, T0, s_file, 16)); /* no room */
}

static void test_a_push_marks_it_unsaved(void)
{
    ui_series_t *s = fresh("mqtt.qingping_temperature");
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_EQUAL_UINT8(UI_HIST_FILE_PENDING, s->file);
    TEST_ASSERT_FALSE(s->unsaved);
    ui_series_push(s, 1000, 21.5f);
    TEST_ASSERT_TRUE(s->unsaved);
    s->unsaved = false;
    ui_series_break(s, 2000);
    TEST_ASSERT_TRUE(s->unsaved);
}

/* D50 review: Save and power off says what was saved: all of it, nothing for want of a clock, or less after a
 * failed write. */
static void test_the_save_state_says_what_is_left(void)
{
    ui_series_t *s = fresh("env.temp");
    TEST_ASSERT_EQUAL(UI_HIST_SAVED, ui_history_save_state(&s_h, true)); /* nothing new: all in flash */
    ui_series_push(s, 1000, 21.0f);
    TEST_ASSERT_EQUAL(UI_HIST_NO_CLOCK, ui_history_save_state(&s_h, false));
    TEST_ASSERT_EQUAL(UI_HIST_LEFT_UNSAVED, ui_history_save_state(&s_h, true)); /* a write failed */
    s->unsaved = false;
    TEST_ASSERT_EQUAL(UI_HIST_SAVED, ui_history_save_state(&s_h, true));
    TEST_ASSERT_EQUAL(UI_HIST_SAVED, ui_history_save_state(NULL, false)); /* no chart: nothing to keep */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_series_round_trips);
    RUN_TEST(test_older_than_a_day_and_the_future_are_left_out);
    RUN_TEST(test_a_bad_file_is_refused);
    RUN_TEST(test_the_past_goes_before_what_came_since);
    RUN_TEST(test_no_valid_clock_saves_nothing);
    RUN_TEST(test_a_push_marks_it_unsaved);
    RUN_TEST(test_the_save_state_says_what_is_left);
    return UNITY_END();
}
