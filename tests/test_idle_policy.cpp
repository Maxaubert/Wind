// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include "doctest.h"
#include "idle_policy.h"
#include <initializer_list>
using namespace wind;

static IdleInputs Quiet() {
    IdleInputs in; in.mouseHook = true; in.wakeHandle = true; in.msSinceActive = 10000; return in;
}
static IdleInputs QuietPolled() {
    IdleInputs in = Quiet(); in.keyboardPolled = true; return in;
}
TEST_CASE("a quiet 1x loop with the hooks up may sleep (#71)") {
    CHECK(IdleWaitMs(Quiet()) == kIdleTimeoutMs);
}
TEST_CASE("a keyboard bind that must be polled shortens the sleep instead of ending it (#660)") {
    CHECK(IdleWaitMs(QuietPolled()) == kIdlePollMs);   // hook suspended/failed
    CHECK(kIdlePollMs != 0);
    CHECK(kIdlePollMs < kIdleTimeoutMs);   // the main loop tells the two waits apart by value
}
TEST_CASE("anything in flight keeps the loop ticking, polled keys or not (#71)") {
    for (const IdleInputs& base : { Quiet(), QuietPolled() }) {
        IdleInputs in = base; in.active = true;           CHECK(IdleWaitMs(in) == 0);
        in = base; in.anyHold = true;                     CHECK(IdleWaitMs(in) == 0);   // a held zoom bind
        in = base; in.wheelPending = true;                CHECK(IdleWaitMs(in) == 0);
        in = base; in.quickZoomPending = true;            CHECK(IdleWaitMs(in) == 0);
        in = base; in.settling = true;                    CHECK(IdleWaitMs(in) == 0);
    }
}
TEST_CASE("the first 500 ms after a zoom session run at full rate (#71)") {
    IdleInputs in = Quiet(); in.msSinceActive = 499;      CHECK(IdleWaitMs(in) == 0);
    in.msSinceActive = 500;                               CHECK(IdleWaitMs(in) == kIdleTimeoutMs);
    in = QuietPolled(); in.msSinceActive = 499;           CHECK(IdleWaitMs(in) == 0);
    in.msSinceActive = 500;                               CHECK(IdleWaitMs(in) == kIdlePollMs);
}
TEST_CASE("no sleeping when the mouse buttons are polled, or the wake handle is missing (#71)") {
    for (const IdleInputs& base : { Quiet(), QuietPolled() }) {
        IdleInputs in = base; in.mouseHook = false;       CHECK(IdleWaitMs(in) == 0);   // WIND_NOHOOK
        in = base; in.wakeHandle = false;                 CHECK(IdleWaitMs(in) == 0);   // never a WAIT_FAILED spin
    }
}
