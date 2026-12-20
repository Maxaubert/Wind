// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// The updater's state, shared by the sidebar button and the panel. This first version is the look and feel
// only: "Check for updates" on the About page finds a PRETEND update, and Install plays a pretend
// download and install. Nothing is downloaded or installed. The real check and install replace
// check() and install() later; the parts that draw it stay.
//
// phase: 'none' | 'available' | 'installing' | 'installed' | 'failed'
// step while installing: 0 downloading, 1 checking the download, 2 installing. p: 0..1 over all three.
import { windowControl } from '../bridge.js';

export const update = $state({ phase: 'none', open: false, version: '', sizeMb: 0, headline: '', notes: [], p: 0, step: 0 });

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

let timer = 0;
export function check() {
  if (update.phase !== 'none' && update.phase !== 'failed') { update.open = true; return; }
  Object.assign(update, PRETEND, { phase: 'available', open: true, p: 0, step: 0 });
}
export const show = () => { update.open = true; };
export const hide = () => { update.open = false; };   // Cancel or Later: the button stays in the sidebar

// The pretend install: about four seconds through the three steps. Cancel works until Installing starts.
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
  windowControl('restartWind');
  Object.assign(update, { phase: 'none', open: false, p: 0, step: 0 });
}
