// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#pragma once
namespace wind {
enum class ZoomDir { None, In, Out };

// Pure: given which side buttons are physically held, what should the zoom do.
// Both held is ambiguous, so freeze.
ZoomDir ResolveDirection(bool inHeld, bool outHeld);
// Zoom per wheel notch (x(1+step)) for a zoom-speed slider value (#285): the hold rate over 0.1 s.
double WheelNotchStep(double speed);

class ZoomController {
public:
    ZoomController(double minLevel, double maxLevel);
    void setDirection(ZoomDir d);
    ZoomDir direction() const { return dir_; }
    // Speed/acceleration profile (hot-reloadable; does NOT reset the level):
    //   inSpeed/outSpeed - per-direction rate multipliers (1.0 = base; both modes)
    //   smooth           - soft-start the zoom-IN while held (ease in up to the linear rate)
    //   accel            - smooth ease-in depth: in-rate starts at inSpeed/accel and climbs to
    //                      inSpeed (the linear cap, never exceeded); >1 (<=1 = no ease-in)
    //   rampSeconds      - seconds of continuous zoom-in to reach the linear rate (<=0 = instant)
    void setProfile(double inSpeed, double outSpeed, bool smooth, double accel, double rampSeconds);
    // Release ease-out time constant, seconds (0 = the old dead stop). Hot like setProfile.
    void setEaseOut(double tauSeconds) { rateTau_ = tauSeconds > 0.0 ? tauSeconds : 0.0; }
    void tick(double dtSeconds);   // ramp level multiplicatively toward bound
    double level() const { return level_; }
    void reset();                  // level=min, dir=None, held cleared
    void setLevel(double l);       // instant snap to a level (clamped to [min,max]); dir_ untouched
    // A new ceiling (maxLevel changed): the level and a wheel target clamp into it; a running glide,
    // ease-out or held direction carries on. A config reload uses this instead of a new controller.
    void setMaxLevel(double maxLevel);
    void stopGlide() { rate_ = 0.0; }   // end the ease-out now (issue #369: smooth-zoom release)
    // Scroll-wheel zoom (#285): move a TARGET level by x(1+step) per step (negative = out), clamped;
    // tick() glides the level to it. Steps stack on the target, so fast scrolling reads as one
    // continuous zoom. A held zoom direction takes over at once (the target is dropped).
    void stepTarget(int steps, double step);
    // The wheel at the user's zoom speeds: up uses inSpeed, down uses outSpeed (see WheelNotchStep).
    void wheelNotches(int steps);
    // How far a notch zooms relative to the hold speed (wheelZoomSpeed; 1 = a notch is 0.1 s of holding).
    void setWheelSpeed(double s) { wheelSpeed_ = s > 0.0 ? s : 1.0; }
    bool hasTarget() const { return target_ > 0.0; }
private:
    double minLevel_, maxLevel_;
    double level_;
    double target_ = 0.0;                      // wheel target level (0 = none)
    double wheelVel_ = 0.0;                    // wheel glide speed, log(level) per second
    ZoomDir dir_ = ZoomDir::None;
    double inSpeed_ = 1.0, outSpeed_ = 1.0;   // defaults reproduce today's behavior
    double wheelSpeed_ = 1.0;                  // wheel notch size relative to the hold speed
    bool   smooth_ = false;
    double accel_ = 3.0, rampSeconds_ = 0.6;
    double heldIn_ = 0.0;                      // continuous seconds zoom-in held (drives accel ramp)
    double rateTau_ = 0.045;                   // glide time constant (setEaseOut; 0 = dead stop)
    double rate_ = 0.0;                        // applied rate (signed doublings/s) - glides toward
                                               // the commanded rate so release EASES OUT instead of
                                               // stopping dead (the square-wave stop read as harsh)
};

// Result of one quick-zoom toggle: the level to snap to, and the (possibly updated) remembered level.
struct QuickZoomResult { double newLevel; double newStored; };
// Pure toggle arithmetic. cur = current level, stored = remembered level (0 = none yet), def = the
// configured default, maxLevel = ceiling. If zoomed (cur > 1.0): snap out to 1.0, remembering cur
// only when it is above 200% (cur > 2.0). If at 1.0: snap in to stored (or def if none), clamped to
// [1.0, maxLevel].
QuickZoomResult ApplyQuickZoom(double cur, double stored, double def, double maxLevel);
}
