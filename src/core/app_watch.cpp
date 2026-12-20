// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include "app_watch.h"
#include "actions.h"   // SameExe
#include <windows.h>
#include <tlhelp32.h>
namespace wind {
static std::string Utf8(const wchar_t* w) {
    char buf[MAX_PATH * 3];
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, sizeof(buf), nullptr, nullptr);
    return n > 0 ? std::string(buf, n - 1) : std::string();
}
void AppWatch::watch(const std::vector<std::string>& exes) {
    {
        std::lock_guard<std::mutex> g(m_);
        if (exes == wanted_) return;
        wanted_ = exes;
    }
    if (!poke_) poke_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!poke_) return;
    if (!thread_) thread_ = CreateThread(nullptr, 0, Run, this, 0, nullptr);
    SetEvent(poke_);
}
bool AppWatch::take(std::vector<std::string>& running) {
    if (!changed_.load(std::memory_order_acquire)) return false;
    std::lock_guard<std::mutex> g(m_);
    changed_.store(false, std::memory_order_release);
    running = running_;
    return true;
}
void AppWatch::stop() {
    quit_ = true;
    if (poke_) SetEvent(poke_);
    if (thread_) { WaitForSingleObject(thread_, INFINITE); CloseHandle(thread_); thread_ = nullptr; }
    if (poke_) { CloseHandle(poke_); poke_ = nullptr; }
}
unsigned long __stdcall AppWatch::Run(void* self) { static_cast<AppWatch*>(self)->loop(); return 0; }
void AppWatch::loop() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    SetThreadDescription(GetCurrentThread(), L"Wind app watch");
    while (!quit_) {
        std::vector<std::string> wanted;
        { std::lock_guard<std::mutex> g(m_); wanted = wanted_; }
        std::vector<std::string> found;
        bool ok = true;
        if (!wanted.empty()) {
            HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            ok = snap != INVALID_HANDLE_VALUE;   // a failed snapshot is no answer: keep the last one
            if (ok) {
                std::vector<bool> hit(wanted.size(), false);
                PROCESSENTRY32W pe{}; pe.dwSize = sizeof(pe);
                for (BOOL more = Process32FirstW(snap, &pe); more; more = Process32NextW(snap, &pe)) {
                    const std::string exe = Utf8(pe.szExeFile);
                    for (size_t i = 0; i < wanted.size(); ++i) if (!hit[i] && SameExe(exe, wanted[i])) hit[i] = true;
                }
                CloseHandle(snap);
                for (size_t i = 0; i < wanted.size(); ++i) if (hit[i]) found.push_back(wanted[i]);
            }
        }
        if (ok) {
            std::lock_guard<std::mutex> g(m_);
            if (wanted == wanted_ && found != running_) {
                running_ = found;
                changed_.store(true, std::memory_order_release);   // the tick takes it; the idle loop ticks on its own timer
            }
        }
        WaitForSingleObject(poke_, wanted.empty() ? INFINITE : 2000);
    }
}
}  // namespace wind
