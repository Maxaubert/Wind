# 06. The input pipeline

Wind never has keyboard focus, yet it must see every bind press and every mouse movement
system-wide without breaking input for other programs. This chapter covers the input channels, the
hook thread, the swallowing rules, the bind safety rules and the recovery from silently evicted
hooks. The code is `src/input/input_router.*`, the `WM_INPUT` handling in `src/core/main.cpp`
(`HandleRawKeyboard`, `HandleRawMouse`),
`src/input/keybind_rules.h`, `src/input/swallow_ledger.h` and `src/cursor/gain_learner.h`.

## Channels

| Channel | Used for | Why this channel |
|---|---|---|
| `WH_MOUSE_LL` (`MouseProc`) | Mouse button and click binds, wheel binds, Inspect click interception | The only user-mode way to swallow a mouse event |
| `WH_KEYBOARD_LL` (`KbProc`) | Keyboard binds: down-state and swallowing | Same for keys; also the authority for bound-key state, since a swallowed key never reaches `GetAsyncKeyState`. Installed only while a keyboard bind exists |
| Raw Input (`RIDEV_INPUTSINK`, `WM_INPUT` in `WndProc`) | HID mouse deltas for locked and Inspect panning; UP-event safety nets | HID level: unaffected by `ClipCursor`, `SetCursorPos` and `ShowCursor`, and not subject to the hook timeout |
| `RegisterHotKey` | Hide pointer, Anchor to centre, hotkey-mode quick zoom, Win+Esc quit (Ctrl+Alt+Q when Win+Esc is taken) | The OS suppresses a registered hotkey from other apps; these are toggles, not held keys |

**The view must keep moving when a game locks the cursor.** A mouselook game clips or recentres
the pointer every frame, so `GetCursorPos` deltas read zero. HID mickeys keep arriving, so
`LockDetector` uses the raw stream both to detect the lock and to pan through it. See
[07](07-cursor.md).

## The hook thread

Both LL hooks are installed by `HookThreadProc`, a thread that only pumps messages. The mouse hook is
always there; the keyboard hook only while it has a job (see [When the keyboard hook is
off](#when-the-keyboard-hook-is-off)).

- **Windows services an LL hook on the thread that installed it**, holding each input event until
  that thread responds. On the main thread the hook waited behind the present, delaying all system
  mouse input by a frame.
- **A callback that misses `LowLevelHooksTimeout` gets the hook evicted**, so the thread runs at
  `THREAD_PRIORITY_TIME_CRITICAL`. That is safe because it does no other work.
- Callbacks touch only atomics on `InputState`/`InputRouter`: no I/O, no allocation. Hooks and
  `WM_INPUT` write; the tick drains (`drainRaw`, `keyPressed`, the held flags). Inspect pans from raw mickeys
  times the learned gain; the old per-packet ballistic cooking is gone.

One mouse movement reaches both paths: the hook (latency-critical, stateless) and `WM_INPUT`
(accumulators for the tick). In a free desktop session neither pans the view; the tick's
`GetCursorPos` oracle does. The raw stream matters when the oracle is unusable (game lock, Inspect).

## Swallowing

Bound inputs are eaten so they never also fire in the focused app.

- **Balanced down/up.** A DOWN of a bound input is swallowed and recorded (`g_swallowedDown`,
  `g_kbSwallowedDown`); an UP is swallowed only if its DOWN was and the OS does not currently hold
  the input down (`GetAsyncKeyState`, the pre-event state inside an LL hook, #631). Swallowing an UP
  whose DOWN the system saw leaves the input held system-wide (issue #113, #631): for example, when
  Windows times out `MouseProc` on `WM_XBUTTONDOWN` during a hitch, the OS marks the button held
  even though the late callback still marks `g_swallowedDown`; checking `GetAsyncKeyState` on UP
  lets the release pass through and clear the stuck OS state instead of trapping it across future
  swallowed pairs. An input the system already holds down is also never swallowed on DOWN (#494,
  #631). Any DOWN that is not swallowed, key, click or side button, clears a stale record so its UP
  passes.
- **No stranded keys.** Key records are cleared on a key remap (`setKeys`; `setPanKeys` keeps the
  swallow records). Button records are NOT cleared by a remap (`setButtonBinds`, #301): an UP whose
  DOWN was swallowed must still be swallowed, or the app sees a lone XBUTTONUP (browser Back).
  Each record clears on its own UP. Teardown drops the button records without a synthetic UP (a
  lone UP has effects of its own); `ReleaseSwallowedKeys` does synthesize a KEYUP for a swallowed
  key, because a lone key-up is harmless.
- **Decide once per press.** A key bind is swallowed only when a bind on that key has all its
  modifiers held (`keyBindMatches`). A VK-only test once ate a plain F1 system-wide for a Ctrl+F1
  bind.
- **Mask key with Alt or Win.** Swallowing a key while Alt or Win is held injects one mask key (VK
  0xE8); otherwise Windows sees the modifier tapped alone and opens Start or the app's menu bar.
  Once per hold: the keyboard hook clears the flag when Alt or Win goes up, and so does Raw Input
  (`rawKeyUp`), which is the only one to see it with no keyboard bind. While a bound keyboard hook is
  suspended or evicted, every swallowed event is masked.
- **Wind's own injections** carry `kWindInjectTag` in `dwExtraInfo`. Only the mouse hook skips
  them (Inspect's injected click also carries `LLMHF_INJECTED`). The keyboard hook does not check
  the tag, so the mask keystroke counts as a key event there. Other injectors (AutoHotkey) count
  as real input.
- Hide pointer, Anchor to centre and hotkey-mode quick zoom are suppressed by `RegisterHotKey`,
  not the hook, so `appShareKeys` does not free them. A combo another app (or another Wind key)
  already owns fails to register; Wind logs a Warn instead of leaving a silently dead key.

## Keys that share a combo (#632, #628)

`src/input/shared_toggles.h`, mirrored in `ui/src/lib/keybindRules.js` (`keyPairVerdict`); both are
tested against `tests/fixtures/key_share_cases.txt`.

- **The three toggles may share an exact combo** (Hide pointer, Inspect, Anchor to centre): one press
  toggles all of them. `PickToggleCarriers` picks what fires each one, recomputed by `UpdateToggleKeys`
  at start and on every reload:
  - A toggle on Inspect's combo gets no `RegisterHotKey` (the hook swallows that key, and with
    swallowing off it would fire twice). Inspect's key edge copies Inspect's new state to it.
  - Anchor on Hide's combo (without Inspect) rides Hide's one registration; `WM_HOTKEY` copies Hide's
    new state to it (a second `RegisterHotKey` on one combo fails).
  - A toggle riding Inspect's key follows the hook's rules, so in an `appShareKeys` program that key also
    reaches the app (its own `RegisterHotKey` would have suppressed it).
  - Riders copy the leader's state rather than flipping on their own, so they stay in step even after
    one is cleared alone (device-lost clears Inspect and the anchor, not Hide).
- **Every other overlap is a clash**, refused when the key is recorded in Settings
  (`findKeyClash`): the same combo on two rows that are not both toggles, a hook key whose modifiers
  are a subset of another row's on the same key (a hook bind on F9 also eats Ctrl+F9), and Win+Esc.
  Switched-off rows and quick zoom outside hotkey mode count as unbound. A clash already in an ini is
  left alone (not in `droppedBinds`), so no saved setup is stripped.
- A toggle no key can reach any more after a reload (switch off, key cleared, another program's rule, a
  failed registration) is switched off (`ToggleHasTrigger`).

## Bind rules

**One rule set for every bind:** `src/input/keybind_rules.h` (`CheckKeyBind`, `CheckWheelBind`,
`CheckClickBind`), mirrored in `ui/src/lib/keybindRules.js`. Both are tested against
`tests/fixtures/keybind_cases.txt`, so change both or the tests fail.

- `ParseConfig` reads an unsafe bind as unbound, the UI refuses it with the reason, and the hook
  never swallows an `IsForbiddenBindVk` key (left/right click, Backspace, the Windows keys).
- Refused: typing keys alone; Shift or AltGr plus a typing key (AltGr sends Ctrl+Alt, so
  Ctrl+Alt + a typing key is refused); combos Windows reserves (Alt+F4, Win+L and similar).
- Button codes: 1/2 side buttons, 3/4/5 left/right/middle click. Clicks need modifiers, never Ctrl
  or Shift alone.
- The most specific matching slot wins.
- `panKeysOn`, `hideCursorOn`, `cursorLockOn` and `fixedViewOn` (default 1) make `ParseConfig` read
  that bind as unbound when 0, while the ini keeps the binding.

## Wheel and pan binds

**Wheel zoom.** Button codes 6 and 7 are wheel up and down in the zoom slots: one zoom step per
notch, swallowed only while the slot's modifiers are held, so plain scrolling is untouched. The
wheel may use Ctrl alone, because the notch is swallowed. A notch zooms as far as holding the bind
for 0.1 s. The old `zoomWheelMods` key is migrated into free slots once at start
(`MigrateIniFiles`) and stays honoured only when a direction has no free slot.

**Keyboard panning** (`panLeftVk` .. `panDownVk` + mods, unbound by default). Pan slots match only
while the tick arms them (`setPanArmed`: zoomed, not Inspect, no mouselook lock), so at 1x the keys
reach apps. The swallow is decided once per press, and the tick pans only on presses the hook
swallowed (`keySwallowed`), as the `ViewOwner::Keys` detached view (`src/input/keyboard_pan.h`).

## Raw Input as the safety net

Both hooks have a Raw Input backstop for lost UP events, in the `WM_INPUT` handler
(`HandleRawKeyboard` and `HandleRawMouse` in `src/core/main.cpp`):

- **Keyboard:** `RI_KEY_BREAK` calls `rawKeyUp`. Raw Input still delivers the UP an evicted hook
  missed, which would otherwise leave a zoom bind held forever.
- **Mouse:** button UPs call `rawButtonUp`. UP only, so the net can clear held state (and drop any
  stale `g_swallowedDown` record, matching `rawKeyUp`) but never set it.
- **Reordering guard.** `WM_INPUT` drains up to a tick late, so a raw UP can arrive after the hook
  recorded the next press. The net skips the clear when the hook recorded a DOWN for that input
  AFTER the UP, comparing event times (`GetMessageTime()` of the `WM_INPUT` against the hook
  struct's `.time`, `src/input/event_order.h`), not the wall clock, so a main-thread stall of any length
  cannot make a stale UP cancel a live hold.
- DOWN edges stay hook-authoritative while the hook is active; `WM_INPUT` writes down-state only in
  the no-hook fallback.

## Eviction and the watchdog

Windows evicts an LL hook whose callback misses `LowLevelHooksTimeout` without any error; the
handle stays valid and the callback never fires again. A game's launch load spike can trigger it:
keyboard binds die while mouse binds survive (issue #156).

**The tell costs nothing:** a live hook swallows every bound key, so `GetAsyncKeyState` seeing a
bound key held while `keyPressed()` says up means the hook is gone. After a 250 ms dwell
(`kKbHookDeadMs`), `requestKbHookReinstall` drops the authority claim (the next tick polls),
releases swallowed-key records and posts `kMsgSetKbHook` to the hook thread, which must install
the hook itself.

## When the keyboard hook is off

An LL keyboard hook taxes system input just by existing: the raw input thread waits on the hooking
thread for every keystroke, so a held auto-repeating key puts a stall into the mouse stream of the
foreground game. So it is installed only when `kbHookInstallWanted()` says so:

- **A keyboard bind exists** (`anyKeyBind`, rule in `src/input/kb_hook_policy.h`): zoom, recenter,
  Inspect or pan. A setup with only button, click or wheel binds never installs it (#660). That is
  not a failed hook: nothing polls, the loop still sleeps, the watchdog stays quiet, and Raw Input
  feeds tracking's key clock and the mask-key flag.
- **`appShareKeys` is off** (Share zoom keys on a program's Actions page, off by default). While that
  program is in front the hook is removed and keyboard binds keep working through polling (every 16 ms
  at 1x, see [02](02-tick-loop.md#idle-the-loop-sleeps-at-1x)). Click and wheel binds
  pass through to the program too; that gate is `keyboardHookWanted()`, which does not look at the
  binds.

`setKeyboardHookWanted` runs every tick after the config reload and posts `kMsgSetKbHook` only when the
answer changes, so a new key's modifiers are always stored before the hook goes in. Until the hook is
in, a new bind is polled. The log says `keyboard hook on` or `keyboard hook off (reason)`.

## Bound keys still reach games

**LL hooks cannot block Raw Input**, and most games read Raw Input, so a bound key or button still
reaches a raw-input game whatever the hook returns. There is no user-mode API to suppress raw input
to another process. The only fix is a kernel filter driver, which Wind does not use (no-driver
design, anti-cheat ban risk). Swallowing works in desktop apps and browsers. Guidance for users:
bind keys the game does not use. Game-Inspect sidesteps this for Inspect mode only, see
[07](07-cursor.md).

## Inspect: click routing and ballistics

While Inspect is on, the real cursor is frozen by a 1 px `ClipCursor`.

**Click-to-look-point.** `MouseProc` swallows real left/right presses while `inspectActive` is set,
records the DOWN per button (`g_commitDown`) and counts presses (`commitLeft`/`commitRight`), so a
fast double-click is not lost. The tick fires an absolute click at the look point per press. The
injected click carries `LLMHF_INJECTED` (the hook skips it) and its absolute move is ignored by the
raw accumulator, so the look point does not move. In game-inspect the presses are discarded.

**Ballistics.** The frozen cursor makes the normal pan oracle read zero, so the look point pans from
raw mickeys scaled by the measured desktop gain (`GainLearner::gainFor`, the same replay the locked
path uses; the old modelled `mouse_ballistics` code is gone). The tick keeps a sub-pixel carry.
