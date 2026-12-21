// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// Which programs the Actions rules (src/config/actions.h) name are running. A process snapshot costs
// milliseconds, so it never runs on the tick thread: a worker takes one every 2 s, and only while some
// rule needs it.
#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <vector>
namespace wind {
class AppWatch {
public:
    ~AppWatch() { stop(); }
    // The exe names to look for. Scans at once when the list changes; an empty list parks the worker.
    void watch(const std::vector<std::string>& exes);
    // True when the answer changed since the last take; `running` then receives it.
    bool take(std::vector<std::string>& running);
    void stop();
private:
    static unsigned long __stdcall Run(void* self);
    void loop();
    std::mutex m_;
    std::vector<std::string> wanted_, running_;
    std::atomic<bool> changed_{ false }, quit_{ false };
    void* thread_ = nullptr;
    void* poke_ = nullptr;
};
}  // namespace wind
