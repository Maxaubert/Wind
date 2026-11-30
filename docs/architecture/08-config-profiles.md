# 08. Config and profiles

All configuration is one file, `magnifier.ini`. It is also the only settings channel between the
processes: `WindConfig.exe` and `WindTray.exe` write it, `Wind.exe` watches and hot-reloads it.
Profiles are full copies of the same file, one per profile. This chapter covers where the file
lives, parsing, hot versus restart keys, profiles, and the key reference.

## The ini as IPC

**Settings travel only through `magnifier.ini`.** `Wind.exe` runs a paced loop where one stalled
millisecond shows as a pan hitch, so the settings GUI (a whole browser engine) lives in a separate
process. The two never message each other about settings: there is one state, on disk, and both
resolve it through `wind::ResolveIniPath()`. The settings app can crash or restart without touching
the magnifier, and the processes run at different integrity levels (`Wind.exe` is UIAccess, the
others are not).

- Every writer uses `wind::WriteTextFileAtomic` (`src/config/profiles_io.h`): write a temp file, then
  `MoveFileExW(MOVEFILE_REPLACE_EXISTING)`. The temp name embeds the process id, so two writers
  never clobber each other's temp file. The temp is written with `WriteFile`, every byte count is
  checked and the data is flushed before the rename: a full disk fails the write and leaves the old
  file in place instead of renaming a truncated one over it. A temp left by a killed process
  (`<file>.ini.<pid>.tmp`) is swept at start by `SweepStaleIniTmp` (core and Settings) once it is
  over a minute old.
- **Around each replace the name briefly refuses opens.** Measured 2026-10-07: during a burst of
  replaces ~1% of reads failed with `ERROR_ACCESS_DENIED` (the replaced file is delete-pending), and
  a replace fails while a reader holds the file. So `ReadTextFileOk` and `WriteTextFileAtomic`
  retry sharing and access errors until a deadline (250 ms; the core's tick reads with 20 ms and
  re-checks on its next poll), and reads share delete so they never block a replace.
- **An unreadable ini is never a missing one.** Before this, a failed open in `LoadConfig` wrote the
  defaults over the user's file, and a failed `ReadTextFile` returned "" to read-modify-write
  callers. Field: dragging the tray's Night light slider mid-zoom made the core reload defaults
  (zoom keys unbound, so the zoom stuck; `onboarded=0`, so the next start opened the setup).
  `LoadConfig` creates the defaults only for a missing file; the hot-reload keeps its settings and
  retries (`config  ini unreadable on reload`); writers that read the live ini first use
  `ReadLiveIni` and stop when it fails.
- The only cross-process kernel objects are the single-instance mutexes, the ini write lock and
  the `Local\Wind_QuitRequest` event (quit, restart handshake, installer). A window message would not
  work: UIPI drops `PostMessage` from a normal process to a UIAccess one. Their names are constants
  in `src/tray/tray_ipc.h` (`kQuitEventName` and the rest); the NSIS and PowerShell copies point there.
- The tray's status block (`Local\Wind_TrayState_v1`) carries status, not settings
  ([01](01-overview.md)).

```mermaid
flowchart LR
  SV[Settings app] -->|setConfig| HOST[WindConfig.exe]
  TRAY[WindTray.exe flyout] -->|atomic write| INI
  HOST -->|UpdateIniText + atomic write| INI[(magnifier.ini)]
  HOST -->|Save: MakeProfileText| PROF[(profiles/Name.ini)]
  INI -->|dir watch, fingerprint, LoadConfig| CORE[Wind.exe]
```

## Where the file lives

`wind::ResolveIniPath()` (`src/config/config_path.h`) probes whether the exe's directory is writable
(a sentinel file opened with `FILE_FLAG_DELETE_ON_CLOSE`).

- Writable (dev build): the ini sits next to the exe, in `build\` (see [11](11-build-test-release.md)).
- Read-only (`C:\Program Files\Wind`): `%LOCALAPPDATA%\Wind\magnifier.ini`, seeded from a template
  next to the exe if one exists, otherwise created by `LoadConfig` with a commented header.
- **Never hardcode `L"magnifier.ini"`.** Program Files is read-only for the non-admin runtime, and a
  write next to the exe fails silently. The same applies to logs (`ResolveLogDir`) and the WebView2
  user-data folder (`%LOCALAPPDATA%\Wind\WebView2`).
- `config_path.h` also holds the two folder lookups every binary uses: `ExeDir()` (the folder of the
  running exe, which also holds the other two) and `UserDataDir()` (`%LOCALAPPDATA%\Wind`, created
  on first use; `session.keep` and `running.model` live there).

## Parsing

`wind::ParseConfig` (`src/config/config.cpp`) is pure and tested. Every `Config` field carries its default
as an initializer, so a missing or malformed key keeps the default; parsing never fails.

- Numeric values are clamped to tested ranges.
- `model` must be `render` or `transform`; anything else (the retired `hybrid` and `magnify` too)
  becomes `transform`.
- Unsafe binds read as unbound (`src/input/keybind_rules.h`, [06](06-input.md)).
- `LoadConfig` is the I/O wrapper, excluded from the test build by `WIND_TESTS`.
- Structure: per line `SplitIniLine` (key and value), `ApplyEmptyableKey` (the exe lists and
  `engine*`, which accept an empty value), then `ApplyValueKey` (a few explicit keys, then a
  `kValueRows` lookup; a bad value throws and keeps the default). After the loop `ClampConfig`
  (the ranged rows, the `renderScaling` migration, the `model` fallback) and `SanitizeBinds`.
- `kValueRows` (`src/config/config.cpp`) holds one row per plain key: the key, its kind (Int,
  Double, Bool01 or String), the `Config` member and an optional range. A new key is a table row
  plus a `kFields` entry in `tests/test_config_defaults.cpp` and a `kAll` entry in
  `tests/test_config_parse_probe.cpp`. `tests/fixtures/config_parse_probe.txt` pins what every
  probed key parses to (regenerate it with `WIND_UPDATE_FIXTURES=1` only for a new key).

## Hot-reload and the UI-only fingerprint

The reload mechanics are in [02](02-tick-loop.md). A reload rebuilds `ZoomController`, so it
collapses an active zoom; therefore `StripUiOnlyKeys` removes the eleven keys the core never reads
(`kUiOnlyKeys` in `src/config/profiles.h`: `uiTheme`, `uiPalette`, `showAdvanced`, `onboarded`, `trayPinned`,
`uiHighResNoticeOff` and the five tray layout keys `trayPerf`,
`traySliders`, `traySliderOrder`, `trayToggles`, `trayToggleOrder`) and the reload is skipped when the stripped
text is unchanged. `profile` stays in the fingerprint, so a profile switch reloads.

**Hot or restart follows from how a value is read.** A key read from `t.cfg` per tick or per
zoom-in is hot. `model` is hot too: both engines are built at startup and it only decides the pick
(a relaunch is needed only when one engine failed to init, see below). A key baked into state at
initialization needs a restart: `zorderBand` and `cursorBandAuto` (overlay and Inspect crosshair creation), `hdrTonemap`
(render engine init), `fastPan` and `smoothPan` (passed to the `TransformModel` constructor), and
`gpuPriority`, which is only half hot: the device build applies it at init, but the game-pacing
decision in `RunTick` reads it live, so a change mid-session can mismatch the two until a restart.
The comment on each `Config` field says which. `lowGpuPriority` is a legacy alias: `gpuPriority`
wins when set, else `lowGpuPriority=1` means `gpuPriority=-1` (`EffectiveGpuPriority`).

Keys of features that were removed (the old sprite cursor and its experiments, the hook write path,
the write-rate and level gates, warm modes 2-4, the composite pulse pacing, the wobble cage) are
simply ignored if an old ini or profile still carries them. `txWarmMode`
values above 1 read as 1.

## Profiles

A profile is a named full snapshot of the settings, keybinds included, stored as
`profiles\<Name>.ini` next to the resolved ini, with `profile=<name>` in the live ini. Pure logic is
in `src/config/profiles.*` (tested); I/O in `src/config/profiles_io.h`.

**Global keys never travel with a profile.** `IsGlobalProfileKey` (`src/config/profiles.h`) covers
`profile`, the UI-only keys `onboarded`, `uiTheme`, `uiPalette`, `showAdvanced`, `trayPinned` and
`uiHighResNoticeOff`, and the session-only screen colour `kSessionKeys` (`colorWarmPct`,
`colorDimPct`, `colorSatPct`). `MakeProfileText` strips them from profile files; `MakeLiveText`
carries them over from the old live text. Both work line by line and keep comments and order. The
UI's `GLOBAL_KEYS` (`ui/src/session.js`) is pinned to the same set through
`tests/fixtures/global_keys.txt`, which a doctest and a node test (`npm run test:rules`) both read.

**The tray menu is saved with a profile** (2026-11-21). The five tray layout keys (`kProfileUiKeys`:
`trayPerf`, `traySliders`, `traySliderOrder`, `trayToggles`, `trayToggleOrder`) are UI-only (no
reload) but profile keys: editing the tray menu lights Save, and a switch brings that profile's
tray menu. A side without them reads as the default layout (`TrayLayoutDefaults`). They were
global before, so `MigrateIniFiles` gives every profile that has none of them the live ini's once
(`AddMissingTrayKeys`), then marks the live ini with the global `trayInProfiles=1` so it never runs again.

**Screen colour is session-only** (2026-11-21). Warmth, Brightness and Saturation apply at once but
are never saved, never count as unsaved, and keep their value across a profile switch, a Discard
and a self-triggered restart. A plain start puts them back to the template defaults
(`ResetSessionKeys`, run by `ResetSessionToProfile`).

**Session model: the live ini is the session, the profile file is the saved state.**

- Every settings change writes only the live ini, and the core hot-reloads it.
- The profile file changes on Save (`saveSession`) or when a keybind is captured
  (`setConfigPersist`, which writes that key to both).
- Unsaved means `SessionDiffers(live, profile)`: a profile-scoped key differs; globals ignored.
  Values compare trimmed and numerically (`1.0` equals `1`), and a key one side lacks reads as its
  built-in default when the first-run template carries it, so a tray slider dragged back to its
  default is not "unsaved" (`model` is excluded from that rule; keys outside the template stay
  missing-versus-present).
- At start the core runs `ResetSessionToProfile`, so unsaved changes and the screen colour never survive a restart,
  unless `%LOCALAPPDATA%\Wind\session.keep` marks a restart Wind triggered itself (Restart Wind, or
  an engine change or profile switch with a model change while Wind runs one engine). It is
  consumed once.
- Tray Quit compares the files and prompts Save, Discard or Cancel. After the prompt it re-reads the
  live ini under the write lock and stops if the active profile changed meanwhile; Discard re-reads
  the profile file. A prompt that fails to open stops Quit (never a silent drop), and the prompt
  cancels itself when the served Wind exits (`ServedWindExited`), so it never acts on a new Wind.

**Switching** (Settings or the tray flyout, one implementation: `wind::SwitchProfile` in
`src/config/profile_switch.h`; each surface only maps its result to its own messages):

1. Read and check the profile with `ProfileTextError`, which rejects binary, oversized or
   unparseable text. A read failure is distinct from an empty file; treating a locked file as empty
   would reset the user to defaults.
2. Settings asks Save, Discard or Cancel when the session has unsaved changes. The tray flyout
   asks too, through its own `ConfirmSwitch` prompt (`src/tray_app/`).
3. Write `MakeLiveText(profile, oldLive, name)` over the live ini.
4. The core hot-reloads it, `model` included (`running.model` reads `live`). Only when Wind runs
   one engine (`running.model` names it) and the parsed `model` differs does the surface relaunch
   `Wind.exe` (`EngineSwitchesLive`, `src/config/profiles_io.h`), writing `session.keep` first. If that
   relaunch fails, it writes the old `model` back (`RevertModelAfterFailedRelaunch`, also used by
   the tray's engine pick), so the ini always matches the running engine.

**That relaunch uses the eviction handshake, never a kill.** The new instance finds the
single-instance mutex held, sets `Local\Wind_QuitRequest` and waits for the old one to exit. Only a
clean exit restores the OS cursor and releases `ClipCursor`.

**An empty profile file means factory defaults**: every profile key falls back to its `ParseConfig`
default. "New profile" writes a near-empty file (a comment plus `model=transform`) and switches to it.
"Duplicate current" (`createProfile` with `fromCurrent=1`) instead writes `MakeProfileText(live)`: the
session as it stands, unsaved changes included, so `model` is unchanged (no restart) and the
outgoing profile is not mirrored into (`DoSwitchProfile(name, mirrorOutgoing=false)`).

**Seeding.** `EnsureProfilesSeeded` runs at startup before the ini mtime is recorded. With no
`profiles\` directory it creates one, saves the current settings as `Default.ini` and writes
`profile=Default`. The directory is the latch, so a failed `Default.ini` write removes it again, and
the function returns false: `createProfile` then fails rather than create the directory itself. On a
first run with no ini at all the seed text is `DefaultIniText()` (the commented template), so the
live ini is the template plus `profile=Default`, not a one-line file that `LoadConfig` would accept
as complete.

**Listing** (`ListProfileFiles`) keeps only long names ending in `.ini`: `*.ini` also matches 8.3
short names, so a backup such as `Work.ini_bak` would otherwise list as a phantom profile.

**Names** become file names: `ProfileNameError` rejects path and control characters, leading or
trailing dots and spaces, reserved device names and names over 40 characters. Matching is
case-insensitive (`SameProfileName`).

## Key reference

Every key works in the ini whether or not Settings shows it. Keys hot-reload unless marked.

**Binds.** All ship unbound until the first-run setup.

| Keys | Meaning |
|---|---|
| `zoomInVk`/`zoomInMods`, `zoomInButton`/`zoomInButtonMods`, and the `*2` alternates; same for `zoomOut*` | Hold to zoom. Buttons: 1/2 side buttons, 3/4/5 left/right/middle click (with modifiers), 6/7 wheel up/down |
| `panLeftVk`, `panRightVk`, `panUpVk`, `panDownVk` + `*Mods`, `panKeysOn` | Keyboard panning while zoomed |
| `hideCursorVk`/`hideCursorMods`, `hideCursorOn` | Hide or show the pointer, zoomed or at 1x |
| `cursorLockVk`/`cursorLockMods`, `cursorLockOn` | Inspect mode |
| `fixedViewVk`/`fixedViewMods`, `fixedViewOn` | Anchor to centre: toggle a zoomed view fixed on the screen centre (#512) |
| `recenterVk`/`recenterMods` | Recentre the view on the cursor |
| `quickZoomHotkeyMode`, `quickZoomModifier` (default Ctrl), `quickZoomVk`/`quickZoomMods`, `quickZoomDefault` (4.0) | Quick zoom: modifier + a zoom key (mode 0) or a dedicated hotkey (mode 1) toggles between 1x and the remembered level |
| `noSwallowApps` | Exes where the keyboard hook is dropped |

**Zoom and view.**

| Keys | Meaning |
|---|---|
| `maxLevel` (30), `zoomInSpeed` and `zoomOutSpeed` (1.75), `wheelZoomSpeed` (0.6, a notch relative to the hold speed), `zoomEaseOutMs` (115), `smoothZoom*` | Range and feel of the zoom; the wheel glides to its target on a 250 ms spring (`ZoomController`, as on the Mac) |
| `cursorSensitivity` (1.0), `panSpeed` (1.0), `panGlideMaxPx` (0) | Mouse and arrow-key pan speed; the pan glide's distance, which also sets its ease (#430, #434) |
| `gameCursorLagMs` (-1) | How late the view follows the pointer while a full-screen game hides it and draws its own cursor; -1 = one display frame, 0 = off (#443). Ini only |
| `mouseAlign` (0 centred, 1 within the edges), `mouseMarginPct` | Where the pointer sits while the view moves |
| `trackCaret` (1), `trackFocus` (0), `trackAlign`, `trackGlideMs` (200), `trackMarginPct` (15) | Follow the text caret and keyboard focus; `trackMarginPct` is the within-edges margin, % of the view on each side |
| `trackJava` (1) | Read Java apps' caret through the Java Access Bridge; 0 never loads the bridge DLL (#515, see 07) |
| `lockApps`, `warpLock` (0) | Games whose sessions pan from raw mouse motion; heuristics for unlisted games |
| `multiMonitor` (1) | 1 follows the cursor's monitor at each zoom-in; 0 keeps the primary |

**Image and cursor.**

| Keys | Meaning |
|---|---|
| `txSamplingMode` (0) | Transform sampling: 0 nearest, 1 smooth (Settings: Transform scaling, formerly "High resolution cursor", [05](05-transform-engine.md)) |
| `edgeClip` (1, hot) | While a transform session is zoomed, clips the pointer 1 px inside the monitor's left and top edges so it cannot rest on the contested outermost pixel (cursor-shape flicker there). The right and bottom stay open so the cursor can slide off the screen, as at 1x. A tighter existing clip (game confine, Inspect) always wins; 0 turns it off. Rationale: `Config::edgeClip` in `src/config/config.h`, mechanics in `TransformModel::edgeClipManage` |
| `renderScaling` (0), `upscaleTiming` (0) | Render engine scaling: 0 nearest, 1 xBR, 2 NVIDIA Image Scaling (Settings: Render scaling, [04](04-render-engine.md)); `bilinear` is retired and only migrates (0 keeps nearest). `upscaleTiming=1` logs the filter's GPU time |
| `sharpness`, `brightness`, `hdrTonemap` (1) | Render engine image |
| `cursorConstantSize` (0), `cursorVisibility` (`auto`) | Render cursor size and when it is drawn |
| `colorSatPct` (100) | Session-only like warmth and brightness (reset at every start, never in a profile). Saturation, 20-150 (never 0: greyscale merges text colours); applied before warmth and brightness ([04](04-render-engine.md)) |
| `colorWarmPct` (0), `colorDimPct` (100) | Warmth and brightness filter. Warmth 50 = 1200 K (Night light at full), 100 = pure red ([04](04-render-engine.md)). `colorWarmScale=2` marks the scale: at start, `MigrateWarmScale` halves `colorWarmPct` once in the live ini and every profile that lacks it (2026-11-21), so new profile seeds carry it |
| `outline*` | Zoom outline |

**Engine.** `model` applies live on the config reload (#455); Wind relaunches only when one engine
failed to init.

| Keys | Meaning |
|---|---|
| `model` | `transform` (default) or `render`; anything else, the retired `hybrid` (Auto) included, reads as `transform` |
| `engineGame`, `engineAcrylic`, `engineDesktop`, `engineOther` | Dormant since #508: read only by the removed Auto pick |
| `desktopTransform` (1) | Let Auto use the transform on the desktop when UIAccess is available |
| `transformExclude`, `renderExclude` | Dormant since #508: read only by the removed Auto pick |
| `vsync` (1), `dwmFlush` (0), `gameFpsCap`, `gpuPriority` (restart) | Render pacing and game coexistence |
| `zorderBand` (0, restart) | 16 covers the shell in the UIAccess build, at the cost of the Snipping Tool ([04](04-render-engine.md)) |

**Global and UI.** `profile`, `onboarded`, `uiPalette` (`grey`, `ember`, `ocean`, `hicon`),
`showAdvanced`, `trayPinned` (1 = keep the tray icon on the taskbar, 0 = hidden-icons overflow; applied by WindTray),
`uiHighResNoticeOff` (1 = the Smooth transform scaling notice is never shown; set by its
"Don't show this again" box, #441).
`uiTheme` is a legacy key, ignored. The tray layout keys `trayPerf`, `traySliders`,
`traySliderOrder`, `trayToggles`, `trayToggleOrder` are UI-only but saved with a profile.

**Transform and diagnostics.** Hot unless noted; the full text is on the `Config` field.

| Keys | Meaning |
|---|---|
| `edgeClip` (1) | While a transform session is zoomed, `ClipCursor` 1 px inside the monitor's left and top edges keeps the pointer off the contested outermost pixels (edge cursor-shape flicker); 0 lets the pointer reach the top-left corner pixel. The trade-off is recorded at `Config::edgeClip` in `src/config/config.h` |
| `lockedBallistics` (1) | Locked games pan with the learned input-to-output gain (`GainLearner`); 0 pans with plain raw mickeys |
| `smoothPan` (0, restart) | Hold the display composited while zoomed (a 1 px pin) so flip-model games keep DWM's pan path |
| `fastPan` (1, restart) | Pan through the private `SetMagnificationDesktopMagnification` channel (finer than the public write) |
| `mpoGuard` (1), `mpoGuardLiftWall` (1), `mpoGuardTest` (0) | The MPO guard effect, whether it lifts the pan walls while plane-free, and a diagnostic that applies it on an MPO-off boot |
| `mpoNearestGuard` (1) | Allow nearest sampling on an MPO-on boot, relying on the guard; 0 turns nearest into smooth on such boots ([05](05-transform-engine.md)) |
| `txRestLevel` (1.0) | Level the transform rests at when idle; above 1.0 parks a hair off identity (costs a composed desktop) |
| `txNativeCursor` (1) | Mouse tracking (Settings > View, transform engine): 0 = Wind, Wind moves the view and draws its own pointer; 1 = Native, Windows' magnifier logic ([07](07-cursor.md#wind-mouse-tracking-txnativecursor0-the-default)); read at zoom-in |
| `txTrace` (0) | 1 records a per-tick trace and writes `txtrace-<ms>.csv` to the log folder at each session end |
| `zoomTrace` (0) | 1 logs a zoom-in/zoom-out timeline per zoom (#310) |

`diagnostics=1` writes the frame-pacing log; the rest is in [12](12-instrumentation.md). The other
transform tuning keys (`tx*`, `ixDecimate`, `mpoBuster`, `tdrTest`) are documented on their `Config`
fields in `src/config/config.h`.
