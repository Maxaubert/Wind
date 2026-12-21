#!/usr/bin/env python3
# Copyright (c) 2026 Max Aubert. All rights reserved.
# Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
"""Anchor to centre (Windows #512, #632) with REAL HID motion (tools/vmouse, Karabiner's virtual mouse):
the bind fixes the zoomed view on the screen centre while the pointer moves freely, a zoom change keeps it
there, it survives zoom-out, Inspect wins, the off edge puts the view back on the pointer, it may share
Inspect's or Hide pointer's key, and a reload without a bind switches it off. Never moves the pointer while
zoomed (warps only at 1x). Needs sudo (vmouse) and Karabiner-Elements. The screen visibly zooms.
WIND_ENGINE=draw runs it on Render."""
import os, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from windtest import assert_zoom_live, ROOT, ctl, check, finish, relaunch_with_channel, screen_size, set_config

VM = os.path.join(ROOT, "tools/vmouse/vmouse")
if not os.path.exists(VM):
    subprocess.run([os.path.join(ROOT, "tools/vmouse/build.sh")], check=True)
# The defaults a user runs with: no speed compensation, the HID gain on, Wind's cursor.
relaunch_with_channel(extra={"anchor": ["ctrl+opt+a"], "keepPointerSpeed": False, "fullPointerSpeed": True, "cursor": "wind"})
vm = subprocess.Popen(["sudo", VM], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
if vm.stdout.readline().strip() != "ready": sys.exit("vmouse: Karabiner virtual HID device not ready")
assert_zoom_live()
W, H = screen_size()
C = (W / 2, H / 2)
draw = os.environ.get("WIND_ENGINE") in ("draw", "backdrop")

def mv(dx, dy, n=10, ms=8):
    vm.stdin.write(f"move {dx} {dy} {n} {ms}\n"); vm.stdin.flush(); vm.stdout.readline()

def press(combo):
    ctl(f"post key {combo} down"); ctl(f"post key {combo} up"); time.sleep(0.25)

def off(a, b):
    return max(abs(a[0] - b[0]), abs(a[1] - b[1]))

def zoom_at(x, y, lv):
    ctl("level 1"); time.sleep(0.4); ctl(f"warp {x} {y}"); time.sleep(0.2); ctl(f"level {lv}"); time.sleep(0.5)
    return ctl("state")

def shown(s):
    """The centre the screen really shows: the compositor's on Transform, Wind's own on Render."""
    return s["center"] if draw or not s.get("sky") else s["sky"]["center"]

# On: the view jumps to the screen centre and stays there while the hand moves the pointer.
a = zoom_at(W * 0.3, H * 0.3, 4)
check("before the anchor the view follows the pointer", off(a["center"], a["pointer"]) < 2, f"view {a['center']} pointer {a['pointer']}")
press("ctrl+opt+a")
b = ctl("state", wait=0.2)
check("anchor on: the view sits on the screen centre", b["anchored"] and b["anchorEff"] and off(b["center"], C) < 1,
      f"anchored {b['anchored']} eff {b['anchorEff']} view {b['center']} centre {C}")
check("anchor on: the screen shows the centre", off(shown(b), C) < 1.01, f"shown {shown(b)}")
p0 = ctl("state")["pointer"]
views = []
for _ in range(6):
    mv(6, 3, 6, 8); s = ctl("state"); views.append(shown(s))
c = ctl("state")
check("anchor: the hand moves the pointer", abs(c["pointer"][0] - p0[0]) > 5, f"{p0} -> {c['pointer']}")
check("anchor: the view does not move while the pointer does", all(off(v, C) < 1.01 for v in views), f"shown {views}")
if not draw:
    check("anchor: Wind's cursor is drawn at the pointer", bool(c["windCursor"]) and off(c["windCursor"], c["pointer"]) < 1.5,
          f"cursor {c['windCursor']} pointer {c['pointer']}")

# Pushing against the view's edge (Transform pins the pointer there) is no game lock, and the view holds.
for _ in range(25): mv(15, 0, 6, 8)
d = ctl("state", wait=0.2)
check("anchor: a push past the view's edge keeps the view and reads no lock", off(shown(d), C) < 1.01 and not d["locked"],
      f"shown {shown(d)} locked {d['locked']} pointer {d['pointer']}")

# Zooming while anchored keeps the view on the centre.
ctl("glide 7"); time.sleep(0.8)
e = ctl("state")
check("anchor: zooming in keeps the view on the centre", abs(e["level"] - 7) < 0.05 and off(shown(e), C) < 1.01, f"level {e['level']:.2f} shown {shown(e)}")

# Off: the view jumps back to the pointer.
mv(-40, -20); time.sleep(0.1)
press("ctrl+opt+a")
f = ctl("state", wait=0.2)
hw, hh = W / f["level"] / 2, H / f["level"] / 2
want = (min(max(f["pointer"][0], hw), W - hw), min(max(f["pointer"][1], hh), H - hh))
check("anchor off: the view is back on the pointer", not f["anchored"] and not f["anchorEff"] and off(f["center"], want) < 2,
      f"view {f['center']} pointer {f['pointer']}")

# It survives zoom-out (as on Windows) and the next zoom starts anchored.
zoom_at(W * 0.3, H * 0.3, 4)
press("ctrl+opt+a")
ctl("level 1"); time.sleep(0.5)
g = ctl("state")
check("anchor at 1x: still on, not in effect", g["anchored"] and not g["anchorEff"], f"anchored {g['anchored']} eff {g['anchorEff']}")
ctl(f"warp {W * 0.25} {H * 0.25}"); time.sleep(0.2); ctl("level 4"); time.sleep(0.5)
g = ctl("state")
check("anchor: the next zoom starts on the centre", g["anchorEff"] and off(shown(g), C) < 1.01, f"shown {shown(g)} pointer {g['pointer']}")

# Inspect wins; ending Inspect gives the anchor back.
press("ctrl+opt+i")
h = ctl("state")
check("anchor + Inspect: Inspect wins", h["inspect"] and h["anchored"] and not h["anchorEff"], f"inspect {h['inspect']} eff {h['anchorEff']}")
press("ctrl+opt+i")
h = ctl("state", wait=0.2)
check("anchor after Inspect: back on the centre", not h["inspect"] and h["anchorEff"] and off(shown(h), C) < 1.01, f"shown {shown(h)}")

# A reload that leaves no bind switches it off.
set_config(anchor=[])
i = ctl("state", wait=0.2)
check("a reload without an anchor bind switches it off", not i["anchored"] and not i["anchorEff"], f"anchored {i['anchored']}")

# Shared keys (Windows #632): on Inspect's key both toggle together; on Hide pointer's key both too.
set_config(anchor=["ctrl+opt+i"])
zoom_at(W * 0.3, H * 0.3, 4)
press("ctrl+opt+i")
j = ctl("state")
check("shared with Inspect: one press turns both on", j["inspect"] and j["anchored"], f"inspect {j['inspect']} anchored {j['anchored']}")
press("ctrl+opt+i")
j = ctl("state", wait=0.2)
check("shared with Inspect: one press turns both off", not j["inspect"] and not j["anchored"], f"inspect {j['inspect']} anchored {j['anchored']}")
set_config(anchor=["ctrl+opt+h"], hideCursor=["ctrl+opt+h"])
zoom_at(W * 0.3, H * 0.3, 4)
press("ctrl+opt+h")
k = ctl("state", wait=0.2)
check("shared with Hide pointer: one press anchors and hides", k["anchorEff"] and not k["realCursorVisible"] and not k["windCursor"],
      f"anchored {k['anchorEff']} real {k['realCursorVisible']} wind {k['windCursor']}")
press("ctrl+opt+h")
k = ctl("state", wait=0.2)
# (Render draws its cursor in the overlay, which the state does not show: only the anchor is checked there.)
check("shared with Hide pointer: one press releases both", not k["anchored"] and (draw or k["realCursorVisible"] or bool(k["windCursor"])),
      f"anchored {k['anchored']} real {k['realCursorVisible']} wind {k['windCursor']}")

ctl("level 1"); time.sleep(0.4)
vm.stdin.write("quit\n"); vm.stdin.flush()
finish()
