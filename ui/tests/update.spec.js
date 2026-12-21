// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// The updater against the mock bridge (#650, #655): Check on the About page asks the host (checkUpdate)
// and shows its answer (updateInfo). A release Wind may install itself (canInstall) downloads in the
// panel (downloadUpdate -> updateProgress -> updateReady), then Restart to update asks the host to run
// Setup (installUpdate -> updateInstall). Nothing restarts by itself. Without canInstall, Download opens
// the release page. The test switch (status 'test') plays the steps without the host. After a restart
// to update, Settings opens on Updated or on "did not install" (openUpdate in the session).
import { test, expect } from '@playwright/test';

test.beforeEach(async ({ page }) => {
  await page.addInitScript(() => {
    window.__msgs = [];
    window.__live = { maxLevel: '12', model: 'transform' };
    const listeners = new Set();
    const send = (data) => listeners.forEach((fn) => fn({ data }));
    const MB = 1024 * 1024;
    window.chrome = { webview: {
      addEventListener: (_e, fn) => listeners.add(fn),
      postMessage: (msg) => {
        window.__msgs.push(msg);
        if (msg.type === 'getConfig') send({ type: 'config', values: { ...window.__live } });
        else if (msg.type === 'setConfig') window.__live[msg.key] = msg.value;
        else if (msg.type === 'checkUpdate') {
          const a = msg.after === 'updated' ? { status: 'updated', current: '0.35.0', notes: [{ kind: 'new', text: 'Wind updates itself.' }] }
                                            : { current: '0.34.0', ...(window.__upd || { status: 'test' }) };
          setTimeout(() => send({ type: 'updateInfo', ...a }), 30);
        } else if (msg.type === 'downloadUpdate' && !window.__holdDownload) {
          const total = 14 * MB;
          [0.25, 0.5, 1].forEach((f, i) => setTimeout(() => send({ type: 'updateProgress', got: Math.round(f * total), total }), 30 * (i + 1)));
          setTimeout(() => send(window.__dlFail ? { type: 'updateFailed', reason: window.__dlFail } : { type: 'updateReady', version: '0.36.1' }), 150);
        } else if (msg.type === 'cancelDownload') send({ type: 'updateFailed', reason: 'cancelled' });
        else if (msg.type === 'installUpdate') setTimeout(() => send({ type: 'updateInstall', result: window.__install || 'started' }), 30);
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
const sent = (page, type) => page.evaluate((t) => window.__msgs.filter((m) => m.type === t).length, type);
const findUpdate = async (page) => {
  await page.locator('.side .it[data-g="about"]').click();
  await page.locator('[data-key="__checkUpdate"]').getByRole('button').click();
};
const REAL = { status: 'available', version: '0.36.1', sizeMb: 14, canInstall: true,
  notes: [{ kind: 'fixed', text: 'A fix.' }, { kind: 'new', text: 'A thing.' }, { kind: 'faster', text: 'Quicker.' }] };

test('no update: no button in the sidebar', async ({ page }) => {
  await expect(pill(page)).toHaveCount(0);
});

test('Check finds the pretend update: the panel shows what is new with the three kinds counted', async ({ page }) => {
  await findUpdate(page);
  const dlg = page.getByRole('dialog', { name: 'Wind 0.35.0' });
  await expect(dlg).toBeVisible();
  await expect(dlg.locator('.tag')).toHaveText(['2 new', '1 faster', '2 fixed']);
  await expect(dlg.locator('.notes li')).toHaveCount(5);
  await dlg.getByRole('button', { name: 'Later' }).click();
  await expect(dlg).toHaveCount(0);
  await expect(pill(page)).toHaveText('Update to 0.35.0');            // Later keeps the button
  await pill(page).click();
  await expect(dlg).toBeVisible();
});

test('the test switch plays the download, then waits for Restart to update', async ({ page }) => {
  await findUpdate(page);
  await page.getByRole('dialog').getByRole('button', { name: 'Download' }).click();
  await expect(page.getByRole('dialog', { name: 'Downloading Wind 0.35.0' })).toBeVisible();
  await expect(pill(page)).toContainText('Downloading');
  const ready = page.getByRole('dialog', { name: 'Wind 0.35.0 is ready' });
  await expect(ready).toBeVisible({ timeout: 8000 });
  expect(await sent(page, 'downloadUpdate')).toBe(0);                  // pretend: the host downloads nothing
  await page.waitForTimeout(500);
  expect(await page.evaluate(() => window.__msgs.some((m) => m.action === 'restartWind'))).toBe(false);
  await ready.getByRole('button', { name: 'Later' }).click();
  await expect(pill(page)).toHaveText('Restart to update');
  await pill(page).click();
  await page.getByRole('dialog').getByRole('button', { name: 'Restart to update' }).click();
  expect(await page.evaluate(() => window.__msgs.some((m) => m.type === 'window' && m.action === 'restartWind'))).toBe(true);
  expect(await sent(page, 'installUpdate')).toBe(0);
});

test('search finds Check for updates', async ({ page }) => {
  await page.getByRole('searchbox', { name: 'Search settings' }).fill('update');
  await expect(page.locator('[data-key="__checkUpdate"]')).toBeVisible();
});

test('a real update: the version, size and notes come from the host', async ({ page }) => {
  await page.evaluate((u) => { window.__upd = u; }, REAL);
  await findUpdate(page);
  const dlg = page.getByRole('dialog', { name: 'Wind 0.36.1' });
  await expect(dlg.locator('.sub').first()).toHaveText('A thing.');     // the headline is the first new item
  await expect(dlg.locator('.tag')).toHaveText(['1 new', '1 faster', '1 fixed']);
  await expect(dlg.locator('.meta').first()).toContainText('14 MB');
  await expect(dlg).not.toContainText('release page');
});

test('Download fetches in the panel; Restart to update runs Setup only when asked', async ({ page }) => {
  await page.evaluate((u) => { window.__upd = u; }, REAL);
  await findUpdate(page);
  await page.getByRole('dialog').getByRole('button', { name: 'Download' }).click();
  expect(await sent(page, 'downloadUpdate')).toBe(1);
  const ready = page.getByRole('dialog', { name: 'Wind 0.36.1 is ready' });
  await expect(ready).toBeVisible();
  await page.waitForTimeout(300);
  expect(await sent(page, 'installUpdate')).toBe(0);                    // nothing starts by itself
  // The admin prompt answered No: still ready, and it says so.
  await page.evaluate(() => { window.__install = 'refused'; });
  await ready.getByRole('button', { name: 'Restart to update' }).click();
  await expect(ready).toContainText('Windows did not allow the update');
  // Yes: Setup runs, and the panel cannot be closed while it does.
  await page.evaluate(() => { window.__install = 'started'; });
  await ready.getByRole('button', { name: 'Restart to update' }).click();
  const busy = page.getByRole('dialog', { name: 'Updating Wind' });
  await expect(busy).toBeVisible();
  await page.keyboard.press('Escape');
  await expect(busy).toBeVisible();
  expect(await sent(page, 'installUpdate')).toBe(2);
});

test('the download shows its progress, and Cancel goes back to the update', async ({ page }) => {
  await page.evaluate((u) => { window.__upd = u; window.__holdDownload = true; }, REAL);
  await findUpdate(page);
  await page.getByRole('dialog').getByRole('button', { name: 'Download' }).click();
  const dlg = page.getByRole('dialog', { name: 'Downloading Wind 0.36.1' });
  await page.evaluate(() => window.__hostSend({ type: 'updateProgress', got: 3.5 * 1024 * 1024, total: 14 * 1024 * 1024 }));
  await expect(dlg.locator('.stat')).toHaveText(/Downloading\s*3\.5 of 14\.0 MB/);
  await expect(dlg.getByRole('progressbar')).toHaveAttribute('aria-valuenow', '25');
  await expect(pill(page)).toHaveText('Downloading 25%');
  await dlg.getByRole('button', { name: 'Cancel' }).click();
  expect(await sent(page, 'cancelDownload')).toBe(1);
  await expect(page.getByRole('dialog', { name: 'Wind 0.36.1' })).toBeVisible();
});

test('a download that does not match is not used; Try again downloads again', async ({ page }) => {
  await page.evaluate((u) => { window.__upd = u; window.__dlFail = 'mismatch'; }, REAL);
  await findUpdate(page);
  await page.getByRole('dialog').getByRole('button', { name: 'Download' }).click();
  const dlg = page.getByRole('dialog', { name: 'The download did not match' });
  await expect(dlg).toBeVisible();
  await expect(pill(page)).toHaveText('Update failed');
  await page.evaluate(() => { window.__dlFail = ''; });
  await dlg.getByRole('button', { name: 'Try again' }).click();
  await expect(page.getByRole('dialog', { name: 'Wind 0.36.1 is ready' })).toBeVisible();
  expect(await sent(page, 'downloadUpdate')).toBe(2);
});

test('a release Wind cannot install itself: Download opens its release page', async ({ page }) => {
  await page.evaluate((u) => { window.__upd = { ...u, canInstall: false }; }, REAL);
  await findUpdate(page);
  const dlg = page.getByRole('dialog', { name: 'Wind 0.36.1' });
  await expect(dlg).toContainText('Download opens the release page');
  await dlg.getByRole('button', { name: 'Download' }).click();
  expect(await page.evaluate(() => window.__msgs.filter((m) => m.type === 'openRelease'))).toEqual([{ type: 'openRelease', version: '0.36.1' }]);
  expect(await sent(page, 'downloadUpdate')).toBe(0);
  await expect(page.getByRole('dialog')).toHaveCount(0);
  await expect(pill(page)).toHaveText(/Update to 0\.36\.1/);                 // the sidebar button stays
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
  // Check again, then two answers: the first counts, the second (late) one is dropped mid-download.
  await page.locator('[data-key="__checkUpdate"]').getByRole('button').click();
  await page.evaluate(() => window.__hostSend({ type: 'updateInfo', status: 'test', current: '0.34.0' }));
  await page.getByRole('dialog').getByRole('button', { name: 'Download' }).click();
  await page.evaluate(() => window.__hostSend({ type: 'updateInfo', status: 'test', current: '0.34.0' }));
  await expect(page.getByRole('dialog', { name: 'Downloading Wind 0.35.0' })).toBeVisible();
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
  await go(page, { values: { maxLevel: '12' }, openUpdate: 'check' });
  await expect(page.getByRole('dialog', { name: 'Wind 0.35.0' })).toBeVisible();
});

test('opened by an older host (openUpdate true): the panel shows at once', async ({ page }) => {
  await go(page, { values: { maxLevel: '12' }, openUpdate: true });
  await expect(page.getByRole('dialog', { name: 'Wind 0.35.0' })).toBeVisible();
});

test('opened by a restart to update that worked: Updated, with this version\'s notes', async ({ page }) => {
  await go(page, { values: { maxLevel: '12' }, openUpdate: 'updated' });
  const dlg = page.getByRole('dialog', { name: 'Updated to 0.35.0' });
  await expect(dlg).toBeVisible();
  await expect(dlg.locator('.notes li')).toHaveText(['Wind updates itself.']);
  expect(await page.evaluate(() => window.__msgs.filter((m) => m.type === 'checkUpdate'))).toEqual([{ type: 'checkUpdate', after: 'updated' }]);
  await dlg.getByRole('button', { name: 'OK' }).click();
  await expect(page.getByRole('dialog')).toHaveCount(0);
  await expect(pill(page)).toHaveCount(0);
});

test('opened by a restart to update that did not install: it says so, Try again checks again', async ({ page }) => {
  await go(page, { values: { maxLevel: '12' }, openUpdate: 'failed:0.36.1' });
  const dlg = page.getByRole('dialog', { name: 'The update did not install' });
  await expect(dlg).toBeVisible();
  await expect(pill(page)).toHaveText('Update failed');
  await page.evaluate((u) => { window.__upd = u; }, REAL);
  await dlg.getByRole('button', { name: 'Try again' }).click();
  await expect(page.getByRole('dialog', { name: 'Wind 0.36.1' })).toBeVisible();
});

test('opened again from the tray: a second start while Settings is open shows the panel too', async ({ page }) => {
  await expect(pill(page)).toHaveCount(0);
  await page.evaluate(() => window.__hostSend({ type: 'showUpdate' }));
  await expect(page.getByRole('dialog', { name: 'Wind 0.35.0' })).toBeVisible();
});
