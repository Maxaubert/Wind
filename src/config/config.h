// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#pragma once
#include <string>
namespace wind {
struct Config {
    int    zoomInButton     = 0;     // 1 = XBUTTON1 (back), 2 = XBUTTON2 (forward), 3 = left, 4 = right,
                                     // 5 = middle click (3-5 need a modifier, #285); 0 = unbound
    int    zoomOutButton    = 0;     // shipped unbound - onboarding captures the user's choice
    // Keyboard hold-to-zoom (Virtual-Key codes; 0 = unbound). Polled via GetAsyncKeyState and
    // OR-combined with the mouse side-buttons, so the app is usable without side-buttons.
    int    zoomInVk         = 0;     // shipped unbound (0); onboarding captures the user's choice
    int    zoomOutVk        = 0;
    // Optional alternate binding (one per direction), OR-combined with the primary so a user can
    // have e.g. a mouse side-button AND a keyboard fallback. The alternate slot is symmetric with
    // the primary: it can hold either a side-button (zoomInButton2/zoomOutButton2) or a key
    // (zoomInVk2/zoomOutVk2 + mods). 0 = unbound. Note: only two physical side-buttons exist, so a
    // side-button here is only usable when a primary slot holds a key.
    int    zoomInButton2    = 0;
    int    zoomOutButton2   = 0;
    int    zoomInVk2        = 0;
    int    zoomOutVk2       = 0;
    // Optional modifier mask for each VK binding (bit 1=Ctrl, 2=Alt, 4=Shift, 8=Win). 0 = no
    // modifiers required (the key fires regardless of what else is held). When non-zero, the core
    // additionally checks that all the listed modifiers are currently down (extra modifiers do not
    // disqualify, matching standard hotkey behavior).
    int    zoomInMods       = 0;
    int    zoomOutMods      = 0;
    int    zoomInMods2      = 0;
    int    zoomOutMods2     = 0;
    // Modifier mask per BUTTON binding (same bits). Required for left/right/middle click (button
    // 3/4/5, #285; never Ctrl or Shift alone), optional for the side buttons. 0 = none.
    int    zoomInButtonMods   = 0;
    int    zoomOutButtonMods  = 0;
    int    zoomInButton2Mods  = 0;
    int    zoomOutButton2Mods = 0;
    // Scroll-wheel zoom (#285): the modifiers that make the wheel zoom (0 = off; never Shift alone,
    // Ctrl alone is fine, #295). Its speed follows zoomInSpeed/zoomOutSpeed.
    int    zoomWheelMods    = 0;
    // Wheel up / down as ZOOM binds (#318): button code 6 = wheel up, 7 = wheel down in any of the
    // four zoom button slots (zoomInButton, zoomInButton2, zoomOutButton, zoomOutButton2 + their
    // Mods). One wheel notch zooms one step; the notch is swallowed only with the mods held.
    // zoomWheelMods above is the LEGACY form: MigrateWheelMods moves it into free slots once.
    // Extra-key switches (#318, per profile, default 1). 0 = the key is not bound, not swallowed and
    // not registered with RegisterHotKey; the binding itself stays in the ini (the UI shows it dimmed).
    // ParseConfig zeroes the matching *Vk/*Mods fields when a switch is 0, so every consumer is gated.
    int    panKeysOn        = 1;     // the four keyboard pan binds
    int    hideCursorOn     = 1;     // hideCursorVk
    int    cursorLockOn     = 1;     // cursorLockVk (Inspect mode)
    int    fixedViewOn      = 1;     // fixedViewVk (Anchor to centre, #512)
    int    recenterVk       = 0;     // VK code; 0 = unbound. Tap to recenter the lens on the cursor.
    int    recenterMods     = 0;     // its modifiers (#307: every bind takes 0-4 modifiers + one key)
    int    cursorLockVk     = 0;     // VK code; 0 = unbound. Tap to toggle Inspect mode (cursor lock)
    int    cursorLockMods   = 0;     // its modifiers (#307)
    // Keyboard panning (#287): hold/tap to move the zoomed view; swallowed only while zoomed.
    // UNBOUND by default (#307, owner): users turn it on by setting keys (Ctrl+Alt+arrows = mods 3,
    // like Windows Magnifier). mods: bit 1 Ctrl, 2 Alt, 4 Shift, 8 Win.
    int    panLeftVk = 0, panLeftMods = 0, panRightVk = 0, panRightMods = 0;
    int    panUpVk   = 0, panUpMods   = 0, panDownVk  = 0, panDownMods  = 0;
                                     // while zoomed. Swallowed system-wide like recenterVk (VK only,
                                     // no modifier - the keyboard hook swallows the bare key).
    // Hotkey to toggle the magnified cursor's visibility while zoomed. Edge-detected in the tick
    // loop and flips a runtime-only bool (NEVER written back to the ini), so pressing it does not
    // trigger the config hot-reload and the zoom level is preserved. 0 = unbound. Modifier mask
    // uses the same bit layout as the zoom combos.
    int    hideCursorVk     = 0;
    int    hideCursorMods   = 0;
    // Hotkey to anchor the zoomed view to the session monitor's centre (#512, "Anchor to centre"):
    // toggles a runtime-only bool like hideCursorVk (never written to the ini). While anchored the
    // view ignores the pointer, mouselook, tracking and pan keys; the pointer itself stays free.
    int    fixedViewVk      = 0;
    int    fixedViewMods    = 0;
    double maxLevel         = 30.0;  // how FAR you can zoom (does not affect zoom SPEED)
    // --- Zoom experience (see docs/specs/2026-05-26-configurable-zoom-design.md) ---
    // Per-direction rate multipliers (1.0 = default speed); apply in BOTH linear and smooth modes.
    // Speed is independent of maxLevel (a fixed doublings/sec base inside ZoomController).
    double zoomInSpeed  = 1.75;      // 0.25-4.0
    double zoomOutSpeed = 1.75;      // 0.25-4.0
    double wheelZoomSpeed = 0.6;     // 0.1-3: how far a wheel notch zooms, relative to the hold speed (as on the Mac)
    int    zoomTrace    = 0;         // 1 = log a zoom-in/zoom-out timeline per zoom (#310, diagnostics)
    // Hitch recorder (#361): log every long zoomed frame with its classified cause, plus a
    // per-minute summary. On by default: the record costs ~0.5 us per tick and logs nothing on a
    // smooth frame. hitchThresholdPct: a frame longer than this % of the refresh interval counts.
    int    hitchLog     = 1;
    int    hitchThresholdPct = 150;
    double panSpeed     = 1.0;       // 0.25-4.0; 1.0 = up to 1.25 screens per second; slower at low zoom (smooth curve, KeyPan)
    // Smooth zoom: 0 = linear/constant; 1 = zoom-IN soft-starts (eases up to linear). Shipped on.
    int    smoothZoom = 1;
    // Smooth ease-in depth: zoom-in starts at zoomInSpeed/smoothZoomAccel and climbs to zoomInSpeed
    // (the linear rate, never exceeded). Bigger = slower start. >1 (1 = no ease-in). 1.0-8.0.
    double smoothZoomAccel = 3.0;
    // Seconds of continuous holding to reach the linear rate. 0.1-3.0.
    double smoothZoomRamp = 0.6;
    // Release ease-out (2026-08-28, hot): the applied zoom rate glides to a stop over roughly
    // 3x this time constant instead of freezing the instant the button lifts (the square-wave
    // stop read as harsh). ~45ms tau = ~150ms felt glide; the default 115 (owner pick, #508) is a
    // longer coast. 0 = off (the old dead stop).
    int zoomEaseOutMs = 115;
    // Present sync while zoomed (render engine): 1 = vsync (Present sync-interval 1, locked to
    // the display refresh); 0 = no vsync (Present 0), with the loop paced by the timer instead.
    int    vsync            = 1;
    // Zoomed-loop pacing. 0 (default) = plain vsync Present(1,0); measured fewer stutters in
    // general (desktop + games), and it doesn't slip toward half-rate under a heavy fullscreen
    // game the way DwmFlush can. 1 = present immediately then DwmFlush() to align 1:1 with DWM's
    // composition (overrides vsync while zoomed). Hot-reloadable.
    int    dwmFlush         = 0;
    int    diagnostics      = 0;     // 1 = log frame-timing as "diag" lines in wind-core.log

    // --- Model selection ----------------------------------------------------
    // Which magnification model runs. "transform" (DEFAULT) = the DWM fullscreen-transform model
    // (MagSetFullscreenTransform, no Magnify.exe) - revived for issue #148: it magnifies inside
    // the compositor with zero app presents, the only path that stays smooth while a heavy game
    // renders. "render" = the DXGI capture + D3D11 overlay. Missing or unknown values, including
    // the retired "hybrid" (Auto, removed as an option in #508) and "magnify", fall back to
    // "transform" (the UI schema, the tray dropdown and new-profile seeding agree - keep them in
    // sync). Applied live (engine_pick.h).
    std::string model = "transform";
    // DORMANT since #508 (Auto removed; read by the hybrid pick only, kept until that code goes).
    // Auto/hybrid exclusion list: exe names (comma-separated, case-insensitive) that must NEVER
    // get the transform engine, even when they are fullscreen and borderless. Fullscreen browser
    // video looks exactly like a game to the foreground test, but it wants the render engine (a
    // constant-size cursor and desktop-style behaviour); the transform path is there for games.
    // Empty string = exclude nothing.
    std::string transformExclude =
        "zen.exe,firefox.exe,chrome.exe,msedge.exe,brave.exe,opera.exe,opera_gx.exe,vivaldi.exe";
    // PER-WINDOW-TYPE ENGINE SELECTION. Each takes auto|transform|render; "auto" is the historical
    // automatic pick, so an untouched install behaves exactly as before. Categories are classified
    // in ClassifyWindow (engine_pick.h) from signals read per tick. Hot-reloadable.
    //   game    - borderless and covering the monitor (games, F11 video)
    //   acrylic - the window declares a DWM system backdrop (Mica/acrylic/tabbed). Only catches
    //             windows that OPT IN: most report DWMSBT_AUTO, and third-party blur is invisible
    //             here, so this bucket is a subset of what "looks like acrylic" on screen.
    //   desktop - the shell desktop (Win+D, Progman)
    //   other   - everything else
    std::string engineGame    = "auto";
    std::string engineAcrylic = "auto";
    std::string engineDesktop = "auto";
    std::string engineOther   = "auto";
    // Exes that must NEVER get the render engine - the manual counterpart to transformExclude, for
    // DRM/protected apps whose capture comes back black. The automatic display-affinity probe
    // catches most of these; this list is the escape hatch for the ones it misses. Empty = none.
    std::string renderExclude = "";
    // Keyboard-hook suspension (issue #156). A WH_KEYBOARD_LL hook makes Windows' input thread hand
    // every keystroke to us and WAIT for the reply before delivering anything else - including mouse
    // movement to the foreground app. Holding a key auto-repeats ~30x/s, so it stalls the mouse
    // stream that often: the "panning is smooth until I hold a key" stutter. Suspending the hook
    // over the affected app removes the stall completely; the cost is that the app then also sees
    // the zoom key (which was ALREADY true for raw-input games, where swallowing never worked).
    //
    // Empty by default, so out of the box the hook stays installed and keys are swallowed
    // everywhere, exactly as before. Named apps only (no blanket "all games" switch): the trade is
    // per app, and applying it to everything fullscreen would silently stop swallowing in apps the
    // user never considered. Exe names, comma-separated, case-insensitive, matched whenever one is
    // foreground - fullscreen or windowed, since the user named it explicitly.
    std::string noSwallowApps = "";
    // lockApps (issue #221, hot): exe names whose sessions run the LOCKED regime outright while
    // they are foreground - raw-mickey panning from the first tick, detector bypassed. The
    // deterministic answer for pointer-warping mouselook games (DOOM The Dark Ages) where any
    // detection heuristic still lets a moment of recentering through. Comma-separated,
    // case-insensitive, exact exe name match (IsExeInList), same shape as noSwallowApps.
    std::string lockApps = "";
    // Transform-model-only knobs (ignored by the other models):
    int fastPan     = 1;  // 1 = pan via the private SetMagnificationDesktopMagnification channel
                          //     (sub-pixel); falls back to the public API automatically if unavailable.
    int smoothPan   = 0;  // 1 = hold the display composited while zoomed (1px pin) so flip-model games
                          //     do not stutter while panning, at a capped frame rate while zoomed.
    // Transform engine on the desktop (issue #185, hot): 1 (DEFAULT since issue #271, owner
    // decision 2026-09-28) = hybrid picks the transform on the DESKTOP too, not just games, WHEN
    // the input transform is verified available (UIAccess, which every install gets since the
    // per-PC signing of #261). Without it the desktop still falls back to render. 0 = desktop on
    // render. Not in the ini template or the Settings UI, so the default reaches existing
    // installs; only an explicit desktopTransform=0 keeps render.
    int desktopTransform = 1;
    // Z-band switching for the Inspect crosshair (issue #269, restart): 1 = the crosshair window
    // lives in band 16 (above taskbar thumbnails, Start, tray flyouts) and drops to the low window
    // only while the foreground sits above band 16 (the Snipping Tool overlay, band 17). Needs
    // UIAccess; 0 = one window in zorderBand. The transform engine's pointer itself is DWM's
    // (native cursor, issue #369) and is always above every band, so this only moves the crosshair.
    int cursorBandAuto = 1;
    // Tracking modes (issue #276, hot). The view can follow the text caret and keyboard focus;
    // the pointer is never moved by tracking. Caret on by default, focus off.
    int trackCaret = 1;
    int trackFocus = 0;
    // Java apps (IntelliJ, PyCharm, ...): read their caret through the Java Access Bridge (#281). 0 =
    // the bridge DLL is never loaded into Wind (#515: a crash entering a Java app with NVDA running).
    int trackJava = 1;
    int trackAlign = 0;      // caret + focus: 0 = centred, 1 = within the edges
    int mouseAlign = 0;      // mouse: 0 = centred (today), 1 = within the edges (phase 2)
    int trackGlideMs = 200;  // glide time to 95% of the distance (field pick 2026-09-29, spring)
    int trackMarginPct = 15; // within-edges margin, % of the view on each side
    int mouseMarginPct = 0;  // mouse edge mode (mouseAlign=1): how close to the view edge the pointer may go
    int trackLog = 0;        // hidden: log every resolved caret/focus event with its source
    // Input-transform publish decimation (issue #189, hot): publish every Nth CHANGED tick during
    // motion (1 = every tick, the pre-#189 behavior), with a guaranteed publish the moment motion
    // rests - so hover hit-testing is exact whenever the view is still, and stale by at most
    // ~N ticks of pan mid-gesture. Cuts the per-tick DWM message rate during ramps/pans.
    int ixDecimate = 4;
    // Magnification sampling mode (applied once per transform session).
    //   1 = EXPERIMENTAL opt-in (issue #227): the edge-preserving smooth filter behind native
    //       Magnifier's "smooth edges of images and text". This is the WHOLE gap to WM's
    //       image and cursor quality - the pointer grows naturally with the zoom and stays
    //       crisp instead of pixelated. The 2026-08-13 dwmcore crash (two first-try repros
    //       over browser Mica/acrylic at high zoom) did NOT reproduce on 2026-08-22: full
    //       stress suite (20x over heavy acrylic, zoom storms) + 3 rounds of max-zoom hard
    //       pans over real Edge Mica/Settings, dwm PID unchanged. If dwm crashes return in
    //       the field, this flag is the first suspect - drop the user to 0 and re-bisect.
    //       KNOWN TRADE (field-settled 2026-08-22): during LEVEL ramps the filter
    //       re-interpolates every edge per scale step - a slight shimmer nearest does not
    //       have. Not our geometry/cadence/coherence (all instrumented and ruled out); WM
    //       shows the same artifact character under its notchy ease. A nearest-during-ramp
    //       hotswap was field-rejected: the filters disagree about sub-pixel phase, so every
    //       swap shifted the image 1-2px even with the source snapped to integers.
    //   0 = NEAREST: blocky magnification, but shimmer-free ramps and immune to the dwmcore
    //       crash class above. The either/or is the user's; no dynamic switching.
    //   2..4 = undocumented modes the kernel accepts and round-trips. FIELD-TESTED 2026-08-13:
    //       all three render IDENTICALLY to nearest, i.e. they are aliases, not cheaper filters.
    //       Mode 1 is the only real smooth path. Do not re-test these hoping for a middle
    //       ground - there isn't one on this Windows build. ParseConfig folds 2..4 (and any
    //       other value) to 0, so the MPO sampling guard sees them as nearest.
    //   -1 = leave whatever DWM currently has alone.
    // The state is global to DWM and resets when DWM restarts, which is why smoothing appeared
    // to come and go between builds; it is re-applied per magnification context. KNOWN
    // INTERACTION: the 1px warm pulse (txWarmMode=1) puts the view 1px off-true on rest ticks;
    // nearest masks that as sub-block noise, smoothing can render it as visible shaking.
    int txSamplingMode = 0;   // nearest (owner pick 2026-10-24, #510)
    // MPO buster (issue #191, hot): 1 (default) = during transform GAME sessions on MPO-ENABLED
    // machines, show a fullscreen alpha-1 click-through ghost that demotes the game off its
    // hardware overlay plane - off the plane there is no 16-bit translation field to overflow,
    // so the #148 corner TDR cannot fire and the pan walls LIFT (full zoom range, no registry
    // edit). Fail-closed: the walls lift only while the ghost is verifiably shown + settled.
    // 0 = walls-only (the pre-#191 fence behavior). No effect when MPO is off.
    int mpoBuster = 1;
    // WARM-KEEPING (pan-start hitch, field-shipped 2026-08-27, hot). At rest Wind stops writing
    // entirely and DWM lets its magnification RE-RENDER path go cold: the first movement after ANY
    // pause hitches (worst at a side-to-side reversal, where the hand passes through zero), then
    // panning is smooth again. From the per-tick trace (txTrace) of a real session:
    //     prev tick: dt= 7.50ms  warm=1              <- resting, panel at full rate
    //     this tick: dt=25.01ms  wrote=1 changed=1   <- the FIRST REAL pan write
    // DWM kept compositing at 143Hz through the rest and still paid ~25ms the moment the magnified
    // SOURCE REGION actually moved, so only a real change to the sampled region keeps it warm. The
    // measurements and the channels that do NOT work are in src/transform/tx_warm.h.
    //   0 = off (no warm-keeping)
    //   1 = 1px translation pulse (shipped). The cost is honest and known: the view sits 1px off
    //       the truth for one tick per pulse. It is shipped anyway because the hitch it removes is
    //       worse; 0 turns it off for anyone who disagrees.
    // Only views Wind writes itself are warmed (locked mouselook, Inspect); while DWM centres the
    // view there is nothing to warm, and a free pointer's detached view (caret, focus, keyboard
    // pan) is not warmed either (078adb1). Any value above 1 reads as 1.
    int txWarmMode = 1;
    // WARM CADENCE (issue #246, hot). Every warm write is a real source-rect change, so DWM
    // re-renders the whole magnified screen for it: per-tick warming made a zoomed session
    // sitting STILL cost dwm.exe 16% GPU on this rig (tools/gpu_ab.ps1, controlled solid target)
    // where native Magnifier at rest costs 0.2%, and that was the entire GPU gap the field saw -
    // panning costs both about the same (Wind 16%, native 12%). So the warm write is a PULSE on
    // this cadence: one 1px displacement and its return per period, nothing in between. 0 = every
    // tick (the 2026-08-27 behaviour). The pure gate is WarmAction (src/transform/tx_warm.h).
    // Rest cost measured per cadence (same rig, dwm.exe 3D %): every tick 9-16, 48Hz 10.1,
    // 24Hz 8.3, 12Hz 4.6, 6Hz 2.4, off 0.0 - roughly 0.2% per re-render/s. The pan-start hitch
    // does NOT reproduce on the desktop at any cadence (tools/warm_cadence_sweep.ps1: wake-write
    // dt 7-13ms even with warming off), so the cadence floor is a GAME verdict: 12 is the
    // provisional default pending the field test in DOOM (12 -> 6 -> 24 if the hitch returns).
    int txWarmHz = 12;
    // Resting magnification level between sessions. 1.0 = TRUE identity (default).
    // >1.0 keeps DWM in fullscreen-magnification mode even while Wind is idle, which is the one
    // structural difference left against native Magnifier: native runs with magnification active
    // the whole time, so DWM never hands the game a hardware overlay plane in the first place.
    // Wind zooms on demand and is therefore always racing a plane that has ALREADY been assigned,
    // which it loses ~1 session in 3 (tools/plane_race_probe.ps1). A value like 1.0001 is
    // visually identity but is NOT 1.0 to DWM.
    // COST, measured in issue #148 and not to be forgotten: a live magnification-aware compositor
    // taxes every cursor visibility/shape change any app makes (13-24 spike frames per
    // middle-click test with Wind merely running), and it denies the game independent flip for
    // the whole time Wind is up. Diagnostic knob; ships at 1.0.
    double txRestLevel = 1.0;
    // Per-tick transform trace (diagnostic, hot). 1 = while zoomed, record every tick into a ring
    // buffer and dump it to %LOCALAPPDATA%\Wind\logs\txtrace-<stamp>.csv at session end.
    // WHY THIS EXISTS: every external probe that tried to attribute a stall - "did Wind stop
    // feeding DWM, or did DWM stall while being fed?" - was starved by the very load it measured
    // and reported zero writes that Wind's own loop log contradicted. Only Wind can answer it.
    int txTrace = 0;
    // LAUNCH QUIESCE master switch (issue #247). 1 (shipped) = when a freshly launched (<60s)
    // process takes over as a borderless cover, transform writes, the input transform and the
    // weld are held ~1.5s so DWM can digest the takeover; that hold is what stops the dwmcore
    // APPCRASH of #187 (RDR2 launching under a live 20x ramp). 0 = never arm it, and release
    // any hold already in flight on the next tick (hot). The trigger is shape + process age and
    // cannot tell a launching game from an ordinary app going fullscreen inside its first
    // minute (Apple TV, #247), so 0 exists to test the cost of the hold against the risk it
    // buys. Off means the #187 crash class is unguarded: field-test with it, do not ship it.
    int launchQuiesce = 1;
    // Locked-regime pan speed (2026-08-28, hot). 1 (DEFAULT) = pan at the TRUE desktop cursor
    // speed, LEARNED from the OS itself: free-cursor ticks record the raw-in -> cursor-out ratio
    // per speed (src/cursor/gain_learner.h) and locked sessions replay it - slider, acceleration curve,
    // polling rate and every undocumented constant included, nothing to tune. Modelling this
    // pipeline (per-packet Windows-ballistics cooking, since removed; Inspect now replays the
    // learned gain too) was tried twice and missed both ways, because WM_INPUT coalescing wrecks any
    // per-packet speed estimate. 0 = raw mickeys x cursorSensitivity (the historical behavior,
    // measurably slower than the desktop cursor).
    int lockedBallistics = 1;
    // Left/top edge cursor-shape flicker (field 2026-08-28, DOOM and KCD, recorded with the old
    // welded pointer; the real pointer can still rest there): when the pointer rests ON the
    // outermost pixel column, the cursor shape flip-flops between the game's cursor and the
    // system arrow (captured: hCursor 0x67910FD3 <-> 0x10003 pinned at (0,y)) - the outermost
    // pixel is contested by shell edge zones and third-party edge hooks. Two weld-side fixes
    // failed: an inset target alone cannot hold (the hand re-pins the pointer past the deduped
    // weld), and re-asserting the weld per tick fights the hand everywhere (field-rejected hard).
    // So the OS does it instead: while a transform session is zoomed, a ClipCursor 1px inside the
    // monitor's LEFT and TOP edges keeps the pointer off the contested pixels with ZERO writes (right
    // and bottom stay open, 2026-10-16, so the cursor can leave the screen there as at 1x). Snapshot-and-restore
    // (this rig has a permanent external work-area clip that a nullptr release would destroy),
    // intersected with whatever clip already exists, and never fighting a TIGHTER clip (a game
    // confine, Inspect's 1px freeze). 0 = off (hot).
    int edgeClip = 1;
    // MPO nearest guard (issue #369, src/transform/mpo_guard.h): 1 (DEFAULT, field-tested 2026-10-07) =
    // nearest sampling is allowed on an MPO-on boot, with an invisible colour effect while zoomed
    // so DWM composes the desktop itself (no plane, no 16-bit overflow). 0 = nearest on MPO boots
    // is turned into smooth as before. The pan walls stay armed either way. Hot: read on every
    // config load (EffectiveSamplingMode).
    int mpoNearestGuard = 1;
    // Mouse tracking (Settings > View, issues #369, #463; src/transform/native_cursor.h). Transform
    // engine only. 0 = Wind: Wind writes every view and hides the real pointer, drawing its shape
    // in a sprite welded to the view (the pre-#369 session). 1 (DEFAULT, owner pick 2026-10-24,
    // #508) = Native: DWM's own magnified pointer and DWM's centring, as Windows Magnifier does.
    // Read at zoom-in (hot for the next session).
    int txNativeCursor = 1;
    // Smooth-zoom ladder (issue #369, src/transform/zoom_ladder.h): with smooth sampling, zoom only through
    // levels where DWM's per-frame scratch rounding predicts under 1 px of movement (the zoom shake:
    // 11 px p95 -> 0.7 px measured at 10-25x). 0 = off (hot).
    int txSmoothLadder = 1;
    // Smooth high-zoom steps (issue #429, RampStepHeld in src/transform/zoom_ladder.h): with smooth sampling
    // and DWM centring, above txRampMinFrom the level only changes in steps of at least
    // txRampMinStep per mille. About 1 % of level changes show one frame half a source pixel off
    // (inside DWM, with or without the nudge), so fewer changes mean fewer jumps: per slow 1x-50x
    // zoom about 3-5 at 0, 1-2 at 10-15, none at 20. Field 2026-10-10: 20 made the top of a slow
    // zoom move in visibly coarse steps, rejected; fine steps win. 0 = off (DEFAULT, hot).
    int txRampMinStep = 0;
    double txRampMinFrom = 12.0;
    int mpoGuardTest = 0;   // diagnostic: apply the MPO guard effect even on an MPO-off boot (hot)
    int mpoGuard = 1;       // diagnostic: 0 = never apply the guard effect (A/B on an MPO boot; hot)
    int mpoGuardLiftWall = 1;   // no pan walls / write clamp / ghost while the session is plane-free (hot)
    int magInputTransform = 1; // publish MagSetInputTransform while zoomed (hot; needs UIAccess).
                          //     1 (DEFAULT) = the visual source rect per change - native-
                          //     Magnifier parity, THE fix for the pointer-framework hover dead
                          //     zones (field-verified 4x-20x; POINTER-HITTEST-FINDINGS.md).
                          //     Diagnostics: 0 = off, 2 = enabled identity - BOTH measured to
                          //     reproduce the dead zones; never ship either.
    // EDGE SAMPLING MARGIN, source px. Keeps the magnified source rect this many texels inside
    // the desktop texture on the LEFT/TOP as well as the right/bottom. At source origin exactly 0
    // DWM's NEAREST path resolves the outermost destination columns below texel 0 and fills them
    // with an undefined light-grey border: the vertical line down the left edge (and its
    // horizontal twin along the top) once the view is parked against that boundary. Native
    // Magnifier is smooth-sampled, whose filter clamps to edge, which is why it never shows it.
    // The cost is the outermost source pixel becoming unreachable, which kills the Start corner
    // click while zoomed. DEFAULT 0 since #432: no margin on any side in any sampling mode
    // (field-tested clean). Kill switch: 1 (or 2) brings back this low margin AND the 2 px far
    // margin for nearest sampling. Smooth sampling never uses either (EdgeMarginsFor, transform.h).
    double txEdgeMargin = 0.0;
    // Every changed tick is written and the level is written straight, per tick: write-rate and
    // step gates, a level grid and a minimum level step were all field-rejected (issues #148, #204)
    // and are gone. Only the ramp-step cap below survives.
    int txMaxStepPct = 25; // cap the per-tick RELATIVE level change the transform applies (per
                          //     mille; 25 = 2.5%). DWM re-scales on every level change and the
                          //     cost grows with the level, so a fast ramp asks for the most
                          //     expensive work at the highest rate right at the top. MEASURED
                          //     FIX (issue #219, 20-cycle focus-swap soaks at 15x over acrylic):
                          //     uncapped ramps stall 35-43ms with a 1.2-1.9 level snap in ~15%
                          //     of zoom-ins (native Magnifier: 23-32ms gaps in 7/20); capped at
                          //     25 every ramp ran plateau <=13ms, uniform 0.36 steps, zero
                          //     over-25ms compositor gaps, ramp only ~35ms longer. Normal ramp
                          //     ticks are 0.8-2.2% relative, so the cap bites only the post-
                          //     stall catch-up snap. The applied level trails the controller by
                          //     a few ticks and catches up when the ramp stops. 0 = uncapped.
                          //     Hot-reloadable.
    int lockForce = 0;    // DIAGNOSTIC (hot): 1 = force the LOCKED regime (raw-mickey pan)
                          //     everywhere, detector bypassed. Exists to demonstrate why locked
                          //     cannot be the default: desktop panning loses Windows pointer
                          //     ballistics (linear, speed-mismatched), drag-follow never engages
                          //     (the #169 drag flicker returns), and the free mode's
                          //     view-derived-from-pointer click guarantee is weakened. Never ship 1.
    int warpLock = 0;     // game lock handling for pointer-WARPING mouselook engines (issue
                          //     #221; DOOM The Dark Ages field-traced: the game recenters the
                          //     pointer every frame, defeating both classic lock tells, so the
                          //     lens snaps back instead of panning). The lockApps LIST is the
                          //     feature: listed exes run their sessions locked outright, and an
                          //     empty list means off, no separate off switch needed (owner decision).
                          //     0 (default) = selected apps only; everywhere else is untouched
                          //         classic behaviour.
                          //     1 = global: additionally run the smart tells everywhere (warp-
                          //         anchor, confinement box, hidden-cursor zoom-in seeding) for
                          //         UNLISTED games - can transiently lock over e.g. fullscreen
                          //         video with an auto-hidden cursor (~100ms, self-heals).
    int probeClicks = 0;  // dead-zone probe (hot, diagnostic): while a TRANSFORM session is
                          //   zoomed, every left-click logs a full coordinate-chain snapshot to
                          //   wind-core.log tagged OK, or DEAD when Ctrl is held - the field
                          //   annotates hover dead zones by clicking working spots plainly and
                          //   Ctrl-clicking broken ones. No effect outside transform sessions.
    int tdrTest = 0;      // issue #148 field-test harness (hot-reloadable, diagnostic only).
                          //   0 = normal; >0 forces the transform path for games (bypasses the
                          //   churny-app list). Live experiments:
                          //   2 = clamp |tx| <= 32000 (right-region/overflow probe)
                          //   4 = DISABLE the pan wall (full right-edge range at any level) -
                          //       for the MPO-off experiment: with hardware overlay planes
                          //       disabled the 16-bit plane-programming overflow should be gone
                          //   (modes 1 and 3 acted through the retired game-session freeze and
                          //   are inert; numbers kept reserved so old field notes stay readable)
    // --- Own GPU renderer ---------------------------------------------------
    // Pan speed multiplier. Free desktop panning auto-matches the OS cursor (DPI + acceleration) and
    // is then scaled by this (1.0 = exact match, the default); it also scales the raw-input pan while
    // a game has the cursor locked (relative-mouse mode).
    double cursorSensitivity = 1.0;
    // Pan glide (issue #430, src/cursor/pan_glide.h): when a mouse movement stops, the pointer eases on and
    // comes to rest instead of halting dead. panGlideMaxPx caps how far, in SCREEN px at any zoom
    // (0 = off, the default). The ease's time follows the distance (PanGlideTauS, one setting since
    // #434; the old panGlideMs key is ignored). Hot. Replaces cursorSmoothing (ignored).
    int    panGlideMaxPx = 0;
    // Game-drawn cursor (issue #443, src/cursor/game_cursor.h): while a covering foreground app hides the
    // pointer and draws its own cursor, the view follows the pointer this many ms late so it stays
    // on the game's cursor. -1 (default) = one display frame, 0 = off (DWM centring). Hot.
    int    gameCursorLagMs = -1;
    // 0 (default) = the render engine's cursor grows with the zoom, matching the transform
    // engine (DWM magnifies its sprite); 1 = opt-in constant desktop-size pointer. Replaces
    // cursorScaleWithZoom (issue #253), which is IGNORED: the default template wrote it as an
    // explicit 0 into every ini, so fresh installs got a tiny cursor in render and a changed
    // default alone could never have reached them.
    int    cursorConstantSize = 0;
    // Pin to taskbar (#436): 1 (default) = WindTray keeps its icon on the taskbar next to the clock,
    // 0 = leave it in the hidden-icons overflow. Applied by WindTray alone (NotifyIconSettings
    // IsPromoted); the core never reads it, so it is a UI-only key (StripUiOnlyKeys) and global.
    int    trayPinned = 0;
    // Cursor visibility while zoomed: "auto" = follow the focused app (don't draw a cursor
    // when a game hides its own via ShowCursor(FALSE); detected with GetCursorInfo's
    // CURSOR_SHOWING flag, which our own MagShowSystemCursor hide does NOT affect);
    // "always" = always draw it; "never" = never draw it.
    std::string cursorVisibility = "auto";
    int    bilinear = -1;            // RETIRED (issue #456): read only to migrate; -1 = not in the ini
    // Render engine scaling filter (issue #456, upscale_shaders.h): 0 nearest (DEFAULT, #508), 1 xBR,
    // 2 NVIDIA Image Scaling. An ini without the key migrates from `bilinear` when it has that
    // (0 keeps nearest, else xBR).
    int    renderScaling = 0;
    int    upscaleTiming = 0;        // 1 = log the magnify pass's GPU time every 2 s while zoomed
    // Adaptive sharpening of the magnified image (counters upscale blur; crisps text/detail).
    // 0 = off (cheapest, single tap). 0.1-1.0 = strength. Folded into the magnify pass (no extra pass).
    double sharpness = 0.0;
    // z-order band for the render overlay and the Inspect crosshair (a band >0 needs the UIAccess
    // build, run from Program Files): 0 = ordinary topmost window; 16 = ZBID_SYSTEM_TOOLS (above
    // the shell's immersive bands).
    //
    // SHIPPED 0 (issue #162). This is a genuine trade-off, not an obvious win, so do not "restore"
    // 16 without re-testing both halves:
    //   band 16  - covers the Start menu / taskbar thumbnails / tray flyouts (they otherwise draw
    //              an unmagnified copy over the view), BUT the Snipping Tool capture overlay
    //              composites over US. Zooming under Win+Shift+S then shows the unmagnified screen
    //              with NO cursor at all in the render engine, which hides the OS cursor plane and
    //              draws a replacement, so covering the replacement leaves nothing. Measured on the
    //              rig. (The transform engine's native pointer is DWM's own and stays visible.)
    //   band 0   - the snip overlay works (view magnified, cursor visible), at the cost of the
    //              shell surfaces above.
    // Band 17 (ZBID_LOCK) would be the "cover both" answer and is REJECTED by CreateWindowInBand
    // on Windows 11 26200 - it silently falls through, which is what made band 17 look like the
    // fix at first (the old code's only fallback was an unbanded window, i.e. this default).
    // The accessibility cost of a missing cursor beat the cost of an unmagnified Start menu.
    int    zorderBand = 0;
    // Output brightness multiplier for the magnified view. 1.0 = unchanged. Hot-reloadable.
    double brightness = 1.0;
    // Colour filters (issue #288): a DWM colour matrix (render engine: its pixel shader).
    // Two controls, always applied (zoomed or not): warmth and brightness. Both neutral = off.
    int colorWarmPct = 0;     // warmth 0..100 (0 = off, 50 = 1200 K like Night light at full, 100 = pure red)
    int colorDimPct = 100;    // artificial brightness 1..100 (100 = no dim; quitting Wind clears it)
    int colorSatPct = 100;    // saturation 20..150 (100 = unchanged; never 0: greyscale merges text colours)
    // HDR->SDR tonemap. Only engages when Windows HDR is actually on (advancedColorEnabled);
    // on SDR it's a no-op (plain BGRA8 passthrough), so it's safe on by default. Set 0 to
    // force the legacy BGRA8 capture even on HDR. Applied at startup + on HDR toggle.
    int    hdrTonemap = 1;
    // Multi-monitor: 0 = primary monitor only; 1 (DEFAULT, #508) = on each zoom-in, magnify
    // whichever monitor the cursor is on. Hot-reloadable (applies on the next zoom-in).
    int    multiMonitor = 1;
    // Capture optimization (opt-in). 0 (default) = always copy all changed regions, so the cached
    // desktop copy is never stale. 1 = on a near-full repaint (a game redrawing the whole screen),
    // copy only the magnified source region (cuts the GPU copy ~zoom^2 at 4K HDR). Caveat: with 1,
    // regions OUTSIDE the magnified view are not refreshed on a near-full repaint, so after a window
    // switch the screen edges can briefly show the previous window's pixels until a smaller change
    // triggers a full refresh; that staleness is why it defaults off. Hot-reloadable.
    int    cropCapture = 0;
    // --- Game perf (issue #148): GPU scheduling priority of Wind's D3D work ---
    // gpuPriority: -1 = low (Wind yields to a busy game; a saturated game can then STARVE the
    // zoomed view - the present-fence gate keeps input/teardown responsive, but the view can
    // freeze in heavy scenes; that starvation wedged the whole app before the gate existed);
    // 0 = normal (default); +1 = high (Wind's small per-frame job jumps a saturated game's queue
    // so the magnified view hits every vblank - the game donates a sliver of GPU time; the right
    // trade when zoom-window smoothness outranks game fps). Uses IDXGIDevice::
    // SetGPUThreadPriority(+/-7) plus D3DKMTSetProcessSchedulingPriorityClass (the process-class
    // raise needs privileges and may be denied - logged, non-fatal; the device-level priority is
    // the one that matters). Applied at device build (restart to apply).
    int    gpuPriority = 0;
    // Legacy alias (round-1 experiment): lowGpuPriority=1 acts as gpuPriority=-1 when gpuPriority
    // itself is 0/unset. Kept so old inis keep meaning what they said.
    int    lowGpuPriority = 0;
    // 1 (default) = while the foreground window covers the target monitor (fullscreen/borderless
    // game), force the cropCapture behavior for the session regardless of the cropCapture key:
    // a game repaints the whole screen every frame, which is exactly when cropping the copy to
    // the magnified region is both safe (everything is dirty again next frame) and the biggest
    // win (full-screen 4K FP16 copies otherwise). 0 = only the cropCapture key decides. Hot-reload.
    int    gameCrop = 1;
    // >0 = cap Wind's own render+present rate (fps) while zoomed over a fullscreen game; input
    // sampling and panning still run at full tick rate, only capture/draw/present are skipped, so
    // the magnifier trades its own fluidity for game headroom. NOTE: engaging it (like
    // lowGpuPriority) switches the zoomed loop off the vsync-locked present onto timer pacing,
    // which has a slightly less even present cadence - that's inherent to decoupling presents
    // from ticks. 0 (default) = off. Clamped 0..240. Hot-reloadable.
    int    gameFpsCap = 0;
    // First-launch onboarding: 0 = not yet onboarded (also true of a freshly created ini), so the
    // core spawns WindConfig.exe --onboard once; the onboarding flow sets this to 1 on completion.
    int    onboarded = 0;
    // Quick zoom: toggle between 1.0x ("0%") and a remembered level (above 200%). Two trigger modes:
    //   quickZoomHotkeyMode = 0 -> hold the modifier (quickZoomModifier) and tap either zoom key;
    //   quickZoomHotkeyMode = 1 -> press the dedicated hotkey (quickZoomVk/Mods).
    int    quickZoomHotkeyMode = 0;
    // Modifier mode key (case-insensitive): "Ctrl", "Alt", or "Shift" enables it; "None" = off.
    std::string quickZoomModifier = "Ctrl";
    // Hotkey-mode dedicated hotkey: VK code + modifier mask (1=Ctrl,2=Alt,4=Shift,8=Win). Default
    // 112 = F1. vk = 0 disables quick zoom in hotkey mode.
    int    quickZoomVk         = 112;
    int    quickZoomMods       = 0;
    double quickZoomDefault  = 4.0;   // level to snap to when nothing has been remembered yet
    // --- Edge outline (zoom indicator) -------------------------------------
    // 1 = draw a solid outline around the screen edges while zoomed (an at-a-glance "you are
    // zoomed" indicator, handy at low zoom); 0 = off (default). Hot-reloadable.
    int         outline          = 0;
    // Outline width in physical pixels (clamped 1-40).
    int         outlineThickness = 4;
    // Outline color as hex RGB ("#rrggbb"; leading '#' optional). Default = Wind accent.
    std::string outlineColor     = "#5b5bd6";
    // outlineColor pre-parsed to 0..1 floats (done once in ParseConfig so the per-frame render path
    // doesn't re-scan the hex string). Defaults match #5b5bd6; a bad/empty hex leaves these unchanged.
    float       outlineR = 0.357f, outlineG = 0.357f, outlineB = 0.839f;
    // Low-zoom-only: show the outline only while level <= outlineLowZoomMax (when enabled).
    int    outlineLowZoomOnly = 0;     // 1 = enable the cutoff
    double outlineLowZoomMax  = 2.0;   // zoom cutoff (clamped [1.0, 50.0])
    // Idle-hide: fade the outline out after outlineIdleSeconds of no cursor motion (when enabled).
    int    outlineIdleHide    = 0;     // 1 = enable idle fade
    double outlineIdleSeconds = 7.0;   // idle timeout before fade (clamped [0.5, 60.0])
};
// Pure: parse INI text (key=value, ';' or '#' comments) into a Config, keeping
// defaults for missing/malformed keys. Any keybind VK that IsForbiddenBindVk() rejects is
// sanitized to 0 (unbound) here, so a hand-edited ini can never bind a key Wind must not swallow.
Config ParseConfig(const std::string& text);

// Pure: Virtual-Key codes Wind refuses to bind to ANY action. Because a bound key is swallowed
// system-wide (the WH_KEYBOARD_LL hook eats it so it never reaches the focused app), binding one of
// these would make the user lose a key they cannot do without. Blocked: left/right mouse buttons
// (1/2), Backspace (8), and the Windows keys (0x5B/0x5C). Enforced in THREE places (defense in
// depth): the keyboard hook never swallows these, ParseConfig sanitizes them out of the ini, and
// the config UI's keybind capture refuses them.
bool IsForbiddenBindVk(int vk);
// True when exeName (bare file name, any case) appears in a comma-separated list. Used for the
// Auto/hybrid transform exclusion (fullscreen browser video must stay on the render engine).
bool IsExeInList(const std::string& exeName, const std::string& list);
// The ini text with UI-ONLY lines removed (uiTheme, uiPalette, showAdvanced, onboarded, trayPinned,
// uiHighResNoticeOff and the five tray layout keys trayPerf, traySliders, traySliderOrder,
// trayToggles, trayToggleOrder): the
// settings app and the tray own those keys and the core never consumes them, yet every write
// hot-reloads the core - and the reload resets the ZoomController, so toggling the app theme or
// editing the tray layout while zoomed collapsed the zoom to 1x (field report). The core compares this stripped form across reloads and skips
// the reload when nothing it consumes changed. 'profile' stays IN: the core mirrors setConfig
// into the active profile, so a profile change must still reload.
std::string StripUiOnlyKeys(const std::string& iniText);
// The built-in Settings/tray palette ids (#318), in picker order. uiPalette is a global UI-only ini
// key (never read by the core's zoom code); NormalizeUiPalette maps anything unknown or empty to
// "grey" so the Settings app and the tray flyout agree on a bad value.
const char* const* UiPaletteIds(int& count);
std::string NormalizeUiPalette(const std::string& value);
// One-time ini migration (#318): zoomWheelMods (the old "wheel zooms with these modifiers" key) moves
// into the zoom button slots as codes 6/7: wheel up + the mods in a free Zoom in slot, wheel down +
// the mods in a free Zoom out slot, then zoomWheelMods=0. Pure text transform. When either direction
// has no free slot nothing changes (zoomWheelMods stays and the core keeps honouring it) and
// `blocked` is set so the caller can log it. `changed` is true when the text was rewritten.
struct WheelMigration { std::string text; bool changed = false; bool blocked = false; };
WheelMigration MigrateWheelMods(const std::string& iniText);
// One-time ini migration (2026-11-21): Warmth's scale doubled (the old 100% = 1200 K is now 50%;
// color_matrix.h). A file without the marker `colorWarmScale=2` has the old scale: its colorWarmPct
// is halved (rounded) and the marker added, also when the key is absent, so a value written later is
// never halved again. Pure text transform; returns the text unchanged when the marker is there.
inline constexpr const char* kWarmScaleKey = "colorWarmScale";
std::string MigrateWarmScale(const std::string& iniText, bool* changed = nullptr);
// Pure: parse "#rrggbb" or "rrggbb" (case-insensitive) into r,g,b floats in [0,1]. Returns
// false on any malformed input (wrong length, non-hex), leaving the outputs untouched so the
// caller keeps its fallback default.
bool ParseHexColor(const std::string& s, float& r, float& g, float& b);


// Pure: the effective GPU scheduling priority (-1 low / 0 normal / +1 high) after folding the
// legacy lowGpuPriority alias into gpuPriority. gpuPriority wins when non-zero.
int EffectiveGpuPriority(const Config& c);

// Pure (issue #242): the sampling mode the core actually RUNS. The combined high-res/MPO option
// is ATOMIC AT RESTART in both directions (field ask: a hot half beside a reboot half reads as
// broken, and the crisp+MPO-on interim is the NVIDIA 16-bit TDR combo):
//   1. While an MPO restart is PENDING (registry != boot state), the running mode is whatever
//      matches the BOOT state - the pre-change look holds, so flipping the toggle changes
//      nothing on screen until the restart lands. Boot MPO on -> smooth; boot MPO off -> crisp.
//   2. Steady state runs the ini value, except crisp on an MPO-enabled boot (profile switches,
//      hand edits - no registry change staged) which runs smooth, the safe path.
// The ini always keeps the user's intent. A deliberate steady smooth+MPO-off config (legacy
// setups) is untouched by rule 1 because nothing is pending. Applied at EVERY config load.
// tdrTest != 0 bypasses (the field harness must be able to repro nearest+MPO deliberately).
// nearestGuard (mpoNearestGuard, issue #369): nearest is allowed on an MPO boot because the MPO
// guard (src/transform/mpo_guard.h) forces DWM's external layer while zoomed.
int EffectiveSamplingMode(int iniValue, bool mpoDisabledAtBoot, bool mpoDisabledInRegistry,
                          int tdrTest, bool nearestGuard = false);

// Pure: whether the edge outline should show at this zoom level, given the master `outline`
// toggle and the optional low-zoom cutoff. (The "are we zoomed" level > 1.0 gate stays in the
// render pass.)
bool OutlineVisibleAtLevel(const Config& c, double level);

// Pure: edge-outline idle-fade alpha. Returns 1.0 until `idleSeconds` reaches `threshold`, then
// ramps linearly to 0.0 over `fadeDuration` seconds (clamped to [0,1]). fadeDuration <= 0 gives a
// hard 1.0/0.0 step at the threshold. Deterministic so the fade ramp is unit-testable.
double OutlineIdleAlpha(double idleSeconds, double threshold, double fadeDuration);

// Pure: low-zoom dwell accumulator. Returns the updated count of seconds the zoom level has been
// continuously inside the low-zoom band: prevSeconds + dt while inBand (capped at `threshold`, and
// dt clamped to >= 0 so a hitch never decrements), reset to 0.0 the moment we leave the band. The
// caller shows the outline once the result reaches `threshold`, so a sub-threshold pass-through
// never flashes it. Deterministic for unit testing.
double OutlineDwellSeconds(bool inBand, double prevSeconds, double dt, double threshold);

// I/O (implemented in Task 10): read file -> ParseConfig; create with defaults if absent.
// The first-run ini text; LoadConfig writes it and returns ParseConfig of it (issue #274).
std::string DefaultIniText();
Config LoadConfig(const std::wstring& path);
// Hot-reload form: false when the ini exists but could not be read (another process is replacing
// it, or it reads empty). The caller keeps its current Config and tries again later. Only a
// MISSING ini is ever (re)created with the defaults.
bool TryLoadConfig(const std::wstring& path, Config& out);
// I/O: last write time as a comparable tick count; 0 if missing.
unsigned long long ConfigMTime(const std::wstring& path);
}
