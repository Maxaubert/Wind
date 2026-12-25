// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include "doctest.h"
#include "settle_policy.h"

using wind::SettleGate;
using wind::SettleInputs;

static int fullTicks(SettleGate& g, SettleInputs in, unsigned long long from, unsigned long long to) {
    int n = 0;
    for (unsigned long long t = from; t < to; t += 7) n += g.runTick(in, t) ? 1 : 0;
    return n;
}

TEST_CASE("settle: every tick runs for 250 ms after activity, then about 20 a second") {
    SettleGate g;
    CHECK(g.runTick({ true, true }, 1000));
    CHECK(fullTicks(g, { true, false }, 1007, 1250) == 35);
    const int quiet = fullTicks(g, { true, false }, 1260, 2260);
    CHECK(quiet >= 15);
    CHECK(quiet <= 21);
}

TEST_CASE("settle: activity runs a tick in the same pass and restarts the quiet time") {
    SettleGate g;
    g.runTick({ true, true }, 0);
    fullTicks(g, { true, false }, 7, 5000);
    CHECK(g.runTick({ true, true }, 5001));
    CHECK(g.runTick({ true, false }, 5008));
    CHECK(g.runTick({ true, false }, 5250));
}

TEST_CASE("settle: never where the view can move on its own") {
    SettleGate g;
    int n = 0;
    for (unsigned long long t = 0; t < 7000; t += 7) n += g.runTick({ false, false }, t) ? 1 : 0;
    CHECK(n == 1000);
    CHECK(g.runTick({ true, false }, 7001));   // becoming eligible starts the quiet time, not the skipping
}
