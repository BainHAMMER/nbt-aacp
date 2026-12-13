/* hq_resample.h: sample-rate conversion for music and prompts (2026-12-13), shared by nbt_carplay (cp_audio.c) and
 * oneplus_native (aa_media_out.cpp). SPDX-License-Identifier: GPL-3.0-only
 *
 * Until now both converted with a straight line between two samples. That costs the highs (-2.9 dB at 15 kHz, -5.3 dB
 * at 20 kHz from 48 kHz) and folds mirror images back into the music: a 10 kHz tone from 48 kHz to 44.1 kHz came out
 * with a second tone at 6.1 kHz only 24 dB below it (test_hq_resample_host.c measures both).
 *
 * This is an exact rational polyphase converter: for in -> out, g = gcd(in, out), the signal is taken up by L = out / g
 * and down by M = in / g through one windowed-sinc low-pass (Kaiser window, 100 dB), L phases of `taps` coefficients,
 * each phase normalised to a DC gain of exactly 1. The low-pass is centred on half the lower rate, flat to 20 kHz at
 * 44.1 kHz (45.35 % of the lower rate) and down 100 dB from (lower rate - 20 kHz) on: what it lets through between
 * those folds only above 20 kHz. Linear phase, delay taps / 2 input frames (under 1 ms).
 *   48000 -> 44100: L 147, M 160, 76 taps; 44100 -> 48000: L 160, M 147, 70 taps; 16000 -> 48000: L 3, M 1, 70 taps.
 * Cost: 2 x taps multiply-adds per output frame (about 6.7 million a second for 48 -> 44.1 kHz stereo).
 *
 * The coefficient tables are made once per rate pair and kept for the life of the program (at most HQRS_TABLES pairs;
 * 44 KB for 48 -> 44.1 kHz). A converter holds only its history. Equal rates are not this file's business: the callers
 * hand those frames on unchanged. hqrs_init returns -1 (no table: memory, a ratio needing more than HQRS_MAX_TAPS
 * taps, or the package file audio-linear, HQRS_OFF_FILE, read by the callers at start); the callers then keep their old
 * straight-line step. Digital silence costs nothing (no sums while the window is all zeros). */
#ifndef HQ_RESAMPLE_H
#define HQ_RESAMPLE_H

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define HQRS_MAX_TAPS 96
#define HQRS_TABLES 16
#define HQRS_ATTEN_DB 100.0
#define HQRS_PASS (20000.0 / 44100.0)   /* the pass band's end, of the lower rate */
#define HQRS_PI 3.14159265358979323846
#define HQRS_OFF_FILE "/var/opt/hmi/data/rw/NbtAndroidAutoRT/audio-linear"   /* the straight line as before */
#if defined(__GNUC__)
#define HQRS_FN static __attribute__((unused))   /* a program may use only some of these */
#else
#define HQRS_FN static
#endif

static int g_hqrs_off;   /* set by the program at start: no tables, so every converter falls back */

struct hqrs_table {
    unsigned in_rate, out_rate, L, M, taps;
    float* coef;   /* L phases x taps, each in the order of the history (oldest first) */
};

struct hqrs {
    const struct hqrs_table* t;   /* 0: not set up */
    unsigned w;                   /* the history's next write position, 0 .. taps-1 */
    unsigned pos;                 /* the next output's place after the newest input, in 1/L of an input frame */
    unsigned fed;                 /* 1 once an input is in: output k is then always at input time k M / L */
    unsigned zeros;               /* the newest inputs that were silent (both channels 0), up to taps */
    float h[2][2 * HQRS_MAX_TAPS];   /* per channel, written twice so the last taps frames are always in one row */
};

HQRS_FN unsigned hqrs_gcd(unsigned a, unsigned b)
{
    while (b) {
        const unsigned t = a % b;
        a = b;
        b = t;
    }
    return a;
}

HQRS_FN double hqrs_i0(double x)   /* modified Bessel function of the first kind, order 0 */
{
    double sum = 1.0, term = 1.0, k;
    for (k = 1.0; k < 60.0; k += 1.0) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < sum * 1e-17)
            break;
    }
    return sum;
}

/* the number of taps per phase for in -> out at HQRS_ATTEN_DB (Kaiser's estimate), 0 if more than HQRS_MAX_TAPS */
HQRS_FN unsigned hqrs_taps(unsigned in_rate, unsigned out_rate)
{
    const double lower = in_rate < out_rate ? in_rate : out_rate;
    const double width = lower * (1.0 - 2.0 * HQRS_PASS);   /* the transition band, Hz */
    const double n = (HQRS_ATTEN_DB - 7.95) / (2.285 * 2.0 * HQRS_PI) * in_rate / width;
    unsigned taps = (unsigned)ceil(n);
    taps += taps & 1u;
    return taps <= HQRS_MAX_TAPS ? taps : 0;
}

HQRS_FN int hqrs_make(struct hqrs_table* t, unsigned in_rate, unsigned out_rate)
{
    const unsigned g = hqrs_gcd(in_rate, out_rate);
    const unsigned L = out_rate / g, M = in_rate / g, taps = hqrs_taps(in_rate, out_rate);
    const double lower = in_rate < out_rate ? in_rate : out_rate;
    const double fc = lower / 2.0 / ((double)L * in_rate);   /* cut-off, of the up-sampled rate */
    const double beta = 0.1102 * (HQRS_ATTEN_DB - 8.7);
    const double n = (double)L * taps, centre = (n - 1.0) / 2.0, i0b = hqrs_i0(beta);
    unsigned p, k;
    float* c;
    if (!taps || !L || !M || L > 4096)
        return -1;
    c = (float*)malloc(sizeof(float) * L * taps);
    if (!c)
        return -1;
    for (p = 0; p < L; ++p) {
        double row[HQRS_MAX_TAPS], sum = 0.0;
        for (k = 0; k < taps; ++k) {   /* h[p + k L] multiplies the input k frames before the newest */
            const double j = p + (double)k * L, x = j - centre, r = x / (n / 2.0);
            const double sinc = x == 0.0 ? 1.0 : sin(2.0 * HQRS_PI * fc * x) / (2.0 * HQRS_PI * fc * x);
            const double win = r * r < 1.0 ? hqrs_i0(beta * sqrt(1.0 - r * r)) / i0b : 0.0;
            row[k] = sinc * win;
            sum += row[k];
        }
        for (k = 0; k < taps; ++k)   /* oldest first; every phase passes DC exactly */
            c[p * taps + (taps - 1 - k)] = (float)(row[k] / sum);
    }
    t->in_rate = in_rate;
    t->out_rate = out_rate;
    t->L = L;
    t->M = M;
    t->taps = taps;
    t->coef = c;
    return 0;
}

/* the table for in -> out, made on first use; 0 if it cannot be made */
HQRS_FN const struct hqrs_table* hqrs_table(unsigned in_rate, unsigned out_rate)
{
    static struct hqrs_table tables[HQRS_TABLES];
    static unsigned count;
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    const struct hqrs_table* found = 0;
    unsigned i;
    if (!in_rate || !out_rate || in_rate == out_rate || g_hqrs_off)
        return 0;
    pthread_mutex_lock(&lock);
    for (i = 0; i < count && !found; ++i)
        if (tables[i].in_rate == in_rate && tables[i].out_rate == out_rate)
            found = &tables[i];
    if (!found && count < HQRS_TABLES && !hqrs_make(&tables[count], in_rate, out_rate))
        found = &tables[count++];
    pthread_mutex_unlock(&lock);
    return found;
}

HQRS_FN void hqrs_reset(struct hqrs* r)
{
    memset(r->h, 0, sizeof(r->h));
    r->w = 0;
    r->pos = 0;
    r->fed = 0;
    r->zeros = HQRS_MAX_TAPS;   /* the history is silence */
}

/* 0 when ready for in -> out (also when it already was: the history stays); -1: no table, use another way */
HQRS_FN int hqrs_init(struct hqrs* r, unsigned in_rate, unsigned out_rate)
{
    if (r->t && r->t->in_rate == in_rate && r->t->out_rate == out_rate)
        return 0;
    r->t = hqrs_table(in_rate, out_rate);
    hqrs_reset(r);
    return r->t ? 0 : -1;
}

HQRS_FN void hqrs_in(struct hqrs* r, float l, float rr)
{
    const unsigned taps = r->t->taps;
    r->h[0][r->w] = r->h[0][r->w + taps] = l;
    r->h[1][r->w] = r->h[1][r->w + taps] = rr;
    if (++r->w == taps)
        r->w = 0;
    r->fed = 1;
    if (l != 0.0f || rr != 0.0f)
        r->zeros = 0;
    else if (r->zeros < taps)
        ++r->zeros;
}

HQRS_FN int hqrs_round(float v)   /* to 16 bits, half away from zero, clamped */
{
    if (v >= 32766.5f)
        return 32767;
    if (v <= -32767.5f)
        return -32768;
    return (int)(v >= 0.0f ? v + 0.5f : v - 0.5f);
}

/* the output at `phase` (0 .. L-1) between the newest input and the next one, unrounded. Silence in the whole window:
 * 0 without the sums (exactly what they give). Two sums per channel, so the NBT's x87 unit (in order) does not wait for
 * each addition before the next; the taps are even. */
HQRS_FN void hqrs_calc(const struct hqrs* r, unsigned phase, float* l, float* rr)
{
    const unsigned taps = r->t->taps;
    const float* c = r->t->coef + (size_t)phase * taps;
    const float* a = r->h[0] + r->w;
    const float* b = r->h[1] + r->w;
    float l0 = 0.0f, l1 = 0.0f, r0 = 0.0f, r1 = 0.0f;
    unsigned k;
    if (r->zeros >= taps) {
        *l = *rr = 0.0f;
        return;
    }
    for (k = 0; k + 1 < taps; k += 2) {
        l0 += a[k] * c[k];
        r0 += b[k] * c[k];
        l1 += a[k + 1] * c[k + 1];
        r1 += b[k + 1] * c[k + 1];
    }
    if (k < taps) {
        l0 += a[k] * c[k];
        r0 += b[k] * c[k];
    }
    *l = l0 + l1;
    *rr = r0 + r1;
}

/* push: one input frame in, every output frame it completes to emit() (rounded to 16 bits) */
HQRS_FN void hqrs_push(struct hqrs* r, int l, int rr, void (*emit)(void*, int, int), void* user)
{
    const unsigned L = r->t->L, M = r->t->M;
    hqrs_in(r, (float)l, (float)rr);
    while (r->pos < L) {
        float ol, orr;
        hqrs_calc(r, r->pos, &ol, &orr);
        emit(user, hqrs_round(ol), hqrs_round(orr));
        r->pos += M;
    }
    r->pos -= L;
}

/* pull: one output frame, taking from next() every input frame it needs; the same frames as push gives for the
 * same input */
HQRS_FN void hqrs_pull(struct hqrs* r, void (*next)(void*, int*, int*), void* user, int* l, int* rr)
{
    const unsigned L = r->t->L, M = r->t->M;
    float ol, orr;
    while (r->pos >= L || !r->fed) {
        int a, b;
        next(user, &a, &b);
        if (r->fed)
            r->pos -= L;
        hqrs_in(r, (float)a, (float)b);
    }
    hqrs_calc(r, r->pos, &ol, &orr);
    *l = hqrs_round(ol);
    *rr = hqrs_round(orr);
    r->pos += M;
}

#endif
