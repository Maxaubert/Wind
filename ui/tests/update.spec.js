// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// The updater against the mock bridge: Check on the About page asks the host (checkUpdate) and shows its
// answer (updateInfo): a real update, up to date, an error, or the pretend one (updateTest=1). The sidebar
// pill opens the What's new panel, Install plays the progress, and Restart asks the host to restart Wind.
// Wind never restarts by itself. Settings opened by the startup check (--update) shows the panel at once.
import { test, expect } from '@playwright/test';

test.beforeEach(async ({ page }) => {
  await page.addInitScript(() => {
    window.__msgs = [];
    window.__live = { maxLevel: '12', model: 'transform' };
    const listeners = new Set();
    const send = (data) => listeners.forEach((fn) => fn({ data }));
    window.chrome = { webview: {
      addEventListener: (_e, fn) => listeners.add(fn),
      postMessage: (msg) => {
        window.__msgs.push(msg);
        if (msg.type === 'getConfig') send({ type: 'config', values: { ...window.__live } });
        else if (msg.type === 'setConfig') window.__live[msg.key] = msg.value;
        else if (msg.type === 'checkUpdate') setTimeout(() => send({ type: 'updateInfo', current: '0.34.0', ...(window.__upd || { status: 'test' }) }), 30);
      },
    } };
    window.__hostSend = send;
  });
});
const go = async (page, init) => {
  if (init) await page.addInitScript((i) => { window.__windInit = i; }, init);
  await page.goto('/');
};
test.beforeEach(async ({ page }, info) => { if (!info.title.startsWith('opened by')) await go(page); });

const pill = (page) => page.locator('.side .upd');
const findUpdate = async (page) => {
  await page.locator('.side .it[data-g="about"]').click();
  await page.locator('[data-key="__checkUpdate"]').getByRole('button').click();
};

test('no update: no button in the sidebar', async ({ page }) => {
  await expect(pill(page)).toHaveCount(0);
});

test('Check finds the pretend update: the panel shows what is new with the three kinds counted', async ({ page }) => {
  await findUpdate(page);
  const dlg = page.getByRole('dialog', { name: 'Wind 0.35.0' });
  await expect(dlg).toBeVisible();
  await expect(dlg.locator('.tag')).toHaveText(['2 new', '1 faster', '2 fixed']);
  await expect(dlg.locator('.notes li')).toHaveCount(5);
  await dlg.getByRole('button', { name: 'Cancel' }).click();
  await expect(dlg).toHaveCount(0);
  await expect(pill(page)).toHaveText('Update to 0.35.0');            // Cancel keeps the button
  await pill(page).click();
  await expect(dlg).toBeVisible();
});

test('Install: progress through the three steps, then Later and Restart; nothing restarts by itself', async ({ page }) => {
  await findUpdate(page);
  await page.getByRole('dialog').getByRole('button', { name: 'Install' }).click();
  const dlg = page.getByRole('dialog', { name: 'Updating Wind' });
  await expect(dlg).toBeVisible();
  await expect(dlg.getByRole('progressbar')).toBeVisible();
  await expect(pill(page)).toContainText('Updating');
  await expect(dlg.locator('.stat')).toContainText('Downloading');
  const done = page.getByRole('dialog', { name: 'Update installed' });
  await expect(done).toBeVisible({ timeout: 8000 });
  await page.waitForTimeout(800);
  expect(await page.evaluate(() => window.__msgs.some((m) => m.action === 'restartWind'))).toBe(false);
  await done.getByRole('button', { name: 'Later' }).click();
  await expect(pill(page)).toHaveText('Restart to update');
  await pill(page).click();
  await page.getByRole('dialog').getByRole('button', { name: 'Restart' }).click();
  expect(await page.evaluate(() => window.__msgs.some((m) => m.type === 'window' && m.action === 'restartWind'))).toBe(true);
  await expect(pill(page)).toHaveCount(0);
});

test('Cancel stops the download; the panel cannot be closed by Escape while installing', async ({ page }) => {
  await findUpdate(page);
  await page.getByRole('dialog').getByRole('button', { name: 'Install' }).click();
  const dlg = page.getByRole('dialog', { name: 'Updating Wind' });
  await page.keyboard.press('Escape');
  await expect(dlg).toBeVisible();
  await dlg.getByRole('button', { name: 'Cancel' }).click();
  await expect(page.getByRole('dialog', { name: 'Wind 0.35.0' })).toBeVisible();
});

test('search finds Check for updates', async ({ page }) => {
  await page.getByRole('searchbox', { name: 'Search settings' }).fill('update');
  await expect(page.locator('[data-key="__checkUpdate"]')).toBeVisible();
});

test('a real update: the version, size and notes come from the host', async ({ page }) => {
  await page.evaluate(() => { window.__upd = { status: 'available', version: '0.36.1', sizeMb: 13.9,
    notes: [{ kind: 'fixed', text: 'A fix.' }, { kind: 'new', text: 'A thing.' }, { kind: 'faster', text: 'Quicker.' }] }; });
  await findUpdate(page);
  const dlg = page.getByRole('dialog', { name: 'Wind 0.36.1' });
  await expect(dlg.locator('.sub').first()).toHaveText('A thing.');     // the headline is the first new item
  await expect(dlg.locator('.tag')).toHaveText(['1 new', '1 faster', '1 fixed']);
  await expect(dlg.locator('.meta').first()).toContainText('13.9 MB');
  // Wind cannot install a real update by itself yet: Download opens its release page, no pretend install.
  await expect(dlg.getByRole('button', { name: 'Install' })).toHaveCount(0);
  await dlg.getByRole('button', { name: 'Download' }).click();
  expect(await page.evaluate(() => window.__msgs.filter((m) => m.type === 'openRelease'))).toEqual([{ type: 'openRelease', version: '0.36.1' }]);
  await expect(page.getByRole('dialog')).toHaveCount(0);
  await expect(pill(page)).toHaveText(/Update to 0\.36\.1/);                 // the sidebar button stays
});

test('Windows ignores the Mac host install: installable still offers Download, and the pretend install posts nothing', async ({ page }) => {
  await page.evaluate(() => { window.__upd = { status: 'available', version: '0.36.1', sizeMb: 13.9, installable: true, notes: [] }; });
  await findUpdate(page);
  const dlg = page.getByRole('dialog', { name: 'Wind 0.36.1' });
  await expect(dlg.getByRole('button', { name: 'Install' })).toHaveCount(0);
  await expect(dlg.getByRole('button', { name: 'Download' })).toBeVisible();
  await dlg.getByRole('button', { name: 'Later' }).click();
  // The pretend update (updateTest=1) still plays its own timer and restarts through restartWind.
  await page.evaluate(() => { window.__upd = { status: 'test' }; });
  await page.evaluate(() => window.__hostSend({ type: 'updateProgress', p: 0.5, step: 1 }));   // a Mac message: ignored
  await expect(page.getByRole('dialog')).toHaveCount(0);
  const msgs = await page.evaluate(() => window.__msgs.map((m) => m.type));
  expect(msgs.filter((t) => ['installUpdate', 'cancelUpdate', 'restartUpdate'].includes(t))).toEqual([]);
});

test('a late answer after Cancel keeps the panel closed and changes nothing', async ({ page }) => {
  await page.evaluate(() => { window.__hold = []; });
  await page.evaluate(() => {   // the host answers only when the test says so
    const post = window.chrome.webview.postMessage;
    window.chrome.webview.postMessage = (m) => { if (m.type === 'checkUpdate') { window.__msgs.push(m); window.__hold.push(m); } else post(m); };
  });
  await findUpdate(page);
  await expect(page.getByRole('dialog', { name: 'Checking for updates' })).toBeVisible();
  await page.getByRole('dialog').getByRole('button', { name: 'Cancel' }).click();
  await page.evaluate(() => window.__hostSend({ type: 'updateInfo', status: 'test', current: '0.34.0' }));
  await page.waitForTimeout(150);
  await expect(page.getByRole('dialog')).toHaveCount(0);
  await expect(pill(page)).toHaveCount(0);
  // Check again, then two answers: the first counts, the second (late) one is dropped mid-install.
  await page.locator('[data-key="__checkUpdate"]').getByRole('button').click();
  await page.evaluate(() => window.__hostSend({ type: 'updateInfo', status: 'test', current: '0.34.0' }));
  await page.getByRole('dialog').getByRole('button', { name: 'Install' }).click();
  await page.evaluate(() => window.__hostSend({ type: 'updateInfo', status: 'test', current: '0.34.0' }));
  await expect(page.getByRole('dialog', { name: 'Updating Wind' })).toBeVisible();
});

test('up to date and no answer: said in the panel, no sidebar button', async ({ page }) => {
  await page.evaluate(() => { window.__upd = { status: 'none' }; });
  await findUpdate(page);
  await expect(page.getByRole('dialog', { name: 'Wind is up to date' })).toBeVisible();
  await page.getByRole('button', { name: 'OK' }).click();
  await expect(pill(page)).toHaveCount(0);
  await page.evaluate(() => { window.__upd = { status: 'error' }; });
  await page.locator('[data-key="__checkUpdate"]').getByRole('button').click();
  await expect(page.getByRole('dialog', { name: 'Could not check for updates' })).toBeVisible();
  await page.evaluate(() => { window.__upd = { status: 'test' }; });
  await page.getByRole('button', { name: 'Try again' }).click();
  await expect(page.getByRole('dialog', { name: 'Wind 0.35.0' })).toBeVisible();
});

test('opened by the startup check: the panel shows at once', async ({ page }) => {
  await go(page, { values: { maxLevel: '12' }, openUpdate: true });
  await expect(page.getByRole('dialog', { name: 'Wind 0.35.0' })).toBeVisible();
});

test('opened again from the tray: a second start while Settings is open shows the panel too', async ({ page }) => {
  await expect(pill(page)).toHaveCount(0);
  await page.evaluate(() => window.__hostSend({ type: 'showUpdate' }));
  await expect(page.getByRole('dialog', { name: 'Wind 0.35.0' })).toBeVisible();
});
