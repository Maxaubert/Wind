// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#pragma once
// src/track/caret_poll.h - how often the tracker asks for the caret when no event reports it.
//
// Pure. StepViewOwner follows a caret only within kKeyDrivenMs of a key, so a fast poll is of use
// only then. The slow poll never stops: it keeps the last caret current, so a scroll is not taken
// for typing at the next key.
#include "view_target.h"
namespace wind {
inline constexpr unsigned kCaretPollFastMs = 16, kCaretPollSlowMs = 100;
inline constexpr double kCaretPollFastTailMs = 500.0;   // past kKeyDrivenMs

inline bool CaretPollFast(double msSinceKey) { return msSinceKey <= kKeyDrivenMs + kCaretPollFastTailMs; }
// The poll interval; 0 = no timer.
inline unsigned CaretPollMs(bool active, bool wantCaret, bool fast) {
    if (!active || !wantCaret) return 0;
    return fast ? kCaretPollFastMs : kCaretPollSlowMs;
}
}  // namespace wind
