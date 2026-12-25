// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include "focus_track.h"
#include "focus_identity.h"   // repeat focus events keep the caret followed
#include "logging.h"
#include "track_filter.h"
#include "caret_rect.h"   // trim tall UIA caret rects (#337)
#include "caret_skip.h"   // which moved carets are skipped
#include "caret_poll.h"   // backstop poll rate
#include "java_bridge.h"
#include "java_bridge_util.h"
#include "shell_panel.h"      // which shell windows sit above every band (#569)
#include <windows.h>
#include <objbase.h>
#include <oleacc.h>
#include <oleauto.h>
#include <UIAutomation.h>
#include <dwmapi.h>
#include <chrono>
#include <algorithm>
#include <condition_variable>
#include <memory>
#include <string>
#pragma comment(lib, "oleacc.lib")
#pragma comment(lib, "dwmapi.lib")
namespace wind {

static const UINT kWakeMsg = WM_APP + 0x61;       // an event arrived: resolve after coalescing
static const UINT kActiveMsg = WM_APP + 0x62;     // active_ changed (wParam = new value): retune (#71)
static const UINT kPollMsg = WM_APP + 0x63;       // fastPoll_ changed: re-arm the backstop poll only
static const UINT_PTR kCoalesceTimer = 1;
static FocusTracker* g_self = nullptr;            // WinEvent callbacks have no context pointer
static UINT_PTR g_panelTimer = 0;                 // re-checks a panel marked open (tracker thread only)

// Shell surfaces composed ABOVE every window band, so no band Wind can create covers them: the
// input panels (TextInputHost's "IME" window, #283) and explorer's keyboard layout menu (#569).
// Which windows and when they count: shell_panel.h.
static ShellPanelKind ShellPanelKindOf(HWND h) {
    wchar_t cls[64] = {};
    if (!GetClassNameW(h, cls, 64)) return ShellPanelKind::None;
    // Cheap class test first: the show/hide hook sees every window in the session.
    if (wcscmp(cls, L"IME") != 0 && wcscmp(cls, L"Shell_InputSwitchTopLevelWindow") != 0)
        return ShellPanelKind::None;
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return ShellPanelKind::None;
    wchar_t path[MAX_PATH]; DWORD n = MAX_PATH;
    ShellPanelKind k = ShellPanelKind::None;
    if (QueryFullProcessImageNameW(p, 0, path, &n)) {
        const wchar_t* base = wcsrchr(path, L'\\');
        k = ClassifyShellPanel(cls, base ? base + 1 : path, GetAncestor(h, GA_ROOT) == h);
    }
    CloseHandle(p);
    return k;
}

static bool ShellPanelShowsNow(HWND h, ShellPanelKind k) {
    if (k == ShellPanelKind::None || !IsWindow(h)) return false;
    DWORD cloaked = 0;
    if (FAILED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) cloaked = 0;
    return ShellPanelShowing(k, IsWindowVisible(h) != FALSE, cloaked != 0);
}

struct FocusTrackImpl {
    // Tracker thread only (the hooks, the start-up scan and the timer all run there).
    static void SetPanel(bool open, HWND h) {
        if (!g_self) return;
        g_self->panelHwnd_.store(open ? h : nullptr);
        if (g_self->panelOpen_.exchange(open) != open)
            wind::Log(wind::LogLevel::Info, "track", "shell panel %s", open ? "open" : "closed");
        // A missed close (TextInputHost or explorer restarted, an event dropped) must not leave the
        // real pointer on for good: a 250 ms timer re-checks the remembered window while it is open.
        if (open && !g_panelTimer) g_panelTimer = SetTimer(nullptr, 0, 250, nullptr);
        if (!open && g_panelTimer) { KillTimer(nullptr, g_panelTimer); g_panelTimer = 0; }
    }
    // Finds any panel still showing (the switcher and an input panel can be open at once, and closing
    // one must not drop the other). Runs only on a panel's close, the timer and start-up.
    static void RescanPanels() {
        HWND found = nullptr;
        EnumWindows([](HWND h, LPARAM lp) -> BOOL {
            if (!ShellPanelShowsNow(h, ShellPanelKindOf(h))) return TRUE;
            *reinterpret_cast<HWND*>(lp) = h;
            return FALSE;
        }, reinterpret_cast<LPARAM>(&found));
        SetPanel(found != nullptr, found);
    }
    static void CheckPanel() {
        if (!g_self || !g_self->panelOpen_.load()) return;
        HWND ph = static_cast<HWND>(g_self->panelHwnd_.load());
        if (!ph || !ShellPanelShowsNow(ph, ShellPanelKindOf(ph))) RescanPanels();
    }
    // Cloak and show/hide events. The input panel only cloaks; the input switcher shows and hides,
    // so both ranges are hooked and the window's own state decides.
    static void CALLBACK OnPanelEvent(HWINEVENTHOOK, DWORD ev, HWND h, LONG obj, LONG, DWORD, DWORD) {
        if (!g_self || !h || obj != OBJID_WINDOW) return;
        const ShellPanelKind k = ShellPanelKindOf(h);
        if (k == ShellPanelKind::None) return;
        const bool opening = ev == EVENT_OBJECT_UNCLOAKED || ev == EVENT_OBJECT_SHOW;
        // The input panel's UNCLOAKED is trusted as is (the #492 behaviour); the switcher's SHOW is
        // checked against its window state.
        const bool trusted = k == ShellPanelKind::InputPanel && ev == EVENT_OBJECT_UNCLOAKED;
        if (opening && (trusted || ShellPanelShowsNow(h, k))) SetPanel(true, h);
        else if (!opening && g_self->panelOpen_.load()) RescanPanels();
    }
    static void CALLBACK OnWinEvent(HWINEVENTHOOK, DWORD ev, HWND, LONG obj, LONG, DWORD, DWORD) {
        if (!g_self || !g_self->active_.load()) return;
        if (ev == EVENT_OBJECT_LOCATIONCHANGE && obj != OBJID_CARET) return;
        PostThreadMessageW(g_self->tid_.load(), kWakeMsg, (WPARAM)ev, 0);
    }
};

// UIA focus-changed handler: just wakes the thread (resolution happens there, coalesced).
class FocusHandler : public IUIAutomationFocusChangedEventHandler {
    LONG refs_ = 1;
public:
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override { LONG r = InterlockedDecrement(&refs_); if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** pp) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IUIAutomationFocusChangedEventHandler)) { *pp = this; AddRef(); return S_OK; }
        *pp = nullptr; return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE HandleFocusChangedEvent(IUIAutomationElement*) override {
        if (g_self && g_self->active_.load()) PostThreadMessageW(g_self->tid_.load(), kWakeMsg, (WPARAM)EVENT_OBJECT_FOCUS, 0);
        return S_OK;
    }
};

static bool IsOwnOrTooltip(HWND h) {
    if (!h) return true;
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId()) return true;
    wchar_t cls[64] = {}; GetClassNameW(h, cls, 64);
    return wcscmp(cls, L"tooltips_class32") == 0 || wcscmp(cls, L"Xaml_WindowedPopupClass") == 0;
}

// A Gecko browser window (Firefox and every fork share this class).
static bool IsGeckoWindow(HWND h) {
    wchar_t cls[64] = {}; GetClassNameW(h, cls, 64);
    return wcscmp(cls, L"MozillaWindowClass") == 0;
}

// A terminal window whose focused element is its text area: Windows Terminal and the classic console.
// TUIs in them (Claude Code) park the cursor at the right edge while redrawing (caret_rect.h
// IsParkedTerminalCaret). xterm.js terminals are not listed: their focused element is the cursor cell
// itself, so its bounds say nothing about where the text area ends.
static bool IsTerminalWindow(HWND h) {
    wchar_t cls[64] = {}; GetClassNameW(h, cls, 64);
    return wcscmp(cls, L"CASCADIA_HOSTING_WINDOW_CLASS") == 0 || wcscmp(cls, L"ConsoleWindowClass") == 0;
}

// A Java top-level window (IntelliJ, PyCharm, ...): its caret comes from the Java Access Bridge.
static bool IsJavaWindow(HWND h) {
    wchar_t cls[64] = {}; GetClassNameW(h, cls, 64);
    return IsJavaWindowClass(cls);
}

// GetFocusedElement on a helper thread with a deadline. The call is a round trip into the
// foreground app and ignores the IUIAutomation2 timeouts: it blocked for 3 s at Notepad's activation
// (field 2026-10-04), and while the tracker thread waited, nothing was tracked in any app. The
// tracker now waits at most deadlineMs; a lookup still stuck past that is abandoned (its late answer
// is released) and no new one starts until it returns, so a hung app costs one worker, not a pile.
// The state is shared with the worker, so a worker still stuck at exit is detached safely.
class FocusLookup {
    struct State {
        std::mutex mx;
        std::condition_variable cv;
        bool stop = false, busy = false;
        unsigned want = 0, done = 0;
        IUIAutomation* uia = nullptr;
        IUIAutomationElement* result = nullptr;
        ULONGLONG resultAt = 0;      // when the worker produced result
        HWND resultFg = nullptr;     // the foreground window it was asked for
        unsigned resultGen = 0;      // the tracker's focus generation it was asked under
    };
public:
    explicit FocusLookup(IUIAutomation* uia) : st_(std::make_shared<State>()) {
        if (!uia) return;
        uia->AddRef(); st_->uia = uia;
        th_ = std::thread([st = st_] { Run(st); });
    }
    ~FocusLookup() {
        bool busy;
        { std::lock_guard<std::mutex> lk(st_->mx); st_->stop = true; busy = st_->busy; }
        st_->cv.notify_all();
        if (th_.joinable()) { if (busy) th_.detach(); else th_.join(); }   // a hung app must not block exit
    }
    // The focused element (AddRef'd, caller releases), or null. timedOut: not answered in time, or
    // the previous lookup is still stuck.
    IUIAutomationElement* get(unsigned deadlineMs, bool& timedOut, unsigned gen) {
        timedOut = false;
        State& s = *st_;
        const HWND fg = GetForegroundWindow();
        std::unique_lock<std::mutex> lk(s.mx);
        if (!s.uia) return nullptr;
        if (s.busy) { timedOut = true; return nullptr; }
        if (s.result) {
            // A late answer (it missed the last deadline): still good if fresh and for this window.
            // Slow-but-alive apps (Edge answers in ~200 ms) then cost one skipped round, not every round.
            IUIAutomationElement* late = s.result; s.result = nullptr;
            // A focus event since the lookup started (a newer generation) makes it the previous
            // control's answer, however fresh.
            if (s.resultFg == fg && s.resultGen == gen && GetTickCount64() - s.resultAt < 250) return late;
            late->Release();
        }
        s.busy = true;
        s.resultFg = fg;
        s.resultGen = gen;
        const unsigned job = ++s.want;
        s.cv.notify_all();
        if (!s.cv.wait_for(lk, std::chrono::milliseconds(deadlineMs), [&] { return s.done == job; })) {
            timedOut = true;
            return nullptr;
        }
        IUIAutomationElement* e = s.result; s.result = nullptr;
        return e;
    }
private:
    static void Run(std::shared_ptr<State> st) {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        SetThreadDescription(GetCurrentThread(), L"Wind focus lookup");
        State& s = *st;
        unsigned handled = 0;
        for (;;) {
            unsigned job;
            {
                std::unique_lock<std::mutex> lk(s.mx);
                s.cv.wait(lk, [&] { return s.stop || s.want != handled; });
                if (s.stop) break;
                job = s.want;
            }
            IUIAutomationElement* e = nullptr;
            s.uia->GetFocusedElement(&e);
            handled = job;
            std::lock_guard<std::mutex> lk(s.mx);
            if (s.result) s.result->Release();
            s.result = e; s.resultAt = GetTickCount64();
            s.done = job; s.busy = false;
            s.cv.notify_all();
            if (s.stop) break;
        }
        {
            std::lock_guard<std::mutex> lk(s.mx);
            if (s.result) { s.result->Release(); s.result = nullptr; }
            if (s.uia) { s.uia->Release(); s.uia = nullptr; }
        }
        CoUninitialize();
    }
    std::shared_ptr<State> st_;
    std::thread th_;
};

// A caret window's client point in physical screen px. GetGUIThreadInfo reports rcCaret in the caret
// window's own client units, which for a DPI-unaware app (Python's Tk, issue #536) are logical: at 225%
// a plain ClientToScreen on this per-monitor-aware thread put the view at a fraction of the real offset,
// up and left of the caret. So the offset is scaled by the window's physical/logical size. Not
// LogicalToPhysicalPointForPerMonitorDPI: it refuses a logical point that lies outside the window's
// PHYSICAL rect, so the first letters of a line near the window's left edge stayed unscaled (field).
static bool CaretClientToScreen(HWND h, POINT& p) {
    const DPI_AWARENESS_CONTEXT ctx = GetWindowDpiAwarenessContext(h);
    if (ctx && GetAwarenessFromDpiAwarenessContext(ctx) != DPI_AWARENESS_PER_MONITOR_AWARE) {
        RECT phys{}, logical{};
        POINT o{ 0, 0 };                                       // the client origin, physical px
        const bool okPhys = GetWindowRect(h, &phys) && ClientToScreen(h, &o);
        const DPI_AWARENESS_CONTEXT prev = SetThreadDpiAwarenessContext(ctx);
        const bool okLog = GetWindowRect(h, &logical) != FALSE;
        if (prev) SetThreadDpiAwarenessContext(prev);
        const LONG pw = phys.right - phys.left, ph = phys.bottom - phys.top;
        const LONG lw = logical.right - logical.left, lh = logical.bottom - logical.top;
        if (okPhys && okLog && lw > 0 && lh > 0 && (pw != lw || ph != lh)) {
            const LONG dx = MulDiv(p.x, pw, lw);
            // A mirrored (RTL) window's client x runs leftwards from its origin.
            p.x = (GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_LAYOUTRTL) ? o.x - dx : o.x + dx;
            p.y = o.y + MulDiv(p.y, ph, lh);
            return true;
        }
    }
    return ClientToScreen(h, &p) != FALSE;
}

// Classic Win32 caret of the foreground thread, in screen px. False when there is none.
static bool Win32Caret(RECT& out) {
    HWND fg = GetForegroundWindow();
    if (IsOwnOrTooltip(fg)) return false;
    GUITHREADINFO gi{ sizeof(gi) };
    if (!GetGUIThreadInfo(GetWindowThreadProcessId(fg, nullptr), &gi) || !gi.hwndCaret) return false;
    RECT rc = gi.rcCaret;
    if (rc.right <= rc.left && rc.bottom <= rc.top) return false;
    POINT a{ rc.left, rc.top }, b{ rc.right, rc.bottom };
    if (!CaretClientToScreen(gi.hwndCaret, a) || !CaretClientToScreen(gi.hwndCaret, b)) return false;
    // A mirrored (RTL) window flips x in ClientToScreen: normalise so left <= right.
    out = { (std::min)(a.x, b.x), (std::min)(a.y, b.y), (std::max)(a.x, b.x), (std::max)(a.y, b.y) };
    return true;
}

// The MSAA system caret object (OBJID_CARET) of the focused window: Chromium/Electron maintain it for
// screen magnifiers even where their UIA caret is only a line (#341). Rejected when empty or line-wide.
//
// These are synchronous cross-process calls on the tracker thread with no deadline of their own, so a
// hung renderer would stall all tracking until it answers. Not a true deadline (that needs a helper
// thread, as FocusLookup has), but it bounds the damage: a window Windows reports as not responding
// is skipped, and a call that took over 250 ms puts the source on a 2 s cooldown, so a slow app
// costs one slow call per two seconds instead of one per poll.
static bool MsaaCaret(RECT& out) {
    static ULONGLONG s_skipUntil = 0;   // tracker thread only
    HWND fg = GetForegroundWindow();
    if (!fg || IsOwnOrTooltip(fg)) return false;
    const ULONGLONG t0 = GetTickCount64();
    if (t0 < s_skipUntil) return false;
    GUITHREADINFO gi{ sizeof(gi) };
    HWND h = fg;
    if (GetGUIThreadInfo(GetWindowThreadProcessId(fg, nullptr), &gi) && gi.hwndFocus) h = gi.hwndFocus;
    if (IsHungAppWindow(fg)) { s_skipUntil = t0 + 2000; return false; }
    IAccessible* acc = nullptr;
    if (FAILED(AccessibleObjectFromWindow(h, (DWORD)OBJID_CARET, IID_IAccessible, (void**)&acc)) || !acc) {
        if (GetTickCount64() - t0 > 250) s_skipUntil = GetTickCount64() + 2000;
        return false;
    }
    VARIANT self; VariantInit(&self); self.vt = VT_I4; self.lVal = CHILDID_SELF;
    long x = 0, y = 0, w = 0, hh = 0;
    const bool got = SUCCEEDED(acc->accLocation(&x, &y, &w, &hh, self));
    acc->Release();
    if (GetTickCount64() - t0 > 250) s_skipUntil = GetTickCount64() + 2000;
    if (!got || hh <= 0 || (x == 0 && y == 0)) return false;
    out = { x, y, x + (w > 1 ? w : 2), y + hh };
    return !wind::IsLineWideCaret(out.left, out.top, out.right, out.bottom);
}

// The caret as the left edge of the character it sits on: the range widened by one character.
static bool CharRect(IUIAutomationTextRange* range, RECT& out) {
    bool ok = false;
    IUIAutomationTextRange* wide = nullptr;
    if (SUCCEEDED(range->Clone(&wide)) && wide) {
        SAFEARRAY* sa = nullptr;
        double* d = nullptr;
        if (SUCCEEDED(wide->ExpandToEnclosingUnit(TextUnit_Character)) &&
            SUCCEEDED(wide->GetBoundingRectangles(&sa)) && sa && sa->rgsabound[0].cElements >= 4 &&
            SUCCEEDED(SafeArrayAccessData(sa, (void**)&d))) {
            out = { (LONG)d[0], (LONG)d[1], (LONG)d[0] + 2, (LONG)(d[1] + d[3]) };
            ok = d[3] > 0 && d[2] < d[3] * wind::kWideCaretRatio;   // a character, not the whole line again
            SafeArrayUnaccessData(sa);
        }
        if (sa) SafeArrayDestroy(sa);
        wide->Release();
    }
    return ok;
}

// An empty (collapsed) range: a caret, not a selection. Unknown counts as empty (review #349: only a
// caret may be replaced by the #341 line-wide fallback; a long keyboard selection is simply wide).
static bool RangeIsEmpty(IUIAutomationTextRange* range) {
    int cmp = 1;
    if (SUCCEEDED(range->CompareEndpoints(TextPatternRangeEndpoint_Start, range, TextPatternRangeEndpoint_End, &cmp)))
        return cmp == 0;
    BSTR text = nullptr;
    if (SUCCEEDED(range->GetText(1, &text))) {
        const bool empty = !text || SysStringLen(text) == 0;
        if (text) SysFreeString(text);
        return empty;
    }
    return true;
}

static bool RangeRect(IUIAutomationTextRange* range, RECT& out) {
    SAFEARRAY* sa = nullptr;
    if (FAILED(range->GetBoundingRectangles(&sa)) || !sa) return false;
    bool ok = false;
    double* d = nullptr;
    LONG n = sa->rgsabound[0].cElements;
    if (n >= 4 && SUCCEEDED(SafeArrayAccessData(sa, (void**)&d))) {
        // The LAST line's rect, so a selection grown with Shift+arrow moves what is followed.
        const double* r = d + wind::LastRectOffset((int)n);
        out = { (LONG)r[0], (LONG)r[1], (LONG)(r[0] + (r[2] > 1 ? r[2] : 1)), (LONG)(r[1] + r[3]) };
        ok = r[3] > 0;
        SafeArrayUnaccessData(sa);
    } else if (n == 0) {
        // An empty caret range has no rectangle: widen it by one character, then use its left edge.
        // The zero-element array is still a real SAFEARRAY allocation; destroy it here, or it leaks on
        // every blinking-caret resolve.
        SafeArrayDestroy(sa);
        sa = nullptr;
        ok = CharRect(range, out);
    }
    if (sa) SafeArrayDestroy(sa);
    return ok;
}

bool FocusTracker::start(bool wantTracking) {
    if (th_.joinable()) return true;
    wantTracking_ = wantTracking;
    g_self = this;
    stopRequested_.store(false);
    th_ = std::thread([this] { run(); });
    return true;
}
void FocusTracker::stop() {
    // The flag covers a stop() that lands before run() has published its queue (no thread id yet, so
    // no WM_QUIT could be posted and join() would wait forever): run() checks it right after.
    stopRequested_.store(true);
    const unsigned long t = tid_.load();
    if (t) PostThreadMessageW(t, WM_QUIT, 0, 0);
    if (th_.joinable()) th_.join();
    if (g_self == this) g_self = nullptr;
}
void FocusTracker::setActive(bool on, bool wantCaret, bool wantFocus, bool wantJava, bool log) {
    const bool hadCaret = wantCaret_.exchange(wantCaret);
    wantFocus_ = wantFocus; wantJava_ = wantJava; log_ = log;
    const bool was = active_.exchange(on);
    const unsigned long t = tid_.load();
    if (t && (on != was || (on && hadCaret != wantCaret)))
        PostThreadMessageW(t, kActiveMsg, on ? 1 : 0, 0);   // hooks + poll rate
    if (on && !was && t) PostThreadMessageW(t, kWakeMsg, 0, 0);
}
void FocusTracker::setFastPoll(bool fast) {
    if (fastPoll_.exchange(fast) == fast || !active_.load()) return;   // an activation reads it itself
    if (const unsigned long t = tid_.load()) PostThreadMessageW(t, kPollMsg, 0, 0);
}
bool FocusTracker::publish(TrackKind k, double l, double t, double r, double b, const char* src, bool missed) {
    {
        std::lock_guard<std::mutex> g(mu_);
        if (TrackPublishIsRepeat(snap_, k, l, t, r, b, missed)) return false;  // unchanged
        snap_ = { k, ++seq_, l, t, r, b };
    }
    if (log_) wind::Log(wind::LogLevel::Info, "track", "%s via %s: %.0f,%.0f %.0fx%.0f",
                        k == TrackKind::Caret ? "caret" : "focus", src, l, t, r - l, b - t);
    return true;
}

// FocusTracker::run's state and steps, all on the tracker thread (#477: split out of run()). The
// tracker members the steps use are aliased, so the moved code reads as it did inside run().
struct FocusRun {
    explicit FocusRun(FocusTracker& tracker)
        : tracker(tracker), tid_(tracker.tid_), active_(tracker.active_), wantCaret_(tracker.wantCaret_),
          wantFocus_(tracker.wantFocus_), wantJava_(tracker.wantJava_), log_(tracker.log_),
          fastPoll_(tracker.fastPoll_) {}
    FocusTracker& tracker;
    std::atomic<unsigned long>& tid_;
    std::atomic<bool>& active_;
    std::atomic<bool>& wantCaret_;
    std::atomic<bool>& wantFocus_;
    std::atomic<bool>& wantJava_;
    std::atomic<bool>& log_;
    std::atomic<bool>& fastPoll_;
    // A focus change since the last publish resolved to nothing published (a skipped container, an
    // unanswered lookup), or the tracker was (re)activated: the next report is published even at
    // the last snapshot's rect (TrackPublishIsRepeat).
    bool missedFocus = true;
    bool publish(TrackKind k, double l, double t, double r, double b, const char* src) {
        const bool done = tracker.publish(k, l, t, r, b, src, missedFocus);
        if (done) missedFocus = false;
        return done;
    }

    void setUp();                // COM, the event hooks, and UIA when following is on
    void ensureUia();            // once: UIA and its timeouts, the focus lookup, the focus event handler
    void messageLoop(MSG& m);    // wakes, coalescing and the backstop poll until WM_QUIT
    void tearDown();             // undoes setUp

    bool uiaTried = false;
    IUIAutomation* uia = nullptr;
    std::unique_ptr<FocusLookup> focusLookup;
    bool lookupStuckLogged = false;
    FocusHandler* fh = nullptr;
    HWINEVENTHOOK h1 = nullptr, h2 = nullptr, h3 = nullptr;
    // LOCATIONCHANGE fires for every moving window and caret system-wide: installed only while zoomed
    // and near a key (CaretMoveHookWanted), never at 1x (#71).
    HWINEVENTHOOK h4 = nullptr;
    HWINEVENTHOOK h5 = nullptr;   // shell panels (#283, #492): always on, it fires only on cloaking
    HWINEVENTHOOK h6 = nullptr;   // keyboard layout menu (#569): always on, show/hide
    UINT_PTR pollTimer = 0;
    unsigned pollMs = 0;          // the armed interval, 0 = none
    ULONGLONG freshUntil = 0;     // polls before this skip the poll caches
    void rearmPoll(bool on) {
        const bool moveHook = wind::CaretMoveHookWanted(on, wantCaret_.load(), fastPoll_.load());
        if (moveHook && !h4)
            h4 = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, FocusTrackImpl::OnWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        if (!moveHook && h4) { UnhookWinEvent(h4); h4 = nullptr; }
        const unsigned want = wind::CaretPollMs(on, wantCaret_.load(), fastPoll_.load());
        if (want == pollMs) return;
        // A key after a pause: the first polls must not repeat an answer cached before it.
        if (pollMs == wind::kCaretPollSlowMs && want == wind::kCaretPollFastMs) freshUntil = GetTickCount64() + 150;
        if (pollTimer) KillTimer(nullptr, pollTimer);
        pollTimer = want ? SetTimer(nullptr, 0, want, nullptr) : 0;
        pollMs = pollTimer ? want : 0;
    }
    void retune(bool on) {
        if (on) ensureUia();
        else dropHeld();
        rearmPoll(on);
    }
    bool pendingFocus = false, pendingCaret = false;
    int focusRetries = 0;   // re-resolves of a focus change whose lookup went unanswered (M5)
    UINT_PTR coalesce = 0;

    // FOLLOW ONLY WHAT THE KEYBOARD MOVES (field test 2026-09-29). Landing in a field, by Tab or by a
    // click, reports a caret too (at the END of a filled field), and following it jumped the view
    // away from what the user was looking at. So the first caret position after any focus change is
    // only a BASELINE; a caret is published when it moves within the same focus, i.e. typing or the
    // arrow keys. focusGen advances the moment a focus event ARRIVES (not when it is resolved), so
    // the backstop poll cannot publish the new field's caret in the 30 ms before that.
    unsigned focusGen = 0, caretGen = ~0u;
    // The focused element the last lookup found, reused by the backstop polls (HeldFocusUsable): the
    // lookup is a cross-process round trip, and it ran 10 to 60 times a second for the same answer.
    IUIAutomationElement* heldEl = nullptr;
    unsigned heldGen = 0;
    HWND heldFg = nullptr;
    ULONGLONG heldAt = 0;
    void dropHeld() { if (heldEl) { heldEl->Release(); heldEl = nullptr; } }
    RECT lastCaret{};
    // The control the current baseline belongs to. A focus event for that same control is a
    // repeat, not a change (focus_identity.h); an activation (zoom-in) clears it, so a zoom-in
    // still only baselines.
    wind::FocusKey baseKey;
    wind::CaretLineState caretLine;   // one-line caret height in the current focus (#337)
    wind::CaretHoldState caretHold;   // last caret line, for mid-scroll Enter reports (#337)
    wind::CaretGhostState caretGhost; // last caret followed, for line-end ghosts (#387)

    // Java apps (issue #281): the bridge is asked only when something may have moved (a bridge caret
    // or focus callback, or any tracker wake), never by the backstop poll, which reuses the last answer.
    // A bridge call is a round trip into the Java app's own UI thread, so polling it would load the app.
    JavaBridge jab;
    bool javaDirty = true;
    HWND javaWnd = nullptr;
    bool javaHave = false;
    RECT javaCaret{};
    ULONGLONG javaRetryAt = 0;              // a failed read is retried after javaBackoff, which grows
    ULONGLONG javaBackoff = 0;              // 250 ms, doubling to 4 s; a Java event or window switch resets it
    unsigned javaEvents = 0;

    // #341 line-wide fallback, cached per focus (review #349): the character at the caret or the MSAA
    // system caret is re-asked only on a real caret/focus event, a changed line rect, or at most every
    // 250 ms from the backstop poll, and "caret ignored" is logged only when the outcome changes.
    struct LineWideCache {
        unsigned gen = ~0u;          // focusGen it belongs to
        RECT line{};                 // the line-wide rect it answered
        bool ok = false;
        RECT rc{};
        const char* src = "";
        ULONGLONG retryAt = 0;
    } lineWide;

    // #341: a UIA caret that is still the whole line (VS Code / Electron: 263,1752 3330x44, and a 3330x3
    // strip) says nothing about where the caret is. The character at the caret, when the editor exposes
    // it, gives the real x; else Chromium's system caret object for screen magnifiers (OBJID_CARET); else
    // no caret rather than a guess. Only for a collapsed range: a real selection keeps its own rect.
    bool fixLineWide(IUIAutomationTextRange* range, RECT& rc, const char*& src, bool fromPoll) {
        const ULONGLONG now = GetTickCount64();
        if (lineWide.gen == focusGen && EqualRect(&lineWide.line, &rc) && fromPoll && now < lineWide.retryAt) {
            if (lineWide.ok) { rc = lineWide.rc; src = lineWide.src; }
            return lineWide.ok;
        }
        RECT out{}; const char* outSrc = src; bool ok = false;
        if (CharRect(range, out)) ok = true;
        else if (MsaaCaret(out)) { ok = true; outSrc = "msaa-caret"; }
        const bool changed = lineWide.gen != focusGen || ok != lineWide.ok;
        if (!ok && changed && log_.load())
            wind::Log(wind::LogLevel::Info, "track", "caret ignored (whole line %ldx%ld, no system caret)",
                      rc.right - rc.left, rc.bottom - rc.top);
        lineWide.gen = focusGen; lineWide.line = rc; lineWide.ok = ok; lineWide.rc = out; lineWide.src = outSrc;
        lineWide.retryAt = now + 250;
        if (ok) { rc = out; src = outSrc; }
        return ok;
    }

    // Caret, fastest source first. Releases everything it acquires.
    // VS Code's editor (and Monaco elsewhere) is an EditContext element, "native-edit-context",
    // whose UIA caret and selection stay at the START of the line wherever the caret is on it
    // (probe 2026-10-04: x=263 through End, typing and arrows). Chromium's MSAA system caret for
    // magnifiers tracks it exactly, so for that element only the MSAA caret wins when it is on
    // the same line. Not for other Chromium text (Edge textareas): their UIA caret is right and
    // the MSAA one lags it by about 100 ms. The class is asked once per focus; the backstop poll
    // reuses the last MSAA answer for 100 ms, a caret event always asks fresh.
    struct EditContextCache {
        unsigned gen = ~0u; HWND fg = nullptr; bool is = false;
        bool xterm = false;   // an xterm.js input textarea (caret_rect.h IsXtermInput)
        bool have = false; RECT msaa{}; ULONGLONG at = 0;
    } edc;
    // The focused element's class, asked once per focus. Keyed on the window too: a resolve can run
    // before the next app's focus event arrives, and a stale "is VS Code" must never send MSAA
    // queries into another app (field: Notepad tracking went silent for 2.5 s right after leaving
    // VS Code).
    void focusClass(IUIAutomationElement* el) {
        const HWND fgNow = GetForegroundWindow();
        if (edc.gen == focusGen && edc.fg == fgNow) return;
        edc = EditContextCache{}; edc.gen = focusGen; edc.fg = fgNow;
        BSTR cls = nullptr;
        const ULONGLONG c0 = GetTickCount64();
        const HRESULT hr = el->get_CurrentClassName(&cls);
        if (GetTickCount64() - c0 > 100)
            wind::Log(wind::LogLevel::Info, "track", "slow class name %llums", GetTickCount64() - c0);
        if (SUCCEEDED(hr) && cls) {
            edc.is = wcscmp(cls, L"native-edit-context") == 0;
            edc.xterm = wind::IsXtermInput(cls);
            SysFreeString(cls);
        }
    }
    // False only when this IS an EditContext element and MSAA gave no caret: the UIA rect is then
    // the start of the line, which is wrong, so the caller reports not-found instead of it.
    bool editContextCaret(IUIAutomationElement* el, RECT& rc, const char*& src, bool fromPoll) {
        if (!el) return true;
        focusClass(el);
        if (!edc.is) return true;
        const ULONGLONG now = GetTickCount64();
        if (!(fromPoll && edc.have && now - edc.at < 100)) {
            RECT m{};
            edc.have = MsaaCaret(m);
            if (edc.have) edc.msaa = m;
            edc.at = now;
        }
        if (!edc.have) return false;
        const LONG lineH = rc.bottom - rc.top;
        const LONG dy = edc.msaa.top - rc.top;
        if ((dy < 0 ? -dy : dy) > (lineH > 16 ? lineH / 2 : 8)) return true;   // another line: stale, keep UIA
        rc = edc.msaa;
        src = "msaa-editcontext";
        return true;
    }
    // elB: the focused element's bounds (empty = unknown).
    bool findCaret(IUIAutomationElement* el, const RECT& elB, RECT& rc, const char*& src, bool fromPoll) {
        // An xterm.js terminal (Prism, VS Code's terminal...): its input textarea is the cursor cell,
        // moved on every cursor move, while Chromium's text range rect for it goes stale for seconds
        // (field 2026-10-12, Prism: 60 moves of the textarea, 6 changes of its selection rect).
        if (el) {
            focusClass(el);
            if (edc.xterm && elB.right > elB.left && elB.bottom > elB.top) { rc = elB; src = "xterm-input"; return true; }
        }
        if (Win32Caret(rc)) { src = "win32"; return true; }
        if (!el) return false;
        bool ok = false;
        bool lwFailed = false; RECT lwRect{};   // a line-wide rect whose fix already failed in this call
        IUIAutomationTextPattern2* tp2 = nullptr;
        if (SUCCEEDED(el->GetCurrentPatternAs(UIA_TextPattern2Id, __uuidof(IUIAutomationTextPattern2), (void**)&tp2)) && tp2) {
            BOOL active = FALSE; IUIAutomationTextRange* cr = nullptr;
            if (SUCCEEDED(tp2->GetCaretRange(&active, &cr)) && cr) {
                if (active && RangeRect(cr, rc)) {
                    ok = true; src = "uia-caret";
                    if (wind::IsLineWideCaret(rc.left, rc.top, rc.right, rc.bottom))   // a caret range is collapsed
                    {
                        const RECT wide = rc;
                        ok = fixLineWide(cr, rc, src, fromPoll);
                        if (!ok) { lwFailed = true; lwRect = wide; }
                    }
                }
                cr->Release();
            }
            tp2->Release();
        }
        if (ok) return editContextCaret(el, rc, src, fromPoll);
        IUIAutomationTextPattern* tp = nullptr;
        if (SUCCEEDED(el->GetCurrentPatternAs(UIA_TextPatternId, __uuidof(IUIAutomationTextPattern), (void**)&tp)) && tp) {
            IUIAutomationTextRangeArray* sel = nullptr;
            if (SUCCEEDED(tp->GetSelection(&sel)) && sel) {
                int n = 0; sel->get_Length(&n);
                IUIAutomationTextRange* r0 = nullptr;
                if (n > 0 && SUCCEEDED(sel->GetElement(0, &r0)) && r0) {
                    if (RangeRect(r0, rc)) {
                        ok = true; src = "uia-selection";
                        if (wind::IsLineWideCaret(rc.left, rc.top, rc.right, rc.bottom) && RangeIsEmpty(r0)) {
                            // The caret range above already failed on this same rect: a second
                            // character-rect and MSAA round trip would fail the same way.
                            if (lwFailed && EqualRect(&lwRect, &rc)) ok = false;
                            else ok = fixLineWide(r0, rc, src, fromPoll);
                        }
                    }
                    r0->Release();
                }
                sel->Release();
            }
            tp->Release();
        }
        if (ok) ok = editContextCaret(el, rc, src, fromPoll);
        return ok;
    }

    // Java app: the bridge is the only caret source (its Win32/UIA views have no caret). True when the
    // foreground window is a Java window with a bridge; the read lands in javaHave/javaCaret.
    bool readJavaCaret(HWND fg, bool fromPoll) {
        // trackJava=0 (#515): the bridge DLL is never loaded, and a Java app is read like any other.
        const bool java = wantCaret_.load() && wantJava_.load() && IsJavaWindow(fg) &&
                          jab.ensure(fg, tid_.load(), kWakeMsg, log_.load());
        if (java) {
            if (fg != javaWnd) { javaWnd = fg; javaDirty = true; }
            const ULONGLONG now = GetTickCount64();
            // Only after a Java event or window switch (javaDirty), or a retry after a failed read
            // that backs off (250 ms, doubling to 4 s while focus sits on a non-text component): the
            // bridge is never polled at a fixed rate, and unrelated system-wide wakes must not become
            // Java round trips (review #281).
            if (javaDirty || (!javaHave && now >= javaRetryAt)) {
                if (javaDirty) javaBackoff = 0;   // an event or a window switch is fresh evidence
                javaHave = jab.caret(fg, javaCaret);
                javaDirty = false;
                if (javaHave) javaBackoff = 0;
                else {
                    javaBackoff = wind::BackoffMs(javaBackoff, 250, 4000);
                    javaRetryAt = now + javaBackoff;
                }
                if (log_.load()) wind::Log(wind::LogLevel::Info, "track", "java read %s via %s index=%d (poll=%d events=%u): %ld,%ld %ldx%ld",
                                           javaHave ? "ok" : "none", jab.lastSrc(), jab.lastIndex(),
                                           (int)fromPoll, javaEvents, javaCaret.left, javaCaret.top,
                                           javaCaret.right - javaCaret.left, javaCaret.bottom - javaCaret.top);
            }
        }
        return java;
    }
    // Returns true when a focus change could not be answered (the focused-element lookup timed out
    // or came back empty), so the caller keeps it pending and tries again (review 2026-10-09 M5:
    // in slow UIA apps a Tab was otherwise lost for good, because the backstop poll never
    // re-resolves a focus change).
    bool resolve(bool focusChanged, bool fromPoll) {
        if (!active_.load()) return false;
        HWND fg = GetForegroundWindow();
        if (IsOwnOrTooltip(fg)) return false;
        const bool java = readJavaCaret(fg, fromPoll);
        // Slow-resolve log (#365 diagnosis): a cross-process call that blocks stalls ALL tracking.
        const ULONGLONG rs0 = GetTickCount64();
        IUIAutomationElement* el = nullptr;
        bool reused = false;                        // el is the held element, not a fresh lookup
        RECT b{};                                   // the focused element's bounds (empty = unknown)
        // An app with a classic Win32 caret needs no UIA at all while focus-following is off: that
        // caret wins in findCaret anyway. Skipping the lookup matters: GetFocusedElement blocked
        // for 3 s at Notepad's activation (field 2026-10-04), a fixed wait the UIA timeouts do not
        // cap, and it froze tracking into the next app. The caret window's rect stands in for the
        // element bounds (the focus identity and the Gecko check).
        GUITHREADINFO cgi{}; cgi.cbSize = sizeof(cgi);
        const bool win32Only = !java && !wantFocus_.load() &&
            GetGUIThreadInfo(GetWindowThreadProcessId(fg, nullptr), &cgi) && cgi.hwndCaret;
        if (win32Only) GetWindowRect(cgi.hwndCaret, &b);
        else if (focusLookup && !(java && !wantFocus_.load())) {   // a Java caret comes from the bridge: no cross-process lookup unless focus-following needs it
            bool timedOut = false;
            const ULONGLONG hn = GetTickCount64();
            // Never for the 150 ms after a focus change: some apps announce it before they have moved.
            if (heldEl && hn >= freshUntil && wind::HeldFocusUsable(fromPoll, heldGen == focusGen, heldFg == fg, hn - heldAt)) {
                el = heldEl; el->AddRef(); reused = true;
            } else {
                dropHeld();
                el = focusLookup->get(150, timedOut, focusGen);
                if (el) { heldEl = el; el->AddRef(); heldGen = focusGen; heldFg = fg; heldAt = hn; }
            }
            if (timedOut && !lookupStuckLogged && log_.load())
                wind::Log(wind::LogLevel::Info, "track", "focused element lookup not answered in 150 ms: resolving without UIA");
            lookupStuckLogged = timedOut;
        }
        const ULONGLONG rs1 = GetTickCount64();
        const bool focusUnanswered = focusChanged && wantFocus_.load() && !win32Only && !java &&
                                     focusLookup && !el;
        if (el && FAILED(el->get_CurrentBoundingRectangle(&b))) {
            b = RECT{}; dropHeld();   // gone: look again
            // Hung, perhaps: each further call on it could wait out the UIA timeout on this thread.
            if (reused) { el->Release(); el = nullptr; }
        }
        bool focusPublished = false;   // this focus change reached publish() (a same-rect repeat counts)
        // 1. A focus change: follow the focused control (if wanted). Its caret becomes the baseline.
        //    A container-sized focus (the page after leaving a text box, a pane, the window) is not
        //    something the user moved to, so it is skipped (issue #278).
        if (focusChanged && wantFocus_.load() && el && b.right > b.left && b.bottom > b.top) {
            MONITORINFO mi{ sizeof(mi) };
            const bool haveMon = GetMonitorInfoW(MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST), &mi) != 0;
            if (haveMon && IsContainerFocus({ b.left, b.top, b.right, b.bottom },
                                            mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom)) {
                if (log_.load()) wind::Log(wind::LogLevel::Info, "track", "focus skipped (container): %ld,%ld %ldx%ld",
                                           b.left, b.top, b.right - b.left, b.bottom - b.top);
            } else {
                publish(TrackKind::Focus, b.left, b.top, b.right, b.bottom, "uia-focus");
                focusPublished = true;
            }
        }
        if (focusChanged && wantFocus_.load() && !focusPublished) missedFocus = true;
        followCaret(el, b, fg, java, fromPoll, rs0, rs1);
        if (el) el->Release();
        return focusUnanswered;
    }
    // el, b: the focused element and its bounds as resolve found them; rs0/rs1 time the lookup.
    void followCaret(IUIAutomationElement* el, const RECT& b, HWND fg, bool java, bool fromPoll,
                     ULONGLONG rs0, ULONGLONG rs1) {
        // 2. The caret: published only when it moved within the same focus.
        if (wantCaret_.load()) {
            RECT rc{}; const char* src = "";
            const ULONGLONG fc0 = GetTickCount64();
            const bool found = java ? (javaHave ? (rc = javaCaret, src = "java", true) : false) : findCaret(el, b, rc, src, fromPoll);
            const ULONGLONG fc1 = GetTickCount64();
            if (fc1 - rs0 > 200)
                wind::Log(wind::LogLevel::Info, "track", "slow resolve %llums (focused element %llums, caret %llums, src %s, poll=%d)",
                          fc1 - rs0, rs1 - rs0, fc1 - fc0, found ? src : "-", (int)fromPoll);
            if (found) {
                // #337: a caret rect that also spans blank lines above (Chromium web editors, both its
                // UIA and Win32 carets) is trimmed to one line at its bottom, the real caret line. The
                // line height is per focus; Java carets come from the bridge and are left alone.
                wind::FocusKey key;   // built only after a focus change, its one use
                if (caretGen != focusGen) {
                    key = buildFocusKey(fg, el, b);
                    if (wind::SameFocus(key, baseKey)) {
                        caretGen = focusGen;   // same control: keep following (no new baseline)
                        if (log_.load()) wind::Log(wind::LogLevel::Info, "track", "focus repeat (same control): caret still followed");
                    }
                }
                if (caretGen != focusGen) { caretLine = wind::CaretLineState{}; caretHold = wind::CaretHoldState{}; caretGhost = wind::CaretGhostState{}; }
                const wind::TrackBox elemBox{ b.left, b.top, b.right, b.bottom };
                preferMsaaIfSuspect(rc, src, java, elemBox);
                if (!java) trimCaret(rc);
                if (caretGen != focusGen) {
                    caretGen = focusGen; lastCaret = rc; baseKey = key;        // baseline, not followed
                    wind::NoteFollowedCaret((int)rc.left, (int)rc.top, (int)rc.bottom, caretGhost);
                    if (log_.load()) wind::Log(wind::LogLevel::Info, "track", "caret baseline via %s: %ld,%ld", src, rc.left, rc.top);
                } else if (!EqualRect(&rc, &lastCaret)) {
                    lastCaret = rc;
                    // In a Gecko browser (Firefox, Zen, LibreWolf...: one window class), a caret
                    // outside its own element is a bad report, not a place to look (a zoomed iframe,
                    // issue #278; its UIA caret was wrong too, so there is no source to fall back
                    // to): the view stays where it is. Since #561 the same holds for every UIA caret
                    // MSAA could not replace above (Chromium's fixed rect below Prism's dialog input).
                    // src is read after the MSAA swap above; the terminal check runs only when needed.
                    const bool geckoOrUia = IsGeckoWindow(fg) || src[0] == 'u';
                    switch (wind::ClassifyCaret({ rc.left, rc.top, rc.right, rc.bottom }, elemBox, geckoOrUia,
                                                [&] { return !(el && edc.xterm) && IsTerminalWindow(fg); },
                                                caretGhost)) {
                    case wind::CaretSkip::OutsideElement:
                        if (log_.load()) wind::Log(wind::LogLevel::Info, "track", "caret skipped (outside its element %ld,%ld %ldx%ld) via %s: %ld,%ld",
                                                   b.left, b.top, b.right - b.left, b.bottom - b.top, src, rc.left, rc.top);
                        break;
                    case wind::CaretSkip::ParkedTerminal:
                        // A TUI's parked cursor (Claude Code): the view stays where the user types.
                        if (log_.load()) wind::Log(wind::LogLevel::Info, "track", "caret skipped (parked terminal cursor) via %s: %ld,%ld",
                                                   src, rc.left, rc.top);
                        break;
                    case wind::CaretSkip::LineEndGhost:
                        // A line-end ghost (#387): the view stays on the text until the next real caret.
                        if (log_.load()) wind::Log(wind::LogLevel::Info, "track", "caret skipped (line-end ghost) via %s: %ld,%ld %ldx%ld",
                                                   src, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top);
                        wind::NoteGhostHeld((int)rc.left, (int)rc.top, (int)rc.bottom, caretGhost);
                        break;
                    case wind::CaretSkip::None:
                        wind::NoteFollowedCaret((int)rc.left, (int)rc.top, (int)rc.bottom, caretGhost);
                        publish(TrackKind::Caret, rc.left, rc.top, rc.right, rc.bottom, src);
                        break;
                    }
                }
            }
        }
    }
    // The identity of the focus a caret belongs to: the foreground window, its focused HWND and
    // the focused element's bounds.
    wind::FocusKey buildFocusKey(HWND fg, IUIAutomationElement* el, const RECT& b) const {
        wind::FocusKey key;
        GUITHREADINFO gi{}; gi.cbSize = sizeof(gi);
        GetGUIThreadInfo(GetWindowThreadProcessId(fg, nullptr), &gi);
        key.fg = fg; key.focus = gi.hwndFocus;
        // An xterm.js input moves with its cursor: its bounds are the caret, not an identity.
        if (!(el && edc.xterm)) { key.l = b.left; key.t = b.top; key.r = b.right; key.b = b.bottom; }
        key.valid = fg != nullptr;
        return key;
    }
    // Chromium's UIA selection puts the caret after a trailing space, or near the end of a
    // line about to wrap, at the line's right end (#387 ghosts; Discord field 2026-11-06:
    // for most letters in the last ~380 px of a line it reported only that ghost, so the
    // view moved once per word). Its MSAA system caret had every letter right, with no
    // ghost. So when UIA reports a ghost, ask MSAA and follow it instead; only when MSAA
    // has nothing better is the ghost skipped in followCaret.
    // A wrapped message moves the ghost up a line per line of text, and close to the box
    // end it is too near to look like a jump, but its height is always off the line's.
    // #561: a UIA caret outside its own focused element is suspect too (Prism's new-folder
    // dialog, Electron, field 2026-11-10: a fixed 2070,1170 below the 1520,1022 852x86
    // input on every keystroke). MSAA's caret replaces it only from inside the element.
    void preferMsaaIfSuspect(RECT& rc, const char*& src, bool java, const wind::TrackBox& elemBox) {
        const bool uiaOutside = !java && src[0] == 'u' &&
            !CaretInsideElement({ rc.left, rc.top, rc.right, rc.bottom }, elemBox);
        if (!java && src[0] == 'u' &&
            (uiaOutside ||
             wind::IsLineEndGhost((int)rc.left, (int)rc.top, (int)rc.bottom, caretGhost) ||
             wind::IsOffLineHeight((int)rc.top, (int)rc.bottom, caretLine.lineH))) {
            RECT m{};
            if (MsaaCaret(m) && !EqualRect(&m, &rc) &&
                CaretInsideElement({ m.left, m.top, m.right, m.bottom }, elemBox) &&
                !wind::IsLineEndGhost((int)m.left, (int)m.top, (int)m.bottom, caretGhost)) {
                if (log_.load() && !EqualRect(&m, &lastCaret))
                    wind::Log(wind::LogLevel::Info, "track", "uia suspect %ld,%ld %ldx%ld: msaa caret %ld,%ld instead",
                              rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, m.left, m.top);
                if (rc.left - m.left > (m.bottom - m.top) * wind::kGhostJumpLines)
                    wind::NoteKnownGhost((int)rc.left, (int)rc.top, (int)rc.bottom, caretGhost);
                rc = m; src = "msaa";
            }
        }
    }
    // #337 trim of a tall caret rect to one line, then the mid-scroll hold. Not for Java carets.
    void trimCaret(RECT& rc) {
        const LONG rawTop = rc.top;
        int top = (int)rc.top;
        wind::TrimTallCaret(top, (int)rc.bottom, caretLine);
        rc.top = top;
        if (rc.top != rawTop && log_.load())
            wind::Log(wind::LogLevel::Info, "track", "caret trimmed (tall %ld px rect) to %ld px line", rc.bottom - rawTop, rc.bottom - rc.top);
        // A new line reported part-way through the page's scroll stays on the current line.
        int bot = (int)rc.bottom; top = (int)rc.top;
        if (wind::HoldMidScrollCaret((int)rc.left, top, bot, caretLine.lineH, caretHold) && log_.load())
            wind::Log(wind::LogLevel::Info, "track", "caret held on its line (mid-scroll report %ld-%ld)", rc.top, rc.bottom);
        rc.top = top; rc.bottom = bot;
    }
};

void FocusRun::ensureUia() {
    if (uiaTried) return;
    uiaTried = true;
    CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation), (void**)&uia);
    // Every UIA call is a round trip into the target app, and one app that does not answer stalls
    // ALL tracking for the default timeouts (field 2026-10-04: GetFocusedElement blocked 3016 ms
    // right after an app switch, and the next app's typing went unfollowed). Cap both waits: a slow
    // app now costs at most half a second, and the backstop poll simply asks again.
    if (uia) {
        IUIAutomation2* uia2 = nullptr;
        if (SUCCEEDED(uia->QueryInterface(__uuidof(IUIAutomation2), (void**)&uia2)) && uia2) {
            uia2->put_ConnectionTimeout(500);
            uia2->put_TransactionTimeout(500);
            uia2->Release();
        }
    }
    if (uia) focusLookup = std::make_unique<FocusLookup>(uia);
    if (uia) { fh = new FocusHandler(); if (FAILED(uia->AddFocusChangedEventHandler(nullptr, fh))) { fh->Release(); fh = nullptr; } }
}

void FocusRun::setUp() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    // Following off: no system-wide UIA focus subscription and no lookup thread until it is needed.
    if (tracker.wantTracking_) ensureUia();
    h1 = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, FocusTrackImpl::OnWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    h2 = SetWinEventHook(EVENT_SYSTEM_MENUPOPUPSTART, EVENT_SYSTEM_MENUPOPUPSTART, nullptr, FocusTrackImpl::OnWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    h3 = SetWinEventHook(EVENT_OBJECT_FOCUS, EVENT_OBJECT_FOCUS, nullptr, FocusTrackImpl::OnWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    h5 = SetWinEventHook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED, nullptr, FocusTrackImpl::OnPanelEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    h6 = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_HIDE, nullptr, FocusTrackImpl::OnPanelEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    // A panel already open when we start raised its event before the hooks existed (review #284).
    FocusTrackImpl::RescanPanels();
    retune(active_.load());   // an activation that raced thread start-up is picked up here
}

void FocusRun::messageLoop(MSG& m) {
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (m.message == kActiveMsg) { retune(m.wParam != 0); continue; }
        if (m.message == kPollMsg) { rearmPoll(active_.load()); continue; }
        if (m.message == kWakeMsg) {
            if (m.wParam == EVENT_OBJECT_FOCUS || m.wParam == EVENT_SYSTEM_FOREGROUND || m.wParam == EVENT_SYSTEM_MENUPOPUPSTART) {
                pendingFocus = true;
                ++focusGen;          // at ARRIVAL: see the baseline note above resolve
                freshUntil = GetTickCount64() + 150;
            } else if (m.wParam == 0) {
                pendingCaret = true;
                ++focusGen;          // (re)activation: the caret found now is a baseline too
                baseKey = wind::FocusKey{};   // never a "repeat" of a focus from before the zoom-in
                missedFocus = true;           // nor a repeat of a report from before it
            } else if (m.wParam == JavaBridge::kJavaFocus) {
                pendingFocus = true; javaDirty = true; ++javaEvents;
                ++focusGen;          // a Java focus change: its caret is a baseline, like any other
            } else if (m.wParam == JavaBridge::kJavaCaret) {
                pendingCaret = true; javaDirty = true; ++javaEvents;
            } else {
                pendingCaret = true;
            }
            if (!coalesce) coalesce = SetTimer(nullptr, kCoalesceTimer, 30, nullptr);   // NVDA's ~30 ms
        } else if (m.message == WM_TIMER && m.wParam == coalesce && coalesce) {
            KillTimer(nullptr, coalesce); coalesce = 0;
            const bool unanswered = resolve(pendingFocus, false);
            pendingCaret = false;
            // Bounded: a hung app answers nothing, and each try can hold this thread 150 ms.
            if (pendingFocus && unanswered && focusRetries < 3) {
                ++focusRetries;
                coalesce = SetTimer(nullptr, kCoalesceTimer, 30, nullptr);
            } else {
                pendingFocus = false;
                focusRetries = 0;
            }
        } else if (m.message == WM_TIMER && m.wParam == g_panelTimer && g_panelTimer) {
            FocusTrackImpl::CheckPanel();
        } else if (m.message == WM_TIMER) {
            if (active_.load() && wantCaret_.load()) resolve(false, GetTickCount64() >= freshUntil);   // backstop poll
        }
        TranslateMessage(&m); jab.dispatch(m);   // SEH-guarded while a Java bridge is loaded (#515)
    }
}

void FocusRun::tearDown() {
    if (pollTimer) KillTimer(nullptr, pollTimer);
    if (g_panelTimer) { KillTimer(nullptr, g_panelTimer); g_panelTimer = 0; }
    for (HWINEVENTHOOK h : { h1, h2, h3, h4, h5, h6 }) if (h) UnhookWinEvent(h);
    if (uia && fh) uia->RemoveFocusChangedEventHandler(fh);
    if (fh) fh->Release();
    dropHeld();
    focusLookup.reset();
    if (uia) uia->Release();
    CoUninitialize();
}

void FocusTracker::run() {
    SetThreadDescription(GetCurrentThread(), L"Wind focus tracker");
    // Create the queue BEFORE publishing the thread id: a WM_QUIT posted to a thread without a
    // queue is lost, and stop() would then join forever.
    MSG m; PeekMessageW(&m, nullptr, WM_USER, WM_USER, PM_NOREMOVE);   // make the queue exist
    tid_ = GetCurrentThreadId();
    if (stopRequested_.load()) { tid_ = 0; return; }
    FocusRun r(*this);
    r.setUp();
    r.messageLoop(m);
    r.tearDown();
    tid_ = 0;
}
}  // namespace wind
