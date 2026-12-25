# What's new in Wind for Windows

One section per version, newest first, in plain words. The release page shows the section of its
version. See `docs/architecture/11-build-test-release.md`.

## 0.35.7

- With the Wind cursor (Mouse tracking = Wind), the pointer no longer flickers behind the centre while you pan zoomed in.

## 0.35.6

- Zoomed in with the mouse and keyboard at rest, Wind uses about half as much processor time.

## 0.35.5

- The pan speed Wind learns from your mouse, used in games that hold the mouse and in Inspect, can no longer be spoiled by programs that move the mouse for you.
- A quicker hand movement never pans slower than a slow one. Wind learns your mouse speed again once after this update, from normal use while zoomed in.

## 0.35.4

- Following the text cursor while zoomed in uses less CPU, most of all while you move the mouse and are not typing.

## 0.35.3

- With the Wind cursor (Mouse tracking = Wind), the pointer no longer blinks when you zoom in or out.
- Pushing the mouse against the edge of the screen, or against the taskbar when something keeps the pointer off it, no longer makes the Wind cursor jump away from the real pointer.
- When a video or game hides its pointer while you are zoomed in, Wind no longer reloads the whole Windows cursor set each time.

## 0.35.2

- Wind uses far less processor time, also when you are not zoomed in.
- Panning with the Wind cursor (Mouse tracking = Wind) costs about half as much processor time.
- Following the text cursor is lighter: Wind checks other programs less often when you are not typing.
- If you have no keyboard shortcuts in Wind, it no longer holds up each key press on its way to other programs, which could make games stutter.
- Settings and the zoom keys you share with a game use less processor time in the background.

## 0.35.1

- The update panel's shared code now also serves Wind for Mac's in-app update. Nothing changes on screen.

## 0.35.0

- New: Wind updates itself. Download fetches the new version in Settings and checks it, then Restart to update installs it and starts Wind again. Windows asks for permission once.

## 0.34.1

- Fixed: the update panel now shares its code with Wind for Mac. Nothing changes on screen.

## 0.34.0

- New: Actions. Give a program its own settings, used while it is in front or while it runs. It replaces profiles.
- New: an info icon on each program shows the settings it changes, and Remove is a hold-to-confirm button on the program's page.
- New: Wind tells you when a new version is out. It checks when it starts and shows what is new; Download opens the release page. Check for updates is on the About page.
- Fixed: the Wind cursor stays on top of other accessibility overlays, the emoji panel and the clipboard history.
- Fixed: in Settings, Browse in Add a program now adds the program you pick, also for apps from the Microsoft Store.

## 0.33.1

- Fixed: a mouse button or key used for zoom could stay stuck down in Windows after the PC froze for a moment.
- Setup now opens its plain, accessible pages when Windows reports a running screen reader.
