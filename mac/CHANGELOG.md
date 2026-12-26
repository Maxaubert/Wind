# What's new in Wind for Mac

One section per version, newest first, in plain words. The release page shows the section of its
version.

## 0.11.3

- Fixed: while zoomed with Render or Backdrop, panning over an app that keeps setting its pointer (Chrome, Electron
  apps such as VS Code or Slack) made Wind's memory grow by several GB and its CPU climb with it until you zoomed out.
  Wind now stays at about 17 MB.
- Faster: Wind uses much less CPU almost everywhere (measured against 0.11.2 on the same Mac):
  - at 1x with the mouse moving, about 10 times less;
  - Render and Backdrop panning with a fast mouse, about half; over Chrome, about 5 times less;
  - Render and Backdrop zoomed and still, about a third less, and Wind wakes about 10 times less often, so it can
    run on the efficiency cores;
  - Transform panning, about a quarter less.
- Wind writes its log in small batches instead of line by line.

## 0.11.2

- New: Wind keeps a health log (`~/Library/Logs/Wind/health.log`) across restarts, so problems that are hard to make
  happen on purpose can be found later: the real pointer showing next to Wind's own for a fifth of a second or more,
  crashes, Render or Backdrop giving up, the lock screen, and long freezes. `scripts/health_audit.py` reads it and
  lists what happened. The log stays on this Mac and is never sent anywhere.

## 0.11.1

- Fixed: on macOS 27.2.1 the real, small pointer could stay on screen next to Wind's own cursor (Transform with Wind's
  cursor) after macOS showed it, for example at an app switch or over the Dock. Wind's check for that no longer worked
  on this macOS version; it works again, and Wind now says in its log if it ever stops working.
- Fixed: on macOS 27, Render handed the zoom to macOS at every zoom-in and Wind's own cursor gave way to the real one,
  because of an invisible system window over the whole screen. Wind ignores that window now.
- Fixed: Wind could quit when a text field reported a caret past the end of its text.
- Fixed: with the Render engine, the zoomed view could stay blank after a display was added, removed or rearranged.
  Wind now tries again and switches engines if no picture arrives. Backdrop stays visible meanwhile.
- Fixed: after a capture stopped and restarted a few times over a long session, Wind gave up on Render too soon.
- Fixed: if the settings page crashed while you were setting a key, Wind's keys could stay off until a restart.
- Fixed: in the menu bar list, a press released outside the list could leave a row stuck mid-drag.
- When macOS briefly cannot report which pointer is showing, Wind now hides the real pointer again right away
  instead of waiting, so it cannot appear next to Wind's own.
- Faster: settings load about 20 times faster, zooming on Render and Backdrop skips a wait on every frame, and Wind
  checks a missing Input Monitoring permission less often.

## 0.11.0

- New: Wind updates itself. Download in the update panel fetches the new version with a progress bar, checks that it is
  the file GitHub published and that it is signed by Wind's developer, and puts it in place. Restart to update then
  quits Wind and opens the new version, with your permissions kept. Nothing restarts until you choose to.
- If the new version does not start, Wind puts the old one back and tells you the update did not install, with Try again.
- Copies that are not signed with a Developer ID (and copies that macOS runs from a temporary place) still get the
  release page from Download.

## 0.10.0

- New: Anchor to centre. Its key keeps the zoomed view on the middle of the screen while the pointer moves freely,
  like a scope in a game. Inspect, Hide pointer and Anchor to centre may share one key: one press toggles all of them.
- New: the extra keys in Settings (pan keys, Hide pointer, Inspect mode, Anchor to centre) have an on/off switch.
  Off frees the key and keeps the binding.
- New: Settings refuses a key that another action already uses, and says which one.
- New: Wind tells you when a new version is out. It checks when it starts and shows what is new; Download opens
  the release page. Check for updates is on the About page.
- New: with the Render engine, screenshots and screen recordings by other apps show the normal screen, not the
  zoomed image, as with the other engines. Apps that use the computer from screenshots now click in the right place.
- Fixed: a mouse button could stay held down in an app when its press reached the app but Wind took its release.

## 0.9.3

- A zoom key no longer gets stuck when a password field opens (for example Bitwarden's unlock window).
  macOS hides keys from Wind while a password field has focus, so Wind now ends a held key zoom at once.
- Mouse button binds keep zooming inside password fields. To zoom there, bind a mouse button, not a key.

## 0.9.2

- The menu bar panel's list now shows every engine.
