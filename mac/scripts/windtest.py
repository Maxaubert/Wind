# Copyright (c) 2026 Max Aubert. All rights reserved.
# Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
"""Shared helpers for Wind's end-to-end scripts: relaunch Wind with its test command channel,
send commands, read state, edit the config, and record checks."""
import atexit, json, os, subprocess, sys, time

D = os.path.expanduser("~/Library/Application Support/Wind")
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
fails = []

_lock = None

def take_screen():
    """Only one test run may drive the screen and the virtual mouse at a time (two at once fought over
    Wind and the pointer and both reported nonsense, 2026-10-31)."""
    global _lock
    if _lock: return                           # this run already holds it
    import fcntl
    # One lock for the whole machine (worktrees have their own build/), and runs queue for it.
    _lock = open(os.path.expanduser("~/Library/Caches/windtest-screen.lock"), "w")
    try:
        fcntl.flock(_lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        print("another Wind test run is using the screen; waiting for it", flush=True)
        fcntl.flock(_lock, fcntl.LOCK_EX)

def relaunch_with_channel(direct=False, extra=None, app=None):
    """The command channel exists only in test builds: build build/test/Wind.app, run it instead of
    the installed Wind, and bring the installed one back on exit. `app`: run that test build instead
    (no build; an A/B copy of another commit, scripts/perf_bench.py --app). WIND_APP=path does the same
    for any suite."""
    app = app or os.environ.get("WIND_APP")
    os.makedirs(os.path.join(ROOT, "build"), exist_ok=True)
    take_screen()
    # WIND_ENGINE=draw runs any suite on the draw engine (started directly: no permission prompt).
    if os.environ.get("WIND_ENGINE"):
        extra = dict(extra or {}, engine=os.environ["WIND_ENGINE"]); direct = True
    # Suites that name no engine run macOS zoom (Transform, the default again since 2026-11-02).
    extra = {"engine": "zoom", **(extra or {})}
    # Transform's defaults since 2026-11-01 are Wind's cursor and no pointer speed-up; the suites were
    # built on the system cursor with the speed-up on and set either one where they test it.
    extra = {"cursor": "system", "keepPointerSpeed": True, **extra}
    if os.environ.get("WIND_CURSOR"):              # WIND_CURSOR=wind: Wind's own cursor
        extra = dict(extra or {}, cursor=os.environ["WIND_CURSOR"])
    if os.environ.get("WIND_SCALING"):             # WIND_SCALING=1: Render scaling (renderScaling) xBR
        extra = dict(extra or {}, renderScaling=int(os.environ["WIND_SCALING"]))
    if not app:
        subprocess.run([os.path.join(ROOT, "scripts/build.sh"), "test"], check=True, stdout=subprocess.DEVNULL)
    app = app or os.path.join(ROOT, "build/test/Wind.app")
    kill_all_wind()
    # Checks assume Wind's defaults for the feel settings, not the owner's own (a slowed zoom made the
    # zoom checks fail): run on defaults, and put the owner's config file back exactly on exit.
    cfg = os.path.join(D, "config.json")
    # A run killed before its exit handler leaves the test config behind: the owner's own config is
    # kept in a backup until a run ends cleanly, and put back first if one is found.
    bak = os.path.join(D, "config.owner-backup.json")
    if os.path.exists(bak):
        os.replace(bak, cfg)
    with open(cfg) as f: own = f.read()
    with open(bak, "w") as f: f.write(own)
    c = json.loads(own)
    for k in TEST_DEFAULTS_DROP: c.pop(k, None)
    # Past the first-run setup: without it Wind opens the setup window at launch (AppDelegate.needsSetup).
    c.update({"onboarded": True, **TEST_BINDS, **(extra or {})})
    with open(cfg, "w") as f: json.dump(c, f, indent=2)
    if direct:
        # Started from this shell so it inherits the terminal's permissions (Screen Recording for
        # the draw engine) instead of prompting for its own. Render's overlay stays capturable
        # (WIND_DRAW_CAPTURABLE=1): the ground-truth tools read the zoomed screen through it. Shipped, it is
        # left out of other apps' captures; scripts/e2e_draw.py checks that with `drawshare hidden`.
        env = dict(os.environ); env.setdefault("WIND_DRAW_CAPTURABLE", "1")
        subprocess.Popen([os.path.join(app, "Contents/MacOS/Wind")], env=env,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    else:
        subprocess.run(["open", "-n", app])
    time.sleep(2.0)
    def restore():
        kill_all_wind()
        with open(cfg, "w") as f: f.write(own)
        if os.path.exists(bak): os.remove(bak)
        subprocess.run(["open", "-a", "/Applications/Wind.app"])
    atexit.register(restore)

# Feel settings the checks expect at their defaults (removed from the config while tests run).
TEST_DEFAULTS_DROP = ["zoomInSpeed", "zoomOutSpeed", "wheelZoomSpeed", "smoothZoom", "smoothZoomAccel",
                      "smoothZoomRamp", "zoomEaseOutMs", "keepPointerSpeed", "fullPointerSpeed", "panSmoothMs", "slowPrecision",
                      "mouseAlign", "lockTracking", "cursorSensitivity", "hidePointerWhileTracking", "logLevel",
                      "engine", "handover", "slowPanGlide", "cursor", "renderScaling",
                      "wheelZoomMods", "wheelZoomMods2", "panLeft", "panRight", "panUp", "panDown", "hideCursor", "anchor", "quit"]
# The binds the checks press. Since 2026-11-01 most actions have no preset, so the tests set their own
# (the owner's own setup may have changed them too).
TEST_BINDS = {"zoomIn": ["mouse4", "ctrl+opt+equal"], "zoomOut": ["mouse3", "ctrl+opt+minus"],
              "quickZoom": ["ctrl+opt+z"], "inspect": ["ctrl+opt+i"]}

def kill_all_wind():
    """Every Wind (installed or test build) must be gone before another starts: a test copy whose
    main thread hung ignores SIGTERM (its handler runs on main) and survived a night next to the
    installed one. SIGTERM first, then SIGKILL."""
    subprocess.run(["pkill", "-x", "Wind"]); time.sleep(0.8)
    if subprocess.run(["pgrep", "-x", "Wind"], capture_output=True).returncode == 0:
        subprocess.run(["pkill", "-9", "-x", "Wind"]); time.sleep(0.5)

def ctl(cmd, wait=0.0):
    p = os.path.join(D, "state.json")
    if os.path.exists(p): os.remove(p)
    with open(os.path.join(D, "command"), "w") as f: f.write(cmd + "\n")
    for _ in range(60):
        if os.path.exists(p):
            try:
                with open(p) as f: s = json.load(f)
                break
            except json.JSONDecodeError: pass
        time.sleep(0.05)
    else:
        sys.exit("Wind did not answer: is it installed and does it have the Accessibility grant?")
    if wait: time.sleep(wait); return ctl("state")
    return s

def set_config(**kw):
    p = os.path.join(D, "config.json")
    with open(p) as f: c = json.load(f)
    saved = {k: c.get(k) for k in kw}
    c.update(kw)
    # Restoring a key that was absent must remove it, not write null (a null broke config parsing).
    for k, v in kw.items():
        if v is None: c.pop(k, None)
    with open(p, "w") as f: json.dump(c, f, indent=2)
    time.sleep(0.5)
    return saved

def check(name, ok, detail=""):
    print(("PASS " if ok else "FAIL ") + name + (f"  ({detail})" if detail else ""))
    if not ok: fails.append(name)

def finish():
    print("all checks passed" if not fails else f"{len(fails)} failed: {', '.join(fails)}")
    sys.exit(1 if fails else 0)

def screen_locked():
    """True while the login window is in front (nothing can take focus then)."""
    import ctypes as C
    CG = C.CDLL("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics")
    CF = C.CDLL("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation")
    CG.CGSessionCopyCurrentDictionary.restype = C.c_void_p
    CF.CFCopyDescription.restype = C.c_void_p; CF.CFCopyDescription.argtypes = [C.c_void_p]
    CF.CFStringGetCString.argtypes = [C.c_void_p, C.c_char_p, C.c_long, C.c_uint32]
    b = C.create_string_buffer(8000)
    CF.CFStringGetCString(CF.CFCopyDescription(CG.CGSessionCopyCurrentDictionary()), b, 8000, 0x08000100)
    return "CGSSessionScreenIsLocked = 1" in b.value.decode()

def assert_zoom_live():
    """The display must be awake: asleep, Wind's display link stops and the compositor zoom stays at
    1x while Wind thinks it is zoomed, so pointer checks pass without testing anything (2026-10-30).
    Keep it awake for unattended runs with `caffeinate -d`."""
    for _ in range(4):                       # the first zoom after a launch can take a moment
        ctl("level 1"); time.sleep(0.3); ctl("level 3"); time.sleep(0.8)
        s = ctl("state")
        if s.get("sky") and abs(s["sky"]["scale"] - 3) < 0.01: break
    else:
        sys.exit("the zoom is not running (display asleep?): run with `caffeinate -d` and the display on")
    ctl("level 1"); time.sleep(0.3)


def screen_size():
    """The main display in points (W, H), from Wind's test state. Tests derive every place and view
    size from it: the owner's screens are not all 1920 x 1080 (a MacBook is 1736 x 1133)."""
    w, h = ctl("state")["screen"]
    return w, h
