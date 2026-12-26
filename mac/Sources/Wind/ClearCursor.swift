// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
import AppKit
import ObjectiveC
import QuartzCore

// The real cursor while Wind draws its own (render, and Wind's cursor on macOS zoom): shown, but with a
// transparent image, instead of hidden.
//
// Why not hide it: SwiftUI ignores hover whenever the system says the cursor is hidden. It asks
// +[NSCursor _isHidden] = !SLCursorIsVisible(), which reads WindowServer's shared scoreboard (the hide
// count byte), so one process hiding the cursor turns off SwiftUI hover in every app. Notification
// Center's banners are SwiftUI `onHover`: zoomed, their close button never came (owner 2026-11-02).
// AppKit tracking areas and mouse-moved hover (Terminal) kept working, which is why only some hover broke.
// research/wind-mac/re/2026-11-02-notification-hover-re.md and -repro.md.
//
// How: with SetsCursorInBackground, Wind sets a transparent cursor. Apps set their own cursor whenever
// the shape should change (I-beam over text, resize edges); each set bumps the cursor seed on the
// scoreboard page. A thread reads the seed every 2 ms; on a change that is not Wind's it keeps the app's
// cursor as the shape Wind draws, then sets the transparent one again (measured 2026-11-02 against an app
// that sets a cursor on every mouse move: about 0.2 ms from the app's set to Wind's, and the app's
// cursor in none of ~580 captured frames). When Wind exits or crashes WindowServer drops its cursor and
// shows the app's again; if Wind's main thread stalls, the thread stops re-setting it and puts the app's
// cursor back, so a stuck Wind never leaves the pointer invisible.
//
// Chromium apps (ChatGPT, Chrome, Electron) set the cursor on every mouse move, not on a shape change:
// -[RenderWidgetHostViewCocoa mouseEvent:]. AppKit normally drops such a repeat, unless the cursor seed
// moved since, and Wind's own transparent set moves it. So every move put the real, unmagnified cursor up
// until the poll cleared it: the tiny cursor flickering over ChatGPT (owner 2026-11-04; 1-4% of samples,
// scripts/churn_truth.py). The same shape set twice within a second is that signature: the poll thread then
// hides the real cursor as well, which no set can show through, until the sets stop (recheckHover then). On that thread and
// with a hide of its own (the hide count is per process, so it balances with the main thread's): each is a
// WindowServer call of 10-30 ms as windows change, too long for the tick. SwiftUI hover is off only for
// that long, and an app under a banner gets no moves.
extension NSImage {
    /// The pixels of the representation that gets drawn: what a cursor compare needs. tiffRepresentation encoded
    /// every representation (about 0.3 ms and 580 KB per arrow; this is about 5 us and 18 KB, 2026-12-23 swarm).
    var cursorKey: Data? {
        var r = CGRect(origin: .zero, size: size)
        return cgImage(forProposedRect: &r, context: nil, hints: nil)?.dataProvider?.data as Data?
    }
}

final class ClearCursor: @unchecked Sendable {
    static let shared = ClearCursor()

    private let lock = NSLock()
    private var active = false
    private var session = 0                 // a thread runs while its session is the current one
    private var appCursor: NSCursor?        // what apps set last: the shape Wind draws
    private var appKey: Data?               // its pixels: a repeat of the same shape is not a change
    private var repeatAt = 0.0              // the last set repeating the shape
    private var busyUntil = 0.0
    // Held across the poll thread's WindowServer calls, so that none outlives stop(). Separate from `lock`,
    // which the tick takes every frame: across a set it held the tick 10-19 ms as windows came and went
    // (2026-11-04). Order: wsLock, then lock.
    private let wsLock = NSLock()
    private var repeatHidden = false        // the poll thread's own hide
    private var lastForeign = 0.0
    private static let repeatWithin = 1.0, busyHold = 0.5
    /// The poll's sleep in microseconds: normally, and for 2 s after an app set its cursor. 250 both: an app's
    /// hover change showed the real cursor on screen in about 1 of 35 changes at 2000/500 with the hide first,
    /// and 0.3 at 250 (scripts/glimpse_truth.py), for no measurable CPU (Wind 3.8% against 3.9% at 3x).
    static let pollUs: (UInt32, UInt32) = {
        #if WIND_TEST_CHANNEL
        if let v = ProcessInfo.processInfo.environment["WIND_CLEAR_POLL_US"]?.split(separator: ",").compactMap({ UInt32($0) }), v.count == 2 { return (v[0], v[1]) }
        #endif
        return (250, 250)
    }()
    /// The poll's sleep while its busy hide holds: nothing an app sets is seen then, and the only thing to catch is an
    /// app switch showing the cursor through the hide (2026-12-24).
    static let hiddenUs: UInt32 = {
        #if WIND_TEST_CHANNEL
        if let v = ProcessInfo.processInfo.environment["WIND_CLEAR_HIDDEN_US"].flatMap({ UInt32($0) }) { return v }
        #endif
        return 1000
    }()
    private var shapeGen = 0
    private var ours: UInt32 = 0            // the seed of Wind's own transparent set
    private var beat = 0.0                  // main thread alive (a timer while active)
    private var stalled = false
    private var resetCount = 0              // transparent sets after another process's set (tests)
    private var foreignCount = 0
    private var nilReads = 0                // the current cursor could not be read (MB32): treated as foreign
    private var refusedSets = 0             // Wind's transparent set read back as another cursor: refused, or raced (Health)
    private var nilReadBacks = 0            // ... read back as nothing (nil)
    private var ownCount = 0                // Wind's own windows' cursor sets turned transparent at the source (tests)
    #if WIND_TEST_CHANNEL
    private var pollCounts = [0, 0, 0, 0]   // looks while the busy hide holds, app sets left unanswered, probes, shown through the hide
    /// The busy hide's counts (tests, perf_bench).
    var busyCounts: [Int] { lock.lock(); defer { lock.unlock() }; return pollCounts }
    private func countPoll(_ i: Int) { lock.lock(); pollCounts[i] += 1; lock.unlock() }
    #endif
    private var beatTimer: Timer?
    /// Wind's transparent cursor. Its size and hotspot are its signature: a read of the system cursor
    /// that shows them is Wind's own set, not an app's.
    private static let clearSize = NSSize(width: 7, height: 5)
    private static let clearHot = NSPoint(x: 3, y: 2)
    private let clear = NSCursor(image: NSImage(size: ClearCursor.clearSize, flipped: false) { _ in true }, hotSpot: ClearCursor.clearHot)

    /// Seed changes seen and transparent re-sets so far (tests).
    var counts: [Int] { lock.lock(); defer { lock.unlock() }; return [foreignCount, resetCount, ownCount, nilReads, refusedSets, nilReadBacks] }

    /// Wind's main thread is quiet and the app's cursor is shown on purpose (Health).
    var isStalled: Bool { lock.lock(); defer { lock.unlock() }; return active && stalled }

    /// For a health event: the poll's state now.
    var diagnostics: String {
        lock.lock(); defer { lock.unlock() }
        return "clear=\(active ? 1 : 0) stalled=\(stalled ? 1 : 0) repeatHidden=\(repeatHidden ? 1 : 0) oursKnown=\(ours != 0 ? 1 : 0) appSets=\(foreignCount) clearSets=\(resetCount) nilReads=\(nilReads) refusedSets=\(refusedSets) nilReadBacks=\(nilReadBacks)"
    }

    /// Wind's transparent cursor, by its signature (Health's sampler, off the main thread).
    static func isClearShape(_ c: NSCursor) -> Bool { c.image.size == clearSize && c.hotSpot == clearHot }

    /// True while the real cursor is shown transparent.
    var isActive: Bool { lock.lock(); defer { lock.unlock() }; return active }

    /// The cursor Wind should draw and a counter that changes with it. While active it is the app's
    /// cursor kept from before Wind's transparent set; otherwise the system cursor.
    func shape() -> (cursor: NSCursor?, gen: Int) {
        lock.lock()
        if active { let r = (appCursor, shapeGen); lock.unlock(); return r }
        lock.unlock()
        return (NSCursor.currentSystem, -1)
    }

    /// shape() with the pixels the poll already read for it while active (nil key otherwise): the drawn cursor needs no second read.
    func shapeAndKey() -> (cursor: NSCursor?, gen: Int, key: Data?) {
        lock.lock()
        if active { let r = (appCursor, shapeGen, appKey); lock.unlock(); return r }
        lock.unlock()
        return (NSCursor.currentSystem, -1, nil)
    }

    /// The shape counter alone (cheap; -1 while inactive).
    var generation: Int { lock.lock(); defer { lock.unlock() }; return active ? shapeGen : -1 }

    /// Start (or keep) the transparent real cursor. Main thread; cheap when already active.
    func start() {
        lock.lock()
        if active { beat = CACurrentMediaTime(); lock.unlock(); return }
        lock.unlock()
        SkyLight.allowBackgroundCursor()
        SkyLight.setOwnsCursor(true)                    // over the Dock Wind's sets are refused otherwise
        ClearCursor.hookOwnSets()
        let first = NSCursor.currentSystem
        lock.lock()
        active = true; stalled = false; session += 1
        // The key goes with the shape: a key left from the last session (an arrow) made the next arrow read
        // a repeat, and a first-frame I-beam was drawn until Wind zoomed out (owner 2026-11-07).
        if let c = first, !isClear(c) { appCursor = c; appKey = nil; shapeGen += 1 }
        beat = CACurrentMediaTime()
        let s = session
        lock.unlock()
        setClear()
        let t = Thread { [weak self] in self?.poll(session: s) }
        t.name = "wind.clearcursor"; t.qualityOfService = .userInteractive
        t.start()
        beatTimer?.invalidate()
        // In common modes: a default-mode timer stops while a menu tracks, and with the pointer still in
        // Wind's own menu-bar menu the poll thread took that for a stall and showed the app's cursor, tiny
        // and unmagnified, after 1.5 s (2026-11-03).
        let bt = Timer(timeInterval: 0.25, repeats: true) { [weak self] _ in
            guard let self else { return }
            self.lock.lock(); self.beat = CACurrentMediaTime(); self.lock.unlock()
        }
        RunLoop.main.add(bt, forMode: .common)
        beatTimer = bt
    }

    /// Back to the app's cursor. Main thread.
    func stop() {
        lock.lock()
        guard active else { lock.unlock(); return }
        active = false; session += 1; busyUntil = 0
        let app = appCursor
        lock.unlock()
        beatTimer?.invalidate(); beatTimer = nil
        wsLock.lock()                                   // an in-flight set of the poll thread finishes first
        (app ?? NSCursor.arrow).set()                   // while Wind still owns the cursor (over the Dock)
        if repeatHidden { CGDisplayShowCursor(CGMainDisplayID()); repeatHidden = false }
        wsLock.unlock()
        SkyLight.updateOwnsCursor()                     // then give it back, unless Wind still hides it
    }

    /// The system cursor reads as Wind's transparent one (what the owner sees: tests).
    var systemIsClear: Bool { NSCursor.currentSystem.map(isClear) ?? false }

    private func isClear(_ c: NSCursor) -> Bool {
        c.image.size == ClearCursor.clearSize && c.hotSpot == ClearCursor.clearHot
    }

    /// Set the transparent cursor. From the poll thread (`session`) only while that session is still
    /// the active one, checked under `wsLock` held across the set: otherwise stop() could put the app's
    /// cursor back between the check and the set, leaving the real cursor transparent at 1x.
    @discardableResult
    private func setClear(session s: Int? = nil) -> Bool {
        wsLock.lock()
        lock.lock()
        let mine = session
        let current = s.map { active && mine == $0 } ?? true
        lock.unlock()
        guard current else { wsLock.unlock(); return false }
        clear.set()
        let seed = SkyLight.cursorSeed
        wsLock.unlock()
        // An app's set can land between Wind's set and the seed read: then that seed is the app's, and
        // taking it as Wind's would leave the app's cursor showing unzoomed until its next set. 0 never
        // matches, so the poll handles it as an app's set. Read outside the lock: it is a WindowServer
        // round trip (up to 10 ms) and the main thread takes this lock every tick.
        let back = NSCursor.currentSystem
        let clearNow = back.map(isClear) == true
        lock.lock()
        if session == mine { ours = clearNow ? seed : 0; if !clearNow { if back == nil { nilReadBacks += 1 } else { refusedSets += 1 } } }
        lock.unlock()
        return true
    }

    // Wind's own windows (Settings, a WKWebView, foreground while open) set the cursor in THIS process:
    // WebKit on every hover change (the pointing hand over links and controls), AppKit's cursor rects.
    // Caught only by the seed poll, each set showed the real, unmagnified cursor until the poll's re-set
    // (up to 2 ms), so it reached the screen in a frame now and then: over the zoomed Settings window
    // the real cursor showed in 5% of 5 ms samples, about 20 glimpses a second (owner 2026-11-03: "in
    // settings the tiny cursor reappears"). Here such a set is taken at the source while active: its
    // cursor becomes the shape Wind draws and the transparent one is set instead, so it never shows.
    private typealias SetIMP = @convention(c) (NSCursor, Selector) -> Void
    nonisolated(unsafe) private static var originalSet: SetIMP?
    private static let setSel = #selector(NSCursor.set)

    /// Replace -[NSCursor set] in Wind's process once (main thread).
    private static func hookOwnSets() {
        guard originalSet == nil, let m = class_getInstanceMethod(NSCursor.self, setSel) else { return }
        let block: @convention(block) (NSCursor) -> Void = { c in ClearCursor.shared.ownSet(c) }
        originalSet = unsafeBitCast(method_setImplementation(m, imp_implementationWithBlock(block)), to: SetIMP.self)
    }

    private func ownSet(_ c: NSCursor) {
        guard let orig = ClearCursor.originalSet else { return }
        if c === clear { orig(c, ClearCursor.setSel); return }   // Wind's own transparent set (setClear, under the lock)
        lock.lock()
        // Passed through when not active (stop() puts the app's cursor back after clearing `active`) or
        // while the main thread is stalled (the poll thread puts the app's cursor back).
        guard active && !stalled else { lock.unlock(); orig(c, ClearCursor.setSel); return }
        appCursor = c; appKey = nil; shapeGen += 1; ownCount += 1
        orig(clear, ClearCursor.setSel)
        // Not taken as Wind's seed without a read of the system cursor (a WindowServer round trip, too
        // slow for every hover change on the main thread): 0 lets the poll check it off the main thread.
        ours = 0
        lock.unlock()
    }

    /// The poll thread's hide while an app repeats its cursor. Checked again under `wsLock`: stop() has
    /// the last word, or a hide could land after its show and leave the cursor hidden at 1x.
    private func repeatHide(_ on: Bool, session s: Int) {
        wsLock.lock(); defer { wsLock.unlock() }
        lock.lock(); let current = active && session == s; lock.unlock()
        guard current else { return }
        let shownAnyway = on && repeatHidden && SkyLight.scoreboardShown    // an app switch shows it through a hide
        if on == repeatHidden && !shownAnyway { return }
        #if WIND_TEST_CHANNEL
        if shownAnyway { countPoll(3) }
        #endif
        if !on || shownAnyway { CGDisplayShowCursor(CGMainDisplayID()) }
        if on { CGDisplayHideCursor(CGMainDisplayID()) }
        repeatHidden = on
    }

    /// The hide just ended. Hover that came while it lasted was ignored, and with the hand already still
    /// nothing looks again: a banner's close button stayed away until the next event, a zoom for one (owner
    /// 2026-11-04). A mouse move of no distance makes the system look. Only here: render never zooms macOS,
    /// so the pointer stays where it is. The app's set that answers it, over the app that repeats, starts a
    /// new count: this cannot go round.
    private func recheckHover() {
        lock.lock(); repeatAt = 0; lock.unlock()
        guard let at = CGEvent(source: nil)?.location,
              let e = CGEvent(mouseEventSource: nil, mouseType: .mouseMoved, mouseCursorPosition: at, mouseButton: .left) else { return }
        e.setIntegerValueField(.eventSourceUserData, value: ClearCursor.recheckMark)   // Wind's own
        e.post(tap: .cghidEventTap)
    }

    // Hiding the real cursor while the pointer moved (0.5.2-0.5.3) kept every app's set off screen, but SwiftUI
    // hover came late, some clicks were lost and AppKit tooltips needed a flash to start: removed (owner 2026-11-07:
    // instant hover and clicks over the occasional tiny cursor). See docs/architecture.md.
    static let recheckMark: Int64 = 0x57494E44         // "WIND": Wind's own zero-distance move

    /// A hide around the read of an app's cursor. Its own count, balanced by quickShow whatever stop() did
    /// meanwhile (the hide count is per process).
    private func quickHide(session s: Int) -> Bool {
        wsLock.lock(); defer { wsLock.unlock() }
        lock.lock(); let current = active && session == s; lock.unlock()
        guard current else { return false }
        CGDisplayHideCursor(CGMainDisplayID())
        return true
    }
    private func quickShow() {
        wsLock.lock(); CGDisplayShowCursor(CGMainDisplayID()); wsLock.unlock()
    }
    static let hideFirst: Bool = {
        #if WIND_TEST_CHANNEL
        if ProcessInfo.processInfo.environment["WIND_HIDE_FIRST"] == "0" { return false }
        #endif
        return true
    }()

    #if WIND_TEST_CHANNEL
    /// Test builds (`leaktest on`): the poll stops re-setting the transparent cursor and the arrow is set, a
    /// real leak the health sampler must report (scripts/health_truth.py).
    nonisolated(unsafe) static var testFreeze = false
    func testLeak(_ on: Bool) {
        ClearCursor.testFreeze = on
        if on, let orig = ClearCursor.originalSet { orig(NSCursor.arrow, ClearCursor.setSel) }
    }
    #endif

    // Quiet looks (2026-12-23 swarm, s-idle-1): with no input for a second, no app setting its cursor for two and
    // nothing hidden, the poll waits 4 ms instead of 250 us: 3500 wakeups a second down to about 250 while zoomed and
    // still. Any input (the tap, `poke`) ends the wait at once, so while anything moves or types the looks stay at
    // 250 us, which is what the glimpse rates were measured at. An app changing its cursor with no input at all (a
    // button appearing under a resting pointer) is caught within 4 ms instead of 0.25.
    nonisolated(unsafe) private static var lastInput = 0.0
    nonisolated(unsafe) private static var quietWaiting = false
    private static let wake = DispatchSemaphore(value: 0)
    static let quietAfter = 1.0, quietUs: UInt32 = 4000

    /// Input came (the event tap, main thread): leave a quiet wait now.
    static func poke(_ now: Double) {
        lastInput = now
        if quietWaiting { quietWaiting = false; wake.signal() }
    }

    private func poll(session s: Int) {
        lock.lock(); var last = ours; lock.unlock()     // 0 (start's set raced with an app's): look at once
        var quick = false, hidden = false
        // While the busy hide holds, an app's repeat is not answered with a transparent set (2026-12-24): the real cursor
        // is hidden, and each of Wind's sets moved the cursor seed, which is what let the app's AppKit send its next
        // repeat (it drops a same-cursor set unless the seed moved). Over Chrome that was about 240 sets, reads and
        // re-sets a second on a pan. `dirty`: the real cursor holds the app's image under the hide, so it is set
        // transparent before anything shows it (the hide ending, an app switch showing it through) and probed every
        // 0.1 s, which lets one repeat through to keep the busy hide alive.
        var dirty = false, probeAt = 0.0
        let probeEvery = 0.1
        let (slow, fast) = ClearCursor.pollUs
        // Each pass in its own pool: this thread has no run loop, so the autoreleased cursors and images of every read
        // (NSCursor.currentSystem, its image's pixels) stayed until the session ended. Over Chrome, whose sets the poll
        // reads about 240 times a second while panning, Wind's footprint grew from 16 MB to 2.1 GB in 20 s (2026-12-24).
        while autoreleasepool(invoking: { () -> Bool in
            let t = CACurrentMediaTime()
            lock.lock(); let calm = t - lastForeign > 2 && t >= busyUntil && !stalled; lock.unlock()
            if calm && !hidden && t - ClearCursor.lastInput > ClearCursor.quietAfter && ClearCursor.quietUs > slow {
                ClearCursor.quietWaiting = true
                _ = ClearCursor.wake.wait(timeout: .now() + .microseconds(Int(ClearCursor.quietUs)))
                ClearCursor.quietWaiting = false
            } else {
                usleep(hidden ? ClearCursor.hiddenUs : (quick ? fast : slow))   // faster while an app is setting its cursor
            }
            #if WIND_TEST_CHANNEL
            if ClearCursor.testFreeze { return true }
            #endif
            lock.lock()
            guard active, session == s else { lock.unlock(); return false }
            let now = CACurrentMediaTime()
            quick = now - lastForeign < 2
            let stale = now - beat > 1.5
            let wasStalled = stalled, mine = ours, app = appCursor
            if stale != stalled { stalled = stale }
            let hideNow = !stale && now < busyUntil
            lock.unlock()
            if stale { dirty = false }                  // the app's cursor is set on purpose
            if hideNow || hidden {
                #if WIND_TEST_CHANNEL
                if hideNow { countPoll(0) }
                #endif
                if dirty && !stale && (!hideNow || SkyLight.scoreboardShown || now - probeAt >= probeEvery) {
                    #if WIND_TEST_CHANNEL
                    if hideNow && now - probeAt >= probeEvery { countPoll(2) }
                    #endif
                    guard setClear(session: s) else { return false }
                    dirty = false; probeAt = now
                    lock.lock(); last = ours; lock.unlock()
                }
                repeatHide(hideNow, session: s)
                if hidden && !hideNow && !stale { recheckHover() }
                hidden = hideNow
            }
            if stale {
                // Wind's main thread is stuck: show the app's cursor until it is back.
                if !wasStalled { (app ?? NSCursor.arrow).set(); Health.event("clear-stall", "main thread quiet 1.5 s, the app's cursor shown") }
                return true
            }
            let seed = SkyLight.cursorSeed
            if seed == last && !wasStalled { return true }
            last = seed
            if seed == mine && !wasStalled { return true }
            // Someone else set the cursor (or Wind's own set raced with it): keep theirs as the shape.
            lock.lock(); foreignCount += 1; lastForeign = now; lock.unlock()
            // Hidden first, then read: reading the app's cursor (its image, a WindowServer round trip) took
            // longer than the wait between looks, and the app's cursor showed meanwhile, on 1-2 frames at a
            // hover change (owner 2026-11-05, a file label in a browser; faster looks changed nothing).
            let flash = ClearCursor.hideFirst && !hidden && !wasStalled && quickHide(session: s)
            defer { if flash { quickShow() } }
            let current = NSCursor.currentSystem
            if let c = current, !isClear(c) {
                let answer = !hidden || wasStalled || now - probeAt >= probeEvery
                if answer {
                    guard setClear(session: s) else { return false }   // first: the app's cursor is on screen until then
                    if hidden { dirty = false; probeAt = now }
                } else {
                    dirty = true                        // hidden: left as the app's (see `dirty`)
                    #if WIND_TEST_CHANNEL
                    countPoll(1)
                    #endif
                }
                let key = c.image.cursorKey             // pixels: same size and hotspot can be another cursor
                lock.lock()
                if answer { resetCount += 1; last = ours }
                if active && session == s {
                    if key == appKey {
                        if now - repeatAt < ClearCursor.repeatWithin { busyUntil = now + ClearCursor.busyHold }
                        repeatAt = now
                    } else { appCursor = c; appKey = key; shapeGen += 1 }
                }
                lock.unlock()
                return true
            } else if current != nil && !wasStalled {
                lock.lock(); ours = seed; lock.unlock()   // it is Wind's own transparent cursor
                return true
            }
            // Unreadable (nil): taking it as Wind's own left an app's cursor visible beside the drawn one until
            // the next set (MB32, a candidate for the small dot). Set the transparent one again instead.
            if current == nil { lock.lock(); nilReads += 1; lock.unlock() }
            guard setClear(session: s) else { return false }
            // setClear's own read-back was nil too (ours 0): take the seed of that set as Wind's, or every poll
            // would see it as an app's and set again, 4000 times a second while reads stay nil.
            let after = current == nil ? SkyLight.cursorSeed : 0
            lock.lock(); resetCount += 1; if current == nil && ours == 0 && session == s { ours = after }; last = ours; lock.unlock()
            return true
        }) {}
    }
}
