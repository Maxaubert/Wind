// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
import Foundation

@testable import WindCore

// The update check (UpdateCheck.swift), as Windows' tests/test_update_check.cpp.
struct UpdateTests {
    func versions() {
        expect(UpdateCheck.parseVersion("0.9.3") == [0, 9, 3])
        expect(UpdateCheck.parseVersion("v1.10.0") == [1, 10, 0])
        expect(UpdateCheck.parseVersion("0.10.0-alpha.1") == [0, 10, 0])
        for bad in ["", "1.2", "1.2.3.4", "a.b.c", "1..3", "mac-v0.9.3", "1.2.x"] { expect(UpdateCheck.parseVersion(bad) == nil) }
        expect(UpdateCheck.isNewer("0.10.0", than: "0.9.3"))     // numbers, not text
        expect(UpdateCheck.isNewer("1.0.0", than: "0.99.99"))
        expect(!UpdateCheck.isNewer("0.9.3", than: "0.9.3"))
        expect(!UpdateCheck.isNewer("0.9.2", than: "0.9.3"))
        expect(!UpdateCheck.isNewer("junk", than: "0.9.3") && !UpdateCheck.isNewer("0.9.4", than: "dev"))
    }

    /// Mac releases only (mac-v tags), the highest version, never a draft or pre-release; the Windows
    /// release that GitHub calls "latest" is skipped.
    func newestMacRelease() {
        let json = #"""
        [
          {"tag_name": "mac-v0.9.4", "draft": true, "prerelease": false, "body": "", "assets": []},
          {"tag_name": "mac-v0.9.9", "draft": false, "prerelease": true, "body": "", "assets": []},
          {"tag_name": "v0.34.0", "draft": false, "prerelease": false, "body": "## What's new\n- Windows", "assets": []},
          {"tag_name": "mac-v0.9.2", "draft": false, "prerelease": false, "body": "", "assets": []},
          {"tag_name": "mac-v0.10.0", "draft": false, "prerelease": false,
           "body": "Wind for Mac 0.10.0.\r\n\r\n## What's new\r\n\r\n- New: update check.\r\n  It asks GitHub.\r\n- Fixed: a {brace} and [bracket]\r\n\r\n**Install:** unzip\r\n",
           "assets": [{"name": "Other.zip", "size": 5, "uploader": {"name": "Wind-mac-0.10.0.zip"}},
                      {"name": "Wind-mac-0.10.0.zip", "size": 2108729}]},
          {"tag_name": "mac-v0.9.3", "draft": false, "prerelease": false, "body": "", "assets": []}
        ]
        """#
        let r = UpdateCheck.newestMacRelease(Data(json.utf8))
        expect(r?.version == "0.10.0")
        expect(r?.zipBytes == 2108729)
        expect(r?.whatsNew == "- New: update check.\n  It asks GitHub.\n- Fixed: a {brace} and [bracket]\n\n**Install:** unzip")
        expect(UpdateCheck.newestMacRelease(Data("{}".utf8)) == nil)
        expect(UpdateCheck.newestMacRelease(Data(#"[{"tag_name": "v0.34.0"}]"#.utf8)) == nil)
        expect(UpdateCheck.newestMacRelease(Data("not json".utf8)) == nil)
    }

    func notes() {
        expect(UpdateCheck.whatsNewSection("no heading") == "")
        expect(UpdateCheck.whatsNewSection("## What's new\n\n- a\n\n## Other\n- b") == "- a")
        let n = UpdateCheck.parseNotes("- New: update check.\n  It asks GitHub.\n- Faster: faster: settings\n- fixed: lower stays\n- Fixed: the cursor\n  - a sub point\n  not joined\n- plain\n**Install:** unzip\n- ")
        expect(n == [.init(kind: "new", text: "Update check. It asks GitHub."),
                     .init(kind: "faster", text: "Faster: settings"),
                     .init(kind: "new", text: "fixed: lower stays"),
                     .init(kind: "fixed", text: "The cursor"),
                     .init(kind: "new", text: "plain")])
    }

    func pageAndAnswer() {
        expect(UpdateCheck.releasePageURL("0.10.0") == "https://github.com/Maxaubert/Wind/releases/tag/mac-v0.10.0")
        expect(UpdateCheck.releasePageURL("v0.9.3") == "https://github.com/Maxaubert/Wind/releases/tag/mac-v0.9.3")
        for bad in ["", "0.9", "0.9.3/../../evil", "https://evil.example/1.2.3"] { expect(UpdateCheck.releasePageURL(bad) == nil) }
        let list = Data(###"[{"tag_name": "mac-v0.10.0", "body": "## What's new\n- New: a", "assets": [{"name": "Wind-mac-0.10.0.zip", "size": 2108729}]}]"###.utf8)
        let a = UpdateCheck.answer(list, current: "0.9.3")
        expect(a["status"] as? String == "available" && a["version"] as? String == "0.10.0" && a["current"] as? String == "0.9.3")
        expect(a["sizeMb"] as? Double == 2.0)
        expect((a["notes"] as? [[String: String]]) == [["kind": "new", "text": "A"]])
        expect(UpdateCheck.answer(list, current: "0.10.0")["status"] as? String == "none")
        expect(UpdateCheck.answer(list, current: "0.11.0")["status"] as? String == "none")
        expect(UpdateCheck.answer(nil, current: "0.9.3")["status"] as? String == "error")
        expect(UpdateCheck.answer(Data("[]".utf8), current: "0.9.3")["status"] as? String == "error")
        expect(UpdateCheck.answer(list, current: "0.9.3")["type"] as? String == "updateInfo")
    }

    /// Once a day per version.
    func startupStamp() {
        expect(UpdateCheck.startupStamp(version: "0.10.0", day: "20261221", last: nil) == "0.10.0 20261221")
        expect(UpdateCheck.startupStamp(version: "0.10.0", day: "20261221", last: "0.10.0 20261221") == nil)
        expect(UpdateCheck.startupStamp(version: "0.10.0", day: "20261222", last: "0.10.0 20261221") == "0.10.0 20261222")
        expect(UpdateCheck.startupStamp(version: "0.10.1", day: "20261221", last: "0.10.0 20261221") == "0.10.1 20261221")
    }

    /// The zip's link, SHA-256 and signing marker from GitHub's release list.
    func assetDigestAndMarker() {
        let sha = String(repeating: "ab", count: 32)
        let other = String(repeating: "cd", count: 32)
        let url = "https://github.com/Maxaubert/Wind/releases/download/mac-v0.11.0/Wind-mac-0.11.0.zip"
        let body = "## What's new\n- New: a\n\nSHA-256 of Wind-mac-0.11.0.zip: `\(other)` (commit abc1234).\n\(UpdateCheck.signingMarker)\n"
        func list(_ digest: String?, _ body: String) -> Data {
            var a: [String: Any] = ["name": "Wind-mac-0.11.0.zip", "size": 3_000_000, "browser_download_url": url]
            if let digest { a["digest"] = digest }
            let rel: [String: Any] = ["tag_name": "mac-v0.11.0", "draft": false, "prerelease": false, "body": body, "assets": [a]]
            return try! JSONSerialization.data(withJSONObject: [rel])
        }
        // GitHub's digest wins over the notes' line; the notes' line is the fallback; neither: no SHA.
        var r = UpdateCheck.newestMacRelease(list("sha256:" + sha.uppercased(), body))
        expect(r?.sha256 == sha && r?.assetURL == url && r?.developerID == true)
        r = UpdateCheck.newestMacRelease(list(nil, body))
        expect(r?.sha256 == other)
        r = UpdateCheck.newestMacRelease(list("md5:1234", "## What's new\n- a\n<!-- wind-mac-signing: adhoc -->"))
        expect(r?.sha256 == nil && r?.developerID == false)
        expect(UpdateCheck.parseDigest("sha256:" + sha) == sha)
        for bad in [nil, "", "sha256:", "sha256:" + String(sha.dropLast()), "sha256:" + String(sha.dropLast()) + "g", "sha1:" + sha] {
            expect(UpdateCheck.parseDigest(bad) == nil)
        }
        expect(UpdateCheck.notesSHA256("SHA-256 of Wind-mac-0.11.0.zip: `\(sha)`", version: "0.11.0") == sha)
        expect(UpdateCheck.notesSHA256("SHA-256 of Wind-mac-0.10.0.zip: `\(sha)`", version: "0.11.0") == nil)   // another version's line
        expect(UpdateCheck.notesSHA256("SHA-256 of Wind-mac-0.11.0.zip: \(sha)", version: "0.11.0") == nil)
        // The only link Wind follows; a test base only where a test build passes one.
        expect(UpdateCheck.assetURLAllowed(url, version: "0.11.0"))
        for bad in ["https://github.com/Other/Wind/releases/download/mac-v0.11.0/Wind-mac-0.11.0.zip",
                    "http://github.com/Maxaubert/Wind/releases/download/mac-v0.11.0/Wind-mac-0.11.0.zip",
                    "https://github.com/Maxaubert/Wind/releases/download/mac-v0.10.0/Wind-mac-0.11.0.zip",
                    "https://evil.example/Wind-mac-0.11.0.zip", ""] {
            expect(!UpdateCheck.assetURLAllowed(bad, version: "0.11.0"))
        }
        expect(UpdateCheck.assetURLAllowed("http://127.0.0.1:8123/good/Wind-mac-0.11.0.zip", version: "0.11.0", testBase: "http://127.0.0.1:8123/"))
        expect(!UpdateCheck.assetURLAllowed("http://127.0.0.1:8123/../x.zip", version: "0.11.0", testBase: "http://127.0.0.1:8123/"))
        expect(!UpdateCheck.assetURLAllowed("http://127.0.0.1:8123/good/x.zip", version: "0.11.0", testBase: ""))
        // canInstall: marker, SHA, allowed link and a host that can install, all four.
        let good = UpdateCheck.Release(version: "0.11.0", whatsNew: "", zipBytes: 1, assetURL: url, sha256: sha, developerID: true)
        expect(UpdateCheck.canInstall(good, hostCanInstall: true))
        expect(!UpdateCheck.canInstall(good, hostCanInstall: false))
        var g = good; g.developerID = false; expect(!UpdateCheck.canInstall(g, hostCanInstall: true))
        g = good; g.sha256 = nil; expect(!UpdateCheck.canInstall(g, hostCanInstall: true))
        g = good; g.assetURL = "https://evil.example/x.zip"; expect(!UpdateCheck.canInstall(g, hostCanInstall: true))
        let a = UpdateCheck.answer(list("sha256:" + sha, body), current: "0.10.0", hostCanInstall: true)
        expect(a["status"] as? String == "available" && a["canInstall"] as? Bool == true && a["installable"] == nil)
        expect(UpdateCheck.answer(list("sha256:" + sha, body), current: "0.10.0")["canInstall"] as? Bool == false)
        // The download fetches the list again: what it installs, or the reason the panel shows.
        let fresh = UpdateCheck.newestMacRelease(list("sha256:" + sha, body))!
        expect(UpdateInstall.target(list("sha256:" + sha, body), current: "0.10.0", hostCanInstall: true) == .install(fresh))
        expect(UpdateInstall.target(nil, current: "0.10.0", hostCanInstall: true) == .fail(.net))
        expect(UpdateInstall.target(Data("[]".utf8), current: "0.10.0", hostCanInstall: true) == .fail(.net))
        expect(UpdateInstall.target(list("sha256:" + sha, body), current: "0.11.0", hostCanInstall: true) == .fail(.none))
        expect(UpdateInstall.target(list("sha256:" + sha, body), current: "0.10.0", hostCanInstall: false) == .fail(.manual))
        expect(UpdateInstall.target(list(nil, "## What's new\n- a\n"), current: "0.10.0", hostCanInstall: true) == .fail(.manual))
    }

    /// The shared update protocol's host side: download, check, swap, ready, restart; progress and cancel rules.
    func installMachine() {
        var m = UpdateInstall.Machine()
        expect(m.progress(got: 1, total: 10, now: 0) == nil && !m.verifying() && !m.swapping() && m.ready("1.0.0") == nil)   // nothing before start
        expect(m.cancel() == nil && m.fail(.net) == nil && !m.install())
        expect(m.start() == .begin && m.phase == .downloading)
        expect(m.start() == .busy)                                  // one download at a time; its progress goes on
        let p0 = m.progress(got: 0, total: 100, now: 1.0)
        expect(p0?["type"] as? String == "updateProgress" && p0?["got"] as? Int64 == 0 && p0?["total"] as? Int64 == 100)
        expect(m.progress(got: 10, total: 100, now: 1.05) == nil)   // about ten times a second
        expect(m.progress(got: 20, total: 100, now: 1.11)?["got"] as? Int64 == 20)
        expect(m.progress(got: 100, total: 100, now: 1.12)?["got"] as? Int64 == 100)   // the last one always goes
        expect(m.progress(got: -1, total: 100, now: 5) == nil)
        expect(!m.swapping())                                       // never skips the check
        expect(m.verifying() && m.phase == .verifying)
        expect(m.progress(got: 100, total: 100, now: 9) == nil)    // no progress after the download
        let c = m.cancel()
        expect(c?["type"] as? String == "updateFailed" && c?["reason"] as? String == "cancelled" && m.phase == .idle)
        expect(m.start() == .begin && m.verifying() && m.swapping())
        expect(m.cancel() == nil && m.phase == .swapping)           // the swap is never cancelled
        expect(m.start() == .busy && !m.install())
        let r = m.ready("0.11.0")
        expect(r?["type"] as? String == "updateReady" && r?["version"] as? String == "0.11.0" && m.version == "0.11.0")
        expect(m.start() == .ready && m.readyMessage["version"] as? String == "0.11.0")   // Download again: ready at once
        expect(m.fail(.net) == nil && m.cancel() == nil)            // nothing undoes a swap from the page
        expect(m.install() && m.phase == .restarting && !m.install())
        m.installFailed()
        expect(m.phase == .ready && m.install())                    // the helper did not start: Restart again
        var f = UpdateInstall.Machine()
        _ = f.start()
        let msg = f.fail(.mismatch)
        expect(msg?["type"] as? String == "updateFailed" && msg?["reason"] as? String == "mismatch" && f.phase == .idle)
        expect(f.start() == .begin)                                 // Try again
        for r in [UpdateInstall.FailReason.net, .mismatch, .disk, .cancelled, .none, .manual] {
            expect(["net", "mismatch", "disk", "cancelled", "none", "manual"].contains(r.rawValue))
        }
        expect(UpdateInstall.installMessage(started: true) as NSDictionary == ["type": "updateInstall", "result": "started"] as NSDictionary)
        expect(UpdateInstall.installMessage(started: false)["result"] as? String == "failed")
        // The next launch after a restart to update: the same version runs (installed) or another (did not).
        expect(UpdateInstall.pendingOutcome(pending: nil, current: "0.11.0") == nil)
        expect(UpdateInstall.pendingOutcome(pending: "0.11.0", current: "0.11.0") == nil)
        expect(UpdateInstall.pendingOutcome(pending: "0.11.0", current: "0.10.0") == "0.11.0")
        expect(UpdateInstall.pendingOutcome(pending: "v0.11.0", current: "0.10.0") == "0.11.0")
        expect(UpdateInstall.pendingOutcome(pending: "<script>", current: "0.10.0") == nil)   // only a version reaches the page
    }

    /// Which downloads may replace the running app.
    func signatureDecision() {
        let team = "WV7BY8CUM8", id = "com.maxaubert.wind"
        let ok = UpdateInstall.Facts(valid: true, adhoc: false, developerID: true, team: team, identifier: id, version: "0.11.0", helpersOK: true)
        expect(UpdateInstall.refusal(ok, runningTeam: team, offered: "0.11.0", bundleID: id) == nil)
        expect(UpdateInstall.refusal(ok, runningTeam: team, offered: "v0.11.0", bundleID: id) == nil)
        func refused(_ change: (inout UpdateInstall.Facts) -> Void, running: String? = "WV7BY8CUM8", offered: String = "0.11.0") -> String? {
            var f = ok; change(&f)
            return UpdateInstall.refusal(f, runningTeam: running, offered: offered, bundleID: id)
        }
        expect(refused({ _ in }, running: nil)?.contains("not signed with a Developer ID") == true)   // an ad hoc running copy
        expect(refused({ _ in }, running: "") != nil && refused({ _ in }, running: "wv7by8cum8") != nil)
        expect(refused({ $0.valid = false })?.contains("not valid") == true)                         // tampered
        expect(refused({ $0.adhoc = true; $0.team = nil; $0.developerID = false })?.contains("Developer ID") == true)
        expect(refused({ $0.team = "ABCDE12345" })?.contains("another developer") == true)           // wrong team
        expect(refused({ $0.developerID = false })?.contains("Developer ID") == true)               // e.g. Apple Development
        expect(refused({ $0.identifier = "com.evil.wind" }) != nil)
        expect(refused({ $0.version = "0.10.0" })?.contains("0.11.0") == true)
        expect(refused({ $0.version = nil }) != nil && refused({ _ in }, offered: "junk") != nil)
        expect(refused({ $0.helpersOK = false }) != nil)
        // The requirement text: only a well-formed team and identifier get in.
        let r = UpdateInstall.requirement(team: team, identifier: id)
        expect(r == "anchor apple generic and identifier \"com.maxaubert.wind\" and certificate 1[field.1.2.840.113635.100.6.2.6] exists"
                 + " and certificate leaf[field.1.2.840.113635.100.6.1.13] exists and certificate leaf[subject.OU] = \"WV7BY8CUM8\"")
        expect(UpdateInstall.requirement(team: team)?.contains("identifier") == false)
        for bad in ["", "WV7BY8CUM", "WV7BY8CUM8X", "WV7BY8CUM\"", "wv7by8cum8"] { expect(UpdateInstall.requirement(team: bad) == nil) }
        expect(UpdateInstall.requirement(team: team, identifier: "a\" or true") == nil)
        expect(UpdateInstall.digestMatches(expected: String(repeating: "a", count: 64), actual: String(repeating: "A", count: 64)))
        expect(!UpdateInstall.digestMatches(expected: nil, actual: String(repeating: "a", count: 64)))
        expect(!UpdateInstall.digestMatches(expected: String(repeating: "a", count: 64), actual: String(repeating: "b", count: 64)))
    }

    /// Where the running copy may replace itself, and the relaunch helper's arguments.
    func locationAndRelaunch() {
        expect(UpdateInstall.locationProblem(bundlePath: "/Applications/Wind.app", parentWritable: true, readOnlyVolume: false) == nil)
        expect(UpdateInstall.locationProblem(bundlePath: "/private/var/folders/x/AppTranslocation/ABC/d/Wind.app", parentWritable: true, readOnlyVolume: true) != nil)
        expect(UpdateInstall.locationProblem(bundlePath: "/private/var/folders/x/AppTranslocation/ABC/d/Wind.app", parentWritable: true, readOnlyVolume: false) != nil)
        expect(UpdateInstall.locationProblem(bundlePath: "/Volumes/Wind/Wind.app", parentWritable: false, readOnlyVolume: true) != nil)
        expect(UpdateInstall.locationProblem(bundlePath: "/Applications/Wind.app", parentWritable: false, readOnlyVolume: false) != nil)
        expect(UpdateInstall.locationProblem(bundlePath: "/usr/local/bin/Wind", parentWritable: true, readOnlyVolume: false) != nil)
        let a = UpdateInstall.relaunchArguments(pid: 42, guardPid: 43, app: "/A b/Wind.app", old: "/t/Wind.app", stage: "/t")
        expect(a == ["-c", UpdateInstall.relaunchScript, "sh", "42", "43", "/A b/Wind.app", "/t/Wind.app", "/t"])
        expect(!UpdateInstall.relaunchScript.contains("/A b"))   // paths never go into the script text
    }
}
