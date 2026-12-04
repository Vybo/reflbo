#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "app.h"
#include "app_internal.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "storage.h"
#include "timekeeping.h"
#include "ui_history_file.h"

/*
 * The charts' history in flash (D50, spec §5.3): each charted series in /fs/state/hist/<field>.bin, saved every hour
 * while something changed and before night sleep, the critical sleep and every restart; restored once the clock is
 * valid, after the screen is drawn. The history and its files belong to the app task.
 */

static const char *TAG = "app_history";

#define HIST_DIR "/fs/state/hist"
#define SAVE_EVERY_MS (60LL * 60 * 1000)
#define SHUTDOWN_WAIT_MS 5000 /* a restart from another task waits this long for the app task's save */

static uint8_t *s_buf;           /* PSRAM: one file */
static int64_t s_due_ms = SAVE_EVERY_MS; /* uptime of the next hourly save */
static bool s_erasing;           /* a factory reset: nothing more is written */
static SemaphoreHandle_t s_saved; /* the app task's save for a restart from another task */
static struct {
    int64_t utc_s;
    int series;
    size_t bytes;
    uint32_t took_ms;
} s_last;

static void path_of(const char *name, const char *suffix, char *out, size_t size)
{
    snprintf(out, size, HIST_DIR "/%s.bin%s", name, suffix);
}

static int64_t utc_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

/* What the history needs: the series, the storage mounted (a routine wake has none, gotcha 31), a buffer. */
static const ui_history_t *ready(void)
{
    const ui_history_t *h = app_pc_history();
    if (h == NULL || s_erasing || storage_init() != ESP_OK) {
        return NULL;
    }
    if (s_buf == NULL) {
        s_buf = heap_caps_malloc(UI_HIST_FILE_MAX, MALLOC_CAP_SPIRAM);
        if (s_buf == NULL) {
            ESP_LOGE(TAG, "no PSRAM for a history file");
            return NULL;
        }
    }
    mkdir(HIST_DIR, 0775); /* EEXIST once it is there */
    return h;
}

/* The demo's PC readings are never kept (spec §12a.4). */
static bool kept(const ui_series_t *s)
{
    app_pc_status_t st;
    app_pc_status(&st);
    return s != NULL && s->name[0] && !(st.demo && strncmp(s->name, "pc.", 3) == 0);
}

/* One file into the series: the file, else its backup; one this build can't read is deleted. Either way the series
 * counts as restored, so it is saved from now on. */
static void restore(ui_series_t *s, uint32_t now_ms)
{
    static const char *const k_suffixes[] = { "", ".bak" };
    for (size_t k = 0; k < sizeof(k_suffixes) / sizeof(k_suffixes[0]); k++) {
        char path[64];
        path_of(s->name, k_suffixes[k], path, sizeof(path));
        FILE *f = fopen(path, "rb");
        if (f == NULL) {
            continue;
        }
        size_t len = fread(s_buf, 1, UI_HIST_FILE_MAX, f);
        fclose(f);
        if (ui_series_from_file(s, s_buf, len, now_ms, utc_ms())) {
            ESP_LOGI(TAG, "%s: restored from %s, %u values and %u minutes", s->name, path, s->count, s->mcount);
            return;
        }
        ESP_LOGW(TAG, "%s: not a history this build reads; deleted", path);
        unlink(path);
    }
    s->file = UI_HIST_FILE_DONE; /* none: it starts here */
}

int app_history_save(void)
{
    const ui_history_t *h = timekeeping_valid() ? ready() : NULL; /* no valid clock: the times would be wrong */
    if (h == NULL) {
        return 0;
    }
    int64_t t0 = esp_timer_get_time(), now_utc = utc_ms();
    uint32_t now_ms = (uint32_t)app_uptime_ms();
    int n = 0;
    size_t bytes = 0;
    for (int i = 0; i < UI_HIST_SERIES; i++) {
        ui_series_t *s = h->series[i];
        if (!kept(s) || s->file != UI_HIST_FILE_DONE || !s->unsaved) { /* never over a file not restored yet */
            continue;
        }
        size_t len = ui_series_to_file(s, now_ms, now_utc, s_buf, UI_HIST_FILE_MAX);
        char path[64];
        path_of(s->name, "", path, sizeof(path));
        esp_err_t err = len > 0 ? storage_write_atomic(path, (const char *)s_buf, len) : ESP_ERR_INVALID_SIZE;
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "%s: %s; kept in RAM", path, esp_err_to_name(err));
            continue;
        }
        s->unsaved = false;
        n++;
        bytes += len;
    }
    if (n > 0) {
        s_last.utc_s = now_utc / 1000;
        s_last.series = n;
        s_last.bytes = bytes;
        s_last.took_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
        ESP_LOGI(TAG, "saved %d series, %u bytes in %lu ms", n, (unsigned)bytes, (unsigned long)s_last.took_ms);
    }
    return n;
}

void app_history_service(void)
{
    const ui_history_t *h = app_pc_history();
    if (h == NULL) {
        return;
    }
    bool pending = false;
    for (int i = 0; i < UI_HIST_SERIES; i++) {
        pending |= kept(h->series[i]) && h->series[i]->file == UI_HIST_FILE_PENDING;
    }
    /* no valid clock: the files wait (spec §5.3); nor at the critical screen's KEY checks, which draw no chart: the
     * series stay pending, so its sleep doesn't save over their files either */
    if (pending && timekeeping_valid() && !app_state()->critical && (h = ready()) != NULL) {
        uint32_t now_ms = (uint32_t)app_uptime_ms();
        for (int i = 0; i < UI_HIST_SERIES; i++) {
            if (kept(h->series[i]) && h->series[i]->file == UI_HIST_FILE_PENDING) {
                restore(h->series[i], now_ms);
            }
        }
        app_ui_render(); /* the charts with their past */
    }
    int64_t mono = app_uptime_ms();
    if (mono >= s_due_ms) { /* hourly, for what changed since */
        app_history_save();
        s_due_ms = mono + SAVE_EVERY_MS;
    }
}

void app_history_forget(const char *name)
{
    if (s_erasing || name == NULL || !name[0] || storage_init() != ESP_OK) {
        return;
    }
    static const char *const k_suffixes[] = { "", ".bak", ".tmp" };
    for (size_t k = 0; k < sizeof(k_suffixes) / sizeof(k_suffixes[0]); k++) {
        char path[64];
        path_of(name, k_suffixes[k], path, sizeof(path));
        unlink(path); /* ENOENT when it never was */
    }
    ESP_LOGI(TAG, "%s: no chart shows it; its history is deleted", name);
}

void app_history_erasing(void)
{
    s_erasing = true;
}

static void save_for_restart(void *arg)
{
    (void)arg;
    app_history_save();
    xSemaphoreGive(s_saved);
}

/* Every esp_restart() (the console's reboot, the menu's, the web page's Restart, an update): the history first, on
 * the app task, which owns it. */
static void on_shutdown(void)
{
    if (s_erasing) {
        return;
    }
    if (app_on_app_task()) {
        app_history_save();
        return;
    }
    if (s_saved != NULL && app_post(save_for_restart, NULL) == ESP_OK &&
        xSemaphoreTake(s_saved, pdMS_TO_TICKS(SHUTDOWN_WAIT_MS)) != pdTRUE) {
        ESP_LOGW(TAG, "the app task didn't save in time; restarting without");
    }
}

void app_history_init(void)
{
    static bool s_up;
    if (s_up) {
        return;
    }
    s_up = true;
    s_saved = xSemaphoreCreateBinary();
    esp_err_t err = esp_register_shutdown_handler(on_shutdown);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "shutdown handler: %s; a restart loses the last hour", esp_err_to_name(err));
    }
}

void app_history_status(void)
{
    const ui_history_t *h = app_pc_history();
    if (h == NULL) {
        printf("history: no chart shows a field\n");
        return;
    }
    for (int i = 0; i < UI_HIST_SERIES; i++) {
        const ui_series_t *s = h->series[i];
        if (s != NULL && s->name[0]) {
            printf("  %-28s %4u values %4u minutes%s%s\n", s->name, s->count, s->mcount,
                   s->unsaved ? ", unsaved" : "", s->file == UI_HIST_FILE_PENDING ? ", its file waits" : "");
        }
    }
    if (s_last.utc_s == 0) {
        printf("history: not saved since the boot\n");
        return;
    }
    time_t at = (time_t)s_last.utc_s;
    struct tm tm;
    localtime_r(&at, &tm);
    printf("history: saved %02d:%02d, %d series, %u bytes in %lu ms; next in %lld min\n", tm.tm_hour, tm.tm_min,
           s_last.series, (unsigned)s_last.bytes, (unsigned long)s_last.took_ms,
           (long long)((s_due_ms - app_uptime_ms()) / 60000));
}
