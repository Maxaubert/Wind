// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// Which ini keys are special, and the text changes made to the ini at start. Pure (no <windows.h>);
// the file I/O lives in src/config/ini_io.h.
#pragma once
#include <string>
namespace wind {
// THE list of UI-only keys: the core never reads them, so a change to one never reloads the core
// (StripUiOnlyKeys). The onboarding flag, the theme/palette/advanced toggles, the five tray-menu keys
// (#313), trayPinned (#436) and uiHighResNoticeOff (#441). An Actions rule cannot set them.
inline constexpr const char* kUiOnlyKeys[] = {
    "onboarded", "uiTheme", "uiPalette", "showAdvanced", "trayPerf", "traySliders", "traySliderOrder",
    "trayToggles", "trayToggleOrder", "trayPinned", "uiHighResNoticeOff", "updateTest",
};
// Session-only screen colour (2026-11-21): back to the template default at every plain Wind start
// (ResetSessionKeys). An Actions rule cannot set them.
inline constexpr const char* kSessionKeys[] = { "colorWarmPct", "colorDimPct", "colorSatPct" };
// Ini text with every kSessionKeys key that the text sets put back to its template default.
// Keys the text does not set stay absent (they read as the default already).
std::string ResetSessionKeys(const std::string& iniText);
// Ini text without the lines that set `key`; every other line is kept verbatim.
std::string RemoveIniKey(const std::string& iniText, const std::string& key);
// Profiles were removed in 0.34.0: drops their two bookkeeping keys. The settings in use stay.
std::string DropProfileKeys(const std::string& iniText);
// True for the per-process temp name WriteTextFileAtomic leaves behind when a process dies between
// its write and its rename: "<anything>.ini.<pid>.tmp" (ASCII case-insensitive). `pid` receives the
// number. Used by the stale-temp sweep (SweepStaleIniTmp in ini_io.h).
bool ParseIniTmpName(const std::wstring& fileName, unsigned long& pid);
}
