// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include <cmath>
#include "doctest.h"
#include "pointer_binds.h"
#include "zoom_controller.h"
using namespace wind;

TEST_CASE("a click bind matches only with its modifiers held; extra modifiers are fine") {
    const ButtonSlot s[4] = { { 3, kModCtrl | kModAlt, 1 }, { 0, 0, 1 }, { 2, 0, 2 }, { 0, 0, 2 } };
    CHECK(PickButtonSlot(s, 4, 3, kModCtrl | kModAlt) == 0);
    CHECK(PickButtonSlot(s, 4, 3, kModCtrl | kModAlt | kModShift) == 0);
    CHECK(PickButtonSlot(s, 4, 3, kModCtrl) == -1);      // Ctrl+click stays the app's
    CHECK(PickButtonSlot(s, 4, 3, 0) == -1);             // a plain click stays the app's
    CHECK(PickButtonSlot(s, 4, 4, kModCtrl | kModAlt) == -1);   // right button: not bound
    CHECK(PickButtonSlot(s, 4, 2, 0) == 2);              // side button alone, as always
}
TEST_CASE("the more specific bind wins when two slots share a button") {
    const ButtonSlot s[2] = { { 3, kModCtrl | kModAlt, 1 }, { 3, kModCtrl | kModAlt | kModShift, 2 } };
    CHECK(PickButtonSlot(s, 2, 3, kModCtrl | kModAlt) == 0);
    CHECK(PickButtonSlot(s, 2, 3, kModCtrl | kModAlt | kModShift) == 1);
}
TEST_CASE("ButtonVk maps Wind button ids 1..5 to Win32 physical mouse VKs (#631)") {
    CHECK(ButtonVk(1) == 0x05);   // VK_XBUTTON1
    CHECK(ButtonVk(2) == 0x06);   // VK_XBUTTON2
    CHECK(ButtonVk(3) == 0x01);   // VK_LBUTTON
    CHECK(ButtonVk(4) == 0x02);   // VK_RBUTTON
    CHECK(ButtonVk(5) == 0x04);   // VK_MBUTTON
    CHECK(ButtonVk(0) == 0);
    CHECK(ButtonVk(6) == 0);      // wheel up has no VK
    CHECK(ButtonVk(-1) == 0);
}

TEST_CASE("the mask keystroke is needed only with Alt or Win held") {
    CHECK(NeedsMaskKey(kModAlt));
    CHECK(NeedsMaskKey(kModWin | kModShift));
    CHECK_FALSE(NeedsMaskKey(kModCtrl | kModShift));
    CHECK_FALSE(NeedsMaskKey(0));
}
TEST_CASE("wheel deltas become whole steps, fractions carry, both directions") {
    WheelAccum w;
    CHECK(w.add(120) == 1);
    CHECK(w.add(-240) == -2);
    CHECK(w.add(40) == 0); CHECK(w.add(40) == 0); CHECK(w.add(40) == 1);   // hi-res wheel
    CHECK(w.acc == 0);
    CHECK(w.add(-130) == -1); CHECK(w.acc == -10);
    w.reset(); CHECK(w.acc == 0);
}
TEST_CASE("wheel steps glide the level to a target, x(1+step) per notch, clamped") {
    ZoomController z(1.0, 10.0);
    z.stepTarget(1, 0.25);
    CHECK(z.hasTarget());
    for (int i = 0; i < 200; ++i) z.tick(0.007);        // ~1.4 s
    CHECK(z.level() == doctest::Approx(1.25).epsilon(0.001));
    CHECK_FALSE(z.hasTarget());
    z.stepTarget(2, 0.25); z.stepTarget(1, 0.25);       // fast scrolling stacks on the TARGET
    for (int i = 0; i < 200; ++i) z.tick(0.007);
    CHECK(z.level() == doctest::Approx(1.25 * 1.25 * 1.25 * 1.25).epsilon(0.001));
    z.stepTarget(-50, 0.25);                             // clamped at the floor
    for (int i = 0; i < 300; ++i) z.tick(0.007);
    CHECK(z.level() == doctest::Approx(1.0));
    z.stepTarget(50, 0.25);                              // and at the ceiling
    for (int i = 0; i < 300; ++i) z.tick(0.007);
    CHECK(z.level() == doctest::Approx(10.0));
}
TEST_CASE("the glide is smooth: the first tick moves part of the way, not the whole step") {
    ZoomController z(1.0, 10.0);
    z.stepTarget(1, 1.0);                                // target 2.0
    z.tick(0.007);
    CHECK(z.level() > 1.0); CHECK(z.level() < 1.3);
}
TEST_CASE("the wheel glide eases in from rest, ~95% of a notch in 0.25 s, never past the target") {
    // A spring, not a first-order glide: the first frame moves a sliver (the exponential it replaced
    // moved +8.4% of the log step at 7 ms), then it reaches ~95% at 250 ms and settles on the target.
    ZoomController z(1.0, 10.0);
    z.stepTarget(1, 1.0);                                // target 2.0
    z.tick(0.007);
    CHECK(std::log(z.level()) / std::log(2.0) < 0.02);   // under 2% of the notch on the first frame
    double prev = z.level(), t = 0.007;
    bool past95 = false;
    while (t < 0.25 - 1e-9) {
        z.tick(0.007); t += 0.007;
        CHECK(z.level() >= prev);                        // monotonic
        CHECK(z.level() <= 2.0 + 1e-9);                  // no overshoot
        prev = z.level();
    }
    past95 = std::log(z.level()) / std::log(2.0) > 0.93;
    CHECK(past95);
    for (int i = 0; i < 200; ++i) z.tick(0.007);
    CHECK(z.level() == doctest::Approx(2.0));
    CHECK_FALSE(z.hasTarget());
}
TEST_CASE("notches in a row keep the glide's speed: no restart from rest per notch") {
    ZoomController a(1.0, 10.0);
    a.stepTarget(1, 0.25);
    for (int i = 0; i < 10; ++i) a.tick(0.007);
    const double at = a.level();                         // 70 ms in, still gliding
    a.stepTarget(1, 0.25);                               // a second notch: target 1.25^2
    ZoomController fresh(1.0, 10.0);                     // the same level and target, from rest
    fresh.setLevel(at); fresh.stepTarget(1, 1.25 * 1.25 / at - 1.0);
    a.tick(0.007); fresh.tick(0.007);
    // Carrying its speed, the continuing glide moves further this frame than one starting from rest.
    CHECK(std::log(a.level() / at) > 2.0 * std::log(fresh.level() / at));
}
TEST_CASE("a wheel notch zooms as far as holding does in 0.1 s at the same speed slider") {
    // hold rate = speed x 2.5 doublings/s, so a notch = 2^(speed x 0.25)
    CHECK(WheelNotchStep(1.0) == doctest::Approx(0.18921).epsilon(0.001));   // x1.19
    CHECK(WheelNotchStep(2.7) == doctest::Approx(0.59587).epsilon(0.001));   // x1.60
    CHECK(WheelNotchStep(4.0) == doctest::Approx(1.0));                      // x2 at the top
    ZoomController z(1.0, 100.0);
    z.setProfile(2.0, 0.5, false, 3.0, 0.6);             // in fast, out slow
    z.wheelNotches(2);
    for (int i = 0; i < 300; ++i) z.tick(0.007);
    CHECK(z.level() == doctest::Approx(std::pow(2.0, 2 * 2.0 * 0.25)).epsilon(0.001));   // 2 notches x 0.5 doublings = 2x
    const double before = z.level();
    z.wheelNotches(-2);                                   // down uses the OUT speed
    for (int i = 0; i < 300; ++i) z.tick(0.007);
    CHECK(z.level() == doctest::Approx(before / std::pow(1.0 + WheelNotchStep(0.5), 2)).epsilon(0.001));
}
TEST_CASE("wheelZoomSpeed scales how far a notch zooms, relative to the hold speed") {
    ZoomController z(1.0, 100.0);
    z.setProfile(2.0, 2.0, false, 3.0, 0.6);
    z.setWheelSpeed(0.5);                                // half of 0.1 s of holding per notch
    z.wheelNotches(2);
    for (int i = 0; i < 300; ++i) z.tick(0.007);
    CHECK(z.level() == doctest::Approx(std::pow(2.0, 2 * 2.0 * 0.25 * 0.5)).epsilon(0.001));
    CHECK(WheelNotchStep(2.0 * 0.5) == doctest::Approx(WheelNotchStep(1.0)));
}
TEST_CASE("holding a zoom key takes over from a wheel glide at once") {
    ZoomController z(1.0, 10.0);
    z.stepTarget(3, 0.25);
    z.tick(0.007);
    z.setDirection(ZoomDir::Out);
    z.tick(0.007);
    CHECK_FALSE(z.hasTarget());
}

// ---- #318: wheel up / down as zoom binds ----
TEST_CASE("a wheel notch matches the slot of its direction, with its modifiers only (#318)") {
    const ButtonSlot s[4] = { { 6, kModCtrl, 1 }, { 0, 0, 1 }, { 7, kModCtrl, 2 }, { 0, 0, 2 } };
    CHECK(PickButtonSlot(s, 4, WheelCode(120), kModCtrl) == 0);
    CHECK(PickButtonSlot(s, 4, WheelCode(-120), kModCtrl) == 2);
    CHECK(PickButtonSlot(s, 4, WheelCode(120), 0) == -1);              // plain scrolling is untouched
    CHECK(PickButtonSlot(s, 4, WheelCode(120), kModAlt) == -1);        // wrong modifier
    CHECK(PickButtonSlot(s, 4, WheelCode(120), kModCtrl | kModAlt) == 0);   // extras are fine
    CHECK(WheelCode(0) == 0);
    CHECK(WheelCode(1) == 6); CHECK(WheelCode(-1) == 7);
}
TEST_CASE("DecideWheel: one step per notch, direction from the slot, plain scroll never claimed (#318)") {
    WheelAccum a;
    WheelDecision d = DecideWheel(a, 120, kModCtrl, 1, 0);             // wheel up bound to Zoom in
    CHECK(d.claimed); CHECK(d.zoomSteps == 1);
    d = DecideWheel(a, 240, kModCtrl, 1, 0);                           // two notches in one event
    CHECK(d.zoomSteps == 2);
    d = DecideWheel(a, -120, kModCtrl, 2, 0);                          // wheel down bound to Zoom out
    CHECK(d.claimed); CHECK(d.zoomSteps == -1);
    d = DecideWheel(a, 120, kModCtrl, 2, 0);                           // wheel up bound to Zoom OUT
    CHECK(d.claimed); CHECK(d.zoomSteps == -1);
    d = DecideWheel(a, 120, 0, 0, 0);                                  // no slot, no legacy mods
    CHECK_FALSE(d.claimed); CHECK(d.zoomSteps == 0);
}
TEST_CASE("DecideWheel: high-resolution wheels carry fractions and a stray gesture resets them (#318)") {
    WheelAccum a;
    CHECK(DecideWheel(a, 40, kModAlt, 1, 0).zoomSteps == 0);
    CHECK(DecideWheel(a, 40, kModAlt, 1, 0).zoomSteps == 0);
    CHECK(DecideWheel(a, 40, kModAlt, 1, 0).zoomSteps == 1);
    DecideWheel(a, 40, kModAlt, 1, 0);
    DecideWheel(a, 40, 0, 0, 0);                                       // modifier released: reset
    CHECK(a.acc == 0);
    CHECK(DecideWheel(a, 80, kModAlt, 1, 0).zoomSteps == 0);           // starts from zero again
}
TEST_CASE("DecideWheel: the legacy zoomWheelMods form zooms by the wheel's own direction (#318)") {
    WheelAccum a;
    WheelDecision d = DecideWheel(a, 120, kModAlt, 0, kModAlt);
    CHECK(d.claimed); CHECK(d.zoomSteps == 1);
    d = DecideWheel(a, -120, kModAlt, 0, kModAlt);
    CHECK(d.claimed); CHECK(d.zoomSteps == -1);
    d = DecideWheel(a, 120, kModCtrl, 0, kModAlt);                     // legacy mods not held
    CHECK_FALSE(d.claimed);
    d = DecideWheel(a, -120, kModAlt, 2, kModAlt);                     // a slot match wins over legacy
    CHECK(d.zoomSteps == -1);
}
