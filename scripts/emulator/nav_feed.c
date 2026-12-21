// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Valentin Radu
/*
 * nav_feed.c - the emulator's scripted guidance for nbt_cluster: plays a script of nav.state contents (and the speed
 * sign's files) as a phone's session would write them, and after each step prints what nbt_cluster has drawn (its
 * scene file, cluster_scene.hpp) to the serial log, so two nbt_cluster builds can be compared step by step
 * (scripts/emulator.py NBT_EMULATOR_FEED; no nav_emu then).
 *
 *   nav_feed SCRIPT [TICK_MS]        TICK_MS: one tick of the script (default 250)
 *
 * The script, one step after the other:
 *   @ TICKS FLAGS LABEL      a step: how long it lasts; FLAGS "-" or letters: k keep nav.state as it is, s stale (it
 *                            is no longer rewritten during the step)
 *   N TEXT                   a line of nav.state ("N -": no nav.state at all)
 *   S TEXT                   a line of the speed sign's file /fs/ram3/nbt-aa-speedlimit ("S -": removed)
 *   W TEXT                   the word of NbtAndroidAutoRT/decoder.speedlimit ("W -": removed)
 *   F PATH TEXT              another file's one line (e.g. /fs/ram3/nbt-aa-headlights on)
 * A step without S / W lines leaves those files alone. nav.state is rewritten every second, as a guiding phone does.
 * Output: "[feed] step N of M: LABEL" at a step's start, "[feed] scene N LABEL | JSON" at its end, "[feed] done".
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#define NAV_DIR "/fs/ram3/nbt-aa-native"
#define NAV NAV_DIR "/nav.state"
#define SPEED "/fs/ram3/nbt-aa-speedlimit"
#define WORD "/var/opt/hmi/data/rw/NbtAndroidAutoRT/decoder.speedlimit"
#define SCENE "/fs/ram3/nbt-cluster-scene"

struct step { long ticks; char flags[8]; char label[160]; char nav[1200], speed[200], word[40], path[120], text[80];
              int has_speed, has_word; };

static void put(const char* path, const char* text)
{
    char tmp[200];
    int fd;
    if (!strcmp(text, "-\n")) { unlink(path); return; }
    snprintf(tmp, sizeof(tmp), "%s.feed", path);
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { printf("[feed] %s: %s\n", tmp, strerror(errno)); return; }
    if (write(fd, text, strlen(text)) != (ssize_t)strlen(text)) printf("[feed] %s: short write\n", tmp);
    close(fd);
    rename(tmp, path);
}

static void scene(int n, const char* label)
{
    static char b[65536];
    int fd = open(SCENE, O_RDONLY), got = 0, i;
    if (fd >= 0) { got = read(fd, b, sizeof(b) - 1); close(fd); }
    if (got < 0) got = 0;
    b[got] = 0;
    for (i = 0; i < got; ++i) if (b[i] == '\n' || b[i] == '\r') b[i] = ' ';
    printf("[feed] scene %d %s | %s\n", n, label, got ? b : "(none)");
}

int main(int argc, char** argv)
{
    static struct step s[400];
    int n = 0, i;
    long t, tick = argc > 2 ? atol(argv[2]) : 250;
    char line[1400];
    FILE* f = argc > 1 ? fopen(argv[1], "r") : 0;
    if (!f) { fprintf(stderr, "usage: nav_feed SCRIPT [TICK_MS]\n"); return 2; }
    setvbuf(stdout, 0, _IOLBF, 0);
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '@' && n < 400) {
            struct step* p = &s[n++];
            memset(p, 0, sizeof(*p));
            sscanf(line + 1, "%ld %7s %159[^\n]", &p->ticks, p->flags, p->label);
        } else if (n && line[0] == 'F' && line[1] == ' ') {
            struct step* p = &s[n - 1];
            if (sscanf(line + 2, "%119s %78[^\n]", p->path, p->text) == 2) strcat(p->text, "\n");
        } else if (n && line[1] == ' ' && strchr("NSW", line[0])) {
            struct step* p = &s[n - 1];
            char* to = line[0] == 'N' ? p->nav : line[0] == 'S' ? p->speed : p->word;
            size_t room = line[0] == 'N' ? sizeof(p->nav) : line[0] == 'S' ? sizeof(p->speed) : sizeof(p->word);
            if (strlen(to) + strlen(line + 2) < room) strcat(to, line + 2);
            if (line[0] == 'S') p->has_speed = 1;
            if (line[0] == 'W') p->has_word = 1;
        }
    }
    fclose(f);
    mkdir(NAV_DIR, 0755);
    printf("[feed] %d steps, %ld ms a tick\n", n, tick);
    for (i = 0; i < n; ++i) {
        const struct step* p = &s[i];
        const int keep = strchr(p->flags, 'k') != 0, stale = strchr(p->flags, 's') != 0;
        printf("[feed] step %d of %d: %s\n", i + 1, n, p->label);
        if (!keep) put(NAV, p->nav);
        if (p->has_speed) put(SPEED, p->speed);
        if (p->has_word) put(WORD, p->word);
        if (p->path[0]) put(p->path, p->text);
        for (t = 0; t < p->ticks; ++t) {
            usleep((useconds_t)tick * 1000);
            if (!stale && (t + 1) * tick / 1000 != t * tick / 1000) {   /* a second went by */
                if (!keep && strcmp(p->nav, "-\n")) put(NAV, p->nav);
                else if (keep) utime(NAV, 0);
                if (access(SPEED, F_OK) == 0) utime(SPEED, 0);
            }
        }
        scene(i + 1, p->label);
    }
    printf("[feed] done\n");
    return 0;
}
