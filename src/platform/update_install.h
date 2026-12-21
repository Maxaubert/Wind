// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// Updating Wind from inside the app (#655): download the release's installer, check it against the
// SHA-256 GitHub publishes for it, and run it in update mode. The decisions are pure and tested in
// update_check.*; this file is the Windows I/O around them (WinHTTP, BCrypt, ShellExecuteEx).
//
// The contract with Setup is permanent, because the running version starts the NEXT version's
// installer: Setup is started as `Wind-Setup-x64-<ver>.exe /UPDATE`, and update.pending (next to
// magnifier.ini) holds the version that was asked for. After the restart WindTray reads it and opens
// Settings on how it went (wind::PendingOutcome). See docs/architecture/09 and 11.
#pragma once
#include "update_check.h"
#include <atomic>
#include <functional>
#include <string>

namespace wind {

std::wstring UpdateDir();           // <ini folder>\update: downloaded installers
std::wstring UpdatePendingPath();   // <ini folder>\update.pending
std::wstring InstallerPathFor(const std::string& tag);   // UpdateDir()\Wind-Setup-x64-<tag without v>.exe

enum class DownloadResult { Ok, Cancelled, NetError, Mismatch, DiskError };
// Downloads r's installer to `dest` (through dest + ".part"). Only a release that passes CanInstall
// is fetched. Checks size and SHA-256 before the file gets its real name; a file already at `dest` that
// matches is kept as it is. `progress` gets (bytes so far, total) every few hundred KB.
DownloadResult DownloadInstaller(const ReleaseInfo& r, bool allowAlpha, const std::wstring& dest, const std::atomic<bool>& cancel,
                                 const std::function<void(long long, long long)>& progress);

// SHA-256 of a whole file as lowercase hex. False when it cannot be read.
bool FileSha256(const std::wstring& path, std::string& hex);

enum class LaunchResult { Started, Refused, Mismatch, Failed };
// Runs the downloaded installer with /UPDATE (one admin prompt). The file is opened so nobody can write
// or replace it, checked against `sha256` from that open handle, and only then started, so it cannot be
// swapped between the check and the start. Writes update.pending first and removes it again when the
// installer did not start (Refused: the admin prompt was answered No).
LaunchResult StartInstaller(const std::wstring& path, const std::string& sha256, const std::string& version);

// update.pending, read and removed. Empty when there is none.
std::string TakePendingUpdate();
// Removes downloaded installers (after an update, or when a newer release replaces one).
void ClearDownloadedInstallers();

}  // namespace wind
