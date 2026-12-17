// ctrl_sources.hpp - which devices' keys count as a controller's (nbt_knob). Pure, host-tested (test_ctrl_sources_host.cpp).
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Valentin Radu
//
// A key counts only from a device that has turned a knob, in that knob's protocol (car 2026-12-04: a key nobody pressed came
// as iDrive opened its navigation). Any number of them: until 2026-12-16 only the first one counted, and when that was the
// web server's page (nbt_remote; the MOST server puts a program's own device, 2000..2FFF, in place of the sender it gives),
// the car's controller had no MENU, BACK, push and tilts over CarPlay any more until the next start. The car's own
// controller (3002) is outside of the head unit's devices: it counts before its first turn too, when only programs have
// turned so far.
#ifndef NBT_CTRL_SOURCES_HPP
#define NBT_CTRL_SOURCES_HPP
#include <stdint.h>

namespace nbt {

class CtrlSources {
public:
    CtrlSources() : n_(0), car_(false) {}
    static bool program(uint16_t src) { return src >= 0x2000 && src <= 0x2FFF; }
    // a knob turned; true: a new one
    bool turned(uint16_t src, int proto) {
        if (known(src, proto)) return false;
        if (n_ == kMax) {   // the oldest program's goes: the car's own always stays
            int old = 0;
            while (old < n_ - 1 && !program(list_[old].src)) ++old;
            for (int i = old; i + 1 < n_; ++i) list_[i] = list_[i + 1];
            --n_;
        }
        list_[n_].src = src;
        list_[n_].proto = proto;
        ++n_;
        car_ = car_ || !program(src);
        return true;
    }
    // does a key from there count
    bool counts(uint16_t src, int proto) const { return !n_ || known(src, proto) || (!car_ && !program(src)); }
private:
    enum { kMax = 8 };
    bool known(uint16_t src, int proto) const {
        for (int i = 0; i < n_; ++i) if (list_[i].src == src && list_[i].proto == proto) return true;
        return false;
    }
    struct Source { uint16_t src; int proto; } list_[kMax];
    int n_;
    bool car_;
};

}   // namespace nbt
#endif
