// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
import Foundation
import QuartzCore
import AppKit

enum Paths {
    static let support: URL = {
        let u = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Library/Application Support/Wind")
        try? FileManager.default.createDirectory(at: u, withIntermediateDirectories: true)
        return u
    }()
    static let config = support.appendingPathComponent("config.json")
    /// Test and diagnostics channel: write a command line here, Wind runs it and writes state.json.
    static let command = support.appendingPathComponent("command")
    static let state = support.appendingPathComponent("state.json")
    static let logDir: URL = {
        // Test builds log apart: their runs rotated the owner's own session log away before it could be
        // read (twice on 2026-10-31).
        #if WIND_TEST_CHANNEL
        let u = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Library/Logs/Wind/test")
        #else
        let u = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Library/Logs/Wind")
        #endif
        try? FileManager.default.createDirectory(at: u, withIntermediateDirectories: true)
        return u
    }()
    static let log = logDir.appendingPathComponent("wind.log")
}

/// CPU time of work on Wind's own queues. Test builds add it up per label (state.json `queueCpuMs`,
/// scripts/perf_bench.py): their worker threads have no name, so a per-thread split cannot tell them
/// apart (2026-12-24). The installed app just runs the body.
@inline(__always) func queueCPU<T>(_ label: String, _ body: () throws -> T) rethrows -> T {
    #if WIND_TEST_CHANNEL
    let t0 = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)
    defer { QueueCPU.add(label, clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) - t0) }
    #endif
    return try body()
}
#if WIND_TEST_CHANNEL
enum QueueCPU {
    private static let lock = NSLock()
    nonisolated(unsafe) private static var ns: [String: UInt64] = [:]
    static func add(_ label: String, _ d: UInt64) { lock.lock(); ns[label, default: 0] += d; lock.unlock() }
    static var ms: [String: Double] { lock.lock(); defer { lock.unlock() }; return ns.mapValues { Double($0) / 1e6 } }
}
#endif

enum Log {
    static var level = 1
    private static let queue = DispatchQueue(label: "wind.log")
    private static var handle: FileHandle? = {
        let p = Paths.log.path
        // Keep the last five logs (wind.1.log is the previous launch): test runs relaunch Wind
        // several times, and one previous log lost a user's session before it could be read.
        let fm = FileManager.default
        func numbered(_ i: Int) -> URL { Paths.logDir.appendingPathComponent("wind.\(i).log") }
        try? fm.removeItem(at: numbered(5))
        for i in stride(from: 4, through: 1, by: -1) { try? fm.moveItem(at: numbered(i), to: numbered(i + 1)) }
        if fm.fileExists(atPath: p) { try? fm.moveItem(at: Paths.log, to: numbered(1)) }
        try? fm.removeItem(at: Paths.logDir.appendingPathComponent("wind.prev.log"))
        FileManager.default.createFile(atPath: p, contents: nil)
        return FileHandle(forWritingAtPath: p)
    }()
    // Lines wait in memory and go out in one write: 250 ms after the first one, at 32 KB, at once for an
    // error, and at quit (test builds also before each command's state). The caller only appends under a
    // lock (the stamp's seconds are cached). At logLevel 2 (the owner's) a zoomed tick logs several lines: a
    // DateFormatter on the caller plus a queue hop and a write per line cost 4.6-7.4 ms/s on this queue on a
    // Transform pan and 2-4 ms/s more on main. Now 0.5 ms/s, the pan 38.7 -> 25.4 ms/s in all (125 Hz,
    // 2026-12-24). A 100 ms flush cost 20 wakeups a second more than the old per-line writes; 250 ms 6.
    private static let lock = NSLock()
    nonisolated(unsafe) private static var pending = Data()           // under lock
    nonisolated(unsafe) private static var flushQueued = false        // under lock
    nonisolated(unsafe) private static var stampSecond = Int.min      // under lock
    nonisolated(unsafe) private static var stampPrefix = ""           // under lock
    private static let flushBytes = 32 << 10

    static func info(_ s: @autoclosure () -> String) { if level >= 1 { write(s()) } }
    static func verbose(_ s: @autoclosure () -> String) { if level >= 2 { write(s()) } }
    static func error(_ s: String) { write("ERROR " + s, now: true) }

    /// Lines still waiting are written (quit, Wind quitting itself, tests). Not from the log queue.
    static func flush() { queue.sync { writePending() } }

    private static func write(_ s: String, now: Bool = false) {
        let t = Date().timeIntervalSince1970
        lock.lock()
        pending.append(contentsOf: stamp(t).utf8)
        pending.append(contentsOf: s.utf8)
        pending.append(0x0A)
        let soon = now || pending.count >= flushBytes
        let later = !soon && !flushQueued
        if later { flushQueued = true }
        lock.unlock()
        if soon { queue.async { queueCPU("wind.log") { writePending() } } }
        else if later { queue.asyncAfter(deadline: .now() + 0.25) { queueCPU("wind.log") { writePending() } } }
    }

    /// "HH:mm:ss.SSS " in local time, as the DateFormatter wrote it (milliseconds cut, not rounded). Under lock.
    private static func stamp(_ t: Double) -> String {
        let sec = Int(t.rounded(.down))
        if sec != stampSecond {
            var tt = time_t(sec), tm = tm()
            localtime_r(&tt, &tm)
            stampSecond = sec
            stampPrefix = String(format: "%02d:%02d:%02d.", tm.tm_hour, tm.tm_min, tm.tm_sec)
        }
        let ms = min(999, Int((t - Double(sec)) * 1000))
        return stampPrefix + (ms < 10 ? "00" : ms < 100 ? "0" : "") + String(ms) + " "
    }

    /// Log queue only (so writes keep their order).
    private static func writePending() {
        lock.lock()
        let d = pending
        pending = Data()
        flushQueued = false
        lock.unlock()
        guard !d.isEmpty else { return }
        try? handle?.write(contentsOf: d)
    }
}

/// Where a late tick's time went (owner 2026-11-04: the view hitches as an app opens or a prompt appears).
/// The main thread runs the tick, the event tap and everything else, so a stall of any of them stops the
/// view. Each suspect is timed here; a slow tick logs at logLevel 1 what ran since the tick before, with
/// the main thread's CPU time, which tells work (CPU close to the gap) from waiting (a reply from another
/// process, WindowServer or the GPU). Writes only on a slow tick. Main thread only.
enum Stall {
    nonisolated(unsafe) private static var stages: [(String, Double)] = []
    nonisolated(unsafe) private static var lastAt = 0.0
    nonisolated(unsafe) private static var lastCpu = 0.0
    nonisolated(unsafe) private(set) static var worstGap = 0.0
    nonisolated(unsafe) private(set) static var slowTicks = 0
    /// Since the last health summary (read off the main thread there: counts, not exact).
    nonisolated(unsafe) private(set) static var slowTotal = 0, worstTotal = 0.0
    static func resetTotals() { slowTotal = 0; worstTotal = 0 }
    static let gapLimit = 0.020, stepLimit = 0.010

    private static var cpuNow: Double { Double(clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)) / 1e9 }

    static func add(_ what: String, _ seconds: Double) {
        if seconds > 0.0005 { stages.append((what, seconds)) }
    }

    @inline(__always) static func time<T>(_ what: String, _ body: () -> T) -> T {
        let t0 = CACurrentMediaTime()
        defer { add(what, CACurrentMediaTime() - t0) }
        return body()
    }

    /// The link woke from a pause: the gap to the next tick is not a stall.
    static func linkWoke() { lastAt = 0 }

    /// Start of a tick: the gap since the last tick ended. Returns the time to give to `end`.
    static func begin() -> Double { CACurrentMediaTime() }

    static func end(_ started: Double) {
        let now = CACurrentMediaTime(), cpu = cpuNow
        let gap = lastAt == 0 ? 0 : started - lastAt
        let step = now - started
        if gap > gapLimit || step > stepLimit {
            slowTicks += 1
            worstGap = max(worstGap, gap)
            slowTotal += 1; worstTotal = max(worstTotal, gap, step)
            let list = stages.map { String(format: "%@ %.1f", $0.0, $0.1 * 1000) }.joined(separator: ", ")
            let front = NSWorkspace.shared.frontmostApplication?.bundleIdentifier ?? "?"
            Log.info(String(format: "slow tick: gap %.1f ms, step %.1f ms, main CPU %.1f ms, front %@; %@", gap * 1000, step * 1000, (cpu - lastCpu) * 1000, front, list))
            // A stall the owner sees as a frozen view (a quarter second or more) goes in the health log too.
            // Not over 5 s: a display asleep stops the link without pausing it, and the first tick after wake
            // measured the whole sleep.
            if max(gap, step) >= 0.25 && gap < 5 { Health.event("stall", String(format: "gapMs=%.0f stepMs=%.0f cpuMs=%.0f front=%@ stages=%@", gap * 1000, step * 1000, (cpu - lastCpu) * 1000, front, list.replacingOccurrences(of: " ", with: "_"))) }
        }
        stages.removeAll(keepingCapacity: true)
        lastAt = now; lastCpu = cpu
    }

    /// For the session's last log line; clears.
    static func report() -> String {
        defer { worstGap = 0; slowTicks = 0 }
        return String(format: "%d slow ticks, worst gap %.0f ms", slowTicks, worstGap * 1000)
    }
}

/// While Wind is alive this process does nothing; when Wind dies (crash, kill -9) it puts the
/// zoom back to 1x, the mice's speed and the display colours back, so a crash never leaves the screen zoomed.
enum Watchdog {
    /// The running guard's pid (0 when it did not start): the update's relaunch helper waits for it too,
    /// so the old guard never puts saved mouse speeds back under the new Wind.
    nonisolated(unsafe) static var pid: Int32 = 0

    static func spawn() {
        let p = Process()
        // A copy named WindGuard (scripts/build.sh): `pkill -x Wind` or killall must not take the
        // guard down with Wind, since recovering from exactly that is its job.
        let guardURL = Bundle.main.bundleURL.appendingPathComponent("Contents/MacOS/WindGuard")
        p.executableURL = FileManager.default.isExecutableFile(atPath: guardURL.path)
            ? guardURL : URL(fileURLWithPath: CommandLine.arguments[0])
        p.arguments = ["--watchdog", String(getpid())]
        do { try p.run(); pid = p.processIdentifier } catch { Log.error("watchdog spawn failed: \(error)") }
    }

    static func run(parent: pid_t) -> Never {
        signal(SIGTERM, SIG_IGN)
        while kill(parent, 0) == 0 { usleep(200_000) }
        let macZoom = SkyLight.isZoomed
        if macZoom { SkyLight.reset() }
        HIDGain.restoreSaved()
        CGDisplayRestoreColorSyncSettings()
        Health.guardSaw(parent: parent, macZoom: macZoom)   // after the recovery: a log line never stands in its way
        exit(0)
    }
}
