// ccs.hpp - the iDrive controller's MOST messages (FBlock E5 instance 01, the older CCS protocol), as nbt_remote sends
// them for the web page's controller. Pure, host-tested (test_remote_host.cpp).
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Valentin Radu
//
// Layout as in src/android_auto/knob/ref/car/ccs_decoder.hpp, the values as the controller sends them (car logs):
//   C20 keys, 7 bytes: {01, 1D, counter, 1 pressed / 0 released, tilt, cluster, sensor}
//       hard keys: cluster 00, sensor 01 MENU 02 BACK 04 OPTION 08 RADIO 10 MEDIA 20 NAV 40 TEL
//       tilts:     cluster 1D, sensor 01, tilt 1 up 2 right 4 down 8 left (0 at the release)
//       the push:  cluster 1E, sensor 01
//   C10 turns, 7 bytes: {01, 1D, counter, position hi, lo, 1E, overflow}
// A long press is a press and its release later: the controller sends nothing in between (BACK held 1.7 s, car log) and
// iDrive takes the time itself.
//
// The position is absolute, and iDrive acts on the difference to the last one it has got, from whomever. It and the knob
// agree on one like this (HmiMain3D B13322A, CHmiCCSController: onCCSRotaryEncoder 0x809a6f6, onCCSRotaryEncoderConfig
// 0x8099168, read 2026-12-16): iDrive sends the knob a configuration (C30) with the position to start from; the knob
// confirms it (C30 status) and goes on from there; at the confirmation iDrive takes that position as the last one. It sends
// one when it changes what is turned, after a message with counter FF (whose position it does not look at), and after one
// with overflow, then with the position 7FFF.
// So: a turn goes on from the last position there was, the real knob's (seen on MOST) or ours. After a configuration it is
// not known: then an overflow, the knob's confirmation, and the turn from 7FFF. 1 s after our last turn another overflow,
// for the knob: else its next turn would be taken as the way from our position to its own.
// (Until then each turn was FF, position 4000, 4001: from the 7FFF iDrive had by then that is 16383 back and one forth, so the
// selection went to the top of the list first. Car 2026-12-16.)
#ifndef NBT_REMOTE_CCS_HPP
#define NBT_REMOTE_CCS_HPP
#include <stdint.h>
#include <string.h>
#include <vector>

namespace ccs {

enum Key { kMenu = 1, kBack, kOption, kRadio, kMedia, kNav, kTel, kPush, kTiltUp, kTiltRight, kTiltDown, kTiltLeft, kTurnLeft, kTurnRight, kKeys };
struct Name { const char* token; int key; };
inline const Name* names() {   // the [[tokens]] of the page's script
    static const Name n[] = { { "IDRIVE_KEY_MENU", kMenu }, { "IDRIVE_KEY_BACK", kBack }, { "IDRIVE_KEY_OPTION", kOption },
        { "IDRIVE_KEY_RADIO", kRadio }, { "IDRIVE_KEY_MEDIA", kMedia }, { "IDRIVE_KEY_NAV", kNav }, { "IDRIVE_KEY_TEL", kTel },
        { "IDRIVE_KEY_PUSH", kPush }, { "IDRIVE_KEY_TILT_UP", kTiltUp }, { "IDRIVE_KEY_TILT_RIGHT", kTiltRight },
        { "IDRIVE_KEY_TILT_DOWN", kTiltDown }, { "IDRIVE_KEY_TILT_LEFT", kTiltLeft }, { "IDRIVE_KEY_TURN_LEFT", kTurnLeft },
        { "IDRIVE_KEY_TURN_RIGHT", kTurnRight }, { "IDRIVE_KEY_IS_PRESSED", 1 }, { "IDRIVE_KEY_IS_DEPRESSED", 0 }, { 0, 0 } };
    return n;
}
inline const char* keyName(int key) {
    static const char* const n[] = { "?", "MENU", "BACK", "OPTION", "RADIO", "MEDIA", "NAV", "TEL", "push", "tilt up", "tilt right",
                                     "tilt down", "tilt left", "turn left", "turn right" };
    return key > 0 && key < kKeys ? n[key] : n[0];
}
struct Out { uint16_t fkt; uint8_t d[7]; };
enum { kTurnEndMs = 1000, kMiddle = 0x7FFF, kConfirmMs = 400 };   // kConfirmMs: the confirmation not seen: taken as given

class Controller {
public:
    Controller() : counter_(0), turnCounter_(0), pos_(kMiddle), known_(false), asking_(false), turning_(false), pending_(0), lastTurn_(0), asked_(0) { memset(down_, 0, sizeof(down_)); }
    // a message of the real controller
    void seen(uint16_t fkt, const uint8_t d[7]) {
        if (d[2] == 0xFF) return;
        if (fkt == 0xC20) counter_ = d[2];
        else if (fkt == 0xC10) {
            turnCounter_ = d[2];
            if (d[6]) known_ = false;
            else if (!asking_) { pos_ = (uint16_t)(d[3] << 8 | d[4]); known_ = true; }
        }
    }
    // the knob has confirmed a configuration: ours, or one iDrive sent for itself
    void configured(long long now, std::vector<Out>* out) {
        if (!asking_) { known_ = false; return; }
        asking_ = false;
        known_ = true;
        pos_ = kMiddle;
        const int n = pending_;
        pending_ = 0;
        if (n) turn(n, now, out);
    }
    bool isDown(int key) const { return key > 0 && key < kKeys && down_[key]; }
    // a key down or up; nothing when it is so already
    void key(int key, bool down, std::vector<Out>* out) {
        if (key < kMenu || key > kTiltLeft || down_[key] == down) return;
        down_[key] = down;
        static const uint8_t tilt[] = { 1, 2, 4, 8 };
        Out o = { 0xC20, { 1, 0x1D, counter_ = next(counter_), (uint8_t)(down ? 1 : 0), 0, 0, 1 } };
        if (key <= kTel) o.d[6] = (uint8_t)(1 << (key - kMenu));
        else if (key == kPush) o.d[5] = 0x1E;
        else { o.d[5] = 0x1D; o.d[4] = down ? tilt[key - kTiltUp] : 0; }
        out->push_back(o);
    }
    // detents, clockwise positive
    void turn(int detents, long long now, std::vector<Out>* out) {
        if (!detents) return;
        turning_ = true;
        lastTurn_ = now;
        if (!known_) {
            pending_ += detents;
            if (!asking_) ask(now, out);
            return;
        }
        pos_ = (uint16_t)(pos_ + detents);
        out->push_back(position(0));
    }
    void tick(long long now, std::vector<Out>* out) {
        if (asking_ && now - asked_ >= kConfirmMs) configured(now, out);
        if (!turning_ || asking_ || now - lastTurn_ < kTurnEndMs) return;
        turning_ = false;
        ask(now, out);
    }
    bool turning() const { return turning_ || asking_; }
    static Out wake() { const Out o = { 0xC20, { 1, 0x1D, 0xFF, 3, 0, 0, 0 } }; return o; }   // iDrive drops the first message after its start
private:
    static uint8_t next(uint8_t c) { ++c; return c == 0xFF ? 0 : c; }
    Out position(uint8_t overflow) {
        turnCounter_ = next(turnCounter_);
        const Out o = { 0xC10, { 1, 0x1D, turnCounter_, (uint8_t)(pos_ >> 8), (uint8_t)pos_, 0x1E, overflow } };
        return o;
    }
    void ask(long long now, std::vector<Out>* out) {
        asking_ = true;
        known_ = false;
        asked_ = now;
        pos_ = kMiddle;
        out->push_back(position(1));
    }
    uint8_t counter_, turnCounter_;
    uint16_t pos_;                 // the last one iDrive has, while known_
    bool known_, asking_, turning_, down_[kKeys];
    int pending_;                  // detents that wait for the confirmation
    long long lastTurn_, asked_;
};

// The phone's page (CarPlay, Android Auto) in front: iDrive does not get MENU, BACK, the tilts and the push there, and
// nbt_knob takes keys only from the real controller ("ignored: not the controller's"). What it does with the driver's, ours
// do through the same ways: lines for the phone's program in input.fifo, the car icon's flag to leave for iDrive's menu.
enum Way { kToIdrive, kToPhone, kLeave, kBackOnPhone, kBackOnIdrive };
enum { kBackLongMs = 700 };   // nbt_knob's NBT_BACK_LONG_MS
// page: the phone's page is in front (with a phone or with its status); holdShows: "Hold BACK to open CarPlay / Android Auto"
// BACK waits for its release or for kBackLongMs, as iDrive would go back on the release of a long one too:
//   on the page: short to the phone (none there: to iDrive), long to iDrive; in iDrive: short to iDrive, long opens the page
inline Way wayOf(int key, bool page, bool phone, bool holdShows) {
    if (!page) return key == kBack && holdShows ? kBackOnIdrive : kToIdrive;
    if (key == kMenu) return kLeave;
    if (key == kBack) return phone ? kBackOnPhone : kLeave;
    return phone && key >= kPush && key <= kTiltLeft ? kToPhone : kToIdrive;
}
inline int phoneKey(int key) {   // Android key codes, as nbt_knob sends them (aa_keys.hpp)
    return key == kBack ? 4 : key == kPush ? 23 : key == kTiltUp ? 19 : key == kTiltDown ? 20 : key == kTiltLeft ? 21 : key == kTiltRight ? 22 : 0;
}

}   // namespace ccs
#endif
