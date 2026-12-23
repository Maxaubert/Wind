#!/usr/bin/env python3
# Copyright (c) 2026 Max Aubert. All rights reserved.
# Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
"""Wind's cost on representative workloads, ON SCREEN (real HID via tools/vmouse, sudo).

  python3 scripts/perf_bench.py [--secs 8] [--engines zoom,backdrop,draw] [--json out.json]

Per engine and workload (idle at 1x, zoomed 6x and still, zoomed 6x panning): Wind's CPU (user+system,
proc_pid_rusage), its wakeups (idle + interrupt), and WindowServer's CPU (ps), each per second. Wind's own
work shows up partly in WindowServer (zoom writes, cursor sets, window lists), so both count."""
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
a = ap.parse_args()

VM = os.path.join(ROOT, "tools/vmouse/vmouse")
vm = None
results = {}
for engine in a.engines.split(","):
    relaunch_with_channel(direct=True, extra={"engine": engine, "cursor": a.cursor, "handover": False, "logLevel": 1})
    if vm is None:
        vm = subprocess.Popen(["sudo", VM], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        assert vm.stdout.readline().strip() == "ready", "vmouse not ready"
    time.sleep(1.5)
    pid = ctl("state")["pid"]

    def measure(name, during):
        r0, w0, t0 = rusage(pid), ws_cpu(), time.time()
        during()
        r1, w1, t1 = rusage(pid), ws_cpu(), time.time()
        dt = t1 - t0
        res = {"windCpuMsPerS": round((r1[0] - r0[0]) * 1000 / dt, 1), "wakeupsPerS": round((r1[1] - r0[1]) / dt),
               "windowServerCpuMsPerS": round((w1 - w0) * 1000 / dt, 1), "footprintMB": round(r1[2] / 1e6)}
        results[f"{engine}/{name}"] = res
        print(f"{engine:9s} {name:12s} Wind {res['windCpuMsPerS']:7.1f} ms/s  wakeups {res['wakeupsPerS']:6d}/s  "
              f"WindowServer {res['windowServerCpuMsPerS']:7.1f} ms/s  mem {res['footprintMB']} MB", flush=True)

    def pan():
        t = time.time()
        while time.time() - t < a.secs:
            for dx, dy in ((14, 0), (0, 9), (-14, 0), (0, -9)):
                vm.stdin.write(f"move {dx} {dy} 6 8\n"); vm.stdin.flush(); vm.stdout.readline()

    ctl("level 1"); ctl("warp 860 560"); time.sleep(1.0)
    measure("idle-1x", lambda: time.sleep(a.secs))
    measure("moving-1x", pan)                     # using the Mac unzoomed: the mouse moving, Wind at 1x
    ctl("level 1"); ctl("warp 860 560"); time.sleep(1.0)
    ctl("level 6"); time.sleep(1.5)
    measure("zoomed-still", lambda: time.sleep(a.secs))
    measure("zoomed-pan", pan)
    ctl("level 1"); time.sleep(0.5)

if vm:
    vm.stdin.write("quit\n"); vm.stdin.flush()
if a.json:
    with open(a.json, "w") as f: json.dump(results, f, indent=1)
