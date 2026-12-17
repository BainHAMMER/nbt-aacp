// Host test of gv_shapes.hpp, on files the test builds itself (none of BMW's data):
//   - a small vector model is read: a square (with a zero-length line, dropped), a straight cubic flattened by BMW's rule,
//     a circle (move + 2 cubics + 2 smooth cubics) and its groups; each defect is refused: wrong magic, version, length,
//     a section running past the file, other counts, an unknown command, a gradient;
//   - a property archive: a key found by its hashed parts, an array and a string read, a missing key is empty;
//   - the symbol program (draw, mirror, conditions on outDir), the mirror of outDir, Android Auto's manoeuvres;
//   - the lane row: pitch, centring, dividers and borders, the window of 8 lanes with its cut edge.
//   g++ -std=gnu++0x -Wall -Wextra -Isrc/android_auto/knob src/android_auto/knob/test_gv_shapes_host.cpp -o /tmp/tgv && /tmp/tgv
#include "gv_shapes.hpp"

static int g_fail = 0, g_n = 0;
static void check(const char* what, bool ok) { ++g_n; if (!ok) { ++g_fail; printf("FAIL %s\n", what); } }

struct W {   // MSB-first bit writer
    gv::Bytes b; size_t n;
    W() : n(0) {}
    W& put(long v, int bits) {
        for (int i = bits - 1; i >= 0; --i, ++n) {
            if (n % 8 == 0) b.push_back(0);
            if ((unsigned long)v >> i & 1) b.back() |= 0x80 >> (n % 8);
        }
        return *this;
    }
};
static void u32(gv::Bytes& d, uint32_t v) { for (int i = 0; i < 4; ++i) d.push_back(v >> 8 * i & 255); }
static gv::Bytes section(const char* tag, const std::vector<gv::Bytes>& e) {
    gv::Bytes d(tag, tag + 4), body;
    std::vector<uint32_t> at;
    for (size_t i = 0; i < e.size(); ++i) {
        at.push_back(3 + e.size() + body.size() / 4);
        body.insert(body.end(), e[i].begin(), e[i].end());
        body.resize((body.size() + 3) / 4 * 4);
    }
    u32(d, 3 + e.size() + body.size() / 4); u32(d, e.size());
    for (size_t i = 0; i < at.size(); ++i) u32(d, at[i]);
    d.insert(d.end(), body.begin(), body.end());
    return d;
}
static gv::Bytes style(int paint, long rgb, bool stroke) {
    W w; w.put(!stroke, 1).put(stroke, 1).put(stroke, 1).put(0, 5);
    if (stroke) w.put(7, 16);
    w.put(paint, 4).put(255, 8).put(rgb, 24);
    if (stroke) w.put(32, 16).put(0, 2).put(0, 2).put(0, 16); else w.put(1, 1);
    return w.b;
}
static gv::Bytes path(int st, int flags, const W& w) {
    gv::Bytes d; d.push_back(st); d.push_back(0); d.push_back(0); d.push_back(0); d.push_back(5); d.push_back(flags);
    d.insert(d.end(), w.b.begin(), w.b.end());
    return d;
}
static W pen() { W w; w.put(9, 4).put(7, 4).put(0, 8).put(0, 8); return w; }   // deltas of 10 bits, start (0, 0)
static W& mv(W& w, int c, int x, int y) { return w.put(c, 3).put(x, 10).put(y, 10); }
static W& cu(W& w, int c, int a, int b, int x, int y, int e, int f) {
    w.put(c, 3);
    if (c == 4) w.put(a, 10).put(b, 10);
    return w.put(x, 10).put(y, 10).put(e, 10).put(f, 10);
}
// the model: styles light fill, stroke; paths square, cubic, circle; groups all, the square, the circle
static gv::Bytes model(int paint, int cmd) {
    std::vector<gv::Bytes> st, pa, gr;
    st.push_back(style(1, 0xC0C0C0, false)); st.push_back(style(paint, 0x101010, true));
    W sq = pen(); mv(sq, 1, 16, 16); mv(sq, 2, 32, 0); mv(sq, cmd, 0, 0); mv(sq, 2, 0, 32); mv(sq, 2, -32, 0); mv(sq, 2, 0, -32); sq.put(0, 3);
    W cv = pen(); mv(cv, 1, 0, 0); cu(cv, 4, 160, 0, 160, 0, 160, 0); cu(cv, 4, 160, 0, 160, 0, 160, 0); cv.put(0, 3);
    W ci = pen(); mv(ci, 1, 0, -48); cu(ci, 4, 26, 0, 22, 22, 0, 26); cu(ci, 4, 0, 26, -22, 22, -26, 0);
    cu(ci, 6, 0, 0, -48, -22, 0, -26); cu(ci, 6, 0, 0, 22, -48, 26, 0); ci.put(0, 3);
    pa.push_back(path(0, 0, sq)); pa.push_back(path(0, 0, cv)); pa.push_back(path(0, 0x80, ci));
    gv::Bytes d((const uint8_t*)"4PVX", (const uint8_t*)"4PVX" + 4), s = section("LYTS", st), p = section("HTAP", pa), g((const uint8_t*)"UORG", (const uint8_t*)"UORG" + 4);
    u32(g, 3 + 9); u32(g, 3);
    const uint32_t rows[9] = { 0, 0, 3, 1000, 0, 1, 1001, 2, 1 };
    for (int i = 0; i < 9; ++i) u32(g, rows[i]);
    u32(d, 7); u32(d, 0); for (int i = 0; i < 4; ++i) u32(d, 0);
    d.insert(d.end(), s.begin(), s.end()); d.insert(d.end(), p.begin(), p.end()); d.insert(d.end(), g.begin(), g.end());
    d[8] = d.size() / 4 & 255; d[9] = d.size() / 4 >> 8;
    return d;
}
static bool at(const std::vector<gv::P>& v, size_t i, double x, double y) { return i < v.size() && v[i].x == x && v[i].y == y; }
static bool first(const gv::Fills& f, size_t i, int x, int y) { return i < f.size() && !f[i].p.empty() && f[i].p[0].x == x && f[i].p[0].y == y; }
static std::string why(const gv::Bytes& d, size_t paths, size_t groups) { gv::Model m; const char* e = gv::readXvp(d, 2, paths, groups, m); return e ? e : ""; }

int main() {
    // ---- the vector model
    gv::Model m;
    gv::Bytes d = model(1, 2);
    const char* e = gv::readXvp(d, 2, 3, 3, m);
    check("a valid model is read", e == 0);
    if (e) { printf("  %s\n", e); return 1; }
    check("styles: the fill's colour, none for the stroke", m.fill[0] == 0xC0C0C0 && m.fill[1] == -1);
    const std::vector<gv::P>& sq = m.paths[0].parts[0];
    check("square: 5 points, the zero-length line dropped", sq.size() == 5 && at(sq, 0, 1, 1) && at(sq, 1, 3, 1) && at(sq, 2, 3, 3) && at(sq, 3, 1, 3) && at(sq, 4, 1, 1));
    const std::vector<gv::P>& cv = m.paths[1].parts[0];
    check("a straight cubic: its midpoint and its end", cv.size() == 5 && at(cv, 1, 15, 0) && at(cv, 2, 30, 0) && at(cv, 3, 45, 0) && at(cv, 4, 60, 0));
    check("circle: centre and radius", m.paths[2].circle && at(m.paths[2].parts[0], 0, 0, 0) && fabs(m.paths[2].r - 3) < 1e-9);
    check("groups", m.first.size() == 3 && m.first[1] == 0 && m.count[1] == 1 && m.first[2] == 2 && m.count[2] == 1);
    d = model(1, 2); d[0] = 'X';
    check("wrong magic refused", why(d, 3, 3) == "not a vector model");
    d = model(1, 2); d[4] = 6;
    check("other version refused", why(d, 3, 3) == "version");
    d = model(1, 2); d.push_back(0); d.push_back(0); d.push_back(0); d.push_back(0);
    check("length not the file's refused", why(d, 3, 3) == "length");
    d = model(1, 2); d[0x1C + 4] += 200;
    check("a section past the file refused", why(d, 3, 3) == "section length");
    d = model(1, 2);
    check("other counts refused", why(d, 4, 3) == "counts (another build)" && why(d, 3, 2) == "counts (another build)");
    d = model(1, 3);
    check("an unknown command refused", why(d, 3, 3) == "path");
    d = model(3, 2);
    check("a gradient refused", why(d, 3, 3) == "style");
    d = model(1, 2); d.resize(d.size() - 4); d[8] = d.size() / 4 & 255;
    check("a cut file refused", why(d, 3, 3) == "section length");

    // ---- the property archive: root, a (directory) -> b (3 ints), s (string)
    gv::Xar x;
    x.d.assign(0x28, 0); memcpy(&x.d[0], "rax", 4); memcpy(&x.d[0x24], "dpx", 4); x.d[6] = 1;
    const uint32_t nodes[] = { 0x2A, 0, 0, 16,   97, 0, 0, 32,   98, 3 | 16 << 16, 64, 0, 3, 5, (uint32_t)-6, 7,
                               115, 2 | 4 << 16, 0, 0, 0x007A7978 };
    for (size_t i = 0; i < sizeof(nodes) / 4; ++i) u32(x.d, nodes[i]);
    x.d[0x10] = x.d.size();
    check("archive accepted", x.ok());
    std::vector<int> v = x.ints("a.b");
    check("archive: ints by key", v.size() == 3 && v[0] == 5 && v[1] == -6 && v[2] == 7);
    check("archive: string by key", x.str("a.s") == "xyz");
    check("archive: a missing key is empty", x.ints("a.c").empty() && x.str("b").empty() && x.ints("a.s").empty());
    x.d[0x10] = 0;
    check("archive with another length refused", !x.ok());

    // ---- the symbol: type 5 runs program 1: if outDir & 0x80 draw group 1; mirror; if outDir & 0x80 draw group 2
    gv::Display s;
    d = model(1, 2); gv::readXvp(d, 2, 3, 3, s.m);
    s.symbolAt = carrow::mk(10, 20);
    s.program.assign(8, 0); s.steps.assign(8, 8); s.program[5] = 1;
    s.programs.resize(2);
    const int prog[] = { 0, 1, 0x80, 1 << 24 | 9, 5, 0, 0, 1, 0x80, 2 << 24 | 9 };
    s.programs[1].assign(prog, prog + 10);
    check("program accepted for its model", gv::program(s.programs[1], 9, s.m) && !gv::program(s.programs[1], 8, s.m));
    gv::Fills f = gv::symbol(s, 5, 0x80);
    check("program: right draws group 1 at the origin", f.size() == 1 && first(f, 0, 11, 21) && f[0].light && f[0].p.size() == 5);
    f = gv::symbol(s, 5, 0x02);
    bool round = f.size() == 1 && f[0].p.size() > 8 && first(f, 0, 7, 20);   // mirrored: its point at 0 degrees on the left
    for (size_t i = 0; round && i < f[0].p.size(); ++i) round = fabs(hypot(f[0].p[i].x - 10, f[0].p[i].y - 20) - 3) < 0.71;
    check("program: left draws group 2 mirrored, a circle of r 3 round the origin", round);
    check("program: straight draws nothing", gv::symbol(s, 5, 0x01).empty() && gv::symbol(s, 99, 0x80).empty());
    check("mirror of outDir, 8 steps", gv::mirrored(1, 8) == 1 && gv::mirrored(2, 8) == 0x80 && gv::mirrored(4, 8) == 0x40 &&
          gv::mirrored(8, 8) == 0x20 && gv::mirrored(0x80, 8) == 2 && gv::mirrored(0x40, 8) == 4);
    check("mirror of outDir, 12 steps", gv::mirrored(1 << 3, 12) == 1u << 9 && gv::mirrored(1 << 11, 12) == 2);
    int t; unsigned o;
    gv::fromAa(7, false, 0, t, o); check("AA turn left", t == 13 && o == 0x04);
    gv::fromAa(10, false, 0, t, o); check("AA sharp right", t == 13 && o == 0x20);
    gv::fromAa(12, false, 0, t, o); check("AA U-turn right", t == 25 && o == 0x40);
    gv::fromAa(22, false, 0, t, o); check("AA off-ramp right", t == 15 && o == 0x80);
    gv::fromAa(1, false, 0, t, o); check("AA straight", t == 11 && o == 1);
    gv::fromAa(34, true, 90, t, o); check("AA roundabout counter-clockwise, exit at 90", t == 21 && o == 1u << 9);
    gv::fromAa(32, true, 90, t, o); check("AA roundabout clockwise, exit at 90", t == 22 && o == 1u << 3);
    gv::fromAa(34, false, 0, t, o); check("AA roundabout without an angle: straight on", t == 21 && o == 1);

    // ---- the lane row in an element 0..200: pitch 20..40, margins 2 / 3, centred, borders, window of 8
    s.lane.assign(289, 0);
    s.lane[3] = 20 | 40 << 16; s.lane[4] = 2 | 3 << 16; s.lane[8] = 1 | 3 << 16;
    const int img[4][3] = { { gv::kLaneRecommended, 1, 0 }, { gv::kLaneDivider + gv::kDashed, 1, 0 },
                            { gv::kLaneDivider + gv::kBorder, 1, 2 }, { gv::kLaneUsage + gv::kDots, 1, 8 } };
    for (int i = 0; i < 4; ++i) { s.lane[1 + 4 * img[i][0]] = 2 | img[i][2] << 24; s.lane[2 + 4 * img[i][0]] = img[i][1] << 24 | 9; }
    s.laneX0 = 0; s.laneX1 = 200; s.laneY0 = 0;
    std::vector<bool> take(3, false); take[1] = true;
    f = gv::lanes(s, take);
    check("3 lanes: pitch 40 centred, the middle one recommended, dashes between, borders outside",
          f.size() == 5 && first(f, 0, 100, 1) && first(f, 1, 38, 1) && first(f, 2, 80, 1) && first(f, 3, 120, 1) && first(f, 4, 162, 1));
    take.assign(10, false); take[0] = true;
    f = gv::lanes(s, take);
    check("10 lanes: a window of 8, the right edge cut (dots, no border)",
          f.size() == 10 && first(f, 0, 16, 1) && first(f, 1, 176, 1) && first(f, 2, 2, 1) && first(f, 3, 28, 1) && first(f, 9, 172, 1));
    check("no lanes, nothing", gv::lanes(s, std::vector<bool>()).empty());

    printf("%d/%d checks passed\n", g_n - g_fail, g_n);
    return g_fail ? 1 : 0;
}
