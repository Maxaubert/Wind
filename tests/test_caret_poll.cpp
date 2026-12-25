// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include "doctest.h"
#include "caret_poll.h"
#include <initializer_list>
using namespace wind;

TEST_CASE("caret poll: fast while a key is recent, 500 ms past the key gate") {
    CHECK(CaretPollFast(0.0));      // also "no stamp and no hook": no information, stay fast
    CHECK(CaretPollFast(1000.0));
    CHECK(CaretPollFast(1500.0));
    CHECK_FALSE(CaretPollFast(1501.0));
    CHECK_FALSE(CaretPollFast(1e9));
}

TEST_CASE("caret poll: never stops while the caret is tracked, no timer otherwise") {
    CHECK(CaretPollMs(true, true, true) == 16u);
    CHECK(CaretPollMs(true, true, false) == 100u);
    for (bool fast : { false, true }) {
        CHECK(CaretPollMs(true, false, fast) == 0u);
        CHECK(CaretPollMs(false, true, fast) == 0u);
        CHECK(CaretPollMs(false, false, fast) == 0u);
    }
}

TEST_CASE("caret move hook: only zoomed, with the caret followed, near a key") {
    CHECK(CaretMoveHookWanted(true, true, true));
    CHECK_FALSE(CaretMoveHookWanted(true, true, false));
    CHECK_FALSE(CaretMoveHookWanted(true, false, true));
    CHECK_FALSE(CaretMoveHookWanted(false, true, true));
}

TEST_CASE("held focus: polls reuse it for one focus and window, at most a second") {
    CHECK(HeldFocusUsable(true, true, true, 0));
    CHECK(HeldFocusUsable(true, true, true, 999));
    CHECK_FALSE(HeldFocusUsable(true, true, true, 1000));
    CHECK_FALSE(HeldFocusUsable(false, true, true, 0));   // an event always looks again
    CHECK_FALSE(HeldFocusUsable(true, false, true, 0));
    CHECK_FALSE(HeldFocusUsable(true, true, false, 0));
}
