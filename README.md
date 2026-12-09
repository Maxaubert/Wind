<div align="center">
  <img src="assets/wind-badge.svg" alt="Wind logo" width="128">

  # Wind

  Fullscreen magnifier for Windows and macOS.

  [![Windows release](https://img.shields.io/github/v/release/Maxaubert/Wind?style=flat-square&color=5b5bd6&label=windows)](https://github.com/Maxaubert/Wind/releases/latest)
  [![Mac release](https://img.shields.io/github/v/release/Maxaubert/Wind?filter=mac-v*&style=flat-square&color=5b5bd6&label=mac)](https://github.com/Maxaubert/Wind/releases?q=mac-v&expanded=true)
  [![Windows 10 | 11](https://img.shields.io/badge/Windows-10%20%7C%2011-5b5bd6?style=flat-square)](#install-on-windows)
  [![macOS 14+](https://img.shields.io/badge/macOS-14%2B-5b5bd6?style=flat-square&logo=apple&logoColor=white)](#install-on-a-mac)
  [![Licence: proprietary](https://img.shields.io/badge/licence-proprietary-5b5bd6?style=flat-square)](LICENSE)

  [Download for Windows](https://github.com/Maxaubert/Wind/releases/latest/download/Wind-Setup-x64.exe) · [Download for Mac](https://github.com/Maxaubert/Wind/releases?q=mac-v&expanded=true) · [Releases](https://github.com/Maxaubert/Wind/releases) · [Developer docs](docs/architecture/README.md)
</div>

https://github.com/user-attachments/assets/59939cd8-8bf3-4fbf-b978-8e89a4ebde1f

Wind replaces the built-in Magnifier with smooth, continuous zoom. It keeps tracking the mouse when
a game hides, clips or center-locks the cursor, and clicks pass through to the app under it.
It runs on Windows and on macOS; the Mac version has its own guide in [Wind for Mac](mac/README.md).

## Features

- Smooth sub-pixel zoom and pan.
- Clicks, hover and dragging keep working while zoomed.
- Tracks the mouse in games through raw input, without injecting into the game.
- Zooms inside the compositor (Transform), so it stays smooth over heavy games; Render is there as an alternative.
- The real cursor shapes, sharp at every zoom level.
- HDR aware: the zoomed view matches the desktop's brightness.
- Follows the text caret as you type, and optionally the keyboard focus.
- Inspect mode: freeze the pointer to keep a tooltip open and look around with a crosshair.
- Named profiles for different setups.
- Warmth and brightness filter for the whole screen.

## Install on Windows

[Download the installer](https://github.com/Maxaubert/Wind/releases/latest/download/Wind-Setup-x64.exe)
and run it. It always points at the latest release.

- Needs 64-bit Windows 10 or 11 and administrator rights.
- Installs to `C:\Program Files\Wind`. Windows grants the UIAccess permission Wind uses only to apps
  in that kind of protected location.
- Adds the WebView2 runtime if Settings needs it.
- Settings, profiles and logs stay in `%LOCALAPPDATA%\Wind`, also after an uninstall unless you
  choose otherwise.
- Works with screen readers: setup switches to plain, standard pages when a screen reader (NVDA,
  JAWS or Narrator) or high contrast is on. To ask for them yourself, run `Wind-Setup-x64.exe /ACCESSIBLE`.

The installer is not signed, so SmartScreen warns on first run: choose **More info**, then **Run
anyway**. Some browsers and work computers block the download. Setup signs Wind locally for your PC,
because Windows gives Wind the UIAccess permission it needs only when it is signed. If that step
fails, setup says so, and Wind will not start until you run the installer again.

## Install on a Mac

Wind for Mac needs macOS 14 or later. Get the `Wind-mac-<version>.zip` from the newest
[Mac release](https://github.com/Maxaubert/Wind/releases?q=mac-v&expanded=true) (tags `mac-v*`),
or build it from source with `scripts/build.sh install` in `mac/`. On first launch, macOS asks for
the **Accessibility** permission. Setup, keys and settings for the Mac are in
[Wind for Mac](mac/README.md).

## Usage

The sections below describe Wind for Windows.

The first launch walks you through choosing zoom keys: mouse side buttons, keyboard keys, or both.

- **Hold** the zoom-in key to zoom in, the zoom-out key to zoom out. Release to stay at that level.
- **Wheel zoom:** bind a modifier plus the scroll wheel (for example Ctrl+wheel).
- **Keyboard panning:** optional arrow-key binds move the view while zoomed.
- **Quick zoom:** Ctrl plus a zoom key toggles between 1x and your last level.
- **Inspect mode:** an optional key freezes the pointer and lets you look around with a crosshair.
- **Anchor to centre:** an optional key keeps the zoomed view on the middle of the screen, like a
  scope in a shooter. Press it again to follow the pointer.
- **One key, several toggles:** Hide pointer, Inspect mode and Anchor to centre can share a key, so
  one press switches them all. Settings refuses any other key that is already in use.
- **Win+Esc** quits Wind from anywhere (Ctrl+Alt+Q if another program holds Win+Esc).

Bound keys are not passed on to the app you are using. Wind refuses binds that would break normal
typing or Windows shortcuts and tells you why.

## Settings

Open them from the tray icon > Settings. Changes apply immediately; Save keeps them in the current
profile. Preferences > Show advanced settings shows the rest. Every setting is also a key in
`%LOCALAPPDATA%\Wind\magnifier.ini`; see the
[key reference](docs/architecture/08-config-profiles.md#key-reference).

## Limits

- Magnifies the monitor the cursor is on at each zoom-in (`multiMonitor=0` keeps the primary).
- Games must run borderless or windowed. Switch exclusive-fullscreen games to borderless.
- The Start menu, taskbar and tray flyouts are not magnified by default.
- Protected video (Netflix and similar) shows normally with the Transform engine (the default).
  The Render engine shows it black.

## Development

`build.bat` builds Wind, `build.bat test` runs the unit tests, and `build.bat config` builds the
Settings app. Everything they build lands in `build\` (`build\Wind.exe` and friends, objects in
`build\obj\`), never the repo root; a dev build keeps its `magnifier.ini` and logs there too.
A plain `build.bat` build has no UIAccess, so Wind refuses to start; run it with
`WIND_ALLOW_NO_UIACCESS=1` set, or deploy the signed build with `tools\uiaccess_setup.ps1`. In `ui/`,
`npm run test:rules` runs the JS bind-rule and config-defaults tests and `npx playwright test` the Settings UI tests.
The developer docs are in [docs/architecture](docs/architecture/README.md).
Wind for Mac (Swift) builds and tests on its own from `mac/`; see [mac/README.md](mac/README.md).

## Licence

Wind is proprietary: the source code may not be used, copied, modified or redistributed without
written permission, and the official binaries are free to install and use. Releases up to v0.6.1
were MIT-licensed and stay so. See [LICENSE](LICENSE) and
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md). Commercial licensing: aubert@post.com
