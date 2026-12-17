// shots.hpp - when nbt_remote takes a picture of iDrive's screen. Pure, host-tested (test_remote_host.cpp).
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Valentin Radu
//
// The window server makes the picture between two frames of the screen, so the screen stands still meanwhile: only while
// somebody looks, once every 1 / fps s; after a key soon, and for a while as often as a page may ask for (what the key
// did, the animation). The screen gets twice as long as the picture took, after a key as long.
// From the GPU (nv_screen.hpp) the screen does not stand still, and a look whether there is a new frame costs nothing: after a
// key the next picture is asked for at once, and whoever takes it waits for the next frame (kFrameMs at most). The screen shows up
// to 60 frames a second (car 2026-12-16: 2 to 9 between two pictures), so a picture is always of the newest one.
#ifndef NBT_REMOTE_SHOTS_HPP
#define NBT_REMOTE_SHOTS_HPP

namespace shots {

enum { kAfterKey = 40, kLively = 1200, kMinGap = 20, kFrameMs = 100, kFailGap = 3000 };

class Plan {
public:
    Plan() : key_(0), until_(0), started_(0), ended_(0), still_(0), busy_(false), failed_(false), now_(false), quick_(false) {}
    void key(long long now) { if (!key_) key_ = now + (quick_ ? 0 : kAfterKey); until_ = now + kLively; }
    void soon() { now_ = true; }   // somebody opened the page, or asked for a new picture
    void start(long long now) { busy_ = true; now_ = false; started_ = now; if (key_ && now >= key_) key_ = 0; }
    // quick: from the GPU
    void end(long long now, long long still, bool ok, bool quick = false) { quick_ = quick; busy_ = false; failed_ = !ok; ended_ = now; still_ = still; }   // still: ms the screen stood
    bool busy() const { return busy_; }
    bool eager(long long now) const { return quick_ && now < until_; }   // the next one: as soon as there is a new frame
    long long eagerUntil(long long now) const { return eager(now) ? until_ : 0; }
    // ms until the next picture, 0 = now, -1 = none wanted; fps: the page's, most: after a key
    long long wait(long long now, double fps, double most) const {
        if (busy_) return -1;
        long long at = -1;
        if (fps > 0) {
            const double rate = now < until_ && most > fps ? most : fps;
            at = started_ ? started_ + (long long)(1000 / rate) : now;
            if (key_) at = key_;   // not before: iDrive has not drawn it yet
        }
        if (now_) at = now;
        if (at < 0) return -1;
        if (ended_) {
            long long gap = failed_ ? (long long)kFailGap : (now < until_ ? 1 : 2) * still_;
            if (key_ && !failed_) gap = 0;   // what a key did: not held up by the pictures before it
            if (gap < kMinGap) gap = kMinGap;
            if (!failed_ && eager(now)) gap = 0;
            if (at < ended_ + gap) at = ended_ + gap;
        }
        return at > now ? at - now : 0;
    }
private:
    long long key_, until_, started_, ended_, still_;
    bool busy_, failed_, now_, quick_;
};

}   // namespace shots
#endif
