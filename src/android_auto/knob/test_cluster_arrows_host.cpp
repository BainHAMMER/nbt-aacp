// Host test of cluster_arrows.hpp: the geometry nbt_cluster draws itself.
//   - the destination's chequered flag on a 6WA: inside its box whatever the box (the plain layout's, with a lane row
//     under it, the colour HUD's beside its sign), filled polygons of 4 or 5 points, six white squares, the pole on the
//     left or, mirrored, on the right; in a box too small it shrinks, it does not leave it;
//   - a band is the line it stands for, as wide as asked; a ribbon runs along its path.
//   g++ -std=gnu++0x -Wall -Wextra -Isrc/android_auto/knob src/android_auto/knob/test_cluster_arrows_host.cpp -o /tmp/tca && /tmp/tca
#include "cluster_arrows.hpp"
#include <stdio.h>

static int g_fail = 0, g_n = 0;
static void check(const char* what, bool ok) { ++g_n; if (!ok) { ++g_fail; if (g_fail < 40) printf("FAIL %s\n", what); } }

typedef std::vector<std::vector<carrow::Pt> > Polys;
struct Box { int x0, y0, x1, y1; };
static Box boxOf(const Polys& v) {
    Box b = { 1 << 30, 1 << 30, -(1 << 30), -(1 << 30) };
    for (size_t i = 0; i < v.size(); ++i)
        for (size_t k = 0; k < v[i].size(); ++k) {
            if (v[i][k].x < b.x0) b.x0 = v[i][k].x;
            if (v[i][k].x > b.x1) b.x1 = v[i][k].x;
            if (v[i][k].y < b.y0) b.y0 = v[i][k].y;
            if (v[i][k].y > b.y1) b.y1 = v[i][k].y;
        }
    return b;
}

int main() {
    // the boxes nbt_cluster asks for: plain layout, with lanes, the colour HUD's with lanes and badges, with badges alone
    const double boxes[][4] = { { 52, 37, 128, 107 }, { 52, 37, 128, 98 - 5.2 - 2 }, { 48, 37, 124, 107 }, { 58, 37, 124, 87 },
                                { 48, 37, 124, 79 }, { 60, 40, 80, 60 }, { 0, 0, 20, 200 } };
    for (size_t b = 0; b < sizeof(boxes) / sizeof(boxes[0]); ++b)
        for (int right = 0; right < 2; ++right) {
            const double* q = boxes[b];
            const Polys v = carrow::flag(q[0], q[1], q[2], q[3], right != 0);
            const Box o = boxOf(v);
            check("the flag: a pole, three frame bands, six squares", v.size() == 10);
            check("inside its box", o.x0 >= (int)q[0] && o.x1 <= (int)q[2] && o.y0 >= (int)q[1] && o.y1 <= (int)q[3]);
            check("its foot on the box's lower edge", o.y1 == (int)q[3] || o.y1 == (int)(q[3] + 0.5));
            bool four = true;
            for (size_t i = 0; i < v.size(); ++i) four = four && v[i].size() == 4;
            check("every part a polygon of four points", four);
            // the pole is the first polygon: left of the flag's middle, or right of it when mirrored
            const int pole = (v[0][0].x + v[0][1].x) / 2, mid = (o.x0 + o.x1) / 2;
            check(right ? "the pole on the right" : "the pole on the left", right ? pole > mid : pole < mid);
        }
    {   // the plain layout's flag, as drawn since 2026-12-19: 44 wide, 63 high, centred on x 90
        const Box o = boxOf(carrow::flag(52, 37, 128, 107, false));
        check("the plain layout's flag: x 68..112, y 44..107", o.x0 == 68 && o.x1 == 112 && o.y0 == 44 && o.y1 == 107);
        const Box m = boxOf(carrow::flag(52, 37, 128, 107, true));
        check("mirrored: the same place", m.x0 + m.x1 >= o.x0 + o.x1 - 1 && m.x0 + m.x1 <= o.x0 + o.x1 + 1 && m.y0 == o.y0 && m.y1 == o.y1);
    }
    {
        const carrow::Shape b = carrow::band(carrow::mk(10, 20), carrow::mk(30, 20), 2);
        check("a band: four corners, 2 to each side of its line", b.type == 3 && b.p.size() == 4 && b.p[0].y == 22 && b.p[2].y == 18 &&
              b.p[0].x == 10 && b.p[1].x == 30);
        std::vector<carrow::V> path;
        path.push_back(carrow::mk(0, 0)); path.push_back(carrow::mk(0, -10)); path.push_back(carrow::mk(10, -10));
        const carrow::Shape r = carrow::ribbon(path, 1);
        check("a ribbon round a corner: both sides, closed by the fill", r.type == 3 && r.p.size() >= 6);
        const carrow::V up = carrow::at(carrow::mk(5, 5), 0, 3), rightOf = carrow::at(carrow::mk(5, 5), 90, 3);
        check("at(): 0 is up, 90 to the right", up.x == 5 && up.y == 2 && rightOf.x > 7.99 && rightOf.x < 8.01);
    }
    printf("%d/%d checks passed\n", g_n - g_fail, g_n);
    return g_fail ? 1 : 0;
}
