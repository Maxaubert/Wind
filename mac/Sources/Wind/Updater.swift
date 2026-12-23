// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
import AppKit
import CryptoKit
import Security
import WindCore

// The updater's I/O (the decisions are WindCore's UpdateCheck and UpdateInstall). The page speaks the shared
// update protocol (ui-shared/src/update/update.svelte.js, as the Windows host, docs/architecture/09).
// - Check: GET GitHub's release list and answer the Settings page's updateInfo message (Check for updates on
//   the About page, and the startup check in AppDelegate.startupUpdateCheck). canInstall: a release whose notes
//   carry the Developer ID marker, a running copy signed by a team, in a place it can replace itself.
// - Download (downloadUpdate, UpdateInstaller): fetch the release list again, download Wind-mac-<v>.zip with
//   progress (updateProgress {got, total}), check its SHA-256 against the release, unzip with ditto next to
//   the app (same volume), check the new Wind.app's signature (valid deep and strict, Developer ID, the running
//   app's team, Wind's identifier, the offered version, WindGuard too), then swap it with the running bundle in
//   one atomic rename (renamex_np RENAME_SWAP) and check it again; then updateReady. The running process keeps
//   its open files; the old bundle stays in the staging folder. Anything refused answers updateFailed {reason}.
// - Restart to update (installUpdate): a detached /bin/sh helper waits for this Wind and its WindGuard to quit
//   through the normal quit path, opens the new app, and puts the old one back if the new one does not start.
//   updatePending tells the next launch what was asked for: another version running means it did not install,
//   and Settings opens on "did not install" (openUpdate "failed:<version>", as Windows).
// Test builds (#if WIND_TEST_CHANNEL) can point the feed and the download at a local server and pretend
// another running team (scripts/e2e_update.py); the installed app has neither.

enum Updater {
    /// This build's version (Info.plist, from mac/VERSION); "dev" when it has none.
    static var current: String { Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "dev" }

    #if WIND_TEST_CHANNEL
    /// Test builds only: the release list and the allowed download base (`updatefeed <url> <base>`), and a
    /// pretend running team (`updateteam <team>`) to prove a download from another team is refused.
    nonisolated(unsafe) static var testFeed: String?
    nonisolated(unsafe) static var testBase: String?
    nonisolated(unsafe) static var testTeam: String?
    static var feedURL: String { testFeed ?? UpdateCheck.releasesURL }
    static var allowedTestBase: String? { testBase }
    #else
    static var feedURL: String { UpdateCheck.releasesURL }
    static var allowedTestBase: String? { nil }
    #endif

    /// GET the release list; `done` runs on the main thread with the body (nil when GitHub did not answer
    /// with 200) and a note for the log.
    static func fetch(_ done: @escaping (Data?, String) -> Void) {
        var req = URLRequest(url: URL(string: feedURL)!, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 8)
        req.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        req.setValue("Wind-Updater", forHTTPHeaderField: "User-Agent")
        URLSession.shared.dataTask(with: req) { data, resp, err in
            let code = (resp as? HTTPURLResponse)?.statusCode ?? 0
            let ok = code == 200 && err == nil
            let note = ok ? "" : "no answer (\(err?.localizedDescription ?? "HTTP \(code)"))"
            DispatchQueue.main.async { done(ok ? data : nil, note) }
        }.resume()
    }

    /// Ask GitHub; `done` runs on the main thread with the updateInfo message (status available, none or error).
    static func check(_ done: @escaping ([String: Any]) -> Void) {
        let cur = current
        let hostCanInstall = installProblem() == nil
        let base = allowedTestBase
        fetch { data, note in
            let msg = UpdateCheck.answer(data, current: cur, hostCanInstall: hostCanInstall, testBase: base)
            Log.info("update check: \(msg["status"] as? String ?? "?")\(msg["version"].map { " (\($0))" } ?? "")"
                     + ((msg["canInstall"] as? Bool) == true ? ", can install" : "") + (note.isEmpty ? "" : ", " + note))
            done(msg)
        }
    }

    /// Download: the release page of `version`. The link is built here from the version number only; the
    /// page cannot hand over a link of its own.
    static func openRelease(_ version: String) {
        guard let s = UpdateCheck.releasePageURL(version), let url = URL(string: s) else { return }
        NSWorkspace.shared.open(url)
    }

    /// The day stamp for the once-a-day startup showing (yyyyMMdd, local time).
    static func today() -> String {
        let f = DateFormatter()
        f.locale = Locale(identifier: "en_US_POSIX")
        f.dateFormat = "yyyyMMdd"
        return f.string(from: Date())
    }
    static let shownKey = "updateShown"

    // MARK: the running copy

    /// The team that signed this running Wind, read from its own code signature; nil when ad hoc.
    static func runningTeam() -> String? {
        #if WIND_TEST_CHANNEL
        if let t = testTeam { return t }
        #endif
        var me: SecCode?
        guard SecCodeCopySelf(SecCSFlags(), &me) == errSecSuccess, let me else { return nil }
        var st: SecStaticCode?
        guard SecCodeCopyStaticCode(me, SecCSFlags(), &st) == errSecSuccess, let st else { return nil }
        return signingInfo(st)[kSecCodeInfoTeamIdentifier as String] as? String
    }

    /// Why this copy cannot install updates itself (nil when it can): not signed by a team, or not in a
    /// place it can replace itself (translocated, read-only, a folder it cannot write).
    static func installProblem() -> String? {
        guard UpdateInstall.validTeam(runningTeam()) else { return "This copy of Wind is not signed with a Developer ID." }
        let app = Bundle.main.bundleURL
        let parent = app.deletingLastPathComponent()
        let ro = (try? app.resourceValues(forKeys: [.volumeIsReadOnlyKey]).volumeIsReadOnly) ?? true
        let writable = FileManager.default.isWritableFile(atPath: parent.path) && FileManager.default.isWritableFile(atPath: app.path)
        return UpdateInstall.locationProblem(bundlePath: app.path, parentWritable: writable, readOnlyVolume: ro)
    }

    // MARK: signatures

    static func signingInfo(_ code: SecStaticCode) -> [String: Any] {
        var info: CFDictionary?
        guard SecCodeCopySigningInformation(code, SecCSFlags(rawValue: kSecCSSigningInformation), &info) == errSecSuccess else { return [:] }
        return (info as? [String: Any]) ?? [:]
    }

    /// Deep and strict, and no symlink in the bundle may point outside it (kSecCSRestrictSymlinks).
    static let strictFlags = SecCSFlags(rawValue: kSecCSCheckAllArchitectures | kSecCSStrictValidate | kSecCSCheckNestedCode
                                        | kSecCSRestrictSymlinks)

    static func satisfies(_ code: SecStaticCode, _ requirement: String?) -> Bool {
        guard let text = requirement else { return false }
        var req: SecRequirement?
        guard SecRequirementCreateWithString(text as CFString, SecCSFlags(), &req) == errSecSuccess, let req else { return false }
        return SecStaticCodeCheckValidityWithErrors(code, strictFlags, req, nil) == errSecSuccess
    }

    /// The facts UpdateInstall.refusal decides on, read from the unzipped Wind.app at `app`.
    static func facts(of app: URL, team: String?, bundleID: String) -> UpdateInstall.Facts {
        var code: SecStaticCode?
        guard SecStaticCodeCreateWithPath(app as CFURL, SecCSFlags(), &code) == errSecSuccess, let code else {
            return .init(valid: false, adhoc: false, developerID: false, team: nil, identifier: nil, version: nil, helpersOK: false)
        }
        var err: Unmanaged<CFError>?
        let valid = SecStaticCodeCheckValidityWithErrors(code, strictFlags, nil, &err) == errSecSuccess
        if !valid { Log.error("update: signature check: \(err?.takeRetainedValue().localizedDescription ?? "invalid")") }
        let info = signingInfo(code)
        let flags = (info[kSecCodeInfoFlags as String] as? NSNumber)?.uint32Value ?? 0
        let plist = info[kSecCodeInfoPList as String] as? [String: Any]
        let teamReq = team.flatMap { UpdateInstall.requirement(team: $0) }
        // Every other executable in Contents/MacOS (WindGuard, the crash guard) must be the team's too.
        var helpersOK = teamReq != nil
        let macos = app.appendingPathComponent("Contents/MacOS")
        for name in (try? FileManager.default.contentsOfDirectory(atPath: macos.path)) ?? [] where name != "Wind" {
            var h: SecStaticCode?
            guard SecStaticCodeCreateWithPath(macos.appendingPathComponent(name) as CFURL, SecCSFlags(), &h) == errSecSuccess, let h,
                  satisfies(h, teamReq) else { helpersOK = false; Log.error("update: \(name) is not signed by the team"); break }
        }
        return .init(valid: valid,
                     adhoc: flags & SecCodeSignatureFlags.adhoc.rawValue != 0 || info[kSecCodeInfoCertificates as String] == nil,
                     developerID: team.map { satisfies(code, UpdateInstall.requirement(team: $0, identifier: bundleID)) } ?? false,
                     team: info[kSecCodeInfoTeamIdentifier as String] as? String,
                     identifier: info[kSecCodeInfoIdentifier as String] as? String,
                     version: plist?["CFBundleShortVersionString"] as? String,
                     helpersOK: helpersOK)
    }

    // MARK: after an update

    /// Where the old bundle waits after a swap, and the version that replaced it.
    static let backupKey = "updateBackup", backupVersionKey = "updateBackupVersion"
    /// The version Restart to update asked for, read (and removed) by the next launch.
    static let pendingKey = "updatePending"

    /// At launch: the version a restart to update did not install (the relaunch helper put the old app
    /// back), nil when it did or none was asked for. Read once.
    static func takeFailedUpdate() -> String? {
        let d = UserDefaults.standard
        let pending = d.string(forKey: pendingKey)
        d.removeObject(forKey: pendingKey)
        let failed = UpdateInstall.pendingOutcome(pending: pending, current: current)
        if let pending { Log.info("update: restart to update \(pending): " + (failed == nil ? "installed" : "did not install, \(current) runs")) }
        return failed
    }

    /// The new version runs: once it has run a while (the relaunch helper's rollback window is long past),
    /// delete the old bundle a swap left behind, also when Wind was quit with Later instead of Restart.
    static func cleanUpAfterUpdate() {
        DispatchQueue.main.asyncAfter(deadline: .now() + 30) {
            let d = UserDefaults.standard
            guard let path = d.string(forKey: backupKey) else { return }
            // Another version runs: the relaunch helper put the old app back (the backup no longer holds one), or an
            // install happened in this run and waits for its restart (it does: leave it).
            if d.string(forKey: backupVersionKey) != current,
               FileManager.default.fileExists(atPath: (path as NSString).appendingPathComponent("Wind.app")) { return }
            d.removeObject(forKey: backupKey); d.removeObject(forKey: backupVersionKey)
            // Only a staging folder the installer made (FileManager's item replacement folder).
            guard path.contains("/NSIRD_"), FileManager.default.fileExists(atPath: path) else { return }
            try? FileManager.default.removeItem(atPath: path)
            Log.info("update: removed the previous version")
        }
    }
}


/// One in-app update at a time (main thread). Messages go to the Settings page through `send`.
final class UpdateInstaller: NSObject, URLSessionDownloadDelegate {
    static let shared = UpdateInstaller()
    var send: ([String: Any]) -> Void = { _ in }

    private var machine = UpdateInstall.Machine()
    private var session: URLSession?
    private var task: URLSessionDownloadTask?
    private var release: UpdateCheck.Release?
    private var stage: URL?          // the staging folder next to the app (same volume)
    private var appPath = ""         // the running bundle's path when the download started
    private var expectedBytes: Int64 = 0
    private var generation = 0       // bumps on cancel, failure and every new download: late work of an old one is dropped
    private static let bundleID = "com.maxaubert.wind"

    /// downloadUpdate: fetch the release list again, then download, check and swap in the newest release.
    /// A download already running goes on; one already swapped in answers updateReady at once.
    func download() {
        switch machine.start() {
        case .busy: return
        case .ready: send(machine.readyMessage); return
        case .begin: break
        }
        generation += 1
        let gen = generation
        if let problem = Updater.installProblem() { return fail(.manual, log: "cannot install here: \(problem)") }
        Updater.fetch { [self] data, note in
            guard gen == generation else { return }   // cancelled meanwhile
            switch UpdateInstall.target(data, current: Updater.current, hostCanInstall: true, testBase: Updater.allowedTestBase) {
            case .fail(let r): fail(r, log: note.isEmpty ? "the release list offers nothing to install" : note)
            case .install(let rel): begin(rel)
            }
        }
    }

    private func begin(_ rel: UpdateCheck.Release) {
        guard let url = URL(string: rel.assetURL) else { return fail(.manual, log: "bad link") }
        release = rel
        appPath = Bundle.main.bundleURL.path
        expectedBytes = Int64(rel.zipBytes)
        do {
            stage = try FileManager.default.url(for: .itemReplacementDirectory, in: .userDomainMask,
                                                appropriateFor: Bundle.main.bundleURL, create: true)
        } catch { return fail(.disk, log: "no staging folder: \(error)") }
        Log.info("update: downloading \(rel.version) from \(url.absoluteString)")
        if let m = machine.progress(got: 0, total: expectedBytes, now: ProcessInfo.processInfo.systemUptime) { send(m) }
        let cfg = URLSessionConfiguration.ephemeral
        cfg.timeoutIntervalForRequest = 30
        cfg.httpAdditionalHeaders = ["User-Agent": "Wind-Updater"]
        session = URLSession(configuration: cfg, delegate: self, delegateQueue: .main)
        task = session?.downloadTask(with: url)
        task?.resume()
    }

    /// cancelDownload: stops a download or its check; once the swap runs it goes to the end.
    func cancel() {
        guard let m = machine.cancel() else { return }
        generation += 1
        task?.cancel(); task = nil
        session?.invalidateAndCancel(); session = nil
        removeStage()
        Log.info("update: cancelled")
        send(m)
    }

    /// installUpdate (Restart to update): hand over to the detached helper, then quit through the normal path
    /// (HID gain, cursor and the zoom are put back by applicationWillTerminate; WindGuard sees a clean exit).
    func install() {
        guard machine.phase != .restarting else { return }
        guard machine.install(), let stage else {
            Log.error("update: restart to update refused: nothing is ready")
            return send(UpdateInstall.installMessage(started: false))
        }
        let version = machine.version
        let d = UserDefaults.standard
        d.set(version, forKey: Updater.pendingKey)
        let old = stage.appendingPathComponent("Wind.app").path
        let args = UpdateInstall.relaunchArguments(pid: getpid(), guardPid: Watchdog.pid, app: appPath, old: old, stage: stage.path)
        guard spawnDetached("/bin/sh", args) else {
            d.removeObject(forKey: Updater.pendingKey)
            machine.installFailed()
            Log.error("update: could not start the relaunch helper")
            return send(UpdateInstall.installMessage(started: false))
        }
        Log.info("update: restarting into \(version)")
        send(UpdateInstall.installMessage(started: true))
        // A moment for the page to show "Updating Wind", then the normal quit.
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.3) { NSApp.terminate(nil) }
    }

    // MARK: download

    func urlSession(_ s: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
                    newRequest request: URLRequest, completionHandler: @escaping (URLRequest?) -> Void) {
        // GitHub sends the zip from its download host: follow https only (a test server may stay on http).
        let ok = request.url?.scheme == "https" || (Updater.allowedTestBase.map { request.url?.absoluteString.hasPrefix($0) == true } ?? false)
        completionHandler(ok ? request : nil)
    }

    func urlSession(_ s: URLSession, downloadTask: URLSessionDownloadTask, didWriteData _: Int64, totalBytesWritten: Int64,
                    totalBytesExpectedToWrite: Int64) {
        guard downloadTask === task else { return }
        // Far more than the release says (or than any Wind zip): stop before it fills the disk.
        let cap = expectedBytes > 0 ? expectedBytes + (1 << 20) : Int64(512 << 20)
        if totalBytesWritten > cap { return fail(.mismatch, log: "the download is larger than the release (\(totalBytesWritten) bytes)") }
        let total = expectedBytes > 0 ? expectedBytes : max(totalBytesExpectedToWrite, 0)
        // The bar stops just short of the end until the file is in (the last message, got == total, comes then).
        let got = total > 0 ? min(totalBytesWritten, total - 1) : totalBytesWritten
        if let m = machine.progress(got: got, total: total, now: ProcessInfo.processInfo.systemUptime) { send(m) }
    }

    func urlSession(_ s: URLSession, downloadTask: URLSessionDownloadTask, didFinishDownloadingTo location: URL) {
        guard downloadTask === task, let stage, let rel = release else { return }
        let status = (downloadTask.response as? HTTPURLResponse)?.statusCode ?? 0
        guard status == 200 else { return fail(.net, log: "GitHub did not send the update (HTTP \(status))") }
        let zip = stage.appendingPathComponent("Wind-mac-\(rel.version).zip")
        // The file at `location` is deleted when this returns: move it into the staging folder now.
        do { try FileManager.default.moveItem(at: location, to: zip) }
        catch { return fail(.disk, log: "could not keep the download: \(error)") }
        let size = (try? FileManager.default.attributesOfItem(atPath: zip.path)[.size] as? NSNumber)?.int64Value ?? 0
        // Download finished: the bar is full and the panel says "Checking the download".
        if let m = machine.progress(got: max(size, 1), total: max(size, 1), now: ProcessInfo.processInfo.systemUptime) { send(m) }
        guard machine.verifying() else { return }
        let gen = generation
        let team = Updater.runningTeam()
        DispatchQueue.global(qos: .userInitiated).async {
            let refusal = UpdateInstaller.verify(zip: zip, stage: stage, release: rel, team: team)
            DispatchQueue.main.async { [self] in
                guard gen == generation else { return }   // cancelled meanwhile
                if let (reason, log) = refusal { return fail(reason, log: log) }
                swapIn(stage: stage, version: rel.version)
            }
        }
    }

    func urlSession(_ s: URLSession, task t: URLSessionTask, didCompleteWithError error: Error?) {
        guard t === task, let error else { return }
        if (error as NSError).code == NSURLErrorCancelled { return }
        fail(.net, log: "\(error)")
    }

    // MARK: check and swap

    /// SHA-256, unzip, signature. nil when the new Wind.app (stage/new/Wind.app) may go in; else (reason, log).
    private static func verify(zip: URL, stage: URL, release: UpdateCheck.Release, team: String?) -> (UpdateInstall.FailReason, String)? {
        guard let actual = sha256(of: zip) else { return (.disk, "could not read the download") }
        guard UpdateInstall.digestMatches(expected: release.sha256, actual: actual) else {
            return (.mismatch, "SHA-256 differs: \(actual) != \(release.sha256 ?? "none")")
        }
        let dest = stage.appendingPathComponent("new")
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/usr/bin/ditto")
        p.arguments = ["-x", "-k", zip.path, dest.path]
        do { try p.run(); p.waitUntilExit() } catch { return (.disk, "could not unzip: \(error)") }
        let items = (try? FileManager.default.contentsOfDirectory(atPath: dest.path)) ?? []
        guard p.terminationStatus == 0, items == ["Wind.app"] else {
            return (.mismatch, "not a Wind for Mac zip: ditto \(p.terminationStatus), items \(items)")
        }
        let app = dest.appendingPathComponent("Wind.app")
        // A real folder, never a symlink: the swap moves the link itself, and what it points to could change later.
        guard isRealDirectory(app) else { return (.mismatch, "not a Wind for Mac zip: Wind.app is not a real folder") }
        return check(app: app, team: team, version: release.version)
    }

    /// The signature check (UpdateInstall.refusal) on the bundle at `app`: nil when it may run, else (mismatch, log).
    private static func check(app: URL, team: String?, version: String) -> (UpdateInstall.FailReason, String)? {
        let f = Updater.facts(of: app, team: team, bundleID: bundleID)
        if let r = UpdateInstall.refusal(f, runningTeam: team, offered: version, bundleID: bundleID) {
            return (.mismatch, "\(r) facts \(f)")
        }
        return nil
    }

    private static func isRealDirectory(_ url: URL) -> Bool {
        var st = stat()
        return lstat(url.path, &st) == 0 && (st.st_mode & S_IFMT) == S_IFDIR
    }

    private static func sha256(of url: URL) -> String? {
        guard let h = try? FileHandle(forReadingFrom: url) else { return nil }
        defer { try? h.close() }
        var hasher = SHA256()
        while let chunk = try? h.read(upToCount: 1 << 20), !chunk.isEmpty { hasher.update(data: chunk) }
        return hasher.finalize().map { String(format: "%02x", $0) }.joined()
    }

    /// The new Wind.app takes the running bundle's place in one atomic swap; the old one moves to
    /// stage/Wind.app (the running process and its WindGuard keep their open files).
    private func swapIn(stage: URL, version: String) {
        guard machine.swapping() else { return }
        let new = stage.appendingPathComponent("new/Wind.app")
        let app = appPath
        let gen = generation
        let team = Updater.runningTeam()
        // Off the main thread: macOS checks a rename of an app bundle (App Management) and it can take a while.
        DispatchQueue.global(qos: .userInitiated).async {
            // A quarantine flag on the new bundle would make macOS ask at the next start; only the new bundle is touched.
            UpdateInstaller.clearQuarantine(new)
            let t0 = Date()
            let swap = { new.path.withCString { a in app.withCString { b in renamex_np(a, b, UInt32(RENAME_SWAP)) } } }
            var r = swap()
            var err = r == 0 ? "" : String(cString: strerror(errno))
            var reason = UpdateInstall.FailReason.disk
            var lostOld = false   // the swap back failed: the old app waits in stage/new/Wind.app, keep the stage
            // Check again what now sits at the app's path (the bundle that will run), so nothing can change the
            // checked bundle between the check and the swap. Refused: swap back, the old app stays.
            if r == 0, let (_, log) = UpdateInstaller.check(app: URL(fileURLWithPath: app), team: team, version: version) {
                let back = swap()
                Log.error("update: the swapped-in bundle failed the check again (\(log)); swap back \(back == 0 ? "done" : "FAILED")")
                r = -1; err = "the installed bundle failed the signature check"; reason = .mismatch
                lostOld = back != 0
            }
            var moved = true
            if r == 0 {
                // stage/new/Wind.app now holds the old app: move it to stage/Wind.app, where the helper looks.
                do { try FileManager.default.moveItem(at: new, to: stage.appendingPathComponent("Wind.app")) }
                catch { moved = false; Log.error("update: old bundle kept at \(new.path): \(error)") }
                try? FileManager.default.removeItem(at: stage.appendingPathComponent("Wind-mac-\(version).zip"))
            }
            DispatchQueue.main.async { [self] in
                guard gen == generation else { return }
                guard r == 0 else {
                    if lostOld {
                        Log.error("update: the previous Wind.app is at \(new.path)")
                        self.stage = nil   // never delete the folder that holds the old app
                    }
                    return fail(reason, log: "could not replace the app: \(err)")
                }
                let d = UserDefaults.standard
                if moved { d.set(stage.path, forKey: Updater.backupKey); d.set(version, forKey: Updater.backupVersionKey) }
                Log.info(String(format: "update: %@ swapped in at %@ (swap %.1f s); the old version waits in %@", version, app, Date().timeIntervalSince(t0), stage.path))
                if let m = machine.ready(version) { send(m) }
            }
        }
    }

    private static func clearQuarantine(_ app: URL) {
        guard getxattr(app.path, "com.apple.quarantine", nil, 0, 0, XATTR_NOFOLLOW) >= 0 else { return }
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/usr/bin/xattr")
        p.arguments = ["-dr", "com.apple.quarantine", app.path]
        try? p.run(); p.waitUntilExit()
        Log.info("update: cleared quarantine on the new bundle")
    }

    private func fail(_ reason: UpdateInstall.FailReason, log: String = "") {
        guard let m = machine.fail(reason) else { return }
        generation += 1
        task?.cancel(); task = nil
        session?.finishTasksAndInvalidate(); session = nil
        removeStage()
        Log.error("update: failed (\(reason.rawValue))\(log.isEmpty ? "" : ": \(log)")")
        send(m)
    }

    private func removeStage() {
        if let s = stage { try? FileManager.default.removeItem(at: s) }
        stage = nil
    }

    /// posix_spawn in a new session, so the helper outlives Wind.
    private func spawnDetached(_ path: String, _ args: [String]) -> Bool {
        var attr: posix_spawnattr_t?
        posix_spawnattr_init(&attr)
        defer { posix_spawnattr_destroy(&attr) }
        posix_spawnattr_setflags(&attr, Int16(POSIX_SPAWN_SETSID))
        var fa: posix_spawn_file_actions_t?
        posix_spawn_file_actions_init(&fa)
        defer { posix_spawn_file_actions_destroy(&fa) }
        for fd: Int32 in [0, 1, 2] { posix_spawn_file_actions_addopen(&fa, fd, "/dev/null", fd == 0 ? O_RDONLY : O_WRONLY, 0) }
        let argv: [UnsafeMutablePointer<CChar>?] = ([path] + args).map { strdup($0) } + [nil]
        defer { argv.forEach { free($0) } }
        var pid: pid_t = 0
        return posix_spawn(&pid, path, &fa, &attr, argv, environ) == 0
    }
}
