// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// The updater's state, shared by the sidebar button and the panel (#650, #655), in both settings apps
// (Windows ui/, Mac mac/ui/). The host asks GitHub for
// the newest release (src/platform/update_check.*) and answers updateInfo. When Wind may install it itself
// (canInstall), Download fetches the installer in the panel (downloadUpdate -> updateProgress ->
// updateReady), and Restart to update runs it (installUpdate -> updateInstall): the admin prompt, then
// Setup closes Wind, installs and starts it again. Nothing restarts until the user asks. After that
// restart Wind just runs the new version; only when it did not install does WindTray open Settings with
// --update-failed (openUpdate 'failed:<version>' in the session).
// Without canInstall, Download opens the release page.
//
// The test switch (updateTest=1 in the ini, update.test) plays the same steps with a pretend release:
// nothing is downloaded, and Restart to update only restarts Wind.
//
// phase: 'none' | 'checking' | 'uptodate' | 'error' | 'available' | 'downloading' | 'ready' | 'starting'
//        | 'installing' | 'failed' | 'installfailed'
// Each app hands over its bridge once with useBridge({ post, onMessage, windowControl }) before it checks.
// Both hosts speak this protocol. Wind for Mac (mac/Sources/Wind/Updater.swift) downloads, checks and swaps
// the app bundle before updateReady; its installUpdate only quits and relaunches (docs: mac/docs/architecture.md).
const noop = () => {};
let bridge = { post: noop, onMessage: () => noop, windowControl: noop };
export function useBridge(b) { bridge = { ...bridge, ...b }; }

export const update = $state({
  phase: 'none', open: false, test: false, canInstall: false, version: '', sizeMb: 0, headline: '', notes: [],
  p: 0, got: 0, total: 0, reason: '', note: '',
});

const PRETEND = {
  version: '0.35.0', sizeMb: 14, headline: 'Programs get their own settings', canInstall: true,
  // kind: 'new' (flame), 'faster' (bolt), 'fixed' (wrench). The first 'new' item is the big one.
  notes: [
    { kind: 'new', title: 'Actions.', text: 'Your own settings for each program.' },
    { kind: 'new', text: 'An info card shows what a program changes.' },
    { kind: 'faster', text: 'Settings opens quicker.' },
    { kind: 'fixed', text: "The cursor stays above other apps' overlays." },
    { kind: 'fixed', text: "Removing a program needs a hold, so it can't happen by accident." },
  ],
};

// The phases in which there is an update to come back to: the sidebar button shows, and a new check
// only opens the panel again.
const PENDING = ['available', 'downloading', 'ready', 'starting', 'installing', 'failed', 'installfailed'];
export const hasUpdate = () => PENDING.includes(update.phase);

let timer = 0, wantOpen = false;
const notesOf = (m) => (m.notes || []).map((n) => ({ kind: n.kind, text: n.text }));

// Ask the host. open: show the panel with the answer (Check on the About page, or Settings opened by
// the startup check); otherwise only the sidebar button appears when there is an update.
export function check(open = true) {
  if (PENDING.includes(update.phase) && update.phase !== 'installfailed') { if (open) update.open = true; return; }
  wantOpen = open;
  update.phase = 'checking';
  if (open) update.open = true;
  bridge.post({ type: 'checkUpdate' });
}
// Settings opened after a restart to update that did not install `version`.
export function installFailed(version = '') {
  Object.assign(update, { phase: 'installfailed', open: true, version, notes: [] });
}

// The host's answer. status: available | none | error | test. Only the answer to a check still in
// progress counts: after Cancel, or once a second answer already came in, a late one is dropped.
export function answer(m) {
  if (update.phase !== 'checking') return;
  update.test = m.status === 'test';
  if (m.status === 'test') Object.assign(update, PRETEND, { phase: 'available' });
  else if (m.status === 'available') {
    const notes = notesOf(m);
    Object.assign(update, { phase: 'available', version: m.version, sizeMb: m.sizeMb || 0, notes, canInstall: !!m.canInstall,
                            headline: notes.find((n) => n.kind === 'new')?.text || 'A new version of Wind' });
  } else update.phase = m.status === 'none' ? 'uptodate' : 'error';
  Object.assign(update, { p: 0, got: 0, total: 0, reason: '', note: '' });
  if (wantOpen || update.phase === 'available') update.open = wantOpen || update.open;
  // An up-to-date or failed answer only shows when asked for; a later quiet check hides it again.
  if (!wantOpen && (update.phase === 'uptodate' || update.phase === 'error')) update.phase = 'none';
}

function onProgress(m) {
  if (update.phase !== 'downloading' || update.test) return;
  update.got = m.got; update.total = m.total;
  update.p = m.total > 0 ? Math.min(1, m.got / m.total) : 0;
}
function onReady(m) {
  if (update.phase !== 'downloading') return;
  Object.assign(update, { phase: 'ready', p: 1, note: '', version: m.version || update.version });
}
function onFailed(m) {
  if (update.phase !== 'downloading') return;
  if (m.reason === 'cancelled') { Object.assign(update, { phase: 'available', p: 0, got: 0 }); return; }
  if (m.reason === 'none') { Object.assign(update, { phase: 'uptodate', open: true }); return; }
  if (m.reason === 'manual') { update.canInstall = false; update.phase = 'available'; return; }
  Object.assign(update, { phase: 'failed', reason: m.reason || 'net', open: true });
}
function onInstall(m) {
  if (update.phase !== 'starting') return;
  if (m.result === 'started') { update.phase = 'installing'; return; }
  if (m.result === 'refused') Object.assign(update, { phase: 'ready', note: 'Windows did not allow the update. Nothing was changed.' });
  else Object.assign(update, { phase: 'failed', reason: m.result === 'mismatch' ? 'mismatch' : 'start', open: true });
}

let listening = false;
export function listen() {
  if (listening) return () => {};
  listening = true;
  const off = bridge.onMessage((m) => {
    if (!m) return;
    if (m.type === 'updateInfo') answer(m);
    else if (m.type === 'showUpdate') check(true);
    else if (m.type === 'updateProgress') onProgress(m);
    else if (m.type === 'updateReady') onReady(m);
    else if (m.type === 'updateFailed') onFailed(m);
    else if (m.type === 'updateInstall') onInstall(m);
  });
  return () => { off(); listening = false; };
}
export const show = () => { update.open = true; };
// Later, Close or Escape: the button stays in the sidebar while there is an update. Closing an answer
// with nothing to come back to clears it.
export const hide = () => {
  update.open = false; wantOpen = false;
  if (['uptodate', 'error', 'checking'].includes(update.phase)) update.phase = 'none';
};

// Download: in the panel when Wind may install it itself, else the release page (the host builds the
// link from the version, and the panel closes; the sidebar button stays).
export function download() {
  if (!update.canInstall) {
    bridge.post({ type: 'openRelease', version: update.version });
    update.open = false;
    return;
  }
  Object.assign(update, { phase: 'downloading', open: true, p: 0, got: 0, total: 0, reason: '', note: '' });
  if (update.test) return pretendDownload();
  bridge.post({ type: 'downloadUpdate' });
}
// Try again after a failed install: check again, so the newest installer is fetched.
export function retry() {
  if (update.phase === 'installfailed') { wantOpen = true; update.phase = 'checking'; bridge.post({ type: 'checkUpdate' }); return; }
  download();
}
export function cancelDownload() {
  if (update.phase !== 'downloading') return;
  if (update.test) { clearInterval(timer); Object.assign(update, { phase: 'available', p: 0, got: 0 }); return; }
  bridge.post({ type: 'cancelDownload' });
}
// Restart to update: the host runs the installer (one admin prompt). The test switch only restarts Wind.
export function install() {
  if (update.phase !== 'ready') return;
  if (update.test) {
    bridge.windowControl('restartWind');
    Object.assign(update, { phase: 'none', open: false, p: 0 });
    return;
  }
  Object.assign(update, { phase: 'starting', note: '' });
  bridge.post({ type: 'installUpdate' });
}

// The test switch's download: about three seconds, in the same steps as the real one.
function pretendDownload(ms = 3000) {
  clearInterval(timer);
  const total = update.sizeMb * 1024 * 1024, t0 = performance.now();
  timer = setInterval(() => {
    const p = Math.min(1, (performance.now() - t0) / ms);
    Object.assign(update, { p, got: Math.round(p * total), total });
    if (p >= 1) { clearInterval(timer); update.phase = 'ready'; }
  }, 50);
}
