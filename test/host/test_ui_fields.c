#define _POSIX_C_SOURCE 200809L /* setenv() in fixture_zone() */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "context_fixtures.h"
#include "ui_fields.h"
#include "ui_radar.h"
#include "ui_solar.h"
#include "unity.h"

static ui_context_t s_ctx;

void setUp(void)
{
    s_ctx = fixture_context();
}

void tearDown(void) {}

static ui_value_t resolve(ui_field_id_t f)
{
    ui_value_t v;
    ui_resolve(&s_ctx, f, &v);
    return v;
}

static void test_names_map_both_ways(void)
{
    for (int f = UI_FIELD_NONE + 1; f < UI_FIELD_COUNT; f++) {
        const ui_field_info_t *info = ui_field_info((ui_field_id_t)f);
        TEST_ASSERT_NOT_NULL(info);
        TEST_ASSERT_EQUAL(f, ui_field_by_name(info->id));
    }
    TEST_ASSERT_EQUAL(UI_FIELD_NONE, ui_field_by_name("env.nope"));
    TEST_ASSERT_EQUAL(UI_FIELD_NONE, ui_field_by_name(NULL));
    TEST_ASSERT_NULL(ui_field_info(UI_FIELD_NONE));
    TEST_ASSERT_NULL(ui_field_info(UI_FIELD_COUNT));
}

static void test_temperature_rounds_to_tenths_with_unit_and_trend(void)
{
    ui_value_t v = resolve(UI_FIELD_ENV_TEMP);
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, v.state);
    TEST_ASSERT_EQUAL_STRING("23.4", v.text);
    TEST_ASSERT_EQUAL_STRING("°C", v.unit);
    TEST_ASSERT_EQUAL_INT(1, v.trend); /* +0.7 °C in the last hour, over the 0.5 °C threshold */
    TEST_ASSERT_EQUAL_STRING("Temperature", v.label);
}

static void test_fahrenheit_converts_values(void)
{
    s_ctx.fahrenheit = true;
    ui_value_t v = resolve(UI_FIELD_ENV_TEMP);
    TEST_ASSERT_EQUAL_STRING("74.1", v.text);
    TEST_ASSERT_EQUAL_STRING("°F", v.unit);
}

static void test_humidity_battery_and_days_left(void)
{
    TEST_ASSERT_EQUAL_STRING("45", resolve(UI_FIELD_ENV_HUM).text);
    ui_value_t bat = resolve(UI_FIELD_BAT_LEVEL);
    TEST_ASSERT_EQUAL_STRING("87", bat.text);
    TEST_ASSERT_EQUAL_STRING("3.92 V", bat.extra);
    TEST_ASSERT_EQUAL(DS_BAT_DISCHARGING, bat.battery);
    ui_value_t days = resolve(UI_FIELD_BAT_DAYS);
    TEST_ASSERT_EQUAL_STRING("8.5", days.text);
    TEST_ASSERT_EQUAL_STRING("d", days.unit);
    ds_set(&s_fix_ds, DS_BAT_DAYS, 123, FIX_NOW);
    TEST_ASSERT_EQUAL_STRING("12", resolve(UI_FIELD_BAT_DAYS).text); /* whole days from 10 on */
}

static void test_clock_fields_follow_the_time_and_language(void)
{
    ui_value_t t = resolve(UI_FIELD_TIME_CLOCK);
    TEST_ASSERT_EQUAL_STRING("20:48", t.text);
    TEST_ASSERT_EQUAL_STRING("", t.unit);
    s_ctx.clock_24h = false;
    t = resolve(UI_FIELD_TIME_CLOCK);
    TEST_ASSERT_EQUAL_STRING("8:48", t.text);
    TEST_ASSERT_EQUAL_STRING("PM", t.unit);
    ui_value_t d = resolve(UI_FIELD_DATE_DAY);
    TEST_ASSERT_EQUAL_STRING("Friday 25 September", d.text);
    TEST_ASSERT_EQUAL_STRING("Fri 25 Sep", d.extra);
    TEST_ASSERT_EQUAL_STRING("39", resolve(UI_FIELD_DATE_WEEK).text);
    ui_value_t m = resolve(UI_FIELD_MOON_PHASE);
    TEST_ASSERT_EQUAL_INT(4, m.moon.index); /* full moon on 26 September 2026 */
    TEST_ASSERT_EQUAL_STRING("Full moon", m.text);
    TEST_ASSERT_EQUAL_STRING("Full", m.short_text);
}

static void test_invalid_time_shows_dashes_and_hides_the_date(void)
{
    s_ctx.time_valid = false;
    ui_value_t t = resolve(UI_FIELD_TIME_CLOCK);
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, t.state);
    TEST_ASSERT_EQUAL_STRING("--:--", t.text);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_DATE_DAY).state);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_DATE_WEEK).state);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_MOON_PHASE).state);
}

static void test_english_has_no_name_days_or_holidays_and_weather_waits_for_a_sync(void)
{
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_DATE_NAMEDAY).state);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_DATE_HOLIDAY).state);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_WX_NOW).state);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_AQ_INDEX).state);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_POLLEN_TOP).state);
}

static void test_the_weather_now_and_today_come_from_the_forecast(void)
{
    fixture_forecast(&s_fix_ds, FIX_NOW - 3600);
    ui_value_t v = resolve(UI_FIELD_WX_NOW);
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, v.state);
    TEST_ASSERT_EQUAL_STRING("14", v.text); /* 14.2 °C, whole degrees */
    TEST_ASSERT_EQUAL_STRING("°C", v.unit);
    TEST_ASSERT_EQUAL_STRING("Partly cloudy", v.extra);
    TEST_ASSERT_EQUAL_STRING("Feels like 12°C", v.detail);
    TEST_ASSERT_TRUE(v.night); /* 20:48, and the current block says it is night */
    v = resolve(UI_FIELD_WX_TODAY);
    TEST_ASSERT_EQUAL_STRING("18° / 9°", v.text);
    TEST_ASSERT_EQUAL_STRING("Rain", v.extra);
    TEST_ASSERT_EQUAL_INT(60, v.percent);
    s_ctx.fahrenheit = true;
    TEST_ASSERT_EQUAL_STRING("58", resolve(UI_FIELD_WX_NOW).text); /* 14.2 °C = 57.6 °F */
}

static void test_the_hourly_strip_starts_at_the_next_hour_every_two_hours(void)
{
    fixture_forecast(&s_fix_ds, FIX_NOW - 3600);
    ui_value_t v = resolve(UI_FIELD_WX_HOURLY);
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, v.state);
    TEST_ASSERT_EQUAL_INT(6, v.series_count);
    TEST_ASSERT_EQUAL_STRING("21", v.series[0].label);
    TEST_ASSERT_EQUAL_STRING("23", v.series[1].label);
    TEST_ASSERT_EQUAL_STRING("07", v.series[5].label);
    TEST_ASSERT_TRUE(v.series[0].night);
    TEST_ASSERT_FALSE(v.series[5].night); /* 07:30 is after sunrise in late September */
    v = resolve(UI_FIELD_WX_DAILY);
    TEST_ASSERT_EQUAL_INT(3, v.series_count);
    TEST_ASSERT_EQUAL_STRING("Fri", v.series[0].label);
    TEST_ASSERT_EQUAL_STRING("18°", v.series[0].temp);
    TEST_ASSERT_EQUAL_STRING("9°", v.series[0].temp2);
    TEST_ASSERT_EQUAL_STRING("Sun", v.series[2].label);
}

static void test_rain_in_the_next_two_hours_says_when(void)
{
    ui_context_t ctx = fixture_context();
    fixture_forecast(&s_fix_ds, FIX_NOW - 3600);
    ui_value_t v;
    ui_resolve(&ctx, UI_FIELD_WX_RAIN2H, &v);
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, v.state);
    TEST_ASSERT_EQUAL(UI_FK_SERIES, v.kind);
    TEST_ASSERT_EQUAL_INT(UI_RAIN_STEPS, v.series_count);
    TEST_ASSERT_EQUAL_STRING("Rain from 21:45", v.text); /* 20:48 now: the fifth quarter hour */
    TEST_ASSERT_EQUAL_STRING("", v.extra);
    TEST_ASSERT_EQUAL_UINT8(0, v.rain_mm10[0]); /* 20:45-21:00, Open-Meteo's entry at 21:00 */
    TEST_ASSERT_EQUAL_UINT8(2, v.rain_mm10[4]); /* 21:45-22:00 */
    TEST_ASSERT_EQUAL_UINT8(40, v.rain_prob[4]);
    ctx.clock_24h = false;
    ui_resolve(&ctx, UI_FIELD_WX_RAIN2H, &v);
    TEST_ASSERT_EQUAL_STRING("Rain from 9:45 PM", v.text);

    fixture_rain_now(&s_fix_ds);
    ui_resolve(&ctx, UI_FIELD_WX_RAIN2H, &v);
    TEST_ASSERT_EQUAL_STRING("Rain now", v.text);
    TEST_ASSERT_EQUAL_STRING("1.2 mm/h", v.extra); /* 0.3 mm in the quarter hour */
    ctx.lang = lang_get("cs");
    ui_resolve(&ctx, UI_FIELD_WX_RAIN2H, &v);
    TEST_ASSERT_EQUAL_STRING("Prší", v.text);
    TEST_ASSERT_EQUAL_STRING("1,2 mm/h", v.extra);

    fixture_rain_dry(&s_fix_ds);
    ctx.lang = lang_get("en");
    ui_resolve(&ctx, UI_FIELD_WX_RAIN2H, &v);
    TEST_ASSERT_EQUAL_STRING("Dry for 2 h", v.text);
}

static void test_rain_needs_its_two_hours_stored_and_ages_like_the_forecast(void)
{
    ui_context_t ctx = fixture_context();
    fixture_forecast(&s_fix_ds, FIX_NOW - 3600);
    ui_value_t v;
    ctx.now = (time_t)ds_weather(&s_fix_ds)->rain.t0 + 23 * 3600; /* four quarter hours left */
    ui_resolve(&ctx, UI_FIELD_WX_RAIN2H, &v);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, v.state);
    ctx.now = (time_t)ds_weather(&s_fix_ds)->rain.t0 + 22 * 3600; /* just the two hours */
    ui_resolve(&ctx, UI_FIELD_WX_RAIN2H, &v);
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, v.state);

    ctx = fixture_context();
    fixture_forecast(&s_fix_ds, FIX_NOW - 3 * 3600);
    ds_set_forecast_ttl(&s_fix_ds, 2 * 3600); /* an interval sync of an hour that missed two */
    ui_resolve(&ctx, UI_FIELD_WX_RAIN2H, &v);
    TEST_ASSERT_EQUAL(UI_VALUE_STALE, v.state);
    TEST_ASSERT_EQUAL_UINT32(3 * 3600, v.age_s);

    ds_weather_t w = *ds_weather(&s_fix_ds);
    memset(w.rain.mm10, DS_RAIN_NONE, sizeof(w.rain.mm10)); /* Open-Meteo sent nulls: no data, not a dry spell */
    ds_set_weather(&s_fix_ds, &w);
    ui_resolve(&ctx, UI_FIELD_WX_RAIN2H, &v);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, v.state);
    w.rain.t0 = 0; /* a forecast from before M6 */
    ds_set_weather(&s_fix_ds, &w);
    ui_resolve(&ctx, UI_FIELD_WX_RAIN2H, &v);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, v.state);
}

static void test_the_rain_map_shows_a_frame_with_its_time(void)
{
    ui_value_t v = resolve(UI_FIELD_RAIN_MAP);
    TEST_ASSERT_EQUAL(UI_FK_RAIN_MAP, v.kind);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, v.state); /* no radar at all */
    static radar_frame_t f;
    static ui_radar_t r;
    r = (ui_radar_t){ .wx_zoom_q = 26 };
    s_ctx.radar = &r;
    v = resolve(UI_FIELD_RAIN_MAP);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, v.state); /* before the first frame */
    f.time = (uint32_t)(FIX_NOW - 8 * 60);
    r.frame = &f;
    v = resolve(UI_FIELD_RAIN_MAP);
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, v.state);
    TEST_ASSERT_EQUAL_STRING("20:40", v.text);
    TEST_ASSERT_EQUAL_PTR(&r, v.radar);
    f.time = (uint32_t)(FIX_NOW - 3 * 3600);
    v = resolve(UI_FIELD_RAIN_MAP);
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, v.state); /* its age shows on the map, never as stale (spec §5.1) */
    TEST_ASSERT_EQUAL_UINT32(3 * 3600, v.age_s);
}

static void test_a_forecast_older_than_its_ttl_is_stale(void)
{
    fixture_forecast(&s_fix_ds, FIX_NOW - 30 * 3600);
    ui_value_t v = resolve(UI_FIELD_WX_TODAY);
    TEST_ASSERT_EQUAL(UI_VALUE_STALE, v.state);
    TEST_ASSERT_EQUAL_UINT32(30 * 3600, v.age_s);
}

static void test_the_sun_rises_and_sets_over_brno(void)
{
    ui_value_t v = resolve(UI_FIELD_SUN_TIMES);
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, v.state);
    TEST_ASSERT_EQUAL_STRING("06:44", v.text); /* 2026-09-25: Open-Meteo says 06:44 and 18:45 */
    TEST_ASSERT_EQUAL_STRING("18:45", v.extra);
    TEST_ASSERT_EQUAL_STRING("12 h 1 min, -4 min", v.detail); /* D26: Open-Meteo has 3.6 min less than the 24th */
}

/* The sun's next event, for a cell with room for one time (owner, 2026-10-05): the sunrise before it, the sunset in
 * the day, tomorrow's sunrise after the sunset. */
static void test_the_sun_names_its_next_event(void)
{
    s_ctx.local_day = FIX_DAY + 1; /* tomorrow's sunrise, to compare with */
    s_ctx.now = FIX_NOW + 86400;
    char tomorrow[16];
    snprintf(tomorrow, sizeof(tomorrow), "%s", resolve(UI_FIELD_SUN_TIMES).text);
    s_ctx = fixture_context(); /* 20:48, after the sunset */
    ui_value_t v = resolve(UI_FIELD_SUN_TIMES);
    TEST_ASSERT_FALSE(v.set_next);
    TEST_ASSERT_EQUAL_STRING(tomorrow, v.short_text);
    TEST_ASSERT_NOT_EQUAL(0, strcmp(v.text, tomorrow)); /* not today's */
    s_ctx.now = FIX_NOW - 8 * 3600 - 48 * 60; /* 12:00 */
    s_ctx.local = fixture_local(12, 0, 0);
    v = resolve(UI_FIELD_SUN_TIMES);
    TEST_ASSERT_TRUE(v.set_next);
    TEST_ASSERT_EQUAL_STRING("18:45", v.short_text);
    s_ctx.now = FIX_NOW - 15 * 3600 - 48 * 60; /* 05:00 */
    s_ctx.local = fixture_local(5, 0, 0);
    v = resolve(UI_FIELD_SUN_TIMES);
    TEST_ASSERT_FALSE(v.set_next);
    TEST_ASSERT_EQUAL_STRING("06:44", v.short_text);
}

static void test_air_quality_and_pollen_name_their_band_and_level(void)
{
    fixture_forecast(&s_fix_ds, FIX_NOW - 3600);
    ui_value_t v = resolve(UI_FIELD_AQ_INDEX);
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, v.state);
    TEST_ASSERT_EQUAL_STRING("38", v.text); /* 20:00's entry */
    TEST_ASSERT_EQUAL_STRING("Fair", v.extra);
    v = resolve(UI_FIELD_AQ_PM25);
    TEST_ASSERT_EQUAL_STRING("11", v.text);
    TEST_ASSERT_EQUAL_STRING("µg/m³", v.unit);
    v = resolve(UI_FIELD_POLLEN_TOP);
    TEST_ASSERT_EQUAL_STRING("Moderate", v.text); /* grass, 6 grains/m³ */
    TEST_ASSERT_EQUAL_STRING("Grass", v.extra);
    v = resolve(UI_FIELD_POLLEN_RAGWEED);
    TEST_ASSERT_EQUAL_STRING("Low", v.text);
    TEST_ASSERT_EQUAL_STRING("1/m³", v.extra);
    TEST_ASSERT_EQUAL_STRING("None", resolve(UI_FIELD_POLLEN_BIRCH).text);
}

static void test_the_uv_index_reads_rounded_in_the_who_bands(void)
{
    fixture_forecast(&s_fix_ds, FIX_NOW - 3600);
    s_ctx.now = FIX_NOW - 7 * 3600 - 48 * 60; /* 13:00, the peak: 4.5 */
    ui_value_t v = resolve(UI_FIELD_AQ_UV);
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, v.state);
    TEST_ASSERT_EQUAL_STRING("5", v.text);
    TEST_ASSERT_EQUAL_STRING("Moderate", v.extra);
    TEST_ASSERT_EQUAL_INT(5, v.bands);
    s_ctx.now = FIX_NOW; /* 20:48: night, 0 */
    TEST_ASSERT_EQUAL_STRING("Low", resolve(UI_FIELD_AQ_UV).extra);
}

static void test_old_readings_are_stale_with_their_age(void)
{
    s_ctx.now = FIX_NOW + 3 * 3600;
    ui_value_t v = resolve(UI_FIELD_ENV_TEMP);
    TEST_ASSERT_EQUAL(UI_VALUE_STALE, v.state);
    TEST_ASSERT_EQUAL_UINT32(3 * 3600, v.age_s);
    TEST_ASSERT_EQUAL_STRING("23.4", v.text);
}

static void test_numbers_with_decimals_carry_a_whole_number_form(void)
{
    TEST_ASSERT_EQUAL_STRING("23", resolve(UI_FIELD_ENV_TEMP).short_text); /* 23.4 */
    ds_set(&s_fix_ds, DS_ENV_TEMP, -1250, FIX_NOW);
    ui_value_t v = resolve(UI_FIELD_ENV_TEMP);
    TEST_ASSERT_EQUAL_STRING("-12.5", v.text);
    TEST_ASSERT_EQUAL_STRING("-13", v.short_text); /* half away from zero */
    s_ctx.fahrenheit = true;
    ds_set(&s_fix_ds, DS_ENV_TEMP, 3820, FIX_NOW);
    v = resolve(UI_FIELD_ENV_TEMP);
    TEST_ASSERT_EQUAL_STRING("100.8", v.text);
    TEST_ASSERT_EQUAL_STRING("101", v.short_text);
    TEST_ASSERT_EQUAL_STRING("9", resolve(UI_FIELD_BAT_DAYS).short_text); /* 8.5 */
    TEST_ASSERT_EQUAL_STRING("", resolve(UI_FIELD_ENV_HUM).short_text);   /* no decimals to drop */
}

/* mqtt.<key> (spec §12.5): the mapping's label and unit, the value in the device's language. */
static void test_mqtt_fields_come_from_the_store(void)
{
    fixture_mqtt(&s_ctx);
    ui_value_t v = resolve(FIX_MQTT(0));
    TEST_ASSERT_EQUAL(FIX_MQTT(0), v.field);
    TEST_ASSERT_EQUAL(UI_FK_NUMBER, v.kind);
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, v.state);
    TEST_ASSERT_EQUAL_STRING("Outside", v.label);
    TEST_ASSERT_EQUAL_STRING("21.5", v.text);
    TEST_ASSERT_EQUAL_STRING("22", v.short_text);
    TEST_ASSERT_EQUAL_STRING("\xC2\xB0" "C", v.unit);
    v = resolve(FIX_MQTT(1));
    TEST_ASSERT_EQUAL_STRING("612", v.text);
    TEST_ASSERT_EQUAL_STRING("", v.short_text); /* no decimals to drop */
    TEST_ASSERT_EQUAL_STRING("ppm", v.unit);
    v = resolve(FIX_MQTT(2));
    TEST_ASSERT_EQUAL(UI_FK_TEXT, v.kind);
    TEST_ASSERT_EQUAL_STRING("Front door", v.label);
    TEST_ASSERT_EQUAL_STRING("Closed", v.text);
    TEST_ASSERT_EQUAL_STRING("", v.unit);
    s_ctx.lang = lang_get("cs");
    TEST_ASSERT_EQUAL_STRING("21,5", resolve(FIX_MQTT(0)).text);
    s_ctx.lang = lang_get("en");
    /* the largest values a payload brings: the whole number rounds without overflow, where long is 32 bits */
    s_fix_mqtt.entry[0].number = INT32_MAX;
    TEST_ASSERT_EQUAL_STRING("214748364.7", resolve(FIX_MQTT(0)).text);
    TEST_ASSERT_EQUAL_STRING("214748365", resolve(FIX_MQTT(0)).short_text);
    s_fix_mqtt.entry[0].number = -INT32_MAX;
    TEST_ASSERT_EQUAL_STRING("-214748365", resolve(FIX_MQTT(0)).short_text);
}

static void test_mqtt_values_go_stale_with_their_age(void)
{
    fixture_mqtt(&s_ctx);
    ui_value_t v = resolve(FIX_MQTT(3));
    TEST_ASSERT_EQUAL(UI_VALUE_STALE, v.state);
    TEST_ASSERT_EQUAL_UINT32(3 * 3600, v.age_s);
    TEST_ASSERT_EQUAL_STRING("1.24", v.text);
    TEST_ASSERT_EQUAL_STRING("kW", v.unit);
}

/* A mapped key without a value yet is missing; a key no mapping names is an empty slot (spec §12.5). */
static void test_unmapped_keys_are_empty_slots(void)
{
    fixture_mqtt(&s_ctx);
    ui_value_t v = resolve(FIX_MQTT(4));
    TEST_ASSERT_EQUAL(FIX_MQTT(4), v.field);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, v.state);
    TEST_ASSERT_EQUAL(UI_FK_TEXT, v.kind);
    TEST_ASSERT_EQUAL_STRING("Washer", v.label);
    TEST_ASSERT_EQUAL(UI_FIELD_NONE, resolve(FIX_MQTT(5)).field); /* window */
    TEST_ASSERT_EQUAL(UI_FIELD_NONE, resolve(FIX_MQTT(7)).field); /* no such key */
    s_ctx.mqtt = NULL;
    TEST_ASSERT_EQUAL(UI_FIELD_NONE, resolve(FIX_MQTT(0)).field);
}

/* A time (D40, spec §12.5) reads as the clock shows times: today's as the time, the weekday and the time
 * within six days, the date beyond; a past time the same way. Friday 20:48 now. */
static void test_mqtt_times_read_as_the_clock(void)
{
    fixture_mqtt(&s_ctx);
    ui_value_t v = resolve(FIX_MQTT(6));
    TEST_ASSERT_EQUAL(FIX_MQTT(6), v.field);
    TEST_ASSERT_EQUAL(UI_FK_TEXT, v.kind); /* drawn as words */
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, v.state);
    TEST_ASSERT_EQUAL_STRING("Alarm", v.label);
    TEST_ASSERT_EQUAL_STRING("23:48", v.text);
    TEST_ASSERT_EQUAL_STRING("", v.unit);
    s_ctx.clock_24h = false;
    TEST_ASSERT_EQUAL_STRING("11:48 PM", resolve(FIX_MQTT(6)).text);
    s_ctx.clock_24h = true;
    static const struct {
        int64_t from_now_s;
        const char *text;
    } k_cases[] = {
        { 10 * 3600, "Sat 06:48" },     /* tomorrow */
        { 6 * 86400, "Thu 20:48" },     /* the sixth day on */
        { 7 * 86400, "2 Oct" },         /* beyond: the date */
        { -2 * 3600, "18:48" },         /* earlier today */
        { -86400, "Thu 20:48" },        /* yesterday */
        { -7 * 86400 - 3600, "18 Sep" }, /* a week ago */
    };
    for (size_t i = 0; i < sizeof(k_cases) / sizeof(k_cases[0]); i++) {
        s_fix_mqtt.entry[5].time = (uint32_t)(FIX_NOW + k_cases[i].from_now_s);
        TEST_ASSERT_EQUAL_STRING(k_cases[i].text, resolve(FIX_MQTT(6)).text);
    }
    s_ctx.lang = lang_get("cs");
    TEST_ASSERT_EQUAL_STRING("18. 9.", resolve(FIX_MQTT(6)).text);
    s_fix_mqtt.entry[5].time = (uint32_t)(FIX_NOW + 10 * 3600);
    TEST_ASSERT_EQUAL_STRING("So 06:48", resolve(FIX_MQTT(6)).text);
    s_ctx.lang = lang_get("en");
    s_ctx.time_valid = false; /* no today to count from: the date */
    TEST_ASSERT_EQUAL_STRING("26 Sep", resolve(FIX_MQTT(6)).text);
}

/* A date alone (D40) shows as its date, today's too: it has no time to show. */
static void test_mqtt_dates_read_as_dates(void)
{
    fixture_mqtt(&s_ctx);
    s_fix_mqtt.entry[5].date_only = true;
    s_fix_mqtt.entry[5].time = 1790373600; /* Saturday 26 September, local midnight */
    TEST_ASSERT_EQUAL_STRING("26 Sep", resolve(FIX_MQTT(6)).text);
    s_fix_mqtt.entry[5].time = 1790287200; /* today */
    TEST_ASSERT_EQUAL_STRING("25 Sep", resolve(FIX_MQTT(6)).text);
    s_ctx.lang = lang_get("cs");
    TEST_ASSERT_EQUAL_STRING("25. 9.", resolve(FIX_MQTT(6)).text);
    s_ctx.lang = lang_get("en");
}

/* HA's unknown and unavailable (D40): the slot draws as missing, with its label. */
static void test_mqtt_no_value_is_missing(void)
{
    fixture_mqtt(&s_ctx);
    ha_value_t none = { .kind = HA_KIND_TIME, .none = true };
    ha_store_set(&s_fix_mqtt, 5, &none, FIX_NOW - 60);
    ui_value_t v = resolve(FIX_MQTT(6));
    TEST_ASSERT_EQUAL(FIX_MQTT(6), v.field);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, v.state);
    TEST_ASSERT_EQUAL_STRING("Alarm", v.label);
    TEST_ASSERT_EQUAL_STRING("", v.text);
}

/* ha.message (spec §5.1, §12.7): the latest message, stale after 24 h whatever KEY did, gone once cleared. */
static void test_the_message_field(void)
{
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_HA_MESSAGE).state); /* no store */
    fixture_mqtt(&s_ctx);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_HA_MESSAGE).state); /* no message */
    ha_store_set_message(&s_fix_mqtt, "Washing machine done", FIX_NOW - 600);
    ha_store_dismiss(&s_fix_mqtt); /* the banner's; the field still shows it */
    ui_value_t v = resolve(UI_FIELD_HA_MESSAGE);
    TEST_ASSERT_EQUAL(UI_FK_TEXT, v.kind);
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, v.state);
    TEST_ASSERT_EQUAL_STRING("Message", v.label);
    TEST_ASSERT_EQUAL_STRING("Washing machine done", v.text);
    s_ctx.now = FIX_NOW + 86400;
    v = resolve(UI_FIELD_HA_MESSAGE);
    TEST_ASSERT_EQUAL(UI_VALUE_STALE, v.state);
    TEST_ASSERT_EQUAL_UINT32(86400 + 600, v.age_s);
    ha_store_set_message(&s_fix_mqtt, "", FIX_NOW);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_HA_MESSAGE).state);
}

static void test_none_resolves_to_missing(void)
{
    ui_value_t v = resolve(UI_FIELD_NONE);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, v.state);
    TEST_ASSERT_EQUAL(UI_FIELD_NONE, v.field);
}

/* --- the PV forecast and the house (M6d) --- */

#define FIX_1320 (FIX_NOW - 7 * 3600 - 28 * 60) /* 13:20 CEST on the fixture's day */

static solar_forecast_t s_forecast;
static energy_reading_t s_reading;
static energy_day_t s_day;
static ui_solar_t s_solar;

/* A forecast fetched at 05:48 for the fixture's day and the next, and a reading at 13:17 with today's midnight
 * reading at 00:02; the context at 13:20. */
static void with_solar(void)
{
    memset(&s_forecast, 0, sizeof(s_forecast));
    s_forecast.day = FIX_DAY;
    s_forecast.fetched = (uint32_t)(FIX_NOW - 15 * 3600);
    s_forecast.q[0][51] = 360; /* 12:45: the day's peak, 3.6 kW */
    s_forecast.q[0][53] = 350; /* 13:15-13:30 */
    s_forecast.q[0][54] = 86;  /* 0.86 kW */
    s_forecast.q[1][48] = 100;
    s_forecast.wh[0] = 18400;
    s_forecast.wh[1] = 1400;
    s_forecast.wh[2] = 27400;
    energy_day_init(&s_day);
    s_day.day = FIX_DAY;
    s_day.base_at = (uint32_t)(FIX_1320 - 13 * 3600 - 18 * 60); /* 00:02 */
    s_day.base_to_wh = 1000000;
    s_day.base_from_wh = 2000000;
    s_reading = (energy_reading_t){ .at = (uint32_t)(FIX_1320 - 180), .pv_w = 3420, .grid_w = -2560, .load_w = 860,
                                    .bat_w = 0, .soc = -1, .inverter = 4, .yield_wh = 9400,
                                    .to_grid_wh = 1004900, .from_grid_wh = 2000600 };
    s_solar = (ui_solar_t){ .forecast = &s_forecast, .forecast_ttl_s = 26 * 3600, .reading = &s_reading,
                            .day = &s_day, .battery = false };
    s_ctx.solar = &s_solar;
    s_ctx.now = FIX_1320;
    s_ctx.local = fixture_local(13, 20, 0);
}

static void test_the_forecast_fields_read_the_quarter_hour_now(void)
{
    with_solar();
    ui_value_t v = resolve(UI_FIELD_PV_NOW);
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, v.state);
    TEST_ASSERT_EQUAL_STRING("3.50", v.text); /* 13:15-13:30 */
    TEST_ASSERT_EQUAL_STRING("3.5", v.short_text);
    TEST_ASSERT_EQUAL_STRING("kW", v.unit);
    TEST_ASSERT_EQUAL_STRING("Forecast now", v.label);
    v = resolve(UI_FIELD_PV_TODAY);
    TEST_ASSERT_EQUAL_STRING("18.4", v.text);
    TEST_ASSERT_EQUAL_STRING("18", v.short_text);
    TEST_ASSERT_EQUAL_STRING("kWh", v.unit);
    v = resolve(UI_FIELD_PV_LEFT); /* two thirds of 13:15's and all of 13:30's: 583 + 215 Wh */
    TEST_ASSERT_EQUAL_STRING("0.8", v.text);
    TEST_ASSERT_EQUAL_STRING("", v.short_text); /* small values keep their decimals */
    v = resolve(UI_FIELD_PV_TOMORROW);
    TEST_ASSERT_EQUAL_STRING("1.4", v.text);
    v = resolve(UI_FIELD_PV_PEAK);
    TEST_ASSERT_EQUAL_STRING("3.60", v.text);
    TEST_ASSERT_EQUAL_STRING("12:45", v.extra);
    s_ctx.clock_24h = false;
    v = resolve(UI_FIELD_PV_PEAK);
    TEST_ASSERT_EQUAL_STRING("12:45 PM", v.extra);
}

/* Under 1 kW a power is whole watts, as the SolaX app shows it (owner, 2026-10-06): "0.39 kW" said less than
 * "390 W"; from 1 kW it is kW, shortened from 1 kW to one decimal and from 10 kW to none. */
static void test_a_power_under_1_kw_is_watts_and_kilowatts_shorten_from_one(void)
{
    with_solar();
    s_forecast.q[0][53] = 86;
    ui_value_t v = resolve(UI_FIELD_PV_NOW);
    TEST_ASSERT_EQUAL_STRING("860", v.text);
    TEST_ASSERT_EQUAL_STRING("W", v.unit);
    TEST_ASSERT_EQUAL_STRING("", v.short_text);
    s_forecast.q[0][53] = 99; /* 990 W */
    v = resolve(UI_FIELD_PV_NOW);
    TEST_ASSERT_EQUAL_STRING("990", v.text);
    TEST_ASSERT_EQUAL_STRING("W", v.unit);
    s_forecast.q[0][53] = 100; /* 1 kW */
    v = resolve(UI_FIELD_PV_NOW);
    TEST_ASSERT_EQUAL_STRING("1.00", v.text);
    TEST_ASSERT_EQUAL_STRING("1.0", v.short_text);
    TEST_ASSERT_EQUAL_STRING("kW", v.unit);
    s_forecast.q[0][53] = 1234; /* 12.34 kW: one decimal from 10 kW */
    v = resolve(UI_FIELD_PV_NOW);
    TEST_ASSERT_EQUAL_STRING("12.3", v.text);
    TEST_ASSERT_EQUAL_STRING("12", v.short_text);
    s_forecast.q[0][53] = 19999; /* 199.99 kW */
    v = resolve(UI_FIELD_PV_NOW);
    TEST_ASSERT_EQUAL_STRING("200.0", v.text);
    TEST_ASSERT_EQUAL_STRING("200", v.short_text);
    s_forecast.wh[0] = 9949;
    v = resolve(UI_FIELD_PV_TODAY);
    TEST_ASSERT_EQUAL_STRING("9.9", v.text);
    TEST_ASSERT_EQUAL_STRING("", v.short_text);
    s_ctx.lang = lang_get("cs");
    v = resolve(UI_FIELD_PV_TODAY);
    TEST_ASSERT_EQUAL_STRING("9,9", v.text);
    TEST_ASSERT_EQUAL_STRING("Předpověď dnes", v.label);
}

static void test_after_midnight_tomorrow_is_today(void)
{
    with_solar();
    s_ctx.now += 86400;
    s_ctx.local_day = FIX_DAY + 1;
    TEST_ASSERT_EQUAL_STRING("1.4", resolve(UI_FIELD_PV_TODAY).text);
    TEST_ASSERT_EQUAL_STRING("27.4", resolve(UI_FIELD_PV_TOMORROW).text); /* the third day's total */
    TEST_ASSERT_EQUAL_STRING("0", resolve(UI_FIELD_PV_NOW).text);
    TEST_ASSERT_EQUAL_STRING("W", resolve(UI_FIELD_PV_NOW).unit);
    s_ctx.now += 86400;
    s_ctx.local_day = FIX_DAY + 2;
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_PV_NOW).state); /* no quarter hours for that day */
    TEST_ASSERT_EQUAL_STRING("27.4", resolve(UI_FIELD_PV_TODAY).text);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_PV_TOMORROW).state);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_PV_LEFT).state);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_PV_PEAK).state);
}

static void test_the_forecast_goes_stale_after_its_wait(void)
{
    with_solar();
    s_ctx.now = (time_t)s_forecast.fetched + 26 * 3600 + 60;
    ui_value_t v = resolve(UI_FIELD_PV_TODAY);
    TEST_ASSERT_EQUAL(UI_VALUE_STALE, v.state);
    TEST_ASSERT_EQUAL_UINT32(26 * 3600 + 60, v.age_s);
    s_solar.forecast_ttl_s = 0; /* sync mode manual: never stale, only old */
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, resolve(UI_FIELD_PV_TODAY).state);
}

static void test_without_a_forecast_or_a_reading_the_fields_are_missing(void)
{
    with_solar();
    s_forecast.day = 0;
    s_reading.at = 0;
    for (int f = UI_FIELD_PV_NOW; f <= UI_FIELD_EN_SELF; f++) {
        TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve((ui_field_id_t)f).state);
    }
    s_ctx.solar = NULL;
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_PV_NOW).state);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_EN_PV).state);
    TEST_ASSERT_EQUAL_STRING("Solar", resolve(UI_FIELD_EN_PV).label);
}

static void test_the_house_now(void)
{
    with_solar();
    ui_value_t v = resolve(UI_FIELD_EN_PV);
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, v.state);
    TEST_ASSERT_EQUAL_STRING("3.42", v.text);
    TEST_ASSERT_EQUAL_STRING("kW", v.unit);
    v = resolve(UI_FIELD_EN_LOAD);
    TEST_ASSERT_EQUAL_STRING("860", v.text);
    TEST_ASSERT_EQUAL_STRING("W", v.unit);
    v = resolve(UI_FIELD_EN_GRID); /* exporting: its label in M and up, an arrow up in S and XS */
    TEST_ASSERT_EQUAL_STRING("2.56", v.text);
    TEST_ASSERT_EQUAL_STRING("Export", v.label);
    TEST_ASSERT_EQUAL_INT(1, v.trend);
    s_reading.grid_w = 430;
    v = resolve(UI_FIELD_EN_GRID);
    TEST_ASSERT_EQUAL_STRING("430", v.text);
    TEST_ASSERT_EQUAL_STRING("W", v.unit);
    TEST_ASSERT_EQUAL_STRING("Import", v.label);
    TEST_ASSERT_EQUAL_INT(-1, v.trend);
    s_reading.grid_w = -12; /* under 20 W flows nowhere */
    v = resolve(UI_FIELD_EN_GRID);
    TEST_ASSERT_EQUAL_STRING("Grid", v.label);
    TEST_ASSERT_EQUAL_INT(0, v.trend);
}

static void test_the_home_battery(void)
{
    with_solar();
    s_reading.soc = 64;
    s_reading.bat_w = 1200;
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_EN_BATTERY).state); /* it doesn't show */
    s_solar.battery = true;
    ui_value_t v = resolve(UI_FIELD_EN_BATTERY);
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, v.state);
    TEST_ASSERT_EQUAL_STRING("64", v.text);
    TEST_ASSERT_EQUAL_STRING("%", v.unit);
    TEST_ASSERT_EQUAL_INT(64, v.percent);
    TEST_ASSERT_EQUAL(DS_BAT_CHARGING, v.battery); /* the bolt */
    TEST_ASSERT_EQUAL_INT(0, v.trend);
    TEST_ASSERT_EQUAL_STRING("1.20 kW", v.extra); /* its power in M and up */
    TEST_ASSERT_EQUAL_STRING("Home battery", v.label);
    s_reading.bat_w = -800;
    v = resolve(UI_FIELD_EN_BATTERY);
    TEST_ASSERT_EQUAL(DS_BAT_DISCHARGING, v.battery);
    TEST_ASSERT_EQUAL_INT(-1, v.trend); /* the arrow down */
    TEST_ASSERT_EQUAL_STRING("800 W", v.extra);
    s_reading.bat_w = 5;
    TEST_ASSERT_EQUAL_STRING("", resolve(UI_FIELD_EN_BATTERY).extra);
    s_reading.soc = -1; /* shown, but the reply has no charge */
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_EN_BATTERY).state);
}

static void test_todays_totals(void)
{
    with_solar();
    ui_value_t v = resolve(UI_FIELD_EN_YIELD);
    TEST_ASSERT_EQUAL_STRING("9.4", v.text);
    TEST_ASSERT_EQUAL_STRING("kWh", v.unit);
    v = resolve(UI_FIELD_EN_EXPORT);
    TEST_ASSERT_EQUAL_STRING("4.9", v.text);
    TEST_ASSERT_EQUAL_INT(1, v.trend);
    v = resolve(UI_FIELD_EN_IMPORT);
    TEST_ASSERT_EQUAL_STRING("0.6", v.text);
    TEST_ASSERT_EQUAL_INT(-1, v.trend);
    v = resolve(UI_FIELD_EN_SELF);
    TEST_ASSERT_EQUAL_STRING("48", v.text); /* (9.4 - 4.9) / 9.4 */
    TEST_ASSERT_EQUAL_STRING("%", v.unit);
    s_day.base_at = 0; /* no reading near midnight */
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_EN_EXPORT).state);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_EN_IMPORT).state);
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_EN_SELF).state);
    TEST_ASSERT_EQUAL_STRING("9.4", resolve(UI_FIELD_EN_YIELD).text);
    s_ctx.now += 86400; /* yesterday's reading says nothing about today's totals */
    s_ctx.local_day = FIX_DAY + 1;
    TEST_ASSERT_EQUAL(UI_VALUE_MISSING, resolve(UI_FIELD_EN_YIELD).state);
    TEST_ASSERT_EQUAL(UI_VALUE_STALE, resolve(UI_FIELD_EN_PV).state); /* the power is stale, not gone */
}

static void test_a_reading_goes_stale_after_15_minutes(void)
{
    with_solar();
    s_ctx.now = (time_t)s_reading.at + 15 * 60;
    TEST_ASSERT_EQUAL(UI_VALUE_FRESH, resolve(UI_FIELD_EN_PV).state);
    s_ctx.now += 60;
    ui_value_t v = resolve(UI_FIELD_EN_PV);
    TEST_ASSERT_EQUAL(UI_VALUE_STALE, v.state);
    TEST_ASSERT_EQUAL_UINT32(16 * 60, v.age_s);
}

/* M7 (D44): every numeric field carries its number for the visuals (spec §5.3), in its base unit, and its own
 * range where it has one; other kinds, and a missing value, carry none. */
static void test_numeric_fields_carry_their_number(void)
{
    ui_value_t v = resolve(UI_FIELD_ENV_TEMP);
    TEST_ASSERT_TRUE(v.has_num);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 23.4f, v.num);
    TEST_ASSERT_FALSE(v.has_range);
    s_ctx.fahrenheit = true;
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 74.1f, resolve(UI_FIELD_ENV_TEMP).num);
    s_ctx.fahrenheit = false;
    v = resolve(UI_FIELD_ENV_HUM);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 45.0f, v.num);
    TEST_ASSERT_TRUE(v.has_range);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, v.range_min);
    TEST_ASSERT_EQUAL_FLOAT(100.0f, v.range_max);
    v = resolve(UI_FIELD_BAT_LEVEL);
    TEST_ASSERT_EQUAL_FLOAT(87.0f, v.num);
    TEST_ASSERT_TRUE(v.has_range);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 8.5f, resolve(UI_FIELD_BAT_DAYS).num);
    TEST_ASSERT_EQUAL_FLOAT(39.0f, resolve(UI_FIELD_DATE_WEEK).num); /* 25 September 2026 */
    TEST_ASSERT_FALSE(resolve(UI_FIELD_DATE_DAY).has_num);
    TEST_ASSERT_FALSE(resolve(UI_FIELD_MOON_PHASE).has_num);
    TEST_ASSERT_FALSE(resolve(UI_FIELD_AQ_INDEX).has_num); /* no forecast yet */
}

static void test_the_air_carries_its_numbers(void)
{
    fixture_forecast(&s_fix_ds, FIX_NOW - 3600);
    TEST_ASSERT_EQUAL_FLOAT(38.0f, resolve(UI_FIELD_AQ_INDEX).num);
    TEST_ASSERT_EQUAL_FLOAT(11.0f, resolve(UI_FIELD_AQ_PM25).num);
    s_ctx.now = FIX_NOW - 7 * 3600 - 48 * 60; /* 13:00, the peak */
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 4.5f, resolve(UI_FIELD_AQ_UV).num);
}

static void test_powers_are_kilowatts_and_energies_kilowatt_hours_whatever_the_text(void)
{
    with_solar();
    ui_value_t v = resolve(UI_FIELD_EN_LOAD); /* its text is "860" W */
    TEST_ASSERT_TRUE(v.has_num);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.86f, v.num);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 3.42f, resolve(UI_FIELD_EN_PV).num);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, -2.56f, resolve(UI_FIELD_EN_GRID).num); /* exporting */
    v = resolve(UI_FIELD_EN_SELF);
    TEST_ASSERT_TRUE(v.has_num && v.has_range);
    v = resolve(UI_FIELD_PV_TODAY);
    TEST_ASSERT_TRUE(v.has_num);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, (float)atof(v.text), v.num);
    TEST_ASSERT_FALSE(resolve(UI_FIELD_PV_CHART).has_num);
    TEST_ASSERT_FALSE(resolve(UI_FIELD_EN_FLOW).has_num);
}

/* MQTT fields beside M7's PC readings (M8): their names as presets.json and the history know them, and a number among
 * them takes a visual where its mapping is a number (D44). */
static void test_mqtt_fields_have_names_and_numbers_take_visuals(void)
{
    fixture_mqtt(&s_ctx);
    char name[32];
    TEST_ASSERT_EQUAL_UINT(12, ui_field_name(NULL, &s_fix_keys, FIX_MQTT(0), name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("mqtt.outdoor", name);
    TEST_ASSERT_EQUAL_UINT(0, ui_field_name(NULL, &s_fix_keys, FIX_MQTT(UI_MQTT_KEYS - 1), name, sizeof(name)));
    TEST_ASSERT_EQUAL_UINT(0, ui_field_name(NULL, NULL, FIX_MQTT(0), name, sizeof(name)));
    TEST_ASSERT_TRUE(ui_field_numeric(FIX_MQTT(2))); /* any MQTT field may be a number: its value decides */
    ui_value_t v = resolve(FIX_MQTT(0));
    TEST_ASSERT_TRUE(ui_value_numeric(&v));
    TEST_ASSERT_TRUE(v.has_num); /* a chart's point and a gauge's needle (found at D50's board check) */
    TEST_ASSERT_EQUAL_FLOAT(21.5f, v.num);
    v = resolve(FIX_MQTT(3)); /* power, 1.24 */
    TEST_ASSERT_TRUE(v.has_num);
    TEST_ASSERT_EQUAL_FLOAT(1.24f, v.num);
    v = resolve(FIX_MQTT(2)); /* door: a text */
    TEST_ASSERT_FALSE(v.has_num);
    TEST_ASSERT_FALSE(ui_value_numeric(&v));
    v = resolve(UI_FIELD_ENV_TEMP);
    TEST_ASSERT_TRUE(ui_value_numeric(&v));
}

/* The words a field copies into a fixed buffer fit it whole in every pack: the sky, the UV and air-quality bands
 * and the pollen types into `extra`, the Moon's short names into `short_text`, the days' unit into `unit` (D51:
 * the Polish pack's first "partly cloudy" took 24 bytes, one past `extra`). */
static void test_every_packs_words_fit_their_buffers(void)
{
    static const lang_str_t k_ranges[][2] = { { LS_WX_CLEAR, LS_WX_UNKNOWN },
                                              { LS_UV_LOW, LS_UV_EXTREME },
                                              { LS_AQ_GOOD, LS_AQ_EXTREMELY_POOR },
                                              { LS_POLLEN_ALDER, LS_POLLEN_RAGWEED } };
    ui_value_t v;
    for (int p = 0; p < LANG_PACK_COUNT; p++) {
        const lang_t *lang = lang_pack(p);
        char msg[48];
        for (size_t r = 0; r < sizeof(k_ranges) / sizeof(k_ranges[0]); r++) {
            for (int id = k_ranges[r][0]; id <= (int)k_ranges[r][1]; id++) {
                snprintf(msg, sizeof(msg), "%s string %d", lang->code, id);
                TEST_ASSERT_TRUE_MESSAGE(strlen(lang_str(lang, (lang_str_t)id)) < sizeof(v.extra), msg);
            }
        }
        for (int i = 0; i < 8; i++) {
            snprintf(msg, sizeof(msg), "%s moon %d", lang->code, i);
            TEST_ASSERT_TRUE_MESSAGE(strlen(lang->moon_phases_short[i]) < sizeof(v.short_text), msg);
        }
        TEST_ASSERT_TRUE(strlen(lang_str(lang, LS_DAYS_UNIT)) < sizeof(v.unit));
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_names_map_both_ways);
    RUN_TEST(test_every_packs_words_fit_their_buffers);
    RUN_TEST(test_temperature_rounds_to_tenths_with_unit_and_trend);
    RUN_TEST(test_fahrenheit_converts_values);
    RUN_TEST(test_humidity_battery_and_days_left);
    RUN_TEST(test_clock_fields_follow_the_time_and_language);
    RUN_TEST(test_invalid_time_shows_dashes_and_hides_the_date);
    RUN_TEST(test_english_has_no_name_days_or_holidays_and_weather_waits_for_a_sync);
    RUN_TEST(test_the_weather_now_and_today_come_from_the_forecast);
    RUN_TEST(test_the_hourly_strip_starts_at_the_next_hour_every_two_hours);
    RUN_TEST(test_rain_in_the_next_two_hours_says_when);
    RUN_TEST(test_rain_needs_its_two_hours_stored_and_ages_like_the_forecast);
    RUN_TEST(test_the_rain_map_shows_a_frame_with_its_time);
    RUN_TEST(test_a_forecast_older_than_its_ttl_is_stale);
    RUN_TEST(test_the_sun_rises_and_sets_over_brno);
    RUN_TEST(test_the_sun_names_its_next_event);
    RUN_TEST(test_air_quality_and_pollen_name_their_band_and_level);
    RUN_TEST(test_the_uv_index_reads_rounded_in_the_who_bands);
    RUN_TEST(test_old_readings_are_stale_with_their_age);
    RUN_TEST(test_none_resolves_to_missing);
    RUN_TEST(test_numbers_with_decimals_carry_a_whole_number_form);
    RUN_TEST(test_the_forecast_fields_read_the_quarter_hour_now);
    RUN_TEST(test_a_power_under_1_kw_is_watts_and_kilowatts_shorten_from_one);
    RUN_TEST(test_after_midnight_tomorrow_is_today);
    RUN_TEST(test_the_forecast_goes_stale_after_its_wait);
    RUN_TEST(test_without_a_forecast_or_a_reading_the_fields_are_missing);
    RUN_TEST(test_the_house_now);
    RUN_TEST(test_the_home_battery);
    RUN_TEST(test_todays_totals);
    RUN_TEST(test_a_reading_goes_stale_after_15_minutes);
    RUN_TEST(test_numeric_fields_carry_their_number);
    RUN_TEST(test_the_air_carries_its_numbers);
    RUN_TEST(test_powers_are_kilowatts_and_energies_kilowatt_hours_whatever_the_text);
    RUN_TEST(test_mqtt_fields_come_from_the_store);
    RUN_TEST(test_mqtt_values_go_stale_with_their_age);
    RUN_TEST(test_mqtt_times_read_as_the_clock);
    RUN_TEST(test_mqtt_no_value_is_missing);
    RUN_TEST(test_mqtt_dates_read_as_dates);
    RUN_TEST(test_unmapped_keys_are_empty_slots);
    RUN_TEST(test_mqtt_fields_have_names_and_numbers_take_visuals);
    RUN_TEST(test_the_message_field);
    return UNITY_END();
}
