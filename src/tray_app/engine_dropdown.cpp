// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// The tray flyout's main-engine dropdown, the Win32 half (WindTray.exe, issue #315). The options,
// labels and the "does this pick change anything" rule are pure and unit-tested (flyout_tools.h).
//
// A pick writes `model`. A Wind with both engines up (running.model "live") applies it on the config
// reload, nothing else happens. One with a single engine left reads `model` once at launch, so then
// the pick also restarts the Wind core, with no prompt: launching Wind.exe again makes the new instance
// evict the running one through its single-instance handshake, and Wind then starts a fresh tray.
// session.keep is written first, so the screen colour survives that restart.
#include "tray_app.h"
#include "flyout_tools.h"
#include "logging.h"
#include "config_path.h"
#include "ini_io.h"
#include "wind_launch.h"   // WriteSessionKeep, LaunchWindExe, RevertModelAfterFailedRelaunch
#include "tray_items.h"     // IniValues
#include "ini_edit.h"
#include <string>

namespace wind { namespace TrayApp {

bool SetMainEngine(const std::wstring& ini, int picked, const std::map<std::string, std::string>& carry) {
    std::string oldModel;
    const char* value = Flyout::EngineValue(picked);
    {
        // The whole read-modify-write under the shared ini lock, so a Settings write cannot slip in
        // between and be lost (review item 71).
        wind::IniWriteLock lock;
        std::string live;
        if (!wind::ReadLiveIni(ini, live)) {
            wind::Log(wind::LogLevel::Warn, "tray", "engine pick: ini unreadable (err=%lu)", GetLastError());
            Notify(L"Wind", L"Could not change the engine (config file is locked).");
            return false;
        }
        const IniValues vals = wind::ReadIniValues(live);
        auto mi = vals.find(Flyout::kEngineKey);
        oldModel = mi == vals.end() ? std::string() : mi->second;
        for (const auto& kv : carry) live = wind::UpdateIniText(live, kv.first, kv.second);
        if (!Flyout::EnginePickChanges(Flyout::EngineIndex(oldModel), picked)) {
            if (!carry.empty()) wind::WriteTextFileAtomic(ini, live);
            return false;
        }
        if (!wind::WriteTextFileAtomic(ini, wind::UpdateIniText(live, Flyout::kEngineKey, value))) {
            wind::Log(wind::LogLevel::Warn, "tray", "engine pick: ini write failed (err=%lu)", GetLastError());
            Notify(L"Wind", L"Could not change the engine (config file is locked).");
            return false;
        }
    }
    if (wind::EngineSwitchesLive()) {
        wind::Log(wind::LogLevel::Info, "tray", "engine pick: model %s -> %s (applies live)",
                  oldModel.empty() ? "(unset)" : oldModel.c_str(), value);
        return true;
    }
    wind::Log(wind::LogLevel::Info, "tray", "engine pick: model %s -> %s (restarting Wind)",
              oldModel.empty() ? "(unset)" : oldModel.c_str(), value);

    wind::WriteSessionKeep();    // our own restart: keep the screen colour
    const INT_PTR rc = wind::LaunchWindExe();
    if (rc > 32) return true;

    // Keep "ini model == running model" (the same rule as the Settings restartFailed path): put the old value back and drop the marker.
    wind::Log(wind::LogLevel::Warn, "tray", "engine pick: relaunch FAILED (rc=%lld); reverting model",
              static_cast<long long>(rc));
    wind::RevertModelAfterFailedRelaunch(ini, oldModel, nullptr);
    Notify(L"Wind", L"Could not restart Wind; kept the current engine.");
    return false;
}

}}  // namespace wind::TrayApp
