/* nbt_carplay host test: wireless music (AAC-LC) from the fixed-point FAAD2 to 16 bits (cp_codec.c decoder_run).
 * SPDX-License-Identifier: GPL-3.0-only
 *
 *   gcc -std=gnu99 -Wall -Wextra -Isrc/carplay/test_codec_stub -Isrc/carplay src/carplay/test_codec_host.c -o test_codec
 *   ./test_codec        (exit 0 = every check passed)
 *
 * FAAD2 here is a stand-in that hands out known decoder values (14 fraction bits, REAL_BITS) in the output format asked
 * for, converted exactly as FAAD2 2.11.2's fixed-point output.c does (FAAD_FMT_16BIT: +-0.5 LSB, then an arithmetic
 * shift; FAAD_FMT_32BIT: +-2, then a saturating shift by 2). Every 16-bit sample must be the decoder's value rounded to
 * the nearest (within half an LSB), clamped to 16 bits; FAAD2's own 16-bit output takes 1 LSB off every negative one
 * (docs: nbt 2026-12-17-wireless-audio-quality).
 */
#include "cp_codec.c"
#include <stdio.h>

#define N 1024
static int g_val[2 * N];   /* the decoder's samples, x 16384 */
static NeAACDecConfiguration g_conf;
static int g_out32[2 * N];
static short g_out16[2 * N];

NeAACDecHandle NeAACDecOpen(void) { return &g_conf; }
NeAACDecConfigurationPtr NeAACDecGetCurrentConfiguration(NeAACDecHandle h) { (void)h; return &g_conf; }
unsigned char NeAACDecSetConfiguration(NeAACDecHandle h, NeAACDecConfigurationPtr c) { (void)h; g_conf = *c; return 1; }
char NeAACDecInit2(NeAACDecHandle h, unsigned char* asc, unsigned long n, unsigned long* rate, unsigned char* ch)
{
    (void)h;
    (void)n;
    *rate = ((asc[0] & 7) << 1 | asc[1] >> 7) == 4 ? 44100 : 48000;
    *ch = (unsigned char)(asc[1] >> 3 & 15);
    return 0;
}
void NeAACDecClose(NeAACDecHandle h) { (void)h; }

void* NeAACDecDecode(NeAACDecHandle h, NeAACDecFrameInfo* info, unsigned char* in, unsigned long n)
{
    int i;
    (void)h;
    (void)in;
    (void)n;
    info->channels = 2;
    info->samples = 2 * N;
    info->error = 0;
    for (i = 0; i < 2 * N; ++i) {
        long long t = g_val[i];
        if (g_conf.outputFormat == FAAD_FMT_16BIT) {
            t += t >= 0 ? 8192 : -8192;
            t = t >= 0 ? (t > 32767LL * 16384 ? 32767LL * 16384 : t) : (t < -32768LL * 16384 ? -32768LL * 16384 : t);
            g_out16[i] = (short)(t >> 14);
        } else {
            t += t >= 0 ? 2 : -2;
            g_out32[i] = t * 4 > 0x7fffffffLL ? 0x7fffffff : t * 4 < -0x80000000LL ? (int)0x80000000 : (int)(t * 4);
        }
    }
    return g_conf.outputFormat == FAAD_FMT_16BIT ? (void*)g_out16 : (void*)g_out32;
}

static int g_failed, g_checks;
static void check(int ok, const char* what)
{
    ++g_checks;
    if (!ok)
        ++g_failed;
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
}

int main(void)
{
    static short out[5760 * 2];
    struct decoder* d = decoder_open(CODEC_AAC_LC, 44100, 2);
    int i, k, worst_i = 0, clamp_ok = 1;
    double worst = 0.0, sum = 0.0;
    char what[200];
    unsigned char au[4] = {0};
    /* left: -4 .. +4 LSB in steps of 997/16384 (no exact halves), right: the same backwards; the last frames beyond
     * full scale */
    for (i = 0; i < N; ++i) {
        g_val[2 * i] = -4 * 16384 + i * 997 % (8 * 16384);
        g_val[2 * i + 1] = -g_val[2 * i] + 1;
    }
    g_val[2 * (N - 2)] = 40000 * 16384;
    g_val[2 * (N - 2) + 1] = -40000 * 16384;
    g_val[2 * (N - 1)] = 32767 * 16384 + 9000;
    g_val[2 * (N - 1) + 1] = -32768 * 16384 - 9000;
    check(d != 0 && decoder_rate(d) == 44100 && decoder_channels(d) == 2, "AAC-LC 44.1 kHz stereo opened");
    k = decoder_run(d, au, sizeof(au), out, 5760);
    snprintf(what, sizeof(what), "one access unit: %d frames (1024)", k);
    check(k == N, what);
    for (i = 0; i < 2 * (N - 2); ++i) {
        const double e = out[i] - g_val[i] / 16384.0;
        sum += e;
        if (e * e > worst * worst) {
            worst = e;
            worst_i = i;
        }
    }
    snprintf(what, sizeof(what), "every sample the decoder's value rounded to the nearest: worst %+.3f LSB (at %+.3f, "
             "%s), mean %+.3f LSB", worst, g_val[worst_i] / 16384.0, worst_i & 1 ? "right" : "left", sum / (2 * (N - 2)));
    check(worst >= -0.5 && worst <= 0.5 && sum / (2 * (N - 2)) > -0.05 && sum / (2 * (N - 2)) < 0.05, what);
    clamp_ok = out[2 * (N - 2)] == 32767 && out[2 * (N - 2) + 1] == -32768 && out[2 * (N - 1)] == 32767 &&
               out[2 * (N - 1) + 1] == -32768;
    snprintf(what, sizeof(what), "beyond full scale clamped, never wrapped (%d %d %d %d)", out[2 * (N - 2)],
             out[2 * (N - 2) + 1], out[2 * (N - 1)], out[2 * (N - 1) + 1]);
    check(clamp_ok, what);
    check(out[0] < -3 && out[1] > 3, "left and right in their places");
    decoder_close(d);
    printf("%d of %d checks passed\n", g_checks - g_failed, g_checks);
    return g_failed ? 1 : 0;
}
