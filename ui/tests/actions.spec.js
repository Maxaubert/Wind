// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// Actions (0.34.0): programs with their own settings. The pure rule model, then the list and a program's
// page against the mock bridge: own value, follow the normal setting, reset, keybind rows, remove.
import { test, expect } from '@playwright/test';
import { parseActions, writeActions, ruleGroups, ownCount, withOwn, withoutOwn } from '../src/actions/actionsModel.js';

test.beforeEach(async ({ page }) => {
  await page.addInitScript(() => {
    window.__msgs = [];
    window.__live = { maxLevel: '12', zoomInVk: '33', model: 'transform', hideCursorVk: '119', ...(window.__cfgExtra || {}) };
    const listeners = new Set();
    const send = (data) => listeners.forEach((fn) => fn({ data }));
    window.__fire = send;
    window.chrome = { webview: {
      addEventListener: (_e, fn) => listeners.add(fn),
      postMessage: (msg) => {
        window.__msgs.push(msg);
        if (msg.type === 'getConfig') {
          if (window.__slow) { const old = window.__slow; window.__slow = null; setTimeout(() => send({ type: 'config', values: old }), 60); }
          else send({ type: 'config', values: { ...window.__live } });
        }
        else if (msg.type === 'setConfig') window.__live[msg.key] = msg.value;
        else if (msg.type === 'pickExe') send({ type: 'exePicked', name: window.__pick ?? 'RDR2.exe' });
        else if (msg.type === 'listPrograms') send({ type: 'programs', names: ['ChatGPT.exe', 'zen.exe'] });
      },
    } };
  });
});

const key = (page, k) => page.locator('[data-key="' + k + '"]');
const actions = (page) => page.evaluate(() => window.__live.actions);
const open = async (page, value) => {
  if (value !== undefined) await page.addInitScript((v) => { window.__live.actions = v; }, value);
  await page.goto('/');
  await page.locator('.side .it[data-g="actions"]').click();
};
const openProgram = async (page, value, name) => {
  await open(page, value);
  await page.getByRole('button', { name: new RegExp('^Settings for ' + name) }).click();
  await expect(page.locator('h1')).toHaveText(name);
};

test('model: round trip, malformed rules skipped', () => {
  const text = 'a.exe:front:on:maxLevel=5,model=render|b.exe:running:off:';
  expect(writeActions(parseActions(text))).toBe(text);
  expect(parseActions('nope|:front:on:|x.exe:sometimes:on:|ok.exe:front:on:junk,maxLevel=3')).toEqual(
    [{ exe: 'ok.exe', when: 'front', on: true, set: { maxLevel: '3' } }]);
  expect(parseActions(undefined)).toEqual([]);
});

test('model: a keybind row stores and resets all its keys together, and counts once', () => {
  const row = ruleGroups[0].cards.flatMap((c) => c.rows).find((r) => r.key === '__hideCursor');
  const r = withOwn({ exe: 'a.exe', when: 'front', on: true, set: {} }, row, { hideCursorVk: '120' }, { hideCursorVk: '119', hideCursorMods: '3', hideCursorOn: '1' });
  expect(r.set).toEqual({ hideCursorVk: '120', hideCursorMods: '3', hideCursorOn: '1' });
  expect(ownCount(r)).toBe(1);
  expect(withoutOwn(r, row).set).toEqual({});
});

test('Browse: coming back from the picker does not undo the program it adds', async ({ page }) => {
  await open(page);
  // The host as it really runs: the window gets focus back first (a re-read starts), then the picked
  // name arrives, then the re-read answers with the settings from before the pick.
  await page.evaluate(() => {
    const post = window.chrome.webview.postMessage;
    window.chrome.webview.postMessage = (msg) => {
      if (msg.type !== 'pickExe') return post(msg);
      window.__msgs.push(msg);
      window.__slow = { ...window.__live };
      window.dispatchEvent(new Event('focus'));
      setTimeout(() => window.__fire({ type: 'exePicked', name: 'Skydive.exe' }), 10);
    };
  });
  await key(page, '__addProgram').getByRole('button').click();
  await page.getByRole('dialog', { name: 'Add a program' }).getByRole('button', { name: 'Browse...' }).click();
  await expect(page.locator('h1')).toHaveText('Skydive.exe');
  await page.waitForTimeout(300);   // the stale answer arrives after 60 ms
  await expect(page.locator('h1')).toHaveText('Skydive.exe');
  await page.getByRole('button', { name: 'All programs' }).click();
  await expect(page.getByRole('button', { name: /^Settings for Skydive\.exe/ })).toBeVisible();
  expect(await actions(page)).toBe('Skydive.exe:front:on:');
});

test('Browse: a cancel or a file that is not a program keeps the panel open with the list', async ({ page }) => {
  await open(page);
  await key(page, '__addProgram').getByRole('button').click();
  const dlg = page.getByRole('dialog', { name: 'Add a program' });
  await page.evaluate(() => { window.__pick = ''; });
  await dlg.getByRole('button', { name: 'Browse...' }).click();
  await expect(dlg).toBeVisible();
  await page.evaluate(() => { window.__pick = 'notes.txt'; });
  await dlg.getByRole('button', { name: 'Browse...' }).click();
  await expect(dlg.getByRole('status')).toContainText('not a program');
  await page.evaluate(() => { window.__pick = 'Skydive.exe'; });
  await dlg.getByRole('button', { name: 'Browse...' }).click();
  await expect(page.locator('h1')).toHaveText('Skydive.exe');
  expect(await actions(page)).toBe('Skydive.exe:front:on:');
});

test('adding a program: the open programs, Browse, and the same program is never added twice', async ({ page }) => {
  await open(page);
  const add = key(page, '__addProgram').getByRole('button');
  await add.click();
  const dlg = page.getByRole('dialog', { name: 'Add a program' });
  await dlg.getByRole('button', { name: 'ChatGPT.exe' }).click();
  await expect(page.locator('h1')).toHaveText('ChatGPT.exe');
  expect(await actions(page)).toBe('ChatGPT.exe:front:on:');
  await page.getByRole('button', { name: 'All programs' }).click();
  await add.click();
  await dlg.getByRole('button', { name: 'Browse...' }).click();
  await expect(page.locator('h1')).toHaveText('RDR2.exe');
  await page.getByRole('button', { name: 'All programs' }).click();
  await add.click();
  await dlg.getByRole('button', { name: 'ChatGPT.exe' }).click();
  expect(await actions(page)).toBe('ChatGPT.exe:front:on:|RDR2.exe:front:on:');
});

test('a program page has every row of Hotkeys, Zoom and View, advanced ones too', async ({ page }) => {
  await openProgram(page, 'a.exe:front:on:', 'a.exe');
  await expect(page.locator('main h2')).toHaveText(['This program only', 'Hotkeys', 'Zoom', 'View']);
  for (const k of ['__zoomIn', '__pan', 'maxLevel', 'smoothZoomAccel', 'model', 'txNativeCursor', 'trackCaret', 'appMouseLocked', 'appShareKeys', 'appAnchor'])
    await expect(key(page, k), k).toBeVisible();
  await expect(page.getByRole('button', { name: /^Reset / })).toHaveCount(0);
  await expect(page.getByRole('button', { name: /^Remove( program| a\.exe)?$/ })).toHaveCount(0);   // remove and on/off live in the list only
  await expect(page.getByRole('switch', { name: 'Active' })).toHaveCount(0);
});

test('a changed row is the program\'s own, also when equal to the normal one, until reset', async ({ page }) => {
  await openProgram(page, 'a.exe:front:on:', 'a.exe');
  const lvl = key(page, 'maxLevel').locator('input[type=range]');
  await lvl.fill('20');
  await lvl.fill('12');   // the normal value: still its own
  expect(await actions(page)).toBe('a.exe:front:on:maxLevel=12');
  expect(await page.evaluate(() => window.__live.maxLevel)).toBe('12');
  // The normal setting moves: the own value stays, an untouched row follows.
  await page.evaluate(() => { window.__live.maxLevel = '25'; window.__live.zoomInSpeed = '3'; window.dispatchEvent(new Event('focus')); });
  await expect(key(page, 'zoomInSpeed').locator('input[type=range]')).toHaveValue('3');
  await expect(lvl).toHaveValue('12');
  await key(page, 'maxLevel').getByRole('button', { name: 'Reset Max zoom to the normal setting' }).click();
  await expect(lvl).toHaveValue('25');
  await expect(lvl).toBeFocused();
  await expect(key(page, 'maxLevel').locator('.rst')).toHaveCount(0);
  expect(await actions(page)).toBe('a.exe:front:on:');
});

test('the engine is per program: it never touches the normal one and needs no restart', async ({ page }) => {
  await openProgram(page, 'a.exe:running:on:', 'a.exe');
  await expect(key(page, 'appMouseLocked')).toHaveCount(0);   // in front only
  await key(page, 'model').locator('select').selectOption('render');
  expect(await actions(page)).toBe('a.exe:running:on:model=render');
  expect(await page.evaluate(() => window.__live.model)).toBe('transform');
  await expect(page.getByRole('button', { name: 'Restart Wind' })).toHaveCount(0);
  await expect(key(page, 'renderScaling')).toBeVisible();   // the rows follow the program's own engine
});

test('recording a key: Escape leaves a following row following, a key makes it the program\'s own', async ({ page }) => {
  await openProgram(page, 'a.exe:front:on:', 'a.exe');
  const row = key(page, '__hideCursor');
  await row.locator('.kchg').click();
  await page.keyboard.press('Escape');
  expect(await actions(page)).toBe('a.exe:front:on:');
  await row.locator('.kchg').click();
  await page.keyboard.press('F9');
  expect(parseActions(await actions(page))[0].set.hideCursorVk).toBe('120');
  expect(await page.evaluate(() => window.__live.hideCursorVk)).toBe('119');
  await row.locator('.rst').click();
  expect(await actions(page)).toBe('a.exe:front:on:');
  await expect(row.locator('.kb .kc')).toHaveText(['F8']);
});

test('Smooth scaling asks first on a program page too', async ({ page }) => {
  await openProgram(page, 'a.exe:front:on:', 'a.exe');
  await key(page, 'txSamplingMode').locator('select').selectOption('1');
  expect(await actions(page)).toBe('a.exe:front:on:');
  await page.getByRole('button', { name: 'Use Smooth' }).click();
  expect(await actions(page)).toBe('a.exe:front:on:txSamplingMode=1');
});

test('the program switches show the reset icon too, on or off, until reset', async ({ page }) => {
  await openProgram(page, 'a.exe:front:on:', 'a.exe');
  const row = key(page, 'appMouseLocked'), sw = row.getByRole('switch');
  await expect(row.locator('.rst')).toHaveCount(0);
  await sw.check({ force: true });
  await expect(row.locator('.rst')).toBeVisible();
  expect(await actions(page)).toBe('a.exe:front:on:appMouseLocked=1');
  await sw.uncheck({ force: true });
  await expect(row.locator('.rst')).toBeVisible();
  expect(await actions(page)).toBe('a.exe:front:on:appMouseLocked=0');
  await row.getByRole('button', { name: 'Reset Mouse-locked game to the normal setting' }).click();
  await expect(row.locator('.rst')).toHaveCount(0);
  expect(await actions(page)).toBe('a.exe:front:on:');
});

test('the list: the switch and the trash do not open the page, remove asks first', async ({ page }) => {
  await open(page, 'a.exe:front:on:maxLevel=5|b.exe:running:on:');
  const rows = page.locator('.tlist .trow');
  await expect(rows.locator('.d')).toHaveText(['In front, 1 own setting', 'Running, no own settings yet']);
  await rows.first().getByRole('switch').uncheck({ force: true });
  await expect(page.locator('h1')).toHaveText('Actions');
  expect(await actions(page)).toBe('a.exe:front:off:maxLevel=5|b.exe:running:on:');
  await page.getByRole('button', { name: 'Remove b.exe' }).click();
  await page.getByRole('dialog').getByRole('button', { name: 'Cancel' }).click();
  await expect(rows).toHaveCount(2);
  await page.getByRole('button', { name: 'Remove b.exe' }).click();
  await page.getByRole('dialog').getByRole('button', { name: 'Remove' }).click();
  await expect(rows).toHaveCount(1);
  expect(await actions(page)).toBe('a.exe:front:off:maxLevel=5');
});

test('the list by keyboard: Enter opens, Space on the switch and trash acts there only, the grip reorders', async ({ page }) => {
  await open(page, 'a.exe:front:on:|b.exe:front:on:');
  await page.getByRole('switch', { name: 'Use the settings for a.exe' }).focus();
  await page.keyboard.press('Space');
  expect(await actions(page)).toBe('a.exe:front:off:|b.exe:front:on:');
  await page.getByRole('button', { name: 'Remove a.exe' }).focus();
  await page.keyboard.press('Space');
  await expect(page.getByRole('dialog', { name: 'Remove program' })).toBeVisible();
  await page.keyboard.press('Escape');
  await expect(page.locator('.trow.picked')).toHaveCount(0);
  await expect(page.locator('h1')).toHaveText('Actions');
  await page.getByRole('button', { name: /^Reorder b\.exe/ }).focus();
  for (const k of ['Space', 'ArrowUp', 'Space']) await page.keyboard.press(k);
  await expect.poll(() => actions(page)).toBe('b.exe:front:on:|a.exe:front:off:');
  await page.getByRole('button', { name: /^Settings for b\.exe/ }).focus();
  await page.keyboard.press('Enter');
  await expect(page.locator('h1')).toHaveText('b.exe');
});

test('a program with a running rule can get an in-front rule too', async ({ page }) => {
  await open(page, 'ChatGPT.exe:running:on:model=render');
  await key(page, '__addProgram').getByRole('button').click();
  await page.getByRole('dialog').getByRole('button', { name: 'ChatGPT.exe' }).click();
  expect(await actions(page)).toBe('ChatGPT.exe:running:on:model=render|ChatGPT.exe:front:on:');
  await expect(key(page, '__when').locator('select')).toHaveValue('front');
});

test('dragging a program up changes the order', async ({ page }) => {
  await open(page, 'a.exe:front:on:|b.exe:front:on:|c.exe:front:on:');
  const ic = (i) => page.locator('.tlist .trow').nth(i).locator('.ic').first();
  const a = await ic(2).boundingBox(), b = await ic(0).boundingBox();
  await page.mouse.move(a.x + 8, a.y + 10);
  await page.mouse.down();
  await page.mouse.move(a.x + 8, a.y + 2, { steps: 3 });
  await page.mouse.move(b.x + 8, b.y + 4, { steps: 12 });
  await page.mouse.up();
  await expect.poll(() => actions(page)).toBe('c.exe:front:on:|a.exe:front:on:|b.exe:front:on:');
  await expect(page.locator('h1')).toHaveText('Actions');
});

for (const [w, h] of [[420, 700], [820, 560], [1280, 900]]) {
  test(`list, page and dialog fit at ${w}x${h}`, async ({ page }, info) => {
    await page.setViewportSize({ width: w, height: h });
    await open(page, 'AVeryLongProgramNameThatGoesOnAndOn.Desktop.Client.exe:front:on:maxLevel=5,trackCaret=0|b.exe:running:on:');
    const fits = () => page.locator('main.main').evaluate((m) => m.scrollWidth <= m.clientWidth);
    expect(await fits()).toBe(true);
    const gap = await page.evaluate(() => document.querySelector('main .card').getBoundingClientRect().top - document.querySelector('main .banner').getBoundingClientRect().bottom);
    expect(gap).toBeGreaterThan(12);   // the first card never touches the band
    await page.screenshot({ path: info.outputPath('list.png') });
    await page.locator('.tlist .open').first().click();
    await expect(page.locator('main h2').first()).toBeVisible();
    expect(await fits()).toBe(true);
    await page.screenshot({ path: info.outputPath('page.png') });
    await key(page, 'maxLevel').scrollIntoViewIfNeeded();
    await page.screenshot({ path: info.outputPath('own.png') });
    await page.getByRole('button', { name: 'All programs' }).click();
    await key(page, '__addProgram').getByRole('button').click();
    const box = await page.getByRole('dialog').boundingBox();
    expect(box.x >= 0 && box.y >= 0 && box.x + box.width <= w && box.y + box.height <= h).toBe(true);
    await page.locator('.wnd').evaluate((w) => Promise.all(w.getAnimations({ subtree: true }).map((a) => a.finished)));
    await page.screenshot({ path: info.outputPath('add.png') });
  });
}
