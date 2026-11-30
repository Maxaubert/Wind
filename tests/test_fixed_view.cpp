// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include "doctest.h"
#include <initializer_list>
#include "fixed_view.h"
#include "detached_view.h"
using namespace wind;

static const double kWall = 32000.0;   // kMaxSafeTxMagnitude in main.cpp

TEST_CASE("fixed view: the monitor centre at any level without a wall (#512)") {
    for (double lvl : { 1.0, 2.0, 9.3, 17.0, 30.0 }) {
        double cx, cy;
        FixedViewCentre(lvl, 3840, 2160, -1.0, cx, cy);
        CHECK(cx == doctest::Approx(1920)); CHECK(cy == doctest::Approx(1080));
        FixedViewCentre(lvl, 1707, 960, -1.0, cx, cy);
        CHECK(cx == doctest::Approx(853.5)); CHECK(cy == doctest::Approx(480));
    }
}

TEST_CASE("fixed view: the source rect is centred and inside the monitor (#512)") {
    for (double lvl : { 2.0, 9.3, 30.0 }) {
        double cx, cy;
        FixedViewCentre(lvl, 3840, 2160, -1.0, cx, cy);
        const MapResult r = DetachedMap(cx, cy, 100, 100, lvl, 3840, 2160);
        CHECK(r.srcLeft == doctest::Approx(1920 - 1920 / lvl));
        CHECK(r.srcTop == doctest::Approx(1080 - 1080 / lvl));
        CHECK(r.srcLeft >= 0); CHECK(r.srcLeft + 3840 / lvl <= 3840 + 1e-9);
    }
}

TEST_CASE("fixed view: clicks and the drawn cursor stay on the real pointer (#512)") {
    double cx, cy;
    FixedViewCentre(4.0, 3840, 2160, -1.0, cx, cy);
    const MapResult r = DetachedMap(cx, cy, 300, 2000, 4.0, 3840, 2160);
    CHECK(r.centerX == doctest::Approx(1920)); CHECK(r.centerY == doctest::Approx(1080));
    CHECK(r.clickDesktopX == 300); CHECK(r.clickDesktopY == 2000);
    CHECK(r.cursorScreenX == doctest::Approx((300 - 1440) * 4.0));   // off to the left: out of view
}

TEST_CASE("fixed view: the MPO wall moves the view up and left only above it (#512, #148)") {
    double cx, cy;
    // 3840 wide: srcLeft*L = 1920*(L-1) passes 32000 above ~17.67x; 2160 high: above ~30.6x.
    FixedViewCentre(17.0, 3840, 2160, kWall / 17.0, cx, cy);
    CHECK(cx == doctest::Approx(1920)); CHECK(cy == doctest::Approx(1080));
    FixedViewCentre(30.0, 3840, 2160, kWall / 30.0, cx, cy);
    const double hw = 3840 / 60.0;
    CHECK(cx == doctest::Approx(kWall / 30.0 + hw));
    CHECK(cx < 1920);
    CHECK((cx - hw) * 30.0 <= kWall + 1e-6);
    CHECK(cy == doctest::Approx(1080));   // Y stays under the wall at 30x
}

TEST_CASE("clamp view centre: keeps the view on the monitor (keyboard pan's rule)") {
    double cx = -50, cy = 5000;
    ClampViewCentre(cx, cy, 4.0, 3840, 2160, -1.0);
    CHECK(cx == doctest::Approx(480)); CHECK(cy == doctest::Approx(2160 - 270));
    cx = 3800; cy = 100;
    ClampViewCentre(cx, cy, 1.0, 3840, 2160, -1.0);
    CHECK(cx == doctest::Approx(1920)); CHECK(cy == doctest::Approx(1080));
}
