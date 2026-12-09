// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';
import { checkKeyBind, checkWheelBind, checkClickBind, keyPairVerdict, findKeyClash } from '../src/lib/keybindRules.js';

// Plain node:test, no browser: run with `npm run test:rules` (CI runs it too).
// The UI mirror must agree with the C++ rules on every shared case (issue #285).
test('UI keybind rules match the shared case list', () => {
  const here = dirname(fileURLToPath(import.meta.url));
  const lines = readFileSync(join(here, '..', '..', 'tests', 'fixtures', 'keybind_cases.txt'), 'utf8').split(/\r?\n/);
  let n = 0;
  for (const line of lines) {
    if (!line || line.startsWith('#')) continue;
    const p = line.trim().split(/\s+/);
    let got;
    if (p[0] === 'key') got = checkKeyBind(parseInt(p[1], 16), Number(p[2]));
    else if (p[0] === 'wheel') got = checkWheelBind(Number(p[1]));
    else if (p[0] === 'click') got = checkClickBind(Number(p[1]), Number(p[2]));
    const want = p[p.length - 1];
    assert.equal(got, want, line);
    n++;
  }
  assert.ok(n > 90, `only ${n} cases read`);
});

// Key rows on one combo (#632, #628): the same pair cases as tests/test_shared_toggles.cpp.
test('UI key-pair rules match the shared case list', () => {
  const here = dirname(fileURLToPath(import.meta.url));
  const lines = readFileSync(join(here, '..', '..', 'tests', 'fixtures', 'key_share_cases.txt'), 'utf8').split(/\r?\n/);
  let n = 0;
  for (const line of lines) {
    if (!line || line.startsWith('#')) continue;
    const [a, va, ma, b, vb, mb, want] = line.trim().split(/\s+/);
    assert.equal(keyPairVerdict(a, parseInt(va, 16), Number(ma), b, parseInt(vb, 16), Number(mb)), want, line);
    n++;
  }
  assert.ok(n >= 20, `only ${n} cases read`);
});

test('findKeyClash: toggles share, other rows and switched-off rows', () => {
  const cfg = { hideCursorVk: '120', hideCursorMods: '0', hideCursorOn: '1', zoomInVk: '0', quickZoomVk: '120',
    quickZoomMods: '0', quickZoomHotkeyMode: '0', cursorLockOn: '1', fixedViewOn: '1' };
  assert.equal(findKeyClash(cfg, 'cursorLockVk', 120, 0), null);          // Inspect joins Hide on F9
  assert.equal(findKeyClash(cfg, 'cursorLockVk', 120, 1), null);          // Ctrl+F9 Inspect: Hide F9 is a hotkey, exact
  assert.equal(findKeyClash(cfg, 'zoomInVk', 120, 0), 'Hide pointer');
  assert.equal(findKeyClash({ ...cfg, hideCursorOn: '0' }, 'zoomInVk', 120, 0), null);   // switched off
  assert.equal(findKeyClash(cfg, 'fixedViewVk', 120, 0), null);           // quick zoom is in modifier mode
  assert.equal(findKeyClash({ ...cfg, quickZoomHotkeyMode: '1' }, 'fixedViewVk', 120, 0), 'Quick zoom');
  assert.equal(findKeyClash(cfg, 'hideCursorVk', 0x1B, 8), 'Quit Wind');
});
