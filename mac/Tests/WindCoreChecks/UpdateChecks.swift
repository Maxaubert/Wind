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
}
