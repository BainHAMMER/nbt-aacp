// Host test of pdc_state.hpp with the event order of the car log of 2026-12-13 (F10, two reverses in one drive):
//   g++ -Wall -Wextra -Isrc/idrive src/idrive/test_pdc_state_host.cpp && ./a.out
// The model below is the plugin's use of it: the picture hidden by the park display's opening, PDCStatus 1 / 2, the
// decoder's own rule (gear R hides at once), our page getting the focus, and the hold page's lines.
#include <stdio.h>
#include "pdc_state.hpp"

static int g_fail = 0, g_checks = 0;
static void check(bool ok, const char* what)
{
    ++g_checks;
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        ++g_fail;
}

static const int kApps[3] = {10, 11, 12};   // the park display, side view, night vision (newer NBT builds)

struct Car {
    bool early;            // the park display's opening counts (the fix); false = the code before 2026-12-13
    bool cameras;          // so do the side view and night vision over our page (2026-12-17); false = the code before
    bool focusEnds;        // our focus can end it (the fix)
    bool pollEnds;         // TargetPoll can end it while our page keeps the focus (2026-12-16)
    bool focused;          // our page has the focus (holdFocused)
    long long focusAt;     // its last focus change (Entry::lastFocusMs), -1: never opened
    bool savedHold;        // a camera display opened over our page (g_oeMacroSavedHold)
    bool on;               // the plugin's g_pdcActive
    long long onMs;
    int gear;
    bool hidden;           // picture hidden / keys not forwarded
    long long hiddenAt;
    int linesRule;         // the hold page's lines: 0 as before 2026-12-17, 1 that morning's rule (64fc3ffb), 2 today's
    bool session;          // a CarPlay / Android Auto session runs
    bool linesOff;         // the hold page's lines are off
    explicit Car(bool fixed)
        : early(fixed), cameras(fixed), focusEnds(fixed), pollEnds(fixed), focused(false), focusAt(-1), savedHold(false),
          on(false), onMs(0), gear(-1), hidden(false), hiddenAt(-1), linesRule(fixed ? 2 : 0), session(true),
          linesOff(false) {}
    void hide(long long t) { if (!hidden) { hidden = true; hiddenAt = t; } }
    void pdcOn(long long t) { if (!on) onMs = t; on = true; hide(t); }
    void lines(long long t)   // Entry::holdLines
    {
        if (linesRule == 1)
            linesOff = session && (on || gear == kGearReverse) && (linesOff || focused);
        else if (linesRule == 2 && focusAt >= 0)
            linesOff = holdLinesOff(session, focused, on, gear, t - focusAt);
    }
    void gearIs(long long t, int g)   // nbt_decoder: R hides at once; onGear posts the lines' change
    {
        if (g >= 0) gear = g;
        if (g == kGearReverse) { hide(t); lines(t); }
    }
    void blur(long long t) { focused = false; focusAt = t; if (linesRule == 2) lines(t); }
    // the hook: opening, then iDrive's own call (its display takes the focus from our page), then the lines; closing
    // after it opened over our page: straight back to our page
    void display(long long t, int app, bool open)
    {
        if (open) {
            savedHold = focused;
            if (early && cameraDisplayOpening(app, open, kApps, cameras && savedHold)) pdcOn(t);
            if (focused) blur(t);
            lines(t);
        } else if (savedHold) {
            savedHold = on = false;
            focus(t);
        }
    }
    void pdc(long long t, int st) { if (st == 1) pdcOn(t); else if (st == 2) on = false; }
    void focus(long long t)
    {
        focused = true;
        focusAt = t;
        if (focusEnds && pdcOverOnOurFocus(on, gear, t - onMs))
            on = false;
        lines(t);
        if (!on)
            hidden = false;   // holdView: the hidden flag goes unless the parking assistant is on
    }
    void poll(long long t)   // TargetPoll, every 250 ms
    {
        if (pollEnds && pdcOverInFront(on, focused, gear, t - onMs))
            on = hidden = false;
        lines(t);
    }
};

int main()
{
    check(carNumber("{\"gear\":2}") == 2 && carNumber("{\"PDCStatus\":1}") == 1 && carNumber("{\"gear\":15}") == 15,
          "carNumber reads the CDS values");
    check(carNumber("") == -1 && carNumber("{\"error\":}") == -1 && carNumber(0) == -1, "carNumber: no number = -1");
    const int old[3] = {12, 13, 14};
    check(cameraDisplayOpening(10, true, kApps, false) && !cameraDisplayOpening(10, false, kApps, true),
          "the park display (app 10) opening counts wherever it opens, closing not");
    check(cameraDisplayOpening(11, true, kApps, true) && cameraDisplayOpening(12, true, kApps, true) &&
          !cameraDisplayOpening(11, true, kApps, false) && !cameraDisplayOpening(12, true, kApps, false) &&
          !cameraDisplayOpening(1, true, kApps, true),
          "the side view (11) and night vision (12) count over our page only, multimedia (1) never");
    check(cameraDisplayOpening(12, true, old, false) && cameraDisplayOpening(13, true, old, true) &&
          !cameraDisplayOpening(13, true, old, false) && !cameraDisplayOpening(10, true, old, true),
          "older firmware (B13322A): park display 12, side view 13 over our page; app 10 is none of them");

    // first reverse, plugin log 3041.631 ff.: N, the park display opens, then R, then PDCStatus 1 after 1.1 s
    for (int fixed = 0; fixed <= 1; ++fixed) {
        Car c(fixed != 0);
        c.gearIs(3041631, 1);
        c.display(3041765, 10, true);
        c.gearIs(3042132, kGearReverse);
        c.pdc(3042857, 1);
        if (fixed)
            check(c.hiddenAt == 3041765, "first reverse: the picture goes when the park display opens (3041.765), 0.37 s before the car says R");
        else
            check(c.hiddenAt == 3042132, "first reverse, code before: the picture went only with R (3042.132), after the display had opened");
    }

    // second reverse, 3395.315 ff.: R, display, PDCStatus 1; N, P; no PDCStatus 2, no close; our page's focus at 3667.007
    for (int fixed = 0; fixed <= 1; ++fixed) {
        Car c(fixed != 0);
        c.gearIs(3395315, kGearReverse);
        c.display(3395351, 10, true);
        c.pdc(3395449, 1);
        c.gearIs(3419709, 1);
        c.gearIs(3420509, 3);
        c.focus(3667007);
        if (fixed)
            check(!c.on && !c.hidden, "R, N, P without an off: our page's focus in P ends it, picture and keys back");
        else
            check(c.on && c.hidden, "R, N, P without an off, code before: still on after 4 minutes, picture and keys blocked (the freeze)");
    }

    // car 2026-12-16 (plugin log 401.789 ff.): N, the park display opens, R; BACK in R brings our page back (focus at
    // 405.966, still R: stays hidden); N at 411.175, P at 412.030; no PDCStatus 2 and no new focus until the driver
    // opened our page again at 422.073: until then the hold page without the picture, every key dropped
    for (int fixed = 0; fixed <= 1; ++fixed) {
        Car c(true);
        c.pollEnds = fixed != 0;
        c.gearIs(401789, 1);
        c.display(401934, 10, true);
        c.pdc(402022, 1);
        c.gearIs(402283, kGearReverse);
        c.focus(405966);
        c.poll(406216);
        const bool inR = c.on && c.hidden;
        c.gearIs(411175, 1);
        c.poll(411216);
        if (fixed)
            check(inR && !c.on && !c.hidden, "BACK in R, then N with our page in front: the picture back at the next poll");
        else
            check(c.on && c.hidden, "BACK in R, then N, code before: hidden until our page's next focus (422.073)");
    }
    {   // R, then forward with the park display still in front (our page not focused): stays on
        Car c(true);
        c.gearIs(1000, kGearReverse);
        c.display(1030, 10, true);
        c.pdc(1100, 1);
        c.gearIs(5000, 5);
        c.poll(9000);
        check(c.on && c.hidden, "R then D with the park display in front: the poll leaves it on");
    }
    {   // still in reverse: our page getting the focus does not end it
        Car c(true);
        c.gearIs(1000, kGearReverse);
        c.display(1030, 10, true);
        c.pdc(1100, 1);
        c.focus(60000);
        check(c.on && c.hidden, "focus while the gear is R: stays on, picture stays hidden");
    }
    {   // a focus right after the display opened (the display still coming up) does not end it
        Car c(true);
        c.gearIs(1000, 1);
        c.display(1100, 10, true);
        c.focus(1100 + kPdcFocusMinMs - 1);
        check(c.on && c.hidden, "focus within 2 s of on, gear N: stays on");
        c.focus(1100 + kPdcFocusMinMs);
        check(!c.on && !c.hidden, "focus 2 s after on, gear N: over");
    }
    {   // gear never reported: a focus after 2 s ends it (iDrive is showing our page)
        Car c(true);
        c.pdc(500, 1);
        c.focus(10000);
        check(!c.on && !c.hidden, "gear not known: our focus after 2 s ends it");
    }
    {   // the normal end: PDCStatus 2, then our focus (3117.741 ff.)
        Car c(true);
        c.gearIs(3071831, kGearReverse);
        c.display(3071900, 10, true);
        c.pdc(3072000, 1);
        c.gearIs(3087276, 5);
        c.pdc(3117793, 2);
        c.focus(3117800);
        check(!c.on && !c.hidden, "PDCStatus 2 then our focus: picture back as before");
    }
    {   // no parking assistant at all: the focus shows the picture, nothing else changes
        Car c(true);
        c.gearIs(100, 5);
        c.focus(200);
        check(!c.on && !c.hidden, "no parking assistant: focus shows the picture");
    }

    // The hold page's lines (2026-12-17). Car 2026-12-16, plugin log 422.085 ff.: our page in front with the picture, P,
    // N, R without the park display; nbt_decoder hid the picture 424.534 to 425.537 and the system log has no camera
    // window then: "Device connected" was what showed for that second (the flash at R)
    long long hiddenAt[2];
    for (int fixed = 0; fixed <= 1; ++fixed) {
        Car c(true);
        c.linesRule = fixed ? 2 : 0;
        c.gearIs(412030, 3);
        c.focus(422085);
        c.gearIs(424030, 1);
        c.gearIs(424531, kGearReverse);
        hiddenAt[fixed] = c.hiddenAt;
        if (!fixed) {
            check(!c.linesOff, "R, our page in front, code before: its lines over the second without the picture");
            continue;
        }
        const bool atR = c.linesOff;
        c.poll(424781);
        const bool inR = c.linesOff;
        c.gearIs(428881, 1);
        c.poll(429131);
        check(atR && inR && !c.linesOff, "R, our page in front: its lines go with R, stay while R, back at the poll after");
    }
    check(hiddenAt[0] == 424531 && hiddenAt[1] == 424531, "the picture goes at R as before: the lines change nothing in it");
    {   // first reverse, plugin log 401.789 ff.: the park display opens with our page in front (picture off 401.953, BMW's
        // camera window visible only at 00:06:43 in the system log), R, BACK in R (405.966), N (411.175)
        Car c(true);
        c.focus(400000);
        c.gearIs(401789, 1);
        c.display(401934, 10, true);
        const bool atDisplay = c.linesOff && c.hiddenAt == 401934;
        c.pdc(402022, 1);
        c.gearIs(402283, kGearReverse);
        c.focus(405966);
        c.poll(406216);
        const bool backInR = c.linesOff;
        c.gearIs(411175, 1);
        c.poll(411216);
        check(atDisplay && backInR && !c.linesOff && !c.hidden,
              "park display opening: the lines go with the picture, stay with BACK in R, back with the picture at N");
    }
    {   // later reverse from D (plugin log of 2026-12-15, 2938.183 ff.): R first, the display 37 ms later
        Car c(true);
        c.focus(2900000);
        c.gearIs(2937000, 5);
        c.gearIs(2938183, kGearReverse);
        const bool atR = c.linesOff;
        c.display(2938220, 10, true);
        check(atR && c.linesOff, "R from D: the lines go with R, the display changes nothing more");
    }
    {   // no session: no picture to lose, the page ("Connect phone via USB") stays as it is
        Car c(true);
        c.session = false;
        c.focus(100);
        c.gearIs(200, kGearReverse);
        c.display(230, 10, true);
        c.poll(450);
        check(!c.linesOff, "no session: R and the park display leave the hold page's lines");
    }
    {   // our page never opened: nothing of it is touched
        Car c(true);
        c.gearIs(100, 5);
        c.gearIs(200, kGearReverse);
        c.poll(450);
        check(!c.linesOff, "our page never opened: its lines are left alone");
    }

    // Car 2026-12-17 (f10test29, plugin log 464.680 ff.): our page in front; N, the park display opens (464.796) and takes
    // the focus (464.802), R, PDCStatus 1, N, P; the display closes at 475.632 and the hook goes straight back to our
    // page (475.641). The log has no "lines off" at the opening: "Device connected" was on the page as it came back
    for (int rule = 1; rule <= 2; ++rule) {
        Car c(true);
        c.linesRule = rule;
        c.focus(415000);
        c.poll(420000);
        c.gearIs(464680, 1);
        c.display(464796, 10, true);
        const bool atOpening = c.linesOff;
        c.gearIs(465178, kGearReverse);
        c.pdc(465866, 1);
        c.gearIs(468923, 1);
        c.gearIs(469826, 3);
        c.display(475632, 10, false);
        const bool atReturn = c.linesOff;
        c.poll(475882);
        const bool soonAfter = c.linesOff;
        c.poll(476632);
        if (rule == 1)
            check(!atOpening && !atReturn && !c.hidden, "park display over our page, this morning's rule: the lines stay and show at the return");
        else
            check(atOpening && atReturn && soonAfter && !c.linesOff && !c.hidden,
                  "park display over our page: its lines go at the opening, stay off for the first second back, then return");
    }
    // the same day, 942.631 ff.: the side view opens over our page; the picture went only at 943.223 (page-left check,
    // then nbt_decoder's 400 ms) and the cameras' picture cut out. BACK at 953.486, our page back at 953.646
    for (int fixed = 0; fixed <= 1; ++fixed) {
        Car c(true);
        c.cameras = fixed != 0;
        c.focus(900000);
        c.poll(905000);
        c.display(942631, 11, true);
        const long long at = c.hiddenAt;
        c.focus(953646);
        const bool back = !c.on && !c.hidden && c.linesOff;
        c.poll(954700);
        if (fixed)
            check(at == 942631 && back && !c.linesOff, "side view over our page: the picture goes as it opens; BACK: picture back, the lines a second later");
        else
            check(at == -1, "side view over our page, code before: its opening hides nothing (the picture stayed 0.59 s)");
    }
    {   // the side view opened and left again within 2 s: over at the poll after 2 s (as the park display)
        Car c(true);
        c.focus(1000);
        c.display(5000, 11, true);
        c.focus(5800);
        const bool early = c.on && c.hidden;
        c.poll(6050);
        const bool still = c.on && c.hidden;
        c.poll(5000 + kPdcFocusMinMs);
        check(early && still && !c.on && !c.hidden, "side view left within 2 s: the picture back at the poll 2 s after it opened");
    }
    {   // the side view over one of iDrive's own pages: our picture is not up, nothing to do
        Car c(true);
        c.focus(1000);
        c.blur(2000);
        c.hide(2150);
        c.display(5000, 11, true);
        check(!c.on && c.hiddenAt == 2150, "side view over iDrive's own page: nothing changes");
    }
    {   // any way back to our page with a session: the picture first, the lines only if it stays away
        Car c(true);
        c.focus(1000);
        c.poll(2500);
        const bool shown = !c.linesOff;
        c.blur(3000);
        const bool away = c.linesOff;
        c.focus(9000);
        c.poll(9250);
        const bool first = c.linesOff;
        c.poll(10000);
        check(shown && away && first && !c.linesOff, "back on our page with a session: no lines for the first second");
        c.session = false;
        c.blur(20000);
        c.focus(30000);
        check(!c.linesOff, "no session: the page comes with its lines");
    }

    printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
