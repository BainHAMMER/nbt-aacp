/* SPDX-License-Identifier: GPL-3.0-only OR MIT
 * Copyright (C) 2026 Rainer Tok
 *
 * nbt_sli.h: the speed limit sign and the alert badge of the phone's navigation app (Waze, Google Maps), read off the
 * phone's picture for nbt_cluster (Rainer Tok's, discussion 56, 2026-12-14; Advanced: "Phone map speed limit (may
 * differ from car's sign)", decoder.speedlimit). It knows nothing of the car's own sign recognition: both can show.
 *
 * YUV 4:2:0, the chroma at half size. The sign: the European red ring round a white disc, found from red runs down a
 * column and checked at 16 angles; its 2 or 3 digits cut into boxes and matched against 8 x 12 templates (Rainer's
 * stroke digits and Roboto Bold's), only limits that exist (5 to 140 km/h). The alert: Waze's amber camera / police /
 * hazard badge in the top left (never speeding). nbt_decoder's picture reader (at most two pictures a second, priority
 * 8) hands each picture to sli_analyze_yuv and the result to sli_track, which writes /fs/ram3/nbt-aa-speedlimit
 * ("limit=N\nalert=0|1\n", no file without either); nbt_cluster shows it for 12 s, only while a route is guided. The
 * includer defines say(fmt, ...) before it (sli_track logs with it). */
#ifndef NBT_SLI_H
#define NBT_SLI_H
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SLI_OUT_FILE "/fs/ram3/nbt-aa-speedlimit"
#define SLI_TMP_FILE "/fs/ram3/nbt-aa-speedlimit.new"

/* 16-angle unit circle scaled by 1024 */
static const int kSliCos16[16] = {
    1024, 946, 724, 392, 0, -392, -724, -946, -1024, -946, -724, -392, 0, 392, 724, 946
};
static const int kSliSin16[16] = {
    0, 392, 724, 946, 1024, 946, 724, 392, 0, -392, -724, -946, -1024, -946, -724, -392
};

/* 8 x 12 ink templates of the digits 0 to 9, each scaled as sli_extract_grid scales a digit (stretched to 0..255,
 * then to a mean of 85): [0] Rainer's own stroke digits (drawNumber() in his nbt_cluster.cpp) drawn at 64 x 64 and
 * shrunk; [1] Roboto Bold (Apache-2.0; the font of Android Auto and Google Maps) drawn at 32 px, its ink box shrunk to
 * 8 x 12 by area means (2026-12-14; his first [1], averaged from two proprietary fonts, is not shipped) */
static const uint8_t kSliTpl[2][10][96] = {
    {
        { 0,0,156,156,156,156,0,0,0,156,156,156,156,156,156,0,156,156,0,0,0,0,156,156,156,156,0,0,0,0,156,156,156,156,0,0,0,0,156,156,156,156,0,0,0,0,156,156,156,156,0,0,0,0,156,156,156,156,0,0,0,0,156,156,156,156,0,0,0,0,156,156,156,156,0,0,0,0,156,156,0,156,156,156,156,156,156,0,0,0,156,156,156,156,0,0 },
        { 0,0,0,0,0,49,199,0,0,0,0,111,199,199,199,199,0,162,199,199,199,199,199,199,199,199,199,0,0,199,199,199,0,0,0,0,0,199,199,199,0,0,0,0,0,199,199,199,0,0,0,0,0,199,199,199,0,0,0,0,0,199,199,199,0,0,0,0,0,199,199,199,0,0,0,0,0,199,199,199,0,0,0,0,0,199,199,199,0,0,0,0,0,49,199,0 },
        { 0,0,224,224,224,224,0,0,0,224,224,224,224,224,224,0,0,224,0,0,0,0,224,0,0,97,0,0,0,0,224,0,0,0,0,0,0,0,224,0,0,0,0,0,0,224,224,0,0,0,0,0,224,224,0,0,0,0,0,224,224,0,0,0,0,0,224,224,0,0,0,0,0,126,224,69,0,0,0,0,0,224,224,224,224,224,224,0,0,224,224,224,224,224,224,0 },
        { 0,0,185,185,185,185,0,0,0,185,185,185,185,185,185,0,185,185,0,0,0,0,185,185,0,0,0,0,0,0,185,185,0,0,0,0,0,0,185,185,0,0,0,185,185,185,185,0,0,0,0,185,185,185,185,0,0,0,0,0,0,0,185,185,0,0,0,0,0,0,185,185,185,185,0,0,0,0,185,185,0,185,185,185,185,185,185,0,0,0,185,185,185,185,0,0 },
        { 0,0,0,0,0,255,0,0,0,0,0,0,255,255,0,0,0,0,0,32,255,255,0,0,0,0,0,255,255,255,0,0,0,0,99,255,0,255,0,0,0,0,255,0,0,255,0,0,0,255,255,0,0,255,0,0,0,255,255,255,255,255,255,0,0,255,255,255,255,255,255,0,0,0,0,0,0,255,0,0,0,0,0,0,0,255,0,0,0,0,0,0,0,255,0,0 },
        { 0,69,186,186,186,186,186,0,0,186,186,186,186,186,186,0,0,186,34,0,0,0,0,0,0,186,34,0,0,0,0,0,0,186,34,186,186,162,0,0,0,186,186,186,186,186,186,0,0,0,0,0,0,0,186,186,0,0,0,0,0,0,186,186,0,0,0,0,0,0,186,186,186,186,0,0,0,0,186,186,0,186,186,186,186,186,186,0,0,0,186,186,186,186,0,0 },
        { 0,0,0,166,166,166,0,0,0,0,166,166,166,166,166,0,0,166,166,0,0,0,0,0,166,166,0,0,0,0,0,0,166,166,0,0,0,0,0,0,166,166,166,166,166,166,0,0,166,166,166,166,166,166,166,0,166,166,0,0,0,0,166,166,166,166,0,0,0,0,166,166,166,166,0,0,0,0,166,166,0,166,166,166,166,166,166,0,0,0,166,166,166,166,0,0 },
        { 0,255,255,255,255,255,255,0,0,255,255,255,255,255,255,0,0,0,0,0,0,247,255,0,0,0,0,0,0,255,189,0,0,0,0,0,0,255,0,0,0,0,0,0,255,255,0,0,0,0,0,0,255,56,0,0,0,0,0,209,255,0,0,0,0,0,0,255,255,0,0,0,0,0,0,255,0,0,0,0,0,0,255,255,0,0,0,0,0,0,37,94,0,0,0,0 },
        { 0,0,145,145,145,145,0,0,0,145,145,145,145,145,145,0,145,145,0,0,0,0,145,145,145,145,0,0,0,0,145,145,145,145,0,0,0,0,145,145,0,145,145,145,145,145,145,0,0,145,145,145,145,145,145,0,145,145,0,0,0,0,145,145,145,145,0,0,0,0,145,145,145,145,0,0,0,0,145,145,0,145,145,145,145,145,145,0,0,0,145,145,145,145,0,0 },
        { 0,0,166,166,166,166,0,0,0,166,166,166,166,166,166,0,166,166,0,0,0,0,166,166,166,166,0,0,0,0,166,166,166,166,0,0,0,0,166,166,0,166,166,166,166,166,166,166,0,0,166,166,166,166,166,166,0,0,0,0,0,0,166,166,0,0,0,0,0,0,166,166,0,0,0,0,0,166,166,0,0,166,166,166,166,166,0,0,0,0,166,166,166,0,0,0 }
    },
    {
        { 0,38,112,141,137,98,19,0,35,143,145,126,134,145,131,11,92,145,112,0,11,140,145,56,122,145,58,0,0,95,145,86,141,145,38,0,0,75,145,104,145,145,36,0,0,73,145,109,145,145,36,0,0,73,145,109,141,145,38,0,0,74,145,104,130,145,49,0,0,85,145,93,103,145,93,0,5,122,145,66,35,143,145,126,133,145,131,11,0,38,112,141,137,99,21,0 },
        { 0,0,0,23,66,94,137,83,33,104,147,166,166,166,166,83,83,166,166,166,166,166,166,83,71,113,75,39,166,166,166,83,0,0,0,0,166,166,166,83,0,0,0,0,166,166,166,83,0,0,0,0,166,166,166,83,0,0,0,0,166,166,166,83,0,0,0,0,166,166,166,83,0,0,0,0,166,166,166,83,0,0,0,0,166,166,166,83,0,0,0,0,166,166,166,83 },
        { 0,42,121,153,154,128,56,0,46,158,159,139,144,159,159,51,116,159,124,0,5,141,159,103,149,159,60,0,0,90,159,116,16,16,4,0,0,110,159,94,0,0,0,0,55,159,152,23,0,0,0,52,156,158,52,0,0,0,60,157,159,62,0,0,0,27,158,159,100,0,0,0,18,135,159,127,11,0,0,0,140,159,159,135,127,127,127,127,159,159,159,159,159,159,159,159 },
        { 0,51,126,156,155,128,58,0,55,161,161,143,142,161,161,60,109,161,124,0,1,128,161,109,38,51,28,0,0,89,161,114,0,0,15,48,65,148,161,57,0,0,53,161,161,161,88,0,0,0,26,81,96,154,161,64,0,0,0,0,0,66,161,143,72,73,20,0,0,44,161,159,147,161,88,0,0,91,161,142,73,161,161,142,143,161,161,67,0,57,126,155,155,124,53,0 },
        { 0,0,0,3,139,166,125,0,0,0,0,58,166,166,125,0,0,0,0,112,166,166,125,0,0,0,15,158,146,166,125,0,0,0,113,140,84,166,125,0,0,57,166,67,83,166,125,0,15,153,148,6,83,166,125,0,104,166,151,133,150,166,158,133,120,166,166,166,166,166,166,166,57,83,83,83,125,166,146,83,0,0,0,0,83,166,125,0,0,0,0,0,83,166,125,0 },
        { 19,157,157,157,157,157,157,59,38,157,151,125,125,125,125,47,52,157,120,0,0,0,0,0,67,157,105,0,0,0,0,0,85,157,133,139,153,126,45,0,104,157,153,129,147,157,154,30,7,41,24,0,7,132,157,92,0,0,0,0,0,85,157,114,70,71,20,0,0,89,157,111,141,157,84,0,4,130,157,84,69,157,157,135,142,157,147,17,0,54,123,152,149,113,29,0 },
        { 0,0,26,97,135,150,6,0,0,51,150,153,145,125,4,0,3,142,153,105,4,0,0,0,57,153,120,23,42,22,0,0,114,153,125,152,153,153,90,0,143,153,146,88,104,153,153,45,153,153,54,0,0,116,153,97,150,153,41,0,0,82,153,112,138,153,54,0,0,89,153,106,105,153,106,1,7,134,153,77,27,147,153,135,141,153,139,13,0,31,113,147,146,106,21,0 },
        { 218,218,218,218,218,218,218,218,175,175,175,175,175,193,218,191,0,0,0,0,0,129,218,120,0,0,0,0,7,199,218,47,0,0,0,0,92,218,167,0,0,0,0,4,193,218,69,0,0,0,0,82,218,187,2,0,0,0,1,184,218,91,0,0,0,0,45,218,218,18,0,0,0,0,123,218,163,0,0,0,0,18,210,218,65,0,0,0,0,112,218,184,1,0,0,0 },
        { 0,51,110,131,128,99,31,0,52,135,135,117,124,135,131,21,92,135,104,0,10,130,135,58,96,135,73,0,0,108,135,63,53,135,121,50,61,133,131,23,0,83,135,135,135,135,48,0,48,135,128,77,88,134,126,21,117,135,54,0,0,88,135,83,133,135,37,0,0,70,135,99,122,135,74,0,3,104,135,88,66,135,135,117,123,135,133,35,0,55,110,131,129,101,35,0 },
        { 0,42,122,151,146,100,14,0,41,154,156,135,144,156,132,6,109,156,124,0,15,151,156,50,143,156,62,0,0,100,156,90,153,156,47,0,0,79,156,113,125,156,114,11,17,122,156,117,50,155,156,156,156,155,156,107,0,46,108,120,84,109,156,80,0,0,0,0,1,144,156,44,0,0,0,8,92,156,138,5,0,38,131,152,156,146,33,0,0,47,151,133,89,18,0,0 }
    }
};


static int sli_is_valid_speed(int v)
{   /* 140 stays: Poland's and Bulgaria's motorways (the rim speck that read 40/60/70 as 140 is rejected below) */
    static const int kValid[] = { 5, 10, 15, 20, 25, 30, 35, 40, 45, 50, 60, 70, 80, 90, 100, 110, 120, 130, 140 };
    for (size_t i = 0; i < sizeof(kValid) / sizeof(kValid[0]); ++i)
        if (kValid[i] == v)
            return 1;
    return 0;
}

static int sli_is_red(int y, int u, int v)
{
    /* Google Maps thin 2-px red rings get 4:2:0 chroma-blended with the white pill background (v ~ 145..160) */
    return y >= 28 && y <= 222 && v >= 144 && u <= 130 && (v - u) >= 26;
}

static int sli_is_white(int y, int u, int v)
{
    const int du = u - 128, dv = v - 128;
    return y >= 116 && du >= -30 && du <= 30 && dv >= -30 && dv <= 30;
}

/* Bilinear sample of Y plane at 1/16th pixel precision */
static int sli_sample_y(const uint8_t* yp, int ystride, int qx, int qy)
{
    const int ix = qx >> 4, iy = qy >> 4;
    const int fx = qx & 15, fy = qy & 15;
    const int p00 = yp[iy * ystride + ix];
    const int p10 = yp[iy * ystride + ix + 1];
    const int p01 = yp[(iy + 1) * ystride + ix];
    const int p11 = yp[(iy + 1) * ystride + ix + 1];
    const int top = p00 * (16 - fx) + p10 * fx;
    const int bot = p01 * (16 - fx) + p11 * fx;
    return (top * (16 - fy) + bot * fy + 128) >> 8;
}

static void sli_extract_grid(const uint8_t* yp, int ystride, int x0, int y0, int x1, int y1, uint8_t out96[96])
{
    const int bw = x1 - x0 + 1, bh = y1 - y0 + 1;
    int min_v = 255, max_v = 0;
    int raw[96];
    for (int r = 0; r < 12; ++r) {
        const int qy = (y0 << 4) + (r * (bh - 1) * 16) / 11;
        for (int c = 0; c < 8; ++c) {
            const int qx = (x0 << 4) + (c * (bw - 1) * 16) / 7;
            const int yv = sli_sample_y(yp, ystride, qx, qy);
            raw[r * 8 + c] = yv;
            if (yv < min_v) min_v = yv;
            if (yv > max_v) max_v = yv;
        }
    }
    const int span = (max_v - min_v > 0) ? (max_v - min_v) : 1;
    long sum = 0;
    for (int i = 0; i < 96; ++i) {
        int ink = ((max_v - raw[i]) * 255) / span;
        if (ink < 0) ink = 0;
        if (ink > 255) ink = 255;
        out96[i] = (uint8_t)ink;
        sum += ink;
    }
    if (sum > 0) {
        for (int i = 0; i < 96; ++i) {
            long v = ((long)out96[i] * 96L * 85L) / sum;
            if (v > 255) v = 255;
            out96[i] = (uint8_t)v;
        }
    }
}

static int sli_zone_mean(const uint8_t g[96], int r0, int r1, int c0, int c1)
{
    int s = 0, n = 0;
    for (int r = r0; r <= r1; ++r)
        for (int c = c0; c <= c1; ++c) {
            s += g[r * 8 + c];
            ++n;
        }
    return n > 0 ? s / n : 0;
}

/* Classify a tight digit box (x0..x1, y0..y1) into '0'..'9', returning confidence score (0 = rejected) */
static int sli_classify_digit(const uint8_t* yp, int ystride, int w, int h, int x0, int y0, int x1, int y1,
                              int x_aspect_q8, int pos, int nchars, int prev_digit, int* out_digit)
{
    const int bw = x1 - x0 + 1, bh = y1 - y0 + 1;
    if (bw < 1 || bh < 5 || x0 < 0 || y0 < 0 || x1 + 1 >= w || y1 + 1 >= h)
        return 0;
    const int vis_aspect_q8 = (bw * x_aspect_q8) / bh;

    uint8_t g[96];
    sli_extract_grid(yp, ystride, x0, y0, x1, y1, g);

    const int up_l = sli_zone_mean(g, 3, 4, 0, 1);
    const int up_r = sli_zone_mean(g, 2, 4, 6, 7);
    const int lo_l = sli_zone_mean(g, 7, 8, 0, 1);
    const int mid = sli_zone_mean(g, 5, 6, 3, 4);
    const int spine1 = sli_zone_mean(g, 3, 8, 3, 5);

    /* 3-digit EU speed limits are 100..140: pos 0 is '1', pos 1 is 0..4, pos 2 is '0' */
    if (nchars == 3 && pos == 0) {
        if (vis_aspect_q8 <= 185) {
            *out_digit = 1;
            return 200;
        }
        return 0;
    }
    if (pos < nchars - 1 && vis_aspect_q8 <= 105 && mid >= 85) {
        *out_digit = 1;
        return 200;
    }

    int best_d = -1, best_dist = 999999;
    for (int d = 0; d <= 9; ++d) {
        if (pos == 0 && d == 0)
            continue;
        if (nchars == 3 && pos == 1 && d > 4)
            continue;
        if (nchars == 3 && pos == 2 && d != 0)
            continue;
        if (nchars == 2 && pos == 1) {
            if (prev_digit >= 5) {
                if (d != 0) continue;   /* 50, 60, 70, 80, 90 always end in 0 */
            } else {
                if (d != 0 && d != 5) continue;   /* 10..45 end in 0 or 5 */
            }
        }
        if (d == 1 && vis_aspect_q8 > 168)
            continue;
        int pen = 0;
        if (d == 0)
            pen += mid * 16;
        if (d == 1)
            pen += (spine1 < 110 ? (110 - spine1) * 22 : 0) + (vis_aspect_q8 > 120 ? (vis_aspect_q8 - 120) * 18 : 0);
        if (d == 3)
            pen += (up_l + lo_l) * 12;
        if (d == 5)
            pen += up_r * 12 + lo_l * 6;
        if (d == 6)
            pen += up_r * 14 + (lo_l < 60 ? (60 - lo_l) * 10 : 0);
        if (d == 8)
            pen += (mid < 55 ? (55 - mid) * 14 : 0) + (up_l < 55 ? (55 - up_l) * 14 : 0) + (lo_l < 55 ? (55 - lo_l) * 14 : 0);
        if (d == 9)
            pen += lo_l * 14 + (up_l < 60 ? (60 - up_l) * 10 : 0);

        for (int f = 0; f < 2; ++f) {
            int dist = pen;
            for (int i = 0; i < 96; ++i) {
                const int diff = (int)g[i] - (int)kSliTpl[f][d][i];
                dist += diff < 0 ? -diff : diff;
            }
            if (dist < best_dist) {
                best_dist = dist;
                best_d = d;
            }
        }
    }
    if (best_d < 0 || best_dist > 9400)
        return 0;
    *out_digit = best_d;
    return (9600 - best_dist) / 32;
}

/* Verify a candidate sign centered at (cx, cy) with radii (rx, ry) and read its 2-3 digit speed limit */
static int sli_read_circle(const uint8_t* yp, int ystride, const uint8_t* up, const uint8_t* vp, int uvstride,
                           int w, int h, int cx, int cy, int rx, int ry, int x_aspect_q8, int* out_conf)
{
    if (cx - rx < 2 || cx + rx >= w - 2 || cy - ry < 2 || cy + ry >= h - 1 || rx > 64 || ry > 64)
        return 0;

    /* 1. Verify concentric red ring across 16 angles (check r * 0.82..1.00 for thin Maps rings) and non-red outer surround (r * 1.24) */
    int red_hits = 0, outer_red = 0;
    for (int a = 0; a < 16; ++a) {
        int hit = 0;
        for (int rf = 82; rf <= 100 && !hit; rf += 4) {
            const int px = cx + (kSliCos16[a] * rx * rf) / (1024 * 100);
            const int py = cy + (kSliSin16[a] * ry * rf) / (1024 * 100);
            const int yv = yp[py * ystride + px];
            const int uv = up[(py >> 1) * uvstride + (px >> 1)];
            const int vv = vp[(py >> 1) * uvstride + (px >> 1)];
            if (sli_is_red(yv, uv, vv))
                hit = 1;
        }
        red_hits += hit;
        const int ox = cx + (kSliCos16[a] * rx * 124) / (1024 * 100);
        const int oy = cy + (kSliSin16[a] * ry * 124) / (1024 * 100);
        if (ox >= 0 && ox < w && oy >= 0 && oy < h) {
            const int yv = yp[oy * ystride + ox];
            const int uv = up[(oy >> 1) * uvstride + (ox >> 1)];
            const int vv = vp[(oy >> 1) * uvstride + (ox >> 1)];
            if (sli_is_red(yv, uv, vv))
                ++outer_red;
        }
    }
    if (red_hits < 11 || outer_red > 5)
        return 0;

    /* 2. Inspect interior disc (|dx|/rx <= 0.68, |dy|/ry <= 0.68): must be white background + dark ink only */
    const int check_x0 = cx - (rx * 68) / 100, check_x1 = cx + (rx * 68) / 100;
    const int check_y0 = cy - (ry * 68) / 100, check_y1 = cy + (ry * 68) / 100;
    int total_px = 0, white_px = 0, white_sum = 0, red_in = 0, min_y = 255;
    for (int y = check_y0; y <= check_y1; ++y) {
        const int dy_n = ((y - cy) * 100) / ry;
        for (int x = check_x0; x <= check_x1; ++x) {
            const int dx_n = ((x - cx) * 100) / rx;
            if (dx_n * dx_n + dy_n * dy_n > 4624)
                continue;
            ++total_px;
            const int yv = yp[y * ystride + x];
            const int uv = up[(y >> 1) * uvstride + (x >> 1)];
            const int vv = vp[(y >> 1) * uvstride + (x >> 1)];
            if (yv < min_y)
                min_y = yv;
            if (sli_is_white(yv, uv, vv)) {
                ++white_px;
                white_sum += yv;
            } else if (sli_is_red(yv, uv, vv))
                ++red_in;
        }
    }
    if (total_px < 40 || white_px * 100 < total_px * 40 || red_in * 100 > total_px * 6)
        return 0;
    const int white_mean = white_sum / (white_px > 0 ? white_px : 1);
    if (white_mean - min_y < 50)
        return 0;
    const int thresh = (white_mean + min_y) / 2;
    const int white_floor = white_mean - 28 > 108 ? white_mean - 28 : 108;

    /* 3. Row-by-row inward white-disc scan across the digit band [cy - 0.54*ry .. cy + 0.54*ry] */
    const int ix0 = cx - rx, ix1 = cx + rx;
    const int dy0 = cy - (ry * 54) / 100, dy1 = cy + (ry * 54) / 100;
    const int span_w = ix1 - ix0 + 1, band_h = dy1 - dy0 + 1;
    if (span_w > 128 || band_h > 80 || band_h < 6)
        return 0;

    uint8_t mask[80][130];
    int col_hits[130];
    memset(mask, 0, sizeof(mask));
    memset(col_hits, 0, sizeof(col_hits));

    for (int y = dy0; y <= dy1; ++y) {   /* past a light day map outside the ring first, then the ring: without it
                                          * the drawn day maps of tests/sli lost 15 of 42 signs (2026-12-14) */
        int wl = ix0;
        while (wl < cx && yp[y * ystride + wl] >= white_floor)
            ++wl;
        while (wl < cx && yp[y * ystride + wl] < white_floor)
            ++wl;
        int wr = ix1;
        while (wr > cx && yp[y * ystride + wr] >= white_floor)
            --wr;
        while (wr > cx && yp[y * ystride + wr] < white_floor)
            --wr;
        /* Step 1 px inside the white disc to clear any anti-aliased inner red rim */
        wl += 1;
        wr -= 1;
        if (wl >= wr)
            continue;
        for (int x = wl; x <= wr; ++x) {
            if (yp[y * ystride + x] < thresh) {
                mask[y - dy0][x - ix0] = 1;
                ++col_hits[x - ix0];
            }
        }
    }

    /* 4. Segment horizontal columns into digit boxes, merge '1' serif beak, and split touching pairs */
    int bx0[8], bx1[8], by0[8], by1[8], nbox = 0;
    int in_box = 0;
    for (int i = 0; i <= span_w; ++i) {
        if (col_hits[i] > 0 && !in_box) {
            if (nbox < 8)
                bx0[nbox] = ix0 + i;
            in_box = 1;
        } else if (col_hits[i] == 0 && in_box) {
            in_box = 0;
            if (nbox >= 8)
                break;
            bx1[nbox] = ix0 + i - 1;
            int t0 = dy1, t1 = dy0;
            for (int y = dy0; y <= dy1; ++y)
                for (int xx = bx0[nbox]; xx <= bx1[nbox]; ++xx)
                    if (mask[y - dy0][xx - ix0]) {
                        if (y < t0) t0 = y;
                        if (y > t1) t1 = y;
                    }
            if (t1 >= t0) {
                by0[nbox] = t0;
                by1[nbox] = t1;
                ++nbox;
            }
        }
    }

    int mbox = 0;
    for (int i = 0; i < nbox; ++i) {
        const int hi = by1[i] - by0[i] + 1;
        if (i + 1 < nbox && bx0[i + 1] - bx1[i] <= 2) {
            const int comb_w = bx1[i + 1] - bx0[i] + 1;
            const int hnext = by1[i + 1] - by0[i + 1] + 1;
            const int max_h = hi > hnext ? hi : hnext;
            if (max_h >= 5 && (comb_w * x_aspect_q8) / max_h <= 122) {
                bx0[i + 1] = bx0[i];
                if (by0[i] < by0[i + 1]) by0[i + 1] = by0[i];
                if (by1[i] > by1[i + 1]) by1[i + 1] = by1[i];
                continue;
            }
        }
        if (hi < (band_h * 38) / 100)
            continue;
        bx0[mbox] = bx0[i];
        bx1[mbox] = bx1[i];
        by0[mbox] = by0[i];
        by1[mbox] = by1[i];
        ++mbox;
    }
    nbox = mbox;

    for (int i = 0; i < nbox && nbox < 3; ++i) {
        const int bwi = bx1[i] - bx0[i] + 1, bhi = by1[i] - by0[i] + 1;
        const int thresh_asp = (nbox == 1) ? 225 : 205;
        if (bhi >= 5 && bwi >= 5 && (bwi * x_aspect_q8) / bhi >= thresh_asp) {
            int s0 = bx0[i] + (bwi * 22) / 100;
            int s1 = bx0[i] + (bwi * 76) / 100;
            if (s0 <= bx0[i]) s0 = bx0[i] + 1;
            if (s1 >= bx1[i]) s1 = bx1[i] - 1;
            int best_x = (s0 + s1) / 2, min_h = 999;
            for (int xx = s0; xx <= s1; ++xx) {
                const int hc = col_hits[xx - ix0];
                if (hc < min_h) {
                    min_h = hc;
                    best_x = xx;
                }
            }
            for (int k = nbox; k > i + 1; --k) {
                bx0[k] = bx0[k - 1];
                bx1[k] = bx1[k - 1];
                by0[k] = by0[k - 1];
                by1[k] = by1[k - 1];
            }
            bx0[i + 1] = best_x + 1;
            bx1[i + 1] = bx1[i];
            by0[i + 1] = by0[i];
            by1[i + 1] = by1[i];
            bx1[i] = best_x;
            ++nbox;
        }
    }

    if (nbox != 2 && nbox != 3)
        return 0;

    for (int i = 0; i < nbox; ++i) {
        int t0 = dy1, t1 = dy0;
        for (int y = dy0; y <= dy1; ++y)
            for (int xx = bx0[i]; xx <= bx1[i]; ++xx)
                if (mask[y - dy0][xx - ix0]) {
                    if (y < t0) t0 = y;
                    if (y > t1) t1 = y;
                }
        if (t1 >= t0) {
            by0[i] = t0;
            by1[i] = t1;
        }
    }
    /* Reject a stray left-rim speck masquerading as a leading '1' (which turned 40/60/70 into 140) */
    if (nbox == 3) {
        const int h0 = by1[0] - by0[0] + 1;
        const int h1 = by1[1] - by0[1] + 1;
        const int h2 = by1[2] - by0[2] + 1;
        const int hmax = h1 > h2 ? h1 : h2;
        if (h0 * 100 < hmax * 72 || bx0[0] <= ix0 + 2) {
            bx0[0] = bx0[1]; bx1[0] = bx1[1]; by0[0] = by0[1]; by1[0] = by1[1];
            bx0[1] = bx0[2]; bx1[1] = bx1[2]; by0[1] = by0[2]; by1[1] = by1[2];
            nbox = 2;
        }
    }

    int value = 0, score_sum = 0, prev_d = 0;
    for (int i = 0; i < nbox; ++i) {
        int d = 0;
        const int sc = sli_classify_digit(yp, ystride, w, h, bx0[i], by0[i], bx1[i], by1[i],
                                          x_aspect_q8, i, nbox, prev_d, &d);
        if (sc <= 0)
            return 0;
        value = value * 10 + d;
        prev_d = d;
        score_sum += sc;
    }
    if (!sli_is_valid_speed(value))
        return 0;
    *out_conf = (score_sum / nbox) + red_hits * 2;
    return value;
}

/* Check for a vivid Waze camera / hazard orange-amber circular alert badge in the top-left alert banner area */
static int sli_detect_alert(const uint8_t* yp, int ystride, const uint8_t* up, const uint8_t* vp, int uvstride,
                            int w, int h, int sign_cx, int sign_cy, int sign_ry)
{
    /* Top-left Waze Camera / Police / Hazard popup card badge ONLY (never overspeeding!) */
    const int max_x = (w * 42) / 100, max_y = h < 165 ? h - 8 : 165;
    int amber = 0;
    for (int y = 18; y < max_y; y += 3) {
        for (int x = 18; x < max_x; x += 3) {
            if (sign_ry > 0 && abs(x - sign_cx) <= sign_ry + 10 && abs(y - sign_cy) <= sign_ry + 10)
                continue;
            const int yv = yp[y * ystride + x];
            const int uv = up[(y >> 1) * uvstride + (x >> 1)];
            const int vv = vp[(y >> 1) * uvstride + (x >> 1)];
            if (yv >= 120 && yv <= 220 && vv >= 158 && uv <= 92 && (vv - uv) >= 72)
                ++amber;
        }
    }
    return (amber >= 48 && amber <= 240) ? 1 : 0;
}

static int sli_analyze_yuv(const uint8_t* yp, int ystride, const uint8_t* up, const uint8_t* vp, int uvstride,
                           int w, int h, int* out_alert)
{
    *out_alert = 0;
    if (w < 400 || h < 240)
        return 0;
    const int act_h = h > 480 ? 480 : h;
    /* 800x480 Android Auto uses 1.6x wide anamorphic pixels (PAR 16000); 1280x480 / 1280x720 uses 1:1 square pixels */
    const int x_aspect_q8 = (w >= 760 && w <= 840 && act_h >= 440) ? 410 : 256;

    int best_speed = 0, best_conf = 0, best_cx = 0, best_cy = 0, best_ry = 0;
    const int y_min = 24, y_max = act_h - 8;
    const int x_min = 12, x_max = w - 12;

    for (int y = y_min; y < y_max; y += 2) {
        for (int x = x_min; x < x_max; x += 3) {
            if (best_ry > 0 && abs(x - best_cx) < best_ry && abs(y - best_cy) < best_ry)
                continue;
            const int yv = yp[y * ystride + x];
            const int uv = up[(y >> 1) * uvstride + (x >> 1)];
            const int vv = vp[(y >> 1) * uvstride + (x >> 1)];
            if (!sli_is_red(yv, uv, vv))
                continue;
            if (y >= 6) {
                const int ya = y - 5;
                if (sli_is_red(yp[ya * ystride + x], up[(ya >> 1) * uvstride + (x >> 1)], vp[(ya >> 1) * uvstride + (x >> 1)]))
                    continue;
            }
            int y_top = y;
            while (y_top > 4 && sli_is_red(yp[(y_top - 1) * ystride + x],
                                           up[((y_top - 1) >> 1) * uvstride + (x >> 1)],
                                           vp[((y_top - 1) >> 1) * uvstride + (x >> 1)]))
                --y_top;
            int y_in = y_top;
            while (y_in < act_h - 10 && y_in - y_top <= 13 &&
                   sli_is_red(yp[y_in * ystride + x], up[(y_in >> 1) * uvstride + (x >> 1)], vp[(y_in >> 1) * uvstride + (x >> 1)]))
                ++y_in;
            const int rim = y_in - y_top;
            if (rim < 1 || rim > 12)
                continue;
            if (y_in + 3 >= act_h || !sli_is_white(yp[(y_in + 2) * ystride + x],
                                                   up[((y_in + 2) >> 1) * uvstride + (x >> 1)],
                                                   vp[((y_in + 2) >> 1) * uvstride + (x >> 1)]))
                continue;
            int y_bot_in = -1;
            for (int yy = y_in + 16; yy < act_h - 1 && yy - y_top <= 92; ++yy) {
                if (sli_is_red(yp[yy * ystride + x], up[(yy >> 1) * uvstride + (x >> 1)], vp[(yy >> 1) * uvstride + (x >> 1)])) {
                    y_bot_in = yy;
                    break;
                }
            }
            if (y_bot_in < 0)
                continue;
            int y_bot = y_bot_in;
            while (y_bot + 1 < act_h && y_bot - y_bot_in <= 13 &&
                   sli_is_red(yp[(y_bot + 1) * ystride + x],
                              up[((y_bot + 1) >> 1) * uvstride + (x >> 1)],
                              vp[((y_bot + 1) >> 1) * uvstride + (x >> 1)]))
                ++y_bot;
            const int ry = (y_bot - y_top) / 2;
            if (ry < 11 || ry > 46)
                continue;
            const int cy = y_top + ry;
            int xl = x, xr = x;
            const int max_rx = (ry * 256) / x_aspect_q8 + 10;
            while (xl > 4 && x - xl <= max_rx &&
                   !sli_is_red(yp[cy * ystride + xl], up[(cy >> 1) * uvstride + (xl >> 1)], vp[(cy >> 1) * uvstride + (xl >> 1)]))
                --xl;
            while (xr + 1 < w - 4 && xr - x <= max_rx &&
                   !sli_is_red(yp[cy * ystride + xr], up[(cy >> 1) * uvstride + (xr >> 1)], vp[(cy >> 1) * uvstride + (xr >> 1)]))
                ++xr;
            if (!sli_is_red(yp[cy * ystride + xl], up[(cy >> 1) * uvstride + (xl >> 1)], vp[(cy >> 1) * uvstride + (xl >> 1)]) ||
                !sli_is_red(yp[cy * ystride + xr], up[(cy >> 1) * uvstride + (xr >> 1)], vp[(cy >> 1) * uvstride + (xr >> 1)]))
                continue;
            while (xl > 4 && x - xl <= max_rx + 12 &&
                   sli_is_red(yp[cy * ystride + (xl - 1)], up[(cy >> 1) * uvstride + ((xl - 1) >> 1)], vp[(cy >> 1) * uvstride + ((xl - 1) >> 1)]))
                --xl;
            while (xr + 1 < w - 4 && xr - x <= max_rx + 12 &&
                   sli_is_red(yp[cy * ystride + (xr + 1)], up[(cy >> 1) * uvstride + ((xr + 1) >> 1)], vp[(cy >> 1) * uvstride + ((xr + 1) >> 1)]))
                ++xr;
            const int cx = (xl + xr) / 2;
            const int rx = (xr - xl) / 2;
            const int exp_rx = (ry * 256) / x_aspect_q8;
            if (rx < 9 || abs(rx - exp_rx) > (exp_rx * 25) / 100 + 3)
                continue;

            int conf = 0;
            const int sp = sli_read_circle(yp, ystride, up, vp, uvstride, w, act_h, cx, cy, rx, ry, x_aspect_q8, &conf);
            if (sp > 0 && conf > best_conf) {
                best_speed = sp;
                best_conf = conf;
                best_cx = cx;
                best_cy = cy;
                best_ry = ry;
            }
        }
    }
    *out_alert = sli_detect_alert(yp, ystride, up, vp, uvstride, w, act_h, best_cx, best_cy, best_ry);
    return best_speed;
}

static void sli_write_state(int limit, int alert)
{
    if (limit <= 0 && alert <= 0) {
        unlink(SLI_OUT_FILE);
        return;
    }
    char buf[96];
    const int n = snprintf(buf, sizeof(buf), "limit=%d\nalert=%d\n", limit, alert);
    if (n <= 0)
        return;
    const int fd = open(SLI_TMP_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        if (write(fd, buf, (size_t)n) == n) {
            close(fd);
            rename(SLI_TMP_FILE, SLI_OUT_FILE);
        } else {
            close(fd);
            unlink(SLI_TMP_FILE);
        }
    }
}

/* what nbt_cluster is given, from each read: a limit counts at once while none is shown, else once read twice with no
 * other limit between, and stays 9 s after it was last read; the alert as read. Written at every read (nbt_cluster
 * takes the file for 12 s), logged only on a change. sli_track's state is the reader thread's; zeroed when the sign is
 * turned off. */
static struct {
    int limit, alert, cand, hits;
    long long seen;
} g_sli;

static void sli_track(int speed, int alert, long long now)
{
    const int limit = g_sli.limit, was = g_sli.alert;
    if (speed > 0) {
        if (speed == g_sli.limit) {
            g_sli.seen = now;
            g_sli.cand = speed;
            g_sli.hits = 2;
        } else if (!g_sli.limit || speed == g_sli.cand) {
            g_sli.hits = speed == g_sli.cand ? g_sli.hits + 1 : 1;
            g_sli.cand = speed;
            if (!g_sli.limit || g_sli.hits >= 2) {
                g_sli.limit = speed;
                g_sli.seen = now;
            }
        } else {
            g_sli.cand = speed;
            g_sli.hits = 1;
        }
    } else if (g_sli.limit && now - g_sli.seen > 9000)
        g_sli.limit = g_sli.cand = g_sli.hits = 0;
    g_sli.alert = alert > 0;
    sli_write_state(g_sli.limit, g_sli.alert);
    if (g_sli.limit != limit || g_sli.alert != was)
        say("speed limit sign: %d km/h, alert %d", g_sli.limit, g_sli.alert);
}

#endif
