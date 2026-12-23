// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// The update check on the Mac (as Windows #650, the shared ui-shared/src/update/): Check for updates on the
// About page asks the host (checkUpdate) and shows its answer (updateInfo): a newer mac-v release with its
// What's new and Download, up to date, or an error. The sidebar pill reopens the panel. Download asks the
// host to open the release page (openRelease with the version only); nothing installs. Settings opened by
// the startup check (openUpdate in the injected state) and a pushed showUpdate show the panel at once.
// A Developer ID release the host can install (canInstall) speaks Windows' protocol: Download asks the host
// (downloadUpdate), which answers updateProgress {got, total}, then updateReady (checked and swapped in) or
// updateFailed {reason}; cancelDownload stops it; Restart to update asks for the relaunch (installUpdate ->
// updateInstall). After a relaunch that put the old version back, Settings opens on "did not install".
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
  await expect(dlg).toContainText('Download opens the release page');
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

const INSTALLABLE = { ...AVAILABLE, canInstall: true };
const plan = (page, p) => page.evaluate((x) => { window.__dlPlan = x; }, p);
const MB = 1024 * 1024;
const PROGRESS = [
  [20, { type: 'updateProgress', got: 0, total: 2 * MB }],
  [100, { type: 'updateProgress', got: 0.4 * MB, total: 2 * MB }],
  [1500, { type: 'updateProgress', got: 2 * MB, total: 2 * MB }],
];

test('canInstall: Download runs the host download with its real progress, then Restart to update asks the host', async ({ page }) => {
  await mockHost(page);
  await open(page);
  await answer(page, INSTALLABLE);
  await plan(page, [...PROGRESS, [1500, { type: 'updateReady', version: '0.10.0' }]]);
  await check(page);
  const dlg = page.getByRole('dialog', { name: 'Wind 0.10.0' });
  await expect(dlg).not.toContainText('release page');
  await dlg.getByRole('button', { name: 'Download' }).click();
  expect(await sent(page, 'downloadUpdate')).toEqual([{ type: 'downloadUpdate' }]);
  expect(await sent(page, 'openRelease')).toEqual([]);
  const busy = page.getByRole('dialog', { name: 'Downloading Wind 0.10.0' });
  await expect(busy.getByRole('progressbar')).toHaveAttribute('aria-valuenow', '20');
  await expect(busy).toContainText('0.4 of 2.0 MB');
  await expect(pill(page)).toHaveText('Downloading 20%');
  await expect(busy).toContainText('Checking the download');
  const ready = page.getByRole('dialog', { name: 'Wind 0.10.0 is ready' });
  await expect(ready).toBeVisible();
  // The Mac's own words: no Windows admin prompt, no Setup.
  await expect(ready).toContainText('Restart to update opens it now');
  await expect(ready).not.toContainText('Windows');
  await expect(pill(page)).toHaveText('Restart to update');
  expect(await sent(page, 'installUpdate')).toEqual([]);   // nothing restarts by itself
  await ready.getByRole('button', { name: 'Restart to update' }).click();
  expect(await sent(page, 'installUpdate')).toEqual([{ type: 'installUpdate' }]);
  const going = page.getByRole('dialog', { name: 'Updating Wind' });
  await expect(going).toContainText('Wind quits and opens 0.10.0.');
  expect(await sent(page, 'window')).toEqual([]);   // not the test switch's restartWind
});

test('canInstall: Cancel while downloading tells the host and drops its late progress', async ({ page }) => {
  await mockHost(page);
  await open(page);
  await answer(page, INSTALLABLE);
  await plan(page, [[20, { type: 'updateProgress', got: 0.2 * MB, total: 2 * MB }], [1500, { type: 'updateProgress', got: MB, total: 2 * MB }]]);
  await check(page);
  await page.getByRole('dialog', { name: 'Wind 0.10.0' }).getByRole('button', { name: 'Download' }).click();
  const busy = page.getByRole('dialog', { name: 'Downloading Wind 0.10.0' });
  await expect(busy.getByRole('progressbar')).toHaveAttribute('aria-valuenow', '10');
  await busy.getByRole('button', { name: 'Cancel' }).click();
  expect(await sent(page, 'cancelDownload')).toHaveLength(1);
  await expect(page.getByRole('dialog', { name: 'Wind 0.10.0' })).toBeVisible();
  // A progress message already on its way when Cancel was pressed must not bring the download back.
  await page.evaluate((mb) => window.__hostSend({ type: 'updateProgress', got: mb, total: 2 * mb }), MB);
  await expect(busy).toHaveCount(0);
  await expect(pill(page)).toHaveText('Update to 0.10.0');
});

test('canInstall: a refused download (SHA-256 or signature) says so in the Mac words, Try again downloads again', async ({ page }) => {
  await mockHost(page);
  await open(page);
  await answer(page, INSTALLABLE);
  await plan(page, [[20, { type: 'updateProgress', got: 2 * MB, total: 2 * MB }], [50, { type: 'updateFailed', reason: 'mismatch' }]]);
  await check(page);
  await page.getByRole('dialog', { name: 'Wind 0.10.0' }).getByRole('button', { name: 'Download' }).click();
  const dlg = page.getByRole('dialog', { name: 'The download was not used' });
  await expect(dlg).toContainText("not signed by Wind's developer");
  await expect(dlg).toContainText(`Wind ${BUILT} is still installed.`);
  await expect(pill(page)).toHaveText('Update failed');
  await plan(page, [...PROGRESS, [50, { type: 'updateReady', version: '0.10.0' }]]);
  await dlg.getByRole('button', { name: 'Try again' }).click();
  await expect(page.getByRole('dialog', { name: 'Wind 0.10.0 is ready' })).toBeVisible();
  expect(await sent(page, 'downloadUpdate')).toHaveLength(2);
});

test('canInstall: a network failure and a failed swap each have their own words', async ({ page }) => {
  await mockHost(page);
  await open(page);
  await answer(page, INSTALLABLE);
  await plan(page, [[20, { type: 'updateFailed', reason: 'net' }]]);
  await check(page);
  await page.getByRole('dialog', { name: 'Wind 0.10.0' }).getByRole('button', { name: 'Download' }).click();
  const net = page.getByRole('dialog', { name: 'The download failed' });
  await expect(net).toContainText('GitHub did not answer.');
  await plan(page, [[20, { type: 'updateFailed', reason: 'disk' }]]);
  await net.getByRole('button', { name: 'Try again' }).click();
  await expect(page.getByRole('dialog', { name: 'Wind could not put the update in place' })).toBeVisible();
});

test('canInstall: the host says this copy cannot install (manual): Download falls back to the release page', async ({ page }) => {
  await mockHost(page);
  await open(page);
  await answer(page, INSTALLABLE);
  await plan(page, [[20, { type: 'updateFailed', reason: 'manual' }]]);
  await check(page);
  const dlg = page.getByRole('dialog', { name: 'Wind 0.10.0' });
  await dlg.getByRole('button', { name: 'Download' }).click();
  await expect(dlg).toContainText('Download opens the release page');
  await dlg.getByRole('button', { name: 'Download' }).click();
  expect(await sent(page, 'openRelease')).toEqual([{ type: 'openRelease', version: '0.10.0' }]);
});

test('canInstall: the relaunch helper did not start: Wind did not restart, Try again', async ({ page }) => {
  await mockHost(page);
  await open(page);
  await page.evaluate(() => { window.__install = 'failed'; });
  await answer(page, INSTALLABLE);
  await plan(page, [[20, { type: 'updateReady', version: '0.10.0' }]]);
  await check(page);
  await page.getByRole('dialog', { name: 'Wind 0.10.0' }).getByRole('button', { name: 'Download' }).click();
  await page.getByRole('dialog', { name: 'Wind 0.10.0 is ready' }).getByRole('button', { name: 'Restart to update' }).click();
  const dlg = page.getByRole('dialog', { name: 'Wind did not restart' });
  await expect(dlg).toBeVisible();
  // Try again downloads again; the host answers updateReady at once (the update is already in place).
  await dlg.getByRole('button', { name: 'Try again' }).click();
  await expect(page.getByRole('dialog', { name: 'Wind 0.10.0 is ready' })).toBeVisible();
});

test('after a restart to update that did not install: Settings opens on "did not install", Try again checks again', async ({ page }) => {
  await mockHost(page, { openUpdate: 'failed:0.10.0' });
  await page.addInitScript((u) => { window.__upd = u; }, INSTALLABLE);
  await open(page);
  const dlg = page.getByRole('dialog', { name: 'The update did not install' });
  await expect(dlg).toBeVisible();
  await expect(dlg).toContainText(`Wind ${BUILT} is still installed.`);
  await expect(pill(page)).toHaveText('Update failed');
  await dlg.getByRole('button', { name: 'Try again' }).click();
  await expect(page.getByRole('dialog', { name: 'Wind 0.10.0' })).toBeVisible();
  expect(await sent(page, 'checkUpdate')).toHaveLength(1);
});

test('the old Mac-only update messages are gone', async ({ page }) => {
  await mockHost(page);
  await open(page);
  await answer(page, { ...AVAILABLE, installable: true });   // the old field means nothing now
  await check(page);
  const dlg = page.getByRole('dialog', { name: 'Wind 0.10.0' });
  await expect(dlg.getByRole('button', { name: 'Install' })).toHaveCount(0);
  await page.evaluate(() => window.__hostSend({ type: 'updateInstalled' }));
  await expect(dlg).toBeVisible();
  await dlg.getByRole('button', { name: 'Download' }).click();
  expect(await sent(page, 'openRelease')).toHaveLength(1);
  for (const t of ['installUpdate', 'cancelUpdate', 'restartUpdate', 'downloadUpdate']) expect(await sent(page, t)).toEqual([]);
});
