// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
import AppKit
import CoreMedia
import Metal
import ScreenCaptureKit
import WindCore

// Experimental draw engine (config engine = "draw", issue #8). Instead of zooming macOS, Wind
// captures the screen with ScreenCaptureKit and draws it magnified in a click-through overlay above
// everything, with the real cursor hidden and the current system cursor drawn by Wind.
// - Panning is sub-pixel: the captured image is placed at any fractional offset (the compositor
//   zoom only takes whole desktop points).
// - macOS is never zoomed, so the pointer moves at its own 1x speed: no speed compensation, no
//   placement carries, warps are exact.
// - The overlay is left out of its own capture (by window), and out of every other app's capture too
//   (sharingType none, like Windows' WDA_EXCLUDEFROMCAPTURE): screenshots and agents that operate the
//   computer by screenshots see the unzoomed desktop, as with Backdrop (not Transform: an SCK stream can
//   show macOS's zoom).
// Costs: about one frame of extra content latency (measured: frames reach Wind 1-2 ms after
// WindowServer composites them), Screen Recording permission, more GPU work.
//
// Safety (review 2026-10-31): the overlay hides the real screen, so it must never stay up frozen.
// A stopped stream is restarted once, then the engine falls back to macOS's zoom; no first frame
// within 1.5 s falls back too; more than one display falls back (not supported yet); a display
// change resets the overlay; and a watchdog quits Wind if its main thread stops answering while the
// overlay is up (the overlay and the cursor hiding die with the process).

final class DrawZoom: NSObject, SCStreamOutput, SCStreamDelegate, @unchecked Sendable {
    static let shared = DrawZoom()
    /// On when the config selects the draw engine.
    nonisolated(unsafe) static var enabled = false
    /// Backdrop (config engine "backdrop", owner 2026-11-04): the same overlay, but a CABackdropLayer
    /// magnifies what WindowServer composites below it instead of a captured picture. No capture, so no
    /// recording indicator and no Screen Recording permission. No pixels reach Wind, so no xBR: Nearest or
    /// cubic. Everything else (the drawn cursor, prompts, the hand-over, the 1x pointer) is Render's.
    nonisolated(unsafe) static var backdrop = false
    private var backdropLayer: CALayer?
    private var keepAlive: CADisplayLink?
    private var nudge = false
    private var backdropMovedAt = 0.0
    /// The engine failed this run (no permission, capture stopped, several displays): Wind stays on
    /// macOS's zoom until it restarts.
    nonisolated(unsafe) static var failed = false
    /// Called on the main thread after a failure switched the engine off.
    var onFailure: (() -> Void)?
    /// Called on the main thread when a system prompt makes Wind hand the zoom to macOS (true) or
    /// take it back (false).
    var onHandover: ((Bool) -> Void)?
    /// A system prompt is up: macOS's zoom shows it (prompts sit above the overlay or cannot be
    /// captured, so they showed twice or not at all). The config still selects the draw engine.
    nonisolated(unsafe) static var handedOver = false
    /// Config `handover`: off, nothing goes to macOS's zoom. The lock screen sits above the overlay, so it then
    /// shows unmagnified, and the drawn cursor is under it: the real one comes back meanwhile (`lockUp`).
    nonisolated(unsafe) static var handoverAllowed = true
    private var lockUp = false
    nonisolated(unsafe) private var drawnHidden = true   // the drawn cursor's hidden flag, for other threads
    /// For a health event (main thread values read from the sampler: a snapshot, not exact).
    var diagnostics: String {
        "drawn=\(visible ? 1 : 0) frame=\(haveFrame ? 1 : 0) lockUp=\(lockUp ? 1 : 0) handedOver=\(DrawZoom.handedOver ? 1 : 0) drawsCursor=\(drawsCursor ? 1 : 0) drawnHidden=\(drawnHidden ? 1 : 0)"
    }
    private var promptTimer: Timer?
    private var handoverWindow: Int?           // the window that made the engine hand over
    /// The handover's window when it is stacked above the overlay (a system alert, the lock screen): it is
    /// above Wind's cursor panel too, so macOS's zoom shows the real cursor meanwhile (Magnifier.cursorCovered).
    private(set) var handoverAbove: Int?

    private var window: NSWindow?
    /// The overlay is left out of other apps' screen capture (`sharingType = .none`): `screencapture` and
    /// ScreenCaptureKit (screenshots, AI agents that operate the computer from screenshots) get the
    /// unzoomed desktop, as on Windows (WDA_EXCLUDEFROMCAPTURE) and as with Backdrop here (measured on macOS 27, 2026-12-21). A CGDisplayStream still sees it. Test builds keep it
    /// capturable with WIND_DRAW_CAPTURABLE=1 (scripts/windtest.py sets it: the ground-truth tools read the
    /// zoomed screen through the overlay) and switch it live with the `drawshare` command.
    nonisolated(unsafe) static var hiddenFromCapture: Bool = {
        #if WIND_TEST_CHANNEL
        return ProcessInfo.processInfo.environment["WIND_DRAW_CAPTURABLE"] != "1"
        #else
        return true
        #endif
    }()
    /// Applies `hiddenFromCapture` to the overlay (main thread).
    func setHiddenFromCapture(_ on: Bool) {
        DrawZoom.hiddenFromCapture = on
        window?.sharingType = on ? .none : .readOnly
    }
    private let image = CALayer()
    /// Wind's own pass (render scaling xBR) draws here instead of `image`.
    private let metal = CAMetalLayer()
    private let cursorLayer = CALayer()
    // Inspect's crosshair, drawn in the overlay (screen points). As a window of its own on the desktop it
    // was captured and drawn magnified a capture frame or more after the view moved: it jumped on 21-22%
    // of frames while panning, up to 12.7 pt (cursor_truth inspect on render, 2026-11-01).
    private let crossRoot = CALayer(), crossOutline = CAShapeLayer(), crossLine = CAShapeLayer(), crossProbe = CALayer()
    /// Where Inspect's crosshair is (desktop point), nil when not in Inspect. Drawn with the view.
    var crosshair: CGPoint?
    /// Wind's own screenshot selection (WindShot), drawn with the cursor while it is up.
    var shot: WindShot?
    private let shotLayers = ShotLayers()
    private var stream: SCStream?
    private var generation = 0                       // frames from older streams are dropped
    private var starting = false
    private var startGen = 0                         // the start in flight: an older one must not clear `starting`
    private var restarts = 0
    private var lastStopAt: CFTimeInterval = 0
    private(set) var visible = false {
        didSet { Saturation.shared.covered = visible && DrawZoom.backdrop }   // the backdrop filters itself
    }
    private(set) var center = CGPoint(x: 0, y: 0)
    private(set) var scale = 1.0
    private var haveFrame = false
    private var shownAt = 0.0
    private var latest: IOSurface?                    // the newest captured frame (kept while warm)
    private var latestBuffer: CVPixelBuffer?          // its buffer, held so the capture does not reuse it under a pass
    private var idleStop: DispatchWorkItem?
    private var lastCursorCheck = 0.0
    private var lastCursorSeed: UInt32 = 0
    private var cursorKey: Data?
    private var cursorGen = -2                      // ClearCursor's shape counter last drawn
    private var cursorHotSpot = CGPoint.zero
    private var cursorSize = CGSize.zero
    private var observing = false
    /// The main screen as the tick needs it, cached: NSScreen.screens built and bridged an array 3-5 times per tick
    /// (2026-12-24 profile). Dropped on every screen-parameters change (before screensChanged reads it).
    private struct Primary { var frame: CGRect; var scale: CGFloat; var count: Int }
    private var primaryCache: Primary?
    private var primaryObserved = false
    private var primary: Primary? {
        if let p = primaryCache { return p }
        if !primaryObserved {
            primaryObserved = true
            NotificationCenter.default.addObserver(forName: NSApplication.didChangeScreenParametersNotification, object: nil, queue: .main) { [weak self] _ in
                self?.primaryCache = nil
            }
        }
        let all = NSScreen.screens
        guard let s = all.first else { return nil }
        primaryCache = Primary(frame: s.frame, scale: s.backingScaleFactor, count: all.count)
        return primaryCache
    }
    /// Frames shown since the overlay appeared (tests and logs).
    private(set) var frames = 0
    /// Wind wants the pointer hidden (caret tracking, Inspect, the hide-cursor bind).
    var pointerHidden = false
    /// A game holds the pointer: no drawn cursor either.
    var lockHidden = false
    /// Main-thread heartbeat for the hang watchdog.
    nonisolated(unsafe) private static var beat = CACurrentMediaTime()
    nonisolated(unsafe) private static var overlayUp = false

    // Background mouse moves. AppKit asks WindowServer for every pointer move once the pointer is inside the
    // overlay (SkyLight.setBackgroundMoves), and Wind never uses them: it pans from its event tap. Taking the
    // bit off while the overlay is up cut a 1000 Hz pan from 137 to 63 ms/s on Backdrop and 173 to 102 on
    // Render (NSEventThread 30 ms/s to 0), 125 Hz Backdrop 64 to 52 (2026-12-24). The moves themselves say
    // when AppKit has set it again, so there is no polling: the first one clears it. AppKit's orderOut in
    // hide() clears the bit on its own; the panel and Settings opening give it back (wantMoves).
    /// A Wind window that needs pointer moves while Wind is in the background is open (the menu bar panel's
    /// hover, the Settings page). Set by AppDelegate.
    nonisolated(unsafe) static var keepMoves: () -> Bool = { false }
    nonisolated(unsafe) private static var movesMonitor: Any?
    nonisolated(unsafe) private static var movesDropped = false
    nonisolated(unsafe) private static var movesCheckedAt = 0.0
    #if WIND_TEST_CHANNEL
    /// Times Wind took the bit off, and the moves it swallowed meanwhile (state drawMoveDrops).
    nonisolated(unsafe) static var moveDrops = (cleared: 0, swallowed: 0)
    #endif
    private static func watchMoves() {
        guard movesMonitor == nil else { return }
        movesMonitor = NSEvent.addLocalMonitorForEvents(matching: .mouseMoved) { e in
            guard DrawZoom.overlayUp, !DrawZoom.keepMoves() else { return e }
            #if WIND_TEST_CHANNEL
            DrawZoom.moveDrops.swallowed += 1
            #endif
            // At most 20 mask reads a second: moves also come while Wind is the active app, where the
            // background bit is already off and a read per move would be a WindowServer call each.
            let now = CACurrentMediaTime()
            if now - DrawZoom.movesCheckedAt >= 0.05 {
                DrawZoom.movesCheckedAt = now
                if SkyLight.setBackgroundMoves(false) {
                    DrawZoom.movesDropped = true
                    #if WIND_TEST_CHANNEL
                    DrawZoom.moveDrops.cleared += 1
                    #endif
                }
            }
            return nil
        }
    }
    /// The panel or Settings opened: give the bit back if Wind took it while AppKit still wants it.
    static func wantMoves() {
        guard movesDropped else { return }
        movesDropped = false
        SkyLight.setBackgroundMoves(true)
    }

    /// The view: centre in desktop points (top-left origin, fractional), scale > 1 shows it.
    func set(center c: CGPoint, scale s: Double) {
        if s <= 1.0001 { hide(); return }
        if (primary?.count ?? 0) > 1 { fail("more than one display (not supported yet)"); return }
        center = c; scale = s
        if window == nil { makeWindow() }
        if !visible {
            if DrawZoom.backdrop && !prepareBackdrop() { fail("no backdrop layer on this macOS"); return }
            // Whatever way a capture got here (Render warm when the engine was switched), it must not stay:
            // each zoom-in cancels the idle stop, so it ran on and kept the recording dot (owner 2026-11-04).
            if DrawZoom.backdrop && (stream != nil || starting) { idleStop?.cancel(); idleStop = nil; stopStream() }
            if !DrawZoom.backdrop { prepareCapturedOverlay() }
            if scaling.usesShader && !DrawZoom.backdrop { loadUpscaler() }
            visible = true
            DrawZoom.overlayUp = true
            DrawZoom.beat = CACurrentMediaTime()
            startWatchdog()
            idleStop?.cancel(); idleStop = nil
            // A warm stream already has the screen: show it at once (a cold start takes ~80 ms).
            drainNewest()
            haveFrame = hasFrame
            pendingCapture = false
            if latest != nil {
                if gpu { presentNow() }                 // the upscaled view, from its first frame
                else { CATransaction.begin(); CATransaction.setDisableActions(true); showCapture(); CATransaction.commit() }
            }
            window?.alphaValue = haveFrame ? 1 : 0      // else shown with the first captured frame
            layout()                                    // the right scale before the window is ordered in
            // The real cursor goes when the picture comes: hidden over a still-transparent overlay it
            // left the unzoomed screen with no cursor for 90-136 ms on a cold start (2026-10-31).
            // Cursor shape and hiding come BEFORE the order-in: right after it, CGDisplayHideCursor
            // and NSCursor.currentSystem each waited 2-8 ms on WindowServer in the first zoom tick.
            if haveFrame { CATransaction.begin(); CATransaction.setDisableActions(true); cursorShape(); CATransaction.commit(); lastCursorCheck = CACurrentMediaTime(); takeCursor() }
            window?.orderFrontRegardless()
            DrawZoom.watchMoves()
            // Above password prompts too: they are captured like any window and then drawn magnified
            // once, and clicks land on them where drawn (the drawn cursor maps onto the real pointer).
            // Off the main thread: the two WindowServer calls took 3-6 ms in the first zoom tick, which
            // then came 11-14 ms late (2026-10-31).
            if let n = window?.windowNumber {
                DrawZoom.placeQueue.async {
                    let ok = queueCPU("wind.draw.place") { SkyLight.placeAbovePrompts(windowNumber: n) }
                    DispatchQueue.main.async { DrawZoom.abovePrompts = ok }
                }
            }
            shownAt = CACurrentMediaTime()
            if stream == nil && !DrawZoom.backdrop { startStream() }
            if DrawZoom.backdrop { startKeepAlive() }
            startPromptWatch()
            // Zoomed in during a screenshot or sampler mode: hand over right away, not at the next poll.
            if PointerTakeover.shared.active { DispatchQueue.main.async { self.checkPrompts() } }
            let gen = generation
            DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) { [weak self] in
                guard let self, self.visible, !self.haveFrame, self.generation == gen else { return }
                self.fail("no captured frame within 1.5 s")
            }
        }
        layout()
    }

    /// The overlay clear with the backdrop in it, or nil if this macOS has no such layer.
    private func prepareBackdrop() -> Bool {
        if backdropLayer == nil, let cls = NSClassFromString("CABackdropLayer") as? CALayer.Type {
            let b = cls.init()
            guard b.responds(to: NSSelectorFromString("setZoom:")) else { return false }
            b.setValue(true, forKey: "windowServerAware"); b.setValue(true, forKey: "enabled")
            window?.contentView?.layer?.insertSublayer(b, at: 0)
            backdropLayer = b
            b.filters = Saturation.shared.makeFilter().map { [$0] }
        }
        guard let b = backdropLayer else { return false }
        CATransaction.begin(); CATransaction.setDisableActions(true)
        window?.isOpaque = false; window?.backgroundColor = .clear
        window?.contentView?.layer?.backgroundColor = nil
        b.isHidden = false; image.isHidden = true; metal.isHidden = true
        CATransaction.commit()
        return true
    }

    /// Back from the backdrop (the engine was switched): the overlay is an opaque picture again.
    private func prepareCapturedOverlay() {
        guard let b = backdropLayer, !b.isHidden else { return }
        CATransaction.begin(); CATransaction.setDisableActions(true)
        b.isHidden = true
        window?.isOpaque = true; window?.backgroundColor = .black
        window?.contentView?.layer?.backgroundColor = NSColor.black.cgColor
        CATransaction.commit()
    }

    /// The backdrop's zoom about the layer's centre: a layer of side S at P shows the region of side
    /// S (1 + 2z) around P, so the desktop point `center` sits at the screen centre with
    /// z = (1/L - 1) / 2 and P = (C L - W/2) / (L - 1). re/2026-11-01-noslow-transform.md
    private func placeBackdrop(_ W: CGFloat, _ H: CGFloat) {
        guard let b = backdropLayer else { return }
        let L = max(scale, 1.0002)
        let px = (center.x * L - W / 2) / (L - 1), py = (center.y * L - H / 2) / (L - 1)
        let side = 2 * max(abs(px), abs(W - px), abs(py), abs(H - py)) + 8
        let z = (1 / L - 1) / 2
        if z != backdropZoom { backdropZoom = z; b.setValue(z, forKey: "zoom") }   // KVC: only when it changes
        let bb = CGRect(x: 0, y: 0, width: side, height: side)
        if b.bounds != bb { b.bounds = bb }
        let at = CGPoint(x: px, y: H - py)
        if abs(at.x - b.position.x) > 0.01 || abs(at.y - b.position.y) > 0.01 { backdropMovedAt = CACurrentMediaTime() }
        b.position = at
        // Always nearest: every other filter WindowServer takes here (cubic, linear, trilinear; lanczos and box
        // read as linear) greys a 1 px checker to 72-89% at 3x and 4.37x, nearest to 2% (backdrop_sharp.py,
        // owner 2026-11-08: "smoothness which makes things blurry", after xBR on Render had picked cubic here).
        if b.magnificationFilter != .nearest { b.magnificationFilter = .nearest }
    }
    private var backdropZoom = Double.nan

    /// What is below reaches the screen only as far as the overlay's commit dirties the backdrop. With it idle
    /// a window changing below showed at its 1x place (re/2026-11-01-noslow-transform.md), and a commit that
    /// left the backdrop alone, a nudge of the cursor layer or a tick with the view still (wheel events wake
    /// it), redrew part of the view: the screen torn in half in a scrolling Terminal, 80% of frames torn
    /// (owner 2026-11-04; 0.2% with this). So the backdrop itself changes on every refresh the view does not move it.
    private func startKeepAlive() {
        guard keepAlive == nil, let s = NSScreen.screens.first else { return }
        let l = s.displayLink(target: self, selector: #selector(keepAliveTick))
        l.add(to: .main, forMode: .common)
        keepAlive = l
    }

    @objc private func keepAliveTick() {
        guard visible, let b = backdropLayer else { keepAlive?.invalidate(); keepAlive = nil; return }
        if CACurrentMediaTime() - backdropMovedAt < 0.012 { return }     // the view moved it
        nudge.toggle()
        CATransaction.begin(); CATransaction.setDisableActions(true)
        b.position.x += nudge ? 0.001 : -0.001
        CATransaction.commit()
    }

    /// The overlay shows a picture: hide the real cursor, Wind draws it from now on.
    /// `forceHidden` is shared with Wind's cursor on macOS's zoom (WindCursor): coming back from a handover
    /// with Wind's cursor on, it was still set, so this returned early, and Wind's cursor going off a tick
    /// later cleared it and showed the real cursor: drawn AND real cursor until a zoom-out (owner
    /// 2026-11-02, after a permission prompt). Taken over here in either case; updateCursor re-takes it
    /// whenever something else cleared it.
    private func takeCursor() {
        if !SkyLight.forceHidden { pointerHidden = SkyLight.wantHidden }   // carry Wind's own hide state over
        else if ClearCursor.shared.isActive { return }  // already render's
        SkyLight.forceHidden = true
        SkyLight.hideRealCursor(clear: true)
        cursorTakenAt = CACurrentMediaTime()
    }
    private var cursorTakenAt = 0.0
    private var lastTickAt = 0.0                      // the last updateCursor (one per zoom tick)
    private var pendingCapture = false                // the newest captured frame goes up with the next tick's commit
    private var shownBuffer: CVPixelBuffer?           // the captured frame on the layer (held: the capture must not reuse it)
    private var captureStale = false                  // frames came that changed nothing in the view: not shown yet

    /// The newest captured frame onto the layer (inside the caller's transaction).
    private func showCapture() {
        drainNewest()
        guard let l = latest else { return }
        image.contents = l; shownBuffer = latestBuffer
        pendingCapture = false; captureStale = false
    }

    /// The capture stream is running (tests).
    var capturing: Bool { stream != nil }
    /// A captured frame is at hand, so the overlay can show the zoom from its first frame.
    var hasFrame: Bool { latest != nil || DrawZoom.backdrop }
    /// The overlay shows a picture and Wind draws the cursor in it (the real one is render's).
    var drawsCursor: Bool { visible && haveFrame }

    /// Cold start (render engine): start capturing before the zoom moves, overlay still ordered out.
    /// Magnifier holds the level at 1x until `hasFrame`, so the first zoomed frame is at ~1.0004
    /// instead of popping in at 1.05-1.14 after the stream's 90-136 ms start (measured 2026-10-31).
    func prewarm() {
        guard !visible else { return }
        if scaling.usesShader { loadUpscaler() }        // the kernels build while the capture warms
        if stream == nil && !starting {
            if NSScreen.screens.count > 1 { fail("more than one display (not supported yet)"); return }
            if window == nil { makeWindow() }
            scheduleIdleStop()                          // also lets startStream keep the stream
            startStream()
            warmingSince = CACurrentMediaTime()
        }
        // Whenever the zoom waits for a first frame, it waits at most 1.5 s (also for a stream that
        // already exists without one: review 2026-10-31).
        guard latest == nil, !noFrameArmed else { return }
        noFrameArmed = true
        let gen = generation
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) { [weak self] in
            guard let self else { return }
            self.noFrameArmed = false
            guard self.latest == nil, self.generation == gen, DrawZoom.enabled, !self.visible else { return }
            self.fail("no captured frame within 1.5 s")
        }
    }
    private var warmingSince = 0.0
    private var noFrameArmed = false

    private func scheduleIdleStop() {
        idleStop?.cancel()
        // Keep capturing for a minute so the next zoom-in shows at once; then stop (power, and the
        // screen-recording indicator).
        let stop = DispatchWorkItem { [weak self] in
            guard let self, !self.visible else { return }
            self.stopStream()
            Log.info("draw engine: capture stopped after a minute at 1x")
        }
        idleStop = stop
        DispatchQueue.main.asyncAfter(deadline: .now() + 60, execute: stop)
    }

    func hide() {
        guard visible else { return }
        visible = false
        lockUp = false
        keepAlive?.invalidate(); keepAlive = nil
        DrawZoom.overlayUp = false
        window?.orderOut(nil)
        DrawZoom.movesDropped = false                   // AppKit's orderOut takes the bit off itself
        SkyLight.forceHidden = false
        SkyLight.restoreWanted()                        // the real cursor as Wind wants it at 1x
        scheduleIdleStop()
        var passes = ""
        if let u = upscaler, scaling.usesShader {
            let st = u.stats(reset: true)
            passes = String(format: "; %d %@ passes, GPU median %.2f ms, p95 %.2f ms, %d late", st.passes, scaling.label, st.median, st.p95, lateWaits)
        }
        Log.info("draw engine: off after \(frames) frames\(passes); \(Stall.report())")
        frames = 0; lateWaits = 0
        inFlight = nil; drawnView = nil; encodedView = nil; prevTick = nil
        publishCapView(nil, size: .zero, px: 1)
    }

    /// The overlay's window level: above every app and almost every prompt; below the lock-screen
    /// shield. (Password and Touch ID prompts, SecurityAgent and coreautha, are stacked above any
    /// app window whatever its level: measured 2026-10-31 at the maximum level and with every
    /// SkyLight tag bit. Only macOS's zoom can magnify them.)
    static let overlayLevel = Int(CGShieldingWindowLevel()) - 1

    /// Owners of the big windows WindowServer stacks above the overlay (tests).
    static func ownersAboveOverlay() -> [String] {
        guard let list = CGWindowListCopyWindowInfo([.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID) as? [[String: Any]] else { return [] }
        let me = ProcessInfo.processInfo.processIdentifier
        var out: [String] = []
        for w in list {
            if (w[kCGWindowOwnerPID as String] as? Int32) == me && (w[kCGWindowLayer as String] as? Int) == overlayLevel { return out }
            let b = w[kCGWindowBounds as String] as? [String: Double] ?? [:]
            if DrawZoom.isMenuBarHost(owner: w[kCGWindowOwnerName as String] as? String ?? "", bounds: b) { continue }
            if (b["Width"] ?? 0) > 60 && (b["Height"] ?? 0) > 40 { out.append(w[kCGWindowOwnerName as String] as? String ?? "?") }
        }
        return []                                       // the overlay is not on screen
    }

    /// Serial queue for SkyLight.placeAbovePrompts (its space is created once, on this queue).
    static let placeQueue = DispatchQueue(label: "wind.draw.place", qos: .userInteractive)
    /// The overlay sits on a space above password prompts (SkyLight.placeAbovePrompts).
    nonisolated(unsafe) static var abovePrompts = false

    /// The lock screen and screen saver: not captured, so macOS's zoom shows them.
    private static let lockOwners: Set<String> = {
        var s: Set<String> = ["loginwindow", "ScreenSaverEngine"]
        #if WIND_TEST_CHANNEL
        for k in ["WIND_FAKE_LOCK", "WIND_FAKE_LOGIN_DIALOG"] { if let v = ProcessInfo.processInfo.environment[k] { s.insert(v) } }   // a test window stands in
        #endif
        return s
    }()

    /// Owners whose windows are not always the lock screen.
    private static let loginDialogOwners: Set<String> = {
        var s: Set<String> = ["loginwindow"]
        #if WIND_TEST_CHANNEL
        if let v = ProcessInfo.processInfo.environment["WIND_FAKE_LOGIN_DIALOG"] { s.insert(v) }   // a test window stands in for one
        #endif
        return s
    }()

    /// The session really is locked, whatever windows are up.
    static var screenLocked: Bool {
        (CGSessionCopyCurrentDictionary() as? [String: Any])?["CGSSessionScreenIsLocked"] as? Bool ?? false
    }

    /// Whether something is on screen the drawn zoom cannot show right: a window stacked above the
    /// overlay (it would show twice, unzoomed on top of its magnified copy), a window that opts out
    /// of screen capture (it would be hidden), or the lock screen. Every other window, prompts
    /// included, is captured and drawn magnified, and clicks land on it where it is drawn (the
    /// Screen Recording prompt, universalAccessAuthWarn, sits under the overlay: it stays drawn).
    /// The window that makes it so (its window number), or nil.
    static func blockingWindow() -> (id: Int, above: Bool, lock: Bool)? {
        guard let list = CGWindowListCopyWindowInfo([.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID) as? [[String: Any]] else { return nil }
        let me = ProcessInfo.processInfo.processIdentifier
        var ignore = Set<String>()
        #if WIND_TEST_CHANNEL
        // Tests can ignore a real window left on screen (owner away).
        if let v = ProcessInfo.processInfo.environment["WIND_IGNORE_PROMPTS"] { ignore = Set(v.split(separator: ",").map(String.init)) }
        #endif
        var aboveOverlay = true                         // the list runs front to back
        let overlayShown = list.contains { ($0[kCGWindowOwnerPID as String] as? Int32) == me && ($0[kCGWindowLayer as String] as? Int) == overlayLevel }
        for w in list {
            let layer = w[kCGWindowLayer as String] as? Int ?? 0
            if (w[kCGWindowOwnerPID as String] as? Int32) == me {
                if layer == overlayLevel { aboveOverlay = false }
                continue
            }
            let owner = w[kCGWindowOwnerName as String] as? String ?? ""
            let alpha = w[kCGWindowAlpha as String] as? Double ?? 1
            let sharing = w[kCGWindowSharingState as String] as? Int ?? 1
            let b = w[kCGWindowBounds as String] as? [String: Double] ?? [:]
            let big = (b["Width"] ?? 0) > 60 && (b["Height"] ?? 0) > 40
            if alpha < 0.05 || !big || owner == "Window Server" { continue }   // the recording indicator is 28x28
            if DrawZoom.isMenuBarHost(owner: owner, bounds: b) { continue }
            if ignore.contains(owner) { continue }
            let id = w[kCGWindowNumber as String] as? Int ?? 0
            if lockOwners.contains(owner) {
                // loginwindow also shows the Restart and Shut Down prompts with nothing locked. Taken for the
                // lock screen with Handover off, they gave the real cursor back: the tiny cursor beside
                // the magnified view (owner 2026-11-04). Below the overlay such a prompt is simply drawn;
                // above it the drawn cursor cannot reach it, and the real one has to work.
                if handoverAllowed || !loginDialogOwners.contains(owner) || screenLocked || aboveOverlay { return (id, true, true) }
                continue
            }
            if !handoverAllowed { continue }
            if sharing == 0 { return (id, false, false) }
            // Above the overlay (listed before it). With the overlay not on screen, judge by level:
            // prompts at or above the screen-saver level would stack over it, unless the overlay
            // goes on its own space above them.
            if aboveOverlay && (!overlayShown ? !abovePrompts && layer >= NSWindow.Level.screenSaver.rawValue : true) { return (id, true, false) }
        }
        return nil
    }

    /// macOS 27's MenuBarAgent keeps a transparent window over the whole screen above Wind's overlay and cursor
    /// (layer 26; only a pill at the notch shows: 2026-12-23, 27.2.1). Not a prompt: taken for one, Render handed
    /// over at every zoom-in and Wind's cursor on macOS's zoom gave way to the real one.
    static func isMenuBarHost(owner: String, bounds b: [String: Double]) -> Bool {
        guard owner == "MenuBarAgent", let s = NSScreen.screens.first?.frame else { return false }
        return (b["Width"] ?? 0) >= s.width * 0.9 && (b["Height"] ?? 0) >= s.height * 0.9
    }

    /// "owner, layer, size" of a window for the log.
    static func windowDescription(_ id: Int?) -> String {
        guard let id, let l = CGWindowListCopyWindowInfo([.optionIncludingWindow], CGWindowID(id)) as? [[String: Any]], let w = l.first else { return "window \(id ?? 0)" }
        let b = w[kCGWindowBounds as String] as? [String: Double] ?? [:]
        return "\(w[kCGWindowOwnerName as String] as? String ?? "?") layer \(w[kCGWindowLayer as String] as? Int ?? 0) \(Int(b["Width"] ?? 0))x\(Int(b["Height"] ?? 0))"
    }

    /// Is this window still on screen?
    static func windowOnScreen(_ id: Int) -> Bool {
        guard let list = CGWindowListCopyWindowInfo([.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID) as? [[String: Any]] else { return false }
        return list.contains { ($0[kCGWindowNumber as String] as? Int) == id }
    }

    /// While the engine is wanted and Wind is zoomed, look for prompts 4 times a second.
    private func startPromptWatch() {
        guard promptTimer == nil else { return }
        promptTimer = Timer.scheduledTimer(withTimeInterval: 0.25, repeats: true) { [weak self] _ in self?.promptTick() }
    }

    /// The timer's look for prompts. The window list is read off the main thread: it blocked the tick up
    /// to 22 ms just as windows came and went (2026-11-04, scripts/hitch_truth.py). A read that a change
    /// of hand-over overtook is dropped; the next one is 0.25 s away.
    private static let promptQueue = DispatchQueue(label: "wind.draw.prompts", qos: .userInitiated)
    private var promptReading = false
    private func promptTick() {
        guard visible || DrawZoom.handedOver else { checkPrompts(); return }
        if promptReading || PointerTakeover.shared.active { if !promptReading { checkPrompts() }; return }
        promptReading = true
        let id = DrawZoom.handedOver ? handoverWindow : nil
        DrawZoom.promptQueue.async { [weak self] in
            let (waitedFor, blocking) = queueCPU("wind.draw.prompts") { () -> (Bool, (id: Int, above: Bool, lock: Bool)?) in
                let w = id.map(DrawZoom.windowOnScreen) ?? false
                return (w, w ? nil : DrawZoom.blockingWindow())
            }
            DispatchQueue.main.async {
                guard let self else { return }
                self.promptReading = false
                guard (DrawZoom.handedOver ? self.handoverWindow : nil) == id else { return }
                self.checkPrompts(read: (waitedFor, blocking))
            }
        }
    }

    /// The lock screen came or went with Handover off: the real cursor shows meanwhile, and a capture the lock
    /// screen stopped is started again after it.
    private func setLockUp(_ on: Bool) {
        lockUp = on
        Log.info(on ? "draw engine: lock screen up, no handover: the real cursor shows" : "draw engine: lock screen gone, drawing the cursor again")
        // MB25: the drawn cursor still showing while the real one is back means two pointers.
        Health.event("lockup", on ? "on window=\(DrawZoom.windowDescription(handoverWindow).replacingOccurrences(of: " ", with: "_")) drawnCursorShown=\(cursorLayer.isHidden ? 0 : 1) screenLocked=\(DrawZoom.screenLocked ? 1 : 0)" : "off")
        if on {
            SkyLight.forceHidden = false
            SkyLight.restoreWanted()
        } else if visible {
            if !DrawZoom.backdrop && stream == nil && !starting { haveFrame = false; window?.alphaValue = 0; startStream() }
            else { takeCursor() }
        }
    }

    /// Handover switched off: stop waiting for the window that caused one, the next look takes the view back.
    func stopWaitingForHandover() { handoverWindow = nil; handoverAbove = nil }

    /// Hand the view to macOS's zoom while something is up the overlay cannot show right, and take it
    /// back after. Also called at once when a screenshot or colour-sampler mode starts or ends
    /// (PointerTakeover): it forces the real cursor visible, which render never magnifies (the small
    /// free crosshair beside Wind's big one), and its selection band stacks above the overlay. Handed
    /// over only once the band appeared (0.25 s into a drag), the view jumped mid-drag (2026-11-01).
    func checkPrompts(read: (waitedFor: Bool, blocking: (id: Int, above: Bool, lock: Bool)?)? = nil) {
        let zoomed = visible || DrawZoom.handedOver
        if !zoomed { promptTimer?.invalidate(); promptTimer = nil; return }
        let takeover = PointerTakeover.shared.active && DrawZoom.handoverAllowed
        // Handed over, wait for the window that caused it to close: with the overlay hidden, a
        // window that sat above it (a UserNotificationCenter alert, layer 8) is judged by its
        // level and looked gone, so the engine flipped 4 times a second (2026-11-01).
        if DrawZoom.handedOver, let id = handoverWindow, read?.waitedFor ?? DrawZoom.windowOnScreen(id) { return }
        var blocking = takeover ? nil : (read != nil ? read!.blocking : DrawZoom.blockingWindow())
        let locked = !DrawZoom.handoverAllowed && blocking?.lock == true
        if locked { blocking = nil }
        if locked != lockUp { setLockUp(locked) }
        let prompt = takeover || blocking != nil
        if DrawZoom.handedOver && DrawZoom.failed {     // the capture failed meanwhile: macOS's zoom stays
            DrawZoom.handedOver = false; handoverWindow = nil; handoverAbove = nil
            return
        }
        if prompt && !DrawZoom.handedOver {
            Log.info(takeover ? "draw engine: screenshot or colour-sampler mode; macOS zoom shows it"
                              : "draw engine: a window the capture cannot show is up (lock screen, capture-protected or above the overlay\(blocking?.above == true ? ", over Wind's cursor too" : "")): \(DrawZoom.windowDescription(blocking?.id)); macOS zoom shows it")
            DrawZoom.handedOver = true
            handoverWindow = blocking?.id
            handoverAbove = blocking?.above == true ? blocking?.id : nil
            hide()
            // No capture while macOS's zoom shows the screen: a 4K stream running under it made the
            // handed-over zoom choppy (with a system alert up, 28% of pan refreshes skipped and 32% of
            // steps uneven, against 3% and 6% on plain Transform; owner 2026-11-02). Restarted for the
            // hand back, which waits for its first frame.
            stopStream()
            DrawZoom.enabled = false
            onHandover?(true)
        } else if prompt && DrawZoom.handedOver && (stream != nil || starting) {
            // Something else came up while the hand back warmed the capture: stay with macOS's zoom
            // for it, without the capture (review 2026-11-02), and wait for that window instead.
            Log.info("draw engine: another window the capture cannot show is up; macOS zoom keeps showing it")
            handoverWindow = blocking?.id
            handoverAbove = blocking?.above == true ? blocking?.id : nil
            idleStop?.cancel(); idleStop = nil
            stopStream()
        } else if !prompt && DrawZoom.handedOver {
            // Back only with a fresh frame at hand, so the overlay shows the zoom at once (a cold start
            // takes ~100 ms; the first frame calls this again).
            if !hasFrame {
                if stream == nil && !starting {
                    Log.info("draw engine: it is gone; capturing again before drawing")
                    scheduleIdleStop()                  // lets startStream keep the stream while not drawing
                    handbackSince = CACurrentMediaTime()
                    startStream()
                }
                return
            }
            Log.info(DrawZoom.backdrop ? "draw engine: it is gone; back to drawing" : String(format: "draw engine: it is gone; back to drawing (capture warm after %.0f ms)", (CACurrentMediaTime() - handbackSince) * 1000))
            DrawZoom.handedOver = false
            handoverWindow = nil; handoverAbove = nil
            SkyLight.resetCompositor()                  // leave macOS's zoom before drawing again
            DrawZoom.enabled = true
            onHandover?(false)
        }
    }

    private var handbackSince = 0.0

    /// Switch the engine off for this run and let macOS's zoom take over.
    private func fail(_ why: String) {
        Log.error("draw engine: \(why); using macOS zoom until Wind restarts")
        Health.event("engine-fail", "engine=\(DrawZoom.backdrop ? "backdrop" : "draw") why=\(why.replacingOccurrences(of: " ", with: "_"))")
        DrawZoom.failed = true
        hide()
        stopStream()
        DrawZoom.enabled = false
        onFailure?()
    }

    /// The engine was switched to macOS's zoom: stop the idle capture now, not after its minute at 1x
    /// (a 4K stream running under macOS's zoom makes it choppy; see checkPrompts).
    func stopCapture() {
        guard !visible else { return }
        idleStop?.cancel(); idleStop = nil
        if stream != nil || starting { stopStream(); Log.info("draw engine: capture stopped (engine switched)") }
    }

    /// Saturation (#599) changed: render filters its own picture (the capture leaves Saturation's windows out,
    /// which stay below the opaque overlay), Backdrop its own backdrop (Saturation's layers hide while it is up).
    /// Wind's drawn cursor and the crosshair stay unfiltered, like the real cursor at 1x.
    func saturationChanged() {
        CATransaction.begin(); CATransaction.setDisableActions(true)
        image.filters = Saturation.shared.makeFilter().map { [$0] }
        metal.filters = Saturation.shared.makeFilter().map { [$0] }
        backdropLayer?.filters = Saturation.shared.makeFilter().map { [$0] }
        CATransaction.commit()
        Saturation.shared.covered = visible && DrawZoom.backdrop
        updateCaptureExclusions()
    }

    /// A running capture leaves out the overlay and Saturation's current windows.
    private func updateCaptureExclusions() {
        guard let s = stream, let win = window else { return }
        let left = Set([CGWindowID(win.windowNumber)] + Saturation.shared.windowIDs)
        Task {
            do {
                let content = try await SCShareableContent.excludingDesktopWindows(false, onScreenWindowsOnly: false)
                guard let display = content.displays.first(where: { $0.displayID == CGMainDisplayID() }) else { return }
                try await s.updateContentFilter(SCContentFilter(display: display, excludingWindows: content.windows.filter { left.contains($0.windowID) }))
            } catch {
                Log.error("draw engine: could not update the capture for saturation: \(error.localizedDescription)")
            }
        }
    }

    private func stopStream() {
        generation += 1
        starting = false                             // a start in flight is dropped (its generation is old); a new one may begin (MB22)
        latest = nil; latestBuffer = nil; captureStale = false
        capLock.lock(); capPrev = nil; capNewest = nil; capLock.unlock()
        inFlight = nil; encodedView = nil
        upscaler?.release()
        if let s = stream { stream = nil; s.stopCapture { _ in } }
    }

    /// The current system cursor's image and hotspot, if it changed.
    private func cursorShape() {
        let (sys, gen, known) = ClearCursor.shared.shapeAndKey()   // the app's cursor, not Wind's transparent one
        // ClearCursor's counter moves with every new shape: the same one (the 1 s recheck) changed nothing.
        if gen >= 0 && gen == cursorGen && cursorKey != nil { return }
        cursorGen = gen
        if let cur = sys {
            let img = cur.image
            // Same size and hotspot can still be another cursor (resize, badges): compare pixels. ClearCursor's
            // poll already read them for the shape it keeps.
            let key = known ?? img.cursorKey
            if key != cursorKey {
                cursorKey = key; cursorSize = img.size; cursorHotSpot = cur.hotSpot
                // A shape seen before goes up as the same CGImage, which Core Animation has already prepared: a new
                // one per change was decoded and colour-converted again in the commit (prepare_image, copy_image),
                // on every hover between a hand and an arrow (2026-12-24 profile).
                if let key, !DrawZoom.cursorProbes, let c = shapeCache[key], c.size == img.size {
                    cursorLayer.contents = c.cg
                    return
                }
                var r = CGRect(origin: .zero, size: img.size)
                var cg = img.cgImage(forProposedRect: &r, context: nil, hints: nil)
                if let key, let cg, !DrawZoom.cursorProbes {
                    if shapeCache.count >= 16 { shapeCache.removeAll() }
                    shapeCache[key] = (cg, img.size)
                }
                #if WIND_TEST_CHANNEL
                // Test probes. WIND_CURSOR_PROBE: a fixed 12 x 12 pt magenta block on the hotspot, so
                // scripts/cursor_truth.py measures where the cursor is, whatever its shape (a silhouette's
                // centroid moved with each shape change and read as jumps). WIND_CURSOR_SHAPE_PROBE: the
                // shape as a magenta silhouette, for scripts/cursor_shape_truth.py (its area).
                let env = ProcessInfo.processInfo.environment
                if env["WIND_CURSOR_PROBE"] != nil && env["WIND_CURSOR_SHAPE_PROBE"] == nil,
                   let ctx = CGContext(data: nil, width: 24, height: 24, bitsPerComponent: 8, bytesPerRow: 0,
                                       space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) {
                    ctx.setFillColor(CGColor(red: 1, green: 0, blue: 1, alpha: 1)); ctx.fill(CGRect(x: 0, y: 0, width: 24, height: 24))
                    cg = ctx.makeImage(); cursorSize = CGSize(width: 12, height: 12); cursorHotSpot = CGPoint(x: 6, y: 6)
                }
                if env["WIND_CURSOR_SHAPE_PROBE"] != nil, let src = cg,
                   let ctx = CGContext(data: nil, width: src.width, height: src.height, bitsPerComponent: 8, bytesPerRow: 0,
                                       space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) {
                    let rect = CGRect(x: 0, y: 0, width: src.width, height: src.height)
                    ctx.clip(to: rect, mask: src)
                    ctx.setFillColor(CGColor(red: 1, green: 0, blue: 1, alpha: 1)); ctx.fill(rect)
                    cg = ctx.makeImage()
                }
                #endif
                cursorLayer.contents = cg
            }
        }
    }

    /// Drawn cursor images by their pixels and point size (cursorShape); at most 16, then it starts over.
    private var shapeCache: [Data: (cg: CGImage, size: CGSize)] = [:]
    #if WIND_TEST_CHANNEL
    private static let cursorProbes = ProcessInfo.processInfo.environment["WIND_CURSOR_PROBE"] != nil || ProcessInfo.processInfo.environment["WIND_CURSOR_SHAPE_PROBE"] != nil
    #else
    private static let cursorProbes = false
    #endif

    /// Called every tick with the pointer (desktop points): place the drawn cursor.
    func updateCursor(_ p: CGPoint) {
        DrawZoom.beat = CACurrentMediaTime()
        guard visible, primary != nil else { return }
        let now = CACurrentMediaTime()
        var shapeDue = false
        // macOS can show the real cursor again (entering the Dock, an app switch): checked every frame
        // (one shared-memory byte), so it shows for a frame at most (it stayed up to 0.1 s, 2026-11-02).
        // Not in the 0.1 s after taking it: the scoreboard can still read shown then, and a forced
        // show+hide right after the order-in blocked the first zoom tick 7 ms on WindowServer (2026-10-31).
        if SkyLight.forceHidden && now - cursorTakenAt > 0.1 { Stall.time("cursor keep") { SkyLight.hideRealCursor(clear: true) } }
        // Something else gave the real cursor back while the overlay shows a picture (Wind's cursor on
        // macOS's zoom going off right after a handover back): take it again at once.
        if haveFrame && !SkyLight.forceHidden && !lockUp { takeCursor() }
        // The shape (arrow, I-beam, ...) changes rarely. With ClearCursor on, its generation below says when; else
        // only when some process set a cursor (the seed, one shared byte) or once a second: reading the cursor
        // every 0.1 s was 2.5 ms median and 12 ms p99 of the tick (2026-12-23 swarm, s-tick-2).
        let seed = SkyLight.cursorSeed
        if SkyLight.forceHidden && (now - lastCursorCheck > 1 || (ClearCursor.shared.generation == -1 && seed != lastCursorSeed && now - lastCursorCheck > 0.1)) {
            lastCursorCheck = now; lastCursorSeed = seed
            shapeDue = true
        }
        // An app set a new cursor (ClearCursor kept it): draw it this tick, not at the next 0.1 s check.
        if SkyLight.forceHidden && ClearCursor.shared.generation != cursorGen { shapeDue = true }
        lastTickAt = now
        tickTookNet(now)
        lastPointer = p
        CATransaction.begin(); CATransaction.setDisableActions(true)
        // A new shape goes up in the same commit as its size and place, with no implicit animation:
        // set on its own (outside this transaction) the new image and the new size reached the screen
        // a frame apart, and the cursor showed big for a frame at every shape change (owner
        // 2026-10-31: I-beam, scroll bar, resize edge).
        if shapeDue { Stall.time("cursor shape") { cursorShape() } }
        var st = Drawn(center: center, scale: scale, pointer: p, crosshair: crosshair, shot: shot?.geom)
        if gpu { st = gpuTick(st) }
        else if pendingCapture { showCapture() }
        drawOverlay(st)
        Stall.time("commit") { CATransaction.commit() }
    }

    /// What the overlay draws on top of the picture: the view it maps desktop points with, the pointer
    /// and Inspect's crosshair, and Wind's screenshot selection as it was at that tick.
    private struct Drawn { var center: CGPoint; var scale: Double; var pointer: CGPoint; var crosshair: CGPoint?; var shot: ShotGeom? }

    /// The drawn cursor, Wind's screenshot selection and Inspect's crosshair, mapped with `d`'s view
    /// (inside the caller's transaction).
    private func drawOverlay(_ d: Drawn) {
        guard let screen = primary else { return }
        let W = screen.frame.width, H = screen.frame.height
        let c = d.center, s = d.scale, p = d.pointer
        // Screen position of the pointer (top-left origin), then the layer frame (bottom-left).
        let sx = (p.x - c.x) * s + W / 2, sy = (p.y - c.y) * s + H / 2
        let w = cursorSize.width * s, h = cursorSize.height * s
        let shooting = shot?.active ?? false
        let hideNow = pointerHidden || lockHidden || shooting
        #if WIND_TEST_CHANNEL
        if hideNow != cursorLayer.isHidden { Log.verbose("drawn cursor \(hideNow ? "hidden" : "shown") (pointer \(pointerHidden), lock \(lockHidden), shot \(shooting))") }
        #endif
        cursorLayer.isHidden = hideNow   // the selection's crosshair replaces it
        drawnHidden = hideNow
        // The selection in the same commit as the cursor: the crosshair at the pointer the view was placed
        // for, the box's anchor where its desktop point is shown now. On xBR while the view moves that is
        // the tick of the picture on screen, as for the cursor: the selection as it is now, mapped with that
        // older view, put the crosshair one tick's hand step times the level off the screen centre, a little
        // more or less each frame (owner 2026-11-03, "the screenshot cursor is wobbly again").
        shotLayers.update(d.shot, map: { CGPoint(x: W / 2 + ($0.x - c.x) * s, y: H / 2 - ($0.y - c.y) * s) }, mag: s, px: 1)
        crossRoot.isHidden = d.crosshair == nil         // also on ticks with no view write (at an edge)
        if let x = d.crosshair { placeCross(x, center: c, scale: s, W: W, H: H) }
        cursorLayer.frame = CGRect(x: sx - cursorHotSpot.x * s, y: H - sy - (h - cursorHotSpot.y * s), width: w, height: h)
    }

    /// The crosshair at a desktop point, magnified by the view's scale like the drawn cursor (owner
    /// 2026-11-18: it stayed small while the picture under it was magnified). The test probe block
    /// stays 12 screen points so the zoomed-screen capture finds it the same at every level.
    private func placeCross(_ x: CGPoint, center c: CGPoint, scale s: Double, W: Double, H: Double) {
        crossRoot.position = CGPoint(x: W / 2 + (x.x - c.x) * s, y: H / 2 - (x.y - c.y) * s)
        if crossScale != s {
            crossScale = s
            crossRoot.setAffineTransform(CGAffineTransform(scaleX: s, y: s))
            if Crosshair.probe { crossProbe.frame = CGRect(x: -6 / s, y: -6 / s, width: 12 / s, height: 12 / s) }
        }
    }
    private var crossScale = 1.0

    private func layout() {
        guard let screen = primary else { return }
        let W = screen.frame.width, H = screen.frame.height
        drainNewest()
        if visible { publishCapView(Upscaler.view(center: center, scale: scale, size: screen.frame.size), size: screen.frame.size, px: Double(latest?.width ?? Int(W * screen.scale)) / W) }
        CATransaction.begin(); CATransaction.setDisableActions(true)
        // Each written only when it changes: a layer property set to its own value still goes into the commit.
        let cf: CALayerContentsFilter = activeScaling == .nearest ? .nearest : .linear   // xBR without its pass is Nearest
        if cursorLayer.magnificationFilter != cf { cursorLayer.magnificationFilter = cf }
        let mf = CGRect(x: 0, y: 0, width: W, height: H)
        if metal.frame != mf { metal.frame = mf }
        if DrawZoom.backdrop {
            placeBackdrop(W, H)
            crossRoot.isHidden = crosshair == nil
            if let c = crosshair { placeCross(c, center: center, scale: scale, W: W, H: H) }
        } else if gpu {
            // Wind's own pass draws a screen-sized picture into the Metal layer (shown by show()). The view
            // moves with the next pass, the crosshair with it (drawOverlay at the tick).
        } else {
            if !metal.isHidden { metal.isHidden = true }
            if image.isHidden { image.isHidden = false }
            if image.magnificationFilter != .nearest { image.magnificationFilter = .nearest }   // Nearest, or xBR without its pass
            // The view moved over frames that were skipped as unchanged where it was: show the newest.
            if captureStale && haveFrame { showCapture() }
            // The desktop point at `center` sits at the screen centre.
            image.frame = CGRect(x: W / 2 - center.x * scale, y: H / 2 - (H - center.y) * scale, width: W * scale, height: H * scale)
            // The crosshair in the same commit as the view, so both reach the same frame.
            crossRoot.isHidden = crosshair == nil
            if let c = crosshair { placeCross(c, center: center, scale: scale, W: W, H: H) }
        }
        CATransaction.commit()
    }

    private func makeWindow() {
        guard let screen = NSScreen.screens.first else { return }
        let w = NSWindow(contentRect: screen.frame, styleMask: .borderless, backing: .buffered, defer: false)
        w.level = NSWindow.Level(rawValue: DrawZoom.overlayLevel)
        w.ignoresMouseEvents = true
        w.isOpaque = true
        w.backgroundColor = .black
        w.hasShadow = false
        // No AppKit order-in animation: by default the overlay appeared 1.3-1.7% SMALLER than the
        // screen and grew back over ~120 ms, the "push back" at every zoom-in start (2026-10-31).
        w.animationBehavior = .none
        w.isReleasedWhenClosed = false
        w.collectionBehavior = [.canJoinAllSpaces, .stationary, .fullScreenAuxiliary, .ignoresCycle]
        w.canHide = false   // see WindCursor
        w.sharingType = DrawZoom.hiddenFromCapture ? .none : .readOnly   // other apps' captures get the unzoomed desktop
        let v = NSView(frame: CGRect(origin: .zero, size: screen.frame.size))
        v.wantsLayer = true
        v.layer?.backgroundColor = NSColor.black.cgColor
        image.contentsGravity = .resize
        image.minificationFilter = .linear
        v.layer?.addSublayer(image)
        metal.isHidden = true
        metal.isOpaque = true
        metal.pixelFormat = .bgra8Unorm
        metal.framebufferOnly = false                  // the passes write it from a compute kernel
        metal.presentsWithTransaction = true           // each picture in the same commit as its cursor
        metal.maximumDrawableCount = 3
        metal.frame = v.bounds
        v.layer?.addSublayer(metal)
        // Crosshair's desktop-point design, scaled by the level where it is placed (placeCross).
        let path = CGMutablePath(), a = Crosshair.armPt, g = Crosshair.gapPt
        path.move(to: CGPoint(x: -a, y: 0)); path.addLine(to: CGPoint(x: -g, y: 0))
        path.move(to: CGPoint(x: g, y: 0)); path.addLine(to: CGPoint(x: a, y: 0))
        path.move(to: CGPoint(x: 0, y: -a)); path.addLine(to: CGPoint(x: 0, y: -g))
        path.move(to: CGPoint(x: 0, y: g)); path.addLine(to: CGPoint(x: 0, y: a))
        crossOutline.strokeColor = NSColor.black.withAlphaComponent(0.6).cgColor; crossOutline.lineWidth = Crosshair.linePt * 2.2
        crossLine.strokeColor = NSColor.white.cgColor; crossLine.lineWidth = Crosshair.linePt
        for l in [crossOutline, crossLine] { l.path = path; l.fillColor = nil; l.lineCap = .butt; crossRoot.addSublayer(l) }
        if Crosshair.probe {                            // test builds: the capture finds it by a magenta block
            crossProbe.backgroundColor = CGColor(srgbRed: 1, green: 0, blue: 1, alpha: 1)
            crossProbe.frame = CGRect(x: -6, y: -6, width: 12, height: 12)
            crossRoot.insertSublayer(crossProbe, at: 0)
        }
        crossRoot.bounds = .zero
        crossRoot.isHidden = true
        v.layer?.addSublayer(crossRoot)
        v.layer?.addSublayer(cursorLayer)
        v.layer?.addSublayer(shotLayers.root)
        w.contentView = v
        SkyLight.ignoreForWindowPicker(windowNumber: w.windowNumber)    // screenshot window mode picked it
        window = w
        if let s = NSScreen.screens.first { screenKey = key(of: s) }
        if !observing {
            observing = true
            NotificationCenter.default.addObserver(forName: NSApplication.didChangeScreenParametersNotification, object: nil, queue: .main) { [weak self] _ in
                self?.screensChanged()
            }
        }
    }

    /// What the capture depends on, and the usable area, which the Dock and menu bar change.
    private struct ScreenKey: Equatable { var frame: CGRect; var scale: CGFloat; var id: NSNumber?; var usable: CGRect }
    private var screenKey: ScreenKey?
    private func key(of s: NSScreen) -> ScreenKey {
        ScreenKey(frame: s.frame, scale: s.backingScaleFactor, id: s.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber, usable: s.visibleFrame)
    }

    /// Resolution, scaling or the main display changed: resize the overlay and recapture.
    private func screensChanged() {
        primaryCache = nil                           // whichever observer runs first
        guard let w = window, let screen = NSScreen.screens.first else { return }
        if NSScreen.screens.count > 1 && visible { fail("a second display was attached (not supported yet)"); return }
        // The Dock growing or shrinking as an app opens or quits posts this too, with nothing changed for
        // the capture: restarting it blanked the overlay 135-166 ms each time (owner 2026-11-04). Only
        // that case is skipped: other notifications with an equal frame (a console switch) still recapture.
        let now = key(of: screen), was = screenKey
        screenKey = now
        if let was, was != now, was.frame == now.frame, was.scale == now.scale, was.id == now.id { return }
        w.setFrame(screen.frame, display: false)
        w.contentView?.frame = CGRect(origin: .zero, size: screen.frame.size)
        stopStream()
        if visible && !DrawZoom.backdrop {
            haveFrame = false; w.alphaValue = 0
            // Under the lock screen (Handover off) the capture gets no frames: setLockUp(false) starts it after,
            // as for a stopped stream; a fail-over meanwhile turned Render off until Wind restarted.
            if !lockUp {
                startStream()
                // As at zoom-in: no picture soon means macOS's zoom takes over, never a blank overlay (MB22).
                let gen = generation
                DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) { [weak self] in
                    guard let self, self.visible, !self.lockUp, !self.haveFrame, self.generation == gen else { return }
                    self.fail("no captured frame after a display change")
                }
            }
        }
        // Backdrop has no capture: it stays shown at the new size (alpha 0 with no stream to bring it back
        // left a blank screen with no pointer until zoom-out).
        layout()
        Log.info("draw engine: display changed, \(DrawZoom.backdrop ? "backdrop resized" : "recapturing")")
        Health.event("display", "changed visible=\(visible ? 1 : 0) backdrop=\(DrawZoom.backdrop ? 1 : 0) screens=\(NSScreen.screens.count)")
    }

    private func startStream() {
        guard stream == nil, !starting, !DrawZoom.backdrop, let win = window else { return }
        starting = true
        let windowID = CGWindowID(win.windowNumber)
        let left = Set([windowID] + Saturation.shared.windowIDs)   // Saturation's windows: the overlay filters itself
        generation += 1
        let gen = generation
        startGen = gen
        Task {
            do {
                #if WIND_TEST_CHANNEL
                if ProcessInfo.processInfo.environment["WIND_DRAW_FAIL"] != nil {
                    throw NSError(domain: "Wind", code: 1, userInfo: [NSLocalizedDescriptionKey: "simulated capture failure"])
                }
                #endif
                let content = try await SCShareableContent.excludingDesktopWindows(false, onScreenWindowsOnly: false)
                guard let display = content.displays.first(where: { $0.displayID == CGMainDisplayID() }) else {
                    throw NSError(domain: "Wind", code: 2, userInfo: [NSLocalizedDescriptionKey: "main display not capturable"])
                }
                let own = content.windows.filter { left.contains($0.windowID) }
                let filter = SCContentFilter(display: display, excludingWindows: own)
                let cfg = SCStreamConfiguration()
                let px = await MainActor.run { NSScreen.screens.first?.backingScaleFactor ?? 2 }
                cfg.width = Int(Double(display.width) * px); cfg.height = Int(Double(display.height) * px)
                cfg.minimumFrameInterval = CMTime(value: 1, timescale: 240)
                cfg.showsCursor = false
                cfg.queueDepth = 4
                cfg.pixelFormat = kCVPixelFormatType_32BGRA
                let s = SCStream(filter: filter, configuration: cfg, delegate: self)
                try s.addStreamOutput(self, type: .screen, sampleHandlerQueue: DispatchQueue(label: "wind.draw.capture", qos: .userInteractive))
                try await s.startCapture()
                await MainActor.run {
                    if self.startGen == gen { self.starting = false }
                    if self.generation == gen && (self.visible || self.idleStop != nil) {
                        self.stream = s
                        if left != Set([windowID] + Saturation.shared.windowIDs) { self.updateCaptureExclusions() }   // changed meanwhile
                    } else { s.stopCapture { _ in } }
                }
                Log.info("draw engine: capturing \(cfg.width)x\(cfg.height), overlay excluded (\(own.count) window)")
            } catch {
                await MainActor.run {
                    if self.startGen == gen { self.starting = false }
                    guard self.generation == gen else { return }   // an old start failing says nothing about the new one
                    self.fail("capture failed: \(error.localizedDescription) (Screen Recording permission?)")
                }
            }
        }
    }

    private static let statusKey = SCStreamFrameInfo.status.rawValue as NSString
    private static let dirtyKey = SCStreamFrameInfo.dirtyRects.rawValue as NSString
    private static let colorSpaceKey = "IOSurfaceColorSpace" as CFString
    func stream(_ s: SCStream, didOutputSampleBuffer sb: CMSampleBuffer, of type: SCStreamOutputType) {
        queueCPU("wind.draw.capture") { captured(s, sb, type) }
    }
    private func captured(_ s: SCStream, _ sb: CMSampleBuffer, _ type: SCStreamOutputType) {
        // The attachments are read as the CF objects they are: bridging them to a Swift [[SCStreamFrameInfo: Any]]
        // copied the dictionary at every frame (12-18 samples of a Render profile at about 120 frames/s, 2026-12-24).
        guard type == .screen,
              let arr = CMSampleBufferGetSampleAttachmentsArray(sb, createIfNecessary: false), CFArrayGetCount(arr) > 0,
              let raw = CFArrayGetValueAtIndex(arr, 0) else { return }
        let info = unsafeBitCast(raw, to: NSDictionary.self)
        guard let st = info[DrawZoom.statusKey] as? NSNumber, st.intValue == SCFrameStatus.complete.rawValue,
              let pb = CMSampleBufferGetImageBuffer(sb), let surf = CVPixelBufferGetIOSurface(pb)?.takeUnretainedValue() else { return }
        // The capture's colour space comes as the display's ICC profile on every surface. As layer contents, Core
        // Animation parsed it again at each swap (ColorSyncProfileCreate under the commit: 8-9 ms/s of main on a
        // Render pan at 125 Hz, 2026-12-24). It is kept once here (the xBR drawable carries it) and taken off
        // the surface: untagged, Core Animation shows it unconverted, as for the display's own profile (8 pt
        // patches of Display P3 colours at 2x matched the 1x screen the same, 1380 of them; a Display P3
        // tagged capture was off by 2 on 192).
        let sref = unsafeBitCast(surf, to: IOSurfaceRef.self)
        if let v = IOSurfaceCopyValue(sref, DrawZoom.colorSpaceKey) {
            capLock.lock()
            if capColorSpaceValue.map({ !CFEqual($0, v) }) ?? true { capColorSpaceValue = v; capColorSpace = Upscaler.colorSpace(value: v) }
            capLock.unlock()
            IOSurfaceRemoveValue(sref, DrawZoom.colorSpaceKey)
        }
        // Wind's pass runs only for a change in the view (on this queue, before the main thread sees it).
        let dirty: [CGRect]? = (info[DrawZoom.dirtyKey] as? NSArray).map { a in
            var out: [CGRect] = []; out.reserveCapacity(a.count)
            for d in a { if let d = d as? NSDictionary, let r = CGRect(dictionaryRepresentation: d) { out.append(r) } }
            return out
        }
        let cmp = changedInView(pb, dirty: dirty)
        // A frame that changed nothing in a shown view waits here for whoever reads it next (drainNewest) instead
        // of a main-thread hop per frame; one still goes every 100 ms.
        let now = CACurrentMediaTime()
        capLock.lock()
        if !cmp.changed && cmp.view != nil && now - capHopAt < 0.1 {
            capNewest = (s, pb, surf)
            #if WIND_TEST_CHANNEL
            capCounts[4] += 1
            #endif
            capLock.unlock()
            return
        }
        capHopAt = now; capNewest = nil
        capLock.unlock()
        DispatchQueue.main.async {
            guard self.stream === s else { return }    // a stopped stream's late frames are dropped
            // Compared against a view that has moved since (the tick published a new one after this frame was
            // compared): a change in the part just come into view would be missed, and stay stale once the view
            // stops. Counted as changed (review 2026-11-03).
            let changed = cmp.changed || cmp.view != self.publishedCapView
            self.latestBuffer = pb
            if changed { self.captureSeq += 1 }
            if self.latest == nil && !self.visible && self.warmingSince > 0 {
                Log.info(String(format: "draw engine: capture warm %.0f ms after the zoom was asked for", (CACurrentMediaTime() - self.warmingSince) * 1000))
                self.warmingSince = 0
            }
            let first = self.latest == nil
            self.latest = surf
            if first && DrawZoom.handedOver { self.checkPrompts() }   // the hand back waited for this frame
            guard self.visible else { return }
            self.frames += 1
            if !changed && self.haveFrame {
                // Nothing new where the view is (the overlay's own commit, or a change elsewhere): no pass,
                // and no new contents either, which would bring the next such frame (a loop at the refresh
                // rate that kept WindowServer at 41-54% CPU and the GPU at 54-66% with the view still).
                if !self.gpu { self.captureStale = true }
                return
            }
            if self.gpu && self.haveFrame {
                // While the zoom ticks, the next tick runs a pass for it (shown the tick after). A still
                // view runs it here; so does a link that paused with this frame still unpassed.
                if CACurrentMediaTime() - self.lastTickAt < 0.02 {
                    self.netFrame = (self.captureSeq, CACurrentMediaTime()); self.armNet(CACurrentMediaTime() + 0.012)
                    return
                }
                Stall.time("present") { _ = self.presentNow() }
                return
            }
            // While the zoom ticks, a captured frame goes up with the tick's own commit: committed
            // here, at a random phase, it was a second commit per refresh racing WindowServer.
            if self.haveFrame && CACurrentMediaTime() - self.lastTickAt < 0.02 {
                self.pendingCapture = true
                // Only if the link paused: this frame, still pending, and no tick since it arrived.
                // (Committing whatever was pending put a newer frame up off-phase; review 2026-10-31.)
                self.netFrame = (self.captureSeq, CACurrentMediaTime()); self.armNet(CACurrentMediaTime() + 0.012)
                return
            }
            self.pendingCapture = false
            if self.gpu { self.presentNow() }
            else {
                CATransaction.begin(); CATransaction.setDisableActions(true)
                self.showCapture()
                CATransaction.commit()
            }
            if !self.haveFrame {
                self.haveFrame = true; self.window?.alphaValue = 1
                self.takeCursor()
                Log.info(String(format: "draw engine: first frame %.0f ms after zooming in", (CACurrentMediaTime() - self.shownAt) * 1000))
            }
        }
    }

    /// The stream ended (display sleep, permission revoked, ...): restart once, else fall back, so a
    /// frozen picture never stays over the live screen.
    func stream(_ s: SCStream, didStopWithError error: Error) {
        DispatchQueue.main.async {
            guard self.stream === s else { return }
            Log.error("draw engine: capture stopped: \(error.localizedDescription)")
            Health.event("capture", "stopped visible=\(self.visible ? 1 : 0) lockUp=\(self.lockUp ? 1 : 0) restarts=\(self.restarts) error=\(error.localizedDescription.replacingOccurrences(of: " ", with: "_"))")
            self.stopStream()
            guard self.visible, !self.lockUp else { return }    // setLockUp restarts it after the lock screen
            // "Keeps stopping" means stops close together, not three over a whole day (MB23).
            let now = CACurrentMediaTime()
            if now - self.lastStopAt > 30 { self.restarts = 0 }
            self.lastStopAt = now
            self.restarts += 1
            if self.restarts > 2 { self.fail("capture keeps stopping"); return }
            self.haveFrame = false
            self.window?.alphaValue = 0
            self.startStream()
            let gen = self.generation
            DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) {
                guard self.visible, !self.haveFrame, self.generation == gen else { return }
                self.fail("no captured frame after a restart")
            }
        }
    }

    // MARK: render scaling

    /// Render scaling (Config.renderScaling): Nearest is the layer's own filter (no extra work); xBR is
    /// Wind's Metal pass (Upscaler), built the first time it is wanted. Until the kernels are ready, or if
    /// they cannot run, xBR shows as Nearest.
    private(set) var scaling: RenderScaling = .nearest
    private var upscaler: Upscaler?
    private var upscalerLoading = false
    private var upscalerFailed = false
    /// Wind's own pass draws the picture.
    var gpu: Bool { scaling.usesShader && upscaler != nil && !DrawZoom.backdrop }
    /// The filter actually in use (xBR falls back to Nearest without Metal).
    var activeScaling: RenderScaling { scaling.usesShader && !gpu ? .nearest : scaling }
    private var captureSeq = 0, encodedSeq = -1
    private var encodedView: Upscaler.View?
    /// The pass a tick encoded, shown by the next tick (or 12 ms later if no tick comes).
    private var inFlight: (drawable: CAMetalDrawable, buffer: MTLCommandBuffer, drawn: Drawn, uv: Upscaler.View, id: Int)?
    private var inFlightIDs = 0
    /// The view the picture on screen was made for.
    private var drawnView: (drawn: Drawn, uv: Upscaler.View)?
    private var prevTick: Drawn?
    private var lastPointer: CGPoint?
    /// Ticks that had to wait more than 1 ms for the previous tick's pass (tests and the log).
    private(set) var lateWaits = 0

    /// From the config (Magnifier.apply). Applies at once, also while zoomed.
    func setScaling(_ s: RenderScaling) {
        guard s != scaling else { return }
        scaling = s
        if s.usesShader && DrawZoom.enabled && !DrawZoom.backdrop { loadUpscaler() }
        if !gpu { inFlight = nil; drawnView = nil; encodedView = nil; upscaler?.release(); publishCapView(nil, size: .zero, px: 1) }
        Log.info("render scaling: \(s.label)\(s.usesShader && !gpu ? " (Nearest until Wind's Metal pass is ready)" : "")")
        refreshPicture()
    }

    private func loadUpscaler() {
        guard upscaler == nil, !upscalerLoading, !upscalerFailed else { return }
        upscalerLoading = true
        let t0 = CACurrentMediaTime()
        #if WIND_TEST_CHANNEL
        let simulateFailure = ProcessInfo.processInfo.environment["WIND_UPSCALE_FAIL"] != nil
        #else
        let simulateFailure = false
        #endif
        DispatchQueue.global(qos: .userInitiated).async {
            let u = simulateFailure ? nil : Upscaler.make()
            if simulateFailure { Log.error("render scaling: simulated Metal failure; using Nearest") }
            DispatchQueue.main.async {
                self.upscalerLoading = false
                guard let u else { self.upscalerFailed = true; return }
                self.upscaler = u
                Log.info(String(format: "render scaling: Metal pass ready in %.0f ms (%@)", (CACurrentMediaTime() - t0) * 1000, u.device.name))
                if self.scaling.usesShader { self.refreshPicture() }
            }
        }
    }

    /// The picture again after the filter changed: the captured frame on the layer, or a pass of Wind's own.
    private func refreshPicture() {
        drainNewest()
        guard visible, haveFrame, latest != nil else { layout(); return }
        if gpu { encodedView = nil; layout(); presentNow(); return }
        CATransaction.begin(); CATransaction.setDisableActions(true)
        showCapture()
        if let p = lastPointer { drawOverlay(Drawn(center: center, scale: scale, pointer: p, crosshair: crosshair, shot: shot?.geom)) }
        CATransaction.commit()
        layout()
    }

    /// Wind's pass failed at run time: Nearest for the rest of this run.
    private func upscaleFailed(_ why: String) {
        Log.error("render scaling: \(why); using Nearest until Wind restarts")
        upscalerFailed = true
        upscaler = nil
        inFlight = nil; drawnView = nil; encodedView = nil
        publishCapView(nil, size: .zero, px: 1)
        refreshPicture()
    }

    /// A pass for the current view, shown now: the first frame, a new captured frame while the view is
    /// still, a filter change. Waits for the GPU (1-2 ms); a tick never does (gpuTick).
    @discardableResult private func presentNow() -> Bool {
        drainNewest()
        guard let u = upscaler, let src = latest, let screen = primary else { return false }
        if let f = inFlight { f.buffer.waitUntilCompleted(); inFlight = nil }   // superseded by this one
        let uv = Upscaler.view(center: center, scale: scale, size: screen.frame.size)
        guard let dr = drawable(for: src) else { return false }
        guard let cb = u.encode(src: src, view: uv, into: dr.texture, hold: latestBuffer) else { upscaleFailed("a pass could not be encoded"); return false }
        cb.waitUntilCompleted()
        guard cb.status == .completed else { upscaleFailed("a pass failed (\(cb.error?.localizedDescription ?? "?"))"); return false }
        encodedView = uv; encodedSeq = captureSeq
        publishCapView(uv, size: screen.frame.size, px: Double(src.width) / screen.frame.width)
        let d = Drawn(center: center, scale: scale, pointer: lastPointer ?? center, crosshair: crosshair, shot: shot?.geom)
        CATransaction.begin(); CATransaction.setDisableActions(true)
        show(dr)
        drawnView = (d, uv)
        if lastPointer != nil { drawOverlay(d) }        // the cursor on the view now shown
        CATransaction.commit()
        return true
    }

    // The safety net for a display link that pauses (the view stopped): a captured frame that waits for the
    // next tick (netFrame: its captureSeq and arrival), or the pass a tick encoded for the next one to show
    // (netFlight: its id and the tick's time), goes up 12 ms later if no tick came. One timer, re-armed, and
    // disarmed by the tick that took them: an asyncAfter per frame and per pass was a main-thread wake each,
    // nearly all of them finding the tick had already done it (2026-12-24: 110-250 fewer wakeups/s and 2-4 ms/s
    // less on a steady pan; it still fires a few times per pan stop).
    private var netFrame: (seq: Int, arrived: Double)?
    private var netFlight: (id: Int, at: Double)?
    private var netTimer: DispatchSourceTimer?
    private var netDue = Double.infinity

    private func armNet(_ due: Double) {
        if netTimer == nil {
            let t = DispatchSource.makeTimerSource(flags: .strict, queue: .main)
            t.setEventHandler { [weak self] in self?.netFired() }
            t.resume()
            netTimer = t
        }
        guard due < netDue else { return }               // it fires earlier already, and re-arms for this then
        netDue = due
        netTimer?.schedule(deadline: .now() + max(0, due - CACurrentMediaTime()), repeating: .never, leeway: .microseconds(500))
    }

    /// A tick at `now` took whatever was waiting (the guards below would refuse it): no wake for it.
    private func tickTookNet(_ now: Double) {
        if let f = netFrame, f.arrived <= now { netFrame = nil }
        if let g = netFlight, g.at < now { netFlight = nil }
        if netFrame == nil && netFlight == nil && netDue < .infinity { netDue = .infinity; netTimer?.schedule(deadline: .distantFuture) }
    }

    private func netFired() {
        netDue = .infinity
        let now = CACurrentMediaTime()
        if let f = netFrame, now >= f.arrived + 0.0115 {
            netFrame = nil
            if gpu {
                if visible, encodedSeq < f.seq, captureSeq == f.seq, lastTickAt < f.arrived { presentNow() }
            } else if pendingCapture, captureSeq == f.seq, lastTickAt < f.arrived, visible {
                CATransaction.begin(); CATransaction.setDisableActions(true); showCapture(); CATransaction.commit()
            }
        }
        if let g = netFlight, now >= g.at + 0.0115 {
            netFlight = nil
            if let f = inFlight, f.id == g.id, lastTickAt <= g.at, visible {
                inFlight = nil
                f.buffer.waitUntilCompleted()
                if f.buffer.status != .completed { upscaleFailed("a pass failed") }
                else {
                    CATransaction.begin(); CATransaction.setDisableActions(true)
                    show(f.drawable)
                    drawnView = (f.drawn, f.uv)
                    var d = f.drawn; d.pointer = lastPointer ?? d.pointer; d.shot = shot?.geom
                    drawOverlay(d)
                    CATransaction.commit()
                }
            }
        }
        let next = min(netFrame.map { $0.arrived + 0.012 } ?? .infinity, netFlight.map { $0.at + 0.012 } ?? .infinity)
        if next < .infinity { armNet(next) }
    }

    /// One tick with Wind's pass (inside the tick's transaction): show the pass the previous tick encoded,
    /// encode one for this tick if the view or the captured frame changed, and say what to draw on top.
    /// While the view moves the picture is one refresh behind, so the cursor, the selection and the
    /// crosshair are drawn with the view and pointer of the picture on screen (one refresh behind too,
    /// and always on the right desktop point); a still view draws them as they are now.
    private func gpuTick(_ now: Drawn) -> Drawn {
        defer { prevTick = now }
        drainNewest()
        guard let u = upscaler, let src = latest, let screen = primary else { return now }
        if let f = inFlight {
            inFlight = nil
            if f.buffer.status != .completed && f.buffer.status != .error {
                let t0 = CACurrentMediaTime()
                f.buffer.waitUntilCompleted()
                if CACurrentMediaTime() - t0 > 0.001 { lateWaits += 1 }
                Stall.add("gpu wait", CACurrentMediaTime() - t0)
            }
            guard f.buffer.status == .completed else { upscaleFailed("a pass failed (\(f.buffer.error?.localizedDescription ?? "?"))"); return now }
            show(f.drawable)
            drawnView = (f.drawn, f.uv)
        }
        let uv = Upscaler.view(center: now.center, scale: now.scale, size: screen.frame.size)
        if uv != encodedView { publishCapView(uv, size: screen.frame.size, px: Double(src.width) / screen.frame.width) }
        if uv != encodedView || captureSeq != encodedSeq {
            guard let dr = drawable(for: src) else { return now }    // none free: this tick shows the last one
            guard let cb = u.encode(src: src, view: uv, into: dr.texture, hold: latestBuffer) else { upscaleFailed("a pass could not be encoded"); return now }
            inFlightIDs += 1
            let id = inFlightIDs, at = CACurrentMediaTime()
            inFlight = (dr, cb, now, uv, id)
            encodedView = uv; encodedSeq = captureSeq
            // The link can pause after this tick (the view stopped): show it anyway.
            netFlight = (id, at); armNet(at + 0.012)
        }
        if let d = drawnView, d.uv != uv, let prev = prevTick { return Drawn(center: d.drawn.center, scale: d.drawn.scale, pointer: prev.pointer, crosshair: prev.crosshair, shot: (shot?.active ?? false) ? prev.shot : nil) }
        return now
    }

    // The capture queue's own state for changedInView: the visible source rect (capture pixels, with the
    // filters' tap margin) while the overlay is up, nil otherwise; and the frame before.
    private let capLock = NSLock()
    nonisolated(unsafe) private var capView: CGRect?
    nonisolated(unsafe) private var capPrev: CVPixelBuffer?
    nonisolated(unsafe) private var capMovedAt = 0.0     // when capView last changed (CACurrentMediaTime)
    // A still view got about 120 frames a second that changed nothing in it, each a main-thread hop that only
    // swapped `latest`. The newest such frame is kept here, and taken by the next reader of `latest` on main
    // (drainNewest); one hop still goes every 100 ms (capHopAt: the last one).
    nonisolated(unsafe) private var capNewest: (stream: SCStream, buffer: CVPixelBuffer, surface: IOSurface)?
    nonisolated(unsafe) private var capHopAt = 0.0
    // The capture's colour space (from the surfaces' IOSurfaceColorSpace before it is taken off), for the xBR drawable.
    nonisolated(unsafe) private var capColorSpaceValue: CFTypeRef?
    nonisolated(unsafe) private var capColorSpace: CGColorSpace?

    /// Main thread: the newest captured frame the capture queue kept back (nothing new in the view) becomes `latest`,
    /// as its hop would have made it. Called by every reader of `latest`.
    private func drainNewest() {
        capLock.lock(); let n = capNewest; capNewest = nil; capLock.unlock()
        guard let n, n.stream === stream else { return }
        latestBuffer = n.buffer; latest = n.surface
        if visible && haveFrame && !gpu { captureStale = true }
    }

    /// Main thread: where the view is, for changedInView (nil: every frame counts).
    private func publishCapView(_ uv: Upscaler.View?, size: CGSize, px: Double) {
        let r = uv.map { CGRect(x: Double($0.uvMin.x) * size.width * px, y: Double($0.uvMin.y) * size.height * px,
                                width: Double($0.uvMax.x - $0.uvMin.x) * size.width * px, height: Double($0.uvMax.y - $0.uvMin.y) * size.height * px).insetBy(dx: -6, dy: -6) }
        capLock.lock(); if r != capView { capMovedAt = CACurrentMediaTime() }; capView = r; capLock.unlock()
        publishedCapView = r
    }
    /// The last view published to the capture queue (main thread's copy).
    private var publishedCapView: CGRect?

    /// Capture queue: whether this frame changed anything in the view. A frame the overlay's own commit
    /// caused (excluded from the capture, yet every commit of it brings a frame marked dirty over the
    /// whole screen) is the same picture: told apart by comparing the view's rows with the frame before
    /// (0.1-1 ms). Showing each such frame brought the next one, a loop at the refresh rate with the view
    /// still: WindowServer 41-54% CPU and the GPU 54-66%, against 3-5% and 4-9% now (scaling_truth,
    /// 2026-11-03). Changes outside the view (a menu-bar item animating at 40 Hz) cost nothing either.
    private func changedInView(_ pb: CVPixelBuffer, dirty: [CGRect]?) -> (changed: Bool, view: CGRect?) {
        capLock.lock(); let view = capView, prev = capPrev, moving = CACurrentMediaTime() - capMovedAt < 0.025; capPrev = pb; capLock.unlock()
        // While the view moves (or moved in the last 25 ms) every frame goes up anyway: one compared against a view
        // that has moved since counts as changed on main, and an unchanged one is shown by the next layout
        // (captureStale) or encoded by the next pass. So the compare's answer is unused then, and it was most of
        // the capture queue: its buffer locks and memcmp took 24 ms/s on a steady pan, 2.3 without (2026-12-24).
        // Only more frames count as changed, never fewer.
        let changed = moving || changedInView(pb, prev: prev, view: view, dirty: dirty)
        #if WIND_TEST_CHANNEL
        // Where the capture's frames come from (perf_bench, 2026-12-24): all of them, those marked dirty over
        // the whole screen (the overlay's own commits), those with a dirty rect in the view, and the changed ones.
        let w = Double(CVPixelBufferGetWidth(pb)), h = Double(CVPixelBufferGetHeight(pb))
        let fullDirty = dirty?.contains { $0.width >= w - 1 && $0.height >= h - 1 } ?? false
        let hits = view.map { v in dirty?.contains { !$0.intersection(v).isNull && !$0.intersection(v).isEmpty } ?? true } ?? true
        capLock.lock()
        capCounts[0] += 1; if fullDirty { capCounts[1] += 1 }; if hits { capCounts[2] += 1 }; if changed { capCounts[3] += 1 }
        capLock.unlock()
        #endif
        return (changed, view)
    }
    #if WIND_TEST_CHANNEL
    nonisolated(unsafe) private var capCounts = [0, 0, 0, 0, 0]
    /// Capture frames since launch: all, full-screen dirty, dirty in the view, changed in the view (every frame while it moves).
    var captureCounts: [String: Int] {
        capLock.lock(); defer { capLock.unlock() }
        return ["frames": capCounts[0], "fullDirty": capCounts[1], "hitsView": capCounts[2], "changed": capCounts[3], "kept": capCounts[4]]
    }
    #endif
    private func changedInView(_ pb: CVPixelBuffer, prev: CVPixelBuffer?, view: CGRect?, dirty: [CGRect]?) -> Bool {
        guard let r0 = view, let dirty, let prev,
              CVPixelBufferGetWidth(prev) == CVPixelBufferGetWidth(pb), CVPixelBufferGetHeight(prev) == CVPixelBufferGetHeight(pb) else { return true }
        let full = CGRect(x: 0, y: 0, width: CVPixelBufferGetWidth(pb), height: CVPixelBufferGetHeight(pb))
        let r = r0.intersection(full).integral
        let hits = dirty.map { $0.intersection(r) }.filter { !$0.isNull && !$0.isEmpty }
        if hits.isEmpty { return false }
        CVPixelBufferLockBaseAddress(pb, .readOnly); CVPixelBufferLockBaseAddress(prev, .readOnly)
        defer { CVPixelBufferUnlockBaseAddress(pb, .readOnly); CVPixelBufferUnlockBaseAddress(prev, .readOnly) }
        guard let a = CVPixelBufferGetBaseAddress(pb), let b = CVPixelBufferGetBaseAddress(prev) else { return true }
        let ra = CVPixelBufferGetBytesPerRow(pb), rb = CVPixelBufferGetBytesPerRow(prev)
        for h in hits {
            let x0 = Int(h.minX) * 4, n = Int(h.width) * 4
            for y in Int(h.minY)..<Int(h.maxY) where memcmp(a + y * ra + x0, b + y * rb + x0, n) != 0 { return true }
        }
        return false
    }

    /// A drawable of the Metal layer, sized and coloured like the capture (nil: none free right now).
    private func drawable(for src: IOSurface) -> CAMetalDrawable? {
        guard let u = upscaler else { return nil }
        if metal.device !== u.device { metal.device = u.device }
        let size = CGSize(width: src.width, height: src.height)
        if metal.drawableSize != size { metal.drawableSize = size }
        capLock.lock(); let cs = capColorSpace; capLock.unlock()
        if let cs, metalColorSpaceSet !== cs {          // the capture's own, kept as it came (captured())
            metalColorSpaceSet = cs
            if metal.colorspace != cs { metal.colorspace = cs }
        }
        return Stall.time("drawable") { metal.nextDrawable() }
    }
    private var metalColorSpaceSet: CGColorSpace?

    /// Puts a finished pass on screen (inside the caller's transaction): the Metal layer replaces the image layer.
    /// A CAMetalLayer drawable, presented with the transaction: a new IOSurface as the image layer's contents
    /// every refresh made WindowServer show only 166-177 of 216 refreshes while panning (every other one
    /// skipped), whatever the pass cost; drawables show all of them, like Nearest (2026-11-03).
    private func show(_ d: CAMetalDrawable) {
        // How long WindowServer took to put it up. A long one with the tick on time means the stall is
        // in the composite, not in Wind (0 = it was never shown).
        let asked = CACurrentMediaTime()
        d.addPresentedHandler { p in
            if p.presentedTime > 0 && p.presentedTime - asked > 0.030 {
                Log.info(String(format: "slow present: %.1f ms after the tick", (p.presentedTime - asked) * 1000))
            }
        }
        d.present()
        if metal.isHidden {
            metal.isHidden = false; image.isHidden = true
            // Its frame would hold one of the capture's 4 buffers for nothing (shown again by showCapture).
            image.contents = nil; shownBuffer = nil
        }
    }

    /// Render scaling for the tests' state: the filter wanted and in use, and Wind's passes so far.
    func scalingState() -> [String: Any] {
        let st = upscaler?.stats() ?? (passes: 0, median: 0, p95: 0)
        return ["renderScaling": scaling.rawValue, "scalingActive": activeScaling.rawValue, "upscalePasses": st.passes,
                "upscaleGpuMedianMs": st.median, "upscaleGpuP95Ms": st.p95, "upscaleLate": lateWaits, "frames": frames]
    }

    /// If the main thread stops answering while the overlay hides the real screen, quit: the overlay
    /// and the cursor hiding go with the process, and the user gets the live screen back.
    private var watchdog: DispatchSourceTimer?
    private func startWatchdog() {
        guard watchdog == nil else { return }
        let t = DispatchSource.makeTimerSource(queue: DispatchQueue(label: "wind.draw.watchdog"))
        t.schedule(deadline: .now() + 1, repeating: 0.5)
        t.setEventHandler {
            guard DrawZoom.overlayUp, CACurrentMediaTime() - DrawZoom.beat > 3 else { return }
            fputs("Wind: main thread stuck for 3 s with the draw overlay up; quitting\n", stderr)
            Health.event("hang", "main thread stuck 3 s with the overlay up; Wind quit itself")
            Health.flush()                              // the health queue never waits for main
            Log.flush()                                 // nor does the log queue
            exit(3)
        }
        t.resume()
        watchdog = t
        // The heartbeat also comes from a timer, so an idle (paused) tick does not look like a hang. In
        // common modes: a default-mode timer stops while a menu tracks, and with the pointer still in Wind's
        // own menu-bar menu the watchdog quit Wind after 3 s (2026-11-03).
        RunLoop.main.add(Timer(timeInterval: 0.5, repeats: true) { _ in DrawZoom.beat = CACurrentMediaTime() }, forMode: .common)
    }
}
