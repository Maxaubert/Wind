#!/usr/bin/env python3
# Copyright (c) 2026 Max Aubert. All rights reserved.
# Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
"""The health log (Health.swift) and its audit (scripts/health_audit.py) against pixel truth, ON SCREEN.

For Backdrop and Render with Wind's cursor: a real cursor leak made on purpose (`leaktest on`: the transparent
cursor is no longer kept, the arrow is set) must be seen by tools/sckcap in the pixels AND be logged as a leak
with an end; a glimpse (on for 50 ms) must not be a leak; normal panning must log none. Then a clean quit must
read as no crash and a kill -9 as one. Needs sudo (vmouse) and Screen Recording for the terminal (sckcap)."""
import json, os, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from windtest import D, ROOT, ctl, check, finish, relaunch_with_channel, kill_all_wind

LOGDIR = os.path.expanduser("~/Library/Logs/Wind/test")      # test builds log apart (Paths.logDir)
HEALTH = os.path.join(LOGDIR, "health.log")
SCK = os.path.join(ROOT, "tools/sckcap/sckcap")
VM = os.path.join(ROOT, "tools/vmouse/vmouse")
if not os.path.exists(SCK):
    subprocess.run([os.path.join(ROOT, "tools/sckcap/build.sh")], check=True)
if not os.path.exists(VM):
    subprocess.run([os.path.join(ROOT, "tools/vmouse/build.sh")], check=True)
kill_all_wind()                                               # nothing may still write the file deleted here
for f in ("health.log", "health.1.log"):
    if os.path.exists(os.path.join(LOGDIR, f)):
        os.remove(os.path.join(LOGDIR, f))


def health_lines(kind=None):
    if not os.path.exists(HEALTH):
        return []
    with open(HEALTH) as f:
        lines = [l.rstrip("\n") for l in f]
    return [l for l in lines if kind is None or l.split(" ", 2)[1:2] == [kind]]


def audit():
    out = subprocess.run([sys.executable, os.path.join(ROOT, "scripts/health_audit.py"), "--dir", LOGDIR, "--json", "--days", "1"],
                         capture_output=True, text=True)
    return json.loads(out.stdout)


def strokes(vm, secs):
    """The pointer moves in short strokes (sckcap pairs frames only when the screen changes)."""
    t = time.time()
    while time.time() - t < secs:
        for dx, dy in ((6, 0), (0, 6), (-6, 0), (0, -6)):
            vm.stdin.write(f"move {dx} {dy} 3 8\n"); vm.stdin.flush(); vm.stdout.readline()
        time.sleep(0.05)


def pixel_leaks(vm, secs):
    """Run sckcap while the pointer moves; returns (pairs, leaks)."""
    p = subprocess.Popen([SCK, str(secs)], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    first = p.stdout.readline()
    if not first.startswith("ready"):
        sys.exit(f"sckcap did not start ({first.strip()}): Screen Recording for the terminal?")
    strokes(vm, secs - 0.2)
    out = p.communicate(timeout=secs + 10)[0]
    last = [l for l in out.splitlines() if l.startswith("total")]
    if not last:
        return 0, 0
    w = last[-1].split()
    return int(w[2]), int(w[4])


vm = None
for engine in ("backdrop", "draw"):
    relaunch_with_channel(direct=True, extra={"engine": engine, "cursor": "wind", "handover": False, "logLevel": 1})
    if vm is None:
        vm = subprocess.Popen(["sudo", VM], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        if vm.stdout.readline().strip() != "ready":
            sys.exit("vmouse: Karabiner virtual HID device not ready")
    time.sleep(1.0)
    check(f"{engine}: launch logged", any(f"engine={engine}" in l for l in health_lines("launch")), str(health_lines("launch")[-1:]))
    ctl("level 1"); time.sleep(0.3); ctl("warp 860 560"); time.sleep(0.2); ctl("level 5"); time.sleep(1.2)
    s = ctl("state")
    before = s["health"]["leaks"]

    # No leak while Wind keeps the real cursor transparent, panning over apps.
    pairs, leaks = pixel_leaks(vm, 3)
    s = ctl("state")
    check(f"{engine}: panning, no real cursor in the pixels (sckcap)", pairs > 20 and leaks <= 1, f"{leaks}/{pairs}")
    check(f"{engine}: panning, no leak logged", s["health"]["leaks"] == before, f"leaks {before} -> {s['health']['leaks']}")

    # A glimpse (50 ms) is not a leak.
    ctl("leaktest glimpse 50"); time.sleep(0.8)                # timed in Wind: the command file is read every 0.25 s
    s = ctl("state")
    check(f"{engine}: a 50 ms glimpse is not a leak", s["health"]["leaks"] == before and not s["health"]["leaking"], str(s["health"]))

    # A real leak: the arrow stays. The pixels must show it and the health log must say so.
    ctl("leaktest on")
    pairs, leaks = pixel_leaks(vm, 2)
    s = ctl("state")
    check(f"{engine}: leak made: the real cursor is in the pixels (sckcap)", pairs > 10 and leaks > pairs * 0.5, f"{leaks}/{pairs}")
    check(f"{engine}: leak made: Wind reports it", s["health"]["leaking"] and s["health"]["leaks"] == before + 1, str(s["health"]))
    ctl("leaktest off"); strokes(vm, 0.8); time.sleep(0.3)
    s = ctl("state")
    check(f"{engine}: leak over: Wind reports the end", not s["health"]["leaking"], str(s["health"]))
    pairs, leaks = pixel_leaks(vm, 2)
    check(f"{engine}: leak over: no real cursor in the pixels", pairs > 10 and leaks <= 1, f"{leaks}/{pairs}")
    time.sleep(0.3)
    starts = [l for l in health_lines("leak") if " start " in l and f"engine={engine}" in l]
    ends = [l for l in health_lines("leak") if " end " in l]
    check(f"{engine}: health.log has the leak's start with its details", len(starts) == 1 and "image=" in starts[0] and "front=" in starts[0]
          and "clear=" in starts[0] and "drawn=" in starts[0], starts[-1][:300] if starts else "none")
    check(f"{engine}: health.log has its end with a duration", len(ends) >= 1 and "end after" in ends[-1], ends[-1][:200] if ends else "none")
    ctl("level 1"); time.sleep(0.5)

    # Zoomed out, the real cursor is wanted: never a leak.
    n = ctl("state")["health"]["leaks"]
    ctl("leaktest on"); time.sleep(0.6); ctl("leaktest off")
    s = ctl("state")
    check(f"{engine}: at 1x nothing is a leak", not s["health"]["leaking"] and s["health"]["leaks"] == n, str(s["health"]))

# macOS's zoom with Wind's cursor: the real cursor is hidden by the hide count, not made transparent. Pixel truth
# does not apply (the zoomed screen moves the pointer's place), Wind's report does.
relaunch_with_channel(extra={"engine": "zoom", "cursor": "wind", "logLevel": 1})
time.sleep(1.0)
ctl("level 1"); time.sleep(0.3); ctl("warp 860 560"); time.sleep(0.2); ctl("level 5"); time.sleep(1.2)
before = ctl("state")["health"]["leaks"]
strokes(vm, 2)
s = ctl("state")
check("zoom: panning with Wind's cursor, no leak logged", s["health"]["leaks"] == before, str(s["health"]))
ctl("leaktest glimpse 50"); strokes(vm, 0.8)                  # re-hidden on the next tick: the hand moves
s = ctl("state")
check("zoom: a 50 ms glimpse is not a leak", s["health"]["leaks"] == before, str(s["health"]))
ctl("leaktest on"); time.sleep(0.8)
s = ctl("state")
check("zoom: the real cursor shown: Wind reports a leak", s["health"]["leaking"] and s["health"]["leaks"] == before + 1, str(s["health"]))
ctl("leaktest off"); strokes(vm, 0.6)
s = ctl("state")
check("zoom: hidden again: the leak ends", not s["health"]["leaking"], str(s["health"]))
check("zoom: the leak is in health.log", any("engine=zoom" in l for l in health_lines("leak") if " start " in l), str(health_lines("leak")[-2:]))
ctl("level 1"); time.sleep(0.4)

# A clean quit: summary, quit, then the guard's line; the audit finds no crash.
ctl("healthsummary"); time.sleep(0.2)
with open(os.path.join(D, "command"), "w") as f: f.write("quit\n")   # no answer comes: Wind is gone
time.sleep(2.0)
kinds = [l.split(" ", 2)[1] for l in health_lines()]
check("quit: summary, quit and the guard's line", kinds[-3:] == ["summary", "quit", "guard"], str(kinds[-6:]))
a = audit()
crashes = [f for f in a["findings"] if f["kind"] == "crash"]
check("audit: a clean quit is no crash", not crashes, str(crashes))
leaks = [f for f in a["findings"] if f["kind"] == "leak"]
check("audit: all three leaks found, with a duration", len(leaks) == 3 and all(" s " in f["text"] for f in leaks), json.dumps(leaks)[:400])

# A kill: the guard's line with no quit before it is a crash.
relaunch_with_channel(direct=True, extra={"engine": "backdrop", "cursor": "wind", "handover": False})
time.sleep(1.5)
pid = ctl("state")["pid"]
os.kill(pid, 9)
try:
    os.waitpid(pid, 0)          # this script started it: reaped here, as launchd does at once (a zombie reads alive)
except ChildProcessError:
    pass
for _ in range(80):                                            # the guard writes after putting zoom and mouse back
    time.sleep(0.1)
    kinds = [l.split(" ", 2)[1] for l in health_lines()]
    if kinds[-1] == "guard": break
check("kill: the guard logs Wind gone", kinds[-1] == "guard", str(kinds[-4:]))
a = audit()
crashes = [f for f in a["findings"] if f["kind"] == "crash"]
check("audit: the kill is a crash", len(crashes) == 1, str(crashes))
r = subprocess.run([sys.executable, os.path.join(ROOT, "scripts/health_audit.py"), "--dir", LOGDIR, "--days", "1"], capture_output=True, text=True)
print(r.stdout)
check("audit: the text report exits 1 on a crash or leak", r.returncode == 1, str(r.returncode))

if vm:
    vm.stdin.write("quit\n"); vm.stdin.flush()
finish()
