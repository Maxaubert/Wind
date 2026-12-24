# 09. The settings UI

Settings run in `WindConfig.exe`, a thin C++ WebView2 host (`src/config_ui/main.cpp`) that loads
a built Svelte app from `ui/dist/`. It talks to the core only through `magnifier.ini`
([08](08-config.md) explains why). This chapter covers the host, the bridge, the
schema-driven app, how changes are saved, the Actions page, the tray menu page, themes, onboarding,
accessibility and testing.

## The host

`wWinMain` enforces one instance (`WindConfig_SingleInstance`; a second launch focuses the
window), picks settings or onboarding mode, creates a frameless `WS_POPUP` with its own hit-testing
(the page's `app-region: drag` CSS drives dragging) and starts WebView2.

- **The WebView2 user-data folder is explicit**: `%LOCALAPPDATA%\Wind\WebView2`. The default, next
  to the exe, is read-only in Program Files; environment creation then fails and the window paints
  empty.
- **The UI is served from a virtual host**: `https://wind.config/` maps onto `<exeDir>\ui\dist`
  (`?mode=onboard` for onboarding). A missing WebView2 Runtime is logged, explained in a message
  box, and the process exits.
- **Crash recovery.** RTSS's global hook can crash the WebView2 browser process at start (it reads
  a `dxgi.dll` that WebView2 already unloaded). On `ProcessFailed` the host recreates the engine,
  at most 3 times a minute (`src/config_ui/webview_recover.h`), and hands back the page's unapplied
  edits.
- **Keyboard focus lives in the page** (#514). WebView2 never takes focus by itself, so the host
  calls `MoveFocus` (`FocusPage`, only while the window is active) on first paint (`ready`), after
  each navigation, on `WM_ACTIVATE`/`WM_SETFOCUS`, and when a second launch re-opens the window
  (`WM_APP_FOCUS_PAGE`). `MoveFocusRequested` (Tab past either end) cycles back into the page instead
  of leaving focus on the empty host. `WS_SYSMENU` gives the captionless window Alt+Space and the
  taskbar menu; it draws nothing because `WM_NCCALCSIZE` removes the whole caption.
- **Watchdog.** A 1 s timer closes Settings when Wind is gone. `ShouldCloseOnWindGone`
  (`src/config_ui/wind_watchdog.h`, pure) requires Wind to have been seen running first and two
  consecutive misses. The probe (`WindAlive`) is a zero-timeout wait on a `SYNCHRONIZE` handle to
  Wind.exe, which Windows grants against the UIAccess process. The Toolhelp process-name scan runs
  only to find the process: at first, after the handle signals (a restarted Wind), or when the open
  fails.

```mermaid
flowchart TD
  A[WindConfig.exe starts] --> B{--onboard flag?}
  B -->|yes| O[Show onboarding]
  B -->|no| C{onboarded=1?}
  C -->|no| D{Launch Wind.exe ok?}
  D -->|yes| E[Exit: Wind starts us with --onboard]
  D -->|no| O
  C -->|yes| F{Wind running?}
  F -->|no| G[Launch Wind.exe] --> S[Show settings]
  F -->|yes| S
```

Settings never runs without the magnifier and never shows over a config that has not been
onboarded.

## The bridge

The page posts JSON with `window.chrome.webview.postMessage`; `HandleWebMessage` is the
authoritative message list (its dispatch chain in `src/config_ui/main.cpp`; each longer message has
its own `On<Message>` handler just above it), and `ui/src/bridge.js` mirrors it (request/reply pairs become
promises). The host's JSON helpers live in the pure `src/config_ui/bridge_json.h`
(`tests/test_bridge_json.cpp`): `JsonField` reads one top-level string field and nothing else (the
page stringifies every value), and `JsonEscape` covers every control character: one unescaped
newline makes the reply invalid and the page waits forever.

| Message | Kind | Effect |
|---|---|---|
| `getConfig` | reply `config` | Every live key and value, and `runningModel` (the engine the live Wind loaded, from `%LOCALAPPDATA%\Wind\running.model`; absent when Wind is not running, then the page uses the ini). An ini that exists but cannot be read gets `configUnreadable` instead, and the page asks again (never an empty ini shown as all defaults) |
| `setConfig` | fire | Atomic write of one key to the live ini |
| `ready` | fire | Two frames after mount; the host logs launch-to-paint |
| `window` | fire | `minimize`, `maximize` (toggles restore), `close`, `quitWind`, `restartWind` (writes `session.keep` first; replies `restartFailed` when Wind cannot be launched) |
| `openIni` | fire | Open `magnifier.ini` in the `.ini` handler or Notepad |
| `exportDiagnostics` | fire | Zip `%LOCALAPPDATA%\Wind\logs` to the Desktop on a worker thread (the window stays responsive; a repeat click while it runs is ignored), then reveal it in Explorer |
| `pickExe` | reply `exePicked` | File picker; replies with the bare exe name, because rules match by name |
| `listPrograms` | reply `programs` | The exe names of the programs with a window open, for Add a program. Store apps can only be added this way: their folder is locked, so the file picker cannot reach them |
| `openRepo` | fire | About's "Star on GitHub": opens the fixed repo URL in the default browser; nothing in the message is used |

## The schema-driven app

The page is generated from `groups` in `ui/src/settings-schema.js`. A row may carry `showIf` (hidden
unless another setting has a value), `offIf` (kept in place but dimmed and inert while another
setting has a value: Release glide while Smooth transform scaling is on) and `tag` (a small label
after the name: Transform scaling is tagged Experimental). The Engine card's two Scaling rows
follow the engine: Transform scaling (`txSamplingMode`) unless it is Render, Render scaling
(`renderScaling`: Nearest, xBR, NVIDIA Image Scaling) unless it is Transform. The Engine row offers
Transform and Render (Auto was removed in #508) and is a plain row, not an advanced one. The groups: Hotkeys, Zoom,
View, then below a divider Actions, Tray menu, Preferences (with the Screen light card) and About. Each group has a label, an
icon, a banner description and cards of rows; each row names its ini key, type, label, description
and default. `Settings.svelte` is the shell (title bar, sidebar, banner, search), and
`controls/SettingRow.svelte` renders every row by type:

| Type | Widget | Notes |
|---|---|---|
| `keybind` | `controls/Bindings.svelte` (onboarding uses `lib/KeybindCapture.svelte`) | State lives in sibling keys (`buttonKey`, `vkKey`, `modsKey`); zoom rows take two slots |
| `toggle` | `controls/Toggle.svelte` | `1`/`0` |
| `slider` | `ui-shared/src/controls/Slider.svelte` | `min`, `max`, `step`, `unit` (also `aria-valuetext`) |
| `select` | `controls/Select.svelte` | `options` + `optionLabels` |
| `engine` | `controls/EngineRow.svelte` | `model`; applies live, an inline Restart Wind button only when Wind runs one engine |
| `palette` | `prefs/ThemePicker.svelte` | Four mini window cards; writes `uiPalette` |
| `button`, `about` | `SettingRow`, `ui-shared/src/controls/About.svelte` | Actions and the logo |

- **Advanced rows** (`adv: true`) show inline while the global `showAdvanced` key is on
  (Preferences > Show advanced settings). Search always finds them.
- **`showIf: {key, eq}`** (or `ne`) hides a row unless another key has that value; each engine's
  scaling row shows only for its engine.
- **Removed from the UI is not removed from the product.** Many keys have no row (quick zoom
  setup, outline, `sharpness`, `multiMonitor`, the `tx*` knobs). The core still parses
  them, and Open settings file is the way to edit them.
- Adding a setting is normally a schema row plus a `ParseConfig` table row (`kValueRows`) and a
  `kFields` entry (see 08).
- Copy rules (in the schema header): plain language, no toggle label starting with "Enable", no
  description that restates its label.

**Search** (`ui-shared/src/search/`). `search.js` is a pure ranker: label exact, word prefix, substring
or fuzzy (one typo for 4–7 letters, two for 8+), then the row's `keywords`, description, card and
group. Every query word must match. The result is one ranked list (`Results.svelte`); each hit renders
with the real `SettingRow` (passed in as its `Row` prop), so it is edited in place. Every labelled row carries `keywords`, and a test enforces
it. The tray item lists are not schema rows and are not searchable.

**Visual tokens** live in `ui/src/design/tokens.css`, taken from
`docs/design/settings-2026-10/FINAL-v10-grey.html` (reference render `FINAL-reference.png`).

## How changes are saved

- Every change writes the live ini at once (`setConfig`) and the core hot-reloads it. There is no Save.
- The ini is shared with the tray flyout and hand edits, so the page re-reads it when the window
  regains focus and after a `configWriteFailed`, and reloads only if something differs.
- **Smooth transform scaling notice** (#441): `guard()` in `Settings.svelte` holds back
  `txSamplingMode` 0 to 1 and shows a `Prompt` (with its optional `checkLabel`/`bind:checked`
  checkbox) unless the global UI-only key `uiHighResNoticeOff=1` is set. Use Smooth writes the
  opt-out (when ticked) and then `txSamplingMode=1`; Cancel and Esc write nothing, and
  `Select.svelte` redraws the select from the prop after every change. Search results and a program's page go
  through the same `guard()`.
- **Prompts** are `ui-shared/src/prompts/Prompt.svelte`, focus-trapped by `lib/dialog.js`.

**The engine keeps special handling.** `model` applies live when the host reports
`runningModel: "live"` (both engines up). Otherwise Wind runs one engine until it restarts, so the
engine row writes the ini, then `restartWind` writes `session.keep` and starts `Wind.exe`, which
evicts the old instance. On `restartFailed` the page reverts the row and the ini.

```mermaid
sequenceDiagram
  participant S as Settings page
  participant H as WindConfig host
  participant I as magnifier.ini
  participant W as Wind.exe
  S->>H: setConfig(key, value)
  H->>I: atomic write
  W->>I: watch fires, fingerprint differs, reload
```

## Actions page

`ui/src/actions/` draws the list of programs and one program's page; the rules themselves are in
[08](08-config.md#actions-settings-per-program).

- **The list** reuses the tray's `DragList.svelte`, under the header Programs. Each row: name, when it
  applies, the number of own settings, an info icon and an on/off switch. The on/off switch exists only
  here.
- **The info card** (`InfoCard.svelte`) opens on a click on the info icon, never on hover, and lists only
  the program's own settings by name and value (`ownList`). Card and arrow are one SVG outline,
  centred on the icon and kept inside the window; a long list scrolls inside the card.
- **Remove** sits on the program's page under "Use these settings", as `HoldButton.svelte`: it fills while
  held (mouse, Space or Enter) and acts only when full, after a short success state. There is no prompt.
  The rule is saved as removed at once; the list draws it one more time while its row folds away
  (`leaving` in `Settings.svelte`).
- **Add a program** (`AddProgram.svelte`) lists the open programs (`listPrograms`) and has Browse. A
  program that already has an in-front rule opens instead of being added twice.
- **A program's page** shows every row of Hotkeys, Zoom and View, advanced rows too, with the same
  `SettingRow`. Values are the normal settings with the rule's own on top; `showIf` reads those.
- **A changed row is the program's own** and carries a reset button. That button is the only sign of
  it, and it makes the row follow the normal setting again. The row stays its own when the two
  values happen to be equal.
- **A keybind row stores all its keys together** (`keysOf`). `Bindings` and `PanBinding` pass `'arm'` and
  `'cancel'` to `live()`, so a cancelled recording leaves a following row following.

## Updates

The newest release is checked in two places, both through `src/platform/update_check.*` (WinHTTP GET of
GitHub's `releases/latest`, a pure parser with tests in `tests/test_update_check.cpp`):
- WindTray, 8 s after it starts, on a thread. When the release is newer it starts `WindConfig.exe --update`
  (at most once a day per version, `update.last` next to the ini). WindConfig injects `openUpdate` once, or,
  when Settings is already open, the running window gets `WM_APP_SHOW_UPDATE` and posts `showUpdate`.
- Check for updates on the About page posts `checkUpdate`; a worker answers `updateInfo` with status
  `available` (version, sizeMb, notes), `none`, `error` or `test`.

The page (`ui-shared/src/update/`, shared with Wind for Mac, which hands it its bridge with `useBridge`) shows a teal pill at the bottom of the sidebar and the What's new panel.

Installing an update (#655, 0.35.0). `updateInfo` carries `canInstall` when the release's own installer
(`Wind-Setup-x64-<tag without v>.exe`) has a size, a SHA-256 `digest` and exactly the expected download link
(`wind::CanInstall`, tested). Then:
- Download posts `downloadUpdate`. A worker fetches the release answer again (a push to main refreshes the
  installer under the same version, so a digest is never cached), downloads to `<ini folder>\update\` through
  a `.part` file, and answers `updateProgress {got,total}` about ten times a second, then `updateReady` or
  `updateFailed {reason}` (`net`, `mismatch`, `disk`, `cancelled`, `none`, `manual`). `cancelDownload` stops it.
  Size and SHA-256 must match before the file gets its name (`src/platform/update_install.*`).
- Restart to update posts `installUpdate`. A worker opens the file read-only with read-only sharing, hashes it
  from that handle, writes `update.pending` (the version) and session.keep, and runs it elevated with
  `/UPDATE` (`ShellExecuteEx runas`). It answers `updateInstall {result}`: `started`, `refused` (the admin
  prompt said No; pending and session.keep are removed again), `mismatch` or `failed`.
- Setup in update mode shows only its copy screen, keeps the autostart choice, and starts Wind at the end
  (or, when it stops, the Wind that is there). The next WindTray reads and removes `update.pending`
  (`wind::PendingOutcome`). The same version as its own: nothing is shown, Wind just runs the new
  version (owner, 2026-12-21). Another version: it starts `WindConfig --update-failed <version>`, and
  `openUpdate` in the session is `failed:<version>` (the panel says it did not install, with Try again).
- Without `canInstall`, Download sends `openRelease`, and the host opens the release page built from the
  version number only.

Wind for Mac speaks the same protocol (`mac/Sources/Wind/Updater.swift`, `mac/docs/architecture.md`, In-app
update and signing): its `downloadUpdate` also checks the signature and swaps the app bundle before `updateReady`,
and its `installUpdate` only quits and relaunches; `updatePending` in its defaults plays the part of
`update.pending`. The words that differ (the ready, restarting and failure lines) are `UpdatePanel.svelte` props
whose defaults are the Windows text.

`updateTest=1` (a UI-only key, never written by Wind or Setup) answers `test`: a pretend update whose
download plays in the page; Restart to update only restarts Wind. A dev build (`WIND_DEV=1 build.bat ...`)
reads `update.feed.json` next to the ini in place of GitHub and may install alpha releases, for testing an
update end to end.

## Tray menu page

`ui-shared/src/tray/ItemListsPage.svelte` with `DragList.svelte` (shared with the Mac's Menu bar page); the
parse and write rules are `ui-shared/src/tray/listModel.js`, and `ui/src/tray/trayModel.js` gives it the
Windows items and `tray*` keys, mirroring `src/tray/tray_items.*`. A
toggle turns the Performance header on; two cards, Sliders (up to 4) and Toggles, list the eligible
items with a drag handle, icon, name, description and a check button. Rows reorder inside their
card by pointer drag, or with the keyboard: Space to pick up and drop, arrows to move. An item added to a list later (Saturation, `colorSatPct`) carries the item
it sits after (`after` in `trayModel.js`, `JoinAfter` in `tray_items.cpp`), so a saved order from
before it existed shows it next to that item, off, instead of at the bottom. Spec:
[../specs/2026-10-01-tray-flyout-design.md](../specs/2026-10-01-tray-flyout-design.md).

## Pin to taskbar

The Preferences row `trayPinned` (General card, default off) keeps WindTray's icon on the taskbar
next to the clock instead of in the hidden-icons overflow. The page only writes the ini key; it is
UI-only (`StripUiOnlyKeys`), so it never reloads the core. WindTray applies it (`src/tray_app/main.cpp`, `tray_pin.*`):

- At startup right after `AddIcon` and after an Explorer restart (`TaskbarCreated`), but only when
  on: off (the default) leaves the icon to Windows, so a pin made in the taskbar settings survives.
  Whenever the ini changes, both ways: switching the row off unpins. The tray watches the ini folder with `FindFirstChangeNotificationW` as a second wait
  handle of its message loop; a 300 ms debounce timer then re-reads `trayPinned` and applies only
  when the value changed.
- Windows keeps one registry key per icon: `HKCU\Control Panel\NotifyIconSettings\<id>` with
  `ExecutablePath` (plain, or `{known-folder GUID}\rest` such as `{6D809377-...}` =
  FOLDERID_ProgramFilesX64), `UID` (the `NOTIFYICONDATA` uID, Wind uses 1), `InitialTooltip` and
  `IsPromoted` (DWORD, 1 = taskbar, 0 or absent = overflow). WindTray touches only the entry whose
  expanded `ExecutablePath` equals its own module path (case-insensitive) and whose `UID` is 1;
  entries of other builds stay as they are. The matching is pure and tested
  (`tray_pin_logic.cpp`, `tests/test_tray_pin.cpp`).
- Explorer creates the entry only after the icon is first added, so on a first run the write retries
  once a second for up to 12 s. Explorer applies a changed `IsPromoted` within about a second.
- Wind re-applies the value at each tray start, so it overrides an unpin made in Windows Settings while
  the row is on.

Source: tested on this machine (Windows 11 26200), 2026-10-10: toggled `IsPromoted` 0 and 1 and
checked the icon position through UI Automation. The key is undocumented by Microsoft.

## Themes

- **Always dark.** There is no light mode or Mode row; `uiTheme` is an ignored legacy key, still
  UI-only so old inis load.
- **`uiPalette`** (UI-only): `grey`, `ember`, `ocean`, `hicon` (High contrast, always
  last). Unknown ids read as `grey`. `Settings.svelte` sets `data-palette` on the root, and
  `ui-shared/src/design/themes.css` holds one token block per theme over `tokens.css`.
- `themes.css` and `design/themes.js` are generated by `ui-shared/tools/gen-themes.cjs`, and the tray's
  `src/tray_app/flyout_palettes.h` by `ui/tools/gen-flyout-palettes.cjs`. Edit the generators, not
  the output.
- Components use tokens (`--sel`, `--onfill`, `--focus`, `--danger*`, `--scrim`, the radii), never
  fixed colours.
- WindConfig's pre-paint window colour follows `uiPalette` (`ThemeBackground` in
  `src/config_ui/main.cpp`), read from the generated flyout palettes (`src/tray_app/flyout_palettes.h`).
  `tests/test_flyout_palettes.cpp` checks each palette's menu colour against that theme's `--bg` in
  `ui-shared/src/design/themes.css`, so rerun both generators when a theme is added.

## Onboarding

`App.svelte` routes on `?mode=onboard`. `Onboarding.svelte` has three steps: the intro animation,
zoom-key capture (the same `KeybindCapture`, writing live) and done.

- On mount it clears the zoom keys in the ini, because an earlier abandoned onboarding may have
  written real ones.
- Finishing or skipping writes `onboarded=1` and switches to Settings in place. Closing the window
  sends `quitWind`: a user who abandons setup has not opted into a magnifier in the tray.

## Accessibility

Labels and descriptions are sibling elements of their controls, so naming is wired once in
`SettingRow.svelte`: controls get `aria-labelledby` pointing at the row label, and controls whose
text is their value (select, keycap) list both label and value.

- One polite `aria-live` region announces changes that do not move focus (engine restarts,
  a program's own value set or reset, a program removed).
- Settings opens with focus on `main` (named after the page heading, "Search results" while
  searching). Sidebar navigation moves focus there too.
- The title bar is a plain `div`, not a `banner` landmark, and is rendered AFTER the page in the DOM
  (`grid-row: 1` draws it on top), so its window buttons come last in Tab and reading order; the
  brand text, which repeats the window title, is `aria-hidden`. NVDA otherwise read the page as a
  second window over Settings (#514).
- Every modal uses `lib/dialog.js` (focus trap, Escape, focus restore). While one is open, the
  siblings of every ancestor of the top dialog are `inert` (layers that appear meanwhile too; the
  live region is kept), so only the dialog is in the accessibility tree.
- `ui/tests/a11y.spec.js` asserts against the accessibility tree, including "no unnamed controls".

## Testing

`ui/tests/` holds the Playwright specs (`*.spec.js`) that run the real app in Chromium with a fake
`window.chrome.webview` installed by `addInitScript`. There is no shared mock: each spec installs
its own, so a new bridge message is added to the specs that need it. The mocks answer `getConfig`
from `window.__live` (a test adds keys through `__cfgExtra` or `__liveExtra`,
and the running engine through `__running`), record every message in `window.__msgs` and push host
messages through `window.__hostSend`.
`__windInit` stands in for the first-paint config the host
injects. The smooth scaling notice is covered by `scaling-notice.spec.js`. Two node tests run with
`npm run test:rules`: the JS bind rules, and `config-defaults.nodetest.mjs`, which checks every schema
default and slider range against the core (see [11](11-build-test-release.md)). Run `npx playwright test` in `ui/`
(Playwright starts the Vite server). CI (`.github/workflows/build.yml`) runs the doctest suite,
`test:rules` and the Playwright suite on every PR. The host's own pure logic is compiled into the doctest build instead.

Specs: [../specs/2026-05-27-config-ui-polish-onboarding-design.md](../specs/2026-05-27-config-ui-polish-onboarding-design.md),
[../specs/2026-08-12-profiles-design.md](../specs/2026-08-12-profiles-design.md),
[../specs/2026-10-01-settings-redesign-design.md](../specs/2026-10-01-settings-redesign-design.md).
