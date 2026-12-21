# What's new in Wind for Mac

One section per version, newest first, in plain words. The release page shows the section of its
version.

## 0.11.0

- New: Wind updates itself. Install in the update panel downloads the new version, checks that it is signed by its developer, swaps it in and restarts. Copies that are not Developer ID signed keep Download.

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
