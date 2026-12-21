/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu
 *
 * route_emu.c - emulator only: the web page's Route Simulation (nbt_remote) played to the iPhone through ChairPlay. In the
 * car nbt_carplay plays the drive the page writes (src/carplay/cp_loc_feed.c, REPLAY_FILE) to the iPhone; the emulator
 * runs no nbt_carplay and its iPhone is ChairPlay's, so this does nbt_carplay's part: the drive goes to ChairPlay as a GPX
 * track (POST /api/track: "gpx:<name>\n<gpx>", "play", "pace:<factor>", "stop"), and REPLAY_STATUS gets where it is, once a
 * second, as nbt_carplay writes it for the page's map. Built and started by scripts/emulator.py (QNX toolchain).
 *
 *   route_emu HOST PORT HOST_HEADER   ChairPlay as the guest reaches it (10.0.2.2 is the PC), the Host it checks
 */
#include <arpa/inet.h>
#include <math.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define REPLAY_FILE "/fs/ram3/nbt-aa-location-replay"
#define REPLAY_FACTOR "/fs/ram3/nbt-aa-location-replay-factor"
#define REPLAY_STATUS "/fs/ram3/nbt-aa-location-replay-status"
#define REPLAY_MAX 20000

struct point { double t, lat, lon, v, c; };
static struct point g_p[REPLAY_MAX];
static unsigned g_n;
static const char *g_host, *g_header;
static int g_port;

static long long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* POST /api/track {"action": action}; the HTTP status, -1 when ChairPlay does not answer */
static int track(const char* action)
{
    size_t al = strlen(action), cap = al * 2 + 64, jl = 0;
    char* json = malloc(cap);
    if (!json) return -1;
    jl += (size_t)sprintf(json, "{\"action\":\"");
    for (size_t i = 0; i < al; i++) {
        const char ch = action[i];
        if (ch == '"' || ch == '\\') { json[jl++] = '\\'; json[jl++] = ch; }
        else if (ch == '\n') { json[jl++] = '\\'; json[jl++] = 'n'; }
        else if ((unsigned char)ch >= 32) json[jl++] = ch;
    }
    jl += (size_t)sprintf(json + jl, "\"}");
    char head[300];
    const int hl = snprintf(head, sizeof head, "POST /api/track HTTP/1.1\r\nHost: %s\r\nContent-Type: application/json\r\n"
                            "Content-Length: %u\r\nConnection: close\r\n\r\n", g_header, (unsigned)jl);
    int status = -1;
    const int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)g_port);
    struct timeval tv = {10, 0};
    if (s >= 0 && inet_aton(g_host, &a.sin_addr)) {
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        if (connect(s, (struct sockaddr*)&a, sizeof a) == 0 && send(s, head, (size_t)hl, 0) == hl) {
            size_t sent = 0;
            while (sent < jl) {
                const int n = send(s, json + sent, jl - sent, 0);
                if (n <= 0) break;
                sent += (size_t)n;
            }
            char r[64];
            const int n = recv(s, r, sizeof r - 1, 0);
            if (n > 12) { r[n] = 0; status = atoi(r + 9); }
        }
    }
    if (s >= 0) close(s);
    free(json);
    printf("ROUTE_EMU ChairPlay %.*s: %d\n", (int)(strchr(action, '\n') ? strchr(action, '\n') - action : (long)al), action,
           status);
    fflush(stdout);
    return status;
}

static unsigned load(void)
{
    FILE* f = fopen(REPLAY_FILE, "r");
    char line[256];
    unsigned n = 0;
    if (!f) return 0;
    while (n < REPLAY_MAX && fgets(line, sizeof line, f)) {
        struct point p;
        if (line[0] == '#' || sscanf(line, "%lf %lf %lf %lf %lf", &p.t, &p.lat, &p.lon, &p.v, &p.c) < 5) continue;
        if (fabs(p.lat) > 89 || fabs(p.lon) > 180 || p.v < 0 || (n && p.t <= g_p[n - 1].t)) continue;
        g_p[n++] = p;
    }
    fclose(f);
    return n;
}

/* the drive as GPX, its times from 2026-01-01 */
static char* gpx(void)
{
    char* g = malloc((size_t)g_n * 120 + 400);
    if (!g) return NULL;
    size_t l = (size_t)sprintf(g, "gpx:route.gpx\n<?xml version=\"1.0\"?><gpx version=\"1.1\" creator=\"nbt-aacp\" "
                                  "xmlns=\"http://www.topografix.com/GPX/1/1\"><trk><trkseg>");
    for (unsigned i = 0; i < g_n; i++) {
        const double t = g_p[i].t - g_p[0].t;
        const long s = (long)t;
        l += (size_t)sprintf(g + l, "<trkpt lat=\"%.7f\" lon=\"%.7f\"><time>2026-01-%02ldT%02ld:%02ld:%06.3fZ</time></trkpt>",
                             g_p[i].lat, g_p[i].lon, 1 + s / 86400, s / 3600 % 24, s / 60 % 60, fmod(t, 60));
    }
    sprintf(g + l, "</trkseg></trk></gpx>");
    return g;
}

static void status(const char* state, double t, double lat, double lon, double kmh, double factor, const char* why)
{
    char b[300];
    const int n = snprintf(b, sizeof b, "state=%s\nt=%.1f\ntotal=%.1f\nlat=%.7f\nlon=%.7f\nkmh=%.1f\nfactor=%.2f\nwhy=%s\n",
                           state, t, g_n ? g_p[g_n - 1].t : 0.0, lat, lon, kmh, factor, why);
    FILE* f = fopen(REPLAY_STATUS ".tmp", "w");
    if (!f) return;
    fwrite(b, 1, (size_t)n, f);
    fclose(f);
    rename(REPLAY_STATUS ".tmp", REPLAY_STATUS);
}

int main(int argc, char** argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: route_emu HOST PORT HOST_HEADER\n");
        return 2;
    }
    g_host = argv[1];
    g_port = atoi(argv[2]);
    g_header = argv[3];
    time_t mtime = 0;
    off_t size = 0;
    int playing = 0, end = 0;
    double t = 0, factor = 1, lat = 0, lon = 0;
    long long at = 0;
    for (;; sleep(1)) {
        struct stat st;
        if (stat(REPLAY_FILE, &st) != 0) {
            if (playing) {
                track("stop");
                status("stopped", t, lat, lon, 0, factor, "its file was removed");
            }
            playing = 0;
            mtime = 0;
            size = 0;
            continue;
        }
        if (st.st_mtime != mtime || st.st_size != size) {   /* a new drive: from its start */
            mtime = st.st_mtime;
            size = st.st_size;
            g_n = load();
            playing = end = 0;
            if (!g_n) {
                status("stopped", 0, 0, 0, 0, factor, "no points");
                continue;
            }
            char* g = gpx();
            const int ok = g && track(g) == 200 && track("play") == 200;
            free(g);
            if (!ok) {
                status("stopped", 0, g_p[0].lat, g_p[0].lon, 0, factor, "ChairPlay did not take it");
                continue;
            }
            factor = 1;
            playing = 1;
            t = g_p[0].t;
            at = now_ms();
        }
        if (!playing) continue;
        char fb[32] = "";
        FILE* ff = fopen(REPLAY_FACTOR, "r");
        double f = 1;
        if (ff) {
            if (fgets(fb, sizeof fb, ff)) f = atof(fb);
            fclose(ff);
        }
        if (f < 0.1 || f > 20) f = 1;
        if (f != factor) {
            snprintf(fb, sizeof fb, "pace:%.2f", f);
            track(fb);
            factor = f;
        }
        const long long now = now_ms();
        t += (double)(now - at) / 1000.0 * factor;
        at = now;
        unsigned i = 0;
        while (i + 1 < g_n && g_p[i + 1].t <= t) ++i;
        double w = 0, kmh = g_p[i].v * factor * 3.6;
        if (i + 1 < g_n && t >= g_p[i].t) w = (t - g_p[i].t) / (g_p[i + 1].t - g_p[i].t);
        else if (i + 1 >= g_n) { end = 1; kmh = 0; }
        const unsigned j = i + 1 < g_n ? i + 1 : i;
        lat = g_p[i].lat + (g_p[j].lat - g_p[i].lat) * w;
        lon = g_p[i].lon + (g_p[j].lon - g_p[i].lon) * w;
        status(end ? "end" : "playing", t, lat, lon, kmh, factor, "");
    }
}
