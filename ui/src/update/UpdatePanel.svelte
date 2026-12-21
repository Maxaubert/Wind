<!-- Copyright (c) 2026 Max Aubert. All rights reserved.
     Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary -->
<script>
  // The update panel (warm glow header, picked 2026-12-20): what's new with Later and Download, then the
  // download with a progress bar, then Later and Restart to update. Wind never restarts by itself: Setup
  // runs only on Restart to update, and starts Wind again when it is done (#655).
  // Icons: flame = new, bolt = faster, wrench = fixed (owner, 2026-12-20). Coloured SVG, no emojis.
  import { dialog } from '$shared/lib/dialog.js';
  import { update, hide, install, cancelDownload, check, download, retry } from './update.svelte.js';
  const { version: from = '' } = $props();

  const count = (k) => update.notes.filter((n) => n.kind === k).length;
  const MB = 1024 * 1024;
  const totalMb = $derived(update.total ? (update.total / MB).toFixed(1) : String(update.sizeMb));
  const gotMb = $derived((update.got / MB).toFixed(1));
  const verifying = $derived(update.phase === 'downloading' && update.p >= 1);
  // While Setup is starting or running there is nothing to cancel, so the panel stays.
  const canClose = $derived(!['starting', 'installing'].includes(update.phase));
  const FAIL = {
    net: ['The download failed', 'GitHub did not answer. Check the internet connection and try again.'],
    mismatch: ['The download did not match', 'The file was not the one GitHub published, so it was not used.'],
    disk: ['The download could not be saved', 'Check that the disk has room and try again.'],
    start: ['Setup did not start', 'Wind could not start the installer. Try again.'],
  };
  const fail = $derived(FAIL[update.reason] || FAIL.net);
</script>

{#snippet flame(size = 16)}
  <svg class="g" width={size} height={size} viewBox="0 0 16 16" aria-hidden="true"><defs><linearGradient id="wfl" x1="0" y1="1" x2="0" y2="0"><stop offset="0" stop-color="#ff5a1f" /><stop offset="1" stop-color="#ffb02e" /></linearGradient></defs><path fill="url(#wfl)" d="M8.2 1c.4 2.2 3.8 3.9 3.8 7.6A4 4 0 0 1 4 8.9c0-1.6.8-2.7 1.7-3.5-.1 1.2.4 2.1 1.2 2.4C6.6 5.3 7.4 3 8.2 1z" /></svg>
{/snippet}
{#snippet bolt()}
  <svg class="g" width="16" height="16" viewBox="0 0 16 16" aria-hidden="true"><path fill="#ffd43b" d="M9 1L3.5 9H8l-1 6 5.5-8H8z" /></svg>
{/snippet}
{#snippet wrench()}
  <svg class="g" width="16" height="16" viewBox="0 0 16 16" aria-hidden="true" fill="none" stroke="#4cd6a8" stroke-width="1.6" stroke-linecap="round"><path d="M10.5 2.2a3.2 3.2 0 0 0-3.9 4.1L2.3 10.6a1.4 1.4 0 0 0 2 2l4.3-4.3a3.2 3.2 0 0 0 4.1-3.9l-2 2-1.8-.4-.4-1.8z" /></svg>
{/snippet}
{#snippet kindIcon(k)}{#if k === 'new'}{@render flame()}{:else if k === 'faster'}{@render bolt()}{:else}{@render wrench()}{/if}{/snippet}

<div class="back">
  <div class="box" role="dialog" aria-modal="true" aria-labelledby="upd-t" use:dialog={{ onClose: canClose ? hide : undefined }}>
    {#if update.phase === 'available'}
      <div class="hero">
        <div class="big">{@render flame(30)}<div><h2 id="upd-t">Wind {update.version}</h2><p class="sub">{update.headline}</p></div></div>
        <div class="chips">
          {#if count('new')}<span class="tag new">{@render flame()}{count('new')} new</span>{/if}
          {#if count('faster')}<span class="tag fast">{@render bolt()}{count('faster')} faster</span>{/if}
          {#if count('fixed')}<span class="tag fix">{@render wrench()}{count('fixed')} fixed</span>{/if}
        </div>
      </div>
      <ul class="notes">
        {#each update.notes as n, i (i)}
          <li>{@render kindIcon(n.kind)}<span>{#if n.title}<b>{n.title}</b> {/if}{n.text}</span></li>
        {/each}
      </ul>
      <p class="meta">From {from}{update.sizeMb ? ' · ' + update.sizeMb + ' MB' : ''}</p>
      {#if !update.canInstall}<p class="meta">Download opens the release page. Run Wind-Setup-x64.exe from there.</p>{/if}
      <div class="btns">
        <button type="button" class="chip" onclick={hide}>Later</button>
        <button type="button" class="chip primary" data-autofocus onclick={download}>Download</button>
      </div>
    {:else if update.phase === 'downloading'}
      <h2 id="upd-t" class="plain">Downloading Wind {update.version}</h2>
      <p class="sub">{from} → {update.version}</p>
      <div class="bar" role="progressbar" aria-label="Download progress" aria-valuemin="0" aria-valuemax="100" aria-valuenow={Math.round(update.p * 100)}>
        <i style:width={update.p * 100 + '%'}></i>
      </div>
      <div class="stat"><span>{verifying ? 'Checking the download' : 'Downloading'}</span><span>{gotMb} of {totalMb} MB</span></div>
      <div class="btns"><button type="button" class="chip" data-autofocus onclick={cancelDownload}>Cancel</button></div>
    {:else if update.phase === 'ready' || update.phase === 'starting'}
      <h2 id="upd-t" class="plain">Wind {update.version} is ready</h2>
      <p class="sub">{update.phase === 'starting' ? 'Windows asks for permission to update Wind.' : 'Windows asks for permission, then Setup installs it and starts Wind again.'}</p>
      {#if update.note}<p class="meta warn">{update.note}</p>{/if}
      <div class="btns">
        <button type="button" class="chip" disabled={update.phase === 'starting'} onclick={hide}>Later</button>
        <button type="button" class="chip primary" data-autofocus disabled={update.phase === 'starting'} onclick={install}>Restart to update</button>
      </div>
    {:else if update.phase === 'installing'}
      <h2 id="upd-t" class="plain">Updating Wind</h2>
      <p class="sub">Setup is installing {update.version}. Wind starts again when it is done.</p>
      <div class="bar busy" role="progressbar" aria-label="Updating"><i></i></div>
    {:else if update.phase === 'updated'}
      <h2 id="upd-t" class="plain">Updated to {update.version || from}</h2>
      {#if update.headline}<p class="sub">{update.headline}</p>{/if}
      {#if update.notes.length}
        <ul class="notes">
          {#each update.notes as n, i (i)}<li>{@render kindIcon(n.kind)}<span>{n.text}</span></li>{/each}
        </ul>
      {/if}
      <div class="btns"><button type="button" class="chip primary" data-autofocus onclick={hide}>OK</button></div>
    {:else if update.phase === 'checking'}
      <h2 id="upd-t" class="plain">Checking for updates</h2>
      <div class="bar busy" role="progressbar" aria-label="Checking"><i></i></div>
      <div class="btns"><button type="button" class="chip" data-autofocus onclick={hide}>Cancel</button></div>
    {:else if update.phase === 'uptodate'}
      <h2 id="upd-t" class="plain">Wind is up to date</h2>
      <p class="sub">{from} is the newest version.</p>
      <div class="btns"><button type="button" class="chip primary" data-autofocus onclick={hide}>OK</button></div>
    {:else if update.phase === 'error'}
      <h2 id="upd-t" class="plain">Could not check for updates</h2>
      <p class="sub">GitHub did not answer. Check the internet connection and try again.</p>
      <div class="btns">
        <button type="button" class="chip" onclick={hide}>Close</button>
        <button type="button" class="chip primary" data-autofocus onclick={() => check(true)}>Try again</button>
      </div>
    {:else if update.phase === 'installfailed'}
      <h2 id="upd-t" class="plain">The update did not install</h2>
      <p class="sub">Wind {from} is still installed.</p>
      <div class="btns">
        <button type="button" class="chip" onclick={hide}>Close</button>
        <button type="button" class="chip primary" data-autofocus onclick={retry}>Try again</button>
      </div>
    {:else}
      <h2 id="upd-t" class="plain">{fail[0]}</h2>
      <p class="sub">{fail[1]} Wind {from} is still installed.</p>
      <div class="btns">
        <button type="button" class="chip" onclick={hide}>Close</button>
        <button type="button" class="chip primary" data-autofocus onclick={retry}>Try again</button>
      </div>
    {/if}
    <span class="sr" role="status">{update.phase === 'ready' ? 'Download finished. Restart Wind to update.' : update.phase === 'installing' ? 'Setup is updating Wind.' : ''}</span>
  </div>
</div>

<style>
  .back { position: fixed; inset: 0; background: var(--scrim); display: flex; align-items: center; justify-content: center; z-index: 60;
          animation: fade var(--dur) var(--ease); }
  .box { position: relative; background: var(--card); color: var(--fg); border: 1px solid var(--line2); border-radius: 14px; padding: 20px 22px;
         width: 480px; max-width: calc(100vw - 48px); max-height: calc(100vh - 32px); overflow-y: auto; box-shadow: var(--shadow);
         animation: pop var(--dur) var(--ease); }
  @keyframes fade { from { opacity: 0; } }
  @keyframes pop { from { opacity: 0; transform: scale(.98); } }
  .hero { margin: -20px -22px 14px; padding: 22px 22px 18px; border-radius: 14px 14px 0 0; border-bottom: 1px solid var(--line2);
          background: radial-gradient(120% 140% at 0% 0%, rgba(255, 122, 48, .30), transparent 55%),
                      radial-gradient(120% 140% at 100% 0%, rgba(176, 124, 255, .28), transparent 55%), #0b0b0b; }
  .big { display: flex; align-items: center; gap: 12px; }
  h2 { margin: 0; font: 600 17px var(--s); color: #fff; }
  h2.plain { color: var(--fg); }
  .sub { margin: 3px 0 0; font: 12.5px var(--s); color: var(--fg3); }
  .hero .sub { color: #cfcfcf; }
  .chips { display: flex; flex-wrap: wrap; gap: 6px; margin-top: 12px; }
  .tag { display: inline-flex; align-items: center; gap: 4px; height: 22px; padding: 0 9px; border-radius: 999px; font: 600 11.5px var(--s); }
  .tag.new { background: rgba(255, 106, 43, .18); color: #ffa35c; }
  .tag.fast { background: rgba(255, 212, 59, .14); color: #ffe066; }
  .tag.fix { background: rgba(76, 214, 168, .14); color: #7fe3c1; }
  .g { flex: none; }
  .notes { list-style: none; margin: 0; padding: 0; }
  .notes li { display: flex; gap: 9px; align-items: flex-start; padding: 4px 0; color: var(--fg2); font: 13px/1.45 var(--s); }
  .notes li .g { margin-top: 1px; }
  .notes b { color: #fff; }
  .meta { margin: 10px 0 0; font: 12px var(--s); color: var(--fg3); }
  .meta.warn { color: var(--fg); }
  .bar { height: 8px; border-radius: 4px; background: var(--track); overflow: hidden; margin: 16px 0 8px; }
  .bar i { display: block; height: 100%; background: var(--fill); border-radius: 4px; }
  .bar.busy i { width: 35%; animation: slide 1.1s ease-in-out infinite alternate; }
  @keyframes slide { from { transform: translateX(-10%); } to { transform: translateX(200%); } }
  .stat { display: flex; justify-content: space-between; color: var(--fg3); font: 12.5px var(--s); }
  .steps { list-style: none; margin: 14px 0 0; padding: 0; font: 13px var(--s); }
  .steps li { display: flex; gap: 10px; align-items: center; padding: 5px 0; color: var(--fg3); }
  .steps li.done { color: var(--fg2); }
  .steps li.now { color: var(--fg); font-weight: 600; }
  .steps b { width: 16px; text-align: center; }
  .btns { display: flex; justify-content: flex-end; gap: 8px; margin-top: 18px; }
  .chip { height: 32px; padding: 0 16px; border-radius: var(--rp); background: var(--chip); border: 1px solid var(--chipb); color: var(--fg); font: 600 12.5px var(--s); }
  .chip:hover { border-color: var(--outline); }
  .chip:disabled { opacity: .4; pointer-events: none; }
  .chip.primary { background: var(--fill); border-color: var(--fill); color: var(--onfill); }
  .sr { position: absolute; width: 1px; height: 1px; overflow: hidden; clip: rect(0 0 0 0); white-space: nowrap; }
  @media (prefers-reduced-motion: reduce) { .back, .box { animation: none; } }
</style>
