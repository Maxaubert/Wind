// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#pragma once
// Zoomed and nothing happens: skip the tick's work, keep DWM's pace (audit 2026-12-24). Pure;
// tests/test_settle_policy.cpp.
//
// A transform session with a free pointer is a pure function of the pointer, the level and the tracker's
// news. When none of them changed, a full tick writes nothing and only costs CPU. The loop still wakes once
// per composite, so the first change runs a full tick in that same pass, no later than before.
namespace wind {
struct SettleInputs {
    bool eligible = false;   // the last full tick: transform engine, free pointer, no detached view, glide or pan
    bool activity = false;   // since the last pass: a message, a wake, a hold, the pointer, the level, tracker news
};
class SettleGate {
public:
    static constexpr unsigned long long kQuietMs = 250;   // full rate this long after the last activity
    static constexpr unsigned long long kFullMs  = 50;    // housekeeping: a full tick at least this often
    // True = run a full tick now.
    bool runTick(const SettleInputs& in, unsigned long long nowMs) {
        if (!in.eligible || in.activity || !started_) { quietSince_ = nowMs; started_ = true; }
        if (nowMs - quietSince_ < kQuietMs || nowMs - lastFull_ >= kFullMs) { lastFull_ = nowMs; return true; }
        return false;
    }
private:
    bool started_ = false;
    unsigned long long quietSince_ = 0, lastFull_ = 0;
};
}  // namespace wind
