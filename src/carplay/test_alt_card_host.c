/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu. GNU GPL version 3 with the additional permission in NOTICE.md (GPLv3 parts). */
/* Host test of cp_alt_card.h, the AltScreen's turn card reader.
 *
 * Without arguments: cards drawn from the reader's own templates (cp_alt_tpl.h) where the iPhone draws them at 1280 x 200
 * (icon at x 36, distance at x 106, street at x 27, the bar from row 134 with lanes in the middle and the next turn at
 * the right), and pictures that are no card.
 * With a recording (1280 x 200 luma frames, ffmpeg -pix_fmt gray) and its reviewed readings (frame, then the fields
 * as local/alt/tools/run.c prints them): every listed frame read again and compared. Recordings stay in local/.
 *
 *   gcc -std=gnu99 -O2 -Wall -Wextra -Isrc/carplay src/carplay/test_alt_card_host.c -o test_alt_card && ./test_alt_card
 *   ./test_alt_card local/alt/W1.y local/alt/expected.tsv
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cp_alt_card.h"

static int g_n, g_bad;
static void check(const char* what, int ok)
{
    ++g_n;
    if (!ok) {
        ++g_bad;
        printf("FAIL %s\n", what);
    }
}

static uint8_t g_y[AC_W * AC_H];

static void blank(int bar)
{
    memset(g_y, 37, sizeof(g_y));
    if (bar)
        memset(g_y + 134 * AC_W, 69, (AC_H - 134) * AC_W);
}

static const struct act* find(int kind, const char* label)
{
    for (int i = 0; i < AC_NTPL; ++i)
        if (ac_tpl[i].kind == kind && !strcmp(ac_tpl[i].label, label) && !ac_tpl[i].src)
            return &ac_tpl[i];
    for (int i = 0; i < AC_NTPL; ++i)
        if (ac_tpl[i].kind == kind && !strcmp(ac_tpl[i].label, label))
            return &ac_tpl[i];
    return 0;
}

/* template t with its top left at x, y, its strongest ink at level */
static void draw(const struct act* t, int x, int y, int level)
{
    for (int yy = 0; yy < t->h; ++yy)
        for (int xx = 0; xx < t->w; ++xx) {
            const int a = t->a[yy * t->w + xx];
            uint8_t* p = &g_y[(y + yy) * AC_W + x + xx];
            const int v = *p + (level - *p) * a / 255;
            if (a)
                *p = (uint8_t)v;
        }
}

/* text of one kind on a baseline from x: letters 2 px apart, a space 10 px; descenders 5 under the line, a comma 7 */
static int text(int kind, const char* s, int x, int base, int level)
{
    char one[2] = {0, 0};
    for (; *s; ++s) {
        if (*s == ' ') {
            x += 10;
            continue;
        }
        if (*s == '.' && kind == ACT_STREET) {   /* a point: a dot of 4 x 5 on the line, as the iPhone's */
            for (int yy = base - 4; yy <= base; ++yy)
                for (int xx = x; xx < x + 4; ++xx)
                    g_y[yy * AC_W + xx] = (uint8_t)level;
            x += 6;
            continue;
        }
        one[0] = *s;
        const struct act* t = find(kind, *s == 'l' && kind == ACT_STREET ? "STEM" : one);   /* l: the tall stem */
        if (t && *s == 'l')
            for (int i = 0; i < AC_NTPL; ++i)
                if (ac_tpl[i].kind == ACT_STREET && !strcmp(ac_tpl[i].label, "STEM") && ac_tpl[i].h >= 21)
                    t = &ac_tpl[i];
        if (!t) {
            printf("no template %s\n", one);
            continue;
        }
        const int bottom = *s == ',' ? base + 7 : strchr("gjpqy", *s) ? base + 5 : base;
        draw(t, x, bottom - t->h + 1, level);
        x += t->w + 2;
    }
    return x;
}

static void test_drawn(void)
{
    struct ac_result r;
    char what[400];

    blank(0);
    check("an empty AltScreen: no card", !ac_read(g_y, AC_W, &r) && !r.status);

    blank(0);   /* the card without a bar: icon, distance, street under both */
    draw(find(ACT_ICON, "T8"), 36, 54, 255);
    text(ACT_DIST, "380", 106, 92, 255);
    text(ACT_DIST, "m", 185, 92, 255);
    text(ACT_STREET, "Bd. Theodor Pallady", 27, 149, 202);
    check("a right turn: read", ac_read(g_y, AC_W, &r) == 1 && r.status == 1);
    snprintf(what, sizeof(what), "a right turn: type %d dist %s unit %d road '%s'", r.type, r.dist_text, r.unit, r.road);
    check(what, r.type == 8 && !strcmp(r.dist_text, "380") && r.unit == 1 && r.dist_m == 380 &&
                    !strcmp(r.road, "Bd. Theodor Pallady") && r.type2 == -1 && !r.lanes[0]);

    blank(1);   /* with the bar: lanes (the first to take, white) and the next turn */
    draw(find(ACT_ICON, "U11"), 36, 21, 255);
    text(ACT_DIST, "3,4", 106, 59, 255);
    text(ACT_DIST, "km", 175, 59, 255);
    text(ACT_STREET, "Calea Floreasca", 27, 116, 202);
    draw(find(ACT_LANE, "L8"), 547, 153, 255);
    draw(find(ACT_LANE, "L1"), 634, 150, 170);
    draw(find(ACT_LANE, "L1"), 714, 150, 170);
    draw(find(ACT_NEXT, "T7"), 1221, 147, 255);
    check("a U-turn with lanes: read", ac_read(g_y, AC_W, &r) == 1);
    snprintf(what, sizeof(what), "a U-turn with lanes: type %d dist %s %ld m unit %d road '%s' lanes %s next %d", r.type,
             r.dist_text, r.dist_m, r.unit, r.road, r.lanes, r.type2);
    check(what, r.type == 11 && !strcmp(r.dist_text, "3,4") && r.dist_m == 3400 && r.unit == 3 &&
                    !strcmp(r.road, "Calea Floreasca") && !strcmp(r.lanes, "8h,1o,1o") && r.type2 == 7);

    blank(0);   /* a roundabout without a number, its street missing */
    draw(find(ACT_ICON, "R180"), 41, 38, 255);
    text(ACT_DIST, "130", 86, 61, 255);
    text(ACT_DIST, "m", 158, 61, 255);
    check("a roundabout straight on", ac_read(g_y, AC_W, &r) == 1 && r.type == 34 && r.angle == 180 && !r.road[0]);

    blank(0);   /* white text without a distance (Proceed to route): no card */
    text(ACT_STREET, "Proceed to route", 521, 111, 255);
    check("text without a distance: no card", !ac_read(g_y, AC_W, &r));

    blank(0);   /* digits without a unit: no card */
    draw(find(ACT_ICON, "T7"), 36, 54, 255);
    text(ACT_DIST, "380", 106, 92, 255);
    check("a distance without its unit: no card", !ac_read(g_y, AC_W, &r));

    blank(0);   /* noise everywhere (a map, a picture): no card, and no crash */
    srand(7);
    for (int i = 0; i < AC_W * AC_H; ++i)
        g_y[i] = (uint8_t)(rand() & 255);
    check("noise: no card", !ac_read(g_y, AC_W, &r));
}

/* a recording and its reviewed readings: frame, status, type, angle, exit, dist_text, unit, type2, lanes, road */
static void test_recording(const char* frames, const char* expected)
{
    FILE* f = fopen(frames, "rb");
    FILE* e = fopen(expected, "r");
    char line[512];
    int n = 0, bad = 0;
    if (!f || !e) {
        printf("FAIL cannot open %s or %s\n", frames, expected);
        ++g_bad;
        return;
    }
    while (fgets(line, sizeof(line), e)) {
        char got[512], what[1100];
        struct ac_result r;
        const long frame = atol(line);
        line[strcspn(line, "\r\n")] = 0;
        if (fseek(f, frame * (long)sizeof(g_y), SEEK_SET) || fread(g_y, 1, sizeof(g_y), f) != sizeof(g_y))
            break;
        ac_read(g_y, AC_W, &r);
        snprintf(got, sizeof(got), "%ld\t%d\t%d\t%d\t%d\t%s\t%d\t%d\t%s\t%s", frame, r.status, r.type, r.angle, r.exit_no,
                 r.dist_text, r.unit, r.type2, r.lanes, r.road);
        ++n;
        if (strcmp(got, line)) {
            ++bad;
            snprintf(what, sizeof(what), "frame %ld: read  %s\n      expected %s", frame, got, line);
            check(what, 0);
        }
    }
    printf("%s: %d frames, %d differ\n", frames, n, bad);
    check("the recording's frames all read", n > 0);
    fclose(f);
    fclose(e);
}

int main(int argc, char** argv)
{
    test_drawn();
    if (argc >= 3)
        test_recording(argv[1], argv[2]);
    printf("%d checks, %d failed\n", g_n, g_bad);
    return g_bad != 0;
}
