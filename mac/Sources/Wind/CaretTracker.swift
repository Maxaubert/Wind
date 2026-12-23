// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
import AppKit
import ApplicationServices
import QuartzCore
import WindCore

// Follows the text caret and keyboard focus of the frontmost app through the Accessibility API
// (Wind's focus_track, macOS edition). Publishes a TrackSnapshot with a new seq whenever the
// caret or focused element moves; the view-owner rules decide whether the view follows.
//
// All Accessibility work runs on its own thread: every call is a round trip to the app, and the main
// thread runs the view's tick and the event tap. On the main thread, attaching to the app just activated
// cost 27-58 ms (main CPU about 1 ms, waiting for the app's reply) and held the zoomed view still: the
// owner's hitch "as if it's getting scheduled out" whenever an app opens or a prompt appears (2026-11-04,
// scripts/hitch_truth.py). Fields below are this thread's unless they say otherwise; the main thread gets
// `snapshot` and `onChange`.

final class CaretTracker {
    private(set) var snapshot = TrackSnapshot()     // main thread
    private var published = TrackSnapshot()         // the last one sent to the main thread
    private var loop: CFRunLoop!
    private var live = false                        // `enabled`, as the Accessibility thread sees it
    private let gen = NSLock()
    private var attachGen = 0                       // the newest attach asked for: a queue of switches runs only the last
    private var observer: AXObserver?
    private var appElement: AXUIElement?
    private var pid: pid_t = 0
    private var isTerminal = false

    /// Terminal emulators: TUIs running in them (Claude Code, editors) park the hidden cursor at the
    /// window's right edge while they redraw, for example on every space in Claude Code's prompt.
    static let chromiumBundles: Set<String> = [
        "com.google.Chrome", "com.google.Chrome.beta", "com.google.Chrome.canary", "org.chromium.Chromium",
        "com.brave.Browser", "com.microsoft.edgemac", "company.thebrowser.Browser", "com.vivaldi.Vivaldi",
        "com.operasoftware.Opera",
    ]

    static let terminalBundles: Set<String> = [
        "com.apple.Terminal", "com.googlecode.iterm2", "com.mitchellh.ghostty", "com.github.wez.wezterm",
        "org.alacritty", "net.kovidgoyal.kitty", "dev.warp.Warp-Stable", "co.zeit.hyper",
    ]
    private var seq: UInt = 0
    var enabled = true { didSet { if enabled != oldValue { attachFrontmost() } } }   // main thread
    /// Called on the main thread when a new caret or focus is published (wakes the magnifier).
    var onChange: (() -> Void)?

    init() {
        // Every element, also those read from the app (a timeout set on one element covers only that one).
        AXUIElementSetMessagingTimeout(AXUIElementCreateSystemWide(), 0.25)
        let up = DispatchSemaphore(value: 0)
        let t = Thread { [weak self] in
            self?.loop = CFRunLoopGetCurrent()
            RunLoop.current.add(Timer(timeInterval: 1e9, repeats: true) { _ in }, forMode: .default)   // keeps the loop running
            up.signal()
            CFRunLoopRun()
        }
        t.name = "wind.ax"; t.qualityOfService = .userInitiated
        t.start()
        up.wait()
        NSWorkspace.shared.notificationCenter.addObserver(
            forName: NSWorkspace.didActivateApplicationNotification, object: nil, queue: .main
        ) { [weak self] _ in self?.attachFrontmost() }
        attachFrontmost()
    }

    private func onAX(_ body: @escaping () -> Void) {
        CFRunLoopPerformBlock(loop, CFRunLoopMode.defaultMode.rawValue, body)
        CFRunLoopWakeUp(loop)
    }

    private func after(_ seconds: Double, _ body: @escaping () -> Void) {
        Timer.scheduledTimer(withTimeInterval: seconds, repeats: false) { _ in body() }
    }

    /// Main thread.
    func attachFrontmost() {
        let on = enabled, app = NSWorkspace.shared.frontmostApplication
        gen.lock(); attachGen += 1; let g = attachGen; gen.unlock()
        onAX { [weak self] in
            guard let self else { return }
            self.gen.lock(); let newest = self.attachGen == g; self.gen.unlock()
            if !newest { return }
            let t0 = CACurrentMediaTime()
            self.attach(app, enabled: on)
            Log.verbose(String(format: "caret: attach took %.1f ms", (CACurrentMediaTime() - t0) * 1000))
        }
    }

    private func attach(_ front: NSRunningApplication?, enabled on: Bool) {
        detach()
        live = on
        guard on, let app = front, app.processIdentifier != getpid() else { return }
        pid = app.processIdentifier
        reEnhanced = false
        isShell = false
        isTerminal = CaretTracker.terminalBundles.contains(app.bundleIdentifier ?? "")
        let el = AXUIElementCreateApplication(pid)
        AXUIElementSetMessagingTimeout(el, 0.25)
        appElement = el
        // Electron apps build their accessibility tree only when asked; Chromium browsers need
        // AXEnhancedUserInterface (measured: Chrome sent no caret after a zoom-in until a click).
        AXUIElementSetAttributeValue(el, "AXManualAccessibility" as CFString, kCFBooleanTrue)
        isChromium = CaretTracker.chromiumBundles.contains(app.bundleIdentifier ?? "")
        applyEnhanced()
        if isChromium {
            // A browser still launching can ignore the switch: set it again a second later.
            let pid = pid
            after(1.0) { [weak self] in
                guard let self, self.pid == pid, let el = self.appElement else { return }
                AXUIElementSetAttributeValue(el, "AXManualAccessibility" as CFString, kCFBooleanTrue)
                if self.enhancedOn != nil { AXUIElementSetAttributeValue(el, "AXEnhancedUserInterface" as CFString, kCFBooleanTrue) }
            }
        }
        var obs: AXObserver?
        let cb: AXObserverCallback = { _, element, notification, refcon in
            guard let refcon else { return }
            let me = Unmanaged<CaretTracker>.fromOpaque(refcon).takeUnretainedValue()
            me.handle(notification as String, element: element)
        }
        guard AXObserverCreate(pid, cb, &obs) == .success, let obs else {
            Log.verbose("caret: no observer for pid \(pid)")
            return
        }
        observer = obs
        let ref = Unmanaged.passUnretained(self).toOpaque()
        for n in [kAXFocusedUIElementChangedNotification, kAXSelectedTextChangedNotification, kAXValueChangedNotification] {
            AXObserverAddNotification(obs, el, n as CFString, ref)
        }
        CFRunLoopAddSource(loop, AXObserverGetRunLoopSource(obs), .defaultMode)
        Log.verbose("caret: attached to \(app.localizedName ?? "?") (\(pid))")
        isShell = !isChromium && CaretTracker.isChromiumShell(app)
        if isShell { wakeTree(el); Log.verbose("caret: Chromium shell, its tree woken") }
    }

    /// Some Chromium shells refuse both switches (ChatGPT, com.openai.codex: AXManualAccessibility
    /// unsupported, AXEnhancedUserInterface not implemented) and keep their web content's tree off: the
    /// window is six empty groups, the focused element a native one in the title bar, so typing there
    /// never moved the view (owner 2026-11-07). Reading the application element's role, subrole and
    /// description switches it on, the way a screen reader's first look does (bisected 2026-11-07: no
    /// read of the window's elements, no switch, no waiting, typing or clicking did). Repeated on every
    /// key press, so the tree cannot go quiet while the owner types.
    private func wakeTree(_ app: AXUIElement) {
        for name in [kAXRoleAttribute, kAXSubroleAttribute, kAXDescriptionAttribute] {
            var v: CFTypeRef?
            AXUIElementCopyAttributeValue(app, name as CFString, &v)
        }
    }

    /// The app carries Chromium renderer helpers (Electron, ChatGPT's own shell) and is not a browser
    /// Wind already switches on. Looked up once per bundle.
    nonisolated(unsafe) private static var shellCache: [String: Bool] = [:]
    private static func isChromiumShell(_ app: NSRunningApplication) -> Bool {
        guard let url = app.bundleURL else { return false }
        if let hit = shellCache[url.path] { return hit }
        // Electron: Frameworks/<App> Helper (Renderer).app. Other shells keep the helpers in the
        // framework: ChatGPT's Codex Framework.framework/Helpers/Codex (Aperitif Renderer).app.
        let fm = FileManager.default, fw = url.appendingPathComponent("Contents/Frameworks")
        let top = (try? fm.contentsOfDirectory(atPath: fw.path)) ?? []
        let isRenderer = { (name: String) in name.hasSuffix("Renderer).app") }
        let found = top.contains(where: isRenderer) || top.contains { name in
            name.hasSuffix(".framework") &&
                ((try? fm.contentsOfDirectory(atPath: fw.appendingPathComponent(name).appendingPathComponent("Helpers").path)) ?? []).contains(where: isRenderer)
        }
        shellCache[url.path] = found
        return found
    }

    /// Chromium's full accessibility mode slows window managers and costs CPU, so it is on only
    /// while a Chromium browser is the frontmost app and switched back off when it loses focus or
    /// Wind quits. (Turning it on only at zoom-in was too late: Chrome builds its tree first and
    /// the first keys after a zoom-in were missed, measured 2026-10-30.)
    var zoomed = false
    private var isChromium = false
    private var enhancedOn: AXUIElement?

    private func applyEnhanced() {
        let want = live && isChromium && appElement != nil
        if want, enhancedOn == nil, let el = appElement {
            AXUIElementSetAttributeValue(el, "AXEnhancedUserInterface" as CFString, kCFBooleanTrue)
            enhancedOn = el
        } else if !want, let el = enhancedOn {
            AXUIElementSetAttributeValue(el, "AXEnhancedUserInterface" as CFString, kCFBooleanFalse)
            enhancedOn = nil
        }
    }

    /// Wind is quitting: leave no app in a mode Wind turned on. Main thread; waits for it, within reason.
    func stop() {
        let done = DispatchSemaphore(value: 0)
        onAX { [weak self] in self?.detach(); done.signal() }
        _ = done.wait(timeout: .now() + 0.7)
    }

    private func detach() {
        if let el = enhancedOn {
            AXUIElementSetAttributeValue(el, "AXEnhancedUserInterface" as CFString, kCFBooleanFalse)
            enhancedOn = nil
        }
        if let obs = observer {
            CFRunLoopRemoveSource(loop, AXObserverGetRunLoopSource(obs), .defaultMode)
        }
        observer = nil
        appElement = nil
        settleTimer?.invalidate(); settleTimer = nil
        pending = nil; pendingSince = nil
    }

    private func handle(_ notification: String, element: AXUIElement) {
        let el = focusedElement() ?? element
        if notification == kAXFocusedUIElementChangedNotification as String {
            if let c = caretInfo(of: el), insideElement(c, el) {
                if !parkedInTerminal(c, el) { publish(.caret, c.rect) }
            } else if let r = frame(of: el), !keepsCaret(el, r) {
                publish(.focus, r)
            }
        } else if let c = caretInfo(of: el), insideElement(c, el), !parkedInTerminal(c, el) {
            publish(.caret, c.rect)
        }
    }

    /// A caret outside its own focused element is a bad report, not a place to look (Windows #561:
    /// an Electron dialog reported a fixed caret below its input on every keystroke, and the view
    /// jumped away; #278 Firefox in a zoomed iframe). It is treated as no caret: a newly focused
    /// field is followed as a whole, and a caret move within the field leaves the view where it is.
    /// No Mac repro is known (2026-11-22): the rule is the Windows one, kept in step.
    private func insideElement(_ c: (rect: Rc, insertion: Bool), _ el: AXUIElement) -> Bool {
        guard let f = frame(of: el, anySize: true), !caretInsideElement(c.rect, f) else { return true }
        Log.verbose("caret: skipped (outside its element \(Int(f.l)),\(Int(f.t)) \(Int(f.width))x\(Int(f.height))): \(Int(c.rect.l)),\(Int(c.rect.t))")
        return false
    }

    /// A terminal caret in the last two columns of the text area is a TUI's parked cursor, not
    /// where the user types (measured in Claude Code: every space parked it at the right edge and
    /// the next letter brought it back, so the view jumped away and back).
    private func parkedInTerminal(_ c: (rect: Rc, insertion: Bool), _ el: AXUIElement) -> Bool {
        // Only an insertion point can be parked; a selection reaching the edge is real.
        guard isTerminal, c.insertion, let f = frame(of: el, anySize: true) else { return false }
        let r = c.rect
        let cell = max(4, r.height * 0.5)                 // a terminal cell is about half as wide as tall
        let parked = r.r >= f.r - 2.5 * cell
        if parked { Log.verbose("caret: ignored parked terminal cursor at \(Int(r.l)),\(Int(r.t))") }
        return parked
    }

    /// A caret must hold still this long before it is published. Terminal apps (and TUIs inside
    /// them) move the cursor around in bursts while redrawing; only where it settles counts.
    static let settleMs = 60.0
    /// A caret that never holds still (a busy TUI) is still published after this long.
    static let maxWaitMs = 250.0
    private var pending: (TrackKind, Rc)?
    private var pendingSince: Date?
    private var settleTimer: Timer?

    /// Ask the focused element for its caret shortly after a key press. Notifications alone are not
    /// enough: some apps send none for the first keys after focusing a field (owner report: Notes
    /// and Claude Code sometimes did not track until the zoom moved), and some send none at all.
    /// Throttled, not debounced: a key repeat faster than the delay still polls. After an app
    /// fails to answer (hung), polling pauses for a second so the main thread (which also runs
    /// the event tap) is not held up key after key.
    func pollSoon() {                               // main thread (the event tap): only hands it over
        onAX { [weak self] in self?.poll() }
    }

    private func poll() {
        guard live, pollTimer?.isValid != true, Date() >= pollPausedUntil else { return }
        if observer == nil { DispatchQueue.main.async { [weak self] in self?.attachFrontmost() } }
        if isShell, let app = appElement { wakeTree(app) }
        pollTimer = Timer.scheduledTimer(withTimeInterval: 0.04, repeats: false) { [weak self] _ in
            guard let self else { return }
            self.followKeyFocus()
            guard let el = self.focusedElement() else {
                // A Chromium browser launched just before Wind attached took the accessibility switch
                // too early and reports no focused element (Tab moved the focus, the view stayed put;
                // e2e_focus, 2026-11-01). Switch it on again and look once more shortly after.
                if self.isChromium, !self.reEnhanced, let app = self.appElement {
                    self.reEnhanced = true
                    AXUIElementSetAttributeValue(app, "AXManualAccessibility" as CFString, kCFBooleanTrue)
                    AXUIElementSetAttributeValue(app, "AXEnhancedUserInterface" as CFString, kCFBooleanTrue)
                    self.enhancedOn = app
                    Log.verbose("caret: Chromium had no focused element, accessibility switched on again")
                    // and look again once its tree is up, for this same key
                    self.after(0.3) { [weak self] in self?.poll() }
                }
                return
            }
            let started = Date()
            if let c = self.caretInfo(of: el), self.insideElement(c, el) {
                if !self.parkedInTerminal(c, el) { self.publish(.caret, c.rect) }
            } else if let r = self.frame(of: el), !self.keepsCaret(el, r) {
                // A focused control without a caret (button, link, list): keyboard focus. Chromium
                // freshly launched sent no focus notifications, so Tab moved the focus and the view
                // stayed put (e2e_focus, 2026-11-01); the poll after the key finds it. An unchanged
                // focus is not published again (commit), so other keys do not take the view back.
                self.publish(.focus, r)
            }
            if Date().timeIntervalSince(started) > 0.2 { self.pollPausedUntil = Date().addingTimeInterval(1) }
        }
    }
    /// Keys can go to an app that is not the frontmost one: Spotlight (Cmd+Space) is a panel of
    /// `com.apple.campo` that takes keyboard focus without ever activating, so the frontmost app (and
    /// `didActivateApplication`) stays the one behind it and Wind asked that app for its caret while the
    /// owner typed in Spotlight (owner 2026-11-23; measured on macOS 27: the system-wide focused element
    /// is campo's AXSearchField with a caret per key, frontmost stays the app behind). Before each poll
    /// Wind asks which app has keyboard focus and moves to it; when the panel closes, focus is back in
    /// the frontmost app and the next key moves Wind back. One extra call per key, on this thread.
    private func followKeyFocus() {
        var v: CFTypeRef?
        guard AXUIElementCopyAttributeValue(AXUIElementCreateSystemWide(), kAXFocusedApplicationAttribute as CFString, &v) == .success,
              let v, CFGetTypeID(v) == AXUIElementGetTypeID() else { return }
        var owner: pid_t = 0
        guard AXUIElementGetPid(v as! AXUIElement, &owner) == .success, owner != 0, owner != pid, owner != getpid(),
              let app = NSRunningApplication(processIdentifier: owner) else { return }
        Log.verbose("caret: keys go to \(app.bundleIdentifier ?? app.localizedName ?? "?") (\(owner)), not the attached app")
        attach(app, enabled: live)
    }

    private var pollPausedUntil = Date.distantPast
    private var isShell = false                 // a Chromium shell outside chromiumBundles (wakeTree)
    private var reEnhanced = false              // the Chromium switch was re-applied once for this app
    private var pollTimer: Timer?

    /// A text field whose caret could not be measured this time, with Wind's last caret inside it: keep
    /// that caret rather than jump to the whole field (ChatGPT, a read now and then while typing).
    private func keepsCaret(_ el: AXUIElement, _ field: Rc) -> Bool {
        guard published.kind == .caret || pending?.0 == .caret else { return false }
        let c = pending?.0 == .caret ? pending!.1 : published.rect
        var v: CFTypeRef?
        guard AXUIElementCopyAttributeValue(el, kAXSelectedTextRangeAttribute as CFString, &v) == .success else { return false }
        return c.l >= field.l - 2 && c.r <= field.r + 2 && c.t >= field.t - 2 && c.b <= field.b + 2
    }

    private func publish(_ kind: TrackKind, _ r: Rc) {
        if let p = pending, p.0 == kind, p.1 == r { return }    // a repeat does not restart the wait
        Log.verbose("caret raw: \(kind) \(Int(r.l)),\(Int(r.t)) \(Int(r.width))x\(Int(r.height))")
        pending = (kind, r)
        let since = pendingSince ?? Date()
        pendingSince = since
        let waited = Date().timeIntervalSince(since) * 1000
        let delay = max(0, min(CaretTracker.settleMs, CaretTracker.maxWaitMs - waited)) / 1000
        settleTimer?.invalidate()
        settleTimer = Timer.scheduledTimer(withTimeInterval: delay, repeats: false) { [weak self] _ in
            self?.commit()
        }
    }

    private func commit() {
        guard let (kind, r) = pending else { return }
        pending = nil
        pendingSince = nil
        if published.kind == kind && published.rect == r { return }
        seq &+= 1
        let s = TrackSnapshot(kind: kind, seq: seq, rect: r)
        published = s
        DispatchQueue.main.async { [weak self] in self?.snapshot = s; self?.onChange?() }
        Log.verbose("caret: \(kind) \(Int(r.l)),\(Int(r.t)) \(Int(r.width))x\(Int(r.height))")
    }

    private func focusedElement() -> AXUIElement? {
        guard let app = appElement else { return nil }
        var v: CFTypeRef?
        guard AXUIElementCopyAttributeValue(app, kAXFocusedUIElementAttribute as CFString, &v) == .success,
              let v, CFGetTypeID(v) == AXUIElementGetTypeID() else { return nil }
        return (v as! AXUIElement)
    }

    /// The insertion point (or selection) and whether it is a plain insertion point.
    private func caretInfo(of el: AXUIElement) -> (rect: Rc, insertion: Bool)? {
        var rangeVal: CFTypeRef?
        guard AXUIElementCopyAttributeValue(el, kAXSelectedTextRangeAttribute as CFString, &rangeVal) == .success,
              let rangeVal, CFGetTypeID(rangeVal) == AXValueGetTypeID() else { return nil }
        var range = CFRange()
        guard AXValueGetValue(rangeVal as! AXValue, .cfRange, &range) else { return nil }
        // An empty range often has no bounds: measure the character before the caret instead.
        func afterPrevious() -> Rc? {
            guard range.length == 0 && range.location > 0,
                  let r = bounds(el, CFRange(location: range.location - 1, length: 1)), r.height > 0 else { return nil }
            return Rc(l: r.r, t: r.t, r: r.r + 1, b: r.b)
        }
        if let r = bounds(el, range), r.height > 0 {
            // Spotlight's search field answers an empty range one line above the field (y 260 for a field
            // at 290-348, measured 2026-11-23) while its characters are where they are drawn: an insertion
            // point outside its field is measured from the character before it.
            if range.length == 0, r.width == 0, let f = frame(of: el, anySize: true), !caretInsideElement(r, f),
               let p = afterPrevious() { return (p, true) }
            return (r, range.length == 0)
        }
        if let p = afterPrevious() { return (p, true) }
        if range.length == 0, let r = textRunCaret(el, range.location) { return (r, true) }
        return nil
    }

    /// The insertion point from the frames of the text runs inside the field, for apps whose text has
    /// no character bounds: ChatGPT (a Chromium shell without full accessibility) answers every
    /// AXBoundsForRange with an empty rect, but its static text runs carry real frames (2026-11-07).
    /// Exact at a run's end, where typing happens; inside a run the place is estimated from the share
    /// of characters before it, line by line for a run that wraps.
    private func textRunCaret(_ el: AXUIElement, _ index: Int) -> Rc? {
        guard isShell else { return nil }               // a walk per key: only where it is needed
        var val: CFTypeRef?
        guard AXUIElementCopyAttributeValue(el, kAXValueAttribute as CFString, &val) == .success,
              let full = val as? String else { return nil }
        let all = full as NSString
        // The index comes from an earlier read of the selection: a value that shrank since then puts it past
        // the end, and substring past the end raises an exception Swift cannot catch (it quit Wind).
        guard index >= 0, index <= all.length else { return nil }
        var runs: [(start: Int, len: Int, rect: CGRect)] = []
        var from = 0, seen = 0
        func walk(_ e: AXUIElement, _ depth: Int) {
            guard seen < 300, depth < 12 else { return }
            seen += 1
            var role: CFTypeRef?
            AXUIElementCopyAttributeValue(e, kAXRoleAttribute as CFString, &role)
            if (role as? String) == (kAXStaticTextRole as String) {
                var tv: CFTypeRef?, fv: CFTypeRef?
                guard AXUIElementCopyAttributeValue(e, kAXValueAttribute as CFString, &tv) == .success,
                      let text = tv as? String, !text.isEmpty,
                      AXUIElementCopyAttributeValue(e, "AXFrame" as CFString, &fv) == .success, let fv,
                      CFGetTypeID(fv) == AXValueGetTypeID() else { return }
                var rect = CGRect.zero
                guard AXValueGetValue(fv as! AXValue, .cgRect, &rect), rect.height > 0 else { return }
                let at = all.range(of: text, range: NSRange(location: from, length: all.length - from))
                guard at.location != NSNotFound else { return }
                runs.append((at.location, at.length, rect)); from = at.location + at.length
                return
            }
            var kids: CFTypeRef?
            guard AXUIElementCopyAttributeValue(e, kAXChildrenAttribute as CFString, &kids) == .success,
                  let list = kids as? [AXUIElement] else { return }
            for k in list { walk(k, depth + 1) }
        }
        walk(el, 0)
        // A run leaves out the spaces that end its line: a caret after them lies past the run's end,
        // by the run's average character width per space (the view jumped to the whole field at every
        // space before, owner 2026-11-07).
        var extra = 0
        var hit = runs.first(where: { index >= $0.start && index <= $0.start + $0.len })
        if hit == nil, let last = runs.last(where: { $0.start + $0.len < index }) {
            let gap = all.substring(with: NSRange(location: last.start + last.len, length: index - last.start - last.len))
            if gap.allSatisfy({ $0 == " " || $0 == "\u{a0}" }) { hit = last; extra = gap.count }
        }
        guard let run = hit else { return nil }
        let lineH = runs.map(\.rect.height).min()!
        let lines = max(1, Int((run.rect.height / lineH).rounded()))
        let pos = Double(min(index, run.start + run.len) - run.start) / Double(max(1, run.len)) * Double(lines)
        let line = min(lines - 1, Int(pos))
        let x = run.rect.minX + run.rect.width * (pos - Double(line)) + Double(extra) * run.rect.width * Double(lines) / Double(max(1, run.len))
        let top = run.rect.minY + Double(line) * run.rect.height / Double(lines)
        return Rc(l: x, t: top, r: x + 1, b: top + run.rect.height / Double(lines))
    }

    private func bounds(_ el: AXUIElement, _ range: CFRange) -> Rc? {
        var range = range
        guard let rv = AXValueCreate(.cfRange, &range) else { return nil }
        var out: CFTypeRef?
        guard AXUIElementCopyParameterizedAttributeValue(el, kAXBoundsForRangeParameterizedAttribute as CFString, rv, &out) == .success,
              let out, CFGetTypeID(out) == AXValueGetTypeID() else { return nil }
        var rect = CGRect.zero
        guard AXValueGetValue(out as! AXValue, .cgRect, &rect) else { return nil }
        return Rc(l: rect.minX, t: rect.minY, r: rect.maxX, b: rect.maxY)
    }

    private func frame(of el: AXUIElement, anySize: Bool = false) -> Rc? {
        var pv: CFTypeRef?, sv: CFTypeRef?
        guard AXUIElementCopyAttributeValue(el, kAXPositionAttribute as CFString, &pv) == .success,
              AXUIElementCopyAttributeValue(el, kAXSizeAttribute as CFString, &sv) == .success,
              let pv, let sv else { return nil }
        var p = CGPoint.zero, s = CGSize.zero
        guard AXValueGetValue(pv as! AXValue, .cgPoint, &p), AXValueGetValue(sv as! AXValue, .cgSize, &s) else { return nil }
        // A whole window or a huge web area is not a useful focus target.
        if s.width <= 0 || s.height <= 0 || (!anySize && s.width * s.height > 1_500_000) { return nil }
        return Rc(l: p.x, t: p.y, r: p.x + s.width, b: p.y + s.height)
    }
}
