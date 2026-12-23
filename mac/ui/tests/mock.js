// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// The Mac host, mocked for Playwright: bridge.js posts to window.__windMock when there is no
// window.webkit.messageHandlers.wind, and the host answers through window.__windReceive.
//
//   window.__msgs     every message the page posted, in order
//   window.__live     the config the mock host holds (strings, like SettingsWeb.values)
//   window.__mac      the macStatus the mock host reports
//   window.__refuse   keys the host refuses (answers configWriteFailed)
//   window.__hostSend(msg)  push a message to the page, as the host's evaluateJavaScript does
//   window.__upd      the answer to checkUpdate ({status, version, sizeMb, notes, canInstall}); none when unset
//   window.__dlPlan   what the host answers to downloadUpdate: [ [delayMs, msg], ... ] (updateProgress,
//                     updateReady, updateFailed), played in order; cancelDownload stops the rest and
//                     answers updateFailed {reason: 'cancelled'}
//   window.__install  the result the host answers to installUpdate (updateInstall); 'started' when unset
//
// opts.values  config overrides; opts.mac  macStatus overrides; opts.init  inject window.__windInit
// as the real host does (otherwise the first getSession asks with getConfig); 'update' adds openUpdate
// 'check' (the startup check), and opts.openUpdate any other value ('failed:<version>').
import { expect } from '@playwright/test';

export const MAC_OK = { accessibility: true, screenRecording: true, zoomShortcuts: [], loginItem: false, logLevel: 1 };

// Binds the specs work with. Since 2026-11-01 only Ctrl+scroll, Ctrl+Opt+arrows and Cmd+Esc are
// presets, so the specs give the other actions the binds they press and edit (like scripts/windtest.py).
export const BINDS = { zoomIn: 'mouse4,ctrl+opt+equal', zoomOut: 'mouse3,ctrl+opt+minus', quickZoom: 'ctrl+opt+z', inspect: 'ctrl+opt+i' };

export async function mockHost(page, opts = {}) {
  await page.addInitScript(({ values, mac, init, refuse, resume, openUpdate }) => {
    window.__msgs = [];
    window.__live = { ...values };
    window.__mac = { ...mac };
    window.__refuse = refuse || [];
    window.__hostSend = (msg) => window.__windReceive && window.__windReceive(msg);
    const send = (msg) => queueMicrotask(() => window.__hostSend(msg));
    if (init) window.__windInit = { values: { ...values }, runningModel: values.engine || 'zoom', mac: { ...mac }, resume: !!resume, openUpdate: openUpdate || (init === 'update' ? 'check' : '') };
    window.__windMock = (msg) => {
      window.__msgs.push(msg);
      if (msg.type === 'getConfig') send({ type: 'config', values: { ...window.__live }, runningModel: window.__live.engine || 'zoom' });
      else if (msg.type === 'setConfig') {
        if (window.__refuse.includes(msg.key)) send({ type: 'configWriteFailed', key: msg.key });
        else window.__live[msg.key] = msg.value;
      } else if (msg.type === 'getMacStatus') send({ type: 'macStatus', ...window.__mac });
      else if (msg.type === 'checkUpdate') setTimeout(() => window.__hostSend({ type: 'updateInfo', current: '0.9.3', ...(window.__upd || { status: 'none' }) }), 30);
      else if (msg.type === 'downloadUpdate') {
        let at = 0;
        window.__dlTimers = (window.__dlPlan || []).map(([ms, m]) => setTimeout(() => window.__hostSend(m), at += ms));
      } else if (msg.type === 'cancelDownload') {
        (window.__dlTimers || []).forEach(clearTimeout);
        send({ type: 'updateFailed', reason: 'cancelled' });
      } else if (msg.type === 'installUpdate') setTimeout(() => window.__hostSend({ type: 'updateInstall', result: window.__install || 'started' }), 30);
    };
  }, { values: { ...BINDS, ...(opts.values || {}) }, mac: { ...MAC_OK, ...(opts.mac || {}) }, init: opts.init === 'update' ? 'update' : !!(opts.init || opts.openUpdate),
       refuse: opts.refuse, resume: !!opts.resume, openUpdate: opts.openUpdate || '' });
}

// Messages of one type the page posted.
export const sent = (page, type) => page.evaluate((t) => window.__msgs.filter((m) => m.type === t), type);
// The last value setConfig wrote for a key (undefined when it never wrote it).
export const wrote = async (page, k) => (await sent(page, 'setConfig')).filter((m) => m.key === k).at(-1)?.value;
export const live = (page, k) => page.evaluate((key) => window.__live[key], k);
export const go = (page, g) => page.locator('.side .it[data-g="' + g + '"]').click();
export const row = (page, k) => page.locator('main [data-key="' + k + '"]');
export const css = (loc, prop) => loc.evaluate((el, p) => getComputedStyle(el).getPropertyValue(p), prop);

// Open Settings and wait until the config has loaded (the app is hidden until then).
export async function open(page, path = '/') {
  await page.goto(path);
  await expect(page.locator('.app:not(.pending)')).toBeVisible();
}

export async function advanced(page, on) {
  await go(page, 'prefs');
  const sw = row(page, 'showAdvanced').getByRole('switch');
  if (on) await sw.check({ force: true }); else await sw.uncheck({ force: true });
}

// The Mac page shortcut modifier: Cmd.
export const CMD = 'Meta';
