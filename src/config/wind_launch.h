// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// Launching Wind.exe, and "put the model back if the relaunch fails", shared by the tray
// (WindTray.exe) and the settings host (WindConfig.exe). Win32: MUST be included AFTER <windows.h>.
#pragma once
#include <shellapi.h>
#include <string>
#include "config_path.h"     // ExeDir
#include "ini_edit.h"        // UpdateIniText
#include "ini_io.h"     // IniWriteLock, ReadLiveIni, WriteTextFileAtomic, SessionKeepPath

namespace wind {

// session.keep tells the next Wind start to keep the screen colour (see PrepareIniAtStart).
// Written right before a restart Wind's own tools trigger, removed again when that restart fails.
inline void WriteSessionKeep() {
    HANDLE h = CreateFileW(SessionKeepPath().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
}
inline void ClearSessionKeep() { DeleteFileW(SessionKeepPath().c_str()); }

// Launch the Wind.exe next to this exe (never our own exe: this runs in WindTray and WindConfig).
// Launching while Wind is already running is how a restart works: the new instance finds the
// single-instance mutex held, sets the quit event and waits for the incumbent to exit cleanly. A
// shell launch, so the child gets an ordinary token. Returns ShellExecuteW's result (success is
// > 32), or 0 when Wind.exe is missing.
inline INT_PTR LaunchWindExe() {
    const std::wstring exe = ExeDir() + L"\\Wind.exe";
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) return 0;
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr,
                                                   ExeDir().c_str(), SW_SHOWNORMAL));
}

// A relaunch for a model change failed: keep "ini model == running model" by writing the old model
// back (an empty one means the key was unset, which reads as transform) and dropping session.keep.
// Re-reads the live ini, since another surface may have written since; `fallbackLive` (may be
// null) is used when that read fails.
inline void RevertModelAfterFailedRelaunch(const std::wstring& ini, const std::string& oldModel,
                                           const std::string* fallbackLive) {
    ClearSessionKeep();
    IniWriteLock iniLock;   // review item 71; a mutex, so a caller already holding it is fine
    std::string cur;
    if (!ReadLiveIni(ini, cur)) {
        if (!fallbackLive) return;
        cur = *fallbackLive;
    }
    WriteTextFileAtomic(ini, UpdateIniText(cur, "model", oldModel.empty() ? "transform" : oldModel));
}

}  // namespace wind
