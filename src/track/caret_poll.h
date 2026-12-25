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
// The system-wide "something moved" event hook is wanted only while the fast poll is: it fires for every
// moving window and caret on the desktop, and a caret is only followed near a key. The slow poll finds
// the rest (audit 2026-12-24).
inline bool CaretMoveHookWanted(bool active, bool wantCaret, bool fast) {
    return CaretPollMs(active, wantCaret, fast) == kCaretPollFastMs;
}
// May a backstop poll reuse the focused element it found last time? Only for the same focus change and
// foreground window, and never longer than this: some apps move the focus without telling anyone.
inline constexpr unsigned long long kHeldFocusMs = 1000;
inline bool HeldFocusUsable(bool fromPoll, bool sameFocus, bool sameWindow, unsigned long long ageMs) {
    return fromPoll && sameFocus && sameWindow && ageMs < kHeldFocusMs;
}
}  // namespace wind
