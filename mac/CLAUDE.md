# Wind for Mac

macOS fullscreen magnifier (Swift 6, SwiftPM, AppKit menu-bar agent) driving WindowServer's zoom
through private SkyLight calls. The Mac version of Wind (`~/Documents/Claude/Github/Wind`, Windows).
How the macOS zoom behaves and why: `docs/architecture.md`. Keep it in step with the code.

## Commands
- `swift run wind-checks`: unit checks for `Sources/WindCore` (no XCTest/swift-testing in CLT).
- `scripts/build.sh` builds `build/Wind.app`; `scripts/build.sh install` installs to /Applications
  and relaunches. Signs with the Developer ID Application identity in the
  login keychain (team WV7BY8CUM8 first; `WIND_SIGN_IDENTITY` overrides) so the Accessibility grant survives rebuilds.
  Without one it signs ad hoc. The old `windmac-dev` keychain is retired (its password was lost, 2026-11-22).
- `scripts/release.sh`: the public release zip (`dist/Wind-mac-<version>.zip`, licence inside, refuses a build with the
  test channel): Developer ID signed and notarized when CI has the signing secrets, else ad hoc (`dist/signing.txt`).
  `.github/workflows/mac.yml` runs the checks on PRs and publishes `mac-v<VERSION>` on main (never the repo's latest
  release; the notes' signing marker decides whether Wind installs it itself). Design: `docs/architecture.md`, In-app update and signing.
  Bump `VERSION` in the PR and add its section to `CHANGELOG.md` (the PR check needs both).
- `scripts/build.sh test`: `build/test/Wind.app` with the e2e command channel compiled in.
- App icon: `assets/Wind.icon` (Icon Composer) compiled by `scripts/make_icon.sh` (needs Xcode) into the
  committed `assets/icon/` (Assets.car: no grey plate on macOS 26+; Wind.icns for older macOS).
- Settings UI (`ui/`, Svelte; files shared with the Windows settings app are in `../ui-shared/src`, imported as
  `$shared/...`, and a change there must pass the Windows `ui/` suite too): `npm ci && npm run build`, `npx playwright test` (mock bridge, WebKit +
  Chromium), `npm run test:rules` (keybind rules and config defaults). Design: `docs/architecture.md`, Settings window.
- `python3 scripts/e2e_update.py`: the in-app update end to end in a temporary install folder (never /Applications):
  refusals (ad hoc, tampered, wrong team, version, digest), rollback and "did not install", Download and Restart to update.
  Run it after touching `Updater.swift`.
- `python3 scripts/e2e_settings.py`: the settings window in the test build (page writes, keybinds, setup).
- `python3 scripts/e2e_settings_mouse.py`: the settings window ON SCREEN with real clicks and keys (select list, slider arrows),
  and no real cursor over it zoomed on render (Wind's own cursor sets, `ClearCursor.hookOwnSets`).
- `python3 scripts/e2e_menubar.py`: the menu bar panel ON SCREEN with real input (vmouse, sudo): placement under the icon, hover, slider and toggle writes, Esc, outside click, icon clicks, the right-click menu.
- `python3 scripts/e2e.py`: e2e checks; builds and runs the test app in place of the installed one, restores it after.
- `python3 scripts/e2e_mouse.py`: real-HID pointer e2e via `tools/vmouse` (Karabiner, sudo).
- `python3 scripts/e2e_anchor.py`: Anchor to centre with real HID (vmouse, sudo): fixed view, zoom-out, Inspect, shared keys.
- `python3 scripts/e2e_caret.py`: real typing in TextEdit, Terminal, Safari, Chrome, Claude Code
  (unlocked screen; types only into its own WINDTEST window, never presses Enter).
- `python3 scripts/e2e_secure.py`: binds under Secure Input (password fields): a held key ends, mouse buttons still zoom (vmouse, sudo).
- `python3 scripts/e2e_syszoom.py`: macOS Zoom clash and Wind's fix (opens System Settings, leaves
  every macOS Zoom shortcut off).
- Run all three after touching `Magnifier.swift`, `SkyLight.swift` or `CaretTracker.swift`.
- `python3 scripts/e2e_focus.py`: keyboard focus tracking in a throwaway Chrome (WIND_ENGINE=draw for render).
- `python3 scripts/e2e_draw.py`: the render engine (`engine = "draw"`; Transform, `"zoom"`, is the default since 2026-11-02); `WIND_ENGINE=draw`
  runs any suite on it. Both start the test build directly so it inherits Screen Recording from the terminal.
  `WIND_CURSOR=wind` runs any suite with Wind's own cursor.
- Render scaling (`renderScaling`: 0 Nearest, 1 xBR only, owner 2026-11-03; design in `docs/architecture.md`, Render scaling):
  `e2e_draw.py` checks both on screen against `tools/upscaleref` (the Windows HLSL); `python3 scripts/scaling_truth.py`
  measures GPU, CPU and pan pacing per filter at 3x and 6x. `WIND_SCALING=1` runs any suite with xBR.
  xBR draws into a CAMetalLayer: never a new IOSurface as layer contents per frame (WindowServer skips refreshes).
- `python3 scripts/pan_truth.py`: stutter while zoomed on the zoomed screen (pan, stop, pan again; zooming
  further); every movement start must be as smooth as its middle.
- `python3 scripts/handover_truth.py`: panning with a system alert up on the zoomed screen (Transform, Render drawing
  it, `--states zoomalert,handover --tier 250` the hand-over to macOS's zoom); run it after touching `DrawZoom` prompts or the capture.
- `python3 scripts/churn_truth.py [--target ChatGPT]`: the real cursor over an app that sets it on every move (Chromium), measured outside Wind; run it after touching `ClearCursor`.
- `python3 scripts/glimpse_truth.py`: the real cursor ON SCREEN at hover changes (frames counted with `tools/cursorchurn/curseen`); run it after touching `ClearCursor`.
- `python3 scripts/tooltip_truth.py`: AppKit tooltips while zoomed (takes the screen with an active probe window); run it after touching how Wind hides the real cursor.
- Health log (`Health.swift`, `~/Library/Logs/Wind/health.log`, kept across launches): `python3 scripts/health_audit.py
  [--days N]` says what went wrong during days of the owner's use (real cursor leaks = the small dot #661, crashes,
  engine failures, lock screen, stalls). `python3 scripts/health_truth.py` checks it ON SCREEN against pixel truth
  (`tools/sckcap`, Screen Recording for the terminal). New hard-to-reproduce bugs get a health event, not a guess.
- `python3 scripts/hitch_truth.py`: view stalls as apps open, quit and alerts show, from Wind's `slow tick` lines (`Stall`); run it after touching anything on the main thread's tick path.
- `python3 scripts/backdrop_truth.py`: the Backdrop engine (no capture); `WIND_ENGINE=backdrop` runs a suite on it. ScreenCaptureKit cannot see it (`tools/cursorchurn/dispcap` can).
- `python3 scripts/backdrop_sharp.py`: Backdrop stays Nearest (sharp) with either `renderScaling`, scored on a 1 px checker.
- `python3 scripts/edge_truth.py`: the pinned view at screen edges on the zoomed screen (edge shake).
- `python3 scripts/wobble_from_log.py [HH:MM:SS]`: cursor wobble from a real session in the log (logLevel 2).
- `python3 scripts/e2e_screenshot.py`: screenshot mode (area, window, Cmd+Shift+5) and the colour sampler while
  zoomed, both engines; clicks and Escape only while screencapture or the sampler holds the pointer.
  It also covers Wind's own selection (Cmd+Shift+4 while zoomed: saved rect exact, Option, Shift, Escape,
  clipboard, window mode, native at 1x and with `ownScreenshot` off); `python3 scripts/drawshot_truth.py`: its smoothness on the zoomed screen.
  Both point the owner's `location-screenshot`/`show-thumbnail` at build/ and restore them (never the Desktop).
- `python3 scripts/e2e_hover.py`: hover in other apps while zoomed (a notification banner, SwiftUI and AppKit
  hover, click-through), every engine and cursor, plus the cursor given back at 1x; run it (and `e2e_draw.py`'s
  Dock, app-switch and prompt checks) after touching how Wind hides the real cursor or `AlwaysOwnsCursor`.
- `python3 scripts/cursor_truth.py`: Wind's cursor and Inspect's crosshair measured on the ZOOMED screen
  (what the owner sees, frame by frame); run it after touching either or the write order.
- `python3 scripts/screenshot_truth.py`: macOS screenshot mode on the ZOOMED screen (crosshair wobble, band lag, pacing); run it after touching the still view in screenshot mode.

## Gotchas
- Never warp the pointer, rewrite event locations or use `CGAssociateMouseAndMouseCursorPosition`
  while zoomed: the zoom reinterprets them and the pointer snaps. Move it with `placePointer`
  (a `keepPointer=false` view write). Warps are fine at 1x only (tests warp before zooming in).
- Normal zoom writes use `keepPointer=true`; `false` makes a pointer-following view run into the corner.
- Test builds log to `~/Library/Logs/Wind/test/`; the installed app to `~/Library/Logs/Wind/` (tests no longer rotate the owner's log away).
- Measure the hand from ONE pointer read per tick against Wind's own computed carry; never from a
  read taken right after a zoom write (it can be off by a whole point, or tens of points near edges).
- `Magnifier.step` is a driver over phase methods with a `TickCtx` (map in `docs/architecture.md`, "The tick's
  phases"). Keep the phase order, and the driver's `defer` that sets `prevRawMotion`/`prevRawStep`.
- `scripts/explore.py` stress-tests edges, corners and zooming with the virtual mouse; run it after
  touching placement (report in `build/explore-report.txt`).
- While a game holds the pointer, pan only from raw HID counts (`RawMouse`): tap deltas then
  include Wind's own echoes and run away. Game lock = cursor hidden while the mouse moves.
- `scripts/build.sh` fails on a compile error. Never mask it: a stale binary passed tests before.
- `screencapture` shows the unzoomed desktop; verify the view with `SLSGetZoomParameters` readback.
  An SCK stream with the cursor that excludes only a windowless process shows the zoomed screen.
- A window moved with `setFrame` reaches the screen 1-2 frames after a zoom write: anything drawn
  to match the zoom is a layer in a window that never moves, moved before every view write.
- macOS Zoom's shortcuts must stay off (issue #1); its prefs are not writable, use `SettingsToggle`.
- The command channel lets any same-user process drive Wind's Accessibility grant: it is compiled
  only into test builds (`#if WIND_TEST_CHANNEL`). Never compile it into the installed app.
- The crash guard runs as `Contents/MacOS/WindGuard` (a copy of the binary) so `pkill -x Wind`
  does not kill it. Sign it before the bundle with the same identity: the updater refuses a download whose WindGuard is not the team's.
- The updater installs only a download signed by the running app's own team (read from its code) with the offered
  version; never add a fallback team or skip a check, and keep its feed and test hooks inside `#if WIND_TEST_CHANNEL`.
- The update panel speaks Windows' protocol (`ui-shared/src/update/`, docs/architecture/09 Updates): no Mac-only
  update messages. The Mac swaps the bundle before `updateReady`; `installUpdate` only quits and relaunches.
- Accessibility calls never go on the main thread (`CaretTracker`'s `wind.ax` thread): each one waits for the app and stops the view.
- Tests zoom the real screen; the owner allowed that for this machine.
