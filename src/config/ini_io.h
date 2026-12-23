// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// Win32 I/O for the live ini (paths, UTF-8, atomic read/write, the start-up pass): tests/test_ini_io.cpp.
// MUST be included AFTER <windows.h>. Shared by Wind.exe, WindTray.exe and WindConfig.exe.
#pragma once
#include <string>
#include <algorithm>
#include <map>
#include "ini_keys.h"
#include "ini_edit.h"
#include "actions.h"     // MigrateAppLists
#include "config.h"   // MigrateWheelMods (pure)
#include "config_path.h"   // UserDataDir
#include "tray_ipc.h"      // kIniWriteMutexName
namespace wind {
inline std::wstring WidenUtf8(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    if (n) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}
inline std::string NarrowUtf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    if (n) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
// REPLACE WINDOW (field 2026-10-07: tray slider drags reset the whole ini to defaults). The writers
// replace the ini atomically (WriteTextFileAtomic), but for a moment around each MoveFileEx the
// name refuses opens: measured on this rig, ~1% of reads during a burst of replaces failed with
// ERROR_ACCESS_DENIED (the replaced file is delete-pending), and a replace fails while a reader
// holds the file. A failed read used to look like an EMPTY or MISSING ini to every caller - the
// core's hot-reload then wrote the defaults over it (unbound zoom keys mid-zoom, onboarded=0, the
// setup at the next start). So reads and replaces retry through that window (sharing violations
// and access-denied on a file that exists) until a DEADLINE, not a count: a background process's
// Sleep(1) can last a whole 15.6 ms timer tick on Windows 11, so a count is no time bound. The core's
// tick thread reads with a short budget (it re-checks on its next poll anyway); the settings apps
// and the tray use the default.
inline bool TransientFileError(DWORD e) {
    return e == ERROR_SHARING_VIOLATION || e == ERROR_ACCESS_DENIED || e == ERROR_LOCK_VIOLATION;
}
// False when the file exists but could not be opened (locked, permissions) OR is missing; `out` is
// only written on success. Callers that must distinguish "missing" pre-check GetFileAttributesW.
inline bool ReadTextFileOk(const std::wstring& path, std::string& out, unsigned waitMs = 250) {
    const ULONGLONG deadline = GetTickCount64() + waitMs;
    for (;;) {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            if (TransientFileError(GetLastError()) && GetTickCount64() < deadline) { Sleep(1); continue; }
            return false;
        }
        std::string text;
        char buf[16384];
        DWORD got = 0;
        bool ok = true;
        while ((ok = ReadFile(h, buf, sizeof(buf), &got, nullptr) != 0) && got > 0) text.append(buf, got);
        CloseHandle(h);
        if (!ok) {
            if (GetTickCount64() < deadline) { Sleep(1); continue; }
            return false;
        }
        out.swap(text);
        return true;
    }
}
// For READ-MODIFY-WRITE of the live ini: true with the text, or with "" when the file is MISSING;
// false when it exists but stays unreadable. A caller that writes back must stop on false - an
// unreadable ini read as "" and written back with one key changed is every other setting lost.
inline bool ReadLiveIni(const std::wstring& path, std::string& out) {
    if (ReadTextFileOk(path, out)) return true;
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
    const DWORD e = GetLastError();
    if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) return false;
    out.clear();
    return true;
}
inline std::string ReadTextFile(const std::wstring& path) {
    std::string out;
    ReadTextFileOk(path, out);
    return out;
}
inline bool WriteTextFileAtomic(const std::wstring& path, const std::string& text) {
    // Per-process temp name: Wind.exe (tray switch) and WindConfig.exe both write magnifier.ini
    // through this path, and a shared "<ini>.tmp" would let their temp writes clobber each other.
    std::wstring tmp = path + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    // The write is CHECKED and flushed before the rename: on a full disk or a quota the temp comes
    // out short, and renaming it over the good file would replace the user's settings with a
    // fragment (MOVEFILE_WRITE_THROUGH covers the move, not the data). Any failure drops the temp
    // and leaves the old file untouched.
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool wrote = true;
    for (size_t off = 0; wrote && off < text.size();) {
        const DWORD want = (DWORD)(std::min)(text.size() - off, (size_t)(1u << 20));
        DWORD got = 0;
        wrote = WriteFile(h, text.data() + off, want, &got, nullptr) && got == want;
        off += got;
    }
    if (wrote) wrote = FlushFileBuffers(h) != 0;
    DWORD werr = GetLastError();
    if (!CloseHandle(h) && wrote) { wrote = false; werr = GetLastError(); }
    if (!wrote) {
        DeleteFileW(tmp.c_str());
        SetLastError(werr);
        return false;
    }
    // A reader holding the ini open makes the replace fail for a moment (see ReadTextFileOk).
    const ULONGLONG deadline = GetTickCount64() + 250;
    for (;;) {
        if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        const DWORD e = GetLastError();
        if (TransientFileError(e) && GetTickCount64() < deadline) { Sleep(1); continue; }
        DeleteFileW(tmp.c_str());
        SetLastError(e);
        return false;
    }
}
// Cross-process lock for read-modify-write of the live ini (review item 71). Settings, the tray flyout
// and the engine pick all read the ini, change a key and replace the file; two of them interleaving
// lost one write. A named mutex serialises them. A timeout proceeds unlocked (no worse than before);
// an abandoned mutex (a writer died holding it) is simply taken over.
class IniWriteLock {
public:
    explicit IniWriteLock(DWORD waitMs = 3000) {
        h_ = CreateMutexW(nullptr, FALSE, kIniWriteMutexName);
        if (h_) {
            const DWORD r = WaitForSingleObject(h_, waitMs);
            owned_ = (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED);
        }
    }
    ~IniWriteLock() {
        if (h_) { if (owned_) ReleaseMutex(h_); CloseHandle(h_); }
    }
    IniWriteLock(const IniWriteLock&) = delete;
    IniWriteLock& operator=(const IniWriteLock&) = delete;
private:
    HANDLE h_ = nullptr;
    bool owned_ = false;
};
enum class IniUpdate { Ok, Unreadable, WriteFailed };
// Locked read-modify-write of the live ini: sets every key in `kv`. Unreadable = the file exists but
// could not be read (nothing written); WriteFailed = the atomic replace failed. If `outText` is given
// it receives the new text on success.
inline IniUpdate UpdateIniKeys(const std::wstring& path, const std::map<std::string, std::string>& kv,
                               std::string* outText = nullptr) {
    IniWriteLock lock;
    std::string text;
    if (!ReadLiveIni(path, text)) return IniUpdate::Unreadable;
    for (const auto& e : kv) text = UpdateIniText(text, e.first, e.second);
    if (!WriteTextFileAtomic(path, text)) return IniUpdate::WriteFailed;
    if (outText) *outText = text;
    return IniUpdate::Ok;
}
// Sweep the temp files a killed process left behind (WriteTextFileAtomic's "<file>.ini.<pid>.tmp"):
// the installer force-kills WindConfig.exe and Wind can crash between the write and the rename.
// Looks in the ini's folder. A live writer's temp exists for milliseconds, so
// anything older than a minute that is not ours is litter.
inline void SweepStaleIniTmp(const std::wstring& iniPath) {
    size_t slash = iniPath.find_last_of(L"\\/");
    const std::wstring iniDir = (slash == std::wstring::npos) ? L"." : iniPath.substr(0, slash);
    FILETIME nowFt; GetSystemTimeAsFileTime(&nowFt);
    ULARGE_INTEGER now; now.LowPart = nowFt.dwLowDateTime; now.HighPart = nowFt.dwHighDateTime;
    const ULONGLONG minute = 60ULL * 10000000ULL;
    for (const std::wstring& dir : { iniDir }) {
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((dir + L"\\*.tmp").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            unsigned long pid = 0;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !ParseIniTmpName(fd.cFileName, pid)) continue;
            if (pid == GetCurrentProcessId()) continue;
            ULARGE_INTEGER w; w.LowPart = fd.ftLastWriteTime.dwLowDateTime; w.HighPart = fd.ftLastWriteTime.dwHighDateTime;
            if (now.QuadPart > w.QuadPart && now.QuadPart - w.QuadPart > minute)
                DeleteFileW((dir + L"\\" + fd.cFileName).c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
}
// The start-up pass over the live ini, before anything parses it. Creates the documented default file
// when there is none, runs the one-time migrations (wheel binds #318, Warmth scale, the app lists into
// Actions rules, the profile keys) and puts the session-only screen colour back to its defaults, unless
// session.keep marks a restart Wind triggered itself. An unreadable ini is left alone. The file is
// copied to <ini>.before-0.34 once, before the change that replaced profiles with Actions.
struct IniStartResult { bool migrated = false; bool wheelBlocked = false; bool kept = false; bool colourReset = false; };
// %LOCALAPPDATA%\Wind\session.keep: written by the host right before a restart Wind triggers itself
// (an engine change) so the next start keeps the session-only screen colour.
inline std::wstring SessionKeepPath() { return UserDataDir() + L"\\session.keep"; }
// %LOCALAPPDATA%\Wind\running.model: what the Wind process can run, written at its start. "live" =
// both engines are up, so any `model` applies on the config reload; "render" / "transform" = only
// that engine started (the other failed to init), so an engine change needs a relaunch. Read by the
// settings host and the tray to decide whether a `model` change restarts Wind.
inline std::wstring RunningModelPath() { return UserDataDir() + L"\\running.model"; }
// True when the running Wind applies a `model` change live (running.model says "live"). A stale
// file from a Wind that has exited also reads live, which is right: the next start loads the ini.
inline bool EngineSwitchesLive() {
    std::string s;
    if (!ReadTextFileOk(RunningModelPath(), s)) return false;
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ')) s.pop_back();
    return s == "live";
}

inline IniStartResult PrepareIniAtStart(const std::wstring& iniPath) {
    IniStartResult res;
    SweepStaleIniTmp(iniPath);
    const std::wstring keep = SessionKeepPath();
    res.kept = GetFileAttributesW(keep.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (res.kept) DeleteFileW(keep.c_str());
    IniWriteLock lock;
    std::string text;
    if (!ReadLiveIni(iniPath, text)) return res;
    if (GetFileAttributesW(iniPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        WriteTextFileAtomic(iniPath, DefaultIniText());
        return res;
    }
    const WheelMigration wheel = MigrateWheelMods(text);
    res.wheelBlocked = wheel.blocked;
    const std::string older = MigrateWarmScale(wheel.text, nullptr);
    const std::string migrated = DropProfileKeys(MigrateAppLists(older));
    if (migrated != older) {
        const std::wstring backup = iniPath + L".before-0.34";
        if (GetFileAttributesW(backup.c_str()) == INVALID_FILE_ATTRIBUTES && !WriteTextFileAtomic(backup, text))
            return res;   // no safety copy, no change: the next start tries again
    }
    res.migrated = migrated != text;
    const std::string out = res.kept ? migrated : ResetSessionKeys(migrated);
    res.colourReset = out != migrated;
    if (out != text) WriteTextFileAtomic(iniPath, out);
    return res;
}
}  // namespace wind
