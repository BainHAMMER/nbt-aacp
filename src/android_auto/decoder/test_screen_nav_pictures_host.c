/* nbt_decoder host test: the Waze reader (nbt_screen_nav.h) on real pictures from the car, when there are any.
 * SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu
 *
 *   gcc -std=gnu99 -Wall -Wextra -Wno-unused-function -Isrc/android_auto/decoder \
 *       src/android_auto/decoder/test_screen_nav_pictures_host.c \
 *       -lm -o test_sn_pictures && ./test_sn_pictures local/sn-pictures
 *
 * The folder holds the reader's snapshots (decoder.screennavrec: the picture's top half, P5 PGM) and expected.txt,
 * a line each: "<file> <type> <angle, -1 none> <distance as written>"; the pictures are the owner's (they show where he
 * drove) and stay out of git, so without the folder the test passes with nothing checked. Each picture is read as the
 * car reads it: the top half of a picture twice as high. Exit 0 = every picture read as expected. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nbt_screen_nav.h"

int main(int argc, char** argv)
{
    char path[512], line[256], file[128], dist[32];
    int type, angle, n = 0, bad = 0;
    if (argc < 2) {
        printf("no folder: nothing checked\n");
        return 0;
    }
    snprintf(path, sizeof(path), "%s/expected.txt", argv[1]);
    FILE* list = fopen(path, "r");
    if (!list) {
        printf("no %s: nothing checked\n", path);
        return 0;
    }
    while (fgets(line, sizeof(line), list)) {
        if (line[0] == '#' || sscanf(line, "%127s %d %d %31s", file, &type, &angle, dist) != 4)
            continue;
        snprintf(path, sizeof(path), "%s/%s", argv[1], file);
        FILE* f = fopen(path, "rb");
        char magic[3];
        int w, h, max;
        if (!f || fscanf(f, "%2s %d %d %d", magic, &w, &h, &max) != 4 || strcmp(magic, "P5")) {
            printf("FAIL %s: not a P5 picture\n", file);
            ++bad;
            if (f) fclose(f);
            continue;
        }
        fgetc(f);
        uint8_t* y = (uint8_t*)calloc((size_t)w * h * 2, 1);
        const size_t got = fread(y, 1, (size_t)w * h, f);
        fclose(f);
        struct sn_result r;
        memset(&r, 0, sizeof(r));
        const int ok = got == (size_t)w * h && sn_read(y, w, h * 2, w, &r);
        const int fine = ok && r.type == type && !strcmp(r.dist_text, dist) &&
                         (angle < 0 ? !r.has_angle : r.has_angle && abs(r.angle - angle) <= 15);
        printf("%s %s: type %d angle %d dist %s (expected %d %d %s)\n", fine ? "ok  " : "FAIL", file, ok ? r.type : -1,
               r.has_angle ? r.angle : -1, ok ? r.dist_text : "-", type, angle, dist);
        bad += !fine;
        ++n;
        free(y);
    }
    fclose(list);
    printf("%d pictures, %d wrong\n", n, bad);
    return bad != 0;
}
