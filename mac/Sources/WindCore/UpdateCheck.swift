// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
import Foundation

// The update check, as Windows' src/platform/update_check.* (#650): which Wind for Mac release is the
// newest, and whether it is newer than this build. Wind for Mac releases are the repo's mac-v<version>
// tags; the repo's "latest" release is the Windows one, so the host reads the release list
// (`releasesURL`) and `newestMacRelease` picks the highest mac-v version from it. Pure: the fetch is in
// Sources/Wind/Updater.swift. A release signed with Wind's Developer ID (the release notes' signing marker,
// `signingMarker`) is offered for an in-app install (canInstall, UpdateInstall.swift); any other only opens its page.

public enum UpdateCheck {
    /// Every release of the repo, newest first (Windows and Mac mixed; 100 is GitHub's page maximum).
    public static let releasesURL = "https://api.github.com/repos/Maxaubert/Wind/releases?per_page=100"
    /// The Mac release tags: mac-v0.9.3.
    public static let tagPrefix = "mac-v"

    public struct Note: Equatable {
        public var kind: String   // "new", "faster" or "fixed"
        public var text: String
        public init(kind: String, text: String) { self.kind = kind; self.text = text }
    }
    public struct Release: Equatable {
        public var version: String    // "0.9.3"
        public var whatsNew: String   // the release body's "## What's new" section, raw markdown
        public var zipBytes: Int      // size of Wind-mac-<version>.zip, 0 when not found
        public var assetURL: String   // the zip's browser_download_url, "" when not found
        public var sha256: String?    // the zip's SHA-256 (lowercase hex): GitHub's asset digest, else the notes' line
        public var developerID: Bool  // the notes carry the Developer ID signing marker (mac.yml)
        public init(version: String, whatsNew: String, zipBytes: Int, assetURL: String = "", sha256: String? = nil, developerID: Bool = false) {
            self.version = version; self.whatsNew = whatsNew; self.zipBytes = zipBytes
            self.assetURL = assetURL; self.sha256 = sha256; self.developerID = developerID
        }
    }

    /// The line .github/workflows/mac.yml puts in the notes of a release signed with the Developer ID and
    /// notarized (an ad hoc release carries `<!-- wind-mac-signing: adhoc -->`). It only decides whether
    /// Download installs in the panel (canInstall): the download itself must still pass UpdateInstall's signature check.
    public static let signingMarker = "<!-- wind-mac-signing: developer-id -->"

    /// GitHub's asset digest ("sha256:<64 hex>") as lowercase hex; nil for any other form.
    public static func parseDigest(_ digest: String?) -> String? {
        guard let d = digest, d.lowercased().hasPrefix("sha256:") else { return nil }
        return hex64(String(d.dropFirst(7)))
    }

    /// The SHA-256 the release notes give for the zip: "SHA-256 of Wind-mac-<version>.zip: `<hex>`".
    public static func notesSHA256(_ body: String, version: String) -> String? {
        guard let r = body.range(of: "SHA-256 of Wind-mac-\(version).zip:") else { return nil }
        let rest = body[r.upperBound...].drop(while: { $0 == " " })
        guard rest.first == "`" else { return nil }
        let inner = rest.dropFirst()
        guard let end = inner.firstIndex(of: "`") else { return nil }
        return hex64(String(inner[..<end]))
    }

    private static func hex64(_ s: String) -> String? {
        let t = s.lowercased()
        return t.count == 64 && t.allSatisfy({ ("0"..."9").contains($0) || ("a"..."f").contains($0) }) ? t : nil
    }

    /// The only download link Wind follows for `version`: the zip on its own mac-v release. GitHub then
    /// redirects to its download host. `testBase` (test builds only, `#if WIND_TEST_CHANNEL` in Updater)
    /// also allows links under a local test server.
    public static func assetURLAllowed(_ url: String, version: String, testBase: String? = nil) -> Bool {
        guard let v = parseVersion(version) else { return false }
        let plain = v.map(String.init).joined(separator: ".")
        if url == "https://github.com/Maxaubert/Wind/releases/download/\(tagPrefix)\(plain)/Wind-mac-\(plain).zip" { return true }
        if let base = testBase, !base.isEmpty, url.hasPrefix(base), !url.contains("..") { return true }
        return false
    }

    /// Major, minor, patch from "0.9.3" or "v0.9.3" ("-..." or "+..." may follow); nil for anything else.
    public static func parseVersion(_ text: String) -> [Int]? {
        var s = Substring(text)
        if s.first == "v" || s.first == "V" { s = s.dropFirst() }
        if let cut = s.firstIndex(where: { $0 == "-" || $0 == "+" }) { s = s[..<cut] }
        let parts = s.split(separator: ".", omittingEmptySubsequences: false)
        guard parts.count == 3 else { return nil }
        var out: [Int] = []
        for p in parts {
            guard !p.isEmpty, p.count <= 6, p.allSatisfy({ $0 >= "0" && $0 <= "9" }), let v = Int(p) else { return nil }
            out.append(v)
        }
        return out
    }

    /// True when `candidate` is a higher version than `current`. False when either does not parse.
    public static func isNewer(_ candidate: String, than current: String) -> Bool {
        guard let a = parseVersion(candidate), let b = parseVersion(current) else { return false }
        return b.lexicographicallyPrecedes(a)
    }

    /// The newest published Wind for Mac release in GitHub's release list (a JSON array): the highest
    /// mac-v version that is neither a draft nor a pre-release. Nil when there is none or the data is bad.
    public static func newestMacRelease(_ json: Data) -> Release? {
        guard let list = try? JSONSerialization.jsonObject(with: json) as? [[String: Any]] else { return nil }
        var best: (v: [Int], r: Release)?
        for rel in list {
            guard let tag = rel["tag_name"] as? String, tag.hasPrefix(tagPrefix),
                  (rel["draft"] as? Bool) != true, (rel["prerelease"] as? Bool) != true,
                  let v = parseVersion(String(tag.dropFirst(tagPrefix.count))) else { continue }
            if let b = best, !b.v.lexicographicallyPrecedes(v) { continue }
            let version = v.map(String.init).joined(separator: ".")
            var bytes = 0, url = "", digest: String?
            for a in rel["assets"] as? [[String: Any]] ?? [] where (a["name"] as? String) == "Wind-mac-\(version).zip" {
                bytes = (a["size"] as? Int) ?? 0
                url = (a["browser_download_url"] as? String) ?? ""
                digest = parseDigest(a["digest"] as? String)
            }
            let body = rel["body"] as? String ?? ""
            best = (v, Release(version: version, whatsNew: whatsNewSection(body), zipBytes: bytes, assetURL: url,
                               sha256: digest ?? notesSHA256(body, version: version), developerID: body.contains(signingMarker)))
        }
        return best?.r
    }

    /// The "## What's new" section of a release body (up to the next "## "), without its heading.
    public static func whatsNewSection(_ body: String) -> String {
        let text = body.replacingOccurrences(of: "\r", with: "")
        guard let head = text.range(of: "## What's new"),
              let nl = text[head.upperBound...].firstIndex(of: "\n") else { return "" }
        let rest = text[text.index(after: nl)...]
        let section = rest.range(of: "\n## ").map { rest[..<$0.lowerBound] } ?? rest
        return section.trimmingCharacters(in: CharacterSet(charactersIn: "\n "))
    }

    /// One note per top-level "- " line; indented lines that go on a bullet are joined on, nested "- "
    /// points are dropped. "New:", "Faster:" and "Fixed:" at the start pick the kind; no prefix is "new".
    public static func parseNotes(_ section: String) -> [Note] {
        var out: [Note] = []
        var joinable = false
        for raw in section.split(separator: "\n", omittingEmptySubsequences: false) {
            let line = String(raw)
            if line.hasPrefix(" ") {
                let t = line.drop(while: { $0 == " " })
                if t.hasPrefix("- ") { joinable = false } else if joinable && !t.isEmpty { out[out.count - 1].text += " " + t }
                continue
            }
            joinable = false
            guard line.hasPrefix("- "), line.count >= 3 else { continue }
            var note = Note(kind: "new", text: String(line.dropFirst(2)))
            for (pre, kind) in [("New:", "new"), ("Faster:", "faster"), ("Fixed:", "fixed")] where note.text.hasPrefix(pre) {
                note.kind = kind
                note.text = String(note.text.dropFirst(pre.count).drop(while: { $0 == " " }))
                if let f = note.text.first, f >= "a" && f <= "z" { note.text = f.uppercased() + note.text.dropFirst() }
            }
            if !note.text.isEmpty { out.append(note); joinable = true }
        }
        return out
    }

    /// The release page of a version: https://github.com/Maxaubert/Wind/releases/tag/mac-v0.9.3. Nil when
    /// `version` is not a plain version number, so the page can never have anything else opened through it.
    public static func releasePageURL(_ version: String) -> String? {
        guard let v = parseVersion(version) else { return nil }
        return "https://github.com/Maxaubert/Wind/releases/tag/\(tagPrefix)" + v.map(String.init).joined(separator: ".")
    }

    /// True when Wind may install `r` itself: a Developer ID release with its zip on the allowed link and a
    /// SHA-256 to check it against, and a running copy that can replace itself (`hostCanInstall`, from
    /// Updater: signed by a team, in a writable place, not translocated).
    public static func canInstall(_ r: Release, hostCanInstall: Bool, testBase: String? = nil) -> Bool {
        hostCanInstall && r.developerID && r.sha256 != nil && assetURLAllowed(r.assetURL, version: r.version, testBase: testBase)
    }

    /// The bridge message for the page: {type: "updateInfo", status, current, version?, sizeMb?, notes?,
    /// canInstall?}. status: "available", "none" or "error". canInstall: Download fetches and installs it in
    /// the panel (downloadUpdate); without it Download opens the release page.
    public static func updateInfo(status: String, current: String, release: Release? = nil, canInstall: Bool = false) -> [String: Any] {
        var m: [String: Any] = ["type": "updateInfo", "status": status, "current": current]
        if let r = release {
            m["canInstall"] = canInstall
            m["version"] = r.version
            m["sizeMb"] = r.zipBytes > 0 ? (Double(r.zipBytes) / 1_048_576 * 10).rounded() / 10 : 0
            m["notes"] = parseNotes(r.whatsNew).map { ["kind": $0.kind, "text": $0.text] }
        }
        return m
    }

    /// The answer to a check: "available" with the release when it is newer than `current`, "none" when
    /// it is not, "error" when the list did not parse or holds no Mac release.
    public static func answer(_ json: Data?, current: String, hostCanInstall: Bool = false, testBase: String? = nil) -> [String: Any] {
        guard let json, let r = newestMacRelease(json) else { return updateInfo(status: "error", current: current) }
        return isNewer(r.version, than: current)
            ? updateInfo(status: "available", current: current, release: r, canInstall: canInstall(r, hostCanInstall: hostCanInstall, testBase: testBase))
            : updateInfo(status: "none", current: current)
    }

    /// The startup check opens Settings on the update panel at most once a day per version (Windows'
    /// update.last). `last` is the stamp stored after the previous showing; nil means do not show.
    public static func startupStamp(version: String, day: String, last: String?) -> String? {
        let stamp = version + " " + day
        return stamp == last ? nil : stamp
    }
}
