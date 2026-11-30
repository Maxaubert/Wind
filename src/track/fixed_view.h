// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#pragma once
// Where a detached view may sit (issue #276 keyboard pan, issue #512 anchor to centre).
// ClampViewCentre applies the MPO pan wall (#148/#242: the source left/top times the level must stay
// under the driver's 16-bit field) and then keeps the view inside the monitor. FixedViewCentre is the
// anchored view: the monitor centre, clamped the same way, so above ~17.7x on a 3840 px monitor with the
// wall armed it sits slightly up and left of true centre rather than writing past the wall.
// Pure; tests/test_fixed_view.cpp. Coordinates are monitor-local, like the cursor mapper's.
namespace wind {
// wall < 0: no wall. Otherwise the largest allowed source left/top (kMaxSafeTxMagnitude / level).
inline void ClampViewCentre(double& cx, double& cy, double level, int monW, int monH, double wall) {
    if (level < 1.0) level = 1.0;
    const double hw = monW / (2.0 * level), hh = monH / (2.0 * level);
    if (wall >= 0) { if (cx - hw > wall) cx = wall + hw; if (cy - hh > wall) cy = wall + hh; }
    cx = (cx < hw) ? hw : (cx > monW - hw ? monW - hw : cx);
    cy = (cy < hh) ? hh : (cy > monH - hh ? monH - hh : cy);
}

inline void FixedViewCentre(double level, int monW, int monH, double wall, double& cx, double& cy) {
    cx = monW / 2.0; cy = monH / 2.0;
    ClampViewCentre(cx, cy, level, monW, monH, wall);
}
}  // namespace wind
