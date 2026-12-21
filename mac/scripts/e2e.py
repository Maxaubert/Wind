#!/usr/bin/env python3
# Copyright (c) 2026 Max Aubert. All rights reserved.
# Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
"""End-to-end checks against the running, installed Wind (it must have the Accessibility grant).
Drives it through the command channel: synthetic input goes through Wind's real event tap.
The screen visibly zooms while this runs. Exit 0 = every check passed."""
import json, os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import subprocess
from windtest import screen_size, D, ROOT, ctl, check, finish, kill_all_wind, relaunch_with_channel, set_config

relaunch_with_channel()

s = ctl("state")
check("started with tap and Accessibility", s["started"] and s["tap"] and s["axTrusted"])

# Warps are only reliable at 1x (under the zoom they are reinterpreted in screen space), so every
# warp here happens before zooming in.
ctl("warp 700 400")
s = ctl("hold zoomIn 600", wait=1.0)
check("hold zoomIn zooms", 2.0 < s["level"] < 8.0, f"level {s['level']:.2f}")
check("compositor follows", abs(s["sky"]["scale"] - s["level"]) < 0.01, f"sky {s['sky']['scale']:.2f}")
check("view centred on pointer", abs(s["center"][0] - 700) < 2 and abs(s["center"][1] - 400) < 2, f"center {s['center']}")
check("pointer stays put while zooming", abs(s["pointer"][0] - 700) < 1 and abs(s["pointer"][1] - 400) < 1, f"pointer {s['pointer']}")
lv = s["level"]

W, H = screen_size()
ctl("level 1"); time.sleep(0.2); ctl("warp 5 5"); s = ctl("level 3", wait=0.3)
# At 3x the view is a third of the screen, so its centre in the corner is a sixth of each side.
check("view clamps at the corner", abs(s["center"][0] - W / 6) < 1 and abs(s["center"][1] - H / 6) < 1, f"center {s['center']} want {W / 6:.1f},{H / 6:.1f}")
check("sky centre matches", abs(s["sky"]["center"][0] - W / 6) <= 1 and abs(s["sky"]["center"][1] - H / 6) <= 1, f"sky {s['sky']['center']}")
ctl("level 1"); time.sleep(0.2); ctl(f"warp {W / 2} {H / 2}"); s = ctl("level 3.42", wait=0.3)
lv = s["level"]

# Real tap path: a synthetic key bind.
ctl("post key ctrl+opt+equal down"); time.sleep(0.4); s = ctl("post key ctrl+opt+equal up", wait=0.5)
check("key bind through the tap zooms in", s["level"] > lv + 0.5, f"{lv:.2f} -> {s['level']:.2f}")

lv = s["level"]
ctl("post mouse 3 down"); time.sleep(0.3); s = ctl("post mouse 3 up", wait=0.5)
check("mouse3 bind zooms out", s["level"] < lv - 0.3, f"{lv:.2f} -> {s['level']:.2f}")

# One notch is one step whatever size macOS reports (it accelerates wheel deltas).
lv = s["level"]
s = ctl("post scroll 1 ctrl", wait=0.5); one = s["level"] / lv
s = ctl("post scroll 3 ctrl", wait=0.5); three = s["level"] / (lv * one)
check("ctrl+scroll zooms in", one > 1.05, f"x{one:.3f} per notch")
check("a big wheel delta is still one notch", abs(three - one) < 0.01, f"x{one:.3f} vs x{three:.3f}")

# Game lock: deltas pan the view while the pointer stays put. (Off by default until games are tested
# on the Mac; switched on here.)
saved_lock = set_config(lockTracking=True)
ctl("level 1"); time.sleep(0.2); ctl(f"warp {W / 2} {H / 2}"); ctl("level 4"); time.sleep(0.2)
ctl("lock on")
c0 = ctl("state", wait=0.2)["center"]
for _ in range(10): ctl("post move 20 0"); time.sleep(0.02)
s = ctl("state", wait=0.2)
# Locked panning reads raw HID counts only (scripts/e2e_mouse.py covers it with real input);
# synthetic tap deltas, like the echoes of Wind's own writes, must not pan the view.
check("locked: synthetic deltas do not pan", s["locked"] and abs(s["center"][0] - c0[0]) < 2, f"{c0[0]:.0f} -> {s['center'][0]:.0f}")
ctl("lock off")
set_config(**saved_lock)

# Quick zoom out and back in.
s = ctl("post key ctrl+opt+z down", wait=0.1); ctl("post key ctrl+opt+z up"); s = ctl("state", wait=0.6)
check("quick zoom out to 1x", s["level"] == 1 and s["sky"]["scale"] == 1, f"level {s['level']}")
ctl("post key ctrl+opt+z down"); ctl("post key ctrl+opt+z up"); s = ctl("state", wait=0.6)
check("quick zoom back in to the remembered level", abs(s["level"] - 4) < 0.05, f"level {s['level']:.2f}")

# Extra-key switches (Windows' panKeysOn and the like): off, the bind is not routed and reaches the app;
# on again, it works. The bind text stays in config.json.
def tap_key(b, hold=0.1):
    ctl(f"post key {b} down"); time.sleep(hold); ctl(f"post key {b} up")
saved_sw = set_config(inspectOn=False, panKeysOn=False); time.sleep(0.4)
tap_key("ctrl+opt+i"); s = ctl("state", wait=0.4)
check("Inspect switched off: its key does nothing", not s["inspect"], f"inspect {s['inspect']}")
c0 = s["center"]; tap_key("ctrl+opt+left", 0.5); s = ctl("state", wait=0.3)
check("pan keys switched off: no pan", abs(s["center"][0] - c0[0]) < 1, f"{c0[0]:.0f} -> {s['center'][0]:.0f}")
set_config(inspectOn=True, panKeysOn=True); time.sleep(0.4)
c0 = ctl("state")["center"]; tap_key("ctrl+opt+left", 0.5); s = ctl("state", wait=0.3)
check("pan keys switched on again: they pan", s["center"][0] < c0[0] - 2, f"{c0[0]:.0f} -> {s['center'][0]:.0f}")
tap_key("ctrl+opt+i"); s = ctl("state", wait=0.4)
check("Inspect switched on again: its key toggles it", s["inspect"], f"inspect {s['inspect']}")
tap_key("ctrl+opt+i"); s = ctl("state", wait=0.4)
check("Inspect toggles off", not s["inspect"])
set_config(**saved_sw)

s = ctl("hold zoomOut 2500", wait=3.0)
check("zoom out ends at 1x", s["level"] == 1 and s["sky"]["scale"] == 1, f"level {s['level']} sky {s['sky']['scale']}")

# Colour filter: the display's transfer formula follows warmth and dim, and resets when off.
def gamma():
    return [float(x) for x in subprocess.check_output(["python3", os.path.join(ROOT, "scripts/gamma.py")], text=True).split()]
# Gains from tests/fixtures/shared/color_cases.txt (the Windows scale, #597): 25% = 3850 K, 50% = 1200 K, 100% = red.
saved = set_config(warmthPct=25, dimPct=100); time.sleep(0.4)
g = gamma()
check("warmth 25% is 3850 K", all(abs(x - y) < 0.01 for x, y in zip(g, (1, 0.8394, 0.6222))), f"rgb max {g}")
set_config(warmthPct=50, dimPct=100); time.sleep(0.4)
g = gamma()
check("warmth 50% is 1200 K: no blue, a little green", all(abs(x - y) < 0.01 for x, y in zip(g, (1, 0.3083, 0))), f"rgb max {g}")
set_config(warmthPct=100, dimPct=80); time.sleep(0.4)
g = gamma()
check("warmth 100% is pure red, dimmed", all(abs(x - y) < 0.01 for x, y in zip(g, (0.8, 0, 0))), f"rgb max {g}")
set_config(warmthPct=0, dimPct=60); time.sleep(0.4)
g = gamma()
check("dim scales all channels", all(abs(x - 0.6) < 0.01 for x in g), f"rgb max {g}")
set_config(warmthPct=0, dimPct=100); time.sleep(0.4)
g = gamma()
check("filter off restores the display", all(abs(x - 1) < 0.01 for x in g), f"rgb max {g}")
set_config(**saved)

# The screen colour is session-only (#601): a plain start puts Warmth and Brightness back to their
# defaults in config.json, a relaunch Wind caused itself (--keep-colour, or the marker a quit after a
# permission request leaves) keeps them.
def restart(*args):
    kill_all_wind()
    subprocess.run(["open", "-n", os.path.join(ROOT, "build/test/Wind.app")] + (["--args", *args] if args else []))
    time.sleep(2.0)
    with open(os.path.join(D, "config.json")) as f: c = json.load(f)
    return c, ctl("state")["config"]
saved = set_config(warmthPct=30, dimPct=70)
c, run = restart("--keep-colour")
check("a self-triggered relaunch keeps the screen colour", c.get("warmthPct") == 30 and c.get("dimPct") == 70
      and run["warmthPct"] == 30 and run["dimPct"] == 70, f"file {c.get('warmthPct')}/{c.get('dimPct')}, running {run['warmthPct']}/{run['dimPct']}")
c, run = restart()
check("a plain start resets the screen colour", c.get("warmthPct") == 0 and c.get("dimPct") == 100
      and run["warmthPct"] == 0 and run["dimPct"] == 100, f"file {c.get('warmthPct')}/{c.get('dimPct')}, running {run['warmthPct']}/{run['dimPct']}")
g = gamma()
check("the reset colour reaches the display", all(abs(x - 1) < 0.01 for x in g), f"rgb max {g}")
set_config(**saved)

# Saturation (#599): one overlay window per display below render's overlay, none at 100%, and the transfer
# formula (warmth and dim) left alone. What it looks like is the on-screen checklist in docs/architecture.md.
def own_windows(ids):
    import Quartz
    info = Quartz.CGWindowListCopyWindowInfo(Quartz.kCGWindowListOptionAll, Quartz.kCGNullWindowID) or []
    return {int(w["kCGWindowNumber"]): w for w in info if int(w["kCGWindowNumber"]) in ids}
saved = set_config(satPct=50); time.sleep(0.6)
s = ctl("state", wait=0.3)
sat = s.get("saturation", {})
check("saturation 50%: one window per display", sat.get("pct") == 50 and len(sat.get("windows", [])) >= 1, f"{sat}")
try:
    w = own_windows(set(sat.get("windows", [])))
    check("saturation windows are on screen, click-through level, not shared",
          len(w) == len(sat.get("windows", [])) and all(x.get("kCGWindowSharingState") == 0 for x in w.values()),
          f"{[(x.get('kCGWindowLayer'), x.get('kCGWindowSharingState'), x.get('kCGWindowIsOnscreen')) for x in w.values()]}")
except ImportError:
    print("  (no pyobjc Quartz: window list check skipped)")
check("saturation leaves the transfer formula alone", all(abs(x - 1) < 0.01 for x in gamma()), "gamma changed")
set_config(satPct=100); time.sleep(0.6)
sat = ctl("state", wait=0.3).get("saturation", {})
check("saturation 100%: no window at all", sat.get("pct") == 100 and sat.get("windows") == [], f"{sat}")
set_config(**saved)

# The settings window (the web page) has its own suite: scripts/e2e_settings.py.

finish()
