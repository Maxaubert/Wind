# Wind for Mac: architecture and macOS findings

Everything here was measured on macOS 27.2 (M6, 1920x1080 pt display) on 2026-10-29. The
feasibility research behind it is in `~/Documents/Claude/research/wind-mac/2026-10-29-wind-mac-feasibility.md`.

## Layout

| Path | What |
|---|---|
| `Sources/WindCore` | Pure logic, no AppKit or private APIs: zoom ramp (`ZoomController`, a port of Wind's), view geometry, lock detector, view-owner rules, binds, config. Checked by `swift run wind-checks`. |
| `Sources/Wind/SkyLight.swift` | The compositor zoom (private SkyLight calls, looked up with `dlsym`). |
| `Sources/Wind/Magnifier.swift` | The event tap, the display-link tick, pointer speed compensation, Inspect. |
| `Sources/Wind/HIDGain.swift` | Full pointer speed under macOS zoom: raises each linear-mode mouse's HID gain by the level. |
| `Sources/Wind/CaretTracker.swift` | Caret and focus following through the Accessibility API. |
| `Sources/Wind/SystemZoom.swift`, `SettingsToggle.swift` | macOS Zoom clash detection and fixing by pressing System Settings switches. |
| `Sources/Wind/CommandChannel.swift` | Test-only command file, compiled only into `scripts/build.sh test` builds, used by `scripts/e2e*.py`. |
| `Sources/Wind/SettingsWeb.swift` | The Settings window: the `ui/` Svelte page (`index.html`) in a `WKWebView`; edits the same `config.json`. |
| `Sources/Wind/MenuBarPanel.swift` | The menu bar panel: `ui/panel.html` in a borderless `NSPanel`, opened by a left click on the icon. |
| `tools/vmouse` | Real HID mouse motion through Karabiner's virtual HID device, for `scripts/e2e_mouse.py`. |
| `tools/fakegame` | A foreground app that hides and disassociates the pointer like a game's mouse-look. |

Everything runs on the main thread: the event tap (HID level, head insert) and the display link are
both main-run-loop sources.

## The compositor zoom

`SLSSetZoomParameters(cid, CGPoint *center, double scale, bool smooth, bool keepPointer, double)`.

- `center` is the view centre in global points (top-left origin). Readback
  (`SLSGetZoomParameters`) rounds to whole points.
- `smooth` is pixel interpolation (macOS Zoom's "Smooth images"): nearest or bilinear, nothing else
  (SkyLight picks one of two fixed samplers; research/wind-mac/2026-11-03-transform-upscaling.md).
  Wind defaults to sharp (`smoothImages`, Transform's Scaling row: Nearest / Smooth).
- **`keepPointer`** decides what a view change does to the pointer:
  - `true`: the pointer keeps its desktop position (Wind's normal writes).
  - `false`: the pointer keeps its screen position, so its desktop position moves by exactly the
    view's shift.
- Large jumps may be animated by WindowServer; readback right after a big change can lag.
- The sixth argument showed no effect.

## How the pointer behaves while zoomed

macOS keeps the pointer in **screen space** while zoomed:

- A hand movement crosses only 1/level of the desktop it would at 1x. Measured with a virtual
  HID mouse: 68.8 pt at 1x, 17.2 at 4x, 6.9 at 10x. This is the "slow pointer" of macOS Zoom.
- `CGWarpMouseCursorPosition` while zoomed is reinterpreted as a screen position at the next zoom
  write, so the pointer lands in the wrong place.
- Rewriting a mouse event's location in an event tap works at 1x but snaps the pointer while
  zoomed, for the same reason.
- `CGAssociateMouseAndMouseCursorPosition` from a background app does not freeze the pointer.

So Wind moves the pointer only through the zoom itself (`placePointer`):

1. A write with `keepPointer=false` and the centre shifted by (target - pointer) carries the
   pointer to the target.
2. The tick's normal `keepPointer=true` write then recentres the view.

Near a screen edge the zoom clamps the view, so it cannot shift outward. `placePointer` then
shifts it inward with `keepPointer=true` and back with `keepPointer=false`: the view ends where it
was and the pointer has moved outward. Without that, the pointer fell back to macOS's slow speed
near edges (owner report 2026-10-29).

**The zoom moves in whole desktop points (measured 2026-10-30).** `SLSSetZoomParameters` and
`...ForDisplay` floor the centre to whole points: 700.25, 700.5 and 700.75 all show 700. A pan
therefore steps `level` screen points at a time (4 at 4x, 10 at 10x), which is the shake the owner
sees when panning slowly. No smoothing in Wind gets below it. Windows' compositor takes fractional
offsets, so it is smoother there. A capture-and-draw engine (issue) would be the real fix.

So the default is plain 1x speed: no glide, no slow precision. Both stay as options.

**Placing the pointer in whole points.** A view shift can only carry the pointer by whole points
(the floor), so `placePointer`:
- plans in the compositor's integer centre, passing centres at .5 so the floor lands exactly;
- shifts only whole points toward the target, never past it.

Speed compensation keeps an exact target (`handTarget`) that collects the hand motion times the
level. The remainder stays there.

Before this, rounding to the nearest point overshot by up to half a point, the next frame stepped
back, and panning while zooming shook (owner report 2026-10-30). Now a diagonal pan while zooming
in or out has no visible back-steps (`e2e_mouse`).

**While the level changes, the level is written first (measured 2026-10-30).** A level write that
came after a placement in the same frame sometimes undid it: the pointer snapped back the whole
placed shift. WindowServer also applies queued hand motion during a level write. With the hand
still, a level write moves the pointer by 0.000 pt, so any motion seen across a write is the hand.
Counting it 1:1 (as a "nudge") slowed the pan by 23% while zooming, and the view stalled for a
frame, then jumped. The tick now writes the new level at the current view before it reads the
pointer, so placement runs at a steady level, as at a fixed zoom. Hand motion that still lands
during a placement or the final write counts at the zoomed gain (`placeSlip`, the post-write
step), and a whole point of it is placed in the same frame. Measured: the pointer's speed while
zooming matches a fixed zoom (275 vs 272 pt), with no back-steps or stalls in a diagonal pan.

**Pan glide** (`panSmoothMs`, now OFF by default). The pointer, not the view, glides toward an
exact hand target. Gliding the view left the pointer off-centre, where rounding jumps were
multiplied by the zoom level (speed varied by up to 30%). Neither variant beats the whole-point
steps. Earlier measurements, kept for reference:
- **The problem.** At 1x speed, slow motion arrives as single mouse steps of 4.7 screen pt at 4x,
  10.7 at 10x, with idle frames between: jump-and-pause.
- **What Wind does.** A 45 ms spring spreads each step over the frames, and the view may trail the
  pointer by up to 24 screen pt.
- **Measured** on slow plus-sign and circle paths with 1 kHz reports: judder p90 dropped from 4.0
  to 0.84 screen pt at 4x and from 8.0 to 1.5 at 8x. The pointer sits within about 6 (4x) to 11
  (8x) screen pt of centre.

**Slow precision** (`slowPrecision`, now OFF by default). The owner felt the pointer "held" on
every turn (a plus sign, circles), because the speed drops through zero at each direction change.
Kept as an option:
- **The problem.** With full compensation, slow hand motion arrives as single mouse steps, each a
  whole 1x step (4.7 screen pt at 4x, 10.7 at 10x), then idle frames. The view jumped and paused,
  which the owner saw as shaking, worst diagonally (measured 2026-10-30).
- **What Wind does.** Below `precisionBelow` (100 pt/s of hand speed at 1x, averaged over 80 ms),
  the pointer keeps macOS's fine zoomed steps (0.7 screen pt, no lag). The gain blends to the full
  1x speed by twice that.
- **The alternative.** A glide (`panSmoothMs`) also smooths slow pans, but the pointer then trails
  the view by up to about 12 screen pt and had spikes at 10x, so it is off by default.

**Full pointer speed (`fullPointerSpeed`, default on, `HIDGain`, 2026-11-01).** hidd multiplies
every delta of a mouse in linear mode (acceleration off: LinearMouse, or the macOS switch) by its
`HIDMouseAcceleration` before WindowServer sees it. Wind sets that to base x level with each view
write (on its own queue, a set is a 1 to 3 ms call into hidd), so the 1/level slowdown cancels and
nothing reads or moves the pointer. Measured with the virtual mouse: 68.75 pt at 1x, 2x, 4x and 10x.
- LinearMouse puts its own value back when a mouse becomes the active one, and no notification
  reports it: Wind reads the gain back every 100 ms while zoomed, takes a changed value as the new
  base and raises it again. New mice are picked up within a second.
- The HID client is scheduled on Wind's queue: unscheduled, its service list stays as it was when it was
  made, so a mouse that came back as a new service (wake, a wireless mouse reconnecting) was never raised
  and Transform kept macOS's slow speed until a restart (owner 2026-11-03, seen after a live switch from
  Render; `e2e_mouse.py` re-adds the virtual mouse to check it).
- The bases are saved in `hidgain.json` (Application Support) while raised; WindGuard and the next
  launch put them back after a crash.
- Curve-mode mice and trackpads are left alone (the gain is not a plain multiplier there; scaling
  `UserPointerAccelCurvesKey` would work, unbuilt). Apps see relative deltas level times larger.
- Inspect divides the gain back out of its crosshair speed. Research:
  `~/Documents/Claude/research/wind-mac/2026-11-01-disable-zoom-slowdown.md`.

Pointer speed compensation (`keepPointerSpeed`, default off, and off whenever the HID gain is on) uses this every tick: the pointer
moves `level` times the step macOS gave it, so it covers the 1x distance. Inspect uses it to hold
the pointer still, and leaving Inspect or the caret uses it to bring the pointer to the view.
Placement snaps to a grid (for example x.19), so movement is always measured from where the
pointer really landed, never from the ideal target.

## Game lock

A macOS game takes the pointer by hiding the cursor and disassociating it from the mouse.

- **Detection.** Wind needs **the cursor hidden** (`SLSCursorIsVisible`, which reports any app's
  hiding) **and the pointer held still while the hand moves**.
- **Why hidden is not enough.** After typing, macOS kept reporting the cursor hidden for 14 s while
  it visibly moved, and a hidden-only rule took that for a game (recorded 2026-10-30 in Claude Code).
- **Release.** A lock is released when the cursor shows, or when the pointer follows the hand for
  two ticks.
- **Wind's own drag.** Wind's own view writes drag a held pointer by exactly the view shift, up to
  two ticks late, so those shifts are discounted.
- **Following is measured in screen points** (2026-10-30). At high zoom a slow hand moves the
  pointer a tiny fraction of a desktop point per frame, which read as held: with the cursor
  reported hidden after typing, a false lock flipped on and off and pulled the view into a corner.
- **A pointer at a screen edge is no evidence** (2026-10-30). Pushed into an edge it stays put while
  the hand moves, exactly like a held one; every false lock in the owner's recording began at x = 0.
  macOS also reported the cursor hidden for a whole zoom session there.

While a game holds the pointer, Wind pans from **raw HID counts** (`RawMouse`, IOHIDManager), like
Raw Input on Windows. Pointer travel and event-tap deltas both fail here: the held pointer keeps its
screen position, so every view write drags its desktop position along, and WindowServer reports
those as moves with large, unrelated deltas. That made the view run into the screen edges.

Raw input needs **Input Monitoring**. Wind asks for it the first time it sees a game lock; without
it, the view holds still during the lock. Karabiner-Elements seizes the physical mice
(`kIOReturnExclusiveAccess`) and re-posts through its virtual mouse, which Wind still reads. Match
mice only: a mouse's Pointer collection repeats X/Y.

## macOS Zoom clash (issue #1, measured with real HID 2026-10-29)

- **Ctrl+scroll goes to macOS Zoom.** With macOS Zoom's scroll gesture on, a real Ctrl+scroll
  engages macOS Zoom and never reaches Wind's tap.
- **A 1x write does not release it.** It clears the screen, but `closeViewZoomedIn` stays 1.
- **What releases it:** macOS Zoom's own Ctrl+scroll down, or its toggle shortcut
  (Option-Command-8) posted by Wind. The shortcut works only while "Use keyboard shortcuts to zoom"
  is on.
- **Wind's fix (menu or Settings):**
  1. If macOS Zoom is zoomed in, switch its keyboard shortcuts on if needed and send the toggle.
  2. Switch all three shortcuts off. A pass that misses a switch runs once more: System Settings
     sometimes never shows one within the wait (2 of 5 runs, 2026-11-01).
- **Zooming in releases it (2026-11-01).** At the start of a Wind zoom session, an engaged macOS
  Zoom is released with its toggle shortcut, so it does not magnify Wind's view a second time
  (render) or fight over the view (macOS zoom). This happens only when its keyboard shortcuts are
  already on; otherwise Wind logs it and leaves the release to the fix, which opens System Settings.
- **Switch lookup.** In Settings, a switch row is the label, then its description lines, then the
  switch. The lookup skips text and stops at any other control.
- **Test.** `scripts/e2e_syszoom.py` covers the whole flow.

### Background

macOS Zoom drives the same WindowServer zoom. Its scroll gesture (Ctrl+scroll by default) is
handled before Wind's tap can swallow it, so it engages macOS Zoom under Wind and panning breaks
until macOS Zoom is toggled once. `com.apple.universalaccess` cannot be written by other
processes, so Wind reads it, warns, and switches the shortcuts off by pressing the real switches
in System Settings through the Accessibility API. Those switches are laid out flat: each label is
followed by its own switch.

## Robustness (review 2026-10-29)

- The lock detector judges pointer travel at 1x scale (travel x level). Otherwise zoomed movement
  looks like a lock and a lock never releases.
- `placePointer` writes at the scale the compositor shows (`liveLevel`), never a new level.
- The tick sleeps after 30 idle ticks while zoomed. Mouse moves, binds, the wheel, buttons and
  caret events wake it.
- A tap timeout stops held actions but keeps swallowing their repeats (`InputRouter.stopAll`). macOS disables
  the tap when the main thread stalls about a second; events in that gap go to the apps and never reach Wind
  (measured 2026-12-21: under 1 s they arrive late, still swallowable; past it they are lost). So an orphaned
  key's up passes (a press may have reached the app in the gap; a lone key up is harmless), a button's up is
  swallowed unless macOS holds the button, and a fresh press (a key that is no auto-repeat, or any button)
  drops a stale orphan so it works normally.
- An up whose down reached macOS always passes (Windows #631), or the input stays held in the app. For mouse
  buttons the tap reads `CGEventSource.buttonState(.hidSystemState)`: inside the tap it is the state before
  the event, and a swallowed down never sets it (measured with real HID, 2026-12-21). So an up while macOS
  holds the button passes, and a down while it already holds it zooms but passes (`InputRouter.passUp`).
  Keys have no readable state (`keyState` reads false), so they use the orphan and suspend rules.
- While Settings records a keybind (`bindsSuspended`), downs reach the page unrouted and drop any record of
  their trigger (`InputRouter.passDown`), so their ups pass later; ups still go through the router, so a held
  action ends and a swallowed down's up stays swallowed. Binds changed while a trigger is down leave its
  record alone: the up follows what happened to the down. In Wind's screenshot selection, ups of keys and
  buttons the app saw go down before it began pass too.
- Secure Input (a focused password field: Bitwarden's unlock window, Terminal's Secure Keyboard Entry)
  hides every key from Wind: the tap, IOHIDManager values and `CGEventSource.keyState` all read nothing
  (measured with real HID, 2026-12-21). A bound key held as it turns on never sends its up, so each tick
  that a key is held checks `IsSecureEventInputEnabled()` and ends key actions (`InputRouter.releaseKeys`,
  not orphaned, so the next press works). Mouse buttons still arrive: bind zoom to a mouse button (not a
  Karabiner key) to zoom inside password fields. Test: `scripts/e2e_secure.py`.
- A trackpad gesture is zoom or scroll as decided when it begins, momentum included. Releasing the keys
  mid-gesture keeps it a zoom; pressing them mid-gesture turns it into one from there (owner 2026-11-22: a
  swipe begun a moment before the key did nothing until the fingers lifted), and its end still goes to the app.
  Scroll zoom takes either of two modifier sets (`wheelZoomMods`, then `wheelZoomMods2`, an "or" that is off with
  the first). A scroll passed to an app with other modifiers held is logged (`wheel: scroll passed`, every 2 s at
  most), so a stale modifier after Cmd+Tab, Spotlight or a prompt shows in the log.
- A config key with the wrong type falls back to its default alone. An unreadable file is backed
  up before Wind writes over it.
- Accessibility calls time out after 0.25 s (the system-wide element sets it for all of them). `CaretTracker` makes
  them on its own thread (`wind.ax`), never the main thread, which runs the tick and the tap; only
  `snapshot` and `onChange` reach main. See "Hitches as apps open".

## Pointer while the caret owns the view

- macOS cannot keep a zoomed pointer outside the visible area: while the caret moves the view away,
  it drags the pointer along the view's edge.
- Wind hides it (`hidePointerWhileTracking`, default on) until the mouse takes the view back, when
  it reappears at the view centre.
- Works in Terminal, Chrome and Claude Code. TextEdit shows the cursor again as it handles keys
  (known limitation).

## Inspect

- Inspect follows a **look point** (the crosshair), which starts exactly at the pointer.
- The view follows the look point the same way it follows the pointer, so it does not move on
  entering, and on leaving the pointer is placed on the crosshair, so it does not move then either.
- The real pointer stays frozen and hidden. Hiding it from a background app needs the
  `SetsCursorInBackground` connection property, then `CGDisplayHideCursor`. Wind re-hides it if
  something such as the Dock shows it again (see "The real cursor over the Dock").
- The crosshair moves by raw mouse counts (`RawMouse`), like Wind's Inspect on Windows. Re-placing
  the hidden pointer every tick makes pointer readback timing unreliable for measuring the hand.
- Render and Backdrop hold the pointer with a warp, and a warp always lands on a whole point (800.66 -> 800,
  measured 2026-11-17). Inspect therefore anchors the pointer on the nearest whole point at the start; held at a
  fraction, each tick's warp lost it and read as hand motion, so the crosshair ran off on its own (0.6.1).
- While Inspect hides the pointer, game-lock detection is paused, so Wind's own hiding is never
  taken for a game.
- The crosshair is drawn at the centre the zoom really shows (its whole-point centre), not at the
  exact look point, and only leaves the centre where the view is held at a screen edge. Its window
  is moved and committed before the zoom write, so both land in the same frame (owner report
  2026-10-30: it wobbled around the centre while panning, as on Windows before its fix).
- The crosshair is sized in desktop points, so it is magnified with the view like the pointer it stands
  in for, on every engine, as on Windows (owner 2026-11-18: it stayed the same small size at every zoom).
  Transform's window gets that from the compositor; Render and Backdrop scale the layer by the view's
  scale (`DrawZoom.placeCross`). The test probe block stays 12 screen points.
- Inspect stays on when the zoom goes out to 1x, as on Windows (owner 2026-11-18: zooming out gave the
  normal cursor back). At 1x the crosshair window shows it, the hand moves it one to one, and the hidden
  pointer is held on a whole point by warps (exact unzoomed). Zooming in again starts the view on the
  crosshair; leaving at 1x warps the pointer onto it. Inspect still starts only while zoomed.
- The hide-cursor bind (`hideCursor`, Wind's hideCursor hotkey) keeps the pointer hidden until
  pressed again; game-lock detection is paused meanwhile, as in Inspect.

## Anchor to centre (Windows #512, #632; 2026-12-21)

A bindable toggle (`anchor` in config.json, Settings "Anchor to centre" in Extra keys, no preset) that keeps the
zoomed view on the screen centre while the pointer moves freely, like a scope in a mouselook game. Not in the
menu bar panel (Windows' flyout has no such toggle).
- The bind flips `Magnifier.anchored`, runtime only (never saved). As on Windows it survives zoom-out (pressed at
  1x it waits for the next zoom) and a reload while a bind still reaches it; a reload that leaves it no bind
  switches it off (Hide pointer and Inspect too). `stop()` clears it.
- `anchorEff = anchored && zoomed && !inspect` (`anchorEffective`, WindCore), set at the top of `detectLock`.
  Inspect wins. `computeTarget` then writes `fixedViewCentre` (the screen centre; the Mac has no MPO wall)
  and nothing else moves the view: not the pointer, not a game lock (raw deltas are dropped and the lock's
  virtual pointer is held at the centre, so a mouselook pan goes on from there when the anchor ends), not
  the caret, focus or pan keys (`ViewOwnerInputs.enabled` is off, so the owner stays `.mouse`).
- The pointer is never placed or warped (no `placePointer`, no speed compensation, no pan glide). Wind's
  cursor and clicks are where it really is (`commitView` draws it at the read pointer against the shown
  centre). On Transform macOS keeps a zoomed pointer inside the view, so it stops at the view's edge;
  Render and Backdrop let it leave the view, as on Windows. With `fullPointerSpeed` it crosses the still
  view at 1x desktop speed, so `level` times faster on screen.
- Edge-pinned motion on Transform (the pointer held at the view's edge while the hand moves on) is hidden
  from the lock detector like a screen edge (`nearViewEdge`), or a push against it would read as a game.
- The off edge (not Inspect, not locked): the view jumps back to the pointer (no glide), as on Windows.
- **Shared keys (Windows #632).** Inspect, Hide pointer and Anchor to centre may share an exact combo;
  `bindPairVerdict` says `share` (Settings accepts it, `Config.binds` reports no problem). The tap fires
  the first of them in `Action` order (inspect, hideCursor, anchor); `toggleRiders` gives the others,
  which take the leader's NEW state (`Magnifier.ride`), so they stay in step even after one was switched
  off on its own. Inspect still starts only while zoomed, so a shared Inspect key at 1x leaves its riders off.
- Test state: `anchored`, `anchorEff`. Checks: `swift run wind-checks` (AnchorTests, the fixture's pair lines),
  `python3 scripts/e2e_anchor.py` (real HID, vmouse, sudo).

## Pointer jumps the hand did not make

After typing, macOS sometimes undid Wind's "pointer comes to the view" placement a frame later: the
pointer snapped back 82 points on 1 raw count, and speed compensation multiplied that by the level
and flung the view across the screen (recorded 2026-10-30). A pointer step far beyond what the raw
counts of this and the last frame allow (24 screen pt + 8 per count) is taken as it is, never as
hand motion. Only while raw counts are flowing (a trackpad sends none).

## Screen edges

At an edge the zoom clamps the view to a fractional centre, so whole-point placement cannot be
exact there. `placePointer` leaves an axis that does not move untouched (rewriting it pinned the
pointer: a "wall" along the Dock), reads no slip from a clamped shift, and the same-frame second
pass runs only for motion that arrived during the write (an unclosable gap re-placed the pointer
every frame and it shook in place). Measured at 5.3x to 24x: moves along and away from every edge
keep the 1x distance.

### Pinned edges: warp carries (2026-10-31)
Owner report: with the view pinned to an edge and the pointer off centre, panning back toward the
centre shook, "like the window wants to move but isn't allowed"; with Wind's compensation off it did
not.
- **Cause.** A carry by view writes must move the view off the edge and back within the tick
  (183.5, 184.5, then 181.8 at 5.25x, where the edge is 182.86; 1800.5, 1799.5, 1800 at the right
  edge at 8x). When those writes reached different frames, the pinned view jumped out and back.
- **Detector.** `scripts/edge_truth.py` + `tools/viewcap` capture the zoomed screen and compare
  per-frame column profiles. A shift only counts when it explains the change: a real view move leaves
  0.06-0.22 of the unshifted difference, content changing in place (a scrollbar fading in under the
  pointer) 0.8-1. It fails while the old carries run (1-4 shifted frames per 2 s at the right edge).
  With compensation off (`EDGE_BASELINE=1`) one content frame remains at the right edge at 8x, and
  with the fix it is the same.
- **A zoomed warp sets the cursor's SCREEN position.** From the next hand motion on, the pointer reads
  view origin + target / level, exact to 1/level of a point, and the view does not move. Until that
  motion a read returns the target itself (`Magnifier.pointer()` corrects that). Warps are whole
  numbers on the wire (`SLSWarpCursorPosition` converts with fcvtzs), and the 250 ms event
  suppression after a warp is turned off through `CGEventSource.localEventsSuppressionInterval`.
- **So at a pinned edge, on a carried axis, the carry is a warp** to the target's screen position:
  no view write at all. A warp is absolute, so hand motion that arrived since the tick's read is
  added from a fresh read (it was lost as a small step back). It is used only where the view shows
  the target (Inspect pans away from its frozen pointer; a warp there threw it to x = 0).
- Dead ends: a write past the clamp does not move the pointer (macOS carries by the shown centre),
  and running the frame's work 3 ms after the display link did not reduce the shake.
- Measured: `edge_truth` passes at 3x, 5.25x and 8x on both edges; the edges keep 1x speed (69.5 pt
  against 68.8). The explorer's edge scenarios show 1 snap of 0.8 screen pt per run, as before.

### Warp carries and the free axis (issue #529, 2026-11-03)
Tester report (30x, pointer centred, keepPointerSpeed): pushing into the right edge, the pointer flickered
off screen. Log maths and repro: `~/Documents/Claude/research/wind-mac/2026-11-03-issue-529-edge-flicker.md`.
- **A warp takes effect against the view shown at that moment**, which can be after the tick's own view
  write. Planned on the old view while the free axis then moved to the carry's next whole point, the
  pointer was dragged by that floor change (read 1381.5667 for 1380.5667, exactly one point), and
  the next tick took it as hand motion times the level (30-150 pt throws). It is a race: 2 of 56 such
  ticks in his log, 1 of ~200 here with 1-2 ms mouse reports, none with 8 ms reports. So the free axis's
  view is written first (keepPointer=true) and the warp is planned on it; `carryView` holds the tick's
  write there.
- **Without raw counts** (`lockTracking` off, the default) the redo of an undone carry is still taken off
  (it was only inside the raw-count bound): a 10 pt redo at 30x threw the view 312 pt.
- `edge_truth.py`'s first check (`--along 30`) pushes toward and along the right edge with 1-2 ms reports.

### Zoom-pan at a pinned edge (2026-10-31)
Owner report: panning while zooming with the pointer near an edge shook much more than elsewhere.
- **Cause.** The view holds against the hand's direction rather than step back a fraction (a rule
  against one-point back-steps). Zooming in at a pinned edge, the edge's clamp itself moves outward,
  which reads as "against the hand" when the hand moves toward the centre. The view held a fraction
  inside the new clamp; the next frame's level write pinned it to the edge again. So the view went
  back and forth every frame (writes 1683.49, 1681.88, 1684.96, ... at 4x).
- **Fix.** The hold does not apply where the target is an edge's clamp.
- **Detector.** `edge_truth.py` also zooms in while panning from near each edge toward the centre.
  With the view pinned, each frame is the last one scaled about that edge. A pair that a scale plus
  a free shift fits twice as well as the scale about the edge alone is a sideways jump. Main had 7
  such frames at the left edge at 4x; with the fix, 0-1 at 2.5x, 4x and 8x on both edges.

### Zooming at a pinned edge: as Wind on Windows (2026-10-31)
Reference recording from Wind on Windows (3 min, 250 Hz sampler plus Wind's trace): Wind never moves
the pointer. The view origin is `clamp(cursor - view/2, 0, size - view)` per axis, so near an edge the
view clamps and the cursor sits off centre at `(cursor - origin) * level`; zooming re-evaluates the
clamp every tick, so the cursor glides between the centred and the edge position (zooming in it
returns toward the centre, zooming out it slides toward the edge). The Mac does the same: the level
write keeps the pointer's desktop spot. Keeping its screen spot while zooming out (tried) slid the
pointer off what it was on, and near 1x (where every axis counts as pinned) it moved the zoom point.
`cursor_truth` `edgestill` / `edgezoomin` check that this glide is smooth (jerk metric).
`writeAxis` snaps a centre within 0.002 of a whole point onto it: float noise (500.0000 read back as
499.9991) dropped the floored view a whole point for a frame, and the drawn cursor uses the same value.

### The cursor near an edge: exact placement (2026-10-31)
With the view pinned the cursor moves across the screen. Whole-point carries there showed as hops of
a level's pixels every few frames. `cursor_truth.py` edge scenarios (`edgepan`, `edgehold`: near the
right edge, pan toward the centre at a steady level / while zooming in, a report every 2 ms) flagged
a frame as a jerk when its step was off its neighbours' median by more than half. Main: 2-13% of
frames.
- A pinned axis is now placed on the exact aim by the warp (1/level of a point), every frame the aim
  is half a screen pixel away; a free axis still carries whole points.
- "Pinned" is judged on the centre as written this frame (after the level write). Last frame's
  centre sits a fraction inside the new level's edge while zooming in; read as not pinned, the carries
  went back to whole points, and zooming at an edge hopped the cursor 20-30 px.
- Now 0-1.8% at 4x and 8x (the input's own 3-or-4-reports-per-frame rhythm), centred zoom-pan
  steady (0%).

## Wobble (measured 2026-10-29)

The real pointer's screen offset from where the view puts it was measured each frame during
real-HID sweeps (a `wobble` line in the verbose log), at 4x and 10x:
- Typical (p95): 4.6 screen points while moving, which is one frame of hand motion before the
  next view write, with or without `keepPointerSpeed`.
- Largest single frame: 18.6 points.
- At rest: 0.

`e2e_mouse` fails if p95 rises above 8.

### Wind's own cursor (experimental, `cursor = "wind"`, 2026-10-31)
With the view locked on the pointer, the real cursor still wobbles: the zoom shows the whole-point
centre, so the cursor sits `frac(pointer) * level` pixels off the screen centre and that changes
every frame (owner: "zoom-pan still wobbles"). Measured as the per-frame change of the cursor's
screen offset divided by the level: mean 0.25-0.65 pt, p95 1.0-1.6 pt, panning or zooming.
- Wind hides the real cursor and draws the current one (`NSCursor.currentSystem`, pixel-compared
  every 0.1 s; render makes it transparent instead, see "The real cursor while Wind draws its own") in a click-through window at `pointer - exact centre + shown centre`:
  where the cursor would be if the zoom showed the exact centre. Following the pointer, the exact
  centre is the pointer itself, so the cursor stays on the screen centre: 0.00 by the same measure.
  Clicks still land at the real pointer, under one desktop point from the drawn hotspot.
- It is an image layer in a click-through window that covers the screen and never moves; only the
  layer moves. Before EVERY view write of a frame (carries and level writes come before the frame's
  last write) the layer is moved to where that write shows the cursor and the move is flushed
  (`SkyLight.beforeWrite`), except a carry's first write. Inspect's crosshair is built the same way. See "Seeing the zoomed screen".
- Cost: the compositor magnifies it like any window, so it is softer than the system pointer at
  high zoom (`research/wind-mac/2026-10-29-smooth-upscaling-and-cursor.md`).
- Game lock: "hidden" cannot tell a game any more, so it uses the draw engine's rule (the pointer
  stops while counts come, 6 ticks), and once locked it lets go only after 3 ticks of the pointer
  following the hand (a view shift drags the held pointer, sometimes a tick late).
- `e2e_mouse` checks it against WindowServer (window bounds, real cursor hidden and back at 1x,
  game lock); `WIND_CURSOR=wind` runs any suite with it.
- A window of another process stacked above its panel (a system alert, a password prompt) would cover it:
  the real cursor shows instead until that window closes (`Magnifier.cursorCovered`, see "System prompts").

### The real cursor over the Dock (owner report 2026-11-02)
Zoomed (render, or Transform with Wind's cursor), hovering the Dock showed the real, unmagnified cursor
("a tiny version of the cursor"). Entering the Dock, WindowServer shows the cursor again, and while the
pointer is in the Dock it refused Wind's re-hide: `CGXCanConnectionSetCursor` is false there for a
background app, even with `SetsCursorInBackground` (the hide only bumped Wind's own count). Measured:
the real cursor showed for 89% of a Dock hover, one 8 s run.
- While Wind owns the cursor image, hidden (Transform with Wind's cursor, Inspect) or shown transparent
  (render, `ClearCursor`), it also sets the connection property `AlwaysOwnsCursor`
  (WindowServer's `zoomwindow-owns-cursor`, what macOS's zoom window uses): WindowServer then accepts
  Wind's hide, show and cursor set anywhere. Render needs it too: over the Dock the same gate refuses
  the transparent set, and the Dock's own arrow would show unmagnified. `SkyLight.setOwnsCursor` /
  `updateOwnsCursor`: set before the hide or the transparent set; dropped only once Wind neither hides
  the cursor nor shows it transparent, and after the show (`realHide`) or the app's cursor put back
  (`ClearCursor.stop`); the give-back must come first, or a show over the Dock is refused and the cursor
  stays hidden at 1x (measured). State: `ownsCursor`. Without it for the transparent cursor, `e2e_draw`'s
  render Dock check saw the real cursor in 40 of 40 samples (2026-11-02); with it 0.
- The shown state is checked every frame (one byte of the shared scoreboard), not every 0.1 s: the
  real cursor now shows for at most one frame at the Dock edge (0.7-6.8 ms measured, all engines).
- An app switch (Cmd+Tab) also shows it. With the pointer still the display link sleeps, so the
  re-hide waited for the next mouse move (about 0.7 s per switch in the test, as long as the pointer
  stays still in real use). Wind wakes the link on `didActivateApplication`: 2-15 ms now.
- `e2e_draw.py` hovers the Dock icons at 3x on render and on Transform with Wind's cursor (never
  clicks there) and checks the real cursor stays invisible (hidden, or the system cursor reads as
  Wind's transparent one), and shows at 1x with the pointer still in the Dock, `ownsCursor` dropped. It also Cmd+Tabs between two windows of `tools/twin` with the pointer still.
  Research: research/wind-mac/re/2026-11-02-dock-cursor.md.

### Screenshot mode and the colour sampler (owner report 2026-11-01)
"One big crosshair in the centre and a small free one; highlighting an area is bugged when zoomed."
Cmd+Shift+4/5, `screencapture -i` and NSColorSampler capture every event, track the pointer in desktop
points and draw their own cursor: screencapture forces the real cursor visible (Wind's re-hide does not
win), and `NSCursor.currentSystem` reports its 64x40 crosshair with the coordinate label baked in. Before
the fix: render drew Wind's copy magnified at the view centre while the real one showed unzoomed at its
desktop place, the selection band (owner screencapture, level 2147483631) stacked above the overlay at
1x until the prompt watch handed over mid-drag (the view jumped); Transform showed both cursors on top
of each other with a lagging label. On both, Wind's cursor went into the saved PNG, window mode (Space)
highlighted and saved Wind's full-screen window, and the sampler picked Wind's cursor (magenta probe).
- `PointerTakeover` polls 10 times a second while zoomed, off the main thread (SLSAreEventsCaptured
  waits on WindowServer: p99 6 ms, max 11 ms): the launchd name
  `com.apple.screencapture.interactive` (checked in only during an interactive capture), else
  `SLSAreEventsCaptured` plus an on-screen window owned by screencapture or ColorSampler (events
  captured alone might be a menu). While it is up Wind draws no cursor (the real one shows, magnified by
  WindowServer like macOS Zoom does), render hands over to macOS's zoom at once (`DrawZoom.checkPrompts`),
  caret hiding and the game-lock detector stand down. When it ends Wind hides the real cursor and reads
  the shape at once, waking the idle display link (it lingered until the next pointer move, 7 s).
- Every Wind window carries `IgnoreForScreencaptureWindowSelection` (`SkyLight.ignoreForWindowPicker`):
  window mode picks the topmost window with visible pixels under the pointer, click-through or not;
  `sharingType = .none` did not stop it.
- Measured by `scripts/e2e_screenshot.py` (both engines, 3x, Wind's cursor as the magenta probe): no Wind
  pixels on the zoomed screen during selection, drag and Cmd+Shift+5; the saved PNG starts exactly at the
  point under the press (a `shotkit coords` window gives every desktop point its own colour); window
  mode saves the test window; the sampler picks the 1x colour; render hands over 160 ms after the
  hotkey; Wind's cursor is back 160 ms after the shot. Before: 17 of 26 checks failed.
- macOS quirk: with tools/cursorcap running, the band END lands up to ~6% of a zoomed drag past or short
  of the pointer (also without HID gain; never at 1x or without the capture). The test allows it.
- **The view holds still while the mode is up** (owner 2026-11-01, on the hand-over build: "wobbly in free
  mode, and when you select an area it becomes very choppy and lagging"). Following the pointer every tick,
  the real crosshair (WindowServer draws it from the pointer of each composite) and the view (Wind's last
  write) showed different pointer times, so the crosshair wobbled 10-30% of moving frames; the band (redrawn
  by screencapture 1-2 frames after a zoom write) slid back on screen whenever the view moved first, and the
  pointer read stepped back up to 6 pt right after view writes (baseline: research/wind-mac/re/2026-11-01-
  screenshot-smooth-baseline.md). Now `Magnifier` holds the view where it was on entry (no jump) and glides
  it only when the pointer enters a 15% margin, to 10% past the pointer, over 250 ms (`stillViewTarget`;
  `WIND_STILL=margin,lead,glideMs` in test builds); a level change zooms about the pointer; no pointer
  placement while held. When the mode ends the view glides back to the pointer (the caret return, 160 ms).
  The crosshair then travels over a steady picture, as at 1x.
- Measured by `scripts/screenshot_truth.py` (`cursor_screen`/`band_screen`: residual from a 5-frame line and
  back-steps against the hand, valid whatever the view does), judged A/B in one session 2026-11-01, owner's
  setup and Transform, before ; after: free-mode crosshair back-steps 2-17 of ~100 per run ; 0 at 3x and 6x,
  pointer back-steps 0-7 ; 0, crosshair residual p95 at 3x 1.4-7.5 ; 3.0-3.2 px (1x: 3.6-6.5). Drag at 3x:
  band back-steps 18-25 of ~45 ; 1, crosshair residual p95 9-12 ; 5-6 px. At 6x the test drag is longer
  than the 320x180 pt view, so the view glides during it: band back-steps 17-21 ; 5-12, band residual p95
  24-46 ; 14-29 px. Frames by eye (cursorcap PNGs): before, the band corner flips between two places 11 px
  apart frame after frame behind a crosshair pinned at the centre; after, the corner stays on the crosshair.
  Data and frame montages: research/wind-mac/re/2026-11-01-screenshot-smooth-judge/.
- View write timing does not fix it (2026-11-01, `-smooth-ideaB.md`): inside the HID tap the zoom write and the
  event fought (pointer flung corner to corner, or carried twice with keepPointer=false); right after the event
  or 3-6 ms after the display link the view lagged and 50-96% of frames jumped; a view a tick behind while
  dragging did not line up with the band; WindowServer's eased writes (speed > 0) restart on every target and
  never catch a moving pointer. The display-link tick is the best write time found; a still view removes the chop.
- Not handled: plain Cmd+Shift+3 or a recording while zoomed still contains Wind's cursor (and on render
  the magnified overlay, by design: screenshots show what is seen). Mission Control briefly showed the
  real cursor next to Wind's (survey 2026-11-01). Research: research/wind-mac/re/2026-11-01-crosshair-*.md
  and 2026-11-01-cursor-modes-survey.md.

### Wind's own screenshot selection (`ownScreenshot`, default on, 2026-11-02)
Owner on the held-view build: "still choppy", the crosshair and box jump. Cause: screencapture draws its
crosshair and band at whole desktop points (the real cursor under zoom too), so magnified they jump `level`
screen pixels per point, and its windows (touchshield 1498, band 2147483631, real cursor 2147483630) sit
above anything Wind can make. So while Wind is zoomed it runs the area shortcuts itself (`WindShot.swift`):
- The event tap swallows the user's area shortcuts (com.apple.symbolichotkeys 30 = save, 31 = clipboard;
  macOS's defaults Cmd+Shift+4 / Ctrl+Cmd+Shift+4 when absent, nothing when switched off; a Wind bind on the
  same keys wins), so macOS's tool never starts (a swallowed hotkey at the HID tap starts nothing, measured).
  Not with `ownScreenshot` off, not during a game lock or a macOS screenshot/sampler mode.
- A macOS selection started from the shortcut some other way (`screencapture -pdin -z keyboard.selection`, `.clipboard`
  for the copy one; e.g. while Wind was paused) is swapped for Wind's when Wind zooms in, before the press:
  Wind ends it with SIGKILL (it ignores TERM, INT and HUP while its UI is up; WindowServer drops its cursor lock
  with the connection) and PointerTakeover ignores it for 1.5 s while it goes. A drag already under way stays macOS's.
- At 1x too (owner 2026-11-02): the shortcut starts Wind's selection at any level, drawn in Wind's panel over the
  hidden real cursor while unzoomed, so a selection (and a drag under way) goes on unchanged when the zoom comes or goes.
- While it is up: the button is the selection's (swallowed; drags reach apps as plain moves, since dropping
  them would stop the pointer), Escape cancels, Space toggles window mode before the press (Wind picks the
  topmost ordinary window under the crosshair, off the main thread) and moves the box while held during a
  drag, Option grows the box from the press (its centre), Shift pressed while dragging keeps the edge the
  hand moves first (the other axis stays where it was), Ctrl at the release copies, except a Ctrl still held
  from a Ctrl+scroll zoom during the selection (the owner's wheel zoom; that Ctrl is the zoom's, so it saves).
  Option and Shift act on their press, so the hotkey's own Shift is no lock. Wind's binds (zoom keys, mouse buttons, wheel) still work; other keys,
  buttons and scrolls go nowhere, as in macOS's mode. Caret and focus tracking stand down.
- Drawn from Wind's pointer model where Wind's cursor would be: render in its overlay (`ShotLayers` in the
  cursor's commit, the anchor at its desktop point through the current view); Transform in a click-through
  panel in desktop points, its crosshair moved before every view write (`SkyLight.beforeWrite`) like Wind's
  cursor, whichever cursor is set (the real one is hidden meanwhile). The view follows the pointer as usual.
  Sizes are desktop points, magnified (like macOS's crosshair under zoom). No coordinate or size label: macOS's at 1x shows none (owner 2026-11-02).
- On release: `screencapture -p -R x,y,w,h` (`-c -R` for the clipboard, `-p -l id` for a window), so macOS
  writes the file with the user's settings. `-p` reads `location-screenshot` (not the old `location` key,
  macOS 27) and `show-thumbnail` (file 5.7 s later with it on, at once with it off), measured 2026-11-01.
  `-R` takes whole points (a fractional rectangle grows outward), so each corner of the drawn box goes to the
  nearest point (`shotRect`): the saved edges are within half a point of the drawn ones. Wind's click-through
  windows, hidden ones too, get `sharingType = .none` until the tool exits (screencapture then leaves them
  out, measured): Wind's cursor window comes back on the tick after the release, while the tool is still
  capturing, and was in Transform's shots when only visible windows were excluded. No implicit animations on
  the selection's layers: a new label text cross-faded over the old one. On render the floating thumbnail is captured and drawn magnified (no hand-over).
- Chosen 2026-11-02 over covering macOS's own (branch `drawshot-cover`: render only, with the overlay's space
  raised above screencapture's level 400 and macOS's crosshair left at its 1x size over the magnified picture,
  the picture frozen while dragging; Transform not fixable, its cursor is magnified and locked to
  screencapture). Report: research/wind-mac/re/2026-11-01-drawshot-cover.md, judge 2026-11-02-drawshot-judge.md.
- Measured (`scripts/e2e_screenshot.py`, the own-selection checks on both engines; `scripts/drawshot_truth.py` with `tools/probecap`,
  probes magenta crosshair, yellow far corner, cyan anchor), 3x/6x, against macOS's own (baseline above):
  free-mode crosshair jumps over half a point 0% on render, 0-3.8% on Transform (macOS's: 10-28%); box corner
  in the same frame as the crosshair (max 1.8 px off); corner back-steps on screen 0-3 of 38-57 moving frames
  (macOS's band: 14-23 of 30-46). Behind the pointer: render 2.0 frames (3.8-4.6 pt), Transform 1.3 (macOS's
  crosshair about 1); render's cursor has the same lag. On Transform the box's anchor still moves with the
  content in whole points (the zoom itself). Report: research/wind-mac/re/2026-11-01-drawshot-own.md.
- Not done: window mode's camera cursor (the crosshair stays); Cmd+Shift+5, a selection started from its
  toolbar and the colour sampler keep the hand-over above, as does `screencapture -i` started by another app.
  Render's crosshair is 2 frames behind the hand (its cursor's lag, not worked on).

### Seeing the zoomed screen (ground truth, 2026-10-31)
Wind's model said its cursor was steady (0.00) while the owner saw it wobble a lot. The zoomed
picture CAN be captured: a ScreenCaptureKit stream with `showsCursor = true` whose filter excludes
only a process without windows is WindowServer's zoomed output, one frame per refresh (144 Hz). A
filter that excludes any app with a window on screen, or `showsCursor = false`, gives the unzoomed
desktop, as does `screencapture` (`SLSSetZoomScreenShareOptions` changes nothing here).
`scripts/cursor_truth.py` uses it: the test build draws a magenta block for Wind's cursor and the
crosshair (`WIND_CURSOR_PROBE`), `tools/cursorcap` finds it in every frame, and the run fails when
more than 3% of frames jump by over half a desktop point. Findings (virtual mouse, 4x/7.3x/12x):
- **A moved window reaches the screen 1-2 frames after the zoom write.** The old cursor (a small
  window moved with `setFrame` and flushed before the write) jumped whole points times the level on
  90-97% of frames while panning (mean 1.4-5.7 pt per frame), the crosshair on 31-90%. A layer
  moved inside a window that never moves lands with the zoom.
- **Every write needs the cursor moved first.** Carries and level writes come before the cursor
  was moved, so a frame could show the new view with the old cursor place (0.3-6% of frames).
- `+[CATransaction synchronize]` after the flush made it worse (the zoom write then missed the frame
  the layer made: 1-6% of frames jumped ahead).
- A carry's first write (keepPointer=true, overwritten at once) is not followed: two cursor moves
  in one frame let the second miss it (a 95 pt crosshair flash in Inspect).
- Now: cursor and crosshair 0-1.2% of frames, all one-frame blips that come straight back. Wind's display
  link fires about 0.4 ms before the frame's display time, at the moment WindowServer starts its
  update, so the layer commit and the zoom write race it. Running the frame's work 2-4 ms after the
  link fires (`wcur delay 2`, test channel) left 1 blip in 4 runs against 9; not on by default
  (its effect on latency is not measured).
- The native cursor CAN be measured this way when it has a findable shape. Test-only, a set cursor
  that is a magenta block (Wind sets it with SetsCursorInBackground, as the nudge experiment on
  branch `try/native-cursor-subpoint` did) shows the real cursor's wobble on screen: 21-41% of frames
  jump at 4x and 7.3x (slow and medium pans, zoom-pan 15-24%). That is the owner's report, now seen.
  Nudging the cursor's hotspot each frame by the fractional offset (that branch) made it WORSE, at
  40-58%: a cursor image change and the zoom change reach the screen on different frames. Not kept.
- An unzoomed cursor window is not possible: `kCGSWindowIsMagicZoomTagBit` is bit 43 (SkyLight's
  tag-name table is indexed by bit, 16 bytes per entry), and `SLSSetWindowTags` on an own window
  returns 0 but leaves the tags unchanged (measured: the block stayed magnified).

### Whole drawn points (2026-10-31)
The carry places the pointer on the aim's whole point (`floor(aim) - floor(pointer)`) in the hand's
direction once the aim is half a point away; toward-zero left it up to a point behind, and native
motion plus a carry then crossed two drawn points in one frame (slow pan at 4x: 0,2,0,1 instead of
1,1,1). The smoothed aim used while the level changes trails the hand target by at most 1.5 pt (from
rest it trailed by 9 pt and carried it in one frame). Explorer, zooming scenarios at 2.2/7.3/15.7x:
12 flags against main's 24, no snaps or back-steps.

## Caret following

- **A caret outside its element.** A caret whose centre lies outside its focused element's frame (plus 8 points)
  is a bad report and is treated as no caret: a newly focused field is followed as a whole, a caret move inside
  it is not. A port of Windows #561 (an Electron dialog's fixed caret below its input) and #278; preventive, no
  Mac repro is known (2026-11-22). Pure rule `caretInsideElement` in `WindCore/CaretFilter.swift`, cases shared
  with Windows in `tests/fixtures/shared/caret_cases.txt`.
- **Keys that go to a background panel (Spotlight, 2026-11-23).** Spotlight (Cmd+Space) is a panel of
  `com.apple.campo` (shown as "Siri", layer 23) that takes keyboard focus without activating: the frontmost
  app and `didActivateApplication` stay on the app behind it, so Wind kept asking that app for its caret.
  Before each key poll Wind reads the system-wide `AXFocusedApplication` and attaches to it when it is not
  the attached app (`followKeyFocus`); after Escape the next key attaches back. Its search field answers
  an empty range one line above the field (y 260 for a field at 290-348) while its characters are where
  they are drawn, so a zero-width insertion point outside its field is measured from the character before
  it. `e2e_caret.py` types into Spotlight (Cmd+Space on the virtual keyboard, Escape to close) and into the
  TextEdit window behind it after closing.
- **Parked TUI cursors.** In terminals, a caret in the last two columns of the text area is a TUI's
  parked cursor and is ignored. Claude Code parks it at the right edge on every space.
- **Chromium.** Chromium browsers get `AXEnhancedUserInterface` while they are frontmost (switched
  off when they lose focus and when Wind quits). Without it Chrome sent no caret after a zoom-in;
  turning it on only at zoom-in was too late for the first keys.
- **Chromium shells (ChatGPT, 2026-11-07).** An app with Chromium renderer helpers in its bundle
  (Electron's `Frameworks/<X> Helper (Renderer).app`, or a framework's `Helpers/`, like ChatGPT's
  `Codex Framework.framework`) that is not in the browser list. ChatGPT (`com.openai.codex`) refuses
  both switches (`AXManualAccessibility` -25205, `AXEnhancedUserInterface` -25208 on the app) and keeps
  its web content out of the tree: the window is six empty groups and the focused element a native
  one in the title bar. Reading the application element's role, subrole and description turns the tree
  on (bisected: reads of the window's elements, setting either switch on the content view, waiting,
  typing or clicking did not). Wind does that on attach and again on every key press while zoomed.
  Even then its text has no character bounds (`AXBoundsForRange` and the text-marker bounds give an
  empty rect), so the caret comes from the frames of the field's `AXStaticText` runs: exact at a
  run's end, estimated by character share inside a run (line by line when it wraps), and past the
  run's end by one average character per trailing space (a run leaves them out). A text field whose
  caret cannot be measured on one read keeps Wind's last caret inside it instead of publishing the
  whole field as focus (the view jumped to the field and back while typing).
- **Key-press poll.** Every key press while zoomed also polls the focused element 40 ms later, so
  tracking never depends on an app's notifications alone.
- **Tests.** `scripts/e2e_caret.py` types real keys (the Karabiner virtual keyboard in
  `tools/vmouse`) into TextEdit, Terminal, Safari, Chrome and Claude Code, and checks the caret
  stays in view on every key.

Terminal apps move the AX caret around in bursts while redrawing (Claude Code's status line,
hints). The tracker publishes a caret only after it has held still for 60 ms (at most 250 ms
when it never settles), so the view follows where the cursor settles. The view-owner rules are a port of Wind's `view_target.h`.

## Testing without a person

- `scripts/e2e.py` drives Wind through the test command channel. Synthetic input goes through the
  real event tap. Warps are only valid at 1x.
- `scripts/e2e_mouse.py` uses `tools/vmouse` (Karabiner's DriverKit virtual pointing device, root
  socket) for real HID motion: pointer speed at 1x/4x/10x, a sweep for snaps, Inspect.
  `CGEventPost`, `IOHIDPostEvent` and `IOHIDEventSystemClientDispatchEvent` relative motion either do
  not count as hardware motion or are refused.
- `tools/fakegame` must be an app bundle launched with `open`: a background command-line binary
  cannot take focus, and disassociation only applies to the frontmost app. Skipped while the screen
  is locked (`loginwindow` in front).
- The colour filter is checked by reading the display transfer formula back (`scripts/gamma.py`).
  It is the display transfer formula (`CGSetDisplayTransferByFormula`, `ColorFilter` in `Magnifier.swift`): each
  channel's max is its warmth gain, sRGB-encoded, times brightness. Warmth follows the Windows scale (#597,
  `WindCore/ColorMath.swift`, a port of `src/color/color_matrix.h`): 0-50% is Night light's 6500 K to 1200 K,
  linear in Kelvin; 50-100% fades the last green out evenly in sRGB terms, so 100% is pure red. Both
  platforms check the gains against `tests/fixtures/shared/color_cases.txt`.
- The screen colour (Warmth, Brightness) is session-only, as on Windows (#601): it applies at once, but
  every plain start puts `warmthPct`/`dimPct` back to their defaults in config.json before the first config
  load (`AppDelegate.resetSessionColour`, `WindCore/SessionColour.swift`; only those keys change, an
  unreadable file is left alone). A relaunch Wind caused itself keeps them: the `--keep-colour` launch
  argument, or the `keepColourQuitAt` defaults marker a quit leaves when a permission was asked for in the
  15 minutes before (macOS's "Quit & Reopen" after the Screen Recording grant); the marker counts for 60 s
  and is cleared at every start. `satPct` (Windows' Saturation) is in the list too and resets once Config
  has it (#599 port); the tray-in-profile half of #601 is Windows-only (no profiles on the Mac).
  `scripts/e2e.py` checks both starts.
- The Settings window (a WKWebView page) is checked by `scripts/e2e_settings.py`: the test-only
  channel command `settings js <base64>` runs JavaScript in the page and writes the result to
  `js.json`; the script then reads config.json and the config Wind runs on (`config` in state.json).
- **Typing tests:** macOS opens Keyboard Setup Assistant for Karabiner's virtual keyboard. Register
  its type once with `sudo defaults write /Library/Preferences/com.apple.keyboardtype keyboardtype
  -dict-add "592-1452-0" -int 40`. The harness also closes the assistant and refocuses the window.
  The harness types only when the focused window is the test's own (`focusedWindow` in state.json).
  Claude Code is started with `CLAUDE_CODE_DISABLE_TERMINAL_TITLE=1` so the window keeps its
  WINDTEST title.
- `screencapture` captures the desktop before the zoom, so screenshots never show the zoomed view.

## Health log (`Health.swift`, 0.11.2, 2026-12-23)

Some bugs cannot be made to happen on purpose (the small dot beside the pointer, #661). Wind keeps
`~/Library/Logs/Wind/health.log` (test builds: `.../Wind/test/`) across launches, one `<time> <kind> key=value`
line per event, rolled to `health.1.log` at 4 MB; wind.log starts fresh each launch and keeps five, too few
for days of use. The owner says "I used the Mac for a few days"; `scripts/health_audit.py` reads it.

- **leak**: a sampler thread (10 Hz, only while `SkyLight.forceHidden`, not during screenshot mode or a ClearCursor
  stall) reads whether the real cursor is shown and not Wind's transparent one. Three samples in a row (0.2 s)
  start a leak with engine, image size, front app, ClearCursor and DrawZoom state and small windows near the
  pointer; the end gives its length. One sample is a blip (counted in the hourly summary). Over 10 starts a
  minute only counts (`leak-flapping`), so a flicker cannot push days of history out.
- **guard**: the crash guard writes `wind-gone` after its recovery; with no `quit` before it, the audit calls it
  a crash (`hang` before it: Wind quit itself, main thread stuck 3 s with the overlay up).
- **lockup** (with `drawnCursorShown`, `screenLocked`: MB25), **engine-fail**, **capture**, **display**,
  **stall** (a tick of 250 ms or more, not after display sleep), **clear-stall**, hourly **summary**.
- **launch** has `scoreboard=`: 0 means the cursor page lookup failed (27.2.1 changed the prologue it checks,
  0.11.1), and then the re-hide after macOS shows the cursor does not run.

`scripts/health_truth.py` makes real leaks (`leaktest on|off|glimpse <ms>`, test builds) and checks each event
against `tools/sckcap` (two ScreenCaptureKit streams with and without the cursor, paired by frame: calibrated
93/93 at 1x, 0/61 zoomed).

## Saturation (`satPct`, #599, 2026-11-22; built without an on-screen run)

Windows applies saturation first in its colour matrix (each channel toward or away from the Rec.709 luma), then
warmth and brightness, floored at 20%. The Mac's display transfer formula is per channel and cannot mix them, so
`Saturation.swift` puts a click-through window on each display at `DrawZoom.overlayLevel - 1` (above every app,
the Dock, Wind's cursor panel and the crosshair; below render's overlay) holding a `CABackdropLayer`
(`windowServerAware`, what NSVisualEffectView uses) with a `CAFilter` `colorMatrix`: `saturationMatrix` in
`WindCore/ColorMath.swift`, checked against Windows in `tests/fixtures/shared/color_cases.txt` (`sat` rows).
It acts in composition, before the transfer formula, so the order is Windows'.
- 100% puts nothing on screen (no window); back to 100 and at quit the windows close. They die with the process.
- `sharingType = .none` and `IgnoreForScreencaptureWindowSelection`: screenshots show the real colours, as with warmth.
- Render: its capture leaves these windows out (also updated on a running stream) and the overlay filters its own
  picture (`DrawZoom.saturationChanged`, `image` and `metal`), so the colour is applied once whatever the capture
  does with `sharingType`. Backdrop: the engine's backdrop gets the filter and these layers hide while it is up
  (`covered`), so no backdrop samples another. Transform: macOS's zoom magnifies them like any window.
- The hardware cursor is never filtered; neither is Wind's drawn cursor on Render and Backdrop.
- Cost: only when not 100%. A full-screen backdrop keeps WindowServer compositing it, so full-screen video and
  games lose direct scan-out (more power). Every damaged rect below is re-filtered; at 1x the backdrop is per
  pixel, so no keep-alive (Backdrop's engine needs one only because its zoom maps damage elsewhere).

On-screen check (one run, `satPct` 20, then 150, then 100; the e2e suite only checks the windows exist):
1. 1x: colours calmer at 20% (red text greyish but readable), stronger at 150%; nothing clickable changed, hover
   and tooltips in apps work, scrolling a Terminal and a playing video stay filtered (no unfiltered patches).
2. Each engine zoomed (Transform, Render Nearest and xBR, Backdrop): filtered once, no double strength, no
   unfiltered frame at zoom in or out beyond a single frame; `pan_truth.py` and `hitch_truth.py` as usual.
3. Cmd+Shift+3/4/5 and Wind's own selection: saved images show the real colours; window mode does not pick Wind.
4. Power: Activity Monitor's WindowServer energy at 1x with a video playing, 100% vs 20%.
5. Back to 100%: no Wind window left (`state.json` `saturation.windows` empty); a display unplugged or added while
   at 20% keeps one window per display.

## The owner's mouse (Razer Basilisk V3 Pro, 2026-10-30)

Its onboard profile (from Windows) sends: side buttons = mouse 4/5 (Wind zoom), wheel tilt =
Ctrl+C / Ctrl+V, the two buttons behind the wheel = F9 (front) / F8 (rear). Karabiner's default
function keys turn F8/F9 into play/pause and fast-forward AFTER complex modifications, so match the
plain `f8`/`f9`. A Karabiner rule limited to vendor 5426 / product 170 maps F9 -> F18 (Wind
`inspect`), F8 -> F19 (Wind `hideCursor`) and wheel tilt -> Cmd+C / Cmd+V in every app (in Terminal,
Ctrl+C would interrupt). The rule lives in `~/.config/karabiner/karabiner.json`, not in this repo.

macOS has key codes for F1-F20 only, so Wind cannot bind F21-F24. A second rule in the same file
(all devices, 2026-12-13) maps F24 -> F13 and F23 -> F16 (F14/F15 are macOS brightness keys).
Since 2026-12-21 it maps F24 -> mouse button 9 and F23 -> button 10 instead (Wind `mouse8` zoom in, `mouse9` zoom out):
keys never reach Wind under Secure Input (password fields), mouse buttons do. Backups: `karabiner.json.bak-2026-12-21`, `config.json.bak-2026-12-21`. A plain F1-F12 is a media key on the Mac (F1 =
brightness) unless Fn is held or "Use F1, F2, etc. keys as standard function keys" is on.

## The tick's phases (`Magnifier.step`, 2026-11-18)

`step(_:)` is a short driver over private phase methods in `Magnifier.swift`, called in this order.
A `TickCtx` struct carries the tick's locals from phase to phase; Wind's own state stays in members.
- `beginTick`: dt, the zoom direction, the render engine's cold-start gate (nil ends the tick before
  `zoom.tick`), then `zoom.tick`.
- `writeLevelFirst`: a new level is written at the current view, before the pointer is read.
- `readPointer`: the one pointer read of the tick, and the pending lock deltas.
- `endSessionAt1x`: at 1x and not zooming, it ends the session and lets the link sleep (true ends the tick;
  the 1x screenshot selection ends it without pausing the link).
- `startSessionIfNeeded`, then `readRawAndHoldBack`: raw counts and the held-back far read.
- `detectLock`, `resolveOwner`: the game-lock detector, then who owns the view.
- `computeTarget`: the view this tick wants (Inspect, a lock, or the owner's case; the `.mouse` case is one block).
- `commitView`: clamp, crosshair and Wind's cursor, then `write(lv)`. `finishTick`: the plain read after
  the writes, the carry model for the next tick, and the idle sleep.
After `readRawAndHoldBack` a `defer` in the driver makes this tick's raw counts the previous ones
(`prevRawMotion`, `prevRawStep`) on every exit. Keep it in the driver, never in a phase.
On Backdrop and Render with the overlay already up, the driver opens one `CATransaction` for the whole tick
(declared before that `defer`, so it commits last): the view (`layout`) and the drawn cursor (`updateCursor`)
nest in it and reach WindowServer in one commit instead of two (2026-12-24). Not on Transform, whose cursor
and crosshair flush before the zoom write, and not on the tick that orders the overlay in.

## One read per tick (2026-10-30, after the explorer)

`scripts/explore.py` drives the virtual mouse through corners, edges, edge <-> centre and zooming
at 7 levels and flags snaps, back-steps, glue, shake and speed from the frame log. It found that
every layered fix (same-frame second pass, slip, post-write absorb, settled reads) fed pointer
reads taken right after a zoom write into the hand target at the level gain. Those reads can be a
whole point off (a keepPointer=true recentre after a keepPointer=false carry changes the floored
centre) or tens of points off for a few ms near edges while the level changes. Three independent
analyses and a review (workflow) led to one mechanism:
- the level is written first everywhere (at the new level's clamp), then the pointer is read ONCE;
- the hand is measured against Wind's computed carry (`p + whole points`), never a read-back;
- a carry is keepPointer=true to `a`, then keepPointer=false to `b`, and the view ends centred where
  the carry lands the pointer, so no later write changes the floor in the same frame;
- at the far edges Wind writes a centre one point past the clamp, so the compositor's
  floor-then-clamp lands exactly on the edge (the pointer no longer flips 1920 / 1919.15).
Explorer, full run: 336 issues before, 162 after. Speed while zooming matches a fixed zoom.

### Edges and the hand bound (2026-10-30, second round)

- **Both edges are written past the clamp**: a centre at or past the clamp is written a point
  beyond it, so the compositor's own clamp lands exactly on the edge. A centre even a fraction
  inside the near clamp pushed a pointer on the edge inward at every level step (probe: steady at
  0 with `half` or `half - 1`, drifting 0 -> 1 pt with `ceil(half)`).
- **The level-first write re-pins an edge-pinned view at the new level's edge** (centred mode
  only). Last frame's "one past the old clamp" centre is inside the new clamp when zooming in;
  traced with `logLevel` 3 (every zoom write): the pointer crept 0.04 -> 0.48 -> 2.5 pt.
- **Edge-pinned axes measure from a read**: there the frame's last write puts the view back on
  the clamp after the carry, and the carry comes out short (0.54 of 2 pt). On such an axis the
  next tick measures from a read after the writes, when raw counts flow and it is within 2 pt.
- **Hand steps are bounded by raw counts, per axis and signed**: each tick's counts (this and the
  last) allow up to 6 screen pt per count with the hand and 2 pt against it. A step against the
  counts is a push (macOS, a clamp) and its return a frame or two later is discounted too; a carry
  macOS undid and re-applied a tick later is discounted only when the step matches it.
- Explorer, full run (7 levels): 336 issues at the start of the day, 162 after the one-read
  design, then see the commit for the final count. Natural turns are not flagged; snaps and
  back-steps are spikes that resume the earlier direction.

### Panning while zooming (2026-10-30, third round)

- **The view follows the hand's exact path (handTarget), not where each carry landed the pointer.**
  Carries come in whole points, so following them stepped the view 1, 3, 1, 2, 3 points per frame
  for an even hand; zooming in magnified that into a visible shake (owner: diagonal up-left while
  zooming in). Fixed-zoom unevenness fell from 0.60 to 0.22 points per frame. The pointer trails the
  view by under a point.
- Against the way the raw counts say the hand is going, the view holds rather than stepping back
  a point for a fractional target correction; with the hand still (no counts this or last frame),
  the target is kept while the pointer is within 2 pt of it.
- **The raw-count bound learns points per count** (macOS acceleration, EMA) and allows 2x that on the larger of this and the last tick's counts,
  between 1.2 and 6. A fixed 6 let a one-point carry error through at 30x (30 screen pt on 6
  counts). Motion over the bound but with the hand is taken 1:1, so the target never falls behind
  the pointer.
- A write that would only move the centre within the same whole point at the same level is
  skipped (the zoom would show the same picture).
- **Dropped frames:** zooming makes macOS drop frames (3% zooming with the hand still, 7-9% when
  panning at the same time, 14% zooming out, against 0-1% panning alone). A dropped frame doubles
  one step; that stutter is the compositor's. Folding the level into the carry's first write cut
  drops to 4% but a carry at a level changing in the same frame lands off the model (back-steps),
  so it was not kept.
- The explorer's `uneven` check measures whole-point view steps per 7 ms at 2x and above during
  diagonal pans while zooming in and out, all four directions.

## What macOS does inside (reverse-engineered 2026-10-31)

Static analysis of SkyLight in the macOS 27.2 shared cache (`ipsw dyld disass`), plus experiments.
Full report: `~/Documents/Claude/research/wind-mac/2026-10-31-macos-zoom-re.md` (notes and
disassembly in `research/wind-mac/re/`).

- **Whole points come from the client stub.** `SLSSetZoomParameters` truncates the centre to int32
  before the MIG message; WindowServer itself works in doubles. The sixth argument (Wind passes 0)
  is an animation speed: with it > 0, WindowServer glides the view through FRACTIONAL centres on a
  10 ms timer with a cosine ease (measured: speed 0.05 = 16 steps over 160 ms, 960.03, 960.13, ...).
  A speed-0 write during a glide is overwritten by the timer. Not used yet (see the issue).
- **The pointer moves in screen space by design.** WindowServer adds HID deltas to the screen-space
  cursor and unzooms it; there is no setting to change that. Setting the HID pointer resolution is
  refused (even as root, and through hidutil it does not stick).
- **Two zoom modes.** `SLSSetZoomParameters` sets global zoom; `...ForDisplay` with a display id sets
  per-display zoom, where a warp lands on the exact desktop point (whole points) and survives a level
  change. In global mode a warp is misread (Wind's old "never warp" rule). Any absolute placement
  races with HID motion (1-2 of 10 reports lost in a prototype), so carries stay.
- **Warps freeze hardware motion** for the local events suppression interval (0.25 s default).
- **Cursor visibility:** `SLSCursorIsVisible` = !hidden && !obscured from the shared scoreboard page.
  The obscured byte (typing) goes stale when a zoom write or warp reveals the cursor, so it read
  hidden for seconds while the cursor was drawn. Wind reads the hide byte alone (scoreboard +0x2f via
  the internal CGSScoreboard, found through SLCursorIsVisible's instruction words, checked first).
- **Testing:** a stuck SecurityAgent dialog (from an lldb attempt) holds Secure Input and blocks
  posted keystrokes: Inspect and bind checks fail. Use `ipsw`, not lldb, for static work.

### Smooth slow pans (experimental, `slowPanGlide`, issue #13)

At 2.5x and above, with the level steady, away from edges and with the hand under ~50 pt/s (off
again above 80), each whole-point step is one animated keepPointer=false write (sixth argument):
WindowServer glides the view and the pointer together through the fraction. Measured facts it rests
on (2026-10-31):
- a glide lasts ~45 ms whatever shorter duration is asked (WindowServer's 0.041 s value + its 10 ms
  timer), at 3x-30x for 1-2 point steps; Wind treats it as running for 52 ms and makes no other
  write meanwhile (a plain write would be overwritten by the timer);
- when it ends the pointer sits exactly on its end plus the hand's motion meanwhile (zoomed scale),
  so the hand is measured there at the level gain, like a carry;
- at most 2 points per glide; a target more than 4 points ahead (the hand outran 45 ms glides) goes
  back to carries for 0.4 s, continuing from the pointer as read (re-entering at once made the mode
  flap and lost motion).
Measured with the virtual mouse: slow pans at 7.3x and 15.7x cover the exact 1x distance with 0
whole-point jumps (29-32 without) and ~155 fractional pointer steps, no back-steps; medium and fast
pans are within 7% of 1x and use carries. Remaining: a sub-point step at quick reversals.

## Draw engine (experimental, `engine = "draw"`, issue #8)

Instead of zooming macOS, Wind captures the main display with ScreenCaptureKit and draws it
magnified in a click-through overlay (level screenSaver+1) above everything (`DrawZoom.swift`).
- **Sub-pixel panning**: the captured IOSurface is a layer placed at any fractional offset and
  scale (its filter is Render scaling, below). The view centre is the
  pointer itself, fractional (measured: slow pans move by 0.688 / 1.375 pt steps, not whole points).
- **1x pointer**: macOS is not zoomed, so the pointer moves at its own speed (measured 68.8 pt at
  4x and 10x, the 1x distance). Speed compensation, carries, read guards and the whole-point tricks
  are all off in this engine; placement is a plain warp (exact at 1x).
- **Cursor**: the real cursor is made transparent (`SkyLight.forceHidden`, `ClearCursor`) and the app's
  current cursor (arrow, I-beam, ...) is drawn, scaled by the level, at the pointer.
  Wind's other hide/show calls only decide whether the drawn cursor shows.
- **No background mouse moves** (2026-12-24, Backdrop too): once the pointer is inside the full-screen
  overlay, AppKit sets bit 0x20 (mouse moved) of Wind's background event mask
  (`-[NSWindow _updateMouseMovedState]` from tracking-area enter/exit routing; `ignoresMouseEvents` does not
  stop it), so every pointer move came to Wind as an NSEvent it never used (825/s at a 1000 Hz pan; the
  NSEventThread alone took about 30 ms/s). A local monitor in `DrawZoom` takes the bit off with
  `SkyLight.setBackgroundMoves(false)` at the first move while the overlay is up, and swallows the moves
  until then (2-4 per session measured). No polling: a move is the sign AppKit set it again. While the menu
  bar panel or Settings is open the bit stays (`DrawZoom.keepMoves`), and their opening gives it back
  (`wantMoves`); the overlay's orderOut clears it as before. Measured A/B, load 2.4-4.7: Backdrop 1000 Hz pan
  123-127 -> 55-62 ms/s, 125 Hz 60 -> 42-51; Render 1000 Hz 132 -> 61-65, 125 Hz 70-71 -> 54-55.

### The real cursor while Wind draws its own: transparent, not hidden (2026-11-02)
Owner: notification banners showed no hover (no close button) while zoomed, other hover did.
Notification Center's banners are SwiftUI `onHover`, and SwiftUI ignores hover while
`+[NSCursor _isHidden]` (= `!SLCursorIsVisible()`, the scoreboard's hide-count and obscured bytes) is
true: one process hiding the cursor turns SwiftUI hover off in every app. AppKit tracking areas and
mouse-moved hover (Terminal) keep working, so only some hover broke. The overlay, its level, its
click-through tag (`ignoresMouseEvents` sets tag bit 0x200, which WindowServer's tracking walk passes
through) and macOS zoom itself are not involved (research/wind-mac/re/2026-11-02-notification-hover-re.md,
-repro.md).
- Render only. Wind's cursor on macOS zoom keeps hiding it, so SwiftUI hover stays off there: a shown
  cursor, transparent or not, made Wind's cursor jump on the zoomed screen (`cursor_truth.py`: jumps over
  3% in 9 of 18 runs, twice, against 1 on main). While Wind itself wants the cursor hidden (Inspect, caret
  tracking, the hide-cursor bind) render hides it too: Inspect's crosshair moved 20-30% too far otherwise.
- `ClearCursor` keeps the real cursor shown with a transparent 7x5 image set from the background
  (`SetsCursorInBackground`). Apps set their own cursor on shape changes; each set bumps
  `SLSCurrentCursorSeed` (a scoreboard read). A thread reads it every 2 ms; on a foreign change it keeps
  the app's cursor (`NSCursor.currentSystem`) as the shape Wind draws and sets the transparent one again.
  Measured against an app that sets a cursor on every mouse move: ~0.2 ms from its set to Wind's, its
  cursor in none of ~580 captured frames.
- Wind's own windows (Settings, a WKWebView that is foreground while open) set the cursor in Wind's own
  process: WebKit on every hover change (about 30 sets a second sweeping the page), AppKit's cursor rects.
  Left to the poll, each showed the real, unmagnified cursor until the re-set: zoomed over Settings the real
  arrow or pointing hand was the system cursor in 5% of 5 ms samples, about 20 glimpses a second (owner
  2026-11-03, "in settings the tiny cursor reappears"). `ClearCursor` replaces `-[NSCursor set]` in Wind's
  process once (`hookOwnSets`): while active (and the main thread not stalled) a set's cursor becomes the
  shape Wind draws and the transparent one is set instead; otherwise it passes through (stop() clears
  `active` before putting the app's cursor back). After: 0 of ~1100 samples, both cursors on render.
  `e2e_settings_mouse.py` sweeps the zoomed page with an outside sampler. Transform with Wind's cursor
  hides the real cursor, so it never showed there (0 before and after).
- Chromium apps (ChatGPT, Chrome; Electron not checked) set the cursor on every mouse move
  (`-[RenderWidgetHostViewCocoa mouseEvent:]`), not on shape changes. AppKit's `_reallySet` drops a repeat
  unless the cursor seed moved since, and Wind's transparent set moves it, so at 1x those sets cost
  nothing (0 seed bumps) and zoomed each one showed the real cursor until the poll's re-set (owner
  2026-11-04, ChatGPT: flicker while moving). `ClearCursor` reads the same shape (pixels) set twice within
  1 s as that signature (the pixel key is cleared with each new shape `start` takes: a key left from the
  last session made the next arrow a "repeat" and a first-frame I-beam stuck until zoom-out, owner
  2026-11-07): for 0.5 s after each such set the poll thread also hides the real cursor, which no
  set shows through. It hides on that thread with its own balanced hide count (per process): on the main
  thread each hide stopped the tick 10-30 ms. Under the hide the poll no longer answers each repeat with a
  transparent set (2026-12-24): that set moved the seed and invited the next repeat, about 237 reads and sets a
  second panning over Chrome (Backdrop pan@125 85 -> 55 ms/s, Render 130 -> 99). The real cursor keeps the app's
  image meanwhile, so it is set transparent before the hide ends, when an app switch force-shows even a hidden
  cursor (the poll re-hides it), and every 0.1 s as a probe that lets one repeat through to keep the hide going.
  The poll thread drains an autorelease pool every pass: without one each read's cursor and image stayed until
  zoom-out (2.1 GB after 20 s of panning over Chrome). Hover arriving during the hide is ignored, and
  with the hand still nothing looks again (owner 2026-11-04: a banner's close button only after a zoom), so the end of the
  hide posts a mouse move of no distance (`recheckHover`; `churn_truth.py` "arriving and stopping"). `scripts/churn_truth.py`, 1 ms outside
  sampler at 3x: `tools/cursorchurn` 3.92% -> 0.05-0.08%, the real ChatGPT window 0.98% -> 0.08% (the first
  two sets of a burst still show). SwiftUI hover is off only meanwhile; a panel above
  `cursorchurn` kept it (checked with the test app only, not with a real Chromium window under it).
- A single cursor change (a hover effect: arrow to pointing hand) still showed the real cursor on screen in 1 or 2 frames on
  about half the hovers (owner 2026-11-05, a file label in a browser). The look's own read of the app's cursor (its image, a
  WindowServer round trip) took longer than the wait between looks. The poll now hides the real cursor first, reads, sets the
  transparent one and shows it again (`quickHide`), and looks every 0.25 ms. `scripts/glimpse_truth.py` counts frames with the
  real cursor ON SCREEN (CGDisplayStream with the cursor, Wind's drawn one a magenta probe) over `cursorchurn grey hover`:
  about 35 changes per run, 7 frames before (3-12), 3 with the hide first, 0.3 with both. Wind's CPU at 3x: 3.8% -> 3.9%.
- Still not zero: in the owner's browser 88 sets a minute brought 5 flashes they saw (each set exposed 0.2 ms median, against a
  6.9 ms refresh). So 0.5.2-0.5.3 HID the real cursor while the pointer moved and kept it transparent only at rest (owner 2026-11-06; REMOVED in 0.5.4, see below):
  the tap's first mouse move hides it (on `motionQueue`, sent before the app gets the event), and 0.06 s without moves shows it
  transparent again and posts the zero-distance move (`recheckHover`, marked so the tap ignores it). Apps set their cursor on
  moves, so no set meets a shown cursor. SwiftUI hover comes about 0.06 s after the pointer stops (0.15 s until 2026-11-06; 60 and 40 ms both showed 0 frames in `glimpse_truth.py --pauses`, 60 keeps a margin for slow trackpad moves whose events come further apart); AppKit and web hover are
  unchanged. Event driven, no polling. `glimpse_truth.py`: 0 frames in 4 runs on both engines; `churn_truth.py` 0.00%.
- Removed in 0.5.4 (owner 2026-11-07): the motion hide made SwiftUI too unresponsive (hover only after the rest, and
  some clicks did not register), so it and `TooltipNudge` went; the owner takes the occasional tiny cursor (hide-first
  poll at 0.25 ms: about 0.3 frames per 35 hover changes in `glimpse_truth.py`) over that. Any future hide of the
  real cursor has to keep these in mind:
  - AppKit tooltips (owner 2026-11-06: none in Xcode while zoomed). `-[NSToolTipManager mouseEnteredToolTip:inWindow:pointInWindow:]`
  asks `+[NSCursor _isHidden]` (= `!SLCursorIsVisible()`, scoreboard) once, when the pointer ENTERS the tooltip's rect,
  and starts no timer if hidden; later moves (Wind's recheck, a moved or delta-carrying recheck, a second recheck) never
  start one (each tried, `ipsw dyld disass`, 2026-11-06). Every entry happens mid-motion, hidden, so none came.
  `TooltipNudge`: at rest, one AX look (own queue, 0.25 s timeout) for AXHelp on the element under the pointer or its
  first ancestors, frontmost app only (AppKit shows tooltips only for the active app). If there is one, a 4x4
  near-transparent nonactivating panel (`.screenSaver`, `sharingType = .none`) sits under the pointer for 25 ms: the
  app sees the pointer leave and come back with the cursor shown, and the tooltip starts (1.8 s after the stop against
  1.4 s at 1x). Flashes shorter than ~20 ms miss (12 ms: 3 of 4, 8 ms: 1 of 4). Once per visit: the same element is not
  flashed again until a hand move leaves its AX frame (`moved`, from the tap). Cost: that element's hover is off for
  one or two frames. Flashing at once on every stop without the AX look was tried and was worse for the owner
  (2026-11-07). Transform with Wind's cursor keeps the real cursor hidden throughout, so it has no tooltips (not
  changed). `scripts/tooltip_truth.py` (TipProbe.app: `open`ed so it is the active app; its log lives outside ~/Documents,
  where a LaunchServices-started app cannot write, `open` fails with -10810).
- Safe by construction: WindowServer drops a dead connection's cursor (a killed Wind leaves the app's
  cursor showing, measured), and if Wind's main thread stalls 1.5 s the thread puts the app's cursor back.
- Not usable instead: cursor scale below 1 (draws at 1x), `SLSShieldCursor` (empty stub), cursor
  region/drag locks (apps could no longer set shapes, so Wind would not know them).
- Over the Dock Wind's transparent set is refused unless Wind holds `AlwaysOwnsCursor` (see "The real
  cursor over the Dock"); `ClearCursor.start` takes it, `stop` puts the app's cursor back first, then
  `SkyLight.updateOwnsCursor` drops it unless Wind still hides the cursor.
- State: `realCursorShown` (scoreboard), `realCursorClear` (ClearCursor active), `realCursorVisible` =
  shown and the system cursor not reading as the transparent one (so a refused set counts as visible).
  `scripts/e2e_hover.py`: banner, SwiftUI and AppKit hover and a click-through, every engine and cursor
  (zoom with Wind's cursor at 3x reported as KNOWN). Main failed it in render and zoom/wind at 3x.
- **Capture**: the overlay window is excluded from its own stream (`excludingWindows`). Frames come only when the screen changes;
  measured delivery 1-2 ms after WindowServer composites them, so content is about one frame later
  than with macOS's zoom. Wind's CPU while panning: ~7% (2.5% with macOS's zoom).
- **Hidden from other apps' captures** (2026-12-21, like Windows' `WDA_EXCLUDEFROMCAPTURE`): the overlay has
  `sharingType = .none` (`DrawZoom.hiddenFromCapture`), so `screencapture` and ScreenCaptureKit in another
  process get the unzoomed desktop, as with Backdrop. NOT Transform: an agent capturing with ScreenCaptureKit saw macOS's zoom and named
  where the owner was zoomed (owner test 2026-12-21). Why: agents that operate the computer
  from screenshots saw the zoomed image and clicked in the wrong places. Measured on
  macOS 27 (Darwin 27.2) with a magenta window at the overlay's level: `.none` left it out of `screencapture`
  and of `SCScreenshotManager`/`SCStream` (with or without the cursor); a `CGDisplayStream`
  (`tools/cursorchurn/dispcap`) still shows it, so no SkyLight tag was needed. Wind's own capture already
  excluded the overlay and is unchanged; Wind's own screenshots (`WindShot`) leave it out as before.
  Test builds keep it capturable with `WIND_DRAW_CAPTURABLE=1`, which `scripts/windtest.py` sets for direct
  launches (cursor_truth, viewcap, probecap, scaling and the like read the zoomed screen through the
  overlay); the `drawshare hidden|shown` command switches it live. `e2e_draw.py` checks the shipped state:
  Wind's test card at 4x, captured by both from another process, matches the 1x capture, while the overlay
  still draws; and capturable, both captures show the zoom.
- **Games**: Wind hides the cursor itself, so "hidden" cannot tell a game; in this engine a game is a
  pointer that does not move at all for 6 ticks while raw counts come (away from edges).
- **Permission**: Screen Recording. Tests start the test build directly from the shell so it
  inherits the terminal's permission (`relaunch_with_channel(direct=True)`, or `WIND_ENGINE=draw`
  for any suite); started with `open`, macOS would prompt for Wind's own.
- **Safety** (review 2026-10-31): the overlay hides the real screen, so it never stays up frozen. A
  capture failure (permission), no first frame within 1.5 s, a stream that keeps stopping, or more
  than one display switches the engine off for the run and macOS's zoom takes over (Settings still
  says draw). A stopped stream is restarted first. A display change resizes the overlay and
  recaptures. A watchdog thread quits Wind if the main thread stops answering for 3 s while the
  overlay is up (the overlay and the cursor hiding die with the process). Frames from a stopped
  stream are dropped. The capture stays warm for a minute after zooming out (a cold start takes
  ~80 ms, which showed as a pop at the start of each zoom-in).
- **Cursor state** carries over: what Wind wants hidden (caret tracking, Inspect, the hide-cursor
  bind) decides the drawn cursor and is restored on the real one when the overlay goes; the drawn
  cursor is also hidden while a game holds the pointer; its shape is compared by pixels.
- **System prompts** (owner report 2026-10-31, the same as UIAccess prompts on Windows). Render keeps
  password prompts AND system alerts on screen and draws them magnified (`SkyLight.placeAbovePrompts`);
  clicks land on them where drawn, because the drawn cursor maps onto the real pointer.
  - The overlay sits on a space of its own at absolute level ScreenLock - 1 (299 on macOS 27.2; the
    SkyLight constants: SecurityAgent 200, ScreenLock 300, NotificationCenterAtScreenLock 400). Password
    prompts are on the SecurityAgent space (200). System alerts from UserNotificationCenter (layer 8:
    permission and TCC prompts, CFUserNotification) are on a space at 299 too, created at login
    (`SLSCopySpacesForWindows` mask 15 finds it; masks below 15 do not): a newer space at the same level
    stacks above it, whether the alert came up before or after (window-list order, 2026-11-02; at 250 or
    298 the alert stayed above). Until 2026-11-02 the space was at 250 and render handed over for alerts.
  - **No switch for alerts** (owner 2026-11-02: "Transform is very smooth, but when you're on Render and it
    switches to Transform for a system alert it is very choppy; I thought we solved it for Render"). The
    hand-over mode was choppy because render's 4K capture kept running under macOS's zoom: with an alert
    up, macOS's zoom alone skipped 6% of pan refreshes and jerked on 9% of steps, and with the capture
    still running 27% and 33% (the alert's material alone takes WindowServer from 40% to 68% CPU; the
    capture alone under macOS's zoom was fine). `scripts/handover_truth.py` measures it on the zoomed
    screen (viewcap). Now render stays on and draws the alert: as smooth as render without it (3x: jerks
    32% vs 34%, skipped 13% vs 14%; render's own figures include the second capture viewcap adds), and
    `e2e_draw.py` clicks the drawn alert's OK button (its text read back first) and the click lands.
  - Wind still hands over to macOS's zoom (`DrawZoom.handedOver`) for the lock screen, screenshot and
    colour-sampler modes, a window that opts out of capture, and anything still stacked above the overlay.
    If the space cannot be placed, prompts at or above the screen-saver level count as above it again.
  - **Handed over, render's capture stops** (`stopStream` in `checkPrompts`), and the hand back waits for
    a fresh frame from a restarted stream (~100 ms; the first frame calls `checkPrompts` again), so the
    overlay shows the zoom at once. Another such window coming up while it warms stops it again and is waited for instead (review 2026-11-02). `handover_truth.py --tier 250` (the old space, alerts above it): the
    handed-over mode now pans like macOS's zoom with the alert up (3x: jerks 8.9% vs 8.5%, skipped 5.1% vs
    5.7%; 6x 10.7% and 8.1%, before 14-37%). Switching the engine to Transform also stops render's idle
    capture at once (it ran a minute at 1x and made Transform choppy meanwhile).
  - It hands back only when the window that caused the handover has closed: judged by level once the
    overlay was hidden, alerts above it looked gone and the engine flipped 4 times a second (2026-11-01).
  - Both ways the other engine shows the same view at once.
  - **The cursor during and after a prompt** (owner 2026-11-02, a permission prompt on render with Wind's
    cursor). (1) Handed over, Transform drew Wind's cursor in its panel (level screenSaver+1), and the alert
    sits on a space above every app window (UserNotificationCenter, layer 8, listed first; TCC prompts are
    such alerts, measured with a throwaway app): the cursor went BEHIND the prompt. Now a handover for a
    window above the overlay sets `Magnifier.cursorCovered`, and on macOS's zoom a 0.25 s check
    (`WindCursor.windowAbove`: a big window of another process listed before Wind's cursor panel; SecurityAgent
    too; only the windows above the panel are read, off the main thread: on it `cursor_truth` showed longmed and
    hold at 4x over 3% jumps, and the whole list off it went with "fast" over 3% at 4x and 7.3x in 2 of 3 runs) sets it: Wind's cursor goes, the real one shows, magnified by Transform and above the prompt, until
    that same window closes. (2) Back to render, `DrawZoom.takeCursor` returned early because Wind's cursor
    still held the shared `SkyLight.forceHidden`; Wind's cursor going off a tick later cleared it and showed
    the real cursor: the drawn cursor plus a tiny real one until a zoom-out. Now Wind's cursor goes off before
    the handback, leaves the cursor alone while render draws it (`DrawZoom.drawsCursor`), and render re-takes
    it on any tick it finds `forceHidden` cleared. Measured with `fakeprompt alert` at 3x, the pointer still:
    before, no cursor on the alert (Wind's under it, the real one hidden) and after it the real cursor opaque
    (`realCursorVisible`, not `realCursorClear`) in every sample until 1x; after, the real cursor magnified on
    the alert (zoomed-screen capture) and 0 of 6 samples with the real cursor once it closed. `e2e_draw.py`
    checks it on render (system and Wind's cursor) and Transform with Wind's cursor (alert and password prompt).
    Since 2026-11-02 render draws alerts instead of handing over (above); (1) still covers Transform with
    Wind's cursor and any handover for a window above the overlay, (2) any hand back.
  - Dead ends: the cursor plane (a screen-sized cursor image) is above prompts but changes a frame late;
    a CGDisplayCapture shield and a displayable CAContext stay under them.
- **Drawn cursor shape changes** (owner 2026-10-31: the cursor showed big for a moment at every shape
  change, I-beam, scroll bar, resize edge). The new image was set outside the no-animation commit, so
  Core Animation animated it, from ~225 px to ~3400 px area and back over ~10 frames. The image now goes
  up in the same commit as its size and place. Measured: `scripts/cursor_shape_truth.py` (a magenta
  silhouette probe in test builds, moving across a Terminal window's right edge).
  Wind's cursor on Transform had the same bug (owner 2026-11-01) and the same fix;
  `cursor_shape_truth.py --engine zoom` checks it (101 big frames before, 0 after).
- **Back to the pointer after typing** (owner: "after typing the cursor tracking degenerates"). The
  view sprang toward the moving pointer and lagged it for as long as the hand moved: after typing,
  panning drew the cursor 70-90 screen pt off centre in 2 of 6 runs, swinging with the hand's speed. Now
  the OFFSET between the view and the pointer's view glides to zero (160 ms), while that view follows
  the pointer directly: 0 off centre in 9 of 9 runs.
- **Wheel ease-in** (owner's choice). A notch glides with a critically damped approach in log space
  (~95% in 0.25 s), starting from rest and keeping its speed across notches: the first frame of a notch
  is +0.5% (was +2.9%), and each notch still zooms 1.2x.
- **Inspect's crosshair on render** (owner 2026-11-01: "inspect mode still has a substantial wobble").
  It was the Crosshair window on the desktop, so render captured it and drew it magnified a capture
  frame or more after the view moved: `WIND_ENGINE=draw cursor_truth --scenarios inspect` showed 21-22%
  of frames jumping, up to 12.7 pt. Render now draws it as a layer in its overlay (`DrawZoom.crosshair`,
  screen-sized), placed in the same commit as the view and on every tick, at the look point (which stays
  on what Inspect looks at when the view stops at an edge): 0.4% (one frame of 0.5 pt).
- **Pan smoothing smooths the pointer, not just the view** (owner 2026-11-01: with smoothing on "the
  cursor stops being centred; it should have weight, not lag"). The One Euro filter now runs on the
  pointer: the view AND the drawn cursor follow the smoothed position, so the cursor stays on the view
  centre, and mouse presses/releases are moved to it in the tap (render: macOS is not zoomed, so plain
  desktop points), so clicks land where the cursor is drawn. Moves and drags are left alone: at the HID
  tap a moved location also moves the pointer, and rewriting every move would pull it back. The real
  pointer moves natively (a warp would put it on whole points). Render also draws the cursor at the
  pointer the view was placed for that tick, not at a later read.
- Pan smoothing goes up to 500 ms (was 150 on the slider, 200 in the config clamp), and the filter's
  speed term is 0.02 Hz per desktop pt/s (was 0.05) for more weight (owner: "I don't really feel it").
  Tremor at 16x: sd 6.0 screen pt off, 1.0 at 150 ms, 0.7 at 300, 0.6 at 500; a steady fast pan at 4x
  trails ~11 screen pt at every setting.
- `cursor_truth` on render: `WIND_CURSOR_PROBE` is a fixed 12 pt block on the hotspot (a silhouette's
  centroid moved with every shape change and read as jumps); `WIND_CURSOR_SHAPE_PROBE` is the silhouette
  for `cursor_shape_truth`. `WIND_TRUTH_EXTRA='{"panSmoothMs": 150}'` adds settings.
- **Pan smoothing on render** (owner 2026-11-01: the setting seemed to do nothing). The macOS-zoom
  pointer settings (keep speed, fine steps, smooth slow pans, cursor choice) never ran on render, which
  moves the pointer at 1x and draws its own cursor; Settings now greys them out there. Pan smoothing on
  render is a One Euro filter on the view (cutoff 1/(2 pi T) at rest, +0.05 Hz per desktop pt/s of
  speed): a tremor at 16x (+-2 counts every 30 ms) moved the view with sd 6.0 screen pt, 1.9 at 60 ms
  and 1.3 at 150 ms; a steady pan at 4x trails by ~6 screen pt. Speed scaled by the level (tried
  first) smoothed tremor LESS at high zoom.
- **Wind's own menu-bar menu while zoomed** (nimkimi 2026-11-03: in the top-right menu the cursor went away,
  then came back). A tracking menu runs the main run loop in `NSEventTrackingRunLoopMode`, which fires
  common-mode timers and the display link but does not drain the main dispatch queue. Render runs each tick
  3 ms after the link (`drawTickDelay`) from a main-queue timer, so no tick ran while the menu was open: the
  view and the drawn cursor froze while the pointer moved on (the real cursor transparent), measured 0 ticks
  in 1.5 s and the drawn cursor moving 0 of 309 screen pt. With the pointer still, the default-mode heartbeat
  timers stopped too: after 1.5 s `ClearCursor` took it for a stall and showed the app's cursor (tiny,
  unmagnified), and after 3 s the hang watchdog quit Wind. Now the link steps at once outside the default mode,
  and both heartbeats are common-mode timers. `e2e_draw.py` (own menu) and `scripts/blink_truth.py` (drawn
  cursor in every zoomed-screen frame across the menu bar extras and the edges, and in Wind's menu) check it.
  The menu bar extras and the edges alone showed no missing frame (both cursors, Nearest and xBR, 3x and 8x).
- Not done yet: multiple displays, DRM video (captured black).

### Render scaling (`renderScaling`, 0.4.0, 2026-11-03)

Render has its own Scaling row (Settings, Zoom, Engine card, only on Render; Transform's row is macOS's
two). It offers **Nearest and xBR only** (owner 2026-11-03, after
trying NIS, Smooth (bilinear) and Sharp (bicubic) by eye: they were built and removed). Values keep
Windows' meaning (`config.h renderScaling`): 0 Nearest (default, as on Windows), 1 xBR. Anything else,
Windows' 2 (NVIDIA Image Scaling) included, loads as Nearest. `smoothImages` is Transform's alone and
does not touch Render.
- **Nearest** is the image layer's `magnificationFilter` (`.nearest`), no extra work. The drawn cursor
  uses nearest on Nearest and linear on xBR.
- **xBR** is Wind's Metal compute port of the Windows shader (`UpscaleShaders.swift`: same constants and
  maths as `src/render/upscale_shaders.h`, in two passes), compiled at runtime (`Upscaler`, ~0.1-0.3 s, on
  a background queue the first time it is wanted on Render; until then, or if Metal fails, it shows as
  Nearest, logged once). Each pass reads the captured IOSurface for the current view and writes a
  screen-sized drawable of a `CAMetalLayer` (`presentsWithTransaction`) that replaces the image layer.
  The drawable carries the capture's `IOSurfaceColorSpace`, or Core Animation converts it as sRGB
  (desaturated). The capture queue keeps that value once and takes it off each surface: as the image
  layer's contents, a surface tagged with the display's ICC profile had it parsed again at every swap
  (8-9 ms/s of main on a 125 Hz pan), and an untagged one shows unconverted, the same pixels. A named
  space for the capture (`colorSpaceName` Display P3) is no fix: the display has no name, and the
  round trip was off by 2 levels on 14% of the colour patches.
- **One refresh behind, never a wait**: a tick encodes the pass for its view and presents the pass the
  previous tick encoded (waited for only if the GPU is late: 0-38 ticks in a 1.5 s pan). While the view
  moves, the drawn cursor, Wind's screenshot selection and Inspect's crosshair are drawn with the view
  and pointer of the picture on screen, so they stay on the right desktop point; a still view draws
  them as they are. The selection is a per-tick value (`ShotGeom` in `Drawn`) for this: drawn as it was
  now with the older view, its crosshair left the screen centre by a tick's hand step times the level and
  jumped on 49-57% of moving frames at 3x/6x in 0.4.0-0.4.1 (owner 2026-11-03, "wobbly again"; 0% on Nearest
  and before 0.4.0, 0% after; it is now 2.0 frames behind the hand on xBR, 1.0 on Nearest). `drawshot_truth.py`
  fails a render run over 3%. Report: research/wind-mac/2026-11-03-screenshot-wobble-xbr.md.
  A pass left in flight when the link pauses is shown 12 ms later. A new captured
  frame while the view is still is passed and shown at once (one GPU wait, 1-3 ms).
- **No work when nothing changes**: a pass runs only when the view or the captured frame changed in
  the view. Every commit of the overlay (excluded from the capture) still brings a capture frame
  marked dirty over the whole screen; such a frame is told apart by comparing the view's rows with the
  frame before (`changedInView`, capture queue, 0.1-1 ms). This also applies to Nearest: showing each
  such frame brought the next, a loop at the refresh rate that kept WindowServer at
  41-54% CPU and the GPU at 54-66% with the view still (main before 0.4.0). Now 2-6% and 3-11% (1x:
  1-2% and 2-3%). Changes outside the view (a menu-bar item at 40 Hz) cost nothing.
  While the view moves (and for 25 ms after) the compare is skipped and every frame counts as changed: each
  goes up anyway then, and the buffer locks and memcmp were most of the capture queue (24 ms/s on a steady
  pan, 2.3 without, 2026-12-24).
  A frame that changed nothing in a shown view makes no main-thread hop: the capture queue keeps the newest
  one (`capNewest`) and every reader of `latest` takes it first (`drainNewest`); one hop still goes every
  100 ms. A still 6x view's main thread went from 5.6-7.2 to 1.4-1.6 ms/s (2026-12-25).
  A frame compared against a view the tick has moved since counts as changed (a change in the strip just
  come into view stayed stale once the view stopped); `e2e_draw.py` checks a change in a still view and one
  outside it that the view then pans onto, in both modes (`scalecard patch`).
- **Capture buffers** (queueDepth 4): a pass holds its frame's CVPixelBuffer until the GPU is done (the
  texture keeps only the IOSurface, and ScreenCaptureKit reuses a buffer nobody holds), and while the Metal
  layer shows the picture the image layer lets go of its frame.
- **Why a CAMetalLayer**: setting a new IOSurface as the image layer's contents every refresh made
  WindowServer show only 166-177 of ~220 refreshes while panning (every other one skipped), even with a
  trivial copy pass and with 3 or 6 surfaces; drawables show all of them.
- **Measured** (`scripts/scaling_truth.py`, M6, 4K at 144 Hz, 1000 Hz mouse, 1.5 s pans at 3x and 6x):
  xBR 220-228 frames per pan, stalls within run-to-run noise of Nearest; GPU per pass 1.7-2.0 ms
  (median; p95 4-5.6); GPU utilisation while panning 59-67% against 57-60% for Nearest, WindowServer
  ~90% CPU in both modes (it composites the capture as well as the screen).
- **Tests**: `e2e_draw.py` checks both modes at 3x and 6x on a test card (`tools/scalecard`) against
  `tools/upscaleref` (the CPU reference; its xBR is the Windows HLSL itself, converted by
  `gen_ported.py`), each closer to its own reference than to the other's; a still view runs no pass, a
  pan one per frame; a simulated Metal failure (`WIND_UPSCALE_FAIL`) shows Nearest.
  `WIND_SCALING=1` runs any suite with xBR.
- Research and the prototype: research/wind-mac/2026-11-03-transform-upscaling.md and
  2026-11-03-upscale-render-path.md.

### Smooth zoom on the render engine (owner report 2026-10-31)

Owner: "a jump at the start, a stutter and some push back" and "steps of about 5%". Measured on the
zoomed screen (tools/viewcap includes the overlay) and in Wind's trace; the controller itself was
smooth (per tick +0.10% at the start, 2.13% at full speed, 144 Hz, speed 1.75). Four causes:
- **Push back**: the overlay window kept AppKit's default `animationBehavior`, so every warm zoom-in
  from 1x played the window-open animation: the first frame was S 0.983-0.987 (SMALLER than 1x),
  growing back over ~120 ms. A standalone window shows the same curve; `.none` gives 1.0000 at once.
  Fix: `animationBehavior = .none` (Crosshair and WindCursor already had it).
- **Cold-start pop**: the capture starts with the first zoom (and again after a minute at 1x). The
  real cursor was hidden at once and the zoom kept going while the overlay waited 90-136 ms for its
  first frame, then popped in at 1.06-1.14. Fix: at 1x with no captured frame, `Magnifier.step`
  holds the level (no `zoom.tick`, `lastTick` moves on) and `DrawZoom.prewarm()` starts the stream
  with the overlay ordered out; the zoom starts from 1.0 when the first frame is in. The real cursor
  is hidden only when the overlay shows a picture. RawMouse's first open (a 11-37 ms stall) also
  happens in a held tick. No frame within 1.5 s still falls back to macOS's zoom.
- **Stall at every 0.1x crossing**: `reportLevel` retitled the variable-length menu-bar item each
  time the rounded level changed (first `"" -> " 1.1x"` at lv 1.05, ~110 ms into every zoom-in);
  the tick after it came 11-31 ms late (owner's log: every late tick in the first 300 ms of 11
  sessions sat at lv 1.05, 1.15 or 1.25), shown as a repeated frame and then a double step. Fix: on
  the render engine the readout updates when the zoom stops.
- **Coarse steps**: the display link fires about when WindowServer composites; a commit made then
  sometimes caught this refresh, sometimes the next. One refresh repeated, the next showed two
  ticks at once (4.1-4.3% at full speed, the "5% steps"), although Wind's ticks were even. Fix: the
  render engine runs the tick's frame work 3 ms after the link fires (`Magnifier.drawTickDelay`, a
  strict DispatchSourceTimer with no leeway; `wcur delay N|default` overrides it in tests). macOS's
  zoom engine keeps no delay. The delay alone still left 21 hitches in 12 holds: the capture
  delivers a frame about every refresh (~140/s while anything on screen moves), and each was
  committed in its own main-queue `CATransaction` at a random phase. While the zoom ticks
  (a tick in the last 20 ms), a captured frame now waits for the tick and goes up in the drawn
  cursor's commit; if no tick comes within 12 ms it is committed on its own. That safety net (and xBR's
  for a pass left in flight) is one re-armed timer that the tick disarms, not an asyncAfter per frame.
- **First zoom tick**: CGDisplayHideCursor, NSCursor.currentSystem and placeAbovePrompts each
  waited 2-8 ms on WindowServer when called right after `orderFrontRegardless`. Cursor shape and
  hiding now run before the order-in and placeAbovePrompts on a serial background queue; the
  periodic re-hide skips the 0.1 s after taking the cursor (a forced show+hide there blocked 7 ms).
  The first tick can still come 10-14 ms late (WindowServer is busy with the new window); its step
  is 0.25% instead of 0.1%, not visible.

Detectors (all hold the screen lock): `scripts/zoom_start_truth.py` (first ~300 ms of a zoom-in
fit against the 1x frame: push back, pop, cursor gap), `scripts/zoom_steps.py` (per-refresh scale
steps and hitches during holds), `scripts/tick_gaps.py` (late ticks in the first 600 ms from the
log; `--analyze <log>` for any log). Before (main 3d24e24) and after:
- zoom start: cold first frame S 1.064 after 90 ms with no cursor -> 1.001-1.002 after one frame
  (once two); warm first frame 0.984 (push back) -> 1.0025, no backward frame.
- steps: 13 hitches in 4 holds (investigator: 33 in 12), max 4.2-4.3% -> 11 hitches in 24 holds,
  max <= 2.22% in 21 of them (4.0-4.3% in 3).
- late ticks in the first 600 ms: 11 per 5 zoom-ins at the 0.1x crossings -> 6, mostly the first
  tick, 10-12 ms.
Left for the owner: the wheel glide is first order (a notch
starts at full speed, +1.5% on its first tick, then decays ~6:1 before the next notch).

## macOS's text caret grows for a moment (not Wind, 2026-10-31)
Clicking into a text field, macOS's caret briefly grows and shows the input-language / Caps Lock
indicator; the zoom magnifies it. Turned off on the owner's Mac with
`defaults write kCFPreferencesAnyApplication TSMLanguageIndicatorEnabled 0` (no password; apps pick it up
as they restart, or after logging out; undo with 1). The whole newer caret is a system feature flag
(`redesigned_text_cursor` in /Library/Preferences/FeatureFlags/Domain/UIKit.plist, admin and restart).

## Keyboard focus tracking (verified 2026-11-01)
`scripts/e2e_focus.py`: a Chrome page with four buttons, real Tab presses (tools/vmouse `type >`),
caret following off. Each Tab must move the view onto the focused button; passes on both engines.
- A focused TEXT field reports a caret, so it follows "Follow the text caret"; focus tracking is for
  controls without one (buttons, links, lists).
- The poll after a key press now also publishes a focused control's frame (it only published carets),
  so focus is followed when the app sends no focus notification. An unchanged focus is not published
  again, so other keys do not take the view back from the mouse.
- A Chromium browser launched just before Wind attaches ignored the accessibility switch and reported no
  focused element: Wind sets it again a second after attaching, and again (plus one more look 0.3 s
  later) when a poll finds no focused element.
- Wind ignores key events its own process posts, so tests press keys through tools/vmouse.
- Game lock tracking is off by default and hidden in Settings until games are tested on the Mac; tests
  that cover it switch it on.

## Settings window (2026-11-01)
Spec and plan: `~/Documents/Claude/research/wind-mac/2026-11-01-settings-port-spec-plan.md`.
- **Opening Wind again** while it runs (Spotlight, Finder, `open -a Wind`) opens this window, or the
  setup when `needsSetup` holds (`applicationShouldHandleReopen`, 0.5.8).
- **Menu bar icon** (0.6.0): `showMenuBarIcon` (the right-click menu's "Hide menu bar icon…", and a row on the Menu bar page) hides the status
  item; Wind keeps running and opening it again shows Settings. It always shows while Accessibility is missing.
- **Menu bar page** (0.9.0): Settings > Menu bar holds `showMenuBarIcon`, the panel's Performance header
  (`menuPerf`) and its Sliders and Toggles lists (`menuSliders`, `menuSliderOrder`, `menuToggles`,
  `menuToggleOrder`: config.json string lists, an empty order is the default one). The page is the Windows Tray
  menu page shared in `ui-shared/src/tray/` (`listModel.js`, `ItemListsPage.svelte`, `DragList.svelte`) with the
  Mac items in `ui/src/menubar/menuModel.js`; the panel reads the lists through `WindCore/MenuLayout.swift`.
  Both follow Windows' rules (order key, then enabled items not yet seen, then the rest; unknown names
  dropped; enabled sliders past four read as off), checked against `Tests/fixtures/menu_layout_cases.json`.
- **A normal window while open** (0.5.9): Wind turns into a regular app (Dock icon, Cmd+Tab, moves aside for
  Show Desktop) and back to a menu-bar agent when it closes. The page covers the transparent title bar, so
  `DragWebView` drags the window from the top 28 px (only while the page sits at the top, reported by `titleBand`)
  and the empty top of the sidebar; a double click there zooms.
- **Page:** `ui/` is Windows Wind's Svelte settings UI (copied at Wind commit `982e162`, see
  `ui/README.md`), adapted for the Mac. `scripts/build.sh` builds `ui/dist` and bundles it as
  `Wind.app/Contents/Resources/ui`.
- **Host:** `Sources/Wind/SettingsWeb.swift`, an `NSWindow` (transparent title bar, native traffic
  lights over the sidebar's top-left, which the page keeps free) holding a `WKWebView`. The page is
  served from `wind://ui/` by a scheme handler (ES modules do not load from file URLs); any other
  navigation is refused. The page has no WebKit context menu (right-click clears a keybind).
- **Bridge:** page to host through `window.webkit.messageHandlers.wind`, host to page through
  `window.__windReceive(json)`; `window.__windInit` gives the first paint its values without a round
  trip. Values travel as strings (bools "1"/"0", bind lists comma-joined). `setConfig(key, value)`
  types the value from `Config`, runs `clamp()` and saves; an unknown key or a bad value replies
  `configWriteFailed`. Every change applies live (no profiles, no Save/Discard). The message set is
  `SettingsWindowController.userContentController` (update messages: In-app update and signing).
- **Mac status:** `getMacStatus`/`macStatus` (Accessibility, Screen Recording, macOS Zoom shortcuts,
  login item, log level) feeds the Preferences macOS card and the missing-permission banner; the host
  pushes it when it changes while the window is open. `captureBinds` pauses Wind's hotkeys
  (`Magnifier.bindsSuspended`) while a keybind box records.
- **Setup:** `?mode=onboard` at launch when `AppDelegate.needsSetup` is true (`onboarded` false,
  Accessibility missing, or Screen Recording missing on the render engine) and from Run setup again.
  Finishing, skipping or closing it writes `onboarded`.
- **Keybind rules:** `Binds.swift` `bindVerdict` and `ui/src/lib/keybindRules.js` must agree; both
  are checked against `Tests/fixtures/mac_keybind_cases.txt` (wind-checks and `npm run test:rules`).
- **Clashing binds:** the tap fires only the first action (`Action` order) whose bind matches the
  trigger and exactly the held modifiers, so two actions on one combo leave one dead. Settings refuses
  such a recorded press (keybind boxes, the pan row and the setup's zoom keys; `findBindClash`, Quit's
  Cmd+Esc included though it has no row) with "X is already used by Y", and the box keeps listening.
  Unlike the Windows hook, a superset combo never clashes (exact modifiers). The three toggles (Inspect,
  Hide pointer, Anchor to centre) may share a combo (`share`, see Anchor to centre).
  The rule is `bindPairVerdict` in `Binds.swift` and `keybindRules.js`, both checked against the
  fixture's `pair` lines; a hand-edited clash is logged by `Config.binds()` (routing unchanged).
- **Extra-key switches (Windows' `panKeysOn`, `hideCursorOn`, `cursorLockOn`, `fixedViewOn`; 2026-12-21):**
  `panKeysOn` (the four pan binds), `hideCursorOn`, `inspectOn` and `anchorOn` in config.json, default on.
  Off, `Config.binds()` leaves that action's binds out (`Config.isOn`), so the router neither fires nor
  swallows them and they clash with nothing; the bind text stays in the file. A toggle left with no bind
  is switched off at the reload, as when its bind is removed. Settings draws the switch right of the
  binding (schema `onKey`, `SettingRow.svelte`) and dims a switched-off binding; `findBindClash` skips it.
  The schema defaults and ranges are checked against `Tests/fixtures/config_defaults.json`
  (regenerate with `swift run wind-checks --write-defaults` after changing `Config`).
- **Update check (Windows #650, 2026-12-21):** Wind for Mac releases are the repo's `mac-v<version>` tags, and
  the repo's "latest" release is the Windows one, so `Updater.swift` reads GitHub's release list
  (`UpdateCheck.releasesURL`, 100 newest) and `WindCore/UpdateCheck.swift` picks the highest mac-v version that is
  neither a draft nor a pre-release, compares it with `CFBundleShortVersionString` and builds the page's
  `updateInfo` (status `available`/`none`/`error`, the What's new notes with Windows' New:/Faster:/Fixed: kinds,
  the zip size); checked by wind-checks (`UpdateChecks.swift`). The page is Windows' updater, shared in
  `ui-shared/src/update/` (`update.svelte.js`, `UpdateButton.svelte` the sidebar pill, `UpdatePanel.svelte` What's
  new); each app hands it its bridge with `useBridge`. Check for updates on About posts `checkUpdate`; Download posts
  `openRelease` with the version only and the host opens `releases/tag/mac-v<version>` built from it. A Developer ID
  release offers Install instead (next section). The Mac never answers Windows' pretend `test` status. At launch (8 s in,
  never in a test build, never before `onboarded`) `AppDelegate.startupUpdateCheck` opens Settings on the panel when
  there is a newer release, at most once a day per version (`updateShown` in UserDefaults, as Windows' `update.last`):
  `openUpdate` in `__windInit` for a new page, a pushed `showUpdate` for an open one. There is no opt-out (Windows has none).

## In-app update and signing (2026-12-21)
Goal: Wind updates itself and keeps its Accessibility and Screen Recording grants. TCC keys a grant on the bundle
id and the code's designated requirement, so a new build signed by the same Developer ID team keeps them, at the
same path or not. Logic in `WindCore/UpdateCheck.swift` and `WindCore/UpdateInstall.swift` (wind-checks
`UpdateChecks.swift`); I/O in `Sources/Wind/Updater.swift` (`Updater`, `UpdateInstaller`).
- **Signing in CI** (`.github/workflows/mac.yml`, `scripts/release.sh`): with the secrets `MAC_CERT_P12` (base64
  .p12 of the Developer ID Application certificate and key), `MAC_CERT_PASSWORD` and notarization credentials
  (`ASC_KEY_ID`, `ASC_ISSUER_ID`, `ASC_KEY_P8` base64, preferred; or `APPLE_ID`, `APPLE_TEAM_ID`,
  `APPLE_APP_PASSWORD`), a main build imports the certificate into a temporary keychain, signs WindGuard and then
  Wind.app (hardened runtime, timestamp), checks both against the Developer ID requirement, zips with ditto,
  notarizes (`notarytool --wait`, the log on rejection), staples, checks with `spctl` and zips again. Any secret
  missing: ad hoc as before. `dist/signing.txt` says which, and the notes get the matching Install text and the
  marker `<!-- wind-mac-signing: developer-id -->` (or `adhoc`). A certificate without notarization fails the
  build (a signed, unnotarized build would only trade one Gatekeeper prompt for another). PR builds stay ad hoc.
- **The page protocol is Windows' own** (#655, `docs/architecture/09-settings-ui.md`, Updates; page side
  `ui-shared/src/update/update.svelte.js`, the same file Windows uses): `updateInfo {canInstall}`; page -> host
  `checkUpdate`, `openRelease`, `downloadUpdate`, `cancelDownload`, `installUpdate`; host -> page `updateProgress
  {got, total}`, `updateReady {version}`, `updateFailed {reason}`, `updateInstall {result}`. Phases on the page:
  available -> downloading -> ready -> starting -> installing; installfailed after a relaunch that put the old
  version back. The Mac's own words for the ready, restarting and failure lines are props of the shared
  `UpdatePanel.svelte` (`mac/ui/src/Settings.svelte` `UPDATE_TEXT`; the defaults are Windows'). The Mac never
  answers `test`.
- **canInstall** (`UpdateCheck.canInstall`): the release has the marker,
  its `Wind-mac-<v>.zip` asset's `browser_download_url` is exactly
  `https://github.com/Maxaubert/Wind/releases/download/mac-v<v>/Wind-mac-<v>.zip`, there is a SHA-256 (the asset's
  `digest` from the GitHub API, else the notes' `SHA-256 of Wind-mac-<v>.zip` line), and the running copy can
  install: signed by a team (read from its own code with `SecCodeCopySelf`, never a hard-coded fallback) and not
  translocated, on a writable volume, in a writable folder (`UpdateInstall.locationProblem`). Otherwise Download
  opens the release page.
- **Download** (`downloadUpdate`): one at a time (`UpdateInstall.Machine`; a second `downloadUpdate` while one runs
  does nothing, after the swap it answers `updateReady` at once). The release list is fetched again (as Windows: a
  push to main refreshes the zip under the same version) and `UpdateInstall.target` decides: no answer `net`, not
  newer `none`, not installable (or this copy cannot install) `manual`, which turns the panel's Download into the
  release page. Downloads with `URLSession` (https redirects only) into a staging folder from
  `FileManager.url(for: .itemReplacementDirectory, appropriateFor:)` (same volume as the app, `NSIRD_Wind_*`),
  with `updateProgress {got, total}` about ten times a second (total = the release's asset size; the last message,
  got == total, comes when the file is in, and the panel then says "Checking the download"). Then off the main
  thread: SHA-256 (CryptoKit) must match; `ditto -x -k`
  must give exactly `Wind.app`, a real folder (never a symlink); `SecStaticCodeCheckValidityWithErrors` (all
  architectures, strict, nested code, symlinks only inside the bundle) must pass, and the new app must satisfy `UpdateInstall.requirement` (Apple anchor, Developer ID intermediate and
  leaf markers, leaf OU = the running team, identifier `com.maxaubert.wind`), carry the offered version in its
  signed Info.plist, and every other executable in Contents/MacOS (WindGuard) must satisfy the team requirement.
  Ad hoc, Apple Development, another team, a wrong version, a changed file or a wrong digest are refused with
  `updateFailed {reason: mismatch}` (the exact refusal goes to the log); `net` for network and HTTP errors, `disk`
  when Wind cannot stage, unzip or swap. Try again downloads again. Cancel (`cancelDownload`, answered
  `updateFailed {reason: cancelled}`) works until the swap. A download larger than the release's asset size
  (plus 1 MB) stops (`mismatch`).
- **Swap, before updateReady:** quarantine is cleared on the new bundle only, then `renamex_np(new, app, RENAME_SWAP)`: one atomic
  step, the old bundle ends up in the staging folder (`stage/Wind.app`, remembered in `updateBackup`). The bundle
  now at the app's path is checked again with the same rules; refused, it is swapped back (no window between the
  check and the swap for anything to change the checked bundle). The running
  Wind and its WindGuard keep their open files; `Bundle.main` paths now read the new bundle (the open page keeps
  working). macOS checks a rename of an app bundle first; for an unnotarized test build that was an online lookup
  of up to 80 s (2026-12-21), so the swap runs off the main thread. `updateReady {version}` follows. The swap is
  part of the download (unlike Windows, where Setup runs on Restart to update) so that every check and the swap
  are done while the panel still shows the download; nothing restarts until the user asks.
- **Restart to update** (`installUpdate`): `updatePending` (UserDefaults) gets the version, then a detached `/bin/sh`
  (`posix_spawn` with `POSIX_SPAWN_SETSID`, script
  `UpdateInstall.relaunchScript`, paths as arguments) waits for this pid and WindGuard's (`Watchdog.pid`, so the old
  guard never restores saved mouse speeds under the new Wind); the host answers `updateInstall {result: started}`
  and quits 0.3 s later through `NSApp.terminate` (the
  normal path: zoom, cursor, HID gain put back). The helper does not start: `updateInstall {result: failed}` (the
  panel says Wind did not restart; Try again answers `updateReady` at once). The helper opens the new app; if no process runs
  `<app>/Contents/MacOS/Wind` within about 20 s plus 3 s, it moves the new bundle aside, puts the old one back
  and opens it. Otherwise it deletes the staging folder. Later instead of Restart to update: the new app runs at the
  next start, and 30 s after it starts with the version in `updateBackupVersion` it deletes the old bundle
  (`Updater.cleanUpAfterUpdate`; after a rollback it only drops the emptied staging folder).
- **The next launch** reads and removes `updatePending` (`Updater.takeFailedUpdate`, `UpdateInstall.pendingOutcome`):
  the same version as its own, nothing is shown; another version (the helper put the old app back), Settings opens
  with `openUpdate: "failed:<version>"` and the panel says the update did not install, with Try again (as Windows'
  `--update-failed`). Test builds open that window offscreen.
- **Settings reopened** mid-download or after: the fresh page checks, and Download picks up the running download
  or answers `updateReady` at once.
- **Test only** (`#if WIND_TEST_CHANNEL`): `updatefeed <url> <base>` points the check at a local release list
  and allows downloads under `<base>`; `updateteam <team>` pretends another running team.
  `scripts/e2e_update.py` runs it end to end in `build/e2e-update/Apps` (never /Applications) through the shared
  panel: the release page without the marker, the six refusals, a rollback of a new version that does not start
  (and Settings saying it did not install), and a real update with Restart to update into the new version (grant
  kept, old bundle removed, one WindGuard).
- **Shared with Windows:** `ViewMath.swift`, `ZoomController.swift` and `ViewOwner.swift` are checked
  against the repo's `tests/fixtures/shared/` (wind-checks `SharedFixtures.swift`; the Windows tests read
  the same files). Rows tagged `all` come from the Windows code and must match here; deliberate
  differences (wheel glide spring, key pan speed, `setLevel` stopping the ease-out, the still view) are
  `win`/`mac` rows.

## Menu bar panel (0.9.0, 2026-11-23)
Spec and plan: `~/Documents/Claude/research/wind-mac/2026-11-23-menu-bar-and-blink-plan.md` (Part 1). The Mac
counterpart of Windows' tray flyout (`src/tray_app/flyout_*`), built without an on-screen run yet
(`scripts/e2e_menubar.py` is the check).
- **Icon:** the status item shows the glyph only (owner 2026-11-23: no zoom level, no warning sign; the panel
  shows both), plus " needs access" while Accessibility is missing. The glyph comes from one function,
  `AppDelegate.statusIcon()` (still the SF Symbol `plus.magnifyingglass`; Wind's own glyph replaces it there).
  The button has no `menu`: its action runs on mouse up and picks by the event. A left click toggles the panel;
  a right click or Ctrl click shows a small native menu (Open at login, Edit settings file…, Show log, Hide menu
  bar icon…, Quit Wind), set as the item's menu only while it tracks (`showContextMenu`). The test command
  `menu <secs>` opens that native menu.
- **Page:** `ui/panel.html` (`ui/src/panel/Panel.svelte`), a second Vite entry of the Settings build, served from
  the same `wind://ui/` scheme (`UIFiles`). Windows' layout, order and sizes (`flyout_model.h` ComputeGeometry):
  a 300 pt card; the Performance header (96 pt: the level "7.4x" or "Idle", fps, the frame-time trace and the mean
  in ms) when `menuPerf` is on; up to four slider rows (40 pt) in `menuSliders`/`menuSliderOrder` order, ranges and
  steps taken from the Settings rows; the toggle group (one 32 pt bar, a segment per toggle) and the engine field
  (Transform, Render, Backdrop) in `menuToggles` order; Settings and Quit at the bottom (no profiles on the Mac).
  Mac-only banners sit on top only while needed: Accessibility missing (Open Privacy) and macOS Zoom shortcuts on
  (Turn off). "Keep cursor centred" is one segment for `mouseAlign` and `trackAlign` together, on only when both
  are 0, as on Windows. The engine field opens Wind's own list below it (never macOS's menu over it, as Settings'
  selects). Colours are the flyout's four palettes (`ui/src/panel/palettes.css`, the values of
  `flyout_palettes.h`) picked by `uiPalette`; hover 120 ms, press 80 ms, toggle 150 ms, fade in 120 ms, none with
  reduced motion. The view model is pure (`ui/src/panel/panelModel.js`, ports of BuildView, ToggleOn,
  ToggleChanges, BuildPerf, SparkNorm, FormatZoom), checked by `tests/panel-model.nodetest.mjs`; the page by
  `tests/panel.spec.js` (mock host).
- **Window:** `MenuPanelWindow`, a borderless `NSPanel` that can become key, floating level, clear background, no
  native shadow (the page draws it in a 14 pt clear margin left, right and below the card; none above, macOS keeps
  windows out of the menu bar). The `WKWebView` (`drawsBackground` off) is built on the first open and kept,
  hidden, afterwards. The first open waits for the page's height (`panelSize`) before it shows (1.5 s fallback).
- **Placement** (`WindCore/MenuPanel.swift`, wind-checks): the card's right edge under the icon's right edge, its
  top 3 pt under the menu bar and the icon (with an auto-hiding menu bar or in a full-screen Space `visibleFrame`
  reaches the screen top, so the icon is what keeps the card out from under the revealed bar), clamped to the
  screen's visible frame; the page reports its height (more while the
  engine list hangs below the card) and the window is resized and placed again.
- **Focus and hover:** opening asks macOS to activate Wind (`NSApp.activate()`), so the page has the keyboard
  (Tab, a slider's arrows); a close Wind caused (Esc, the icon, the page's close, the icon hidden) hands
  activation back to the app that was frontmost (`giveBackFocus`), so the text field Wind follows keeps its
  keystrokes. macOS refuses that activation now and then (2026-11-23, e2e_menubar: active false, key false; Esc
  and the first slider drag went elsewhere, no hover on Settings/Quit and no tooltips for the owner), so nothing
  else depends on it:
  - the panel is a non-activating `NSPanel` (`.nonactivatingPanel`), key either way, so clicks land at once;
  - WebKit draws hover and shows `title` tooltips only while its app is active, so `PanelPointerView` tracks the
    pointer with an `.activeAlways` tracking area and calls `window.__windPointer(x, y)`; the page sets a `hov`
    class (rules marked `:global`, or Svelte strips them) and draws its own tooltips from `data-tip` after 500 ms;
  - keys may still go on to the app behind (Wind can read as active and frontmost meanwhile), so Esc is taken
    by Wind's event tap while the panel is open (`Magnifier.panelEscape`, `escapeFromTap`): it closes the panel,
    engine list and all, and is swallowed.
- **Closing:** focus loss (`windowDidResignKey`), Esc, a second icon click, Settings, Quit. A click on the icon
  within 300 ms of a close is the click that closed it and does not reopen (`MenuPanel.ignoreClick`, Windows'
  kReopenGuardMs). Not on focus loss, Settings or Quit, nor when Wind was active already, is activation handed back.
- **Writes:** the page posts `setConfig` (sliders, already throttled to one per 50 ms with a flush on release by
  the shared Slider), `setConfigs` (a toggle, both alignment keys at once) and `panelAction setEngine`. The host
  types each with `SettingsWindowController.setting` and coalesces them: at most one `saveConfig` per 50 ms,
  flushed by a timer and at close (the page drops focus on close, so a held slider sends its last value). Only the
  changed keys wait (in arrival order, Windows' WriteThrottle); the flush applies them to the config Wind runs on
  at that moment, so a change made elsewhere meanwhile is kept. A config change made elsewhere is pushed to the
  page (`config`), held while a panel write is pending and pushed after its save if it differs. A refused key
  answers `configWriteFailed`, and the page asks for the config again to undo its optimistic value.
- **Performance:** `Magnifier.beginTick` pushes every tick interval that is not a wake into a 256-sample ring
  (`WindCore` `TickRing`, Windows' TickStats). While the panel is open and `menuPerf` is on, the host sends the ring
  and the level about 10 times a second (`perf`). At 1x the display link pauses, so the ring keeps the last
  session's ticks, as on Windows.
- **Test build:** `panel open|close|js <base64>` on the command channel; `state.json` has `panel` (open, key,
  active, frame, card, status item and visible frame in CG top-left coordinates, the hovered control the page
  reports).

## Hitches as apps open (owner 2026-11-04)
"As if it's getting scheduled out", when a prompt appears or an app opens: a brief freeze on Render. The OS was
not demoting Wind (main thread at priority 46 throughout). `Stall` logs at logLevel 1 any tick with a gap over 20 ms
or a step over 10 ms, naming what ran and the main thread's CPU; `slow present` is a drawable shown over 30 ms after
its tick. `scripts/hitch_truth.py` pans at 3x while apps open and quit, running apps come forward and an alert shows.
- **Accessibility on the main thread**: attaching to the newly active app took 27-58 ms at about 1 ms of CPU, waiting
  for the app's reply, and the tick and tap waited with it. All of `CaretTracker` now runs on `wind.ax`.
- **Dock resize read as a display change**: an app opening or quitting changes the Dock, which posts
  `didChangeScreenParameters`; `screensChanged` blanked the overlay and restarted the capture for 135-166 ms, on every
  launch and quit of an app not in the Dock. It now returns when only `visibleFrame` changed.
- **Prompt watch**: its window list took up to 22 ms on main at those moments; read on a queue now (`promptTick`).
- **`ClearCursor`'s lock**: held across the poll thread's transparent set, it held the tick 10-19 ms whenever a set met a
  busy WindowServer. Those calls now hold a lock of their own (`wsLock`), which only `stop()` takes on main.
- Worst gap in `hitch_truth.py`: 66 ms -> 25 ms, no `slow present`, no recapture; `pan_truth.py` late ticks 10-15 -> 0. What is left comes from WindowServer being
  busy at those moments: 10-17 ms in `CATransaction.commit`, and 20-25 ms gaps with nothing of Wind's
  running (the display link's callback itself came late). Not removable from Wind without moving the tick off the main thread.

## Backdrop engine (config `engine = "backdrop"`, prototype, owner 2026-11-04)
Why: Render's capture brings macOS's recording indicator, a WindowServer window (`StatusIndicator`, 28x28, top right) stacked
above the overlay, so it stays unmagnified on the zoomed view. It cannot be covered: its space is level 800 and anything above
799 needs `com.apple.private.skylight.privacy-indicator`. The only way to have no dot is not to capture.
- `DrawZoom.backdrop`: Render's overlay made clear, with a `CABackdropLayer` magnifying what WindowServer composites below
  (`zoom = (1/L - 1)/2`, layer centre `(C L - W/2)/(L - 1)`). The drawn cursor, ClearCursor, prompts, hand-over and the 1x pointer
  are Render's. No stream, no Screen Recording, no `hasFrame` wait. No class or key: falls back to macOS's zoom.
- A capture running when the engine is switched is stopped at the switch and at any zoom-in: left alone, each zoom-in
  cancelled the idle stop and it ran on with the dot (owner 2026-11-04, `backdrop_truth.py` covers the switch while zoomed).
- `handover` (Settings, under Engine; greyed on Transform; Render too): off, nothing goes to macOS's zoom (owner 2026-11-04, the lock screen too).
  Protected windows and windows above the overlay stay as drawn, macOS's screenshot modes run under the overlay with their real crosshair
  unmagnified, and the lock screen shows unmagnified above the overlay: `DrawZoom.lockUp` gives the real cursor back meanwhile and restarts a capture it stopped.
  loginwindow also owns the Restart and Shut Down prompts: only `CGSSessionScreenIsLocked`, or a window above the overlay, counts as the lock screen (owner
  2026-11-04: the prompt brought the tiny cursor). Tests never open the real prompt, which restarts by itself after 60 s.
- No pixels reach Wind, so no xBR: Backdrop is always Nearest, whatever `renderScaling` holds (the Scaling row is Render's).
  Until 0.5.7 it mapped xBR to `cubic`, which blurred the view with no row to change it (owner 2026-11-08). Every
  `magnificationFilter` but nearest smooths here: a 1 px checker at 3x is 87% grey on linear (lanczos and box read as
  linear) and on cubic, 2% on nearest. `scripts/backdrop_sharp.py` checks it with both `renderScaling` values.
- What is below reaches the screen only as far as a commit dirties the backdrop, so `keepAliveTick` nudges the backdrop layer itself 0.001 pt
  on every refresh the view does not move it. A nudge of the cursor layer alone, or a tick with the view still, redrew part of the view: a
  Terminal scrolled with the pointer still tore in half (owner 2026-11-04; `dispcap --tear`, whole-window flips: 666 of 828 frames torn, 2 of
  895 with the backdrop nudged, 0 of 430 on Render). WindowServer CPU with the view still at 3x is measured in `backdrop_truth.py`.
- ScreenCaptureKit never shows the magnification: `tools/cursorchurn/dispcap` (CGDisplayStream) does, and shows the indicator itself.
  `scripts/backdrop_truth.py`: no indicator or capture, stripes at the level, the point at the centre, content changing below an idle overlay.
- `WIND_ENGINE=backdrop` suites: e2e_hover, e2e_focus, e2e_screenshot, e2e_settings_mouse pass. e2e_draw and e2e_mouse fail only on checks of
  capture, xBR and macOS's speed, on Transform sections the override forces (same with `WIND_ENGINE=draw`), and in one of two runs Inspect's
  crosshair (89 pt against 69 pt).
- Not checked: HDR, DRM video, capture-protected windows, Spaces and full-screen apps, and what the panel itself shows (software only).
