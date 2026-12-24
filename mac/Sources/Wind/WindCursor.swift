// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
import AppKit

// Wind's own cursor for macOS's zoom (config cursor = "wind"). The zoom shows whole desktop
// points, so the real cursor sits up to one point (the level in pixels) off where a fractional
// view would put it, and that offset changes as the pointer's fraction does: the cursor wobbles
// around the view centre while panning and zooming. Wind hides the real cursor and draws the current
// one where it would be on a fractional view: steady on screen while the view follows it. Clicks
// still land at the real pointer, under one desktop point away.
// It is an image layer in a click-through window that covers the screen and never moves; the zoom
// magnifies it like any window, so it looks as big as the real one. Before every view write the
// layer is moved to match the write and the move is committed and taken by WindowServer first, so
// the cursor and the zoom change reach the same frame (measured on the zoomed screen with
// scripts/cursor_truth.py, see docs/architecture.md).

final class WindCursor {
    private var panel: NSPanel?
    private let image = CALayer()
    private var lastCheck = 0.0
    private var lastSeed: UInt32 = 0
    private(set) var shapeChanges = 0           // test state: the drawn shape changed this many times
    private var key: Data?
    private var shapeGen = -2                       // ClearCursor's shape counter last read
    private var hotSpot = CGPoint.zero
    private var size = CGSize(width: 1, height: 1)
    private var pendingShape: CGImage??
    private(set) var active = false
    /// Where the cursor is drawn now (desktop point, top-left origin), nil while hidden.
    private(set) var drawnAt: CGPoint?
    #if WIND_TEST_CHANNEL
    /// Test builds: a magenta block instead of the cursor image, for the zoomed-screen capture.
    static let probe = ProcessInfo.processInfo.environment["WIND_CURSOR_PROBE"] != nil
    /// Test builds: the old small window moved to the cursor (for comparison on the capture).
    static let moveWindow = ProcessInfo.processInfo.environment["WIND_CURSOR_MOVEWINDOW"] != nil
    #else
    static let probe = false
    static let moveWindow = false
    #endif
    /// Wait for WindowServer to take each commit before the zoom write.
    nonisolated(unsafe) static var syncCommit = false
    /// Move the cursor before every view write of a frame (carries and level writes come before the
    /// frame's last write), not only once per frame.
    nonisolated(unsafe) static var preCommit = true

    /// Show the cursor at a desktop point (global, top-left origin, fractional); nil hides it.
    /// `on` keeps the real cursor hidden (Wind's cursor is in use, even while it is not drawn).
    func show(at p: CGPoint?, on: Bool) {
        if on != active {
            active = on
            // Back on (after a screenshot mode, say): hide the real cursor and read the shape at once,
            // not at the next 0.1 s check (the crosshair stayed until the pointer moved, 2026-11-01).
            if on { SkyLight.forceHidden = true; SkyLight.hideRealCursor(clear: false); lastCheck = 0; key = nil }
            // Off while render already draws the cursor (back from a handover): the real cursor is
            // render's now; giving it back here left it showing next to the drawn one (owner 2026-11-02).
            else if !DrawZoom.shared.drawsCursor { SkyLight.forceHidden = false; SkyLight.restoreWanted() }
        }
        // An already hidden panel is left alone: an orderOut is a WindowServer call (about 0.1 ms) on every tick.
        guard on, let p else { if panel?.isVisible == true { panel?.orderOut(nil) }; drawnAt = nil; return }
        let panel = self.panel ?? make()
        let now = CACurrentMediaTime()
        // macOS can show the real cursor again (entering the Dock, an app switch): checked every frame
        // (one shared-memory byte), not every 0.1 s, so it never shows for more than a frame.
        SkyLight.hideRealCursor(clear: false)
        // The shape (arrow, I-beam, ...) changes rarely; an app's new cursor is drawn at once. Read only when some
        // process set a cursor (the seed, one shared byte) or once a second: the read every 0.1 s was 2.5 ms median
        // and 12 ms p99 of the tick on macOS's zoom (2026-12-23 swarm, s-tick-2).
        let seed = SkyLight.cursorSeed
        if !shapeInFlight && (now - lastCheck > 1 || (seed != lastSeed && now - lastCheck > 0.1) || ClearCursor.shared.generation != shapeGen) {
            lastCheck = now; lastSeed = seed
            if WindCursor.probe {
                if key == nil {
                    key = Data([1]); size = CGSize(width: 12, height: 12); hotSpot = CGPoint(x: 6, y: 6)
                    image.contents = nil; image.backgroundColor = CGColor(srgbRed: 1, green: 0, blue: 1, alpha: 1)
                }
            } else if ClearCursor.shared.generation != -1 {
                // ClearCursor keeps the app's cursor: a cached object, read here at once.
                if let r = queueCPU("wind.cursorshape") { WindCursor.readShape(ClearCursor.shared.shape()) } { apply(r) }
            } else {
                // macOS's zoom: the read is a WindowServer copy of every cursor image (SLSCopyRegisteredCursorImages,
                // 7 ms a read while panning, more than half the tick, 2026-12-23), so it goes off the main thread
                // and the result lands a frame later, with a wake (the tick sleeps while the view is still).
                shapeInFlight = true; shapeGen = ClearCursor.shared.generation
                WindCursor.shapeQueue.async { [weak self] in
                    let r = WindCursor.readShape(ClearCursor.shared.shape())
                    DispatchQueue.main.async {
                        guard let self else { return }
                        self.shapeInFlight = false
                        if let r, r.key != self.key { self.apply(r); self.onShape?() }
                    }
                }
            }
        }
        if pendingShape == nil, let d = drawnAt, panel.isVisible, abs(d.x - p.x) < 1e-9, abs(d.y - p.y) < 1e-9 { return }
        place(p, panel: panel)
        if !panel.isVisible { panel.orderFrontRegardless() }
        commit()
    }

    private struct Shape { let key: Data?; let size: CGSize; let hotSpot: CGPoint; let cg: CGImage?; let gen: Int }
    private static let shapeQueue = DispatchQueue(label: "wind.cursorshape", qos: .userInteractive)
    private var shapeInFlight = false
    /// Main thread: a new shape was read off the main thread (Magnifier wakes the tick to draw it).
    var onShape: (() -> Void)?

    /// The cursor to draw (the app's: ClearCursor keeps it while the real one is transparent), as drawable data.
    /// Any thread: NSCursor and the image calls are thread-safe for reading (ClearCursor's poll thread reads it too).
    private static func readShape(_ s: (NSCursor?, Int)) -> Shape? {
        guard let cur = s.0 else { return nil }
        let img = cur.image
        let k = img.cursorKey                       // same size and hotspot can be another cursor
        var r = CGRect(origin: .zero, size: img.size)
        var cg = img.cgImage(forProposedRect: &r, context: nil, hints: nil)
        #if WIND_TEST_CHANNEL
        // WIND_CURSOR_SHAPE_PROBE: the shape as a magenta silhouette, for scripts/cursor_shape_truth.py.
        if ProcessInfo.processInfo.environment["WIND_CURSOR_SHAPE_PROBE"] != nil, let src = cg,
           let ctx = CGContext(data: nil, width: src.width, height: src.height, bitsPerComponent: 8, bytesPerRow: 0,
                               space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) {
            let rect = CGRect(x: 0, y: 0, width: src.width, height: src.height)
            ctx.clip(to: rect, mask: src)
            ctx.setFillColor(CGColor(red: 1, green: 0, blue: 1, alpha: 1)); ctx.fill(rect)
            cg = ctx.makeImage()
        }
        #endif
        return Shape(key: k, size: img.size, hotSpot: cur.hotSpot, cg: cg, gen: s.1)
    }

    private func apply(_ r: Shape) {
        shapeGen = r.gen
        guard r.key != key else { return }
        key = r.key; size = r.size; hotSpot = r.hotSpot; shapeChanges += 1
        pendingShape = .some(r.cg)
    }

    /// Move the drawn cursor only (it must be showing) and commit at once: called just before a
    /// view write, so both reach the screen in the same frame.
    func move(to p: CGPoint) {
        guard WindCursor.preCommit, active, let panel, panel.isVisible, let d = drawnAt, !WindCursor.moveWindow else { return }
        if abs(d.x - p.x) < 1e-9 && abs(d.y - p.y) < 1e-9 { return }
        place(p, panel: panel)
        commit()
    }

    private func commit() {
        CATransaction.flush()                           // send the move now, before the zoom write
        // ...and wait until WindowServer has taken it. Without this the zoom write (a plain message,
        // applied at once) sometimes reached the screen a frame before the layer move.
        if WindCursor.syncCommit { _ = (CATransaction.self as AnyObject).perform(NSSelectorFromString("synchronize")) }
    }

    private func place(_ p: CGPoint, panel: NSPanel) {
        drawnAt = p
        let primaryH = NSScreen.screens.first?.frame.height ?? 0
        CATransaction.begin(); CATransaction.setDisableActions(true)
        // A new shape goes up in the same no-animation commit as its size and place: set on its own,
        // Core Animation animated it and the cursor showed big at every shape change (owner
        // 2026-11-01, render's bug of 2026-10-31; scripts/cursor_shape_truth.py --engine zoom).
        if let c = pendingShape { image.contents = c; pendingShape = nil }
        if WindCursor.moveWindow {
            // The old way: a small window moved to the cursor, the image carrying the fraction.
            // Measured on the zoomed screen: the window move reached the screen 1-2 frames after the
            // zoom write, so the cursor jumped whole points times the level while panning.
            let ox = floor(p.x - hotSpot.x) - 1, oy = floor(p.y - hotSpot.y) - 1   // top-left, desktop
            let w = ceil(size.width) + 3, h = ceil(size.height) + 3
            panel.setFrame(NSRect(x: ox, y: primaryH - oy - h, width: w, height: h), display: false)
            let ix = p.x - hotSpot.x - ox, iy = p.y - hotSpot.y - oy                // inside, top-left
            image.frame = CGRect(x: ix, y: h - iy - size.height, width: size.width, height: size.height)
        } else {
            // The window covers the screen and never moves; only the image layer moves.
            let f = screenFrame(for: p, primaryH: primaryH)
            if panel.frame != f { panel.setFrame(f, display: false) }
            let top = primaryH - f.maxY, left = f.minX                          // panel's top-left, desktop
            let ix = p.x - hotSpot.x - left, iy = p.y - hotSpot.y - top
            image.frame = CGRect(x: ix, y: f.height - iy - size.height, width: size.width, height: size.height)
        }
        CATransaction.commit()
    }

    /// The frame (AppKit coordinates) of the screen holding a desktop point (top-left origin).
    private func screenFrame(for p: CGPoint, primaryH: CGFloat) -> NSRect {
        let q = NSPoint(x: p.x, y: primaryH - p.y)
        let s = NSScreen.screens.first { NSMouseInRect(q, $0.frame, false) } ?? NSScreen.screens.first
        return s?.frame ?? NSRect(x: 0, y: 0, width: 1, height: 1)
    }

    /// A window of another process stacked above the cursor panel (a system prompt: UserNotificationCenter
    /// alerts and permission prompts sit on a space above every app window, SecurityAgent above any level):
    /// Wind's cursor would be drawn under it. Its window number and owner, or nil (also while the panel is not shown).
    /// The panel's window number while it is shown (main thread), for `windowAbove`.
    var shownWindow: Int? { panel.flatMap { $0.isVisible ? $0.windowNumber : nil } }

    /// Any thread. Only the windows above the panel are read (none, nearly always): the whole window
    /// list 4 times a second, even off the main thread, went with cursor_truth "fast" jumps over 3% at 4x
    /// and 7.3x in 2 of 3 runs (main: 0 of 2, 2026-11-02).
    static func windowAbove(_ mine: Int) -> (id: Int, owner: String)? {
        guard let list = CGWindowListCopyWindowInfo(.optionOnScreenAboveWindow, CGWindowID(mine)) as? [[String: Any]],
              !list.isEmpty else { return nil }
        // Ordered out meanwhile: "above" a window not on screen would be every window.
        let own = CGWindowListCopyWindowInfo(.optionIncludingWindow, CGWindowID(mine)) as? [[String: Any]]
        guard own?.first?[kCGWindowIsOnscreen as String] as? Bool == true else { return nil }
        let me = ProcessInfo.processInfo.processIdentifier
        for w in list {                                 // front to back
            if (w[kCGWindowOwnerPID as String] as? Int32) == me { continue }
            let owner = w[kCGWindowOwnerName as String] as? String ?? ""
            let alpha = w[kCGWindowAlpha as String] as? Double ?? 1
            let b = w[kCGWindowBounds as String] as? [String: Double] ?? [:]
            // Prompts are big; WindowServer's own windows (cursor, the recording indicator) are not prompts.
            if alpha < 0.05 || (b["Width"] ?? 0) <= 60 || (b["Height"] ?? 0) <= 40 || owner == "Window Server" { continue }
            if DrawZoom.isMenuBarHost(owner: owner, bounds: b) { continue }
            return (w[kCGWindowNumber as String] as? Int ?? 0, owner)
        }
        return nil
    }

    /// The cursor image as WindowServer has it (tests): top-left origin desktop bounds of the image,
    /// from the window's server bounds plus the layer's place in it; nil when not on screen.
    var serverBounds: CGRect? {
        guard let panel, panel.isVisible,
              let info = CGWindowListCopyWindowInfo(.optionIncludingWindow, CGWindowID(panel.windowNumber)) as? [[String: Any]],
              let d = info.first?[kCGWindowBounds as String] as? NSDictionary,
              let b = CGRect(dictionaryRepresentation: d) else { return nil }
        let f = image.frame
        return CGRect(x: b.minX + f.minX, y: b.minY + (b.height - f.maxY), width: f.width, height: f.height)
    }

    private func make() -> NSPanel {
        let p = NSPanel(contentRect: .zero, styleMask: [.borderless, .nonactivatingPanel], backing: .buffered, defer: false)
        p.isOpaque = false
        p.backgroundColor = .clear
        p.hasShadow = false
        p.animationBehavior = .none                  // shown and hidden at once, no fade
        p.ignoresMouseEvents = true
        p.level = NSWindow.Level(rawValue: NSWindow.Level.screenSaver.rawValue + 1)   // above the crosshair
        p.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .stationary, .ignoresCycle]
        // Wind is a regular, hideable app while Settings is open (Hide Others, the owner's Win+D script):
        // hiding it must take only the Settings window. An overlay hidden with the app was ordered back
        // in a tick later, which unhid the whole app and brought Settings back (owner 2026-11-11).
        p.canHide = false
        let v = NSView()
        v.wantsLayer = true
        image.contentsGravity = .resize
        image.minificationFilter = .linear
        image.magnificationFilter = .linear
        v.layer?.addSublayer(image)
        p.contentView = v
        SkyLight.ignoreForWindowPicker(windowNumber: p.windowNumber)   // screenshot window mode picked it
        panel = p
        return p
    }
}
