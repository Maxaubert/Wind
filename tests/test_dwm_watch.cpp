// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include "doctest.h"
#include "dwm_watch.h"

using namespace wind;

TEST_CASE("a DWM restart is a new process id after a known one") {
    CHECK(DwmRestarted(100, 200) == true);
    CHECK(DwmRestarted(100, 100) == false);   // same process
    CHECK(DwmRestarted(0, 200) == false);     // first sighting, not a restart
    CHECK(DwmRestarted(100, 0) == false);     // down mid-restart: wait for the new one
}

TEST_CASE("the DWM process scan is skipped only while the window hint matches the known id") {
    CHECK(DwmScanNeeded(100, 100) == false);
    CHECK(DwmScanNeeded(100, 200) == true);   // restarted, or a foreign "Dwm" window
    CHECK(DwmScanNeeded(100, 0) == true);     // no such window
    CHECK(DwmScanNeeded(0, 100) == true);     // no known id yet
    CHECK(DwmScanNeeded(0, 0) == true);
}
