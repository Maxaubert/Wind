// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
import Foundation

// The in-app install's decisions (the I/O is Sources/Wind/Updater.swift): the install's states and the
// page's messages, whether a downloaded Wind.app may replace the running one (signature, team, version),
// whether the running copy can replace itself, the relaunch helper, and what the next launch says about
// a restart to update. Pure, checked by wind-checks.
//
// The page speaks the shared update protocol (ui-shared/src/update/update.svelte.js, the Windows host's
// too): downloadUpdate -> updateProgress {got, total} ... -> updateReady {version} or updateFailed {reason};
// cancelDownload; installUpdate -> updateInstall {result}. On the Mac the download, its checks and the
// swap of the bundle all happen before updateReady; installUpdate only quits and relaunches.

public enum UpdateInstall {
    // MARK: progress and states

    /// Why a download did not end in updateReady: the reasons the shared panel knows.
    /// net: no answer or HTTP error; mismatch: the SHA-256, the zip or the signature check refused it;
    /// disk: Wind could not stage or swap it; cancelled: Cancel; none: no newer release any more;
    /// manual: this release or this copy cannot install itself (the page then offers the release page).
    public enum FailReason: String { case net, mismatch, disk, cancelled, none, manual }

    public enum Phase: Equatable {
        case idle, downloading, verifying, swapping, ready, restarting
    }

    /// What downloadUpdate does now.
    public enum Start: Equatable {
        case begin        // a new download starts
        case busy         // one runs already: its progress goes on
        case ready        // already downloaded and swapped in: answer updateReady at once
    }

    /// One download at a time. Cancel works while downloading or checking; once the swap starts it runs
    /// to the end. Every change returns the page message to send, nil when there is none.
    public struct Machine {
        public private(set) var phase: Phase = .idle
        /// The version that was swapped in (ready, restarting).
        public private(set) var version = ""
        private var lastSent = -1.0
        public init() {}

        public var busy: Bool { [.downloading, .verifying, .swapping].contains(phase) }

        /// downloadUpdate.
        public mutating func start() -> Start {
            switch phase {
            case .idle: phase = .downloading; lastSent = -1; return .begin
            case .ready: return .ready
            default: return .busy
            }
        }
        /// Download progress in bytes, about ten times a second (`now` in seconds); the last one always goes.
        public mutating func progress(got: Int64, total: Int64, now: Double) -> [String: Any]? {
            guard phase == .downloading, got >= 0 else { return nil }
            let done = total > 0 && got >= total
            guard done || lastSent < 0 || now - lastSent >= 0.1 else { return nil }
            lastSent = now
            return ["type": "updateProgress", "got": got, "total": max(total, 0)]
        }
        /// The zip is in: SHA-256, unzip and signature check.
        public mutating func verifying() -> Bool {
            guard phase == .downloading else { return false }
            phase = .verifying
            return true
        }
        /// The checked bundle goes in (the atomic swap and the check again after it).
        public mutating func swapping() -> Bool {
            guard phase == .verifying else { return false }
            phase = .swapping
            return true
        }
        /// Swapped in: Restart to update may run.
        public mutating func ready(_ v: String) -> [String: Any]? {
            guard phase == .swapping else { return nil }
            phase = .ready; version = v
            return readyMessage
        }
        public var readyMessage: [String: Any] { ["type": "updateReady", "version": version] }
        /// The download ended without a new version in place.
        public mutating func fail(_ reason: FailReason) -> [String: Any]? {
            guard busy else { return nil }
            phase = .idle
            return ["type": "updateFailed", "reason": reason.rawValue]
        }
        /// cancelDownload: the message for the page when the download stopped (the caller then stops it and
        /// cleans up), nil once the swap runs or when there is nothing to stop.
        public mutating func cancel() -> [String: Any]? {
            guard phase == .downloading || phase == .verifying else { return nil }
            phase = .idle
            return ["type": "updateFailed", "reason": FailReason.cancelled.rawValue]
        }
        /// installUpdate: true when the restart may go ahead (the caller starts the helper, then quits).
        public mutating func install() -> Bool {
            guard phase == .ready else { return false }
            phase = .restarting
            return true
        }
        /// The helper did not start: back to ready, so Restart to update can be pressed again.
        public mutating func installFailed() {
            if phase == .restarting { phase = .ready }
        }
    }

    /// What a download installs. downloadUpdate fetches the release list again (as Windows: a push to main
    /// refreshes a release's zip under the same version, so a digest is never kept from the check), and
    /// installs only the newest Mac release, newer than `current`, that Wind may install itself.
    public enum Target: Equatable {
        case install(UpdateCheck.Release)
        case fail(FailReason)
    }
    public static func target(_ json: Data?, current: String, hostCanInstall: Bool, testBase: String? = nil) -> Target {
        guard let json, let r = UpdateCheck.newestMacRelease(json) else { return .fail(.net) }
        guard UpdateCheck.isNewer(r.version, than: current) else { return .fail(.none) }
        guard UpdateCheck.canInstall(r, hostCanInstall: hostCanInstall, testBase: testBase) else { return .fail(.manual) }
        return .install(r)
    }

    /// The answer to installUpdate: started (Wind quits now), or failed.
    public static func installMessage(started: Bool) -> [String: Any] {
        ["type": "updateInstall", "result": started ? "started" : "failed"]
    }

    // MARK: after a restart to update

    /// The version a restart to update was asked for (UserDefaults, written just before the helper starts)
    /// against the version that now runs: nil when it installed or nothing was asked; else the version
    /// that did not install (the relaunch helper put the old app back), for Settings' "did not install".
    public static func pendingOutcome(pending: String?, current: String) -> String? {
        guard let p = pending, let a = UpdateCheck.parseVersion(p) else { return nil }
        if let b = UpdateCheck.parseVersion(current), a == b { return nil }
        return a.map(String.init).joined(separator: ".")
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

    /// The detached helper Restart to update starts (/bin/sh -c relaunchScript sh <args>): it waits for Wind and its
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
