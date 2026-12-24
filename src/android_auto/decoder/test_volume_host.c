/* Host regression test of nbt_decoder.c's volume popup overlay repainting (vol_wipe / vol_restore / vol_blit) and of
 * its looks (vol_look: the stock popup, the compact top pill, Android Auto's look of nbt_volume_aa.h).
 * SPDX-License-Identifier: GPL-3.0-only
 *
 *   gcc -std=gnu99 -Wall -Wextra -Wno-unused-function -U_FORTIFY_SOURCE -fsanitize=address,undefined \
 *       -Wl,--wrap=access,--wrap=open,--wrap=fopen \
 *       -Isrc/android_auto/decoder/test_volume_stub -Isrc/android_auto/decoder/ffmpeg -Isrc/android_auto/decoder \
 *       src/android_auto/decoder/test_volume_host.c -lm -lpthread -ldl -o test_volume && ./test_volume
 *
 * --wrap: the decoder's own files (/fs/ram3/..., RT_DIR/...) are opened in a temporary folder instead, so the volume
 * lines, the phone's kind and the driving side come from the test. The stock popup, the compact pill in a CarPlay
 * session and "Off" are checked against golden hashes (frames, state and log lines of fixed scenarios) taken from the
 * decoder before Android Auto's look: build this file once more with -DVOLUME_GOLDEN_PRINT against that nbt_decoder.c
 * (it then runs only the scenarios and prints the hashes) to take them again.
 */
#define main decoder_main
#include "nbt_decoder.c"
#undef main

#include <dirent.h>

static int g_bad, g_n;
static void check(const char* what, int ok)
{
    ++g_n;
    if (!ok) {
        ++g_bad;
        printf("FAIL %s\n", what);
    }
}

/* ---- the decoder's files in a temporary folder (--wrap) ---- */
static char g_root[64];

static const char* redirect(const char* path, char* buf, size_t n)
{
    static const char ram[] = "/fs/ram3/", rt[] = RT_DIR "/";
    if (g_root[0] && !strncmp(path, ram, sizeof(ram) - 1))
        snprintf(buf, n, "%s/ram3_%s", g_root, path + sizeof(ram) - 1);
    else if (g_root[0] && !strncmp(path, rt, sizeof(rt) - 1))
        snprintf(buf, n, "%s/rt_%s", g_root, path + sizeof(rt) - 1);
    else
        return path;
    return buf;
}

int __real_access(const char* path, int mode);
int __wrap_access(const char* path, int mode)
{
    char b[256];
    return __real_access(redirect(path, b, sizeof(b)), mode);
}

int __real_open(const char* path, int flags, ...);
int __wrap_open(const char* path, int flags, ...)
{
    char b[256];
    int mode = 0;
    if (flags & O_CREAT) {
        va_list a;
        va_start(a, flags);
        mode = va_arg(a, int);
        va_end(a);
    }
    return __real_open(redirect(path, b, sizeof(b)), flags, mode);
}

FILE* __real_fopen(const char* path, const char* mode);
FILE* __wrap_fopen(const char* path, const char* mode)
{
    char b[256];
    return __real_fopen(redirect(path, b, sizeof(b)), mode);
}

/* a file as the decoder names it: its text, or (0) none */
static void put_file(const char* path, const char* text)
{
    char b[256];
    const char* const p = redirect(path, b, sizeof(b));
    if (!text) {
        unlink(p);
        return;
    }
    FILE* f = __real_fopen(p, "w");
    if (f) {
        fputs(text, f);
        fclose(f);
    }
}

/* the temporary folder and its files away */
static void root_remove(void)
{
    DIR* d = opendir(g_root);
    struct dirent* e;
    char p[320];
    while (d && (e = readdir(d)) != 0)
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) {
            snprintf(p, sizeof(p), "%s/%s", g_root, e->d_name);
            unlink(p);
        }
    if (d)
        closedir(d);
    rmdir(g_root);
}

/* ---- say()'s lines (stdout), their time stripped ---- */
static char g_log[16384];
static int g_log_fd = -1;
static FILE* g_log_file;

static void log_begin(void)
{
    fflush(stdout);
    g_log_file = tmpfile();
    g_log_fd = dup(1);
    if (g_log_file && g_log_fd >= 0)
        dup2(fileno(g_log_file), 1);
}

static const char* log_end(void)
{
    g_log[0] = 0;
    fflush(stdout);
    if (g_log_fd >= 0) {
        dup2(g_log_fd, 1);
        close(g_log_fd);
        g_log_fd = -1;
    }
    if (!g_log_file)
        return g_log;
    rewind(g_log_file);
    char line[512];
    size_t used = 0;
    while (fgets(line, sizeof(line), g_log_file)) {
        const char* p = line;   /* "%5lld.%03lld " */
        while (*p == ' ' || (*p >= '0' && *p <= '9'))
            ++p;
        if (*p == '.' && p[1] && p[2] && p[3] && p[4] == ' ')
            p += 5;
        const size_t n = strlen(p);
        if (used + n + 1 < sizeof(g_log)) {
            memcpy(g_log + used, p, n + 1);
            used += n;
        }
    }
    fclose(g_log_file);
    g_log_file = 0;
    return g_log;
}

static uint8_t g_test_frame[1280 * 480];

static void reset_scene(int fw, int fh)
{
    memset(&g_sub, 0, sizeof(g_sub));
    memset(&g_vol, 0, sizeof(g_vol));
    memset(&g_panel, 0, sizeof(g_panel));
    memset(&g_fps, 0, sizeof(g_fps));
    memset(&g_notice, 0, sizeof(g_notice));
    memset(&g_lay, 0, sizeof(g_lay));
    memset(&g_win, 0, sizeof(g_win));
    memset(g_test_frame, 0, sizeof(g_test_frame));
    memset(g_fps_px, 0, sizeof(g_fps_px));
    g_notice_started = 0;
    g_mini = 0;
    g_sub.fw = fw;
    g_sub.fh = fh;
    g_sub.frame = g_test_frame;
    g_win.shown = 1;
    g_lay.bar = CP_NAVBAR_W;
    g_vol.seq = 0;
    g_vol.read_at = 1000000000LL; /* drive vol_policy animations without touching /fs/ram3 */
}

static uint8_t box_pattern(int row, int col)
{
    return (uint8_t)(0xf0 | (1 + ((row * 7 + col) % 9)));
}

static uint8_t fps_pattern(int row, int col)
{
    return (uint8_t)(0xe0 | (10 + ((row * 5 + col) % 6)));
}

static void place_box(int x, int y, int w, int h)
{
    g_sub.x = x;
    g_sub.y = y;
    g_panel.w = w;
    g_panel.h = h;
    for (int row = 0; row < h; ++row)
        for (int col = 0; col < w; ++col)
            g_sub.last[row * w + col] = box_pattern(row, col);
    g_sub.box_in = 1;
    sub_put(x, y, w, h, g_sub.last);
}

static void place_fps(void)
{
    for (int row = 0; row < FPS_H; ++row)
        for (int col = 0; col < FPS_W; ++col)
            g_fps_px[row * FPS_W + col] = fps_pattern(row, col);
    g_sub.fps_in = 1;
    sub_put(fps_x(), fps_y(), FPS_W, FPS_H, g_fps_px);
}

static int box_intact(void)
{
    for (int row = 0; row < g_panel.h; ++row)
        for (int col = 0; col < g_panel.w; ++col) {
            const int fy = g_sub.y + row, fx = g_sub.x + col;
            if (g_sub.frame[(size_t)fy * g_sub.fw + fx] != g_sub.last[row * g_panel.w + col])
                return 0;
        }
    return 1;
}

static int fps_intact(void)
{
    const int fx0 = fps_x(), fy0 = fps_y();
    for (int row = 0; row < FPS_H; ++row)
        for (int col = 0; col < FPS_W; ++col)
            if (g_sub.frame[(size_t)(fy0 + row) * g_sub.fw + (fx0 + col)] != g_fps_px[row * FPS_W + col])
                return 0;
    return 1;
}

static int frame_matches_layers(int with_box, int with_fps, int with_notice)
{
    const int fx0 = fps_x(), fy0 = fps_y();
    for (int row = 0; row < g_sub.fh; ++row)
        for (int col = 0; col < g_sub.fw; ++col) {
            uint8_t expect = 0;
            if (with_box && row >= g_sub.y && row < g_sub.y + g_panel.h &&
                col >= g_sub.x && col < g_sub.x + g_panel.w)
                expect = g_sub.last[(row - g_sub.y) * g_panel.w + (col - g_sub.x)];
            if (with_fps && row >= fy0 && row < fy0 + FPS_H && col >= fx0 && col < fx0 + FPS_W)
                expect = g_fps_px[(row - fy0) * FPS_W + (col - fx0)];
            if (with_notice && row >= g_notice.y && row < g_notice.y + g_notice.h &&
                col >= g_notice.x && col < g_notice.x + g_notice.w) {
                const uint8_t np = g_notice.px[(row - g_notice.y) * g_notice.w + (col - g_notice.x)];
                if (np)
                    expect = np;
            }
            if (g_sub.frame[(size_t)row * g_sub.fw + col] != expect)
                return 0;
        }
    return 1;
}

static void start_pill(long long t0, int level)
{
    g_vol.pill = 1;
    g_vol.level = level;
    g_vol.max = 100;
    g_vol.muted = 0;
    g_vol.type = 1;
    const int fill = (level * PILL_BAR_W + 50) / 100;
    g_vol.disp_fill = fill * 16;
    g_vol.fade = 1;
    g_vol.until = t0;
    pill_draw(fill, level, 0, 1);
}

static void test_pill_restores_trip_box(void)
{
    reset_scene(1280, 480);
    g_vol.pill = 1;
    const int px = vol_x();
    /* Place a trip box intersecting the top-left rounded corner and lower half of the pill. */
    place_box(px - 4, PILL_Y_TARGET - 2, 24, PILL_H + 10);

    const long long t0 = 1000;
    start_pill(t0, 62);
    /* Slide-in starts at PILL_Y_START (-24), clipping negative rows while touching top of box. */
    vol_policy(t0);
    check("pill slide-in starts off-top and active", g_sub.vol_in && g_vol.drawn_y == PILL_Y_START);

    /* Reach hold position at PILL_Y_TARGET. */
    vol_policy(t0 + PILL_IN_MS);
    check("pill reaches hold target", g_sub.vol_in && g_vol.fade == 2 && g_vol.drawn_y == PILL_Y_TARGET);
    /* Top-left corner of pill bounding box is transparent (0 in g_vol_px), so trip box shows through. */
    check("pill corner pixel is transparent", g_vol_px[0] == 0);
    check("pill transparent corner preserves trip box underneath",
          g_sub.frame[(size_t)PILL_Y_TARGET * g_sub.fw + px] ==
              box_pattern(PILL_Y_TARGET - g_sub.y, px - g_sub.x));
    /* Center of pill covers the trip box. */
    check("pill opaque interior draws over trip box",
          g_sub.frame[(size_t)(PILL_Y_TARGET + PILL_H / 2) * g_sub.fw + (px + 10)] ==
              g_vol_px[(PILL_H / 2) * PILL_W + 10]);

    /* Begin slide-out and step mid-retraction: bottom rows exposed again must be restored already. */
    const long long leave = t0 + PILL_IN_MS + PILL_SHOW_MS;
    vol_policy(leave);
    vol_policy(leave + 140);
    check("pill sliding out moves up", g_sub.vol_in && g_vol.fade == 3 && g_vol.drawn_y < PILL_Y_TARGET);
    const int exposed_row = PILL_Y_TARGET + PILL_H - 1;
    check("trip box row uncovered during slide-out is restored immediately",
          g_sub.frame[(size_t)exposed_row * g_sub.fw + (px + 6)] ==
              box_pattern(exposed_row - g_sub.y, (px + 6) - g_sub.x));

    /* Finish dismissal. */
    vol_policy(leave + PILL_OUT_MS);
    check("pill dismissed cleanly", !g_sub.vol_in && g_vol.fade == 0);
    check("trip box restored pixel-exact after pill dismissal", frame_matches_layers(1, 0, 0));
}

static void test_pill_restores_fps_in_split_screen(void)
{
    /* In 800x480 split screen with 140 px CarPlay bar, FPS (x=152..384, y=12..46) overlaps pill (x=282..658, y=14..62). */
    reset_scene(800, 480);
    g_vol.pill = 1;
    check("split-screen FPS and pill genuinely overlap", fps_x() + FPS_W > vol_x() && fps_y() < PILL_Y_TARGET + PILL_H);
    place_fps();

    const long long t0 = 2000;
    start_pill(t0, 40);
    vol_policy(t0);
    vol_policy(t0 + PILL_IN_MS / 2);
    vol_policy(t0 + PILL_IN_MS);
    vol_policy(t0 + PILL_IN_MS + PILL_SHOW_MS);
    vol_policy(t0 + PILL_IN_MS + PILL_SHOW_MS + PILL_OUT_MS);
    check("pill dismissed in split screen", !g_sub.vol_in);
    check("split-screen FPS restored pixel-exact after pill", fps_intact() && frame_matches_layers(0, 1, 0));
}

static void test_both_layers_and_mid_animation_clear(void)
{
    reset_scene(800, 480);
    g_vol.pill = 1;
    place_box(vol_x() + PILL_W - 20, PILL_Y_TARGET + 10, 32, 40);
    place_fps();

    const long long t0 = 3000;
    start_pill(t0, 80);
    vol_policy(t0 + PILL_IN_MS);
    check("pill active over both layers", g_sub.vol_in);
    /* Style toggle or novolume calls vol_clear() mid-hold. */
    vol_clear();
    check("mid-animation vol_clear restores both box and FPS",
          !g_sub.vol_in && box_intact() && fps_intact() && frame_matches_layers(1, 1, 0));

    /* Calling vol_clear() again while inactive must not force an unnecessary upload. */
    g_sub.upload = 0;
    vol_clear();
    check("vol_clear while inactive does not dirty upload", g_sub.upload == 0);
}

static void test_notice_stays_on_top_across_vol_clear(void)
{
    reset_scene(1280, 480);
    g_vol.pill = 1;
    const int px = vol_x();
    place_box(px + 20, PILL_Y_TARGET + 4, 40, 40);

    static uint8_t notice_buf[24 * 16];
    g_notice.x = px + 30;
    g_notice.y = PILL_Y_TARGET + 10;
    g_notice.w = 24;
    g_notice.h = 16;
    g_notice.px = notice_buf;
    for (int i = 0; i < g_notice.w * g_notice.h; ++i)
        g_notice.px[i] = 0xf0; /* opaque notice text/panel marker */
    g_notice.px[0] = 0;        /* transparent notice corner */
    g_sub.notice_in = 1;
    g_notice_started = 1;
    notice_on_top();

    const long long t0 = 4000;
    start_pill(t0, 50);
    vol_policy(t0 + PILL_IN_MS);
    check("notice pixel stays on top of pill",
          g_sub.frame[(size_t)(g_notice.y + 4) * g_sub.fw + (g_notice.x + 4)] == 0xf0);

    /* Direct vol_clear() (as from settings_poll / layout_poll) restores box and keeps notice on top. */
    vol_clear();
    check("vol_clear restores box under notice and keeps notice on top", frame_matches_layers(1, 0, 1));

    /* vol_put_rect with alpha15 <= 0 also wipes cleanly and keeps notice on top. */
    vol_put_rect(px, PILL_Y_TARGET, PILL_W, PILL_H, g_vol_px, 15);
    notice_on_top();
    vol_put_rect(px, PILL_Y_TARGET, PILL_W, PILL_H, g_vol_px, 0);
    check("vol_put_rect alpha=0 restores box and keeps notice on top", !g_sub.vol_in && frame_matches_layers(1, 0, 1));
}

static void test_stock_bmw_fade_preserves_and_restores_trip_box(void)
{
    reset_scene(1280, 480);
    g_vol.pill = 0;
    const int vx = vol_x(), vy = vol_y();
    /* Overlap stock popup's rounded top-left corner and interior. */
    place_box(vx - 2, vy - 2, 32, 32);

    vol_draw(55, 100, 0, 1);
    vol_put_rect(vx, vy, VOL_W, VOL_H, g_vol_px, 15);
    g_vol.until = 5000;
    g_vol.fade = 0;
    check("stock corner pixel is transparent", g_vol_px[0] == 0);
    check("stock transparent corner preserves trip box",
          g_sub.frame[(size_t)vy * g_sub.fw + vx] == box_pattern(vy - g_sub.y, vx - g_sub.x));

    /* Step through stock fade-out: transparent corners and faded-out pixels must never erase the box. */
    for (int dt = 50; dt < VOL_FADE_MS; dt += 50) {
        vol_policy(5000 + dt);
        check("stock fade step preserves trip box at rounded corner",
              g_sub.frame[(size_t)vy * g_sub.fw + vx] == box_pattern(vy - g_sub.y, vx - g_sub.x));
    }
    vol_policy(5000 + VOL_FADE_MS);
    check("stock popup dismissed cleanly", !g_sub.vol_in);
    check("trip box restored pixel-exact after stock fade", frame_matches_layers(1, 0, 0));
}

static void test_upstream_palettes_preserved(void)
{
    reset_scene(1280, 480);
    uint8_t stock_pal[48], pill_pal[48], expect_pill[3], expect_stock[3];
    g_vol.pill = 0;
    sub_palette_make(stock_pal);
    g_vol.pill = 1;
    sub_palette_make(pill_pal);
    sub_ycrcb(g_vol_rgb[0][0], g_vol_rgb[0][1], g_vol_rgb[0][2], expect_stock);
    sub_ycrcb(g_vol_pill_rgb[0][0], g_vol_pill_rgb[0][1], g_vol_pill_rgb[0][2], expect_pill);
    check("stock palette uses upstream g_vol_rgb", memcmp(stock_pal + 3 * VOL_DARK, expect_stock, 3) == 0);
    check("pill palette uses upstream g_vol_pill_rgb", memcmp(pill_pal + 3 * VOL_DARK, expect_pill, 3) == 0);
}

/* ---- golden scenarios: the stock popup, the compact pill in a CarPlay session, Off (VOLUME_GOLDEN_PRINT) ----
 * Only what both the decoder before Android Auto's look and this one have: the volume lines through VOL_FILE,
 * vol_policy, layout_poll, sub_palette_make, notice_under_again. Each scenario's hash covers the whole frame and the
 * popup's state after every step, then the log lines it said. */
static uint32_t fnv(uint32_t h, const void* p, size_t n)
{
    const unsigned char* b = (const unsigned char*)p;
    for (size_t i = 0; i < n; ++i)
        h = (h ^ b[i]) * 16777619u;
    return h;
}

static uint32_t g_hash;
static void step_hash(void)
{
    const int st[10] = {g_sub.vol_in, g_vol.drawn_x, g_vol.drawn_y, g_vol.drawn_w, g_vol.drawn_h, g_vol.last_alpha,
                        g_vol.fade, g_vol.disp_fill, g_sub.box_in, g_sub.fps_in};
    g_hash = fnv(g_hash, g_sub.frame, (size_t)g_sub.fw * g_sub.fh);
    g_hash = fnv(g_hash, st, sizeof(st));
}

/* a volume line at now, then the policy at now (and every 20 ms until next, the steps hashed) */
static long long vol_line(long long now, long long next, const char* line)
{
    put_file(VOL_FILE, line);
    for (; now < next; now += 20) {
        vol_policy(now);
        step_hash();
    }
    return now;
}

/* scene: the frame, a box and the frame rate box under the popup's places, the files of a CarPlay session (android 0)
 * or of an Android Auto session with its navigation bar (android 1: BMW and Off must not care about the phone) */
static void golden_scene(int fw, int pill, int off, int android)
{
    reset_scene(fw, 480);
    g_carplay = !android;
    g_notice_colour = 0;
    g_vol.pill = pill;
    g_vol.off = off;
    g_vol.read_at = 0;
    put_file(STATE_FILE, android ? "state=running\nkind=android\n" : "state=running\nkind=carplay\n");
    put_file("/fs/ram3/nbt-aa-drive-side", 0);
    put_file(RT_DIR "/decoder.cpbar", 0);
    put_file(RT_DIR "/decoder.aabar", 0);
    put_file(VOL_FILE, 0);
    if (android)
        layout_poll();   /* Android Auto's bar before anything is placed */
    place_box(fw / 2 + 120, 20, 40, 260);   /* under the stock popup's and both top pills' right part */
    place_fps();
    g_hash = 2166136261u;
}

/* the popup's whole life with level, mute and call steps, a step while it leaves, the driving side changed */
static uint32_t golden_life(int fw, int pill, int off, int android)
{
    golden_scene(fw, pill, off, android);
    log_begin();
    long long t = 10000;
    t = vol_line(t, t + 300, "1 12 40 0 1\n");
    t = vol_line(t, t + 300, "2 13 40 0 1\n");
    t = vol_line(t, t + 300, "3 40 40 0 1\n");
    t = vol_line(t, t + 300, "4 0 40 0 1\n");
    t = vol_line(t, t + 300, "5 20 40 1 1\n");
    t = vol_line(t, t + 300, "6 22 40 0 2\n");
    t = vol_line(t, t + 300, "7 22 40 0 3\n");
    t = vol_line(t, t + 2300, "7 22 40 0 3\n");   /* nothing new: it leaves (the pill), fades (the stock popup) */
    t = vol_line(t, t + 400, "8 30 40 0 1\n");    /* back while it leaves or is gone */
    put_file("/fs/ram3/nbt-aa-drive-side", "right\n");
    layout_poll();   /* the popup at its place for a right-hand drive */
    step_hash();
    t = vol_line(t, t + 3600, "9 31 40 0 1\n");
    g_hash = fnv(g_hash, log_end(), strlen(g_log));
    return g_hash;
}

/* the palettes of the stock popup and the compact pill, with the notice's colours */
static uint32_t golden_palettes(void)
{
    uint32_t h = 2166136261u;
    uint8_t pal[48];
    g_carplay = 1;
    for (int pill = 0; pill < 2; ++pill)
        for (int colour = 0; colour < 3; ++colour) {
            g_vol.pill = pill;
            g_notice_colour = colour;
            sub_palette_make(pal);
            h = fnv(h, pal, sizeof(pal));
        }
    g_notice_colour = 0;
    return h;
}

/* the notice cleared over a fading popup: what notice_under_again puts back */
static uint32_t golden_notice_under(int pill, int android)
{
    golden_scene(1280, pill, 0, android);
    log_begin();
    long long t = vol_line(20000, 20300, "1 25 40 0 1\n");
    t = vol_line(t, t + (pill ? PILL_SHOW_MS + 60 : VOL_SHOW_MS - 150), "1 25 40 0 1\n");   /* fading */
    sub_put(0, 0, g_sub.fw, g_sub.fh, 0);
    notice_under_again();
    step_hash();
    g_hash = fnv(g_hash, log_end(), strlen(g_log));
    return g_hash;
}

static const struct {
    const char* name;
    uint32_t hash;
} g_golden[] = {
    /* from the decoder before Android Auto's look (built with -DVOLUME_GOLDEN_PRINT) */
    {"stock life 1280", 0x6b7c1c7du},
    {"stock life 800", 0x17a09fc0u},
    {"pill life 1280", 0xc6049064u},
    {"pill life 800", 0x77626b4bu},
    {"off life 1280", 0x92a513e0u},
    {"palettes", 0xd1d22cb3u},
    {"stock notice under", 0xb428ec07u},
    {"pill notice under", 0xac5c22e6u},
    {"stock life 1280 android", 0x494ec5f1u},
    {"stock life 800 android", 0x1d2cea41u},
    {"stock notice under android", 0x2777ce3du},
    {"off life 1280 android", 0xc2a3b16bu},
    /* not here: Off with decoder.volpill too (the menu writes one of the two) in an Android Auto session; nothing is
     * drawn, as before, but the overlays line names the place of the look that would be drawn, Android Auto's
     * narrower one ("volume at 413,14" with the bar on the right, was the pill's 397,14) */
};

static void test_golden(void)
{
    uint32_t got[12];
    got[0] = golden_life(1280, 0, 0, 0);
    got[1] = golden_life(800, 0, 0, 0);
    got[2] = golden_life(1280, 1, 0, 0);
    got[3] = golden_life(800, 1, 0, 0);
    got[4] = golden_life(1280, 1, 1, 0);
    got[5] = golden_palettes();
    got[6] = golden_notice_under(0, 0);
    got[7] = golden_notice_under(1, 0);
    got[8] = golden_life(1280, 0, 0, 1);
    got[9] = golden_life(800, 0, 0, 1);
    got[10] = golden_notice_under(0, 1);
    got[11] = golden_life(1280, 0, 1, 1);
    golden_scene(1280, 0, 0, 0);   /* a CarPlay session again for the tests after this one */
    for (int i = 0; i < 12; ++i) {
#ifdef VOLUME_GOLDEN_PRINT
        printf("    {\"%s\", 0x%08xu},\n", g_golden[i].name, got[i]);
#else
        char what[96];
        snprintf(what, sizeof(what), "as before Android Auto's look: %s", g_golden[i].name);
        check(what, got[i] == g_golden[i].hash);
#endif
    }
}

#ifndef VOLUME_GOLDEN_PRINT
/* ---- Android Auto's look ("Show volume changes": Compact, in an Android Auto session) ---- */

/* the scene of an Android Auto session with the setting on Compact */
static void aa_scene(int fw, int right)
{
    reset_scene(fw, 480);
    g_carplay = 0;
    g_notice_colour = 0;
    g_vol.pill = 1;
    g_lay.bar = AA_NAVBAR_W;
    g_lay.right = right;
    g_vol.read_at = 0;
    put_file(STATE_FILE, "state=running\nkind=android\n");
    put_file("/fs/ram3/nbt-aa-drive-side", right ? "right\n" : 0);
    put_file(RT_DIR "/decoder.cpbar", 0);
    put_file(RT_DIR "/decoder.aabar", 0);
    put_file(VOL_FILE, 0);
    put_file(NBT_DAY_NIGHT_SCHEME, 0);   /* no day or night known: the dark colours */
    put_file(NBT_DAY_NIGHT_HEADLIGHTS, 0);
    g_vol_day = g_vol_light = 0;
}

/* policy steps every 20 ms from now to until (the volume file read at the first) */
static long long run_to(long long now, long long until)
{
    g_vol.read_at = 0;
    for (; now < until; now += 20)
        vol_policy(now);
    vol_policy(until);
    return until;
}

/* how many pixels of the frame's rectangle differ from the look drawn by itself at hx */
static int aa_frame_diff(const struct vaa_geom* g, int hx, int muted, int type)
{
    static uint8_t ref[VAA_W * VAA_H];
    vaa_base(g, muted, type, ref);
    vaa_bar_at(g, hx, ref);
    int bad = 0;
    for (int row = 0; row < g->h; ++row)
        for (int col = 0; col < g->w; ++col) {
            const uint8_t p = ref[row * g->w + col];
            const uint8_t f = g_sub.frame[(size_t)(g->y + row) * g_sub.fw + g->x + col];
            bad += p ? f != p : 0;
        }
    return bad;
}

static int count_index(const uint8_t* px, int n, int index)
{
    int c = 0;
    for (int i = 0; i < n; ++i)
        c += px[i] && (px[i] & 15) == index;
    return c;
}

static void test_aa_look_decision(void)
{
    check("look: BMW stays the stock popup, any phone",
          vol_look_for(0, 0) == VOL_LOOK_STOCK && vol_look_for(0, 1) == VOL_LOOK_STOCK);
    check("look: Compact in CarPlay is the compact pill", vol_look_for(1, 1) == VOL_LOOK_PILL);
    check("look: Compact in Android Auto is Android Auto's look", vol_look_for(1, 0) == VOL_LOOK_AA);
    check("Android Auto's look fits the popup's buffers",
          VAA_W * VAA_H <= (int)sizeof(g_vol_px) && VAA_W * VAA_H <= (int)sizeof(g_vol_base) &&
              VAA_W * VAA_H <= (int)sizeof(g_vol_faded));
    check("Android Auto's look holds at the pill's height", (int)VAA_TOP == (int)PILL_Y_TARGET);
}

/* the kind from the state file: none known = CarPlay (the pill), android = Android Auto's look, the log says so */
static void test_aa_kind_from_state(void)
{
    reset_scene(1280, 480);
    g_carplay = 1;   /* as at the start: no phone known */
    g_vol.pill = 1;
    put_file(RT_DIR "/decoder.cpbar", 0);
    put_file(RT_DIR "/decoder.aabar", 0);
    put_file("/fs/ram3/nbt-aa-drive-side", 0);
    put_file(STATE_FILE, "state=idle\nkind=none\n");
    log_begin();
    layout_poll();
    const char* log = log_end();
    check("kind unknown: the compact pill, nothing said", vol_look() == VOL_LOOK_PILL && !strstr(log, "volume popup"));
    put_file(STATE_FILE, "state=running\nkind=android\n");
    log_begin();
    layout_poll();
    log = log_end();
    check("kind android: Android Auto's look, said once",
          vol_look() == VOL_LOOK_AA && strstr(log, "volume popup style: Android Auto's look\n") &&
              strstr(log, "overlays: Android Auto's navigation bar"));
    put_file(STATE_FILE, "state=idle\nkind=none\n");
    log_begin();
    layout_poll();
    log = log_end();
    check("kind none after Android Auto: the last phone's look stays", vol_look() == VOL_LOOK_AA && !log[0]);
    put_file(STATE_FILE, "state=running\nkind=carplay\n");
    log_begin();
    layout_poll();
    log = log_end();
    check("kind carplay: the compact pill again", vol_look() == VOL_LOOK_PILL && strstr(log, "volume popup style: top pill\n"));
    g_vol.pill = 0;
    put_file(STATE_FILE, "state=running\nkind=android\n");
    log_begin();
    layout_poll();
    log = log_end();
    check("BMW in Android Auto: the stock popup, no style line", vol_look() == VOL_LOOK_STOCK && !strstr(log, "volume popup"));
    /* the setting changed (settings_poll's part): the same lines as before for the stock popup and the pill */
    g_carplay = 1;
    log_begin();
    vol_look_changed();
    g_vol.pill = 1;
    vol_look_changed();
    g_carplay = 0;
    vol_look_changed();
    log = log_end();
    check("the setting's lines", !strcmp(log, "volume popup style: stock\nvolume popup style: top pill\n"
                                              "volume popup style: Android Auto's look\n"));
    g_carplay = 1;
}

/* drawn at its place beside the bar, the pixels as nbt_volume_aa.h draws them, through the pill's life */
static void test_aa_drawn_where_expected(void)
{
    for (int right = 0; right < 2; ++right) {
        aa_scene(1280, right);
        struct vaa_geom g;
        vaa_place(&g);   /* centred beside the bar, VAA_SHIFT toward it */
        const int x = right ? (1280 - AA_NAVBAR_W - VAA_W) / 2 + VAA_SHIFT
                            : AA_NAVBAR_W + (1280 - AA_NAVBAR_W - VAA_W) / 2 - VAA_SHIFT;
        log_begin();
        put_file(VOL_FILE, "1 14 40 0 1\n");
        vol_policy(1000);
        const char* log = log_end();
        check("Android Auto's look: the volume line said as before", !strcmp(log, "volume: 14 of 40\n"));
        check("Android Auto's look slides in from above", g_sub.vol_in && g_vol.fade == 1 && g_vol.drawn_y == PILL_Y_START &&
                                                             g_vol.drawn_w == VAA_W && g_vol.drawn_h == VAA_H);
        run_to(1000, 1000 + PILL_IN_MS);
        check(right ? "Android Auto's look held at the top, right-hand drive" : "Android Auto's look held at the top",
              g_vol.fade == 2 && g_vol.drawn_x == x && g.x == x && g_vol.drawn_y == VAA_TOP && g_vol.last_alpha == 15);
        check("Android Auto's look: its pixels as nbt_volume_aa.h draws them",
              aa_frame_diff(&g, vaa_handle(&g, 14, 40), 0, 1) == 0);
        check("Android Auto's look: clear of the frame rate box", fps_x() + FPS_W <= g.x || g.x + g.w <= fps_x() ||
                                                                       fps_y() + FPS_H <= VAA_TOP);
        /* a step up: the handle eases to its new column */
        put_file(VOL_FILE, "2 30 40 0 1\n");
        run_to(1300, 1700);
        check("Android Auto's look: the handle eased to the new level",
              g_vol.disp_fill >> 4 == vaa_handle(&g, 30, 40) && aa_frame_diff(&g, vaa_handle(&g, 30, 40), 0, 1) == 0);
        run_to(1700, 1700 + PILL_SHOW_MS + PILL_OUT_MS + 40);
        check("Android Auto's look gone after the hold and the slide out", !g_sub.vol_in && g_vol.fade == 0 &&
                                                                              frame_matches_layers(0, 0, 0));
    }
}

/* the wider look over the trip box and the frame rate box: everything under it whole again when it leaves */
static void test_aa_restores_box_and_fps(void)
{
    aa_scene(1280, 0);
    struct vaa_geom g;
    vaa_place(&g);
    /* a box under its left end (taller than the pill: rows it does not cover too) */
    place_box(g.x + 2, VAA_TOP + 20, 40, 60);
    put_file(VOL_FILE, "1 20 40 0 1\n");
    run_to(1000, 1000 + PILL_IN_MS);
    const int bx = g.x + 6, by = VAA_TOP + VAA_H / 2;
    check("Android Auto's look covers the box", g_sub.frame[(size_t)by * 1280 + bx] != box_pattern(by - g_sub.y, bx - g_sub.x) &&
                                                  g_sub.frame[(size_t)by * 1280 + bx] != 0);
    const long long leave = 1000 + PILL_IN_MS + PILL_SHOW_MS;
    run_to(1000 + PILL_IN_MS, leave + 140);
    const int row = VAA_TOP + VAA_H - 1;
    check("Android Auto's look sliding out: the box's uncovered rows back at once",
          g_vol.fade == 3 && g_sub.frame[(size_t)row * 1280 + bx] == box_pattern(row - g_sub.y, bx - g_sub.x));
    run_to(leave + 140, leave + PILL_OUT_MS + 20);
    check("Android Auto's look gone: the box pixel-exact", !g_sub.vol_in && frame_matches_layers(1, 0, 0));

    /* split screen, 800 wide: it meets the frame rate box */
    aa_scene(800, 0);
    vaa_place(&g);
    place_fps();
    check("800 wide: Android Auto's look and the frame rate box overlap", fps_x() + FPS_W > g.x && g.w == VAA_W);
    put_file(VOL_FILE, "1 33 40 0 1\n");
    run_to(1000, 1000 + PILL_IN_MS + 60);
    check("800 wide: Android Auto's look over the frame rate box", g_sub.vol_in && !fps_intact());
    vol_clear();
    check("800 wide: vol_clear puts the frame rate box back", !g_sub.vol_in && frame_matches_layers(0, 1, 0));
    put_file(VOL_FILE, "2 34 40 0 1\n");
    run_to(2000, 2000 + PILL_IN_MS + PILL_SHOW_MS + PILL_OUT_MS + 40);
    check("800 wide: gone after its life, the frame rate box whole", !g_sub.vol_in && frame_matches_layers(0, 1, 0));
}

/* a step while it leaves brings it back down (the pill's reversal), then it holds again */
static void test_aa_reversal(void)
{
    aa_scene(1280, 0);
    put_file(VOL_FILE, "1 10 40 0 1\n");
    const long long leave = 1000 + PILL_IN_MS + PILL_SHOW_MS;
    run_to(1000, leave + 120);
    check("Android Auto's look leaving", g_vol.fade == 3 && g_vol.drawn_y < VAA_TOP && g_sub.vol_in);
    put_file(VOL_FILE, "2 11 40 0 1\n");
    g_vol.read_at = 0;
    vol_policy(leave + 140);
    check("a step while it leaves: it comes back (sliding in from where it was)",
          g_vol.fade == 1 && g_sub.vol_in && g_vol.last_alpha > 0 && g_vol.until > leave);
    run_to(leave + 140, leave + 140 + PILL_IN_MS);
    check("and holds again at the top", g_vol.fade == 2 && g_vol.drawn_y == VAA_TOP && g_vol.last_alpha == 15);
}

/* mute and the call: the icon changes, muted the handle at the start (nothing filled) */
static void test_aa_mute_and_call(void)
{
    aa_scene(1280, 0);
    struct vaa_geom g;
    vaa_place(&g);
    const int n = g.w * g.h;
    static uint8_t plain[VAA_W * VAA_H], muted[VAA_W * VAA_H], call[VAA_W * VAA_H], call_muted[VAA_W * VAA_H];
    vaa_draw(vaa_handle(&g, 20, 40), 0, 1);
    memcpy(plain, g_vol_px, (size_t)n);
    put_file(VOL_FILE, "1 20 40 1 1\n");
    run_to(1000, 1000 + PILL_IN_MS);
    memcpy(muted, g_vol_px, (size_t)n);
    check("muted: the handle at the start", g_vol.disp_fill == 0 && aa_frame_diff(&g, 0, 1, 1) == 0);
    check("muted: nothing filled, only the stop dot light blue", count_index(muted, n, VAA_ACTIVE) > 0 &&
                                                                    count_index(muted, n, VAA_ACTIVE) < 20 &&
                                                                    count_index(plain, n, VAA_ACTIVE) > 500);
    put_file(VOL_FILE, "2 20 40 0 2\n");
    run_to(1300, 1700);
    memcpy(call, g_vol_px, (size_t)n);
    check("the call: the handle at its level, a handset", aa_frame_diff(&g, vaa_handle(&g, 20, 40), 0, 2) == 0);
    put_file(VOL_FILE, "3 20 40 1 2\n");
    run_to(1700, 2100);
    memcpy(call_muted, g_vol_px, (size_t)n);
    int icon_differs[4] = {0, 0, 0, 0};
    const uint8_t* const v[4] = {plain, muted, call, call_muted};
    for (int k = 1; k < 4; ++k)
        for (int row = g.icon_y; row < g.icon_y + VAA_ICON; ++row)
            for (int col = g.icon_x; col < g.icon_x + VAA_ICON; ++col)
                icon_differs[k] += v[k][row * g.w + col] != v[k - 1][row * g.w + col];
    check("the four icons differ (speaker, crossed out, handset, crossed out)",
          icon_differs[1] > 10 && icon_differs[2] > 10 && icon_differs[3] > 10);
}

/* a palette entry as the screen shows it: (Y, Cr, Cb) to R, G, B (BT.601 video range), red and blue swapped */
static void screen_rgb(const uint8_t* e, int out[3])
{
    const double ly = 1.164 * (e[0] - 16);
    const double r = ly + 1.596 * (e[1] - 128), g = ly - 0.391 * (e[2] - 128) - 0.813 * (e[1] - 128),
                 b = ly + 2.018 * (e[2] - 128);
    out[0] = (int)b;
    out[1] = (int)g;
    out[2] = (int)r;
}

static int near_rgb(const int a[3], const unsigned char* b, int tol)
{
    return abs(a[0] - b[0]) <= tol && abs(a[1] - b[1]) <= tol && abs(a[2] - b[2]) <= tol;
}

/* its own two colours reach the screen as meant; every other entry as with the compact pill */
static void test_aa_palette(void)
{
    uint8_t pill[48], aa[48];
    for (int colour = 0; colour < 3; ++colour) {
        g_notice_colour = colour;
        g_vol.pill = 1;
        g_carplay = 1;
        sub_palette_make(pill);
        g_carplay = 0;
        sub_palette_make(aa);
        int same = 1;
        for (int k = 0; k < 16; ++k)
            if (k != VAA_ACTIVE && k != VAA_TRACK)
                same &= !memcmp(pill + 3 * k, aa + 3 * k, 3);
        check("Android Auto's palette: every other entry the compact pill's (frame rate box, notice text)", same);
    }
    g_notice_colour = 0;
    int rgb[3];
    screen_rgb(aa + 3 * VAA_ACTIVE, rgb);
    check("Android Auto's light blue reaches the screen as meant (red and blue swapped on input)",
          near_rgb(rgb, vaa_colour(VAA_ACTIVE, 0), 4));
    screen_rgb(aa + 3 * VAA_TRACK, rgb);
    check("Android Auto's blue-grey reaches the screen as meant", near_rgb(rgb, vaa_colour(VAA_TRACK, 0), 4));
    check("its entries are not the frame rate box's text colours",
          VAA_ACTIVE != VOL_LIGHT && VAA_ACTIVE != VOL_EDGE && VAA_ACTIVE != VOL_PALE && VAA_TRACK != VOL_LIGHT &&
              VAA_TRACK != VOL_EDGE && VAA_TRACK != VOL_PALE);
    /* vaa_edge's brightnesses: the screen's (luma of the colours it shows) */
    static const int idx[5] = {VAA_PANEL, VAA_GREY, VAA_ACTIVE, VAA_TRACK, VAA_WHITE};
    int bright_ok = 1;
    for (int k = 0; k < 5; ++k) {
        screen_rgb(aa + 3 * idx[k], rgb);
        const int luma = (299 * rgb[0] + 587 * rgb[1] + 114 * rgb[2]) / 1000;
        bright_ok &= abs(luma - vaa_bright(idx[k], 0)) <= 4;
    }
    check("vaa_bright: the screen's brightness of each entry", bright_ok);
    g_carplay = 1;
}

/* ---- Android Auto's look in the car's day: its light colours ---- */

/* the car's subpicture as far as the palette goes: slot NV_SUB_PALETTE of a fake object keeps what it was sent */
static uint8_t g_sent[48];
static int g_sends;
static int fake_sub_palette(void* nv, void* stream, const uint8_t* palette)
{
    (void)nv;
    (void)stream;
    memcpy(g_sent, palette, sizeof(g_sent));
    ++g_sends;
    return 0;
}
static void* g_fake_vtable[32];
static void* g_fake_nv = g_fake_vtable;
static int g_fake_stream;

static void fake_car(int on)
{
    g_fake_vtable[NV_SUB_PALETTE] = (void*)fake_sub_palette;
    g_car.nv = on ? (void*)&g_fake_nv : 0;
    g_car.stream = on ? (void*)&g_fake_stream : 0;
    g_sends = 0;
}

/* as panel_policy does it: the popup's round, then the palette follows */
static long long run_synced(long long now, long long until)
{
    g_vol.read_at = 0;
    for (; now < until; now += 20) {
        vol_policy(now);
        vol_light_sync();
    }
    vol_policy(until);
    vol_light_sync();
    return until;
}

/* the entries the light look takes, as the screen shows them, and every other one as with the look hidden */
static int light_palette_ok(const uint8_t* sent, const uint8_t* hidden)
{
    static const int own[4] = {VAA_PANEL, VAA_TRACK, VAA_ACTIVE, VAA_WHITE};
    int ok = 1;
    for (int k = 0; k < 16; ++k) {
        int taken = 0;
        for (int j = 0; j < 4; ++j)
            taken |= k == own[j];
        if (!taken)
            ok &= !memcmp(sent + 3 * k, hidden + 3 * k, 3);
    }
    for (int j = 0; j < 4; ++j) {
        int rgb[3];
        screen_rgb(sent + 3 * own[j], rgb);
        ok &= near_rgb(rgb, vaa_colour(own[j], 1), 4);
        for (int c = 0; c < 3; ++c)
            ok &= rgb[c] >= 0 && rgb[c] <= 255;   /* the unit does not clamp: no channel past the ends */
    }
    return ok;
}

/* one appearance from now: its colours' state while it holds, then gone; light: the light colours expected */
static long long aa_appearance(long long now, int seq, int light, const uint8_t* hidden, const char* what)
{
    char line[40], name[160];
    snprintf(line, sizeof(line), "%d 22 40 0 1\n", seq);
    put_file(VOL_FILE, line);
    now = run_synced(now, now + PILL_IN_MS);
    struct vaa_geom g;
    vaa_place(&g);
    snprintf(name, sizeof(name), "%s: %s while it holds", what, light ? "light colours" : "dark colours");
    check(name, g_sub.vol_in && g_vol_day == light && g_vol_light == light && g.light == light &&
                    aa_frame_diff(&g, vaa_handle(&g, 22, 40), 0, 1) == 0 &&
                    (light ? light_palette_ok(g_sent, hidden) : !g_sends || !memcmp(g_sent, hidden, 48)));
    now = run_synced(now, now + PILL_SHOW_MS + PILL_OUT_MS + 40);
    snprintf(name, sizeof(name), "%s: gone, the palette the dark look's again", what);
    check(name, !g_sub.vol_in && !g_vol_light && (!g_sends || !memcmp(g_sent, hidden, 48)));
    return now;
}

static void test_aa_light(void)
{
    aa_scene(1280, 0);
    place_fps();
    fake_car(1);
    uint8_t hidden[48];
    sub_palette_make(hidden);   /* the dark look's palette: the one with the look out of the picture */
    put_file(NBT_DAY_NIGHT_SCHEME, "day\n");
    long long now = aa_appearance(1000, 1, 1, hidden, "Color scheme day");
    check("day: the palette sent as it came in and as it went, no more", g_sends == 2);
    check("day: the frame rate box whole after it", frame_matches_layers(0, 1, 0));
    /* day -> night -> day: the colours of each appearance from the car as it comes in */
    put_file(NBT_DAY_NIGHT_SCHEME, "night\n");
    g_sends = 0;
    now = aa_appearance(now + 500, 2, 0, hidden, "Color scheme night");
    check("night: nothing sent", g_sends == 0);
    put_file(NBT_DAY_NIGHT_SCHEME, "day\n");
    now = aa_appearance(now + 500, 3, 1, hidden, "day again");
    check("day again: sent twice", g_sends == 2);
    /* Automatic: the headlights decide; unknown is the dark look */
    put_file(NBT_DAY_NIGHT_SCHEME, 0);
    put_file(NBT_DAY_NIGHT_HEADLIGHTS, "{\"headlights\":0}");
    now = aa_appearance(now + 500, 4, 1, hidden, "Automatic, headlights off");
    put_file(NBT_DAY_NIGHT_HEADLIGHTS, "{\"headlights\":1}");
    now = aa_appearance(now + 500, 5, 0, hidden, "Automatic, headlights on");
    /* the ignition off at night: the lights go, what the phone is told (nbt-aa-night) stays at night */
    put_file("/fs/ram3/nbt-aa-headlights", "{\"headlights\":0}");
    put_file("/fs/ram3/nbt-aa-night", "{\"headlights\":1}");
    now = aa_appearance(now + 500, 14, 0, hidden, "the ignition took the lights at night");
    put_file("/fs/ram3/nbt-aa-headlights", 0);
    put_file(NBT_DAY_NIGHT_HEADLIGHTS, 0);
    now = aa_appearance(now + 500, 6, 0, hidden, "no file: unknown");
    put_file(NBT_DAY_NIGHT_SCHEME, "auto\n");
    put_file(NBT_DAY_NIGHT_HEADLIGHTS, "{\"headlights\":x}");
    now = aa_appearance(now + 500, 7, 0, hidden, "no answer: unknown");
    put_file(NBT_DAY_NIGHT_HEADLIGHTS, 0);
    put_file(NBT_DAY_NIGHT_SCHEME, "");
    now = aa_appearance(now + 500, 8, 0, hidden, "an empty scheme, no headlights: unknown");

    /* read as it comes in, not while it is up: night meanwhile, it stays light; a step while it leaves keeps them */
    put_file(NBT_DAY_NIGHT_SCHEME, "day\n");
    put_file(VOL_FILE, "9 10 40 0 1\n");
    now = run_synced(now + 500, now + 500 + PILL_IN_MS);
    put_file(NBT_DAY_NIGHT_SCHEME, "night\n");
    put_file(VOL_FILE, "10 12 40 0 1\n");
    now = run_synced(now, now + 400);
    check("night while it is up: still light", g_sub.vol_in && g_vol_light && light_palette_ok(g_sent, hidden));
    now = run_synced(now, now + PILL_SHOW_MS - 300);   /* 100 ms into the slide out */
    check("leaving", g_vol.fade == 3 && g_sub.vol_in);
    put_file(VOL_FILE, "11 14 40 0 1\n");
    now = run_synced(now, now + 40);
    check("a step while it leaves: back, still light", g_vol.fade != 3 && g_sub.vol_in && g_vol_light);

    /* the phone becomes CarPlay while it is up in day: out, the palette the compact pill's at once and after */
    put_file(STATE_FILE, "state=running\nkind=carplay\n");
    g_sends = 0;
    layout_poll();
    vol_light_sync();
    uint8_t pill[48];
    sub_palette_make(pill);
    check("CarPlay now: out, the pill's palette sent once, no light colour in it",
          !g_sub.vol_in && !g_vol_light && g_sends == 1 && !memcmp(g_sent, pill, 48));
    put_file(VOL_FILE, "12 16 40 0 1\n");
    now = run_synced(now, now + PILL_IN_MS);
    check("CarPlay in day: the compact pill, nothing light, nothing sent",
          g_sub.vol_in && g_vol.drawn_w == PILL_W && !g_vol_day && !g_vol_light && g_sends == 1);
    now = run_synced(now, now + PILL_SHOW_MS + PILL_OUT_MS + 40);

    /* gone another way while light (Off: vol_clear): the next round gives the entries back */
    put_file(STATE_FILE, "state=running\nkind=android\n");
    layout_poll();
    put_file(NBT_DAY_NIGHT_SCHEME, "day\n");
    put_file(VOL_FILE, "13 18 40 0 1\n");
    now = run_synced(now + 500, now + 500 + PILL_IN_MS);
    check("light again", g_vol_light && light_palette_ok(g_sent, hidden));
    vol_clear();
    vol_light_sync();
    check("cleared: the dark look's palette back", !g_vol_light && !memcmp(g_sent, hidden, 48));
    fake_car(0);
    g_vol_day = g_vol_light = 0;
    g_carplay = 1;
}

/* the light colours themselves: luma for vaa_edge, edges inside the light look */
static void test_aa_light_colours(void)
{
    g_carplay = 0;
    g_vol.pill = 1;
    g_vol_light = 1;
    uint8_t pal[48];
    sub_palette_make(pal);
    g_vol_light = 0;
    static const int idx[5] = {VAA_PANEL, VAA_GREY, VAA_ACTIVE, VAA_TRACK, VAA_WHITE};
    int bright_ok = 1;
    for (int k = 0; k < 5; ++k) {
        int rgb[3];
        screen_rgb(pal + 3 * idx[k], rgb);
        const int luma = (299 * rgb[0] + 587 * rgb[1] + 114 * rgb[2]) / 1000;
        bright_ok &= abs(luma - vaa_bright(idx[k], 1)) <= 4;
    }
    check("vaa_bright, light: the screen's brightness of each entry", bright_ok);
    check("light: the grey between the panel and the icon (the icon's soft edge)",
          vaa_bright(VAA_WHITE, 1) < vaa_bright(VAA_GREY, 1) && vaa_bright(VAA_GREY, 1) < vaa_bright(VAA_PANEL, 1));
    struct vaa_geom g;
    vaa_layout(1280, 480, 110, 1280, &g);
    g.light = 1;
    static uint8_t a[VAA_W * VAA_H], b[VAA_W * VAA_H];
    vaa_base(&g, 0, 1, a);
    vaa_bar_at(&g, vaa_travel(&g) / 2, a);
    g.light = 0;
    vaa_base(&g, 0, 1, b);
    vaa_bar_at(&g, vaa_travel(&g) / 2, b);
    int same_alpha = 1;
    for (int i = 0; i < g.w * g.h; ++i)
        same_alpha &= (a[i] >> 4) == (b[i] >> 4);
    check("light: the same shape (opacities) as the dark look", same_alpha);
    const int n = g.w * g.h;
    check("light: panel, track, fill and icon all there", count_index(a, n, VAA_PANEL) > 10000 &&
                                                             count_index(a, n, VAA_TRACK) > 500 &&
                                                             count_index(a, n, VAA_ACTIVE) > 500 &&
                                                             count_index(a, n, VAA_WHITE) > 100);
    g_carplay = 1;
}

/* the phone changes while the popup is up: it goes (no stale picture of the other look), the boxes whole */
static void test_aa_kind_flip_while_up(void)
{
    /* the same bar width for both phones: layout_poll has nothing to move, the look still changes */
    aa_scene(1280, 0);
    put_file(RT_DIR "/decoder.cpbar", "110\n");
    struct vaa_geom g;
    vaa_place(&g);
    place_box(g.x + 2, VAA_TOP + 20, 30, 60);
    place_fps();
    put_file(VOL_FILE, "1 25 40 0 1\n");
    run_to(1000, 1000 + PILL_IN_MS);
    check("before: Android Auto's look up", g_sub.vol_in && g_vol.drawn_w == VAA_W);
    put_file(STATE_FILE, "state=running\nkind=carplay\n");
    log_begin();
    layout_poll();
    const char* log = log_end();
    check("CarPlay now: the popup out, box and frame rate box whole",
          !g_sub.vol_in && vol_look() == VOL_LOOK_PILL && frame_matches_layers(1, 1, 0) && g_lay.bar == 110);
    check("CarPlay now: said, the overlays not moved", strstr(log, "volume popup style: top pill\n") &&
                                                       !strstr(log, "overlays:"));
    put_file(VOL_FILE, "2 26 40 0 1\n");
    run_to(1300, 1300 + PILL_IN_MS);
    check("the next step: the compact pill at its place", g_sub.vol_in && g_vol.drawn_w == PILL_W &&
                                                              g_vol.drawn_h == PILL_H && g_vol.drawn_y == PILL_Y_TARGET);

    /* the bars differ (110 / 140): the look goes, then the overlays move */
    aa_scene(1280, 0);
    place_fps();
    put_file(VOL_FILE, "1 25 40 0 1\n");
    run_to(1000, 1000 + PILL_IN_MS);
    put_file(STATE_FILE, "state=running\nkind=carplay\n");
    log_begin();
    layout_poll();
    log = log_end();
    check("CarPlay with its wider bar: the popup out, the frame rate box at its new place",
          !g_sub.vol_in && g_lay.bar == CP_NAVBAR_W && frame_matches_layers(0, 1, 0));
    check("the style line before the overlays line", strstr(log, "volume popup style: top pill\n") &&
                                                     strstr(log, "overlays:") > strstr(log, "volume popup style"));
    /* and back to Android Auto while the pill holds */
    put_file(VOL_FILE, "2 26 40 0 1\n");
    run_to(1300, 1300 + PILL_IN_MS);
    put_file(STATE_FILE, "state=running\nkind=android\n");
    layout_poll();
    check("Android Auto again: the pill out, the frame rate box whole", !g_sub.vol_in && vol_look() == VOL_LOOK_AA &&
                                                                         frame_matches_layers(0, 1, 0));
    put_file(VOL_FILE, "3 27 40 0 1\n");
    run_to(1600, 1600 + PILL_IN_MS);
    vaa_place(&g);
    check("the next step: Android Auto's look", g_sub.vol_in && g_vol.drawn_w == VAA_W && g_vol.drawn_x == g.x &&
                                                    aa_frame_diff(&g, vaa_handle(&g, 27, 40), 0, 1) == 0);
    g_carplay = 1;
}

/* the driving side changes while it holds: drawn again at its new place */
static void test_aa_moves_with_the_bar(void)
{
    aa_scene(1280, 0);
    place_fps();
    put_file(VOL_FILE, "1 25 40 0 1\n");
    run_to(1000, 1000 + PILL_IN_MS);
    put_file("/fs/ram3/nbt-aa-drive-side", "right\n");
    layout_poll();
    struct vaa_geom g;
    vaa_place(&g);
    check("right-hand drive now: Android Auto's look at its new place", g_sub.vol_in && g_lay.right &&
                                                                         g_vol.drawn_x == g.x &&
                                                                         g.x == 413 + VAA_SHIFT &&
                                                                         aa_frame_diff(&g, vaa_handle(&g, 25, 40), 0, 1) == 0);
    run_to(1300, 1300 + PILL_SHOW_MS + PILL_OUT_MS + 40);
    check("and gone after its life, the frame rate box whole", !g_sub.vol_in && frame_matches_layers(0, 1, 0));
    g_carplay = 1;
}

/* centred VAA_SHIFT from the compact pill's centre (vol_x + vol_w / 2) toward the bar's side, and at its y, for the
 * same layout: both driving sides, both phones' bars, no bar, full width and split screen (the pill's vol_x has no
 * rule of its own for the frame rate box: neither has this look); where the columns are only as wide as the look, the
 * shift stops at the bar */
static void test_aa_same_place_as_pill(void)
{
    static const int widths[2] = {1280, 800}, bars[3] = {AA_NAVBAR_W, CP_NAVBAR_W, 0};
    const int fw = g_sub.fw, right = g_lay.right, bar = g_lay.bar, pill = g_vol.pill, carplay = g_carplay;
    int same = 0, cases = 0;
    g_vol.pill = 1;
    for (int w = 0; w < 2; ++w)
        for (int r = 0; r < 2; ++r)
            for (int b = 0; b < 3; ++b) {
                g_sub.fw = widths[w];
                g_lay.right = r;
                g_lay.bar = bars[b];
                g_carplay = 0;
                const int ax = vol_x(), ay = vol_y(), aw = vol_w(), look = vol_look();
                g_carplay = 1;
                same += look == VOL_LOOK_AA && vol_look() == VOL_LOOK_PILL &&
                        2 * ax + aw == 2 * vol_x() + vol_w() + 2 * (r ? VAA_SHIFT : -VAA_SHIFT) && ay == vol_y() &&
                        aw == VAA_W && vol_w() == PILL_W;
                ++cases;
            }
    check("Android Auto's look: the compact pill's centre, VAA_SHIFT toward the bar, and its y in all 12 layouts",
          same == cases && cases == 12 && VAA_SHIFT == 11);
    g_carplay = 0;
    g_sub.fw = AA_NAVBAR_W + VAA_W;   /* the columns beside the bar exactly as wide as the look */
    g_lay.bar = AA_NAVBAR_W;
    g_lay.right = 0;
    const int left_x = vol_x();
    g_lay.right = 1;
    check("Android Auto's look: no room to shift, it stays beside the bar", left_x == AA_NAVBAR_W && vol_x() == 0);
    g_sub.fw = 1280;
    g_lay.right = 0;
    const int wide_left = vol_x();
    g_lay.right = 1;
    check("Android Auto's look at 1280 beside Android Auto's bar: x 512..855 (bar left), 424..767 (bar right)",
          wide_left == 512 && vol_x() == 424 && vol_w() == 344);
    g_sub.fw = fw;
    g_lay.right = right;
    g_lay.bar = bar;
    g_vol.pill = pill;
    g_carplay = carplay;
}

/* nbt_volume_aa.h by itself */
static void test_aa_pure(void)
{
    struct vaa_geom g;
    check("layout: 344 wide, centred beside a 110 px bar on the left",
          vaa_layout(1280, 480, 110, 1280, &g) && VAA_W == 344 && g.x == 523 && g.y == VAA_TOP && g.w == VAA_W &&
              g.h == VAA_H && g.track_w == VAA_W - VAA_TRACK_X - VAA_TRACK_RIGHT &&
              g.track_y == (VAA_H - VAA_TRACK_H) / 2);
    check("layout: right-hand drive", vaa_layout(1280, 480, 0, 1170, &g) && g.x == 413);
    check("layout: the track and the handle's travel, the track's round end well inside the pill's",
          vaa_layout(1280, 480, 110, 1280, &g) && g.track_w == 264 && vaa_travel(&g) == 240 &&
              g.icon_x + VAA_ICON < g.track_x &&   /* the track's round end inside the pill's round end: */
              abs(g.w - VAA_H / 2 - (g.track_x + g.track_w - VAA_TRACK_H / 2)) + VAA_TRACK_H / 2 <= VAA_H / 2 - 8);
    check("layout: narrower where the room is", vaa_layout(1280, 480, 0, 330, &g) && g.x == 0 && g.w == 330 &&
                                                    g.track_w == 330 - VAA_TRACK_X - VAA_TRACK_RIGHT);
    check("layout: at its minimum", vaa_layout(400, 480, 50, 350, &g) && g.w == VAA_MIN_W && g.x == 50);
    check("layout: too narrow, nothing", !vaa_layout(1280, 480, 0, VAA_MIN_W - 1, &g) && g.w == 0 && g.x == 0);
    check("layout: too low, nothing", !vaa_layout(1280, VAA_TOP + VAA_H - 1, 0, 1280, &g) && g.w == 0);
    vaa_layout(1280, 480, 110, 1280, &g);
    const int travel = vaa_travel(&g);
    check("handle: 0 at 0, the end at the maximum, clamped",
          vaa_handle(&g, 0, 40) == 0 && vaa_handle(&g, 40, 40) == travel && vaa_handle(&g, 99, 40) == travel &&
              vaa_handle(&g, -3, 40) == 0 && vaa_handle(&g, 5, 0) == 0 && travel == g.track_w - VAA_END - VAA_GAP - VAA_HANDLE_W);
    check("handle: rounded", vaa_handle(&g, 1, 40) == (int)(travel / 40.0 + 0.5) &&
                                 vaa_handle(&g, 20, 40) == (int)(travel / 2.0 + 0.5));
    check("fill: none at 0, a gap before the handle", vaa_fill(&g, 0, 40) == 0 && vaa_fill_at(VAA_GAP) == 0 &&
                                                          vaa_fill(&g, 40, 40) == travel - VAA_GAP);
    static uint8_t a[VAA_W * VAA_H], b[VAA_W * VAA_H];
    const int n = g.w * g.h;
    vaa_base(&g, 0, 1, a);
    check("base: transparent corners, an opaque panel in the middle", a[0] == 0 && a[n - 1] == 0 &&
                                                                          a[(g.h / 2) * g.w + g.w / 2] == (VAA_SOLID | VAA_PANEL));
    int alphas[16] = {0}, other = 0;
    for (int i = 0; i < n; ++i)
        ++alphas[a[i] >> 4];
    for (int k = 1; k < 15; ++k)
        other += k != 6 && k != 10 ? alphas[k] : 0;
    check("base: the outer edge in the screen's opacities (a third, two thirds) only",
          !other && alphas[6] > 0 && alphas[10] > 0 && alphas[0] > 0);
    memcpy(b, a, (size_t)n);
    vaa_bar_at(&g, travel, a);
    vaa_bar_at(&g, travel + 50, b);
    check("track: a handle past its end drawn at the end", !memcmp(a, b, (size_t)n));
    const int dot_x = g.track_x + g.track_w - VAA_END / 2, dot_y = g.track_y + g.track_h / 2;
    check("track at the maximum: the empty end and its dot still there",
          (a[dot_y * g.w + dot_x] & 15) == VAA_ACTIVE && (a[dot_y * g.w + dot_x + 5] & 15) == VAA_TRACK);
    vaa_base(&g, 0, 1, b);
    vaa_bar_at(&g, 0, b);
    check("track at 0: nothing filled before the handle", (b[dot_y * g.w + g.track_x + 1] & 15) == VAA_WHITE ||
                                                              (b[dot_y * g.w + g.track_x + 1] & 15) == VAA_PANEL);
    check("track at 0: the empty part from the handle on", (b[dot_y * g.w + g.track_x + 40] & 15) == VAA_TRACK);
    /* the narrowest: all of it still inside its own width */
    vaa_layout(400, 480, 50, 350, &g);
    vaa_base(&g, 1, 2, a);
    vaa_bar_at(&g, vaa_travel(&g), a);
    check("at its minimum width: the handle stops before the track's end",
          vaa_travel(&g) > 0 && g.track_x + vaa_travel(&g) + VAA_HANDLE_W < g.track_x + g.track_w);
    check("at its minimum width: corners transparent", a[0] == 0 && a[g.w - 1] == 0 && a[g.w * g.h - 1] == 0);
}
#endif

int main(void)
{
    snprintf(g_root, sizeof(g_root), "/tmp/test_volume_XXXXXX");
    if (!mkdtemp(g_root)) {
        printf("no temporary folder\n");
        return 1;
    }
    test_golden();
#ifndef VOLUME_GOLDEN_PRINT
    test_pill_restores_trip_box();
    test_pill_restores_fps_in_split_screen();
    test_both_layers_and_mid_animation_clear();
    test_notice_stays_on_top_across_vol_clear();
    test_stock_bmw_fade_preserves_and_restores_trip_box();
    test_upstream_palettes_preserved();
    test_aa_look_decision();
    test_aa_kind_from_state();
    test_aa_drawn_where_expected();
    test_aa_restores_box_and_fps();
    test_aa_reversal();
    test_aa_mute_and_call();
    test_aa_palette();
    test_aa_light();
    test_aa_light_colours();
    test_aa_kind_flip_while_up();
    test_aa_moves_with_the_bar();
    test_aa_same_place_as_pill();
    test_aa_pure();
    printf("%d checks, %d failed\n", g_n, g_bad);
#endif
    root_remove();
    return g_bad != 0;
}
