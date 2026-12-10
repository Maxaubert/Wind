// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#pragma once
// Swallow ledger (pure, no <windows.h>; tests/test_swallow_ledger.cpp). The LL hooks swallow a
// button/key DOWN only when a bind matches, and must then swallow exactly its matching UP so the
// system's down/up view stays balanced. One slot per key or button. ATOMIC: the hook thread, the
// tick thread (setKeys / setButtons) and teardown (stop()) all touch it.
#include <atomic>
#include <cstddef>
namespace wind {
template <size_t N>
class SwallowLedger {
public:
    // A DOWN was swallowed: its UP must be too. Out-of-range ids are ignored.
    void markDown(size_t i) { if (i < N) s_[i].store(true, std::memory_order_relaxed); }
    // An UP arrived: true iff its DOWN was swallowed (the record is consumed either way).
    bool consumeUp(size_t i) { return i < N && s_[i].exchange(false, std::memory_order_relaxed); }
    // Hook UP path (#631): consumes the record and swallows only if we swallowed its DOWN AND the
    // OS does not currently hold the input down (GetAsyncKeyState pre-event state inside an LL
    // hook). When Windows timed out the hook on DOWN (letting DOWN reach the OS while the hook
    // still finished late and marked the ledger) or the input was already stranded down, letting
    // the UP pass through clears the OS state instead of trapping it.
    bool consumeUp(size_t i, bool systemHeld) { return consumeUp(i) && !systemHeld; }
    // Auto-repeat of a held key: still swallowed iff the first DOWN was.
    bool isSet(size_t i) const { return i < N && s_[i].load(std::memory_order_relaxed); }
    void clear(size_t i) { if (i < N) s_[i].store(false, std::memory_order_relaxed); }
    void clearAll() { for (size_t i = 0; i < N; ++i) s_[i].store(false, std::memory_order_relaxed); }
private:
    std::atomic<bool> s_[N] = {};
};
}
