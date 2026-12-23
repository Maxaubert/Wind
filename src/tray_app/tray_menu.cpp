// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// What the tray flyout's buttons do (WindTray.exe, issue #291 / #313): the theme choice and opening
// Settings. No UI of its own; the flyout (flyout_window.cpp) owns the window.
#include "tray_app.h"
#include "flyout_palettes.h"
#include "config_path.h"
#include "ini_edit.h"
#include <shellapi.h>
#include <string>
namespace wind { namespace TrayApp {

// The theme for this open: the ini's uiPalette (grey ember ocean hicon). Unknown or absent is
// Wind grey, like Settings. Read fresh on every open. The flyout is always dark (#324): uiTheme is ignored.
int UsesPalette(const std::string& iniText) {
    auto vals = wind::ReadIniValues(iniText);
    auto it = vals.find("uiPalette");
    return Flyout::PaletteIndex(it == vals.end() ? std::string() : it->second);
}

void OpenSettings() {
    ShellExecuteW(nullptr, L"open", (ExeDir() + L"\\WindConfig.exe").c_str(), nullptr,
                  ExeDir().c_str(), SW_SHOW);
}

}}  // namespace wind::TrayApp
