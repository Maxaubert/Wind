// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// Pure helpers for the session model (spec 2026-10-01): the live ini is the session, the active
// profile file is the saved state. No bridge, no DOM, so Playwright can import it directly.
import { groups, groupRows, bindKeys } from './settings-schema.js';
import { parseTray, serialiseList } from './tray/trayModel.js';

// Mirrors IsGlobalProfileKey (src/config/profiles.h): these are never part of a profile, so they never
// count as an unsaved change. tests/global-keys.nodetest.mjs pins the two lists together through
// tests/fixtures/global_keys.txt. uiHighResNoticeOff (#441) is the opt-out of the High resolution
// cursor notice. The five tray-menu keys are profile keys (2026-11-21), so editing the tray menu
// lights Save. Warmth, Brightness and Saturation are session-only: never saved, never unsaved, and
// back to their defaults at every Wind start.
export const GLOBAL_KEYS = new Set(['profile', 'onboarded', 'uiTheme', 'uiPalette', 'showAdvanced',
  'trayPinned', 'uiHighResNoticeOff', 'trayInProfiles', 'colorWarmPct', 'colorDimPct', 'colorSatPct']);

// Must match the core's shipped defaults (src/config/config.h): every keybind ships unbound except Quick
// zoom. Seeding anything else here would invent a binding the user never chose.
const KB_DEFAULTS = {
  zoomInButton: '0', zoomInVk: '0', zoomOutButton: '0', zoomOutVk: '0',
  zoomInButton2: '0', zoomOutButton2: '0', zoomInVk2: '0', zoomOutVk2: '0',
  zoomInMods: '0', zoomOutMods: '0', zoomInMods2: '0', zoomOutMods2: '0',
  hideCursorVk: '0', hideCursorMods: '0', quickZoomVk: '112', quickZoomMods: '0',
  panLeftVk: '0', panLeftMods: '0', panRightVk: '0', panRightMods: '0',
  panUpVk: '0', panUpMods: '0', panDownVk: '0', panDownMods: '0',
  cursorLockMods: '0', recenterMods: '0', fixedViewVk: '0', fixedViewMods: '0',
  panKeysOn: '1', hideCursorOn: '1', cursorLockOn: '1', fixedViewOn: '1',   // the extra-key switches (#318) ship on
};

// Defaults for every key the page shows. Applied to BOTH sides of the comparison, so a key the file
// does not mention reads the same as the default and never counts as a change.
function schemaDefaults() {
  // The tray-menu keys as an ini without them reads (TrayLayoutDefaults in src/config/profiles.cpp).
  const t = parseTray({});
  const d = { ...KB_DEFAULTS, trayPerf: '1', ...serialiseList('sliders', t.sliders), ...serialiseList('toggles', t.toggles) };
  for (const r of groups.flatMap(groupRows)) {
    if (r.key[0] !== '_' && r.def !== undefined) d[r.key] = r.def;
    for (const k of bindKeys(r)) if (!(k in d)) d[k] = '0';
  }
  return d;
}

// Issue #456: renderScaling replaced bilinear. An ini (or profile) without it reads the way the core
// migrates it (ParseConfig): bilinear=0 keeps Nearest, any other bilinear value xBR, and no bilinear
// either the Nearest default.
// A model the core does not know (the retired hybrid and magnify) runs Transform (ClampConfig), so
// it reads as transform here too, or the Engine select shows blank.
const MODELS = new Set(['render', 'transform']);
function migrate(m) {
  let out = m;
  if (m.renderScaling === undefined && m.bilinear !== undefined)
    out = { ...out, renderScaling: String(m.bilinear) === '0' ? '0' : '1' };
  if (m.model !== undefined && !MODELS.has(String(m.model).trim())) out = { ...out, model: 'transform' };
  return out;
}

// session: { values, saved } as the host reports them. Returns both maps with defaults filled in.
export function fill(session) {
  const d = schemaDefaults();
  return { values: { ...d, ...migrate(session.values || {}) },
           saved: { ...d, ...migrate(session.saved || session.values || {}) } };
}

// Same setting: identical trimmed text, or both plain numbers with the same value ("1.0" vs "1"),
// matching the host's SameIniValue so the page and the close guard agree.
function sameValue(a, b) {
  const x = String(a ?? '').trim(), y = String(b ?? '').trim();
  if (x === y) return true;
  if (x === '' || y === '') return false;
  const nx = Number(x), ny = Number(y);
  return Number.isFinite(nx) && Number.isFinite(ny) && nx === ny;
}

// Keys whose live value differs from the saved profile (global keys ignored; text or numeric equality).
export function changedKeys(values, saved) {
  const out = [];
  for (const k of Object.keys(values)) {
    if (GLOBAL_KEYS.has(k)) continue;
    if (!sameValue(values[k], saved[k])) out.push(k);
  }
  return out;
}
