// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// Pure helpers for the settings map. No bridge, no DOM, so Playwright can import it directly.
import { groups, groupRows, bindKeys } from './settings-schema.js';
import { parseTray, serialiseList } from './tray/trayModel.js';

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

// Defaults for every key the page shows; a key the ini does not mention reads as its default.
function schemaDefaults() {
  // The tray-menu keys as an ini without them reads (ParseTrayLayout in src/tray/tray_items.cpp).
  const t = parseTray({});
  const d = { ...KB_DEFAULTS, actions: '', trayPerf: '1', ...serialiseList('sliders', t.sliders), ...serialiseList('toggles', t.toggles) };
  for (const r of groups.flatMap(groupRows)) {
    if (r.key[0] !== '_' && r.def !== undefined) d[r.key] = r.def;
    for (const k of bindKeys(r)) if (!(k in d)) d[k] = '0';
  }
  return d;
}

// Issue #456: renderScaling replaced bilinear. An ini without it reads the way the core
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

// The ini values the host reports, with defaults filled in.
export const fill = (values) => ({ ...schemaDefaults(), ...migrate(values || {}) });
