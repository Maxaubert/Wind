#!/usr/bin/env python3
# Copyright (c) 2026 Max Aubert. All rights reserved.
# Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
"""Binds under Secure Input (a focused password field, e.g. Bitwarden's unlock window). macOS then
hides every key from Wind, so a zoom key held as it turns on never sends its release: Wind must end
the action instead of zooming on forever, mouse button binds must keep working, and the key must
work again afterwards. Real HID through tools/vmouse (Karabiner, sudo). The screen visibly zooms."""
import os, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from windtest import assert_zoom_live, ROOT, ctl, check, finish, relaunch_with_channel

VM = os.path.join(ROOT, "tools/vmouse/vmouse")
SI = os.path.join(ROOT, "build/secureinput")
subprocess.run([os.path.join(ROOT, "tools/vmouse/build.sh")], check=True, stdout=subprocess.DEVNULL)
subprocess.run(["swiftc", "-O", os.path.join(ROOT, "tools/secureinput/secureinput.swift"), "-o", SI], check=True)
# F17 (HID 0x6C) is bound by no one else; mouse4 is the CG number, Karabiner's button 5.
relaunch_with_channel(extra={"zoomIn": ["f17"], "zoomOut": ["mouse4"]})
vm = subprocess.Popen(["sudo", VM], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
if vm.stdout.readline().strip() != "ready": sys.exit("vmouse: Karabiner virtual HID device not ready")
def v(cmd): vm.stdin.write(cmd + "\n"); vm.stdin.flush(); vm.stdout.readline()
assert_zoom_live()
lv = lambda: ctl("state")["level"]
si = None
def secure_on():
    global si
    si = subprocess.Popen([SI], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    return si.stdout.readline().strip() == "on"
def secure_off():
    si.stdin.write("off\n"); si.stdin.flush(); si.wait(3)
import atexit
atexit.register(lambda: (si and si.poll() is None and secure_off(), v("key 6C up"), v("button 5 up"), v("quit")))

ctl("level 1"); time.sleep(0.5)
v("key 6C down"); time.sleep(0.4)
a = lv()
check("held key zooms in", a > 1.05, f"level {a:.2f}")
check("Secure Input turns on", secure_on())
time.sleep(0.8); b = lv(); time.sleep(1.0); c = lv()   # past the release glide
check("Secure Input ends the held key's zoom", abs(c - b) < 0.01, f"{b:.2f} -> {c:.2f} in 1 s")
v("key 6C up")                                   # macOS hides this release from Wind
v("button 5 down"); time.sleep(0.5); d = lv(); v("button 5 up")
check("a mouse button bind still zooms under Secure Input", d < c - 0.05, f"{c:.2f} -> {d:.2f}")
secure_off(); time.sleep(0.3)
ctl("level 1"); time.sleep(0.4)
v("key 6C down"); time.sleep(0.4); e = lv(); v("key 6C up"); time.sleep(0.3)
check("the key works again after Secure Input", e > 1.05, f"level {e:.2f}")
ctl("level 1")
finish()
