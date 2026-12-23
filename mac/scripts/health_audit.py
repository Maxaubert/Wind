#!/usr/bin/env python3
# Copyright (c) 2026 Max Aubert. All rights reserved.
# Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
"""What went wrong while the owner used Wind: reads ~/Library/Logs/Wind/health.log (durable, across launches)
and the wind logs (the last five launches), and prints findings, worst first.

  python3 scripts/health_audit.py [--days N] [--dir DIR] [--json]

Findings and what they point at:
  leak          the real cursor visible next to Wind's own for 0.2 s or more (the small dot, #661). The event
                says which engine, the cursor image, the front app, the poll's counters and small windows near
                the pointer. leak with nilReads/refusedSets rising: ClearCursor's reads or sets failed (MB32,
                #661 cause D). lockUp=1 or handedOver=1: the lock screen or a handover (MB25).
  crash         a guard line with no quit before it: Wind died or was killed (a hang line before it: Wind quit
                itself because its main thread was stuck 3 s).
  engine-fail   Render or Backdrop gave up for the rest of the run (blank overlay, MB22/MB24).
  capture       ScreenCaptureKit stopped the stream (MB23).
  lockup        the lock screen with Handover off; drawnCursorShown=1 means two pointers (MB25).
  clear-stall   Wind's main thread was quiet 1.5 s: the app's cursor was shown on purpose.
  stall         a tick of 250 ms or more (a frozen view), with what ran.
  blips         the real cursor seen in one sample only (glimpses, normally rare).
  nil-reads     the cursor image could not be read (MB32): a leak may hide in those samples.
  no-scoreboard this macOS's cursor page was not found: the leak check asks WindowServer instead (slower).
"""
import argparse, glob, json, os, re, sys
from collections import Counter, defaultdict
from datetime import datetime, timedelta

LINE = re.compile(r"^(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}) (\S+) ?(.*)$")


def kv(text):
    out = {}
    for tok in text.split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            out[k] = v
    return out


def read_health(d):
    events = []
    for name in ("health.1.log", "health.log"):            # oldest first
        p = os.path.join(d, name)
        if not os.path.exists(p):
            continue
        with open(p, errors="replace") as f:
            for line in f:
                m = LINE.match(line.rstrip("\n"))
                if not m:
                    continue
                t = datetime.strptime(m.group(1), "%Y-%m-%dT%H:%M:%S.%f")
                events.append({"t": t, "kind": m.group(2), "text": m.group(3), "kv": kv(m.group(3))})
    events.sort(key=lambda e: e["t"])
    return events


def read_wind_logs(d):
    """Lines the health log does not carry (older builds, errors). Times only (no date in wind.log)."""
    found = defaultdict(list)
    pats = {
        "error": re.compile(r" ERROR (.*)"),
        "main-quiet": re.compile(r"clear cursor: main thread quiet"),
    }
    for p in sorted(glob.glob(os.path.join(d, "wind*.log"))):
        with open(p, errors="replace") as f:
            for line in f:
                for k, rx in pats.items():
                    m = rx.search(line)
                    if m:
                        found[k].append((os.path.basename(p), line.strip()[:220]))
    return found


def analyse(events, since):
    ev = [e for e in events if e["t"] >= since]
    findings = []
    # Sessions: launch ... quit ... guard. A guard with no quit since the launch is a crash or a kill.
    launches, crashes, open_launch, quit_seen, hang_seen = [], [], None, False, False
    for e in ev:
        if e["kind"] == "hang":
            hang_seen = True
        if e["kind"] == "launch":
            hang_seen = False
            if e["kv"].get("scoreboard") == "0":
                findings.append(("no-scoreboard", e["t"], "the cursor page was not found on this macOS: leak checks are slower, still on"))
            if open_launch and not quit_seen:
                crashes.append((open_launch["t"], "next launch with no quit or guard line (power loss, or the guard died too)"))
            open_launch, quit_seen = e, False
            launches.append(e)
        elif e["kind"] == "quit":
            quit_seen = True
        elif e["kind"] == "guard":
            if not quit_seen:
                why = "Wind quit itself: its main thread was stuck 3 s (hang)" if hang_seen else "Wind gone without quitting"
                crashes.append((e["t"], f"{why} (pid {e['kv'].get('pid')}, macOS zoom left on={e['kv'].get('macZoom', e['kv'].get('zoomed'))})"))
            open_launch, quit_seen, hang_seen = None, False, False
    for t, why in crashes:
        findings.append(("crash", t, why))

    # Leaks: pair start and end.
    starts = []
    for e in ev:
        if e["kind"] == "leak" and e["text"].startswith("start"):
            starts.append(e)
        elif e["kind"] == "leak" and e["text"].startswith("end") and starts:
            s = starts[-1]
            m = re.search(r"end after ([\d.]+) s \((\S+)\)", e["text"])
            s["duration"] = float(m.group(1)) if m else None
            s["endedBy"] = m.group(2) if m else "?"
            s["endKv"] = e["kv"]
    for s in starts:
        k = s["kv"]
        dur = s.get("duration")
        cause = []
        if k.get("lockUp") == "1": cause.append("lock screen (MB25)")
        if k.get("handedOver") == "1": cause.append("handover")
        if k.get("stalled") == "1": cause.append("Wind's main thread stalled")
        end = s.get("endKv", {})
        for c in ("nilReads", "refusedSets"):
            if c in end and c in k and int(end[c]) > int(k[c]):
                cause.append(f"{c} rose during it ({k[c]} -> {end[c]})")
        if k.get("oursKnown") == "0": cause.append("poll did not know Wind's own set")
        if k.get("windows", "none") != "none": cause.append(f"small windows near the pointer: {k['windows']}")
        findings.append(("leak", s["t"],
                         f"real cursor visible {'%.1f s' % dur if dur is not None else '(no end: still up at quit or crash)'} "
                         f"engine={k.get('engine')} level={k.get('level')} image={k.get('image')} front={k.get('front')} "
                         f"clear={k.get('clear')} drawn={k.get('drawn')} drawnHidden={k.get('drawnHidden')}"
                         + (f"; {'; '.join(cause)}" if cause else "")))

    for e in ev:
        k = e["kind"]
        if k == "engine-fail":
            findings.append(("engine-fail", e["t"], e["text"]))
        elif k == "capture":
            findings.append(("capture", e["t"], e["text"]))
        elif k == "lockup" and e["text"].startswith("on"):
            # On the real lock screen the drawn cursor is under the lock window: only a prompt with the screen
            # unlocked can show both pointers (MB25).
            two = e["kv"].get("drawnCursorShown") == "1" and e["kv"].get("screenLocked") == "0"
            findings.append(("lockup", e["t"], ("TWO POINTERS: " if two else "") + e["text"]))
        elif k == "leak-flapping":
            findings.append(("leak", e["t"], "flapping: " + e["text"]))
        elif k == "clear-stall":
            findings.append(("clear-stall", e["t"], e["text"]))
        elif k == "stall":
            findings.append(("stall", e["t"], e["text"][:200]))
        elif k == "display":
            findings.append(("display", e["t"], e["text"]))

    summaries = [e for e in ev if e["kind"] == "summary"]
    tot = Counter()
    for s in summaries:
        for key, v in s["kv"].items():
            try:
                tot[key] = max(tot[key], int(v)) if key == "worstGapMs" else tot[key] + int(v)
            except ValueError:
                pass
    nil_total = tot.get("nilSamples", 0) + tot.get("nilReads", 0) + tot.get("nilReadBacks", 0)
    if nil_total > 20:
        findings.append(("nil-reads", summaries[-1]["t"], f"the cursor could not be read: {tot.get('nilSamples', 0)} samples, "
                         f"{tot.get('nilReads', 0)} poll reads, {tot.get('nilReadBacks', 0)} read-backs (MB32)"))
    if tot.get("blips"):
        findings.append(("blips", summaries[-1]["t"], f"{tot['blips']} one-sample glimpses of the real cursor over {tot.get('zoomedOwnCursorSamples', 0)} samples"))
    return launches, findings, tot


ORDER = ["crash", "leak", "engine-fail", "lockup", "capture", "clear-stall", "stall", "nil-reads", "blips", "no-scoreboard", "display"]
SERIOUS = ("crash", "leak", "engine-fail")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--days", type=float, default=7)
    ap.add_argument("--dir", default=os.path.expanduser("~/Library/Logs/Wind"))
    ap.add_argument("--json", action="store_true")
    a = ap.parse_args()
    events = read_health(a.dir)
    since = datetime.now() - timedelta(days=a.days)
    launches, findings, tot = analyse(events, since)
    logs = read_wind_logs(a.dir)
    rc = 1 if any(k in SERIOUS for k, _, _ in findings) else 0
    if a.json:
        print(json.dumps({"launches": len(launches), "findings": [{"kind": k, "t": t.isoformat(), "text": x} for k, t, x in findings],
                          "totals": tot, "logErrors": logs.get("error", [])}, indent=1, default=str))
        return rc
    if not events:
        print(f"No health log in {a.dir} (Wind older than 0.11.2, or never started).")
    else:
        first = events[0]["t"]
        print(f"Health log from {first:%Y-%m-%d %H:%M} to {events[-1]['t']:%Y-%m-%d %H:%M}; looking at the last {a.days:g} days.")
        print(f"{len(launches)} launches. Zoomed with Wind's own cursor: {tot.get('zoomedOwnCursorSamples', 0) / 10 / 60:.0f} min sampled.")
    by = defaultdict(list)
    for k, t, x in findings:
        by[k].append((t, x))
    if not findings:
        print("Nothing found: no leak, crash, engine failure, capture stop or long stall.")
    for k in ORDER:
        if k not in by:
            continue
        items = by[k]
        print(f"\n{k}: {len(items)}")
        for t, x in items[-15:]:
            print(f"  {t:%m-%d %H:%M:%S}  {x}")
        if len(items) > 15:
            print(f"  ... {len(items) - 15} earlier")
    errs = logs.get("error", [])
    if errs:
        print(f"\nERROR lines in the wind logs (last five launches): {len(errs)}")
        for f, l in errs[-10:]:
            print(f"  {f}: {l}")
    return rc


if __name__ == "__main__":
    sys.exit(main())
