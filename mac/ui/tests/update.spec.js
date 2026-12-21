// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// The update check on the Mac (as Windows #650, the shared ui-shared/src/update/): Check for updates on the
// About page asks the host (checkUpdate) and shows its answer (updateInfo): a newer mac-v release with its
// What's new and Download, up to date, or an error. The sidebar pill reopens the panel. Download asks the
// host to open the release page (openRelease with the version only); nothing installs. Settings opened by
// the startup check (openUpdate in the injected state) and a pushed showUpdate show the panel at once.
import { test, expect } from '@playwright/test';
import { mockHost, open, go, row, sent } from './mock.js';
import { readFileSync } from 'node:fs';
const BUILT = readFileSync(new URL('../../VERSION', import.meta.url), 'utf8').trim();

const AVAILABLE = { status: 'available', version: '0.10.0', sizeMb: 2, notes: [
  { kind: 'new', text: 'Wind tells you when there is a new version.' },
  { kind: 'faster', text: 'Settings opens quicker.' },
  { kind: 'fixed', text: 'A zoom key no longer gets stuck.' },
] };
const pill = (page) => page.locator('.side .upd');
const answer = (page, upd) => page.evaluate((u) => { window.__upd = u; }, upd);
const check = async (page) => { await go(page, 'about'); await row(page, '__checkUpdate').getByRole('button', { name: 'Check' }).click(); };

test('About offers Check for updates; no pill until there is an update', async ({ page }) => {
  await mockHost(page);
  await open(page);
  await expect(pill(page)).toHaveCount(0);
  await go(page, 'about');
  await expect(row(page, '__checkUpdate')).toContainText('Check for updates');
  expect(await sent(page, 'checkUpdate')).toHaveLength(0);   // the page never checks by itself
});

test('a newer release: What is new with its kinds counted, Download opens the release page, the pill stays', async ({ page }) => {
  await mockHost(page);
  await open(page);
  await answer(page, AVAILABLE);
  await check(page);
  const dlg = page.getByRole('dialog', { name: 'Wind 0.10.0' });
  await expect(dlg).toBeVisible();
  await expect(dlg.locator('.sub').first()).toHaveText('Wind tells you when there is a new version.');
  await expect(dlg.locator('.tag')).toHaveText(['1 new', '1 faster', '1 fixed']);
  await expect(dlg.locator('.notes li')).toHaveCount(3);
  await expect(dlg).toContainText(`From ${BUILT}`);   // the build's own version (mac/VERSION)
  await expect(dlg).toContainText('Wind-mac-0.10.0.zip');
  await expect(dlg.getByRole('button', { name: 'Install' })).toHaveCount(0);   // never installs by itself
  await dlg.getByRole('button', { name: 'Download' }).click();
  expect(await sent(page, 'openRelease')).toEqual([{ type: 'openRelease', version: '0.10.0' }]);
  await expect(dlg).toHaveCount(0);
  await expect(pill(page)).toHaveText('Update to 0.10.0');
  await pill(page).click();
  await expect(dlg).toBeVisible();
  await dlg.getByRole('button', { name: 'Later' }).click();
  await expect(dlg).toHaveCount(0);
  await expect(pill(page)).toBeVisible();
});

test('up to date: says so, OK closes, no pill', async ({ page }) => {
  await mockHost(page);
  await open(page);
  await answer(page, { status: 'none' });
  await check(page);
  const dlg = page.getByRole('dialog', { name: 'Wind is up to date' });
  await expect(dlg).toBeVisible();
  await dlg.getByRole('button', { name: 'OK' }).click();
  await expect(dlg).toHaveCount(0);
  await expect(pill(page)).toHaveCount(0);
});

test('no answer: an error with Try again, which asks again', async ({ page }) => {
  await mockHost(page);
  await open(page);
  await answer(page, { status: 'error' });
  await check(page);
  const dlg = page.getByRole('dialog', { name: 'Could not check for updates' });
  await expect(dlg).toBeVisible();
  await answer(page, AVAILABLE);
  await dlg.getByRole('button', { name: 'Try again' }).click();
  await expect(page.getByRole('dialog', { name: 'Wind 0.10.0' })).toBeVisible();
  expect(await sent(page, 'checkUpdate')).toHaveLength(2);
});

test('opened by the startup check: the panel shows at once', async ({ page }) => {
  await mockHost(page, { init: 'update' });
  await page.addInitScript((u) => { window.__upd = u; }, AVAILABLE);
  await open(page);
  await expect(page.getByRole('dialog', { name: 'Wind 0.10.0' })).toBeVisible();
});

test('a pushed showUpdate (Settings already open) checks and shows the panel', async ({ page }) => {
  await mockHost(page);
  await open(page);
  await answer(page, AVAILABLE);
  await page.evaluate(() => window.__hostSend({ type: 'showUpdate' }));
  await expect(page.getByRole('dialog', { name: 'Wind 0.10.0' })).toBeVisible();
});

test('search finds Check for updates', async ({ page }) => {
  await mockHost(page);
  await open(page);
  await page.locator('.side .search input').fill("what's new");
  await expect(page.locator('main [data-key="__checkUpdate"]')).toBeVisible();
});
