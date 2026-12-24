// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include "doctest.h"
#include "kb_hook_policy.h"
using namespace wind;

// Slot order as InputRouter::anyKeyBind builds it: six zoom/recenter/Inspect keys, then four pan keys.
TEST_CASE("the keyboard hook is wanted only when a usable key is bound (#660)") {
    int vks[10] = {};
    CHECK_FALSE(AnyHookableVk(vks, 10));                      // mouse-only setup
    vks[0] = 0x70; CHECK(AnyHookableVk(vks, 10));             // a zoom key (F1)
    vks[0] = 0; vks[9] = 0x28; CHECK(AnyHookableVk(vks, 10)); // only the last pan key (Down)
    CHECK_FALSE(AnyHookableVk(vks, 9));
}
TEST_CASE("forbidden and out-of-range keys do not install the keyboard hook (#660)") {
    const int bad[] = { 0x01, 0x02, 0x08, 0x5B, 0x5C, -1, 256 };
    for (int vk : bad) { CAPTURE(vk); CHECK_FALSE(IsHookableVk(vk)); }
    CHECK_FALSE(AnyHookableVk(bad, 7));
    const int mixed[] = { 0x08, 0, 0x70 };
    CHECK(AnyHookableVk(mixed, 3));
}
