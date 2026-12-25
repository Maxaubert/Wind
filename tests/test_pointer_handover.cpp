// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include "doctest.h"
#include "pointer_handover.h"
#include "lock_detector.h"

using wind::PointerHandover;

TEST_CASE("hand-over: at zoom-in both pointers overlap for two ticks") {
    PointerHandover h;
    CHECK_FALSE(h.hideRealNow(1.01));
    CHECK_FALSE(h.hideRealNow(1.02));
    CHECK(h.hideRealNow(1.03));
    CHECK_FALSE(h.hideRealNow(1.01));   // the next session starts over
}

TEST_CASE("hand-over: a snap past the overlap level swaps at once") {
    PointerHandover h;
    CHECK(h.hideRealNow(2.0));
    CHECK_FALSE(h.hideRealNow(1.1));
    CHECK(h.hideRealNow(1.3));
}

TEST_CASE("hand-over: at zoom-out the sprite stays until the real pointer is back") {
    PointerHandover h;
    CHECK_FALSE(h.giveBackDone(true, 0));       // not leaving: nothing to end
    h.beginGiveBack(1000);
    CHECK(h.givingBack());
    CHECK_FALSE(h.giveBackDone(false, 1007));
    CHECK_FALSE(h.giveBackDone(true, 1014));
    CHECK_FALSE(h.giveBackDone(true, 1021));
    CHECK(h.giveBackDone(true, 1028));
    CHECK_FALSE(h.givingBack());
    CHECK_FALSE(h.giveBackDone(true, 1035));    // once
}

TEST_CASE("hand-over: a worker that never answers cannot keep the sprite") {
    PointerHandover h;
    h.beginGiveBack(1000);
    CHECK_FALSE(h.giveBackDone(false, 1499));
    CHECK(h.giveBackDone(false, 1500));
}

TEST_CASE("hand-over: a new zoom ends the give-back") {
    PointerHandover h;
    h.beginGiveBack(1000);
    CHECK_FALSE(h.hideRealNow(1.01));
    CHECK_FALSE(h.givingBack());
    h.beginGiveBack(2000);
    h.reset();
    CHECK_FALSE(h.givingBack());
}

TEST_CASE("edge push: a shown pointer stopped by a wide limit is not mouselook") {
    CHECK(wind::EdgePushIsFree(true, false, true));
    CHECK_FALSE(wind::EdgePushIsFree(true, false, false));   // hidden pointer: a game at the edge still locks
    CHECK_FALSE(wind::EdgePushIsFree(true, true, true));     // a game's small clip: still a lock
    CHECK_FALSE(wind::EdgePushIsFree(false, false, true));   // not at the limit
}

TEST_CASE("edge push: ignoring it keeps the detector free, a hidden pointer locks as before") {
    wind::LockDetector d;
    for (int i = 0; i < 60; ++i) d.update(false, wind::EdgePushIsFree(true, false, true) ? 0 : 30, 0);
    CHECK_FALSE(d.locked());
    for (int i = 0; i < 60; ++i) d.update(false, wind::EdgePushIsFree(true, false, false) ? 0 : 30, 0);
    CHECK(d.locked());
}
