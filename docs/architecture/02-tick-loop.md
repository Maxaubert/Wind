# 02. The tick loop

Everything Wind does at runtime happens in one tick, `RunTick` in `src/core/main.cpp`. `RunTick` is a
short sequence of calls to static phase functions in the same file (see
[Phase functions](#phase-functions)). Each tick samples input, advances the zoom, resolves a pan and
asks the current engine to present. This chapter lists the phases in source order, then covers
pacing, idle sleep and the threads that sit beside the loop.

## Why one loop

All state that feeds the view is read and written on the tick thread, in one pass. Splitting it
across threads makes the view and the cursor sample different instants, which shows as a visible
beat (the wobble class in [../history/NATIVE-MAGNIFIER-STOMP.md](../history/NATIVE-MAGNIFIER-STOMP.md)).

`RunTick` does not pace itself; the caller does (see [Pacing](#pacing)). It can still block
briefly: a config reload reads the ini with a short retry budget (up to 20 ms, see
[Config hot-reload](#config-hot-reload)), and the game pacing modes wait on a vblank inside it.

## The phases of a tick

```mermaid
flowchart TD
  DT[dt from QueryPerformanceCounter] --> CFG[config hot-reload check]
  CFG --> HELD[resolve held state: hooks or polling]
  HELD --> ZOOM[ZoomController.tick, clamped dt]
  ZOOM --> INS[Inspect toggle edges]
  INS --> ACT{zoomed or inspect?}
  ACT -- no --> IDLE[teardown or idleTick]
  ACT -- yes --> ENTER[activation: retarget, engine pick, seeds]
  ENTER --> PAN[pan delta: free / locked / inspect]
  PAN --> FG[foreground facts, pan wall]
  FG --> SWITCH[hybrid instant switch]
  SWITCH --> EX[PresentExtras: outline, weld suppression, pacing]
  EX --> PRESENT[model->present]
  PRESENT --> REVEAL[reveal gating + handover overlap]
  REVEAL --> BASE[measure cursor baseline for next tick]
```

1. **Timing.** `dt` is the real time since the previous tick. Diagnostics see the raw value; the
   zoom gets a copy clamped to 50 ms (`kMaxZoomDt`), so one long tick cannot jump the level.
2. **Config hot-reload.** See [below](#config-hot-reload).
3. **Input resolution.** Zoom is held when a mouse bind OR a keyboard bind is held. While the
   keyboard hook is active it is the authority for bound-key state (`g_input.keyPressed`), because
   a swallowed key never shows in `GetAsyncKeyState`. Without the hook (install failure,
   `WIND_NOHOOK`, an `appShareKeys` suspension) the tick polls. The hook watchdog and the
   suspension rules are in [06](06-input.md).
4. **Zoom.** The tick pushes the zoom profile into `ZoomController` (no level reset), sets the
   direction and calls `tick(dt)`. While the launch quiesce holds transform writes for a loading
   game (`QuiesceHoldActive`), the controller is frozen too, or the level would land as one jump
   when writes resume. Quick zoom then snaps the level via the pure `ApplyQuickZoom`.
5. **Inspect edges.** The toggle edge snapshots whether the cursor was showing and whether Wind was
   hiding it (`t.cursorHiddenByUs`, which a transform session reads back from
   `TransformModel::pointerHidden()` after each present, since the model also hides and restores the
   pointer on its own); both feed `ShouldGameInspect` (`src/cursor/inspect_focus.h`). Inspect keeps the overlay
   active at 1x (`active = zoomed || inspect`). Details in [07](07-cursor.md).
6. **Pan delta.** One of three regimes, see [below](#pan-delta-three-regimes).
7. **Foreground facts and the pan wall.** `GetForegroundWindow`, `ForegroundCoversMonitor` and the
   borderless check are read once into locals (`fgTick`, `fsCover`, `fgBorderless`) for the engine
   pick, the instant switch and the pacing levers. Earlier phases of the same tick read the
   foreground on their own (the Actions rules, the
   activation pick, Inspect's entry), so those reads can differ from `fgTick` if the foreground
   changes mid-tick. The locals feed the MPO pan wall
   (`setMaxSourceLeft`/`setMaxSourceTop`, see [05](05-transform-engine.md)), the churny backstop,
   the launch quiesce and the game pacing levers.
8. **Activation pick and instant switch.** On the idle-to-active edge the tick retargets to the
   monitor the session will use (the cursor's monitor when `multiMonitor=1`, else the primary one;
   `multiMonitor` picks which monitor, not whether a changed geometry is noticed) in both engines,
   re-reads its refresh rate, then runs the engine pick. The same pick runs every zoomed tick; a changed result hands over with controller and
   mapper untouched. The switch needs a stable candidate for 350 ms and is frozen while a
   transient overlay or the game-inspect focus stealer holds foreground. See [03](03-engines.md).
9. **Present.** The tick fills `PresentExtras` (`src/engine/magnifier_model.h`): outline visibility and
   fades, cursor mode, `suppressCursorSync` (drag-follow, free cursor or a detached tracking view),
   transform write pauses (Inspect clicks, launch quiesce) and the game pacing flags, then calls
   `model->present`. The opt-in game pacing modes (`gameFpsCap`, `lowGpuPriority`) can skip
   presents; skipped ticks still sample input and advance the mapper.
10. **Reveal gating.** The render overlay is shown only after the session's first Present has run
    on the GPU (`revealFrameDone`), and for a fullscreen app also after a frame composited behind
    the alpha-1 prime (`frameCompositedSincePrime`). A 3 ms spin keeps the idle-GPU case in the
    same tick; ~250 ms is the fallback cap. During a hybrid handover the outgoing engine rests a
    few ticks after the incoming one is live (`restAfterReveal`), so no bare frame is composited.
    Details in [04](04-render-engine.md).
11. **Baseline.** `t.lastSetVirtual`, the point the next free delta is measured from, is measured,
    never assumed: the park point when the engine reports the park or weld really ran
    (`parkedLastFrame`/`weldedLastFrame`), otherwise this tick's start-of-tick cursor read. Never
    a post-present read: `Present` blocks about a frame, and a later read swallows the hand motion
    made during the block. Assuming the park landed made the loop oscillate with hand speed
    (the window-drag flicker, issue #169).

**Teardown and idle.** On the active-to-idle edge the overlay deactivates, the cursor is restored,
Inspect residue (clip, swallowed clicks, foreground steal) is cleaned and pending reveals are
cancelled. While idle the tick still calls `idleTick()` on the model, which is how the transform
builds its magnification context and cursor lens at 1x and keeps them warm (#369, see
[05](05-transform-engine.md)); it no longer releases them after a zoom. The tick ends with the stuck-input
timeline and, under `diagnostics=1`, the 2 s frame-pacing window.

### Phase functions

`RunTick` calls these in order; locals that a later phase reads come back in small structs
(`TickClock`, `TickInput`, `TickModes`, `PanDelta`, `TickForeground`, `PointerMap`). Everything
else lives in `TickState`. Add new per-tick work to the phase it belongs to, not to `RunTick`.

| Phase | Function |
|---|---|
| Timing, idle colour filter, zoom timeline step | `BeginTick` |
| Config hot-reload (apply: `ApplyReloadedConfig`) | `PollConfigReload` |
| Actions rules: the program in front, its own settings | `ApplyActions` ([08](08-config.md#actions-settings-per-program)) |
| Launch-cover watch, `appShareKeys`, keyboard-hook watchdog | `WatchForegroundAndKbHook` |
| Held binds, zoom step, recenter and Inspect edges, quick zoom | `ResolveInputAndZoom` (bind state: `BindComboHeld`) |
| Raw motion, zoomed / Inspect / active, pan arm | `ResolveTickModes` |
| Active tick (zoomed or Inspect) | `RunActiveTick`, which calls the rows below |
| Session enter: resets, retarget, engine pick, seeds | `EnterSession` (`RetargetSessionMonitor`, `PickEngineAtZoomIn`) |
| Inspect edges | `EnterInspect`, `ExitInspect` |
| Pan delta | `ResolvePanDelta` |
| Foreground facts, pan wall, launch cover | `ReadForegroundAndArmWall` |
| Free cursor, pan glide, game-drawn cursor, mapper step | `MapPointer` |
| Tracking, keyboard pan, view owner | `StepTracking` |
| Dead-zone probe, Inspect clicks | `ProbeClicks`, `CommitInspectClicks` |
| Hybrid instant switch | `InstantHybridSwitch` |
| `PresentExtras` | `BuildPresentExtras` |
| Game pacing and present | `PaceAndPresent` |
| Reveal gating and handover overlap | `RevealAndHandover` |
| Game-inspect foreground steal | `AssertGameInspectSteal` |
| Baseline | `UpdateCursorBaseline` |
| Teardown / idle | `TeardownSession` / `IdleTick` |
| Diagnostics and telemetry | `LogHeldState`, `LogFramePacing`, `WriteTestTelemetry` |

## Config hot-reload

There is no settings IPC. `WindConfig.exe` writes `magnifier.ini` and the core notices:

- `wWinMain` arms `FindFirstChangeNotificationW` on the ini's directory (`LAST_WRITE` +
  `FILE_NAME`, so rename-based saves fire it too).
- The tick (`PollConfigReload`) polls the handle with a zero timeout about four times a second. Per-tick polling is a
  kernel transition 144 times a second for a file a human changes. Without a watch handle the loop
  falls back to a ~1 s timed poll.
- Only a changed mtime (`ConfigMTime`) proceeds to a reload.
- The read is `ReadTextFileOk` with a 20 ms retry budget, which can sleep on the tick thread.
- An unreadable ini (another process mid-replace) keeps the running settings: the mtime is not
  taken and `t.configRetry` re-checks on the next poll. See [08](08-config.md).

**UI-only writes never reload.** A reload rebuilds `ZoomController` and `CursorMapper`, which is
wasted work and risks a visible hitch mid-zoom (the live level and mapper centre are carried over
since #234, so the view no longer collapses to 1x). `StripUiOnlyKeys` (`src/config/config.cpp`) drops
the `kUiOnlyKeys` list (`src/config/ini_keys.h`): `uiTheme`, `uiPalette`,
`showAdvanced`, `onboarded`, `trayPinned`, `uiHighResNoticeOff` and the five tray layout keys
(`trayPerf`, `traySliders`, `traySliderOrder`, `trayToggles`, `trayToggleOrder`), and the result is compared with the fingerprint of the last applied
config (`t.lastCoreIni`). An identical fingerprint skips the reload. The fingerprint is seeded at startup;
an empty one would make the first Settings write of a session reload.

A real reload re-binds the hook's buttons and swallowed keys (`g_input.setButtonBinds`/`setKeys`),
re-registers the hotkeys, invalidates the foreground cache, and rebuilds `ZoomController` (the live
zoom level is kept and clamped into the new `maxLevel`, #234) and `CursorMapper` (centre kept).
`model` applies live: both engines are built, so the next pick follows it (Wind relaunches only
when one engine failed to init). The restart-only keys need a restart, see
[08](08-config.md#hot-reload-and-the-ui-only-fingerprint).

## Pan delta: three regimes

| Regime | Source of truth | Delta |
|---|---|---|
| Free (desktop) | The OS cursor | `GetCursorPos - lastSetVirtual`, times `cursorSensitivity` |
| Locked (game holds the mouse) | Raw Input mickeys | `rawDx/rawDy * learned gain * cursorSensitivity` (`GainLearner`; plain `rawDx/rawDy * cursorSensitivity` when `lockedBallistics=0`) |
| Inspect (cursor frozen) | Raw mickeys x learned gain | `GainLearner::gainFor` with a sub-pixel carry |

- **Free** reads the cursor's own movement since Wind last placed it, so Windows' pointer
  acceleration is already applied.
- **Locked** applies when `LockDetector` says a game owns the pointer, see [07](07-cursor.md). A
  forced lock (`appMouseLocked`, the `warpLock` zoom-in seed) goes through the detector
  (`seedLock()`). Free ticks teach `GainLearner` the OS's real input-to-output pointer ratio per
  speed, and the locked pan replays it, so a locked game pans at desktop-cursor speed. The replayed curve
  never falls with speed (`curve()`), and a tick with raw input no device sent (`RawInputMadeUp`: a program
  moving the mouse) teaches nothing. A precision touchpad has no device handle either, so a PC with one
  accepts all input. Saved in `learned_gain2.txt` next to the logs (`learned_gain.txt` is from before 0.35.5).
- **Tracking** overrides the result afterwards: caret, focus or mouse-edge mode can detach the view
  from the pointer (`t.viewDetached`), see [07](07-cursor.md). Anchor to centre (`t.fixedEff`) does
  the same with a fixed centre and drops the delta of every regime.
- `ShouldDragFollow` (`src/cursor/drag_follow.h`) suspends the render engine's weld while a mouse button is
  held and follows the pointer 1:1.
- In a free transform session (not Inspect, not locked) the mapper is reset to the real cursor each
  tick and fed zero delta: the view is a pure function of the pointer, nothing welds, and the free
  tick only feeds the gain learner.
- One clamp bounds any single tick's pan to the monitor span.

## Pacing

The main loop in `wWinMain` paces the tick:

| State | Pacing |
|---|---|
| Idle at 1x | Sleeps, see [Idle](#idle-the-loop-sleeps-at-1x) |
| Active, no blocking present | High-resolution waitable timer at the detected refresh rate |
| Render, vsync (default) | `Present(1,0)` blocks to the refresh; the timer is skipped |
| Render, `dwmFlush=1` | `Present(0,0)`, then `DwmFlush()` after the tick |
| Transform | Always `DwmFlush` while zoomed (the write and the pointer land in one composite); an unpaced loop would flood DWM's transform queue until the view lags. Idle at 1x uses the timer or the idle sleep |
| Game pacing modes | Paced inside the tick, `PaceAndPresent` (vblank waits or the present accumulator) |

`DetectRefreshHz` (`src/core/display_probe.cpp`) reads the current monitor's real rate and is re-read on retarget. **Tick counts
are refresh-rate dependent**, so every tick-tuned constant derives from the detected rate:
`LockDetector::setTickRate`, `CursorMapper::setTickRate`, and `TicksAtHz` (`src/core/tick_rate.h`) for the small windows in
`RunTick` (`clickReleaseTicks`, `clickPauseTicks`, `restOverlapTicks`). A bare tick count tuned at
144 Hz behaves differently at 60 or 240 Hz.

Device-lost recovery lives in the main loop: restore the cursor, clean Inspect state, mark the
churny backstop if a transform game session was live in the last 30 s, rebuild on a 500 ms backoff.
While a transform session runs the idle render engine cannot notice a TDR itself, so the loop polls
`GetDeviceRemovedReason` (`RenderEngine::pollDeviceRemoved`, at most 4 times a second). A render session that loses its device
is torn down (`TeardownSession`, a 1x Inspect session included) and the view goes to the transform
engine at 1x instead of freezing the loop; the next active tick enters a fresh transform session.
Picks go to Transform while the device stays lost (`EnginePickInputs::renderLost`).

## Settled: zoomed with nothing happening

A transform session with a free pointer can only change with the pointer, the level or the tracker's news.
After 250 ms without any of them, the loop keeps DWM's pace but skips `RunTick`, except once per 50 ms
(`SettleGate`, `src/core/settle_policy.h`). `SettleActivity` looks at each composite: any message (all raw
input), the hooks' wake event, a hold, the pointer's place, shape and visibility, the level, and the
tracker's sequence number. Any of them runs a full tick in that same pass. `RunActiveTick` decides per full
tick whether the view qualifies (`t.settleOk`): never locked mouselook, Inspect, Anchor to centre, a detached
view, a glide, a keyboard pan, a zoom on its way to a target or an applied level still catching up
(`levelMoving()`), nor the render engine. New state that can
move the view on its own must clear `settleOk`. The tick after a skip counts as an idle wake, so readouts
and motion see one frame.

## Idle: the loop sleeps at 1x

At 1x with nothing in flight the loop sleeps in `MsgWaitForMultipleObjectsEx` on the input
router's wake event and the quit event (100 ms timeout, mask
`QS_POSTMESSAGE | QS_SENDMESSAGE | QS_HOTKEY`). The rule is `IdleNow` (pure half: `IdleWaitMs`,
`src/core/idle_policy.h`).
Measured: Wind's CPU at 1x went from 37.5 to 3.1 ms per second, and a zoom starts 3–6 ms after the
waking wheel notch.

- **Anything that must react at 1x needs a wake.** The LL hooks `SetEvent` on edges only (a bound
  key's first down and up, a button bind changing, a wheel step); a window message must be in the
  mask; or `IdleNow` must keep the loop awake.
- **Never add `QS_RAWINPUT`/`QS_INPUT` to the mask**: every mouse move system-wide would wake it.
  Raw Input is drained after the wake, and motion accumulated while asleep is zeroed.
- The loop stays awake while a zoom or key is held, wheel steps or a quick zoom are pending, an
  engine rest, reveal, glide or pan runs, for 500 ms after a session, and whenever the mouse hook is
  missing.
- **A keyboard bind that can only be polled shortens the sleep to 16 ms** (`kIdlePollMs`: keyboard
  hook suspended by Share zoom keys, failed or evicted). The high-resolution pacing timer joins the
  wait as its last handle, because the wait's own timeout can stretch 16 ms to about 31 ms. The poll
  that sees the key held puts the loop back at full rate.
- The wake tick clamps the motion dt to one frame and skips the pacing ring and diagnostics.

## Priority under background load

The tick thread runs at `THREAD_PRIORITY_HIGHEST` and the process opts out of power throttling
(`src/core/sched_priority.h`). At normal priority a busy machine queued the tick behind other threads
(139–737 ms stalls mid-zoom). One step above normal stays below DWM, so the tick never delays
composition. It does not help when the GPU is the bottleneck.

## Threads

The core process runs these threads. Named threads show up by name in WPA and debuggers.

| Thread | Name | Source | Job |
|---|---|---|---|
| Tick | `Wind tick` | `src/core/main.cpp` | The loop and every Magnification call. Highest priority, see above |
| Input hooks | `Wind input hooks` | `src/input/input_router.cpp` | LL mouse hook, plus the keyboard hook while a key is bound |
| Focus tracker | `Wind focus tracker` | `src/track/focus_track.cpp` | Caret and focus tracking, own COM apartment |
| Focus lookup | `Wind focus lookup` | `src/track/focus_track.cpp` | One UIA focus query at a time, detached on timeout. Not started while caret and focus following are off |
| Cursor swaps | `Wind cursor swaps` | `src/cursor/cursor_blanker.cpp` | System cursor hide, tint and restore swaps, off the tick |
| DWM watch | `Wind DWM watch` | `src/transform/dwm_watch.cpp` | Checks for a dwm.exe restart once a second (one window lookup; the full process scan runs only when that differs), bumps a generation |
| Log writer | `Wind log writer` | `src/core/logging.cpp` | Drains the log queue to disk (1000 ms wait) |
| Tray supervisor | `Wind tray supervisor` | `src/tray/tray_host.cpp` | Keeps `WindTray.exe` running, rate limited |
| Trace dump | (short lived) | `src/transform/transform_model.cpp` | Writes the `txTrace=1` CSV at session end, below normal priority |

WindConfig has its own short-lived export thread, and the timer-polling threads (DWM watch, log
writer) wake on a timer even at 1x, a known cost of the idle design.

- **Hook thread** (`src/input/input_router.cpp`). LL hook callbacks must return fast or Windows evicts the
  hook, and they stall system input while running, so they cannot share a thread that blocks in
  `Present`. The hook thread sets atomics, counts mickeys and swallows bound keys. See
  [06](06-input.md).
- **Focus-tracker thread** (`FocusTracker`, `src/track/focus_track.cpp`). WinEvents, `GetGUIThreadInfo`
  and UI Automation can block and want their own message loop and COM apartment. The tick only
  calls `setActive()` and `setFastPoll()` and reads `snapshot()`. See [07](07-cursor.md).
- **Magnification runtime owner.** Magnification calls are thread-affine: only the thread that
  called `MagInitialize` can drive the transform. That is the tick thread, and every Magnification
  call is made on it. See [05](05-transform-engine.md).
