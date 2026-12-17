// Host test of ctrl_sources.hpp:
//   g++ -std=gnu++98 -Wall -Wextra src/android_auto/knob/test_ctrl_sources_host.cpp -o t && ./t
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Valentin Radu
#include "ctrl_sources.hpp"
#include <stdio.h>

static int g_n = 0, g_fail = 0;
static void check(const char* what, bool ok) { ++g_n; if (!ok) { ++g_fail; printf("FAIL %s\n", what); } }

int main() {
    const uint16_t car = 0x3002, page = 0x206E, page2 = 0x2074;
    {
        nbt::CtrlSources s;
        check("nobody has turned: every key counts", s.counts(car, 1) && s.counts(page, 2));
        check("the car's controller turned", s.turned(car, 1) && !s.turned(car, 1));
        check("only its keys", s.counts(car, 1) && !s.counts(car, 2) && !s.counts(page, 1) && !s.counts(0x3005, 1));
        check("the page turned too: both", s.turned(page, 1) && s.counts(page, 1) && s.counts(car, 1) && !s.counts(page2, 1));
    }
    {
        nbt::CtrlSources s;   // car 2026-12-16: the page first
        check("the page first", s.turned(page, 1) && s.counts(page, 1));
        check("the car's controller all the same, before its first turn", s.counts(car, 1));
        check("and after it", s.turned(car, 1) && s.counts(car, 1) && s.counts(page, 1));
        check("a key nobody pressed (2026-12-04)", !s.counts(car, 2) && !s.counts(0x2021, 1));
    }
    {
        nbt::CtrlSources s;   // the page opened again and again: a new device each time
        s.turned(0x2060, 1);
        s.turned(car, 1);
        for (int i = 0; i < 100; ++i) s.turned((uint16_t)(0x2061 + i), 1);
        check("many pages: the last ones and the car's", s.counts(car, 1) && s.counts(0x2061 + 99, 1) && !s.counts(0x2061, 1));
    }
    printf("%d checks, %d failed\n", g_n, g_fail);
    return g_fail != 0;
}
