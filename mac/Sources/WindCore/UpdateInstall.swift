// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
import Foundation

// The in-app install's decisions (the I/O is Sources/Wind/Updater.swift): the install's states and the
// page's progress, whether a downloaded Wind.app may replace the running one (signature, team, version),
// whether the running copy can replace itself, and the relaunch helper. Pure, checked by wind-checks.

public enum UpdateInstall {
    // MARK: progress and states

    /// The page's three steps: 0 downloading, 1 checking the download, 2 installing. `p` over all three
    /// runs 0..0.55 downloading (the panel reads the MB from it), 0.55..0.75 checking, 0.75..1 installing.
    public static func progress(step: Int, fraction: Double) -> Double {
        let f = min(max(fraction.isFinite ? fraction : 0, 0), 1)
        switch step {
        case 0: return 0.55 * f
        case 1: return 0.55 + 0.20 * f
        default: return 0.75 + 0.25 * f
        }
    }

    public enum Phase: Equatable {
        case idle, downloading, verifying, installing, installed
        case failed(String)
    }

    /// One install at a time. Cancel works while downloading or checking; once installing starts (the
    /// swap) it runs to the end. Every change returns the page message to send, nil when nothing changes.
    public struct Machine {
        public private(set) var phase: Phase = .idle
        public private(set) var p: Double = 0
        public init() {}

        public var busy: Bool { [.downloading, .verifying, .installing].contains(phase) }
        public var step: Int { phase == .verifying ? 1 : phase == .installing || phase == .installed ? 2 : 0 }

        /// Install pressed: only from idle or after a failure.
        public mutating func start() -> [String: Any]? {
            if busy || phase == .installed { return nil }
            phase = .downloading; p = 0
            return progressMessage
        }
        /// Download progress (0..1 of the zip). Only moves forward.
        public mutating func downloaded(_ fraction: Double) -> [String: Any]? {
            guard phase == .downloading else { return nil }
            let np = UpdateInstall.progress(step: 0, fraction: fraction)
            guard np > p + 0.004 || (fraction >= 1 && np > p) else { return nil }   // about 1 % steps
            p = np
            return progressMessage
        }
        public mutating func verifying() -> [String: Any]? {
            guard phase == .downloading else { return nil }
            phase = .verifying; p = UpdateInstall.progress(step: 1, fraction: 0)
            return progressMessage
        }
        public mutating func installing() -> [String: Any]? {
            guard phase == .verifying else { return nil }
            phase = .installing; p = UpdateInstall.progress(step: 2, fraction: 0)
            return progressMessage
        }
        public mutating func installed() -> [String: Any]? {
            guard phase == .installing else { return nil }
            phase = .installed; p = 1
            return ["type": "updateInstalled"]
        }
        /// `retry`: the page offers Try again (a network error); a refused download only offers the page.
        public mutating func fail(_ reason: String, retry: Bool) -> [String: Any]? {
            guard busy else { return nil }
            phase = .failed(reason); p = 0
            return ["type": "updateFailed", "reason": reason, "retry": retry]
        }
        /// Cancel: true when the install stopped (the caller then stops the download and cleans up).
        public mutating func cancel() -> Bool {
            guard phase == .downloading || phase == .verifying else { return false }
            phase = .idle; p = 0
            return true
        }
        public var progressMessage: [String: Any] { ["type": "updateProgress", "p": p, "step": step] }
    }

    // MARK: the downloaded app

    /// A team identifier as Apple issues them: ten capital letters or digits.
    public static func validTeam(_ t: String?) -> Bool {
        guard let t, t.count == 10 else { return false }
        return t.allSatisfy { ("A"..."Z").contains($0) || ("0"..."9").contains($0) }
    }

    /// The code requirement a downloaded Wind must satisfy: Apple's Developer ID chain (the intermediate's
    /// Developer ID marker and the leaf's Developer ID Application marker), issued to `team`, with
    /// `identifier` when given (Wind.app; WindGuard is checked without it). Nil for a malformed team, so
    /// nothing but a team ID is ever put into the text.
    public static func requirement(team: String, identifier: String? = nil) -> String? {
        guard validTeam(team) else { return nil }
        if let id = identifier, id.isEmpty || !id.allSatisfy({ $0.isLetter || $0.isNumber || $0 == "." || $0 == "-" }) { return nil }
        var r = "anchor apple generic"
        if let id = identifier { r += " and identifier \"\(id)\"" }
        r += " and certificate 1[field.1.2.840.113635.100.6.2.6] exists"
        r += " and certificate leaf[field.1.2.840.113635.100.6.1.13] exists"
        r += " and certificate leaf[subject.OU] = \"\(team)\""
        return r
    }

    /// What Updater read from the downloaded app with SecStaticCode.
    public struct Facts: Equatable {
        public var valid: Bool          // deep, strict validation passed (every nested code too)
        public var adhoc: Bool          // signed without a certificate
        public var developerID: Bool    // satisfies `requirement` with the running team and Wind's identifier
        public var team: String?        // the signature's team identifier
        public var identifier: String?  // the signature's identifier
        public var version: String?     // CFBundleShortVersionString of the signed Info.plist
        public var helpersOK: Bool      // every other executable in Contents/MacOS (WindGuard) satisfies the team requirement
        public init(valid: Bool, adhoc: Bool, developerID: Bool, team: String?, identifier: String?, version: String?, helpersOK: Bool) {
            self.valid = valid; self.adhoc = adhoc; self.developerID = developerID; self.team = team
            self.identifier = identifier; self.version = version; self.helpersOK = helpersOK
        }
    }

    /// nil: the download may replace the running app. Otherwise the reason it may not (for the page and the log).
    /// `runningTeam` is read from the running code; a running copy without one (ad hoc) never installs.
    public static func refusal(_ f: Facts, runningTeam: String?, offered: String, bundleID: String) -> String? {
        guard validTeam(runningTeam) else { return "This copy of Wind is not signed with a Developer ID, so it cannot install updates." }
        if !f.valid { return "The download's signature is not valid." }
        if f.adhoc { return "The download is not signed with a Developer ID." }
        if f.team != runningTeam { return "The download is signed by another developer." }
        if !f.developerID { return "The download is not signed with a Developer ID." }
        if f.identifier != bundleID { return "The download is not Wind." }
        guard let v = f.version, let a = UpdateCheck.parseVersion(v), let b = UpdateCheck.parseVersion(offered), a == b else {
            return "The download is not version \(offered)."
        }
        if !f.helpersOK { return "A part of the download is not signed by Wind's developer." }
        return nil
    }

    /// The zip matches the release's SHA-256 (both lowercase hex).
    public static func digestMatches(expected: String?, actual: String) -> Bool {
        guard let e = expected, e.count == 64 else { return false }
        return e.lowercased() == actual.lowercased()
    }

    // MARK: the running app

    /// Why the running copy cannot replace itself, nil when it can: macOS runs a quarantined download from
    /// a random read-only copy (App Translocation), a disk image is read-only, and the folder must be writable.
    public static func locationProblem(bundlePath: String, parentWritable: Bool, readOnlyVolume: Bool) -> String? {
        if !bundlePath.hasSuffix(".app") { return "Wind is not running from an app bundle." }
        if bundlePath.contains("/AppTranslocation/") { return "macOS runs this copy of Wind from a temporary place. Move Wind to Applications first." }
        if readOnlyVolume { return "Wind runs from a read-only disk." }
        if !parentWritable { return "Wind's folder cannot be written to." }
        return nil
    }

    // MARK: relaunch

    /// The detached helper Restart starts (/bin/sh -c relaunchScript sh <args>): it waits for Wind and its
    /// WindGuard to quit, opens the new app, and if it is not running after about 20 s (or quits within 3 s)
    /// puts the old app back and opens that. The old app is deleted once the new one runs. Paths come in as
    /// arguments, never inside the script text.
    public static let relaunchScript = #"""
    pid="$1"; guard="$2"; app="$3"; old="$4"; stage="$5"
    while kill -0 "$pid" 2>/dev/null; do sleep 0.2; done
    while [ "$guard" != 0 ] && kill -0 "$guard" 2>/dev/null; do sleep 0.2; done
    exe="$app/Contents/MacOS/Wind"
    running() {
      /bin/ps -axo command= | { while IFS= read -r c; do
        case "$c" in "$exe"|"$exe "*) exit 0 ;; esac
      done; exit 1; }
    }
    /usr/bin/open "$app"
    i=0; while [ $i -lt 100 ] && ! running; do sleep 0.2; i=$((i+1)); done
    sleep 3
    if running; then
      [ -n "$stage" ] && /bin/rm -rf "$stage"
    elif [ -d "$old" ]; then
      /bin/mv "$app" "$app.failed" && /bin/mv "$old" "$app" && /bin/rm -rf "$app.failed"
      /usr/bin/open "$app"
    fi
    """#

    /// The helper's arguments, in the order relaunchScript reads them.
    public static func relaunchArguments(pid: Int32, guardPid: Int32, app: String, old: String, stage: String) -> [String] {
        ["-c", relaunchScript, "sh", String(pid), String(guardPid), app, old, stage]
    }
}
