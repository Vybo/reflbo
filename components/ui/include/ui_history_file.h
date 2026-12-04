#pragma once

#include <stddef.h>
#include <stdint.h>

#include "ui_history.h"

/*
 * The charts' history in flash (D50, spec §5.3): a series as a file, with UTC times, and a file's past back into a
 * series after a restart, a night's deep sleep or a power-off. Pure C, host-built; the app owns the files.
 *
 * Little-endian: "rhst", version (u16), the series' name (UI_HIST_NAME_LEN bytes), the save's UTC time (ms, i64),
 * the counts of values and minutes (u16 each); each value as (ms before the save, i32; the value, f32; NaN a break);
 * each minute as (its start, ms before the save, i32; min, mean, max, f32; a break in it, u8); a CRC-32 of all that.
 */

#define UI_HIST_FILE_VERSION 1
#define UI_HIST_FILE_HEADER (4 + 2 + UI_HIST_NAME_LEN + 8 + 2 + 2)
#define UI_HIST_FILE_MAX (UI_HIST_FILE_HEADER + UI_HIST_VALUES * 8 + (UI_HIST_MINUTES + 1) * 17 + 4)

/* The series' values and minutes of the last 24 h before `now_ms` (its clock) as a file, the wall clock at that
 * instant being `now_utc_ms`. 0 when it doesn't fit, or when `now_utc_ms` is before 2024: no valid clock. */
size_t ui_series_to_file(const ui_series_t *s, uint32_t now_ms, int64_t now_utc_ms, uint8_t *out, size_t size);
/* The file's past into `s`, before what `s` holds already, with a break between: values and minutes within 24 h
 * before `now_utc_ms`, on `now_ms`'s clock; what `s` holds wins where they overlap. Marks `s` restored. False, with
 * `s` untouched, for a file that isn't valid: its magic, version, CRC or length, or another series' name. */
bool ui_series_from_file(ui_series_t *s, const uint8_t *in, size_t len, uint32_t now_ms, int64_t now_utc_ms);

typedef enum {
    UI_HIST_SAVED,        /* every charted series is in flash, or there is none */
    UI_HIST_NO_CLOCK,     /* values only in RAM: no valid clock to date them */
    UI_HIST_LEFT_UNSAVED, /* values only in RAM though the clock is valid: a write failed */
} ui_hist_save_state_t;
/* What a save left behind (D50: Save and power off says so); `h` NULL: no chart. */
ui_hist_save_state_t ui_history_save_state(const ui_history_t *h, bool clock_valid);
