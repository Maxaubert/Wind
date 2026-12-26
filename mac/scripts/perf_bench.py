#!/usr/bin/env python3
# Copyright (c) 2026 Max Aubert. All rights reserved.
# Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
"""Wind's cost on representative workloads, ON SCREEN (real HID via tools/vmouse, sudo).

  python3 scripts/perf_bench.py [--secs 8] [--engines zoom,backdrop,draw] [--json out.json]
      [--capturable 0|1] [--log-level 2] [--hz legacy,125,1000] [--speed 1500] [--app path/to/Wind.app] [--evcount]

Per engine and workload (idle at 1x, moving at 1x, zoomed 6x and still, zoomed 6x panning, one pan per
--hz entry): Wind's CPU (user+system, proc_pid_rusage), its wakeups (idle + interrupt), WindowServer's CPU
(ps), each per second, and Wind's CPU per thread (main, com.apple.NSEventThread, wind.clearcursor...;
unnamed threads summed as `other`) and on each of its own queues (test build `queueCpuMs`, part of
`other`). Wind's own work shows up partly in WindowServer (zoom writes, cursor sets, window lists), so
both count. Load matters a lot: the load average is printed; compare A/B back to back (--app).

Shipped state by default (2026-12-24): Render's overlay left out of other apps' captures (--capturable 0;
the other suites run it capturable for their ground-truth tools; the capture's frame rate measured the
same either way) and the owner's logLevel 2. `--hz legacy` is the first bench's pan (`zoomed-pan`): vmouse
waits 60 ms after every command, so it really runs at 50 reports/s in bursts of 6, about 760 counts/s.
A number is a steady pan at that report rate (vmouse `pan`, absolute deadlines) at --speed counts/s
whatever the rate: at 1500 a 1000 Hz pan is about 920 events/s (a report with no whole count is no event).
Render also reports its capture frames per second (all, dirty over the whole screen, dirty in the view,
changed in the view); --evcount the mouse-moved NSEvents AppKit hands Wind (MoveEventProbe)."""
import argparse, ctypes, ctypes.util, json, os, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from windtest import ROOT, ctl, relaunch_with_channel

libc = ctypes.CDLL(ctypes.util.find_library("c"))
class RU(ctypes.Structure):     # rusage_info_v2 prefix
    _fields_ = [("uuid", ctypes.c_uint8 * 16), ("user", ctypes.c_uint64), ("system", ctypes.c_uint64),
                ("idle_wk", ctypes.c_uint64), ("intr_wk", ctypes.c_uint64), ("pageins", ctypes.c_uint64),
                ("wired", ctypes.c_uint64), ("resident", ctypes.c_uint64), ("phys", ctypes.c_uint64),
                ("start", ctypes.c_uint64), ("exit", ctypes.c_uint64), ("pad", ctypes.c_uint64 * 40)]
class TB(ctypes.Structure):
    _fields_ = [("numer", ctypes.c_uint32), ("denom", ctypes.c_uint32)]
tb = TB(); libc.mach_timebase_info(ctypes.byref(tb))

def rusage(pid):
    r = RU()
    if libc.proc_pid_rusage(pid, 2, ctypes.byref(r)) != 0:
        return None
    ns = (r.user + r.system) * tb.numer / tb.denom
    return ns / 1e9, r.idle_wk + r.intr_wk, r.phys

class TI(ctypes.Structure):     # proc_threadinfo
    _fields_ = [("user", ctypes.c_uint64), ("system", ctypes.c_uint64), ("cpu", ctypes.c_int32), ("policy", ctypes.c_int32),
                ("run", ctypes.c_int32), ("flags", ctypes.c_int32), ("sleep", ctypes.c_int32), ("curpri", ctypes.c_int32),
                ("pri", ctypes.c_int32), ("maxpri", ctypes.c_int32), ("name", ctypes.c_char * 64)]
PROC_PIDLISTTHREADIDS, PROC_PIDTHREADID64INFO = 28, 15

def threads(pid):
    """{thread id: (cpu seconds, name)}; the lowest id is the main thread."""
    ids = (ctypes.c_uint64 * 512)()
    n = libc.proc_pidinfo(pid, PROC_PIDLISTTHREADIDS, ctypes.c_uint64(0), ids, ctypes.sizeof(ids)) // 8
    out = {}
    for tid in sorted(ids[:n]):
        ti = TI()
        if libc.proc_pidinfo(pid, PROC_PIDTHREADID64INFO, ctypes.c_uint64(tid), ctypes.byref(ti), ctypes.sizeof(ti)) > 0:
            out[tid] = ((ti.user + ti.system) / 1e9, ti.name.decode(errors="replace"))
    if out:
        m = min(out); out[m] = (out[m][0], "main")
    return out

def thread_split(a, b, dt):
    """ms/s per thread name between two snapshots (unnamed threads summed as 'other')."""
    r = {}
    for tid, (t, name) in b.items():
        d = t - a.get(tid, (0, ""))[0]
        name = name or "other"
        r[name] = r.get(name, 0) + d * 1000 / dt
    return {k: round(v, 1) for k, v in sorted(r.items(), key=lambda kv: -kv[1]) if v >= 0.05}

def load():
    return float(subprocess.run(["sysctl", "-n", "vm.loadavg"], capture_output=True, text=True).stdout.split()[1])

def ws_cpu():
    pid = subprocess.run(["pgrep", "-x", "WindowServer"], capture_output=True, text=True).stdout.split()[0]
    t = subprocess.run(["ps", "-o", "cputime=", "-p", pid], capture_output=True, text=True).stdout.strip()
    parts = t.split(":")
    return sum(float(p) * 60 ** i for i, p in enumerate(reversed(parts)))

ap = argparse.ArgumentParser()
ap.add_argument("--secs", type=float, default=8)
ap.add_argument("--engines", default="zoom,backdrop,draw")
ap.add_argument("--cursor", default="wind")
ap.add_argument("--json")
ap.add_argument("--capturable", type=int, default=0, help="Render's overlay capturable (1: what the other suites run)")
ap.add_argument("--log-level", type=int, default=2, help="logLevel (2: the owner's)")
ap.add_argument("--hz", default="legacy", help="pans: legacy (the first bench's bursty ~50 Hz pan), or steady report rates, e.g. legacy,125,1000")
ap.add_argument("--speed", type=int, default=1500, help="steady pans: counts/s across (9/14 of it down); the legacy pan is about 760."
                " Under 1000 a 1000 Hz pan sends fewer events (a report with no whole count is no event)")
ap.add_argument("--app", help="run this test build instead of building build/test/Wind.app (A/B)")
ap.add_argument("--evcount", action="store_true", help="count mouse-moved NSEvents (test-build monitor, adds its own cost)")
ap.add_argument("--workloads", default="idle-1x,moving-1x,zoomed-still,zoomed-pan")
ap.add_argument("--front", type=int, help="bring this process (pid) to the front after each launch: pan over it (e.g. a throwaway Chrome)")
a = ap.parse_args()
os.environ["WIND_DRAW_CAPTURABLE"] = str(a.capturable)
WL = a.workloads.split(",")

VM = os.path.join(ROOT, "tools/vmouse/vmouse")
vm = None
results = {}
for engine in a.engines.split(","):
    relaunch_with_channel(direct=True, app=a.app,
                          extra={"engine": engine, "cursor": a.cursor, "handover": False, "logLevel": a.log_level})
    if vm is None:
        vm = subprocess.Popen(["sudo", VM], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        assert vm.stdout.readline().strip() == "ready", "vmouse not ready"
    if a.front:
        subprocess.run(["osascript", "-e", f'tell application "System Events" to set frontmost of (first process whose unix id is {a.front}) to true'], check=True)
    time.sleep(1.5)
    st = ctl("state"); pid = st["pid"]
    assert engine != "draw" or st.get("drawHiddenFromCapture") == (a.capturable == 0), "capture state not as asked"
    if a.evcount: ctl("evcount on")

    def measure(name, during):
        if name.split("@")[0] not in WL: return
        s0 = ctl("state")
        if a.evcount: ctl("evcount reset")
        r0, w0, th0, t0 = rusage(pid), ws_cpu(), threads(pid), time.time()
        extra = during() or {}
        r1, w1, th1, t1 = rusage(pid), ws_cpu(), threads(pid), time.time()
        dt = t1 - t0
        res = {"windCpuMsPerS": round((r1[0] - r0[0]) * 1000 / dt, 1), "wakeupsPerS": round((r1[1] - r0[1]) / dt),
               "windowServerCpuMsPerS": round((w1 - w0) * 1000 / dt, 1), "footprintMB": round(r1[2] / 1e6),
               "threads": thread_split(th0, th1, dt), "load1": load(), **extra}
        s1 = ctl("state")
        q0, q1 = s0.get("queueCpuMs", {}), s1.get("queueCpuMs", {})
        res["queues"] = {k: round((v - q0.get(k, 0)) / dt, 1) for k, v in sorted(q1.items(), key=lambda kv: -(kv[1] - q0.get(kv[0], 0)))
                         if (v - q0.get(k, 0)) / dt >= 0.05}
        # ClearCursor's poll (Backdrop, Render): app sets seen and transparent re-sets per second, and the busy hide's counts.
        for key in ("clearCursorCounts", "clearCursorPoll"):
            c0, c1 = s0.get(key) or [], s1.get(key) or []
            if c1 and len(c0) == len(c1): res[key + "PerS"] = [round((y - x) / dt, 1) for x, y in zip(c0, c1)]
        if engine == "draw" and "drawCapture" in s1 and "drawCapture" in s0:
            res["capturePerS"] = {k: round((s1["drawCapture"][k] - s0["drawCapture"].get(k, 0)) / dt, 1) for k in s1["drawCapture"]}
        if a.evcount and "moveEvents" in s1:
            me = s1["moveEvents"]
            res["moveEventsPerS"] = {"total": round(me["total"] / dt, 1), "byType": {k: round(v / dt, 1) for k, v in me["byType"].items()},
                                     "byWindow": {k: round(v / dt, 1) for k, v in me["byWindow"].items()}}
        results[f"{engine}/{name}"] = res
        top = "  ".join(f"{k}={v}" for k, v in list(res["threads"].items())[:6])
        print(f"{engine:9s} {name:16s} Wind {res['windCpuMsPerS']:7.1f} ms/s  wakeups {res['wakeupsPerS']:6d}/s  "
              f"WindowServer {res['windowServerCpuMsPerS']:7.1f} ms/s  mem {res['footprintMB']} MB  load {res['load1']:.1f}", flush=True)
        print(f"{'':26s} threads: {top}", flush=True)
        if res["queues"]: print(f"{'':26s} queues (in threads' other): " + "  ".join(f"{k}={v}" for k, v in res["queues"].items()), flush=True)
        if "capturePerS" in res: print(f"{'':26s} capture/s: {res['capturePerS']}", flush=True)
        if "clearCursorCountsPerS" in res: print(f"{'':26s} clear cursor/s (app sets, re-sets, own, nil, refused, nilback): {res['clearCursorCountsPerS']}"
                                                  + (f"  poll (hidden looks, skipped, probes, shownAnyway): {res['clearCursorPollPerS']}" if "clearCursorPollPerS" in res else ""), flush=True)
        if "moveEventsPerS" in res: print(f"{'':26s} move NSEvents/s: {res['moveEventsPerS']}", flush=True)

    def legacy_pan():
        # The first bench's pan: "move 14 0 6 8" and so on. vmouse ends every command with a 60 ms wait, so it
        # runs at 50 reports/s in bursts of 6, about 760 counts/s across (kept for comparison with older numbers).
        t = time.time(); reports = 0
        while time.time() - t < a.secs:
            for dx, dy in ((14, 0), (0, 9), (-14, 0), (0, -9)):
                vm.stdin.write(f"move {dx} {dy} 6 8\n"); vm.stdin.flush(); vm.stdout.readline(); reports += 6
        return {"reportsPerS": round(reports / (time.time() - t))}

    def pan_at(hz):
        # A steady pan (vmouse `pan`: absolute deadlines) at the same speed whatever the report rate.
        def pan():
            t = time.time()
            vm.stdin.write(f"pan {a.speed} {a.speed * 9 / 14:.0f} {hz} 48 {a.secs}\n"); vm.stdin.flush(); vm.stdout.readline()
            return {"reportsPerS": round(hz * a.secs / (time.time() - t - 0.06))}
        return pan
    pan = legacy_pan
    rates = a.hz.split(",")

    ctl("level 1"); ctl("warp 860 560"); time.sleep(1.0)
    measure("idle-1x", lambda: time.sleep(a.secs))
    measure("moving-1x", pan)                     # using the Mac unzoomed: the mouse moving, Wind at 1x
    ctl("level 1"); ctl("warp 860 560"); time.sleep(1.0)
    ctl("level 6"); time.sleep(1.5)
    measure("zoomed-still", lambda: time.sleep(a.secs))
    for h in rates:
        measure("zoomed-pan" if h == "legacy" else f"zoomed-pan@{h}", legacy_pan if h == "legacy" else pan_at(int(h)))
    ctl("level 1"); time.sleep(0.5)

if vm:
    vm.stdin.write("quit\n"); vm.stdin.flush()
if a.json:
    with open(a.json, "w") as f: json.dump(results, f, indent=1)
