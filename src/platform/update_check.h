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
    std::string whatsNew;         // the release page's "What's new" section, raw markdown
    long long installerBytes = 0; // size of Wind-Setup-x64.exe, 0 when not found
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
// The bridge message for the page: {"type":"updateInfo","status":...}.
std::string UpdateInfoJson(const std::string& status, const std::string& current, const ReleaseInfo* rel = nullptr);

#ifndef WIND_TESTS
// GET https://api.github.com/repos/Maxaubert/Wind/releases/latest. Blocking (a few seconds at most);
// call it off the UI thread. False on any network or HTTP error.
bool FetchLatestRelease(std::string& json);
#endif

}  // namespace wind
