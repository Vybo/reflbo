#include "ui_history_file.h"

#include <math.h>
#include <string.h>

#include "util_crc32.h"

/* The charts' history in flash (D50, spec §5.3). */

#define MAGIC "rhst"
#define MINUTE_MS 60000
#define DAY_MS 86400000LL
#define VALID_UTC_MS 1704067200000LL /* 2024-01-01: an earlier clock isn't set */
#define VALUE_BYTES 8
#define MINUTE_BYTES 17

/* How long before `now_ms` `t_ms` was, as ui_history.c reads it: up to a minute ahead is now. */
static uint32_t age(uint32_t now_ms, uint32_t t_ms)
{
    uint32_t a = now_ms - t_ms;
    return a > 0u - 60000u ? 0 : a;
}

typedef struct {
    uint8_t *p;
    size_t at, size;
} writer_t;

static void put(writer_t *w, const void *v, size_t n)
{
    if (w->at + n <= w->size) {
        memcpy(w->p + w->at, v, n);
    }
    w->at += n; /* past the end: it doesn't fit, found at the end */
}

static void put_value(writer_t *w, uint32_t a, float v)
{
    int32_t ms = (int32_t)a;
    put(w, &ms, 4);
    put(w, &v, 4);
}

static void put_minute(writer_t *w, uint32_t start_age, float lo, float mean, float hi, bool brk)
{
    int32_t ms = (int32_t)start_age;
    uint8_t b = brk;
    put(w, &ms, 4);
    put(w, &lo, 4);
    put(w, &mean, 4);
    put(w, &hi, 4);
    put(w, &b, 1);
}

size_t ui_series_to_file(const ui_series_t *s, uint32_t now_ms, int64_t now_utc_ms, uint8_t *out, size_t size)
{
    if (now_utc_ms < VALID_UTC_MS || size < UI_HIST_FILE_HEADER + 4) {
        return 0;
    }
    writer_t w = { .p = out, .size = size };
    uint16_t version = UI_HIST_FILE_VERSION, nvals = 0, nmins = 0;
    char name[UI_HIST_NAME_LEN] = { 0 };
    strncpy(name, s->name, sizeof(name) - 1);
    put(&w, MAGIC, 4);
    put(&w, &version, 2);
    put(&w, name, sizeof(name));
    put(&w, &now_utc_ms, 8);
    size_t counts = w.at;
    put(&w, &nvals, 2);
    put(&w, &nmins, 2);
    for (int k = s->count - 1; k >= 0; k--) { /* the oldest first */
        int i = (s->head + UI_HIST_VALUES - 1 - k) % UI_HIST_VALUES;
        uint32_t a = age(now_ms, s->t_ms[i]);
        if (a <= DAY_MS) {
            put_value(&w, a, s->v[i]);
            nvals++;
        }
    }
    for (int k = s->mcount - 1; s->gathering && k >= 0; k--) {
        int i = (s->mhead + UI_HIST_MINUTES - 1 - k) % UI_HIST_MINUTES;
        uint32_t a = age(now_ms, s->minute_ms - (uint32_t)(k + 1) * MINUTE_MS);
        if (a <= DAY_MS && (!isnan(s->mmean[i]) || s->mbreak[i])) { /* an empty minute says nothing */
            put_minute(&w, a, s->mmin[i], s->mmean[i], s->mmax[i], s->mbreak[i]);
            nmins++;
        }
    }
    if (s->gathering && (s->cur_n > 0 || s->cur_break)) { /* the minute being gathered, as it is so far */
        bool any = s->cur_n > 0;
        put_minute(&w, age(now_ms, s->minute_ms), any ? s->cur_min : NAN, any ? s->cur_sum / (float)s->cur_n : NAN,
                   any ? s->cur_max : NAN, s->cur_break);
        nmins++;
    }
    if (w.at + 4 > size) {
        return 0;
    }
    memcpy(out + counts, &nvals, 2);
    memcpy(out + counts + 2, &nmins, 2);
    uint32_t crc = util_crc32(0, out, w.at);
    put(&w, &crc, 4);
    return w.at;
}

/* Reverses n items of both arrays from `from`. */
static void reverse(float *v, uint32_t *t, int from, int n)
{
    for (int a = from, b = from + n - 1; a < b; a++, b--) {
        float fv = v[a];
        v[a] = v[b];
        v[b] = fv;
        uint32_t ft = t[a];
        t[a] = t[b];
        t[b] = ft;
    }
}

/* The values' ring laid out oldest first from index 0, in place. */
static void unroll_values(ui_series_t *s)
{
    int start = (s->head + UI_HIST_VALUES - s->count) % UI_HIST_VALUES;
    if (start != 0) { /* a rotation by `start`: three reversals */
        reverse(s->v, s->t_ms, 0, start);
        reverse(s->v, s->t_ms, start, UI_HIST_VALUES - start);
        reverse(s->v, s->t_ms, 0, UI_HIST_VALUES);
    }
    s->head = (uint16_t)(s->count % UI_HIST_VALUES);
}

static int32_t get_i32(const uint8_t *p)
{
    int32_t v;
    memcpy(&v, p, 4);
    return v;
}

static float get_f32(const uint8_t *p)
{
    float v;
    memcpy(&v, p, 4);
    return v;
}

/* A saved age turned into one now, or -1 when it falls outside the 24 h before now. */
static int64_t age_now(int32_t saved, int64_t delta)
{
    int64_t a = (int64_t)saved + delta;
    return a < 0 || a > DAY_MS ? -1 : a;
}

/* The file's values before the series' own: the series' kept at the end of the ring, the newest past ones before
 * them, a break between. */
static void merge_values(ui_series_t *s, const uint8_t *vals, int nvals, int64_t delta, uint32_t now_ms)
{
    bool has_own = s->count > 0;
    uint32_t own_oldest = has_own ? age(now_ms, s->t_ms[(s->head + UI_HIST_VALUES - s->count) % UI_HIST_VALUES]) : 0;
    int past = 0; /* the file's values older than the series' own: with none of its own, all of them */
    for (int k = 0; k < nvals; k++) {
        int64_t a = age_now(get_i32(vals + k * VALUE_BYTES), delta);
        past += a >= 0 && (!has_own || (uint64_t)a > own_oldest);
    }
    if (past == 0) {
        return;
    }
    int own = s->count, brk = own > 0, room = UI_HIST_VALUES - own - brk;
    if (room <= 0) {
        return; /* the series' own fill the ring */
    }
    int keep = past < room ? past : room, total = keep + brk + own;
    unroll_values(s);
    memmove(&s->v[keep + brk], &s->v[0], (size_t)own * sizeof(float));
    memmove(&s->t_ms[keep + brk], &s->t_ms[0], (size_t)own * sizeof(uint32_t));
    int at = 0, skip = past - keep; /* the oldest past ones go when they don't fit */
    uint32_t last_age = 0;
    for (int k = 0; k < nvals && at < keep; k++) {
        const uint8_t *p = vals + k * VALUE_BYTES;
        int64_t a = age_now(get_i32(p), delta);
        if (a < 0 || (has_own && (uint64_t)a <= own_oldest)) {
            continue;
        }
        if (skip > 0) {
            skip--;
            continue;
        }
        s->v[at] = get_f32(p + 4);
        s->t_ms[at] = now_ms - (uint32_t)a;
        last_age = (uint32_t)a;
        at++;
    }
    if (brk) { /* the line stops where the past ends */
        s->v[at] = NAN;
        s->t_ms[at] = now_ms - (last_age > 0 ? last_age - 1 : 0);
    }
    s->count = (uint16_t)total;
    s->head = (uint16_t)(total % UI_HIST_VALUES);
}

/* The file's minutes into the series' grid, where the series has none of its own, a break where its own begin. */
static void merge_minutes(ui_series_t *s, const uint8_t *mins, int nmins, int64_t delta, uint32_t now_ms)
{
    bool own = s->gathering;
    if (!own) {
        s->gathering = true; /* a grid from now: the minutes draw only while one is gathered */
        s->minute_ms = now_ms;
    }
    int64_t gather_age = age(now_ms, s->minute_ms);
    int mcount = s->mcount, top = mcount;
    for (int k = 0; k < nmins; k++) {
        const uint8_t *p = mins + k * MINUTE_BYTES;
        int64_t a = age_now(get_i32(p), delta);
        if (a < 0) {
            continue;
        }
        int slot = (int)((a - gather_age + MINUTE_MS / 2) / MINUTE_MS) - 1; /* 0: the newest finished minute */
        if (slot < mcount || slot >= UI_HIST_MINUTES) {
            continue; /* the series' own win, and a day is all there is */
        }
        for (; top <= slot; top++) { /* the minutes between: empty */
            int e = (s->mhead + UI_HIST_MINUTES - 1 - top) % UI_HIST_MINUTES;
            s->mmin[e] = s->mmean[e] = s->mmax[e] = NAN;
            s->mbreak[e] = 0;
        }
        int i = (s->mhead + UI_HIST_MINUTES - 1 - slot) % UI_HIST_MINUTES;
        s->mmin[i] = get_f32(p + 4);
        s->mmean[i] = get_f32(p + 8);
        s->mmax[i] = get_f32(p + 12);
        s->mbreak[i] = p[16];
    }
    if (top > mcount && (mcount > 0 || s->cur_n > 0)) { /* the series' oldest doesn't join the past */
        if (mcount > 0) {
            s->mbreak[(s->mhead + UI_HIST_MINUTES - mcount) % UI_HIST_MINUTES] = 1;
        } else {
            s->cur_break = true;
        }
    }
    s->mcount = (uint16_t)top;
}

bool ui_series_from_file(ui_series_t *s, const uint8_t *in, size_t len, uint32_t now_ms, int64_t now_utc_ms)
{
    if (len < UI_HIST_FILE_HEADER + 4 || memcmp(in, MAGIC, 4) != 0) {
        return false;
    }
    uint16_t version, nvals, nmins;
    int64_t saved;
    memcpy(&version, in + 4, 2);
    memcpy(&saved, in + 6 + UI_HIST_NAME_LEN, 8);
    memcpy(&nvals, in + UI_HIST_FILE_HEADER - 4, 2);
    memcpy(&nmins, in + UI_HIST_FILE_HEADER - 2, 2);
    size_t want = UI_HIST_FILE_HEADER + (size_t)nvals * VALUE_BYTES + (size_t)nmins * MINUTE_BYTES + 4;
    uint32_t crc;
    memcpy(&crc, in + len - 4, 4);
    char name[UI_HIST_NAME_LEN];
    memcpy(name, in + 6, sizeof(name));
    name[sizeof(name) - 1] = '\0';
    if (version != UI_HIST_FILE_VERSION || len != want || nvals > UI_HIST_VALUES || nmins > UI_HIST_MINUTES + 1 ||
        crc != util_crc32(0, in, len - 4) || strcmp(name, s->name) != 0) {
        return false;
    }
    int64_t delta = now_utc_ms - saved; /* how much older everything is now */
    merge_values(s, in + UI_HIST_FILE_HEADER, nvals, delta, now_ms);
    merge_minutes(s, in + UI_HIST_FILE_HEADER + (size_t)nvals * VALUE_BYTES, nmins, delta, now_ms);
    s->file = UI_HIST_FILE_DONE;
    return true;
}

ui_hist_save_state_t ui_history_save_state(const ui_history_t *h, bool clock_valid)
{
    for (int i = 0; h != NULL && i < UI_HIST_SERIES; i++) {
        const ui_series_t *s = h->series[i];
        if (s != NULL && s->name[0] && s->unsaved) {
            return clock_valid ? UI_HIST_LEFT_UNSAVED : UI_HIST_NO_CLOCK;
        }
    }
    return UI_HIST_SAVED;
}
