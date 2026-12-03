# D49: each step of the sync on its own — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** a "Run now" button on each step's row of the Sync page (and `sync now <step>`) runs that one step of the sync in seconds, beside Sync now, which still runs them all.

**Architecture:** a new sync kind, `SYNC_KIND_ALONE`, runs one step on the sync task after joining, as `SYNC_KIND_CHECK` and `SYNC_KIND_PC` already do for the Solar and PC pages; the app task applies its report as a sync would for that step, but outside the syncs' history, and keeps the step's last run alone in RAM. The rules for which step may run alone are pure (`sync_plan.c`, host-tested); the board reports them in `GET /api/status`, so the page only shows them.

**Tech Stack:** ESP-IDF 5.5.5 C17, host tests with Unity and ctest, the page script in plain JS with node's test runner.

**Spec:** `docs/specs/2026-09-25-firmware-design.md` r66: D49, §9.3 "A step alone", §10.3 (`POST /api/sync`, the Sync page), §15 (`sync now [<step>]`).

## Global Constraints

- A run alone isn't a sync: the last sync, the last good sync, the retries, the next sync and HA's sync sensors stay as they were, and the status bar shows no sync running.
- Refused as Sync now is: no saved network (`ESP_ERR_NOT_FOUND`), the device's own network only, a sync, refresh or other run going, a critical battery (`ESP_ERR_INVALID_STATE`); and for a step with nothing to run (`ESP_ERR_INVALID_ARG`, with the reason).
- Wi-Fi is no step of its own: every run joins first.
- Sync now (`POST /api/sync` with no body, `sync now`) keeps working as it does.
- AGENTS.md §8: no new `-Wformat-truncation` (gotcha 33), large statics `EXT_RAM_BSS_ATTR`, AGENTS.md and the guide updated in the same commit as the command and the page.

## Review Focus

1. A scheduled sync falling due during a run alone: it must start once the run ends, not be lost (pinned by the board check in Task 4).
2. Wi-Fi after a run alone: off again in `times`/`interval`/`manual`, kept in `always` and config mode, as after a sync (Task 4 board check).
3. Time alone moving the clock: the schedule and the display follow at once, as after a sync's Time step (Task 4 board check).
4. Weather or Air alone: the forecast saved as a sync saves it, so it survives a power-off as stale (Task 2 keeps the sync's own apply code for it; Task 4 checks `sync status` and the panel).
5. The page against an older image whose status has no `alone_refused`: every button stays usable and a refusal shows the board's reason (Task 3 test).

---

### Task 1: the names and the rules, pure

**Files:**
- Modify: `components/sync/include/sync_plan.h`, `components/sync/sync_plan.c`, `components/sync/include/sync.h`, `components/sync/sync.c`
- Test: `test/host/test_sync_plan.c`

**Interfaces:**
- Produces: `const char *sync_step_name(sync_step_t step)` moved from `sync.c` to `sync_plan.c`, declared in `sync_plan.h` (out of `sync.h`), same names `wifi time weather air radar solar energy pc mqtt`.
- Produces: `sync_step_t sync_step_from_name(const char *name)`: the step, or `SYNC_STEP_COUNT` for a name it doesn't know (NULL included).
- Produces: `typedef struct { bool switched_off[SYNC_STEP_COUNT]; bool no_source[SYNC_STEP_COUNT]; } sync_alone_ctx_t;` and `const char *sync_alone_refusal(sync_step_t step, const sync_alone_ctx_t *c)`: NULL when the step may run alone, else its reason.

- [ ] **Step 1: Write the failing tests** in `test/host/test_sync_plan.c`:
  - `test_step_names_round_trip`: for every step `sync_step_from_name(sync_step_name(i)) == i`; `"MQTT"`, `""`, `"wifi2"` and NULL give `SYNC_STEP_COUNT`.
  - `test_a_step_alone_needs_something_to_run`: with an all-false context, `sync_alone_refusal(SYNC_STEP_WIFI, …)` is `"Wi-Fi joins for every step"` and every other step NULL; `switched_off[SYNC_STEP_RADAR] = true` gives `"switched off"`; `no_source[SYNC_STEP_SOLAR]` gives `"no source"`, `no_source[SYNC_STEP_PC]` `"PC stats off"`, `no_source[SYNC_STEP_MQTT]` `"MQTT off"`, `no_source[SYNC_STEP_ENERGY]` `"no source"`; an out-of-range step gives `"no such step"`; switched off wins over no source.
- [ ] **Step 2:** `cmake --build build-host && ctest --test-dir build-host -R test_sync_plan` → fails to build (the functions don't exist).
- [ ] **Step 3:** implement the three in `sync_plan.c`; delete `sync_step_name` from `sync.c`.
- [ ] **Step 4:** the same command → passes; then the whole host suite (`ctest --test-dir build-host`) and `tools/idf.sh build` → clean.
- [ ] **Step 5: Commit** `feat(sync): a step's name and when it may run alone (D49)`.

### Task 2: the board runs a step alone

**Files:**
- Modify: `components/sync/include/sync.h` (`SYNC_KIND_ALONE`, `uint8_t alone` in `sync_request_t`), `components/sync/sync.c` (`sync_task`), `main/app_sync.c`, `main/app_internal.h`, `main/app_web.c`, `main/app_cmds.c`

**Interfaces:**
- Consumes: Task 1's `sync_step_from_name`, `sync_step_name`, `sync_alone_refusal`, `sync_alone_ctx_t`.
- Produces (app_internal.h):
  - `esp_err_t app_sync_alone(sync_step_t step, const char **why)`: starts it, or the error and, for `ESP_ERR_INVALID_ARG`, `*why`.
  - `void app_sync_alone_ctx(sync_alone_ctx_t *c)`: from the settings: switched off = the step's `SETTINGS_STEP_*` bit clear (Weather, Air, Radar, Solar, Energy, PC); no source = `solar_source` off, `energy_source` off, PC not enabled or no host, `!app_mqtt_on()`.
  - `typedef struct { uint8_t result; char detail[SYNC_DETAIL_LEN]; uint32_t at; } app_sync_alone_t;` and `const app_sync_alone_t *app_sync_alone_last(sync_step_t step)` (`at` 0: none since boot); `int app_sync_alone_running(void)`: the step running alone, or -1.
- Produces (`GET /api/status`, in `sync`): `alone` — `{ "<step>": { "result": "ok|failed|kept|skipped", "detail": "…", "at": <UTC> } }` for each step run alone since boot; `alone_running: "<step>"` while one runs; `alone_refused: { "<step>": "<reason>" }` for each step that can't run alone now, Wi-Fi included.
- Produces (`POST /api/sync`): a body `{"step":"<name>"}` runs that step alone: 202 `{"started":true,"step":"<name>"}`; 400 `{"error":"no such step"}` for a name it doesn't know; 409 with the reason for a step with nothing to run (the refusal's text), or the existing texts for the rest. No body, or no `step`: Sync now, unchanged.
- Produces (console): `sync now <step>`; `sync status` adds `  <step> alone <result>[: detail] at HH:MM` for each step run alone since boot, and `running: <step> alone` while one runs.

- [ ] **Step 1: `sync_task`**: for `SYNC_KIND_ALONE`, after a good join, mark Wi-Fi ok and run only `s_req.alone`'s step function, with the radar at `RADAR_STEP_MS`; for `SYNC_STEP_MQTT`, `step_mqtt()` then `step_energy_mqtt()` when the energy source is MQTT and its step is on, as a sync does; for `SYNC_STEP_ENERGY` with the MQTT source, the existing non-sync path (from the app's values). A failed join fails Wi-Fi and the asked step with the same reason, as the PC test does.
- [ ] **Step 2: `app_sync_alone`**: the checks in the order of `app_sync_check()`, then `sync_alone_refusal()`; the request built as `start()` builds a sync's (every step's inputs), with `.kind = SYNC_KIND_ALONE`, `.alone = step`; `s_active = s_refresh = true`, `s_manual = false`; log `"<step> alone starts"`.
- [ ] **Step 3: `apply()`**: move the Time block (true time, the energy shift) into `static int64_t apply_time(sync_report_t *r)` and the Weather/Air block into `static void apply_forecast(const sync_report_t *r, time_t now)`, both used by the sync path unchanged. For `SYNC_KIND_ALONE`: `apply_time`, `apply_forecast`, `app_pc_report(r)` when the step is PC, keep the step's result, detail and time in `s_alone[step]`, `release_wifi()`, then `apply_refresh(r)` (radar, solar, energy, a waiting Sync now).
- [ ] **Step 4: API and console** as in Interfaces; the body parsed with cJSON after `util_json_depth()` (gotcha 30); the status JSON with the existing `k_results` names.
- [ ] **Step 5:** `tools/idf.sh build` → clean, no warnings; `ctest --test-dir build-host` → all pass.
- [ ] **Step 6: Commit** `feat(sync): run one step of the sync on its own (D49)`.

### Task 3: the Sync page's buttons

**Files:**
- Modify: `web/app.js` (`syncPage`, `showSteps`)
- Test: `test/web/test_app.mjs`

**Interfaces:**
- Consumes: Task 2's status `sync.alone`, `sync.alone_running`, `sync.alone_refused`, and `POST /api/sync` with `{ step }`.

- [ ] **Step 1: Write the failing tests:**
  - `'each step but Wi-Fi has Run now, which runs it alone'`: rows Time…MQTT have a "Run now" button, Wi-Fi none; clicking MQTT's posts `{ step: 'mqtt' }` to `/api/sync`; the device then answers status with `alone: { mqtt: { result: 'ok', at: <after last.at> } }` and no `alone_running`; the MQTT row reads `ok, run alone at HH:MM` (local time of `at`).
  - `'a step with nothing to run has its button greyed, with the reason'`: `alone_refused: { solar: 'no source' }` → Solar's button `disabled`, its `title` `no source`; Radar's enabled.
  - `'an older device without the rules leaves every button usable, and shows its refusal'`: no `alone_refused`; the device answers Radar's POST with 409 `{ error: 'switched off' }` → the card's note reads `switched off`.
  - `'a run alone older than the last sync shows the sync's result'`: `alone.time.at < last.at` → the Time row shows `last.steps.time`.
  - `'Sync now still posts no step'`: Sync now's POST has no body (or no `step`).
- [ ] **Step 2:** `node --test test/web/test_app.mjs` → the new tests fail, the rest pass.
- [ ] **Step 3:** each `dd` holds the result text and, but for Wi-Fi, `button('Run now', …)` with `disabled` and `title` from `alone_refused`; a press runs through `busy(nowCard, nowNote, …)`, posts `{ step }`, then polls `/api/status` every 1.5 s, 40 times at most, until `alone_running` is gone, redrawing the rows; the note says `<Step name>: ok` or `<Step name>: failed: <detail>`. All buttons are disabled while `status.sync.running` or `alone_running`.
- [ ] **Step 4:** `node --test test/web/test_app.mjs` → all pass.
- [ ] **Step 5: Commit** `feat(webui): Run now on each step of the Sync page (D49)`.

### Task 4: docs, board check, review

**Files:**
- Modify: `docs/guide.md` (Syncing), `AGENTS.md` (§2 status, §7 console list: `sync now [<step>]`), `README.md` only if a feature line needs it, spec §20 for minors left.

- [ ] **Step 1: Docs** as listed; commit `docs: D49 built`.
- [ ] **Step 2: Board check** (port confirmed by MAC, as before; this changes no stored data): flash; `sync now mqtt`, then `sync status` → `mqtt alone ok at …`, last sync and next sync unchanged; `sync now time` → the clock set, `rtc get`; `sync now solar` with no solar source → refused "no source"; a step switched off → "switched off"; `sync now weather` then `sync status` and `screenshot` → the forecast's age resets; a run alone timed to end after a scheduled sync's due time → that sync runs right after; in `interval` mode `wifi status` → off again after the run.
- [ ] **Step 3: Whole-branch review** by a fresh reviewer (most capable model) over D49's commits; Critical/Important fixed test-first in one pass; minors to spec §20.
- [ ] **Step 4:** push `main`.
