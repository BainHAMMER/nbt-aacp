// gv_shapes.hpp - BMW's own guidance graphics for the 6WB cluster and its HUD, read at run time from the head unit's
// navigation style database (gvStyleDB: .xvp vector models, .xar property archives). No shape, position or table of
// BMW's is in this repository: the reader, BMW's flattening and placement rules and the lane row's arithmetic are, and
// a file that fails one of the checks is refused, so that nbt_cluster draws its own shapes instead.
//
// The FUN_ names are the functions of BMW's guidance viewer (NavigationGuidanceViewer_NV) each rule was read from; what
// was only inferred says so where it is used.
// No MOST, no globals: parsing and geometry only, so a PC can test it (test_gv_shapes_host.cpp).
#pragma once
#include "cluster_arrows.hpp"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

namespace gv {

typedef std::vector<uint8_t> Bytes;
typedef carrow::V P;
inline uint32_t le32(const Bytes& d, size_t o) { return d[o] | d[o + 1] << 8 | d[o + 2] << 16 | (uint32_t)d[o + 3] << 24; }
inline unsigned le16(const Bytes& d, size_t o) { return d[o] | d[o + 1] << 8; }
inline bool readFile(const std::string& path, Bytes& out) {   // up to 1 MB (the largest file read is 105 KB)
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    out.resize(1 << 20);
    out.resize(fread(&out[0], 1, out.size(), f));
    const bool whole = fgetc(f) == EOF;
    fclose(f);
    return whole;
}

// ---- .xvp: a vector model ------------------------------------------------------------------------------------------
// MSB-first bit reader inside [from, to) bytes; reading past the end sets bad
struct Bits {
    const Bytes& d; size_t p, end; bool bad;
    Bits(const Bytes& b, size_t from, size_t to) : d(b), p(from * 8), end(to * 8), bad(false) {}
    unsigned u(int n) {
        unsigned v = 0;
        for (; n > 0; --n, ++p) {
            if (p >= end) { bad = true; return 0; }
            v = v << 1 | (d[p >> 3] >> (7 - (p & 7)) & 1);
        }
        return v;
    }
    long s(int n) { const unsigned v = u(n); return v >> (n - 1) & 1 ? (long)v - (1L << n) : (long)v; }
};
// a path, flattened, in model pixels: polygons (one per move), or a circle (centre parts[0][0], radius r)
struct Path { int style; bool circle; double r; std::vector<std::vector<P> > parts; };
struct Model {
    std::vector<long> fill;              // per style: its solid fill 0xRRGGBB, -1 = none (a stroke)
    std::vector<Path> paths;
    std::vector<int> first, count;       // per group (the index BMW's records use): its paths
};
inline P mid(P a, P b) { return carrow::mk((a.x + b.x) / 2, (a.y + b.y) / 2); }
// BMW's curve flattening (FUN_081d9840): the cubic p0..p3 split at its de Casteljau midpoint m while m lies more than
// 3 px (|dx| + |dy|) from p0, the depth is below 8 and |3 p1 - 2 p0 - p3|^2 > 1; else m alone. The end point is added
// by the caller.
inline void cubic(P p0, P p1, P p2, P p3, std::vector<P>& out, int depth = 0) {
    const P a = mid(p0, p1), b = mid(p1, p2), c = mid(p2, p3), ab = mid(a, b), bc = mid(b, c), m = mid(ab, bc);
    const double fx = 3 * p1.x - 2 * p0.x - p3.x, fy = 3 * p1.y - 2 * p0.y - p3.y;
    if (fabs(m.x - p0.x) + fabs(m.y - p0.y) > 3 && depth < 8 && fx * fx + fy * fy > 1) {
        cubic(p0, a, ab, m, out, depth + 1);
        cubic(m, bc, c, p3, out, depth + 1);
    } else out.push_back(m);
}
// one path entry (FUN_08289552 / FUN_08288e72): u16 style, u16, i16 count field (bit 15: a circle), then the bitstream:
// u4 nb-1, u4 nb0-1, start x, y s(nb0), commands u3: 0 end, 1 move, 2 line, 4 cubic, 6 smooth cubic (its first control
// point mirrors the previous cubic's second), each a delta of s(nb) in 1/16 px. 3, 5 and 7 occur in no model of BMW's
// and are refused, as is a path that does not end inside its section.
inline bool readPath(const Bytes& d, size_t at, size_t end, size_t styles, Path& o) {
    if (at + 6 > end) return false;
    o.style = le16(d, at); o.circle = (le16(d, at + 4) & 0x8000) != 0; o.r = 0;
    if ((size_t)o.style >= styles) return false;
    Bits b(d, at + 6, end);
    const int nb = b.u(4) + 1, nb0 = b.u(4) + 1;
    long x = b.s(nb0), y = b.s(nb0), cx = x, cy = y;   // the pen and the previous cubic's second control point
    int cubics = 0; P c6 = carrow::mk(0, 0);           // the end of the second cubic (a circle's opposite point)
    for (;;) {
        const unsigned c = b.u(3);
        if (b.bad) return false;
        if (c == 0) break;
        if (c == 1) { x += b.s(nb); y += b.s(nb); o.parts.push_back(std::vector<P>(1, carrow::mk(x / 16.0, y / 16.0))); continue; }
        if (o.parts.empty() || (c != 2 && c != 4 && c != 6)) return false;
        std::vector<P>& v = o.parts.back();
        if (c == 2) {
            const long dx = b.s(nb), dy = b.s(nb);
            if (dx || dy) { x += dx; y += dy; v.push_back(carrow::mk(x / 16.0, y / 16.0)); }   // BMW's one 0-length line: dropped
            continue;
        }
        long c1x = 2 * x - cx, c1y = 2 * y - cy;
        if (c == 4) { c1x = x + b.s(nb); c1y = y + b.s(nb); }
        cx = (c == 4 ? c1x : x) + b.s(nb); cy = (c == 4 ? c1y : y) + b.s(nb);
        const long ex = cx + b.s(nb), ey = cy + b.s(nb);
        cubic(carrow::mk(x / 16.0, y / 16.0), carrow::mk(c1x / 16.0, c1y / 16.0), carrow::mk(cx / 16.0, cy / 16.0),
              carrow::mk(ex / 16.0, ey / 16.0), v);
        x = ex; y = ey;
        v.push_back(carrow::mk(x / 16.0, y / 16.0));
        if (++cubics == 2) c6 = v.back();
    }
    if (o.circle) {   // FUN_0827515e: move + 4 cubics; centre between the move point and the second cubic's end
        if (o.parts.size() != 1 || cubics < 2) return false;
        const P p0 = o.parts[0][0], m = mid(p0, c6);
        o.r = hypot(p0.x - m.x, p0.y - m.y);
        o.parts[0].assign(1, m);
    }
    return true;
}
// one style entry (FUN_082886d2): u1 fill, u1 stroke, u1 has id, u5, [u16 id], fill: paint + u1, stroke: paint + u16
// width + u2 cap + u2 join + u16; paint (FUN_08288546): u4 type, u8 alpha, type 1 = solid u8 r g b. Gradients (3, 4)
// occur in no model of BMW's: refused.
inline bool readStyle(const Bytes& d, size_t at, size_t end, long& fill) {
    Bits b(d, at, end);
    const bool hasFill = b.u(1) != 0, hasStroke = b.u(1) != 0;
    if (b.u(1)) b.u(16 + 5); else b.u(5);
    fill = -1;
    for (int k = 0; k < 2; ++k) {
        if (!(k ? hasStroke : hasFill)) continue;
        const unsigned type = b.u(4); b.u(8);
        if (type != 1) return false;
        const long rgb = b.u(24);
        if (k) b.u(16 + 2 + 2 + 16); else { fill = rgb; b.u(1); }
    }
    return !b.bad;
}
// The checks of the specification (section 1): "4PVX", version 7, the length in words at 8, the sections STYL, PATH,
// GROU in that order filling the file, every entry inside its section and parsed to its end, every group's paths there,
// and the counts the caller expects (another count is another build: BMW's records index this exact table).
// Returns 0, or what is wrong.
inline const char* readXvp(const Bytes& d, size_t styles, size_t paths, size_t groups, Model& m) {
    m = Model();
    if (d.size() < 0x1C || memcmp(&d[0], "4PVX", 4)) return "not a vector model";
    if (le32(d, 4) != 7) return "version";
    if (d.size() % 4 || le32(d, 8) != d.size() / 4) return "length";
    static const char* const kTag[3] = { "LYTS", "HTAP", "UORG" };
    size_t sec[4] = { 0x1C, 0, 0, 0 }, n[3];
    for (int i = 0; i < 3; ++i) {
        if (sec[i] + 12 > d.size() || memcmp(&d[sec[i]], kTag[i], 4)) return "sections";
        const size_t len = (size_t)le32(d, sec[i] + 4) * 4;
        n[i] = le32(d, sec[i] + 8);
        if (len < 12 || len > d.size() - sec[i] || n[i] > (len - 12) / (i == 2 ? 12 : 4)) return "section length";
        sec[i + 1] = sec[i] + len;
    }
    if (sec[3] != d.size()) return "sections do not fill the file";
    if (n[0] != styles || n[1] != paths || n[2] != groups) return "counts (another build)";
    m.fill.resize(n[0]); m.paths.resize(n[1]);
    for (int k = 0; k < 2; ++k)
        for (size_t i = 0; i < n[k]; ++i) {
            const size_t at = sec[k] + (size_t)le32(d, sec[k] + 12 + 4 * i) * 4;
            if (at < sec[k] + 12 + 4 * n[k] || at >= sec[k + 1]) return "entry outside its section";
            if (k ? !readPath(d, at, sec[k + 1], n[0], m.paths[i]) : !readStyle(d, at, sec[k + 1], m.fill[i]))
                return k ? "path" : "style";
        }
    for (size_t i = 0; i < n[2]; ++i) {
        const uint32_t first = le32(d, sec[2] + 16 + 12 * i), count = le32(d, sec[2] + 20 + 12 * i);
        if (first > n[1] || count > n[1] - first) return "group";
        m.first.push_back((int)first); m.count.push_back((int)count);
    }
    return 0;
}

// ---- .xar: a property archive (FUN_0811e796, FUN_0811e81e, FUN_0811edf8) -----------------------------------------
// node at o: u32 hash, u16 type (0 directory, 2 string, 3 i32 array), u16 length, u32 next, u32 child (from 0x28); value
// at o + 16. A key is a dotted path, each part matched by its hash h = 37 h + c over signed chars.
struct Xar {
    Bytes d;
    bool ok() const {
        return d.size() >= 0x38 && !memcmp(&d[0], "rax", 4) && le32(d, 4) == 0x10000 && le32(d, 0x10) == d.size() &&
               !memcmp(&d[0x24], "dpx", 4);
    }
    size_t node(const std::string& key) const {
        size_t o = 0x28;
        for (size_t i = 0; i <= key.size(); ) {
            size_t e = key.find('.', i); if (e == std::string::npos) e = key.size();
            uint32_t h = 0;
            for (size_t k = i; k < e; ++k) h = h * 37 + (uint32_t)(int)(signed char)key[k];
            size_t c = le32(d, o + 12), steps = 0;
            for (o = 0; c && !o && ++steps < d.size() / 16; c = le32(d, 0x28 + c + 8)) {
                if (c > d.size() - 0x38) return 0;
                if (le32(d, 0x28 + c) == h) o = 0x28 + c;
            }
            if (!o) return 0;
            i = e + 1;
        }
        return o;
    }
    std::vector<int> ints(const std::string& key) const {
        const size_t o = node(key);
        std::vector<int> v;
        if (!o || le16(d, o + 4) != 3 || o + 20 > d.size() || le32(d, o + 16) > (d.size() - o - 20) / 4) return v;
        for (uint32_t i = 0; i < le32(d, o + 16); ++i) v.push_back((int)le32(d, o + 20 + 4 * i));
        return v;
    }
    std::string str(const std::string& key) const {
        const size_t o = node(key);
        if (!o || le16(d, o + 4) != 2 || o + 16 + le16(d, o + 6) > d.size()) return "";
        const std::string s((const char*)&d[o + 16], le16(d, o + 6));
        return s.substr(0, s.find('\0'));
    }
};

// ---- one display's guidance, as BMW's view lays it out -------------------------------------------------------------
// The view's direction arrow (its compass record's image for 0 degrees: Android Auto gives no heading), its manoeuvre
// symbol (symbol type -> program, read from the record) and its lane row, each with its origin in its element's area.
struct Display {
    bool ok;
    Model m;
    int arrow; P arrowAt;                          // the compass image's group, its origin (the record's hotspot)
    P symbolAt;                                    // the symbol's origin: the middle of the record's rectangle
    std::vector<int> program, steps;               // per symbol type: its program, its N (outDir steps per turn)
    std::vector<std::vector<int> > programs;       // by number
    std::vector<int> lane; int laneX0, laneX1, laneY0;   // the lane record (289 i32) and its element's x0, x1, y0
    Display() : ok(false), arrow(0), laneX0(0), laneX1(0), laneY0(0) {}
};
// the models a view's images may come from, with their counts in BMW's build of the 2026-12-12 capture
struct Expect { int model; size_t styles, paths, groups; };
const Expect kModels[] = { { 220002, 21, 334, 207 }, { 220001, 17, 353, 205 } };
inline P pt(int v) { return carrow::mk((int16_t)(v & 0xFFFF), (int16_t)((unsigned)v >> 16)); }
inline bool isImage(int ref, int model, const Model& m) { return (ref & 0xFFFFFF) == model && (unsigned)ref >> 24 < m.first.size(); }
// a symbol program (FUN_081c604c): [opcode][condition mask][one operand per mask bit][operands]. 2202, 1202, 2111 and
// 1111 use opcodes 0 (draw an image) and 5 (mirror) and the conditions 0x1, 0x4, 0x8 only: anything else is refused.
inline bool program(const std::vector<int>& p, int model, const Model& m) {
    size_t i = 0;
    while (i + 2 <= p.size()) {
        const int op = p[i]; const unsigned mask = (unsigned)p[i + 1];
        if ((op != 0 && op != 5) || (mask & ~13u)) return false;
        i += 2 + (mask & 1) + (mask >> 2 & 1) + (mask >> 3 & 1);
        if (op == 0 && (i >= p.size() || !isImage(p[i++], model, m))) return false;
    }
    return !p.empty() && i == p.size();
}
// The view V of GVDefault_GuidingDay.xar in the navigation folder bin (".../bin", BMW's viewer's directory), with the
// model its images are in (GVDefault_ImageProperty.xar: model.filename.<number>, relative to bin). It must have a
// compass, a symbol and a lane element, and all their images one model. Returns 0, or what is wrong.
inline const char* load(const std::string& bin, int view, Display& o) {
    o = Display();
    const std::string db = bin + "/gvStyleDB/";
    Xar man, day, ip;
    if (!readFile(db + "manifest.xar", man.d) || !man.ok()) return "manifest.xar";
    const std::vector<int> ver = man.ints("styledb.version.structure");
    if (ver.size() != 2 || ver[0] != 7 || ver[1] != 1) return "style database version";
    if (!readFile(db + "GVDefault_GuidingDay.xar", day.d) || !day.ok()) return "GVDefault_GuidingDay.xar";
    if (!readFile(db + "GVDefault_ImageProperty.xar", ip.d) || !ip.ok()) return "GVDefault_ImageProperty.xar";
    char key[64];
    snprintf(key, sizeof(key), "guiding.*.viewStyle%d", view);
    const std::vector<int> v = day.ints(key);              // 4 ints, then per element [p1, p2, type, 0, style]
    int cs = 0, ss = 0, ls = 0; P cp = carrow::mk(0, 0), sp = cp;
    for (size_t i = 4; i + 4 < v.size(); i += 5) {
        if (v[i + 2] == 18) { cs = v[i + 4]; cp = pt(v[i]); }
        if (v[i + 2] == 20) { ss = v[i + 4]; sp = pt(v[i]); }
        if (v[i + 2] == 28) { ls = v[i + 4]; o.laneX0 = (int)pt(v[i]).x; o.laneY0 = (int)pt(v[i]).y; o.laneX1 = (int)pt(v[i + 1]).x; }
    }
    if (!cs || !ss || !ls) return "view";
    // compass (FUN_08207772): int 3 the hotspot; 24 entries of 6 ints from int 4: +3 image, +4 angle range (min in the
    // high, max in the low signed 16 bits)
    snprintf(key, sizeof(key), "guiding.styleRef%d.compass", cs);
    const std::vector<int> c = day.ints(key);
    int ref = -1;
    for (size_t k = 0; k < 24 && c.size() >= 4 + 6 * 24 && ref == -1; ++k)
        if ((int16_t)((unsigned)c[8 + 6 * k] >> 16) <= 0 && (int16_t)(c[8 + 6 * k] & 0xFFFF) >= 0) ref = c[7 + 6 * k];
    if (ref == -1) return "compass";
    o.arrow = (unsigned)ref >> 24;
    o.arrowAt = carrow::mk(cp.x + pt(c[3]).x, cp.y + pt(c[3]).y);
    const int model = ref & 0xFFFFFF;
    size_t e = 0;
    while (e < sizeof(kModels) / sizeof(kModels[0]) && kModels[e].model != model) ++e;
    if (e == sizeof(kModels) / sizeof(kModels[0])) return "model not known";
    snprintf(key, sizeof(key), "model.filename.%d", model);
    Bytes x;
    const std::string rel = ip.str(key);
    if (rel.empty() || !readFile(bin + "/" + rel, x)) return "model file";
    if (const char* why = readXvp(x, kModels[e].styles, kModels[e].paths, kModels[e].groups, o.m)) return why;
    if (!isImage(ref, model, o.m)) return "compass image";
    // symbols: ints 3, 4 the rectangle; 6.. typeToProgram (52, low 16 bits); 58.. stepsByType (low byte)
    snprintf(key, sizeof(key), "guiding.styleRef%d.symbols", ss);
    const std::vector<int> s = day.ints(key);
    if (s.size() < 110) return "symbols";
    const P r0 = pt(s[3]), r1 = pt(s[4]);
    o.symbolAt = carrow::mk(r0.x + sp.x + ((int)(r1.x - r0.x) >> 1), r0.y + sp.y + ((int)(r1.y - r0.y) >> 1));
    for (int t = 0; t < 52; ++t) {
        const int p = s[6 + t] & 0xFFFF, n = s[58 + t] & 0xFF;
        if (n < 1 || n > 32) return "symbol steps";
        o.program.push_back(p); o.steps.push_back(n);
        if ((size_t)p >= o.programs.size()) o.programs.resize(p + 1);
        if (!o.programs[p].empty()) continue;
        snprintf(key, sizeof(key), "guiding.styleRef%d.symbol%d", ss, p);
        o.programs[p] = day.ints(key);
        if (!program(o.programs[p], model, o.m)) return "symbol program";
    }
    snprintf(key, sizeof(key), "guiding.styleRef%d.laneRecommendation", ls);
    o.lane = day.ints(key);   // aligned left (0) or right (2) is BMW's rule too, used by none of its records: refused
    if (o.lane.size() != 289 || (o.lane[8] & 0xF) == 0 || (o.lane[8] & 0xF) == 2) return "lane record";
    for (int n = 2; n < 72; ++n)                           // its images (kind 2), entries 2 .. 71
        if ((o.lane[1 + 4 * n] & 0xFFFF) == 2 && !isImage(o.lane[2 + 4 * n], model, o.m)) return "lane image";
    o.ok = true;
    return 0;
}

// ---- what is drawn: filled polygons, light or dark ------------------------------------------------------------------
struct Fill { bool light; std::vector<carrow::Pt> p; };
typedef std::vector<Fill> Fills;
// BMW's models carry grey codes: light (>= 128: 192, 194, 181, 183) and dark (16, 18, 64, 32); BMW sends them as two
// palette indices (the caller's)
inline bool light(long rgb) { return (rgb >> 16 & 255) + (rgb >> 8 & 255) + (rgb & 255) >= 3 * 128; }
// rounding of a placed coordinate into 21D's i16: not established (BMW's traced shapes had integer coordinates)
inline int px(double v) { return (int)floor(v + 0.5); }
// CGVPolylineFilter, tolerance 0.5 (FUN_08453a0e), before a fill is sent. What it removes is not established; taken: a
// point closer than 0.5 px to the line from the last point kept to the next one (both ends stay)
inline void polylineFilter(std::vector<P>& v) {
    std::vector<P> o;
    for (size_t i = 0; i < v.size(); ++i) {
        if (!o.empty() && i + 1 < v.size()) {
            const P a = o.back(), b = v[i + 1];
            const double l = hypot(b.x - a.x, b.y - a.y);
            if (l > 0 && fabs((b.x - a.x) * (v[i].y - a.y) - (b.y - a.y) * (v[i].x - a.x)) / l < 0.5) continue;
        }
        o.push_back(v[i]);
    }
    v.swap(o);
}
// BMW sends a circle as one point and a line width (6WA) or as ImageAddCircle (6WB, not established which); here a
// filled polygon of this many sides from its centre and radius (16 left the largest, r 19.5, visibly edged at 4x)
const int kCircleSides = 32;
// one image (a group of the model) with its origin at o, x mirrored about it when mirror: each path a fill in BMW's
// order, in its style's colour; a path that only strokes is not drawn (none in the images of the views used here)
inline void image(const Model& m, int g, P o, bool mirror, Fills& out) {
    for (int i = m.first[g]; i < m.first[g] + m.count[g]; ++i) {
        const Path& p = m.paths[i];
        if (m.fill[p.style] < 0) continue;
        for (size_t k = 0; k < p.parts.size(); ++k) {
            std::vector<P> v = p.parts[k];
            if (p.circle)
                for (int a = 0; a < kCircleSides; ++a)
                    v.push_back(carrow::mk(v[0].x + p.r * cos(a * 2 * carrow::kPi / kCircleSides), v[0].y + p.r * sin(a * 2 * carrow::kPi / kCircleSides)));
            else polylineFilter(v);
            Fill f; f.light = light(m.fill[p.style]);
            for (size_t j = p.circle ? 1 : 0; j < v.size(); ++j) {
                carrow::Pt q = { px(o.x + (mirror ? -v[j].x : v[j].x)), px(o.y + v[j].y) };
                if (f.p.empty() || q.x != f.p.back().x || q.y != f.p.back().y) f.p.push_back(q);
            }
            out.push_back(f);
        }
    }
}
inline Fills compass(const Display& s) { Fills f; image(s.m, s.arrow, s.arrowAt, false, f); return f; }

// ---- the manoeuvre symbol -------------------------------------------------------------------------------------------
// Android Auto's manoeuvre (nav.state's type; CarPlay's are mapped onto it) -> BMW's symbol type and outDir: bit k = k
// steps of 360 / N degrees counter-clockwise from straight on (N 8, 12 for roundabouts). The specification's proposal
// (section 4.4): Android Auto has no route elements of BMW's, so this mapping is ours.
inline void fromAa(int aa, bool hasAngle, long long angle, int& type, unsigned& outDir) {
    type = 13;
    switch (aa) {
        case 3: case 25: type = 19; outDir = 0x02; break;             // keep / fork left: FORK_2
        case 4: case 26: type = 19; outDir = 0x80; break;
        case 5: case 13: case 27: outDir = 0x02; break;               // slight, on-ramp slight, merge: TURN
        case 6: case 14: case 28: outDir = 0x80; break;
        case 7: case 15: outDir = 0x04; break;                        // turn, on-ramp
        case 8: case 16: outDir = 0x40; break;
        case 9: case 17: outDir = 0x08; break;                        // sharp, on-ramp sharp
        case 10: case 18: outDir = 0x20; break;
        case 11: case 19: type = 25; outDir = 0x04; break;            // U-turn: UTURN
        case 12: case 20: type = 25; outDir = 0x40; break;
        case 21: case 23: type = 16; outDir = 0x02; break;            // off-ramp: EXIT_LEFT / EXIT_RIGHT
        case 22: case 24: type = 15; outDir = 0x80; break;
        case 32: case 33: case 43: case 44: case 34: case 35: case 45: case 46: {
            // roundabouts: clockwise (left-hand traffic) THROUGH_ROUNDABOUT_L, else _R; the exit as nav.state's angle
            // has it (cluster_arrows.hpp: 180 - angle counter-clockwise, angle - 180 clockwise; none = straight on)
            const bool cw = aa == 32 || aa == 33 || aa == 43 || aa == 44;
            const double a = hasAngle ? (double)angle : 180, ccw = fmod(fmod(cw ? 180 - a : a + 180, 360) + 360, 360);
            type = cw ? 22 : 21; outDir = 1u << ((int)floor(ccw / 30 + 0.5) % 12);
            break;
        }
        case 39: case 40: case 41: case 42: type = 3; outDir = 0x01; break;   // destination: ARRIVED
        default: type = 11; outDir = 0x01;                            // straight, depart, name change, ferry: FOLLOW
    }
}
// a mirror turns outDir's bit k into bit N - k (FUN_08265994): 1 (straight on) stays, 0 becomes bit N - 1
inline unsigned mirrored(unsigned v, int n) {
    if (v == 1) return 1;
    unsigned r = 1u << (n - 1);
    for (unsigned s = v >> 2; s; s >>= 1) r >>= 1;
    return r;
}
// the symbol's program run for the descriptor (FUN_081c604c, conditions FUN_081c98c4: all of one mask must hold). Side
// streets (d3, d5) are unknown to Android Auto: 0, so their conditions never hold.
inline Fills symbol(const Display& s, int type, unsigned outDir) {
    Fills out;
    if (type < 0 || type >= (int)s.program.size()) return out;
    const std::vector<int>& p = s.programs[s.program[type]];
    bool mirror = false;
    for (size_t i = 0; i < p.size(); ) {
        const int op = p[i]; const unsigned mask = (unsigned)p[i + 1];
        bool hold = true;
        i += 2;
        for (unsigned b = 1; b <= 8; b <<= 1)
            if (mask & b && (b != 1 || !(outDir & (unsigned)p[i]))) hold = false;
        i += (mask & 1) + (mask >> 2 & 1) + (mask >> 3 & 1);
        if (hold && op == 5) { mirror = !mirror; outDir = mirrored(outDir, s.steps[type]); }
        if (hold && op == 0) image(s.m, (unsigned)p[i] >> 24, s.symbolAt, mirror, out);
        if (op == 0) ++i;
    }
    return out;
}

// ---- the lane row (createLanes FUN_081c1912, window FUN_081be742, pitch FUN_081bdf72) ---------------------------------
// take: per lane, left to right, whether it is recommended (Android Auto's highlighted direction); the others are BMW's
// "not recommended" (its record draws nothing for them). Android Auto knows no alternative or additional lanes and no
// divider types: every inner divider is BMW's type 4 (dashed), the outer ones its border. BMW's background polygon is
// not drawn: its colour (0x800000FF) is neither of the two indices BMW's 6WB shapes use.
const int kLaneRecommended = 2, kLaneNot = 0x20, kLaneDivider = 0x2F, kLaneUsage = 0x3E;   // the record's layers
const int kDashed = 2, kBorder = 14, kDots = 6;   // divider type 4 -> entry 2, the border, the usage "cut by the window"
inline int xw(const Display& s, int e) { return (unsigned)s.lane[1 + 4 * e] >> 24; }   // an entry's x offset
inline void entry(const Display& s, int e, double x, double y, Fills& out) {   // kind 2: an image, origin at (x, y)
    if ((s.lane[1 + 4 * e] & 0xFFFF) == 2) image(s.m, (unsigned)s.lane[2 + 4 * e] >> 24, carrow::mk(x, y), false, out);
}
inline Fills lanes(const Display& s, const std::vector<bool>& take) {
    Fills out;
    const std::vector<int>& L = s.lane;
    const size_t n0 = take.size();
    if (!n0) return out;
    const unsigned h3 = L[3], h4 = L[4], h8 = L[8];
    const int left = h4 & 0xFFFF, right = h4 >> 16, flags22 = h8 >> 16 & 0xFF;
    // items: divider, lane, divider, ..., divider; per lane: recommended, its flags (0x40 cut right, 0x80 cut left)
    std::vector<bool> rec(take), none(n0 + 1, false); std::vector<int> flags(n0, 0);
    size_t at = 0, n = n0;
    if (n0 >= 9 && flags22 & 2) {   // a window of 17 items (8 lanes) round the recommended ones
        const int C = 2 * (int)n0 + 1;
        int first = C, last = 0;
        for (int i = 1; i < C; i += 2) if (take[i / 2]) { if (i < first) first = i; last = i; }
        int f = last < 16 ? 0 : first < C - 16 ? first + 1 - ((7 - ((last - first) >> 1)) & ~1) : C - 17;
        if (f < 0) f = 0;
        if (f > C - 17) f = C - 17;   // ours: BMW's rule as written would read past the row (recommended lanes 9 apart)
        at = f / 2; n = 8;
        if (f + 16 != C - 1) { none[at + 8] = true; rec[at + 7] = false; flags[at + 7] |= 0x40; }
        if (f != 0) { none[at] = true; rec[at] = false; flags[at] |= 0x80; }
    }
    int pitch = (s.laneX1 - s.laneX0 - left - right) / (int)n;
    if (pitch < (int)(h3 & 0xFFFF)) pitch = h3 & 0xFFFF;
    if (pitch > (int)(h3 >> 16)) pitch = h3 >> 16;
    const int x = s.laneX0 + left + ((s.laneX1 - s.laneX0 - left - right - pitch * (int)n) >> 1);   // centred (load)
    const double y = s.laneY0 + (int16_t)((unsigned)L[6] >> 16);
    for (size_t i = 0; i < n; ++i) {   // the lanes: the dots of a cut one, the triangle of a recommended one
        const double cx = x + (int)i * pitch + (pitch >> 1);
        if (flags[at + i]) entry(s, kLaneUsage + kDots, cx + (flags[at + i] & 0x40 ? -1 : 1) * xw(s, kLaneUsage + kDots), y, out);
        entry(s, rec[at + i] ? kLaneRecommended : kLaneNot, cx, y, out);   // band 0: all 15 angle bands are the same image
    }
    for (size_t k = 0; k <= n; ++k) {   // the dividers, the outer ones the border, xw outwards
        if (none[at + k]) continue;
        const int e = kLaneDivider + (flags22 & 1 && (k == 0 || k == n) ? kBorder : kDashed);
        entry(s, e, x + (int)k * pitch + (k == 0 ? -xw(s, e) : k == n ? xw(s, e) : 0), y, out);
    }
    return out;
}

}  // namespace gv
