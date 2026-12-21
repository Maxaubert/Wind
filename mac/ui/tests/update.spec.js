// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// The update check on the Mac (as Windows #650, the shared ui-shared/src/update/): Check for updates on the
// About page asks the host (checkUpdate) and shows its answer (updateInfo): a newer mac-v release with its
// What's new and Download, up to date, or an error. The sidebar pill reopens the panel. Download asks the
// host to open the release page (openRelease with the version only); nothing installs. Settings opened by
// the startup check (openUpdate in the injected state) and a pushed showUpdate show the panel at once.
// A Developer ID release the host can install (installable) offers Install instead: the host drives the
// progress (updateProgress), the result (updateInstalled, updateFailed) and the restart (restartUpdate).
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

const INSTALLABLE = { ...AVAILABLE, installable: true };
const plan = (page, p) => page.evaluate((x) => { window.__installPlan = x; }, p);
const PROGRESS = [
  [20, { type: 'updateProgress', p: 0.2, step: 0 }],
  [400, { type: 'updateProgress', p: 0.55, step: 1 }],
  [1500, { type: 'updateProgress', p: 0.6, step: 1 }],
  [400, { type: 'updateProgress', p: 0.75, step: 2 }],
];

test('installable: Install runs the host install with its real progress, then Restart asks the host', async ({ page }) => {
  await mockHost(page);
  await open(page);
  await answer(page, INSTALLABLE);
  await plan(page, [...PROGRESS, [1500, { type: 'updateInstalled' }]]);
  await check(page);
  const dlg = page.getByRole('dialog', { name: 'Wind 0.10.0' });
  await expect(dlg.getByRole('button', { name: 'Download' })).toHaveCount(0);
  await dlg.getByRole('button', { name: 'Install' }).click();
  expect(await sent(page, 'installUpdate')).toEqual([{ type: 'installUpdate', version: '0.10.0' }]);
  const busy = page.getByRole('dialog', { name: 'Updating Wind' });
  await expect(busy.getByRole('progressbar')).toHaveAttribute('aria-valuenow', '20');
  await expect(busy).toContainText('Downloading');
  await expect(pill(page)).toHaveText('Updating 20%');
  await expect(busy.locator('.steps li.now')).toHaveText(/Checking the download/);
  await expect(busy.locator('.steps li.now')).toHaveText(/Installing/);
  await expect(busy.getByRole('button', { name: 'Cancel' })).toBeDisabled();   // the swap is never cancelled
  const done = page.getByRole('dialog', { name: 'Update installed' });
  await expect(done).toBeVisible();
  await done.getByRole('button', { name: 'Restart' }).click();
  expect(await sent(page, 'restartUpdate')).toHaveLength(1);
  expect(await sent(page, 'window')).toEqual([]);   // not Windows' restartWind
  expect(await sent(page, 'openRelease')).toEqual([]);
});

test('installable: Cancel while downloading tells the host and drops its late progress', async ({ page }) => {
  await mockHost(page);
  await open(page);
  await answer(page, INSTALLABLE);
  await plan(page, [[20, { type: 'updateProgress', p: 0.1, step: 0 }], [1500, { type: 'updateProgress', p: 0.3, step: 0 }]]);
  await check(page);
  await page.getByRole('dialog', { name: 'Wind 0.10.0' }).getByRole('button', { name: 'Install' }).click();
  const busy = page.getByRole('dialog', { name: 'Updating Wind' });
  await expect(busy.getByRole('progressbar')).toHaveAttribute('aria-valuenow', '10');
  // A progress message already on its way when Cancel is pressed must not bring the progress back.
  await page.evaluate(() => { window.__installTimers.forEach(clearTimeout); });
  await busy.getByRole('button', { name: 'Cancel' }).click();
  expect(await sent(page, 'cancelUpdate')).toHaveLength(1);
  await page.evaluate(() => window.__hostSend({ type: 'updateProgress', p: 0.4, step: 0 }));
  await expect(page.getByRole('dialog', { name: 'Wind 0.10.0' })).toBeVisible();
  await expect(busy).toHaveCount(0);
});

test('installable: a refused download says why and offers the release page, not Try again', async ({ page }) => {
  await mockHost(page);
  await open(page);
  await answer(page, INSTALLABLE);
  await plan(page, [[20, { type: 'updateProgress', p: 0.55, step: 1 }],
                    [50, { type: 'updateFailed', reason: 'The download is signed by another developer.', retry: false }]]);
  await check(page);
  await page.getByRole('dialog', { name: 'Wind 0.10.0' }).getByRole('button', { name: 'Install' }).click();
  const dlg = page.getByRole('dialog', { name: 'The update did not install' });
  await expect(dlg).toContainText('signed by another developer');
  await expect(dlg.getByRole('button', { name: 'Try again' })).toHaveCount(0);
  await expect(pill(page)).toHaveText('Update failed');
  await dlg.getByRole('button', { name: 'Download' }).click();
  expect(await sent(page, 'openRelease')).toEqual([{ type: 'openRelease', version: '0.10.0' }]);
});

test('installable: a network failure offers Try again, which installs again', async ({ page }) => {
  await mockHost(page);
  await open(page);
  await answer(page, INSTALLABLE);
  await plan(page, [[20, { type: 'updateFailed', reason: 'GitHub did not answer.', retry: true }]]);
  await check(page);
  await page.getByRole('dialog', { name: 'Wind 0.10.0' }).getByRole('button', { name: 'Install' }).click();
  const dlg = page.getByRole('dialog', { name: 'The update did not install' });
  await expect(dlg).toContainText('GitHub did not answer.');
  await plan(page, [...PROGRESS, [50, { type: 'updateInstalled' }]]);
  await dlg.getByRole('button', { name: 'Try again' }).click();
  await expect(page.getByRole('dialog', { name: 'Update installed' })).toBeVisible();
  expect(await sent(page, 'installUpdate')).toHaveLength(2);
});

test('reopened Settings: the host reports an install already done after the check', async ({ page }) => {
  await mockHost(page);
  await open(page);
  await answer(page, INSTALLABLE);
  await check(page);
  await page.evaluate(() => window.__hostSend({ type: 'updateInstalled' }));
  await expect(page.getByRole('dialog', { name: 'Update installed' })).toBeVisible();
  await expect(pill(page)).toHaveText('Restart to update');
});
