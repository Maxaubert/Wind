// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#pragma once
// Hand-over between the real pointer and Wind's own (Mouse tracking = Wind, audit 2026-12-24). Pure;
// tests/test_pointer_handover.cpp.
//
// The real pointer is hidden and given back by a worker (a cursor scheme reload, 8 to 90 ms), and the
// sprite shows one composite after it is asked to. Swapping both in one tick left 1 to 3 frames with no
// pointer in 31 of 44 zooms. So the two overlap: near 1x they sit on the same pixels.
namespace wind {
class PointerHandover {
public:
    static constexpr int    kOverlapTicks  = 2;      // ticks both are up before one goes
    static constexpr double kOverlapLevel  = 1.25;   // above this they no longer cover each other: swap at once
    static constexpr unsigned long long kGiveBackLimitMs = 500;   // a wedged worker must not keep the sprite

    // Zoom-in: call each tick the sprite is drawn while the real pointer is still up. True = hide it now.
    bool hideRealNow(double level) {
        leaving_ = false;
        if (level > kOverlapLevel || ++shownTicks_ > kOverlapTicks) { shownTicks_ = 0; return true; }
        return false;
    }
    // Zoom-out: the real pointer was asked back; the sprite stays until giveBackDone().
    void beginGiveBack(unsigned long long nowMs) { leaving_ = true; sinceMs_ = nowMs; restoredTicks_ = 0; shownTicks_ = 0; }
    // Call each idle tick while givingBack(). True once = hide the sprite.
    bool giveBackDone(bool restored, unsigned long long nowMs) {
        if (!leaving_) return false;
        if (restored) ++restoredTicks_;
        if (restoredTicks_ > kOverlapTicks || nowMs - sinceMs_ >= kGiveBackLimitMs) { leaving_ = false; return true; }
        return false;
    }
    bool givingBack() const { return leaving_; }
    void reset() { leaving_ = false; shownTicks_ = 0; restoredTicks_ = 0; }
private:
    bool leaving_ = false;
    int  shownTicks_ = 0, restoredTicks_ = 0;
    unsigned long long sinceMs_ = 0;
};
}  // namespace wind
