/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu. GNU GPL version 3 with the additional permission in NOTICE.md (GPLv3 parts). */
/* nbt_volume_aa.h - the volume popup in Android Auto's look (Sound > "Show volume changes": Compact,
 * in an Android Auto session; nbt_decoder.c "the volume popup", vol_look): where it goes, its pixels and its
 * colours. Pure: no state of the decoder, so test_volume_host.c checks it and draws it into pictures.
 *
 * The look, after Material 3 Expressive's slider: a dark pill (fully rounded ends) VAA_W x VAA_H, VAA_TOP px from the
 * top of the picture, centred in the columns beside the phone's navigation bar (never under it); in it the speaker
 * (crossed out when muted; a handset for the call's volume, type 2) and a thick track with rounded outer ends: the
 * filled part, a gap, a thin upright handle a little taller than the track, a gap, the empty part with a small stop
 * dot at its far end. The handle stops VAA_END px before the track's end, so the empty part's end and its dot are
 * always there (also at the maximum). No name: Android Auto's own slider has none.
 *
 * Five colours out of palette entries 10..15 (the volume popup's, nbt_decoder.c VOL_DARK..VOL_PALE), flat, in two
 * sets (vaa_geom light). Dark: the panel, its grey and the white are the compact pill's (decoder.volpill) as they are;
 * the light blue of the filled part and the dot and the blue-grey of the empty part are this look's own (vaa_colour),
 * in two entries it takes while it is on. Light (Material's light scheme): a white panel, a pale blue empty part, a
 * blue filled part and dot, a near-black icon and handle in the panel's, the empty part's, the filled part's and the
 * white's entries; the grey stays the pill's (it lies between the panel and the icon). The pill's outer edge is soft
 * in the screen's opacities (a third, two thirds, opaque); edges inside it take the nearest of the two colours that
 * meet and, over the panel, the grey between them (vaa_edge; light: around the icon and the handle only), no dither.
 *
 * The includer defines before it: VAA_PANEL, VAA_GREY, VAA_ACTIVE, VAA_TRACK, VAA_WHITE (palette indexes).
 */
#pragma once

#include <stdint.h>
#include <string.h>

/* VAA_W: 32 px narrower than the compact pill (nbt_decoder.c PILL_W) and centred where it is centred (both even, so
 * exactly), so it stays clear of Android Auto's turn banner and media card in the strip their wide layout leaves
 * free at the top of the map */
enum { VAA_W = 344, VAA_H = 56, VAA_MIN_W = 300, VAA_TOP = 14 };
/* VAA_SHIFT: how far nbt_decoder.c (vaa_place) moves it from that centre toward the navigation bar's side. On the wide
 * layout the media card's edge is nearer to the centred look than the turn banner on the bar's side; 11 px leaves
 * about the same gap (15-16 px at 1280 wide) on both sides. The same on every layout (the decoder does not know which
 * one the phone shows). */
enum { VAA_SHIFT = 11 };
/* in the pill: the icon's 24 x 24 box at VAA_ICON_X, centred in the height; the track 16 high from VAA_TRACK_X to
 * VAA_TRACK_RIGHT px before the pill's end, centred in the height */
enum { VAA_ICON_X = 18, VAA_ICON = 24, VAA_TRACK_X = 56, VAA_TRACK_RIGHT = 24, VAA_TRACK_H = 16 };
/* the handle 4 x 28 (corners 2 px), the gaps beside it, the parts' inner corners, the stop dot's radius, the empty
 * part's end that the handle never reaches (the dot at its middle) */
enum { VAA_HANDLE_W = 4, VAA_HANDLE_H = 28, VAA_GAP = 4, VAA_INNER_R = 2, VAA_DOT_R = 2, VAA_END = VAA_TRACK_H };
/* the opacities the screen has (alpha << 4): a third, two thirds, opaque */
enum { VAA_THIRD = 6 << 4, VAA_TWO_THIRDS = 10 << 4, VAA_SOLID = 15 << 4 };

/* where it goes: x, y, w, h in the frame; the rest in the pill; light: in the light colours (0 from vaa_layout, the
 * caller's to set) */
struct vaa_geom {
    int x, y, w, h;
    int track_x, track_y, track_w, track_h;
    int icon_x, icon_y;
    int light;
};

/* the pill in a fw x fh frame, centred in the columns lo..hi (clear of the phone's navigation bar: the caller's),
 * VAA_W wide where they leave room, narrower down to VAA_MIN_W (the track shorter). 0: it does not fit (all of g 0). */
static inline int vaa_layout(int fw, int fh, int lo, int hi, struct vaa_geom* g)
{
    memset(g, 0, sizeof(*g));
    if (lo < 0)
        lo = 0;
    if (hi > fw)
        hi = fw;
    if (hi - lo < VAA_MIN_W || fh < VAA_TOP + VAA_H)
        return 0;
    const int w = hi - lo < VAA_W ? hi - lo : VAA_W;
    g->x = lo + (hi - lo - w) / 2;
    g->y = VAA_TOP;
    g->w = w;
    g->h = VAA_H;
    g->track_x = VAA_TRACK_X;
    g->track_y = (VAA_H - VAA_TRACK_H) / 2;
    g->track_w = w - VAA_TRACK_X - VAA_TRACK_RIGHT;
    g->track_h = VAA_TRACK_H;
    g->icon_x = VAA_ICON_X;
    g->icon_y = (VAA_H - VAA_ICON) / 2;
    return 1;
}

/* the handle's farthest column in the track: VAA_END, a gap and the handle short of the track's end */
static inline int vaa_travel(const struct vaa_geom* g)
{
    const int t = g->track_w - VAA_END - VAA_GAP - VAA_HANDLE_W;
    return t > 0 ? t : 0;
}

/* the handle's left column in the track for level / max, rounded: 0 at 0 (and with no maximum), vaa_travel at the
 * maximum */
static inline int vaa_handle(const struct vaa_geom* g, int level, int max)
{
    if (max <= 0 || level <= 0)
        return 0;
    level = level > max ? max : level;
    return (int)((double)vaa_travel(g) * level / max + 0.5);
}

/* the filled part's length for the handle at column hx: up to a gap before it (none while it is at the start) */
static inline int vaa_fill_at(int hx)
{
    const int f = hx - VAA_GAP;
    return f > 0 ? f : 0;
}

static inline int vaa_fill(const struct vaa_geom* g, int level, int max)
{
    return vaa_fill_at(vaa_handle(g, level, max));
}

/* this look's own colours, as they should reach the screen, for the entries it takes (dark two, light four); 0 for
 * the entries it keeps (the compact pill's). nbt_decoder.c feeds them B, G, R (sub_palette_make, sub_ycrcb: the
 * screen swaps red and blue) */
static inline const unsigned char* vaa_colour(int index, int light)
{
    static const unsigned char active[3] = {168, 199, 250}, track[3] = {62, 71, 89};
    static const unsigned char l_panel[3] = {255, 255, 255}, l_active[3] = {11, 87, 208}, l_track[3] = {211, 227, 253},
                               l_icon[3] = {31, 31, 31};
    if (light)
        return index == VAA_PANEL ? l_panel : index == VAA_ACTIVE ? l_active : index == VAA_TRACK ? l_track :
               index == VAA_WHITE ? l_icon : 0;
    return index == VAA_ACTIVE ? active : index == VAA_TRACK ? track : 0;
}

/* an entry's brightness on the screen (0..255, BT.601 luma): this look's own, the pill's panel, grey and white */
static inline int vaa_bright(int index, int light)
{
    if (light)
        return index == VAA_PANEL ? 255 : index == VAA_GREY ? 104 : index == VAA_ACTIVE ? 78 : index == VAA_TRACK ? 225 : 31;
    return index == VAA_PANEL ? 19 : index == VAA_GREY ? 104 : index == VAA_ACTIVE ? 196 : index == VAA_TRACK ? 70 : 255;
}

/* an opaque pixel where fg covers c of 16 over bg: the nearest of the two by brightness, over the panel also the grey
 * when it lies between them (light: only for the icon and the handle; the grey is no shade of the blue) */
static inline uint8_t vaa_edge(int fg, int bg, int c, int light)
{
    const int a = vaa_bright(bg, light), b = vaa_bright(fg, light), v = a + (b - a) * c / 16,
              g = vaa_bright(VAA_GREY, light);
    int best = bg, d = v > a ? v - a : a - v;
    if ((v > b ? v - b : b - v) < d) {
        best = fg;
        d = v > b ? v - b : b - v;
    }
    if (bg == VAA_PANEL && (!light || fg == VAA_WHITE) && (g - a) * (g - b) < 0 && (v > g ? v - g : g - v) < d)
        best = VAA_GREY;
    return (uint8_t)(VAA_SOLID | best);
}

/* the point x, y in the w x h rectangle at x0, y0 with corners of radius r (at most half its sides: a stadium) */
static inline int vaa_in(double x, double y, double x0, double y0, double w, double h, double r)
{
    if (w <= 0 || h <= 0 || x < x0 || y < y0 || x > x0 + w || y > y0 + h)
        return 0;
    r = r > w / 2 ? w / 2 : r;
    r = r > h / 2 ? h / 2 : r;
    const double cx = x < x0 + r ? x0 + r : x > x0 + w - r ? x0 + w - r : x;
    const double cy = y < y0 + r ? y0 + r : y > y0 + h - r ? y0 + h - r : y;
    return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
}

static inline double vaa_seg_dist2(double px, double py, double ax, double ay, double bx, double by)
{
    const double dx = bx - ax, dy = by - ay, l = dx * dx + dy * dy;
    double t = l > 0 ? ((px - ax) * dx + (py - ay) * dy) / l : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    const double ex = ax + t * dx - px, ey = ay + t * dy - py;
    return ex * ex + ey * ey;
}

/* the icon at the point x, y of its 24 x 24 box (Material's 24 grid): the speaker (a box and a cone, two waves; muted
 * no waves) or, for the call's volume, a handset; muted a slash across with a gap along its lower side (for the
 * handset the other diagonal, across its curve) */
static inline int vaa_icon_hit(double x, double y, int muted, int type)
{
    if (muted) {
        const int across = type == 2;
        const double d = vaa_seg_dist2(x, y, across ? 20.5 : 3.5, 3.5, across ? 3.5 : 20.5, 20.5);
        if (d <= 1.1 * 1.1)
            return 1;
        if (d <= 2.4 * 2.4 && (across ? x + y > 24 : y > x))   /* the gap, so the slash reads over the shape */
            return 0;
    }
    if (type == 2) {   /* a handset: a ring's quarter round (20, 4), its ear and mouth pieces */
        const double r2 = (x - 20) * (x - 20) + (y - 4) * (y - 4);
        if (x < 3 || y < 3 || x > 21 || y > 21 || r2 > 17.0 * 17.0)
            return 0;
        return r2 >= 14.4 * 14.4 || (x <= 9.6 && y <= 8.3) || (x >= 15.4 && y >= 14.6);
    }
    if (x >= 3 && x <= 7 && y >= 9 && y <= 15)   /* the box */
        return 1;
    if (x >= 7 && x <= 12 && y >= 9 - (x - 7) && y <= 15 + (x - 7))   /* the cone */
        return 1;
    if (muted || x < 14)
        return 0;
    const double r2 = (x - 12) * (x - 12) + (y - 12) * (y - 12);
    return r2 <= 4.5 * 4.5 || (r2 >= 7.0 * 7.0 && r2 <= 9.0 * 9.0 && y >= 3.2 && y <= 20.8);
}

/* the icon's coverage of a pixel of its box (of 16, 4 x 4 samples) */
static inline int vaa_icon(int col, int row, int muted, int type)
{
    int in = 0;
    for (int sy = 0; sy < 4; ++sy)
        for (int sx = 0; sx < 4; ++sx)
            in += vaa_icon_hit(col + (sx + 0.5) / 4, row + (sy + 0.5) / 4, muted, type);
    return in;
}

/* the coverage (of 16) of the pixel col, row by a shape of vaa_in: 0 outside its bounds, 16 with its four corners in
 * (the shape is convex), else 4 x 4 samples; most pixels are one of the first two, so a step stays cheap */
static inline int vaa_cover(int col, int row, double x0, double y0, double w, double h, double r)
{
    if (w <= 0 || h <= 0 || col + 1 <= x0 || row + 1 <= y0 || col >= x0 + w || row >= y0 + h)
        return 0;
    if (vaa_in(col, row, x0, y0, w, h, r) && vaa_in(col + 1, row, x0, y0, w, h, r) &&
        vaa_in(col, row + 1, x0, y0, w, h, r) && vaa_in(col + 1, row + 1, x0, y0, w, h, r))
        return 16;
    int in = 0;
    for (int sy = 0; sy < 4; ++sy)
        for (int sx = 0; sx < 4; ++sx)
            in += vaa_in(col + (sx + 0.5) / 4, row + (sy + 0.5) / 4, x0, y0, w, h, r);
    return in;
}

/* the pill's coverage of a pixel (of 16) */
static inline int vaa_pill(const struct vaa_geom* g, int col, int row)
{
    return vaa_cover(col, row, 0, 0, g->w, g->h, g->h / 2.0);
}

/* the popup without its track, g->w x g->h bytes (alpha << 4 | index; 0 transparent), every pixel drawn: the pill
 * (its outer edge in the screen's opacities), the icon */
static inline void vaa_base(const struct vaa_geom* g, int muted, int type, uint8_t* out)
{
    for (int row = 0; row < g->h; ++row)
        for (int col = 0; col < g->w; ++col) {
            const int c = vaa_pill(g, col, row);
            uint8_t p = (uint8_t)(c < 3 ? 0 : c < 8 ? VAA_THIRD | VAA_PANEL : c < 14 ? VAA_TWO_THIRDS | VAA_PANEL
                                                                                  : VAA_SOLID | VAA_PANEL);
            const int ix = col - g->icon_x, iy = row - g->icon_y;
            if (ix >= 0 && ix < VAA_ICON && iy >= 0 && iy < VAA_ICON) {
                const int ic = vaa_icon(ix, iy, muted, type);
                if (ic)
                    p = vaa_edge(VAA_WHITE, VAA_PANEL, ic, g->light);
            }
            out[row * g->w + col] = p;
        }
}

/* the track with the handle at column hx (clamped to 0..vaa_travel) into out (a copy of vaa_base's): the filled part
 * (light blue; light: blue), a gap, the handle (white; light: near-black), a gap, the empty part (blue-grey; light:
 * pale blue) with the stop dot (as the filled part) at its end; only the handle's rows of the track's columns are
 * touched */
static inline void vaa_bar_at(const struct vaa_geom* g, int hx, uint8_t* out)
{
    hx = hx < 0 ? 0 : hx > vaa_travel(g) ? vaa_travel(g) : hx;
    const int fill = vaa_fill_at(hx), rest = hx + VAA_HANDLE_W + VAA_GAP;
    const double tx = g->track_x, ty = g->track_y, tw = g->track_w, th = g->track_h;
    const int hy = (g->h - VAA_HANDLE_H) / 2;
    const double dx = tx + tw - VAA_END / 2.0 - VAA_DOT_R, dy = ty + th / 2.0 - VAA_DOT_R;   /* the dot's box */
    for (int row = hy; row < hy + VAA_HANDLE_H; ++row)
        for (int col = g->track_x; col < g->track_x + g->track_w; ++col) {
            /* filled, empty, dot, handle: of 16; the parts are the track's rounded outline cut at the gaps */
            const int ch = vaa_cover(col, row, tx + hx, hy, VAA_HANDLE_W, VAA_HANDLE_H, 2);
            const int ct = ch ? 0 : vaa_cover(col, row, tx, ty, tw, th, th / 2);
            int ca = 0, ce = 0, cd = 0;
            if (ct == 16) {
                ca = vaa_cover(col, row, tx, ty, fill, th, VAA_INNER_R);
                cd = vaa_cover(col, row, dx, dy, 2 * VAA_DOT_R, 2 * VAA_DOT_R, VAA_DOT_R);   /* inside the empty end */
                ce = vaa_cover(col, row, tx + rest, ty, tw - rest, th, VAA_INNER_R) - cd;
            } else if (ct)   /* the outline's own edge: sampled */
                for (int sy = 0; sy < 4; ++sy)
                    for (int sx = 0; sx < 4; ++sx) {
                        const double x = col + (sx + 0.5) / 4, y = row + (sy + 0.5) / 4;
                        if (!vaa_in(x, y, tx, ty, tw, th, th / 2))
                            continue;
                        ca += vaa_in(x, y, tx, ty, fill, th, VAA_INNER_R);
                        ce += vaa_in(x, y, tx + rest, ty, tw - rest, th, VAA_INNER_R);
                    }
            uint8_t* const d = out + row * g->w + col;
            if (ch)
                *d = vaa_edge(VAA_WHITE, VAA_PANEL, ch, g->light);
            else if (ca)
                *d = vaa_edge(VAA_ACTIVE, VAA_PANEL, ca, g->light);
            else if (cd)
                *d = vaa_edge(VAA_ACTIVE, VAA_TRACK, cd, g->light);
            else if (ce)
                *d = vaa_edge(VAA_TRACK, VAA_PANEL, ce, g->light);
        }
}

/* the track for level / max (vaa_bar_at at vaa_handle's column) */
static inline void vaa_bar(const struct vaa_geom* g, int level, int max, uint8_t* out)
{
    vaa_bar_at(g, vaa_handle(g, level, max), out);
}
