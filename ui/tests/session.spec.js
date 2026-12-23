// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
import { test, expect } from '@playwright/test';
import { readFileSync } from 'node:fs';
import { fill } from '../src/session.js';

// Mock host: window.__live is the live ini.
// Every message the page posts lands in window.__msgs so tests can assert on order and content.
test.beforeEach(async ({ page }) => {
  await page.addInitScript(() => {
    window.__msgs = [];
    window.__live = { maxLevel: '12', zoomInVk: '33', zoomInButton: '2', model: 'transform', uiTheme: 'dark', ...(window.__liveExtra || {}) };
    const listeners = new Set();
    const send = (data) => listeners.forEach((fn) => fn({ data }));
    window.__hostSend = send;
    const cfg = () => ({ type: 'config', values: { ...window.__live },
                         ...(window.__running ? { runningModel: window.__running } : {}) });
    window.chrome = { webview: {
      addEventListener: (_e, fn) => listeners.add(fn),
      postMessage: (msg) => {
        window.__msgs.push(msg);
        if (msg.type === 'getConfig') send(cfg());
        else if (msg.type === 'setConfig') window.__live[msg.key] = msg.value;
        else if (msg.type === 'mpoState') send({ type: 'mpoState', disabled: false, bootKnown: true, atBoot: false });
      },
    } };
  });
});

const sent = (page, type) => page.evaluate((t) => window.__msgs.filter((m) => m.type === t), type);
const maxLevel = (page) => page.locator('[data-key="maxLevel"] input[type=range]');
const go = (page, g) => page.locator('.side .it[data-g="' + g + '"]').click();

test('session helpers: an unknown model (the retired hybrid and magnify) reads as transform, like the core', () => {
  for (const old of ['magnify', 'hybrid']) expect(fill({ model: old }).model).toBe('transform');
  expect(fill({ model: 'transform' }).model).toBe('transform');
  expect(fill({ model: 'render' }).model).toBe('render');
});

test('a key the ini does not mention reads as its default', () => {
  const v = fill({ maxLevel: '20' });
  expect([v.maxLevel, v.zoomInVk, v.actions]).toEqual(['20', '0', '']);
});

test('every change is written at once; there is no Save, and closing or quitting never asks', async ({ page }) => {
  await page.goto('/');
  await go(page, 'zoom');
  await maxLevel(page).fill('20');
  expect((await sent(page, 'setConfig')).some((m) => m.key === 'maxLevel' && m.value === '20')).toBe(true);
  await expect(page.getByRole('button', { name: /^(Save|Discard)$/ })).toHaveCount(0);
  await page.getByRole('button', { name: 'Close' }).click();
  await page.keyboard.press('Control+q');
  await expect(page.getByRole('dialog')).toHaveCount(0);
  expect(await sent(page, 'window')).toEqual([{ type: 'window', action: 'close' }, { type: 'window', action: 'quitWind' }]);
});

test('a recorded key is written at once', async ({ page }) => {
  await page.goto('/');
  await page.locator('[data-key="__zoomOut"] .kc.ghost').click();
  await page.keyboard.press('F2');
  expect(await page.evaluate(() => window.__live.zoomOutVk)).toBe('113');
});

test('session files contain no em-dash', () => {
  for (const f of ['../src/session.js', '../src/Settings.svelte', '../../ui-shared/src/prompts/Prompt.svelte', '../src/bridge.js'])
    expect(readFileSync(new URL(f, import.meta.url), 'utf8')).not.toContain(String.fromCharCode(0x2014));
});

test('engine change writes the ini, then Restart Wind relaunches; a failed relaunch reverts', async ({ page }) => {
  await page.goto('/');
  await go(page, 'prefs');
  await page.locator('[data-key="showAdvanced"]').getByRole('switch').check({ force: true });   // the engine row is advanced
  await go(page, 'zoom');
  await page.locator('[data-key="model"] select').selectOption('render');
  expect((await sent(page, 'setConfig')).some((m) => m.key === 'model' && m.value === 'render')).toBe(true);
  await page.getByRole('button', { name: 'Restart Wind' }).click();
  const types = await page.evaluate(() => window.__msgs.map((m) => m.type + ':' + (m.action || m.key || '')));
  expect(types.indexOf('setConfig:model')).toBeLessThan(types.indexOf('window:restartWind'));
  await page.evaluate(() => window.__hostSend({ type: 'restartFailed' }));
  await expect(page.getByRole('dialog', { name: "Couldn't restart Wind" })).toBeVisible();
  await page.getByRole('button', { name: 'Close' }).last().click();
  await expect(page.locator('[data-key="model"] select')).toHaveValue('transform');
  expect(await page.evaluate(() => window.__live.model)).toBe('transform');
});

test('a Wind with both engines up switches engine live: no Restart Wind button', async ({ page }) => {
  await page.addInitScript(() => { window.__running = 'live'; });
  await page.goto('/');
  await go(page, 'prefs');
  await page.locator('[data-key="showAdvanced"]').getByRole('switch').check({ force: true });   // the engine row is advanced
  await go(page, 'zoom');
  for (const m of ['render', 'transform']) {
    await page.locator('[data-key="model"] select').selectOption(m);
    expect(await page.evaluate(() => window.__live.model)).toBe(m);
    await expect(page.getByRole('button', { name: 'Restart Wind' })).toHaveCount(0);
  }
});

test('Smooth transform scaling applies live: no MPO registry write, no restart prompt (#369)', async ({ page }) => {
  await page.goto('/');
  await go(page, 'zoom');
  const sel = page.locator('[data-key="txSamplingMode"] select');
  await sel.selectOption('1');
  await page.getByRole('button', { name: 'Use Smooth' }).click();   // the experimental notice (#441)
  expect(await page.evaluate(() => window.__live.txSamplingMode)).toBe('1');
  await sel.selectOption('0');
  expect(await page.evaluate(() => window.__live.txSamplingMode)).toBe('0');
  expect(await sent(page, 'setMpoDisabled')).toHaveLength(0);
  await expect(page.getByRole('dialog', { name: 'Restart to finish' })).toHaveCount(0);
  await expect(page.locator('[data-key="txSamplingMode"]').getByText('Requires restart')).toHaveCount(0);
});

test('an ini from before renderScaling keeps Nearest when it had bilinear=0 (#456)', async ({ page }) => {
  await page.addInitScript(() => {
    window.__live.bilinear = '0';
    window.__live.model = 'render';   // the row shows for the render engine
  });
  await page.goto('/');
  await go(page, 'zoom');
  await expect(page.locator('[data-key="renderScaling"] select')).toHaveValue('0');
  await page.locator('[data-key="renderScaling"] select').selectOption('2');
  expect(await page.evaluate(() => window.__live.renderScaling)).toBe('2');
});

test('regaining focus re-reads the ini, so a tray or hand edit shows up (and only a real change does)', async ({ page }) => {
  await page.goto('/');
  await go(page, 'zoom');
  await expect(maxLevel(page)).toHaveValue('12');
  const before = (await sent(page, 'getConfig')).length;
  await page.evaluate(() => { window.__live.maxLevel = '25'; window.dispatchEvent(new Event('focus')); });
  await expect(maxLevel(page)).toHaveValue('25');
  expect((await sent(page, 'getConfig')).length).toBeGreaterThan(before);
});

test('a failed settings write re-reads the ini, so the page does not keep the value the ini refused', async ({ page }) => {
  await page.goto('/');
  await go(page, 'zoom');
  await maxLevel(page).fill('30');
  // The host kept the old value: undo the mock's write, then report the failure.
  await page.evaluate(() => { window.__live.maxLevel = '12'; window.__hostSend({ type: 'configWriteFailed', key: 'maxLevel' }); });
  await expect(maxLevel(page)).toHaveValue('12');
});

test('an unreadable ini is retried, never shown as all defaults', async ({ page }) => {
  await page.addInitScript(() => {
    const orig = window.chrome.webview.postMessage;
    let n = 0;
    window.chrome.webview.postMessage = (msg) => {
      if (msg.type === 'getConfig' && n++ < 2) { window.__msgs.push(msg); window.__hostSend({ type: 'configUnreadable' }); return; }
      orig(msg);
    };
  });
  await page.goto('/');
  await go(page, 'zoom');
  await expect(maxLevel(page)).toHaveValue('12');   // the real value, after two refused reads
  expect((await sent(page, 'getConfig')).length).toBe(3);
});
