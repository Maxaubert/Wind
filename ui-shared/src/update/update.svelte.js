// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// The updater's state, shared by the sidebar button and the panel, in both settings apps (Windows ui/, Mac
// mac/ui/). The check is real: the host asks GitHub for the newest release (Windows
// src/platform/update_check.*, Mac Sources/WindCore/UpdateCheck.swift) and answers updateInfo. A real update
// offers Download, which opens its release page (the host builds the link from the version). The install
// with progress and Restart is PRETEND and shows only for the Windows test switch: updateTest=1 in the ini
// makes the host answer "test" (update.test), and nothing is downloaded or installed. The Mac never answers "test".
//
// Each app hands over its bridge once with useBridge({ post, onMessage, windowControl }) before it checks.
//
// phase: 'none' | 'checking' | 'uptodate' | 'error' | 'available' | 'installing' | 'installed' | 'failed'
// step while installing: 0 downloading, 1 checking the download, 2 installing. p: 0..1 over all three.
const noop = () => {};
let bridge = { post: noop, onMessage: () => noop, windowControl: noop };
export function useBridge(b) { bridge = { ...bridge, ...b }; }

export const update = $state({ phase: 'none', open: false, test: false, version: '', sizeMb: 0, headline: '', notes: [], p: 0, step: 0 });

const PRETEND = {
  version: '0.35.0', sizeMb: 14, headline: 'Programs get their own settings',
  // kind: 'new' (flame), 'faster' (bolt), 'fixed' (wrench). The first 'new' item is the big one.
  notes: [
    { kind: 'new', title: 'Actions.', text: 'Your own settings for each program.' },
    { kind: 'new', text: 'An info card shows what a program changes.' },
    { kind: 'faster', text: 'Settings opens quicker.' },
    { kind: 'fixed', text: "The cursor stays above other apps' overlays." },
    { kind: 'fixed', text: "Removing a program needs a hold, so it can't happen by accident." },
  ],
};

let timer = 0, wantOpen = false;
// Ask the host. open: show the panel with the answer (Check on the About page, or Settings opened by
// the startup check); otherwise only the sidebar button appears when there is an update.
export function check(open = true) {
  if (['available', 'installing', 'installed'].includes(update.phase)) { if (open) update.open = true; return; }
  wantOpen = open;
  update.phase = 'checking';
  if (open) update.open = true;
  bridge.post({ type: 'checkUpdate' });
}
// The host's answer. status: available | none | error | test. Only the answer to a check still in
// progress counts: after Cancel, or once a second answer already came in, a late one is dropped.
export function answer(m) {
  if (update.phase !== 'checking') return;
  update.test = m.status === 'test';
  if (m.status === 'test') Object.assign(update, PRETEND, { phase: 'available' });
  else if (m.status === 'available') {
    const notes = (m.notes || []).map((n) => ({ kind: n.kind, text: n.text }));
    Object.assign(update, { phase: 'available', version: m.version, sizeMb: m.sizeMb || 0, notes,
                            headline: notes.find((n) => n.kind === 'new')?.text || 'A new version of Wind' });
  } else update.phase = m.status === 'none' ? 'uptodate' : 'error';
  update.p = 0; update.step = 0;
  if (wantOpen || update.phase === 'available') update.open = wantOpen || update.open;
  // An up-to-date or failed answer only shows when asked for; a later quiet check hides it again.
  if (!wantOpen && (update.phase === 'uptodate' || update.phase === 'error')) update.phase = 'none';
}
let listening = false;
export function listen() {
  if (listening) return () => {};
  listening = true;
  const off = bridge.onMessage((m) => {
    if (m && m.type === 'updateInfo') answer(m);
    else if (m && m.type === 'showUpdate') check(true);
  });
  return () => { off(); listening = false; };
}
export const show = () => { update.open = true; };
// Cancel or Later: the button stays in the sidebar. Closing an up-to-date or error answer clears it.
export const hide = () => { update.open = false; wantOpen = false; if (['uptodate', 'error', 'checking'].includes(update.phase)) update.phase = 'none'; };

// A real update: the release page opens in the browser, and the panel closes (the sidebar button stays).
export function download() {
  bridge.post({ type: 'openRelease', version: update.version });
  update.open = false;
}

// The pretend install (test switch only): about four seconds through the three steps. Cancel works until Installing starts.
export function install(ms = 4200) {
  clearInterval(timer);
  Object.assign(update, { phase: 'installing', open: true, p: 0, step: 0 });
  const t0 = performance.now();
  timer = setInterval(() => {
    const p = Math.min(1, (performance.now() - t0) / ms);
    update.p = p;
    update.step = p < 0.55 ? 0 : p < 0.75 ? 1 : 2;
    if (p >= 1) { clearInterval(timer); update.phase = 'installed'; }
  }, 50);
}
export function cancelInstall() {
  if (update.phase !== 'installing' || update.step >= 2) return;
  clearInterval(timer);
  Object.assign(update, { phase: 'available', p: 0, step: 0 });
}
// Restart: Wind restarts itself (the same command as the engine switch). The pretend update is then done.
export function restart() {
  bridge.windowControl('restartWind');
  Object.assign(update, { phase: 'none', open: false, p: 0, step: 0 });
}
