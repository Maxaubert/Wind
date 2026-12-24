// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#pragma once
// Whether the WH_KEYBOARD_LL hook has anything to do (#660). Its mere existence stalls the system's
// input on every keystroke, so with no keyboard bind it is not installed. Pure;
// tests/test_kb_hook_policy.cpp.
#include "config.h"   // IsForbiddenBindVk
namespace wind {
// A VK the hook would track: in range and not forbidden.
inline bool IsHookableVk(int vk) { return vk > 0 && vk <= 255 && !IsForbiddenBindVk(vk); }
inline bool AnyHookableVk(const int* vks, int n) {
    for (int i = 0; i < n; ++i) if (IsHookableVk(vks[i])) return true;
    return false;
}
}  // namespace wind
