// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// The updater's look and feel against the mock bridge: Check in Preferences finds a pretend update, the
// sidebar pill opens the What's new panel, Install plays the progress, and Restart asks the host to restart
// Wind. Wind never restarts by itself.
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
      },
    } };
  });
  await page.goto('/');
});

const pill = (page) => page.locator('.side .upd');
const findUpdate = async (page) => {
  await page.locator('.side .it[data-g="prefs"]').click();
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
