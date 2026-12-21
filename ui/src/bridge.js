// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
const wv = window.chrome && window.chrome.webview;
const listeners = new Set();
if (wv) wv.addEventListener('message', e => listeners.forEach(fn => fn(e.data)));

export function onMessage(fn) { listeners.add(fn); return () => listeners.delete(fn); }
export function post(msg) {
  if (wv) wv.postMessage(msg);
  else if (window.__windMock) window.__windMock(msg);
}
// getSession() resolves { values, runningModel } (runningModel: the engine the live Wind process runs, ''
// when the host cannot tell). The first call after load is answered from window.__windInit (injected by
// the host before the page runs); it is consumed once, so later calls (and a reload) always ask the host.
const toSession = (m) => ({ values: m.values || {}, runningModel: m.runningModel || '', openUpdate: m.openUpdate === true ? 'check' : String(m.openUpdate || '') });
export function getSession() {
  const init = window.__windInit;
  if (init) {
    delete window.__windInit;
    return Promise.resolve(toSession(init));
  }
  return new Promise(resolve => {
    // configUnreadable: the host could not read the ini right now (another process is replacing it).
    // That is not an empty ini, so ask again instead of rendering every setting as its default.
    let tries = 0;
    const off = onMessage(m => {
      if (m && m.type === 'config') {
        off();
        resolve(toSession(m));
      } else if (m && m.type === 'configUnreadable') {
        if (++tries < 8) setTimeout(() => post({ type: 'getConfig' }), 250);
        else { off(); resolve(toSession({})); }
      }
    });
    post({ type: 'getConfig' });
  });
}
// About's star button: the host opens the repo in the default browser (a fixed URL, see main.cpp).
export function openRepo() { post({ type: 'openRepo' }); }
// Writes one key to the live ini at once; Wind picks it up within a moment.
export function setConfig(key, value) { post({ type: 'setConfig', key, value: String(value) }); }
// Launch mode: WindConfig.exe navigates to ...?mode=onboard for first-launch setup.
export function getMode() {
  return new URLSearchParams(location.search).get('mode') === 'onboard' ? 'onboard' : 'settings';
}
// Custom title bar buttons -> host runs ShowWindow(SW_MINIMIZE) / WM_CLOSE.
export function windowControl(action) { post({ type: 'window', action }); }
// "Edit config file" -> host opens magnifier.ini with the registered .ini handler (Notepad fallback).
export function openIni() { post({ type: 'openIni' }); }
// "Export diagnostics" -> host zips %LOCALAPPDATA%\Wind\logs to the Desktop and reveals it.
export function exportDiagnostics() { post({ type: 'exportDiagnostics' }); }
// Browse in "Add a program" -> host shows a file picker and replies with the bare exe NAME (not a path:
// the core matches on file name only). Resolves to '' when the user cancels.
export function pickExe() {
  return new Promise(resolve => {
    const off = onMessage(m => { if (m && m.type === 'exePicked') { off(); resolve(m.name || ''); } });
    post({ type: 'pickExe' });
  });
}
// The exe names of the programs that have a window open, sorted.
export function listPrograms() {
  return new Promise(resolve => {
    const off = onMessage(m => { if (m && m.type === 'programs') { off(); resolve(m.names || []); } });
    post({ type: 'listPrograms' });
  });
}
