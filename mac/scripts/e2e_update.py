#!/usr/bin/env python3
# Copyright (c) 2026 Max Aubert. All rights reserved.
# Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
"""End-to-end check of the in-app updater (Sources/Wind/Updater.swift) in the test build, never touching
/Applications/Wind.app.

It builds build/test/Wind.app, copies it to a temporary install folder (build/e2e-update/Apps/Wind.app)
and runs it from there. Fake newer versions of that app (a higher version in Info.plist, signed again
with this Mac's Developer ID Application identity, zipped with ditto) are served by a local HTTP server
together with a release list in GitHub's format; the test-only command `updatefeed` points the update
check and the allowed download base at it (compiled only into test builds). The page is driven through
its real panel (About, Check, Download, Restart to update) offscreen. The page speaks the shared update
protocol (ui-shared/src/update/, as Windows): downloadUpdate -> updateProgress {got, total} -> updateReady or
updateFailed {reason}; installUpdate -> updateInstall {result}.

Checked: a release without the Developer ID marker opens the release page; ad hoc, tampered, Apple
Development, wrong-version, wrong-digest and wrong-team (`updateteam`) downloads are refused (mismatch, the
exact refusal in the log) with the app left as it was; a new version that does not start is rolled back by
the relaunch helper, the old one opened again, and its Settings says the update did not install; a good
download is checked and swapped in with real progress, Restart to update quits Wind and the helper opens the
new version from the same path, with the Accessibility grant kept and the old bundle removed.

Needs the Developer ID Application identity in the login keychain (scripts/build.sh signs with it). The
owner's installed Wind is quit for the run (two Winds fight over the event tap) and opened again after.
Exit 0 = every check passed."""
import base64, hashlib, http.server, json, os, plistlib, shutil, subprocess, sys, threading, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from windtest import D, ROOT, check, finish, kill_all_wind, take_screen

WORK = os.path.join(ROOT, "build", "e2e-update")
APPS = os.path.join(WORK, "Apps")
APP = os.path.join(APPS, "Wind.app")
SRV = os.path.join(WORK, "srv")
REPLY = os.path.join(D, "js.json")
STATE = os.path.join(D, "state.json")
LOG = os.path.expanduser("~/Library/Logs/Wind/test/wind.log")   # the test build's log (never the owner's)
KEEP = "--keep" in sys.argv


def run(*a, **kw):
    return subprocess.run(list(a), check=True, capture_output=True, text=True, **kw)


def identity(kind):
    out = subprocess.run(["security", "find-identity", "-v", "-p", "codesigning"], capture_output=True, text=True).stdout
    ids = [l.split('"')[1] for l in out.splitlines() if f'"{kind}: ' in l]
    team = [i for i in ids if "WV7BY8CUM8" in i]
    return (team or ids or [None])[0]


def version_of(app):
    with open(os.path.join(app, "Contents/Info.plist"), "rb") as f:
        return plistlib.load(f)["CFBundleShortVersionString"]


def make_variant(name, version, sign, plist_version=None, tamper=False, crasher=None):
    """A copy of the test build as `version`, signed with `sign` ("-" = ad hoc), zipped for the server."""
    d = os.path.join(WORK, "variants", name)
    shutil.rmtree(d, ignore_errors=True); os.makedirs(d)
    app = os.path.join(d, "Wind.app")
    run("ditto", os.path.join(ROOT, "build/test/Wind.app"), app)
    pl = os.path.join(app, "Contents/Info.plist")
    with open(pl, "rb") as f: info = plistlib.load(f)
    info["CFBundleShortVersionString"] = info["CFBundleVersion"] = plist_version or version
    with open(pl, "wb") as f: plistlib.dump(info, f)
    with open(os.path.join(app, "Contents/Resources/e2e-variant.txt"), "w") as f: f.write(name)
    if crasher: shutil.copy(crasher, os.path.join(app, "Contents/MacOS/Wind"))
    args = ["--force", "--options", "runtime", "--timestamp=none", "-s", sign]
    run("codesign", *args, os.path.join(app, "Contents/MacOS/WindGuard"))
    run("codesign", *args, app)
    if tamper:   # changed after signing: the seal no longer matches
        with open(os.path.join(app, "Contents/Resources/e2e-variant.txt"), "w") as f: f.write("changed after signing")
    zdir = os.path.join(SRV, name); os.makedirs(zdir, exist_ok=True)
    z = os.path.join(zdir, f"Wind-mac-{version}.zip")
    if os.path.exists(z): os.remove(z)
    run("ditto", "-c", "-k", "--keepParent", app, z)
    with open(z, "rb") as f: sha = hashlib.sha256(f.read()).hexdigest()
    return z, sha


def feed(name, version, base, zip_path, sha, marker=True, digest=True, url_path=None):
    """A GitHub release list with one Mac release, written to srv/<name>.json; returns its URL."""
    body = f"Wind for Mac {version}.\n\n## What's new\n\n- New: the e2e update ({name}).\n\nSHA-256 of Wind-mac-{version}.zip: `{sha}`\n"
    body += "<!-- wind-mac-signing: developer-id -->\n" if marker else "<!-- wind-mac-signing: adhoc -->\n"
    asset = {"name": f"Wind-mac-{version}.zip", "size": os.path.getsize(zip_path),
             "browser_download_url": base + (url_path or f"{name}/Wind-mac-{version}.zip")}
    if digest: asset["digest"] = "sha256:" + sha
    rel = [{"tag_name": f"mac-v{version}", "draft": False, "prerelease": False, "body": body, "assets": [asset]},
           {"tag_name": "v0.99.0", "draft": False, "prerelease": False, "body": "Windows", "assets": []}]
    with open(os.path.join(SRV, f"{name}.json"), "w") as f: json.dump(rel, f)
    return base + f"{name}.json"


class Handler(http.server.SimpleHTTPRequestHandler):
    """Serves srv/, and /redirect/<path> answers 302 to /<path> (GitHub sends assets through a redirect)."""
    def __init__(self, *a, **kw): super().__init__(*a, directory=SRV, **kw)
    def log_message(self, *a): pass
    def do_GET(self):
        if self.path.startswith("/redirect/"):
            self.send_response(302); self.send_header("Location", self.path[len("/redirect"):]); self.end_headers(); return
        super().do_GET()


def command(cmd):
    with open(os.path.join(D, "command"), "w") as f: f.write(cmd + "\n")


def state(timeout=6.0):
    """state.json from the running test build, or None when no Wind answers in time."""
    if os.path.exists(STATE): os.remove(STATE)
    command("state")
    t = time.time() + timeout
    while time.time() < t:
        if os.path.exists(STATE):
            try:
                with open(STATE) as f: return json.load(f)
            except json.JSONDecodeError: pass
        time.sleep(0.1)
    return None


def ctl(cmd):
    if os.path.exists(STATE): os.remove(STATE)
    command(cmd)
    t = time.time() + 6
    while time.time() < t and not os.path.exists(STATE): time.sleep(0.05)


def js(body, timeout=15.0):
    if os.path.exists(REPLY): os.remove(REPLY)
    ctl("settings js " + base64.b64encode(body.encode()).decode())
    t = time.time() + timeout
    while time.time() < t:
        if os.path.exists(REPLY):
            try:
                with open(REPLY) as f: r = json.load(f)
                if not r.get("ok"): raise RuntimeError("page error: " + str(r.get("error")))
                return json.loads(r["value"])
            except json.JSONDecodeError: pass
        time.sleep(0.05)
    # A hung main thread: keep a sample of the test build for the report.
    pids = subprocess.run(["pgrep", "-f", APP + "/Contents/MacOS/Wind$"], capture_output=True, text=True).stdout.split()
    if pids:
        subprocess.run(["sample", pids[0], "2", "-file", os.path.join(ROOT, "build", "e2e-update-hang.txt")], capture_output=True)
    raise RuntimeError("no reply from the page (sample in build/e2e-update-hang.txt)")


PAGE = r"""
const q = (s) => document.querySelector(s);
const wait = async (fn, ms) => { const t = Date.now() + ms; while (Date.now() < t) { const v = fn(); if (v) return v; await new Promise((r) => setTimeout(r, 100)); } return null; };
const dialog = () => q('[role=dialog]');
const title = () => dialog()?.querySelector('h2')?.textContent.trim() || '';
const buttons = () => [...(dialog()?.querySelectorAll('button') || [])].map((b) => b.textContent.trim());
const press = (name) => { const b = [...(dialog()?.querySelectorAll('button') || [])].find((x) => x.textContent.trim() === name); if (b) b.click(); return !!b; };
"""


def restart():
    """Restart to update in the panel. Wind quits at once, so the page may never answer: send it, do not wait."""
    command("settings js " + base64.b64encode((PAGE + "press('Restart to update'); return true;").encode()).decode())


def open_panel():
    """A fresh Settings page: About, Check; returns the update panel's title and buttons."""
    ctl("settings close"); time.sleep(0.4)
    ctl("settings"); time.sleep(1.0)
    return js(PAGE + r"""
await wait(() => q('.app:not(.pending)'), 8000);
// Every update message the host sends, for the progress checks.
if (!window.__updLog) { window.__updLog = []; const orig = window.__windReceive;
  window.__windReceive = (m) => { if (m && /^update/.test(m.type)) window.__updLog.push(m); orig(m); }; }
q('.side .it[data-g="about"]').click();
const btn = await wait(() => q('[data-key="__checkUpdate"] button'), 4000);
if (!btn) return { title: 'no Check button', buttons: [] };
btn.click();
await wait(() => /^Wind \d/.test(title()) || /up to date|Could not/.test(title()), 12000);
return { title: title(), buttons: buttons(), text: dialog()?.textContent || '' };
""", timeout=25)


def log_mark():
    return os.path.getsize(LOG) if os.path.exists(LOG) else 0


def log_since(mark):
    with open(LOG, errors="replace") as f:
        f.seek(mark)
        return f.read()


def download_and_wait():
    """Download pressed; returns the end panel (title, text, buttons) and the update messages seen: ready
    ("Wind <v> is ready") or a failure (Try again)."""
    js(PAGE + "return press('Download');")
    # The swap waits for macOS's check of the new bundle; for these unnotarized test builds that is an online
    # lookup that took 80 s once (2026-12-21). A notarized, stapled release has its ticket offline.
    t = time.time() + 240
    while time.time() < t:
        r = js(PAGE + "return { title: title(), text: dialog()?.textContent || '', buttons: buttons(), log: window.__updLog };")
        if r["title"].endswith(" is ready") or "Try again" in r["buttons"]: return r
        time.sleep(0.3)
    return r


def wait_for(fn, timeout):
    t = time.time() + timeout
    while time.time() < t:
        v = fn()
        if v: return v
        time.sleep(0.3)
    return None


def main():
    dev_id = identity("Developer ID Application")
    if not dev_id: sys.exit("no Developer ID Application identity in the keychain: the updater needs a signed build")
    apple_dev = identity("Apple Development")
    take_screen()
    print("building the test app...", flush=True)
    run(os.path.join(ROOT, "scripts/build.sh"), "test")
    shutil.rmtree(WORK, ignore_errors=True)
    os.makedirs(APPS); os.makedirs(SRV)
    run("ditto", os.path.join(ROOT, "build/test/Wind.app"), APP)
    cur = version_of(APP)
    ma, mi, pa = (int(x) for x in cur.split("."))
    new = f"{ma}.{mi}.{pa + 100}"

    # The variants. A crasher: a Wind.app whose main binary quits at once (the rollback case).
    crash_src = os.path.join(WORK, "crash.c")
    with open(crash_src, "w") as f: f.write("int main(void) { return 3; }\n")
    crasher = os.path.join(WORK, "crash")
    run("cc", "-o", crasher, crash_src)
    good, good_sha = make_variant("good", new, dev_id)
    adhoc, adhoc_sha = make_variant("adhoc", new, "-")
    tampered, tampered_sha = make_variant("tampered", new, dev_id, tamper=True)
    wrongver, wrongver_sha = make_variant("wrongversion", new, dev_id, plist_version=f"{ma}.{mi}.{pa + 101}")
    broken, broken_sha = make_variant("broken", new, dev_id, crasher=crasher)
    appdev = make_variant("appledev", new, apple_dev) if apple_dev else None

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{srv.server_address[1]}/"

    # The owner's Wind and config: quit for the run, everything put back after.
    owner_running = subprocess.run(["pgrep", "-f", "/Applications/Wind.app/Contents/MacOS/Wind"], capture_output=True).returncode == 0
    cfg = os.path.join(D, "config.json")
    with open(cfg) as f: own = f.read()
    flag = subprocess.run(["defaults", "read", "com.maxaubert.wind", "setupInProgress"], capture_output=True, text=True).stdout.strip()

    def restore():
        kill_all_wind()
        with open(cfg, "w") as f: f.write(own)
        for k in ("updateBackup", "updateBackupVersion"):
            subprocess.run(["defaults", "delete", "com.maxaubert.wind", k], capture_output=True)
        if flag == "1": subprocess.run(["defaults", "write", "com.maxaubert.wind", "setupInProgress", "-bool", "true"])
        srv.shutdown()
        if not KEEP: shutil.rmtree(WORK, ignore_errors=True)
        if owner_running: subprocess.run(["open", "-a", "/Applications/Wind.app"])

    try:
        kill_all_wind()
        c = json.loads(own); c["onboarded"] = True
        with open(cfg, "w") as f: json.dump(c, f, indent=2)
        subprocess.run(["defaults", "delete", "com.maxaubert.wind", "setupInProgress"], capture_output=True)
        subprocess.run(["open", "-n", APP]); time.sleep(2.5)
        s0 = state(10)
        check("the test build runs from the temporary install folder", bool(s0) and s0.get("bundle") == APP and s0.get("version") == cur,
              f"{s0 and s0.get('bundle')} {s0 and s0.get('version')}")
        if not s0: return
        ax0 = s0.get("axTrusted")
        ctl("settings offscreen on")

        def installs_here(p):
            return p["title"] == f"Wind {new}" and "Download" in p["buttons"] and "release page" not in p["text"]

        def case(name, url, expect_text, team=None):
            ctl(f"updatefeed {url} {base}")
            ctl(f"updateteam {team or 'off'}")
            p = open_panel()
            if not installs_here(p):
                check(f"{name}: Download installs in the panel (canInstall)", False, str(p)); return None
            mark = log_mark()
            r = download_and_wait()
            check(f"{name}: refused as not the published file", r["title"] == "The download was not used", r["title"])
            logged = log_since(mark)
            check(f"{name}: the log says why", "update: failed (mismatch)" in logged and expect_text in logged,
                  next((l for l in logged.splitlines() if "update: failed" in l), "no failure line"))
            check(f"{name}: Try again offered", "Try again" in r["buttons"], str(r["buttons"]))
            check(f"{name}: the app is unchanged", version_of(APP) == cur and not os.path.exists(os.path.join(APP, "Contents/Resources/e2e-variant.txt")))
            return r

        # Not installable (no Developer ID marker): Download opens the release page.
        ctl(f"updatefeed {feed('nomarker', new, base, good, good_sha, marker=False)} {base}")
        p = open_panel()
        check("no Developer ID marker: Download opens the release page", p["title"] == f"Wind {new}" and "Download" in p["buttons"]
              and "release page" in p["text"], str(p))

        case("ad hoc zip", feed("adhoc", new, base, adhoc, adhoc_sha), "not signed with a Developer ID")
        case("tampered zip", feed("tampered", new, base, tampered, tampered_sha), "signature is not valid")
        case("wrong version", feed("wrongversion", new, base, wrongver, wrongver_sha), f"not version {new}")
        case("wrong digest", feed("baddigest", new, base, good, "0" * 64, url_path=f"good/Wind-mac-{new}.zip"), "SHA-256 differs")
        case("wrong team", feed("wrongteam", new, base, good, good_sha, url_path=f"good/Wind-mac-{new}.zip"), "another developer", team="ABCDE12345")
        if appdev: case("Apple Development signature", feed("appledev", new, base, appdev[0], appdev[1]), "Developer ID")
        else: print("SKIP Apple Development signature (no such identity)")

        # The notes' SHA-256 line is enough when GitHub's digest is missing; a new version that does not
        # start is rolled back by the helper, and the old version opened again from the same path.
        ctl(f"updatefeed {feed('broken', new, base, broken, broken_sha, digest=False)} {base}")
        ctl("updateteam off")
        p = open_panel()
        r = download_and_wait() if installs_here(p) else {"title": str(p)}
        check("no digest: the notes' SHA-256 is used; a broken new version is swapped in", r["title"] == f"Wind {new} is ready", r["title"])
        old_pid = s0.get("pid")
        restart()
        gone = wait_for(lambda: subprocess.run(["kill", "-0", str(old_pid)], capture_output=True).returncode != 0, 15)
        check("Restart quits Wind through its normal quit", bool(gone))
        back = wait_for(lambda: (lambda s: s if s and s.get("pid") != old_pid else None)(state(2)), 45)
        check("rollback: the old version runs again from the same path", bool(back) and back.get("version") == cur and back.get("bundle") == APP
              and version_of(APP) == cur, f"{back and back.get('version')} {version_of(APP)}")
        check("rollback: the failed bundle is gone", not os.path.exists(APP + ".failed"))
        if not back: return
        ctl("settings offscreen on")
        # The relaunched old version opens Settings (offscreen in test builds) saying the update did not install.
        failed = None
        t = time.time() + 15
        while time.time() < t and not failed:
            try:
                f = js(PAGE + "await wait(() => q('.app:not(.pending)') && dialog(), 3000); return { title: title(), text: dialog()?.textContent || '', buttons: buttons() };", timeout=6)
                if f and f["title"]: failed = f
            except RuntimeError: time.sleep(0.5)
        check("rollback: Settings says the update did not install, with Try again", bool(failed) and failed["title"] == "The update did not install"
              and f"Wind {cur} is still installed" in failed["text"] and "Try again" in failed["buttons"], str(failed))
        pending = subprocess.run(["defaults", "read", "com.maxaubert.wind", "updatePending"], capture_output=True, text=True)
        check("rollback: updatePending was read once and removed", pending.returncode != 0, pending.stdout.strip())

        # The real thing, through GitHub's redirect.
        ctl(f"updatefeed {feed('good', new, base, good, good_sha, url_path=f'redirect/good/Wind-mac-{new}.zip')} {base}")
        p = open_panel()
        check("Developer ID release: Download installs in the panel (canInstall)", installs_here(p), str(p))
        r = download_and_wait()
        check("checked and swapped in: ready", r["title"] == f"Wind {new} is ready" and "Restart to update" in r["buttons"], r["title"])
        log = r.get("log") or []
        prog = [m for m in log if m["type"] == "updateProgress"]
        gots = [m["got"] for m in prog]
        size = os.path.getsize(good)
        check("real progress: bytes only grow, end at the zip's size, then ready",
              gots == sorted(gots) and bool(prog) and prog[-1]["got"] == prog[-1]["total"] == size
              and all(m["total"] == size for m in prog) and [m["type"] for m in log][-1] == "updateReady"
              and not any(m["type"] in ("updateInstalled", "updateFailed") for m in log), str([(m["type"], m.get("got")) for m in log][:12]))
        check("nothing restarts by itself", state(3) is not None and state(3).get("pid") == back.get("pid"))
        check("the new version is in place at the same path before the restart", version_of(APP) == new)
        run("codesign", "--verify", "--deep", "--strict", APP)
        backup = subprocess.run(["defaults", "read", "com.maxaubert.wind", "updateBackup"], capture_output=True, text=True).stdout.strip()
        check("the old version waits in the staging folder", os.path.exists(os.path.join(backup, "Wind.app")) and version_of(os.path.join(backup, "Wind.app")) == cur, backup)
        old_pid = back.get("pid")
        restart()
        gone = wait_for(lambda: subprocess.run(["kill", "-0", str(old_pid)], capture_output=True).returncode != 0, 15)
        check("Restart quits the old Wind", bool(gone))
        s2 = wait_for(lambda: (lambda s: s if s and s.get("pid") != old_pid else None)(state(2)), 30)
        check("the new version runs from the same path", bool(s2) and s2.get("version") == new and s2.get("bundle") == APP,
              f"{s2 and s2.get('version')} {s2 and s2.get('bundle')}")
        with open(os.path.join(APP, "Contents/Resources/e2e-variant.txt")) as f: variant = f.read()
        check("it is the served build", variant == "good", variant)
        check("Accessibility grant kept", bool(s2) and s2.get("axTrusted") == ax0, f"before {ax0}, after {s2 and s2.get('axTrusted')}")
        check("the helper removed the old version", bool(wait_for(lambda: not os.path.exists(backup), 10)), backup)
        guards = subprocess.run(["pgrep", "-f", APP + "/Contents/MacOS/WindGuard"], capture_output=True, text=True).stdout.split()
        check("one WindGuard runs (the new one)", len(guards) == 1, str(guards))
    finally:
        restore()


if __name__ == "__main__":
    main()
    finish()
