// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// The update check: ask GitHub for the newest release of Wind and tell whether it is newer than this
// build. The parsing is pure (tests/test_update_check.cpp); only FetchLatestRelease talks to the net.
// Used by WindTray (the check at startup, which opens Settings on the update panel) and by WindConfig
// (the update panel itself, and Check for updates on the About page).
#pragma once
#include <string>
#include <vector>

namespace wind {

struct UpdateNote { std::string kind; std::string text; };   // kind: "new", "faster" or "fixed"
struct ReleaseInfo {
    std::string version;          // "0.35.0" (tag without the v); empty when the data had no tag
    std::string tag;              // the tag as GitHub has it: "v0.35.0" (or "v0.35.0-alpha.1a2b3c4")
    std::string whatsNew;         // the release page's "What's new" section, raw markdown
    long long installerBytes = 0; // size of the installer, 0 when not found
    // The release's own installer, Wind-Setup-x64-<tag without v>.exe: its download link and its
    // SHA-256 as lowercase hex (GitHub's "digest"). Empty when missing or not well formed.
    std::string installerUrl;
    std::string installerSha256;
};

// Major, minor, patch from "v0.35.0" or "0.35.0"; false for anything else.
bool ParseVersion(const std::string& text, int out[3]);
// True when `candidate` is a higher version than `current`. False when either does not parse.
bool IsNewerVersion(const std::string& candidate, const std::string& current);
// The fields Wind needs from GitHub's /releases/latest answer.
ReleaseInfo ParseLatestRelease(const std::string& json);
// The "## What's new" section of a release body (up to the next "## "), without its heading.
std::string WhatsNewSection(const std::string& body);
// One note per "- " line. "New:", "Faster:" and "Fixed:" at the start pick the kind; no prefix is "new".
std::vector<UpdateNote> ParseNotes(const std::string& section);
// The release page of a version: https://github.com/Maxaubert/Wind/releases/tag/v0.35.0. Empty when
// `version` is not a plain version number, so nothing else can ever be opened through it.
std::string ReleasePageUrl(const std::string& version);
// "sha256:<64 hex>" -> the 64 hex digits in lowercase; empty for anything else.
std::string ParseSha256Digest(const std::string& digest);
// True when `url` is exactly the installer of release `tag` on Maxaubert/Wind:
// https://github.com/Maxaubert/Wind/releases/download/<tag>/Wind-Setup-x64-<tag without v>.exe
// The tag must be v<major>.<minor>.<patch>; allowAlpha also lets v<ver>-alpha.<hex> through (dev
// builds only, for testing an update against an alpha release).
bool InstallerUrlOk(const std::string& url, const std::string& tag, bool allowAlpha);
// True when Wind can download and run this release's installer itself: a known size, a well formed
// SHA-256 and an allowed link. Otherwise the panel falls back to opening the release page.
bool CanInstall(const ReleaseInfo& r, bool allowAlpha);
// After a restart to update: `pending` is the version Settings asked Setup to install (update.pending),
// `running` is this build. "updated" when they match, "failed" when they do not, "" without a pending.
std::string PendingOutcome(const std::string& pending, const std::string& running);
// The bridge message for the page: {"type":"updateInfo","status":...}.
// canInstall is true when Wind may install it itself (CanInstall); the page then offers Download in place.
std::string UpdateInfoJson(const std::string& status, const std::string& current, const ReleaseInfo* rel = nullptr,
                           bool canInstall = false);

#ifndef WIND_TESTS
// GET https://api.github.com/repos/Maxaubert/Wind/releases/latest. Blocking (a few seconds at most);
// call it off the UI thread. False on any network or HTTP error.
bool FetchLatestRelease(std::string& json);
#endif

}  // namespace wind
