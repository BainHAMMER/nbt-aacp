// The parking assistant over CarPlay / Android Auto: when its display is coming, when it is over, and the hold page's
// lines meanwhile (aa_entry_plugin.cpp; host test test_pdc_state_host.cpp).
//
// Car 2026-12-13 (F10, 6WB, two reverses in one drive, plugin log):
// - first reverse: iDrive opened the park display (activateMacroApplication(app=10, open=1)) 0.37 s BEFORE CDS
//   driving.gear said R (it said N first), and the CarPlay picture went only with the gear ("hidden at once
//   (reverse)"), so it was still drawn while the camera's picture started; that once the car showed "park systems
//   unavailable" (the cause is not proven: the system log no longer covered it). The other two reverses came with the
//   gear first and the display 30 ms later, without a warning. Now the display's opening hides the picture at once.
// - second reverse: R, N, P; neither PDCStatus 2 nor the display's close (open=0) came, so "on" never ended. The
//   hidden flag stayed: CarPlay sent no pictures, nbt_knob dropped every key as "page not on screen", and the
//   full-screen hold page kept MENU from iDrive until the engine went off. Now our page getting the focus ends it when
//   the gear is not R and it has been on for a while: iDrive is showing our page, so its park display is not.
#ifndef PDC_STATE_HPP
#define PDC_STATE_HPP

#include "oe_probe.hpp"

enum {
    kGearReverse = 2,        // CDS driving.gear '{"gear":2}' (car 2026-12-13: 1 N, 2 R, 3 P, 5 and up D)
    kPdcFocusMinMs = 2000,   // our focus this soon after "on" does not end it (the display may still be coming up)
    kLinesBackMs = 1000      // our page this long in front before its lines come back (the picture is up long before)
};

// the first number in a CDS value ('{"gear":2}', '{"PDCStatus":1}'), -1 if there is none
inline int carNumber(const char* text)
{
    if (!text)
        return -1;
    while (*text && (*text < '0' || *text > '9'))
        ++text;
    if (!*text)
        return -1;
    int n = 0;
    while (*text >= '0' && *text <= '9' && n < 100000)
        n = n * 10 + (*text++ - '0');
    return n;
}

// iDrive opening one of its camera displays: the picture has to go now, before the camera's picture starts. The park
// display always counts; the side view and night vision (the other two macro applications) when they open over our
// page. Car 2026-12-17: the side view opened over CarPlay at 942.631 and the picture stayed until 943.223 (the
// page-left check after 150 ms, then nbt_decoder's 400 ms), the cameras' picture cut out. (The applications are 10,
// 11, 12 on newer NBT builds and 12 to 14 on older ones such as B13322A: read from HmiMain3D, oe_probe.hpp.)
inline bool cameraDisplayOpening(int macroApp, bool open, const int apps[3], bool overOurPage)
{
    return open && (macroApp == apps[0] || (overOurPage && oeIsMacroApp(macroApp, apps)));
}

// our page got the focus while the parking assistant counts as on: over when the gear is not R (gear -1 = not known
// yet) and it has been on for kPdcFocusMinMs
inline bool pdcOverOnOurFocus(bool pdcOn, int gear, long long msSinceOn)
{
    return pdcOn && gear != kGearReverse && msSinceOn >= kPdcFocusMinMs;
}

// the same while our page keeps the focus (TargetPoll, every 250 ms). Car 2026-12-16: BACK in R brought our page back
// (still R: stays on), then N and P with no off and no new focus: the hold page without the picture, every key dropped,
// until the driver opened our page again 11 s later. Our page in front: the park display is not.
inline bool pdcOverInFront(bool pdcOn, bool ourPageFocused, int gear, long long msSinceOn)
{
    return ourPageFocused && pdcOverOnOurFocus(pdcOn, gear, msSinceOn);
}

// The hold page's lines (user 2026-12-17: "Device connected" flashed at R and at every return from the park display
// and the side view). nbt_decoder takes the picture off at R for 1 s and while a camera display is on, and shows it
// again some 20 ms after our page is back (docs/DECODER.md); what shows meanwhile is the hold page. Car 2026-12-17:
// the park display opened at 464.796, our page had lost the focus when the lines were looked at, so they stayed and
// were there when it came back at 475.641. So with a session they are off while R or a camera display lasts, while
// our page is not in front, and for its first second in front: the picture comes first. No session: as they are.
inline bool holdLinesOff(bool session, bool ourPageFocused, bool pdcOn, int gear, long long msFocused)
{
    return session && (pdcOn || gear == kGearReverse || !ourPageFocused || msFocused < kLinesBackMs);
}

#endif
