// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#pragma once
#include <atomic>
#include <cstdint>
namespace wind {
// Holds input state shared between the hook/raw-input callbacks and the tick thread.
struct InputState {
    std::atomic<int>  rawDx{0};      // summed since last drain
    std::atomic<int>  rawDy{0};
    std::atomic<bool> inHeld{false}; // a zoom-in BUTTON bind is held (side button or click + mods)
    std::atomic<bool> outHeld{false};
    // The modifier masks of the button binds currently holding each direction (OR of all), so the
    // tick can tell a bind that includes the quick-zoom modifier from one that does not (#285).
    std::atomic<int>  inHeldMods{0};
    std::atomic<int>  outHeldMods{0};
    // Scroll-wheel zoom (#285): whole wheel steps the hook swallowed, + = in, - = out. The tick
    // drains them (drainWheelSteps).
    std::atomic<int>  wheelSteps{0};
    // Inspect-mode click routing (tick <-> WH_MOUSE_LL hook). While Inspect is on the real cursor is
    // frozen elsewhere, so the hook swallows a real left/right click (it would land at the frozen point)
    // and hands the tick PER-BUTTON pending counts; the tick fires a clean click at the look point per
    // pending press (counts, not a single flag, so a fast second click before the tick drains isn't lost).
    std::atomic<bool> inspectActive{false};  // tick -> hook: Inspect on, swallow clicks
    std::atomic<int>  commitLeft{0};         // hook -> tick: pending left clicks to fire at the look point
    std::atomic<int>  commitRight{0};        // hook -> tick: pending right clicks
    // --- Diagnostics for the intermittent stuck-side-button (issue #113). Each side-button
    // observation site bumps the matching counter (atomic fetch_add only - NO I/O, safe in the LL
    // hook); the tick thread reads these and logs a snapshot on every held-state edge, so a stuck
    // (a rising edge with no matching fall) is captured along with whether the hook and/or Raw Input
    // ever saw the release. Index by xbutton id (1 = XBUTTON1, 2 = XBUTTON2); [0] unused.
    std::atomic<unsigned> dbgHookDown[3]{};  // WM_XBUTTONDOWN seen by the LL mouse hook
    std::atomic<unsigned> dbgHookUp[3]{};    // WM_XBUTTONUP   seen by the LL mouse hook
    std::atomic<unsigned> dbgHookDbl[3]{};   // WM_XBUTTONDBLCLK seen by the hook (currently ignored by state)
    std::atomic<unsigned> dbgRawDown[3]{};   // RI_MOUSE_BUTTON_4/5_DOWN seen in WM_INPUT
    std::atomic<unsigned> dbgRawUp[3]{};     // RI_MOUSE_BUTTON_4/5_UP   seen in WM_INPUT
};

class InputRouter {
public:
    // Each direction can have a primary AND an alternate side-button (1 = XBUTTON1, 2 = XBUTTON2,
    // 0 = none); the two are OR-combined so either press zooms that direction. swallow: block the
    // bound buttons from reaching other apps while running.
    bool start(int inButtonId, int inButtonId2, int outButtonId, int outButtonId2, bool swallow);
    void stop();
    InputState& state() { return state_; }
    // Atomically read and zero the accumulated raw deltas.
    void drainRaw(int& dx, int& dy);
    // Map an XBUTTON id (1 = XBUTTON1, 2 = XBUTTON2) to the in/out held state, using the
    // configured zoom buttons. Shared by the WH_MOUSE_LL hook and main's WM_INPUT path.
    void setButtonState(int xbuttonId, bool down);
    // Whether the hook should swallow the configured zoom buttons (set in start()).
    bool swallowEnabled() const { return swallow_; }
    // --- Keyboard binds (WH_KEYBOARD_LL hook) -------------------------------------------------
    // Configure the keyboard VKs the keyboard hook tracks + swallows (zoom in/out primary+alt,
    // recenter, and the Inspect-mode cursor-lock toggle; 0 = unbound).
    // Forbidden VKs (IsForbiddenBindVk) are stored but never acted on.
    // Clears the per-key pressed/swallowed records so a remap mid-press can't strand a key.
    void setKeys(int zoomInVk, int zoomInVk2, int zoomOutVk, int zoomOutVk2, int recenterVk,
                 int cursorLockVk);
    // The zoom key binds' modifier masks (recenter and Inspect have none). The hook swallows a bound
    // key only when one of its binds has every modifier held, so Ctrl+F1 leaves a plain F1 alone.
    void setKeyMods(int zoomInMods, int zoomInMods2, int zoomOutMods, int zoomOutMods2,
                    int recenterMods, int cursorLockMods);
    // Keyboard panning (#287), order Left, Right, Up, Down. Pan keys are tracked like every bound
    // key but swallowed only while armed (the tick arms them while zoomed), so at 1x they reach
    // the app. setPanKeys clears the per-key records like setKeys; call it only on a change.
    void setPanKeys(const int vk[4], const int mods[4]);
    void setPanArmed(bool armed) { panArmed_.store(armed, std::memory_order_relaxed); }
    // Whether the hook swallowed the current press of vk: pan acts only on presses Wind took, so a
    // key that went to the app at 1x never pans after a zoom-in mid-press.
    bool keySwallowed(int vk) const;
    // Event-driven idle (#71): an auto-reset event the hooks signal on every edge that can start or
    // end a zoom (bound key down/up, a button or click bind's held state changing, a wheel step).
    // The main loop sleeps on it at 1x. Null until start(); valid for the router's lifetime after.
    void* wakeEvent() const;
    // Zoom timeline (#310): QPC of the first press edge since the last take (a bound key's first
    // down, a button/click bind starting a hold, a wheel zoom step). 0 = none.
    long long takePressQpc();
    long long peekPressQpc() const;
    // Any configured keyboard bind physically down per the hook (quick zoom).
    bool anyBoundKeyPressed() const;
    // Swallowed pan presses since the last drain, per slot: a tap whose down AND up both land
    // between two tick samples is still one nudge (review of #287).
    int drainPanPresses(int slot) { return (slot >= 0 && slot < 4) ? panPresses_[slot].exchange(0, std::memory_order_relaxed) : 0; }
    void notePanPress(int vk);
    // Whether a press of vk with these modifiers held is one of the binds (the hook's swallow test).
    bool keyBindMatches(int vk, int heldMods) const;
    // Whether vk is one of the configured (non-forbidden) keyboard binds: decides tracking.
    bool isBoundKey(int vk) const;
    // Whether any (non-forbidden) keyboard bind exists. False = the keyboard hook is off by design,
    // not failed (#660).
    bool anyKeyBind() const;
    // Physical down-state of a keyboard key, as tracked by the keyboard hook. This is the authority
    // when kbHookActive() (a swallowed key never shows in GetAsyncKeyState), so main reads it instead
    // of polling. Returns false for out-of-range vk.
    bool keyPressed(int vk) const;
    // Raw Input safety net (issue #167): clear a key's held/swallowed records from a WM_INPUT key
    // UP. Raw Input is NOT subject to LowLevelHooksTimeout, so it still arrives when Windows has
    // silently evicted the hook mid-hold - the case that otherwise strands a keyboard zoom bind as
    // held forever. UP only: it can only ever clear held state, never set it, so it cannot falsely
    // hold a key and is idempotent with the hook's own clear. The mouse side-buttons have had the
    // same net since #113; this is the keyboard half.
    void rawKeyUp(int vk, uint32_t eventTimeMs);
    // Same safety net for the side-buttons: honor a WM_INPUT button UP unless the live hook saw a
    // DOWN for that button AFTER it (a queued raw UP processed after the hook's next DOWN would
    // cancel a hold that is physically down - no auto-repeat re-asserts a button).
    // eventTimeMs is GetMessageTime() of the WM_INPUT; the guard compares event times with the
    // hook's own stamps (src/input/event_order.h), never the wall clock, so a main-thread stall is harmless.
    void rawButtonUp(int xbuttonId, uint32_t eventTimeMs);
    // Hook-thread event-time stamps (KBDLLHOOKSTRUCT / MSLLHOOKSTRUCT .time) consumed by the guards.
    void noteHookKeyDown(int vk, uint32_t eventTimeMs);
    void noteHookButtonDown(int xbuttonId, uint32_t eventTimeMs);
    // True once the LL KEYBOARD hook is installed. When false (no keyboard bind, appShareKeys, install
    // failed or WIND_NOHOOK), main must fall back to GetAsyncKeyState and no keyboard swallowing happens.
    bool kbHookActive() const { return kbHookActive_.load(std::memory_order_relaxed); }
    // --- LL keyboard hook watchdog (issue #156) ------------------------------------------------
    // Windows SILENTLY evicts a low-level hook whose callback misses LowLevelHooksTimeout. There is
    // no notification and no error: the hook handle stays non-null, KbProc simply never fires again.
    // A game's launch load spike is exactly when that happens, which is why "start Wind, then launch
    // the game" left every keyboard bind dead while the mouse binds survived - and why rebinding a
    // key then looked like a broken ini hot-reload (the reload DID apply; the dead hook just never
    // reported the key, and kbHookActive() still claimed the hook was the authority).
    //
    // Called from the tick thread when it detects the eviction (see the watchdog in main.cpp).
    // Immediately clears kbHookActive_ so main falls back to GetAsyncKeyState polling on the very
    // next tick - a dead hook swallows nothing, so polling is correct and the binds work again at
    // once - then asks the hook thread to re-install (a hook must be installed by the thread that
    // pumps it, so this posts rather than calling SetWindowsHookEx here).
    void requestKbHookReinstall();
    // Hook thread -> publish the new installed state after the install/uninstall it was asked for.
    void onKbHookStateChanged(bool requested, bool active);
    // --- Keyboard-hook suspension --------------------------------------------------------------
    // A WH_KEYBOARD_LL hook taxes the SYSTEM's input pipeline, not just ours: the raw input thread
    // dispatches every keystroke to the hooking thread and waits for it to return before delivering
    // any further input - including mouse movement to the foreground game. Holding a key in a game
    // (auto-repeat, ~30/s) therefore punches a stall into the mouse stream on every repeat: the
    // "panning is smooth until I hold a key" stutter. The cost is the hook's EXISTENCE, not our
    // callback (atomics-only) and not swallowing - an unbound key like Ctrl stalls identically, and
    // the stutter vanished entirely whenever Windows had evicted the hook.
    //
    // Swallowing a keyboard bind is worthless in a raw-input game anyway (documented limitation: an
    // LL hook cannot block raw input, which is what games read), so the hook buys nothing there
    // while costing the game its pacing.
    //
    // With no keyboard bind the hook has nothing to swallow, so it is not installed at all (#660).
    //
    // Called every tick, after a config reload has stored ALL its binds: this is also where a bind
    // change installs or removes the hook, so a new key is never hooked before its modifiers are in
    // place (#285). Idempotent: only posts to the hook thread on a change.
    void setKeyboardHookWanted(bool want);
    bool kbHookInstallWanted() const { return keyboardHookWanted() && anyKeyBind(); }
    // False while the program in front has Share zoom keys on (appShareKeys; or a game suspended the keyboard hook):
    // click and wheel binds then pass through to it too, like the keys ("the app also receives it").
    // Not whether the hook is installed: that also needs a keyboard bind (kbHookInstallWanted).
    bool keyboardHookWanted() const { return kbHookWanted_.load(std::memory_order_relaxed); }
    // True when the LL mouse hook is installed (the normal build). When true the hook is the SOLE
    // authority for side-button held state; main's WM_INPUT path must NOT also write button state
    // (Raw Input still delivers the transition even though the hook swallows the legacy message, so
    // both writing would race/double-count). WM_INPUT button writes are only the WIND_NOHOOK fallback.
    bool hookActive() const { return hookActive_.load(std::memory_order_relaxed); }
    // Live-rebind the configured zoom buttons (called from the tick thread on hot-reload), with a
    // modifier mask per slot; button ids 3/4/5 = left/right/middle click (#285).
    // Atomic so the hook thread's reads in setButtonState stay race-free, and the
    // held flags are cleared so a stale press of the previous button does not stick.
    void setButtonBinds(int inButtonId, int inMods, int inButtonId2, int inMods2,
                        int outButtonId, int outMods, int outButtonId2, int outMods2);
    // The slot a button press belongs to, given the modifiers held (hook thread). False = not a bind.
    bool matchButton(int button, int heldMods, int& dir, int& mods) const;
    // Scroll-wheel zoom: the modifier mask that makes the wheel zoom (0 = off).
    void setWheelMods(int mods) { wheelMods_.store(mods, std::memory_order_relaxed); }
    int  wheelMods() const { return wheelMods_.load(std::memory_order_relaxed); }
    int  drainWheelSteps() { return state_.wheelSteps.exchange(0, std::memory_order_relaxed); }
private:
    InputState state_;
    // Primary + alternate side-button per direction (1 = XBUTTON1, 2 = XBUTTON2, 0 = none); set in
    // start(). A direction is "held" if either of its bound buttons is down (OR-combined).
    std::atomic<int> inButtonId_{2};
    std::atomic<int> inButtonId2_{0};
    std::atomic<int> outButtonId_{1};
    std::atomic<int> outButtonId2_{0};
    std::atomic<int> inButtonMods_{0};
    std::atomic<int> inButtonMods2_{0};
    std::atomic<int> outButtonMods_{0};
    std::atomic<int> outButtonMods2_{0};
    std::atomic<int> wheelMods_{0};
    bool swallow_ = true;
    std::atomic<bool> hookActive_{false};   // true once the LL hook is installed (not WIND_NOHOOK)
    // Configured keyboard binds (VK codes; 0 = unbound). Atomic so the keyboard hook thread reads
    // them race-free against setKeys() on the tick thread. hideCursor/fixedView/quickZoom binds are NOT here:
    // they use RegisterHotKey, which already suppresses the key from other apps.
    std::atomic<int> kbZoomInVk_{0};
    std::atomic<int> kbZoomInVk2_{0};
    std::atomic<int> kbZoomOutVk_{0};
    std::atomic<int> kbZoomOutVk2_{0};
    std::atomic<int> kbRecenterVk_{0};
    std::atomic<int> kbCursorLockVk_{0};
    std::atomic<int> kbZoomInMods_{0}, kbZoomInMods2_{0}, kbZoomOutMods_{0}, kbZoomOutMods2_{0};
    std::atomic<int> kbRecenterMods_{0}, kbCursorLockMods_{0};
    std::atomic<int> panVk_[4]{}, panMods_[4]{};
    std::atomic<int> panPresses_[4]{};
    std::atomic<bool> panArmed_{false};
    // Event-time stamps (PackEventStamp, 0 = none) for the raw-UP reordering guards (rawKeyUp/rawButtonUp).
    std::atomic<unsigned long long> kbLastHookDownMs_[256]{};
public:
    // Any key down, injected included (on-screen keyboards, voice typing), GetTickCount64 ms. 0 = none
    // yet. Tracking uses it: only keyboard-driven caret/focus changes move the view (issue #289).
    unsigned long long lastAnyKeyDownMs() const { return kbLastAnyDownMs_.load(std::memory_order_relaxed); }
    void noteAnyKeyDown(unsigned long long ms) { kbLastAnyDownMs_.store(ms, std::memory_order_relaxed); }
    // A fresh down of a non-modifier key (no ups, no auto-repeat; src/input/typing_key.h). Ends the click quiet
    // period (#328): releasing Ctrl/Shift after a Ctrl/Shift+click must not count as typing (review #349).
    unsigned long long lastTypingKeyDownMs() const { return kbLastTypingDownMs_.load(std::memory_order_relaxed); }
    void noteTypingKeyDown(unsigned long long ms) { kbLastTypingDownMs_.store(ms, std::memory_order_relaxed); }
    // A left/right/middle button edge (down or up) from Raw Input, GetTickCount64 ms. Feeds the click quiet
    // period without depending on the tick sampling GetAsyncKeyState while the button is held.
    unsigned long long lastButtonEdgeMs() const { return btnLastEdgeMs_.load(std::memory_order_relaxed); }
    void noteButtonEdge(unsigned long long ms) { btnLastEdgeMs_.store(ms, std::memory_order_relaxed); }
private:
    std::atomic<unsigned long long> btnLastEdgeMs_{0};
    std::atomic<unsigned long long> kbLastAnyDownMs_{0};
    std::atomic<unsigned long long> kbLastTypingDownMs_{0};
    std::atomic<unsigned long long> btnLastHookDownMs_[6]{};   // button ids 1..5
    std::atomic<bool> kbHookActive_{false}; // true once the LL KEYBOARD hook is installed
    std::atomic<unsigned> kbHookReinstalls_{0};  // watchdog recoveries this session
    std::atomic<bool> kbHookWanted_{true};       // false while appShareKeys applies
    bool kbHookRequested_ = false;               // tick thread: the install state last asked of the hook thread
    std::atomic<bool> kbHookRecovering_{false};  // distinguishes watchdog recovery from a resume
};

// Called from main.cpp's WM_INPUT handler with decoded relative mouse deltas.
void AccumulateRaw(InputRouter& r, int dx, int dy);
}
