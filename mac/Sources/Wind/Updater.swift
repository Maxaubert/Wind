// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
import AppKit
import WindCore

// The update check's network half (the logic is WindCore's UpdateCheck): GET GitHub's release list and
// answer the Settings page's updateInfo message. Used by Check for updates on the About page and by the
// startup check (AppDelegate.startupUpdateCheck). Never downloads or installs anything: a real update
// offers Download, which opens the release page in the browser.

enum Updater {
    /// This build's version (Info.plist, from mac/VERSION); "dev" when it has none.
    static var current: String { Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "dev" }

    /// Ask GitHub; `done` runs on the main thread with the updateInfo message (status available, none or error).
    static func check(_ done: @escaping ([String: Any]) -> Void) {
        var req = URLRequest(url: URL(string: UpdateCheck.releasesURL)!, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 8)
        req.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        req.setValue("Wind-Updater", forHTTPHeaderField: "User-Agent")
        let cur = current
        URLSession.shared.dataTask(with: req) { data, resp, err in
            let ok = (resp as? HTTPURLResponse)?.statusCode == 200 && err == nil
            let msg = UpdateCheck.answer(ok ? data : nil, current: cur)
            Log.info("update check: \(msg["status"] as? String ?? "?")\(msg["version"].map { " (\($0))" } ?? "")"
                     + (ok ? "" : ", no answer (\(err?.localizedDescription ?? "HTTP \((resp as? HTTPURLResponse)?.statusCode ?? 0)"))"))
            DispatchQueue.main.async { done(msg) }
        }.resume()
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
}
