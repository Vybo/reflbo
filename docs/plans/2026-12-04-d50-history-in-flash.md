# D50: the charts' history kept in flash — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** the charts' history (PSRAM, lost at deep sleep and restarts) is saved to `/fs/state/hist/` hourly and before night sleep, the critical sleep, every restart and Menu ▸ System ▸ Save and power off, and restored once the clock is valid.

**Architecture:** the file format and the merge of a file's past into a live series are pure (`components/ui/ui_history_file.c`, host-tested), with two flags in `ui_series_t` (taken since the last save; restored or not). `main/app_history.c` owns the files: a service on the app loop restores pending series and runs the hourly save; `app_history_save()` runs before night and critical sleep and, through an ESP-IDF shutdown handler, before every restart. The menu gets an action and a screen of its own.

**Tech Stack:** ESP-IDF 5.5.5 C17, LittleFS through `components/storage`, host tests with Unity and ctest, golden renders.

**Spec:** `docs/specs/2026-09-25-firmware-design.md` r68: D50, §5.3 (History and its sub-bullets), §5.7, §9.1, §14.3, §15.

## Global Constraints

- Files: `/fs/state/hist/<field name>.bin`, atomic (a new file, then a rename: `storage_write_atomic`), a header with a magic, a version, the save's UTC time and a CRC-32 (`util_crc32`).
- Only values and minutes within 24 h, with UTC times; at restore, older than 24 h, in the future, or a bad magic/version/CRC/name are left out, and a bad file is deleted.
- Nothing saved while the clock isn't valid; a series not restored yet is never saved over its file.
- Restore after the dashboard is drawn; at a night's timed end too (light idle only); not at the critical screen's KEY checks.
- Hourly: the first display update 60 min or more after the last save, only series that took a value since.
- A series given back has its file deleted.
- AGENTS.md §8: gotcha 33, big buffers in PSRAM (`EXT_RAM_BSS_ATTR` or `heap_caps_*` with `MALLOC_CAP_SPIRAM`), no ESP-IDF header in `components/ui`; docs in the same commit as the command and the menu item.

## Review Focus

1. Factory reset: its `esp_restart()` must not write history into the storage it just erased (Task 2: the shutdown handler checks a flag the reset sets; board check).
2. A restart from another task (the console's `reboot` runs on the console task): the save runs on the app task through `app_execute`, and a restart from the app task itself (`app_restart`) saves directly without deadlock (Task 2; board check of both).
3. No valid clock (no backup cell, after a power-off): no save, and the restore waits; a save must never write times from an invalid clock (Task 2 test through `ui_series_to_file` refusing `now_utc_ms` before 2024; board check after a PWR cycle).
4. A file from another version, a corrupted one, or one whose name doesn't match: deleted, no crash, the series starts empty (Task 1 tests).
5. `power idle deep`: no 760 KB read at every routine wake (Task 2: the night's end takes series only with light idle).

---

### Task 1: the file and the merge, pure

**Files:**
- Create: `components/ui/include/ui_history_file.h`, `components/ui/ui_history_file.c`
- Modify: `components/ui/include/ui_history.h` (two fields), `components/ui/ui_history.c` (set them), `components/ui/CMakeLists.txt` (SRCS), `test/host/CMakeLists.txt`
- Test: `test/host/test_ui_history_file.c`

**Interfaces:**
- Produces in `ui_series_t`: `bool unsaved;` (true after a push or a break; the app clears it after a save) and `uint8_t file;` (`UI_HIST_FILE_PENDING` when taken, `UI_HIST_FILE_DONE` once restored or found absent; `clear()` sets PENDING).
- Produces: `#define UI_HIST_FILE_MAX` (the largest file, header included); `size_t ui_series_to_file(const ui_series_t *s, uint32_t now_ms, int64_t now_utc_ms, uint8_t *out, size_t size)` — 0 when it doesn't fit or `now_utc_ms` is before 2024-01-01 (no valid clock); `bool ui_series_from_file(ui_series_t *s, const uint8_t *in, size_t len, uint32_t now_ms, int64_t now_utc_ms)` — false and `s` untouched for a bad magic, version, CRC, length or a name that isn't `s->name`; true: the file's values and minutes within 24 h before now, turned into `now_ms`'s uptime base, placed before what `s` already holds, with a break between when it holds anything.

- [ ] **Step 1: Write the failing tests** (`test_ui_history_file.c`):
  - `test_a_series_round_trips`: 10 values a minute apart and their finished minutes, saved at `now_ms` 1 000 000 and UTC T, restored into an empty series of the same name at `now_ms` 50 000 (a reboot) and UTC T + 3 600 000 → the same values with ages + 1 h, the same minutes; `ui_series_columns` over 2 h draws them.
  - `test_older_than_a_day_and_the_future_are_left_out`: values 25 h and 10 min before the save are restored as only the 10 min one; a file saved at T restored at T − 60 000 (the clock went back) keeps only what is before the new now.
  - `test_a_bad_file_is_refused`: a flipped byte (CRC), another magic, version 2, a length cut short, another series' name → false, the series untouched.
  - `test_the_past_goes_before_what_came_since`: a series that took 3 values since the boot, then restored → the old values, a break, the 3 new ones, in time order; minutes the same way.
  - `test_no_valid_clock_saves_nothing`: `now_utc_ms` of 1970 → 0.
  - `test_a_push_marks_it_unsaved`: a fresh series is `UI_HIST_FILE_PENDING` and not unsaved; a push sets `unsaved`.
- [ ] **Step 2:** `cmake --build build-host` → fails to build (the header doesn't exist).
- [ ] **Step 3:** implement; the file is little-endian: header (magic `"rhst"`, version 1, name, UTC ms of the save, value and minute counts, CRC-32 over the rest), then the values as (int32 ms before the save, float) and the minutes as (int32 minutes before the save's minute, min, mean, max, break).
- [ ] **Step 4:** `ctest --test-dir build-host -R test_ui_history` → pass; the whole host suite and `tools/idf.sh build` → clean.
- [ ] **Step 5: Commit** `feat(ui): the charts' history as a file, and its past back into a series (D50)`.

### Task 2: the board keeps it

**Files:**
- Create: `main/app_history.c`; Modify: `main/app_internal.h`, `main/CMakeLists.txt` (SRCS), `main/app_pc.c` (`app_pc_presets_changed`: names dropped → their files deleted; expose the history), `main/app.c` (save before night and critical sleep; the night's timed end takes the series with light idle; the service after each render), `main/app_ui.c` (the hourly check on the minute tick), `main/app_cmds.c` (`history status|save`)

**Interfaces:**
- Consumes: Task 1's `ui_series_to_file`, `ui_series_from_file`, `UI_HIST_FILE_*`, `unsaved`.
- Produces: `void app_history_init(void)` (registers the shutdown handler: `esp_register_shutdown_handler`), `void app_history_service(void)` (pending restores while the clock is valid; the hourly save when due), `int app_history_save(void)` (saves every unsaved, restored series; returns how many; nothing while the clock isn't valid), `void app_history_forget(const char *name)` (deletes the file), `void app_history_erasing(void)` (the factory reset's flag: no save after it), `void app_history_status(void)` (the console's lines: each series, its values and minutes, unsaved or not, file state, the last save's time and bytes).

- [ ] **Step 1:** `app_history.c`: files written with `storage_write_atomic` from a `UI_HIST_FILE_MAX` buffer in PSRAM; the shutdown handler saves through `app_execute` when it isn't on the app task, directly when it is, and not at all after `app_history_erasing()`; log `history: saved N series, B bytes in T ms`.
- [ ] **Step 2:** hooks: `enter_night_sleep()` and `enter_critical_sleep()` call `app_history_save()` first; `app_factory_reset()` calls `app_history_erasing()` before `storage_erase()`; the night's end at `main/app.c:275` calls `app_pc_presets_changed()` when the idle strategy is light; the app loop calls `app_history_service()` after a render; the minute tick calls it too (the hourly save).
- [ ] **Step 3:** console `history status|save`; `app_history_init()` from `come_alive()`.
- [ ] **Step 4:** `tools/idf.sh build` → clean; `ctest --test-dir build-host` → all pass.
- [ ] **Step 5: Commit** `feat(app): keep the charts' history in flash (D50)`.

### Task 3: Save and power off

**Files:**
- Modify: `components/ui/include/ui_menu.h`, `components/ui/ui_menu.c` (`UI_MI_SAVE_OFF`, an action under System, after Reboot), `components/locale/` (en, cs: `LS_M_SAVE_OFF` "Save and power off" / "Uložit a vypnout"; `LS_T_SAVED_HOLD_PWR` "Saved. Hold PWR now." / "Uloženo. Podržte PWR."), `components/ui/include/ui_screens.h` + the screen's source (`void ui_draw_power_off(gfx_fb_t *fb, const ui_context_t *ctx)`), `main/app_menu.c`, `main/app_ui.c` (the screen stays until a button), `test/host/screen_fixtures.h`, `test/host/golden/screen_power_off.pbm`
- Test: the menu's host test (the System section's items), the golden render

- [ ] **Step 1: Write the failing tests:** the menu test expects System's items Language, Reboot, Save and power off, Factory reset; a `power_off` screen fixture with no golden yet.
- [ ] **Step 2:** `ctest --test-dir build-host -R "menu|render"` → fails.
- [ ] **Step 3:** implement; the action closes the menu, runs `app_history_save()`, shows the screen (the text centred, as the critical screen draws its own) until KEY or BOOT, which bring the dashboard back. Write the golden with `build-host/render_screen power_off test/host/golden/screen_power_off.pbm`, look at its PNG (`python3 tools/render.py`), check the Czech text fits too.
- [ ] **Step 4:** host suite → all pass; `tools/idf.sh build` → clean.
- [ ] **Step 5: Commit** `feat(ui): Save and power off in the menu (D50)`.

### Task 4: docs, review, board check

- [ ] **Step 1: Docs:** `docs/guide.md` (the charts' history kept, Save and power off in the menu table), `AGENTS.md` (status, §5.2 nothing new, §6 and §7 `history status|save`, gotcha if one turns up), spec as built; commit `docs: D50 built`.
- [ ] **Step 2: Whole-branch review** by a fresh reviewer on the most capable model, with this plan's Review Focus; Critical and Important fixed test-first in one pass; minors to spec §20.
- [ ] **Step 3: Board check** (port confirmed by MAC; the owner's charts are MQTT fields and `env.*`): flash; `history save` → files and bytes, the time it took; `reboot` → charts come back (`history status`, `screenshot`); `night 2` → the save before it, then the wake at its end restores; the menu's Save and power off → the screen (screenshot), then a PWR cycle by the owner → after the first sync the charts come back; `power idle` stays light. Flash `stable-d49` back after, or the owner picks this build.
- [ ] **Step 4:** push `main`.
