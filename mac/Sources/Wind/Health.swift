// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
import AppKit
import QuartzCore

/// Durable diagnostics for problems that are hard to make happen on purpose (the small dot beside the
/// pointer, #661; the potential bugs of the 2026-12 swarm). One line per event in
/// `~/Library/Logs/Wind/health.log`, appended across launches: wind.log starts fresh at each launch and keeps
/// five, which a few days of use and a test run or two outrun. Rolled to health.1.log at 4 MB.
/// `scripts/health_audit.py` reads it (and the wind logs) and says what happened.
///
/// Line: `2026-12-23T13:40:01.123 <kind> key=value ...`. Kinds: launch, quit, guard (Wind died), hang (Wind quit
/// itself, main thread stuck), leak (start/end: the real cursor visible while Wind draws its own), leak-flapping,
/// lockup, capture, engine-fail, display, stall, clear-stall, summary.
enum Health {
    private static let queue = DispatchQueue(label: "wind.health")
    static let limit: UInt64 = 4 << 20
    static var url: URL { Paths.logDir.appendingPathComponent("health.log") }
    private static let fmt: DateFormatter = {
        let f = DateFormatter(); f.locale = Locale(identifier: "en_US_POSIX")
        f.dateFormat = "yyyy-MM-dd'T'HH:mm:ss.SSS"; return f
    }()
    nonisolated(unsafe) private static var handle: FileHandle?

    /// Append one event (any thread). Also in wind.log, so a session's log shows it in place.
    static func event(_ kind: String, _ detail: String = "") {
        let line = "\(fmt.string(from: Date())) \(kind)\(detail.isEmpty ? "" : " " + detail)\n"
        Log.info("health: \(kind) \(detail)")
        queue.async { append(line) }
    }

    /// Writes waiting on the queue are done (quit, the guard, tests).
    static func flush() { queue.sync {} }

    private static func append(_ line: String) {
        let fm = FileManager.default
        if handle == nil {
            // O_APPEND: the crash guard and a later Wind write the same file; each write lands at its end.
            let fd = open(url.path, O_WRONLY | O_CREAT | O_APPEND, 0o644)
            handle = fd >= 0 ? FileHandle(fileDescriptor: fd, closeOnDealloc: true) : nil
        }
        guard let h = handle else { return }
        // The throwing write: the old one raised an exception Swift cannot catch (a full disk would quit Wind).
        do { try h.write(contentsOf: Data(line.utf8)) } catch { try? h.close(); handle = nil; return }
        if (try? h.seekToEnd()) ?? 0 > limit {
            try? h.close(); handle = nil
            let old = Paths.logDir.appendingPathComponent("health.1.log")
            try? fm.removeItem(at: old)
            try? fm.moveItem(at: url, to: old)
        }
    }

    /// The crash guard (its own process, after Wind is gone): straight to the file, no wind.log (opening it
    /// there would rotate Wind's logs). After a `quit` line this is a normal quit; without one, Wind crashed or
    /// was killed.
    /// `macZoom`: macOS's zoom was still on (Transform); Render and Backdrop never use it.
    static func guardSaw(parent: pid_t, macZoom: Bool) {
        append("\(fmt.string(from: Date())) guard wind-gone pid=\(parent) macZoom=\(macZoom ? 1 : 0)\n")
        try? handle?.close()
    }

    // MARK: The real cursor while Wind draws its own

    /// Set by the main thread: what Wind is doing now, for the sampler's events.
    struct Context: Equatable { var engine = "", cursor = "", level = 1.0, handover = true }
    nonisolated(unsafe) private static var ctx = Context()
    static var context: Context { lock.lock(); defer { lock.unlock() }; return ctx }
    /// Main thread, every tick: cheap unless something changed.
    static func setContext(_ c: Context) { lock.lock(); if c != ctx { ctx = c }; lock.unlock() }

    private static let lock = NSLock()
    nonisolated(unsafe) private static var samples = 0, leakSamples = 0, blips = 0, nilSamples = 0, leaks = 0
    nonisolated(unsafe) private static var flapWindow = 0.0, flapStarts = 0, flapQuiet = 0   // leak starts per minute
    static let flapLimit = 10
    nonisolated(unsafe) private static var leakSince: Double?
    nonisolated(unsafe) private static var pending = 0          // consecutive samples that saw it
    nonisolated(unsafe) private static var lastSummary = 0.0
    nonisolated(unsafe) private static var countsAtSummary: [Int] = []
    static let sampleUs: UInt32 = 100_000                       // 10 a second, only while Wind draws its cursor
    static let confirmSamples = 3                               // 0.2 s visible: not a one-frame glimpse

    /// Leak events so far (state.json, tests).
    static var leakCount: Int { lock.lock(); defer { lock.unlock() }; return leaks }
    static var leaking: Bool { lock.lock(); defer { lock.unlock() }; return leakSince != nil }
    /// Leak events since launch (the summary's count is reset every hour).
    nonisolated(unsafe) private static var leaksTotal = 0
    static var leaksSinceLaunch: Int { lock.lock(); defer { lock.unlock() }; return leaksTotal }

    /// Start the sampler (once, at launch). A thread: each look at the cursor image is a WindowServer
    /// round trip, never for the tick.
    static func start() {
        lastSummary = CACurrentMediaTime()
        let t = Thread { sampler() }
        t.name = "wind.health"; t.qualityOfService = .utility
        t.start()
    }

    /// Wind draws the pointer itself and the real one should not be seen: Render or Backdrop's transparent
    /// cursor (ClearCursor), or Wind's cursor on macOS's zoom (hidden). Both set `forceHidden`; a lock
    /// screen with Handover off (lockUp) and a handover give the real cursor back and clear it. Not while the
    /// real cursor is shown on purpose: screenshot or colour-sampler mode (PointerTakeover) and a stalled main
    /// thread (ClearCursor shows the app's cursor; logged as clear-stall).
    private static var expectHidden: Bool {
        SkyLight.forceHidden && !PointerTakeover.activeNow && !ClearCursor.shared.isStalled
    }

    private static func sampler() {
        while true {
            usleep(sampleUs)
            let now = CACurrentMediaTime()
            if now - lastSummary > 3600 { summary(now) }
            guard expectHidden else { endLeak(now, why: "Wind stopped drawing its cursor"); continue }
            // Shown by the hide count (one shared byte, or WindowServer when that page was not found), then the
            // image: Wind's transparent one is fine.
            let shown = SkyLight.realCursorVisible
            var visible = false, size = "", isNil = false
            if shown {
                if let c = NSCursor.currentSystem {
                    visible = !ClearCursor.isClearShape(c)
                    if visible { size = "\(Int(c.image.size.width))x\(Int(c.image.size.height)) hot \(Int(c.hotSpot.x)),\(Int(c.hotSpot.y))" }
                } else { isNil = true }
            }
            // Checked again: Wind may have stopped drawing its cursor during the read (a zoom-out).
            guard expectHidden else { endLeak(now, why: "Wind stopped drawing its cursor"); continue }
            lock.lock()
            samples += 1
            // Unreadable: counted, and neither a sighting nor proof of a hidden cursor (a leak goes on).
            if isNil { nilSamples += 1; lock.unlock(); continue }
            if visible { leakSamples += 1; pending += 1 } else { if pending > 0 && pending < confirmSamples { blips += 1 }; pending = 0 }
            let confirm = visible && pending == confirmSamples
            lock.unlock()
            if confirm { beginLeak(now - Double(confirmSamples - 1) * Double(sampleUs) / 1e6, size: size) }
            else if !visible { endLeak(now, why: "hidden again") }
        }
    }

    private static func beginLeak(_ since: Double, size: String) {
        lock.lock()
        leakSince = since; leaks += 1; leaksTotal += 1
        // A leak that comes and goes would fill the file in an hour and push days of history out: past
        // flapLimit starts a minute only counted, and said once when it calms down.
        if since - flapWindow > 60 {
            let n = flapQuiet
            flapWindow = since; flapStarts = 0; flapQuiet = 0
            if n > 0 { lock.unlock(); event("leak-flapping", "more=\(n) in the last minute (only counted)"); lock.lock() }
        }
        flapStarts += 1
        let quiet = flapStarts > flapLimit
        if quiet { flapQuiet += 1 }
        lock.unlock()
        if quiet { return }
        let ctx = context
        let front = NSWorkspace.shared.frontmostApplication?.bundleIdentifier ?? "?"
        let p = CGEvent(source: nil)?.location ?? .zero
        event("leak", "start engine=\(ctx.engine) cursor=\(ctx.cursor) handover=\(ctx.handover ? 1 : 0) level=\(String(format: "%.2f", ctx.level)) image=\(size.replacingOccurrences(of: " ", with: "_")) front=\(front) pointer=\(Int(p.x)),\(Int(p.y)) \(ClearCursor.shared.diagnostics) \(DrawZoom.shared.diagnostics) windows=\(windowsNear(p))")
    }

    private static func endLeak(_ now: Double, why: String) {
        lock.lock()
        pending = 0
        guard let s = leakSince else { lock.unlock(); return }
        leakSince = nil
        lock.unlock()
        lock.lock(); let quiet = flapStarts > flapLimit; lock.unlock()
        if quiet { return }
        event("leak", String(format: "end after %.1f s (%@) %@", now - s, why.replacingOccurrences(of: " ", with: "_"), ClearCursor.shared.diagnostics))
    }

    /// Small windows of other apps around the pointer: if the dot is not the real cursor, maybe one of them.
    private static func windowsNear(_ p: CGPoint) -> String {
        guard let list = CGWindowListCopyWindowInfo([.optionOnScreenOnly], kCGNullWindowID) as? [[String: Any]] else { return "?" }
        let me = getpid()
        var out: [String] = []
        for w in list {
            guard let pid = w[kCGWindowOwnerPID as String] as? Int32, pid != me,
                  let b = w[kCGWindowBounds as String] as? [String: CGFloat],
                  let x = b["X"], let y = b["Y"], let ww = b["Width"], let hh = b["Height"],
                  ww <= 64, hh <= 64, abs(x + ww / 2 - p.x) < 80, abs(y + hh / 2 - p.y) < 80 else { continue }
            let owner = (w[kCGWindowOwnerName as String] as? String ?? "?").replacingOccurrences(of: " ", with: "_")
            out.append("\(owner):\(Int(ww))x\(Int(hh))@layer\(w[kCGWindowLayer as String] as? Int ?? 0)")
        }
        return out.isEmpty ? "none" : out.joined(separator: ",")
    }

    /// Once an hour and at quit: the sampler's counts and the cursor poll's since the last summary.
    static func summary(_ now: Double = CACurrentMediaTime()) {
        lock.lock()
        let s = (samples, leakSamples, blips, nilSamples, leaks)
        samples = 0; leakSamples = 0; blips = 0; nilSamples = 0; leaks = 0
        lastSummary = now
        lock.unlock()
        let c = ClearCursor.shared.counts
        lock.lock()
        let d = countsAtSummary.count == c.count ? zip(c, countsAtSummary).map { $0 - $1 } : c
        countsAtSummary = c
        lock.unlock()
        event("summary", "zoomedOwnCursorSamples=\(s.0) leakSamples=\(s.1) blips=\(s.2) nilSamples=\(s.3) leaks=\(s.4) appSets=\(d[0]) clearSets=\(d[1]) ownSets=\(d[2]) nilReads=\(d[3]) refusedSets=\(d.count > 4 ? d[4] : 0) nilReadBacks=\(d.count > 5 ? d[5] : 0) slowTicks=\(Stall.slowTotal) worstGapMs=\(Int(Stall.worstTotal * 1000))")
        Stall.resetTotals()
    }
}
