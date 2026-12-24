// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#pragma once
// Caret and keyboard-focus watcher (issue #276). One thread owns every accessibility call:
// WinEvents (out of context), GetGUIThreadInfo, and UI Automation on a COM MTA. The tick thread only
// flips setActive() and copies snapshot(); it never waits on UIA. See the spec, section 4.2.
#include "view_target.h"
#include <atomic>
#include <mutex>
#include <thread>
namespace wind {
class FocusTracker {
public:
    ~FocusTracker() { stop(); }
    // wantTracking: caret or focus following is on, so UI Automation is set up at launch. When false
    // it waits for the first activation (following switched on later).
    bool start(bool wantTracking);
    void stop();
    // wantJava: Java apps may be read through the Java Access Bridge (trackJava, #515); when false the
    // bridge DLL is never loaded.
    void setActive(bool on, bool wantCaret, bool wantFocus, bool wantJava, bool log);
    // Caret poll rate (caret_poll.h). Call every tick while active; only a change reaches the tracker thread.
    void setFastPoll(bool fast);
    TrackSnapshot snapshot() const { std::lock_guard<std::mutex> g(mu_); return snap_; }
    // A shell panel is open (#283, #492, #569): an input panel (emoji picker Win+., clipboard Win+V,
    // touch keyboard) or the taskbar keyboard layout menu (explorer's input switcher). See shell_panel.h.
    // Watched always, independent of setActive: a Wind (sprite) session moves its sprite to band 2 then (#645).
    bool shellPanelOpen() const { return panelOpen_.load(); }
private:
    void run();
    friend struct FocusTrackImpl;
    friend class FocusHandler;
    friend struct FocusRun;     // run()'s state and steps (focus_track.cpp)
    std::thread th_;
    std::atomic<unsigned long> tid_{0};
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> active_{false}, wantCaret_{false}, wantFocus_{false}, wantJava_{false}, log_{false};
    std::atomic<bool> fastPoll_{true};
    bool wantTracking_ = true;   // written before the thread starts
    std::atomic<bool> panelOpen_{false};
    std::atomic<void*> panelHwnd_{nullptr};
    mutable std::mutex mu_;
    TrackSnapshot snap_;
    unsigned seq_ = 0;
    // false when it was a repeat of snap_ (TrackPublishIsRepeat; missed bypasses that)
    bool publish(TrackKind k, double l, double t, double r, double b, const char* src, bool missed);
};
}  // namespace wind
