<!-- Copyright (c) 2026 Max Aubert. All rights reserved.
     Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary -->
<script>
  // The update panel (warm glow header, picked 2026-12-20): what's new with Cancel and Install, then the
  // install with a progress bar, then Later and Restart. Wind never restarts by itself.
  // Icons: flame = new, bolt = faster, wrench = fixed (owner, 2026-12-20). Coloured SVG, no emojis.
  import { dialog } from '$shared/lib/dialog.js';
  import { update, hide, install, cancelInstall, restart, check, download } from './update.svelte.js';
  // hint: the line under a real update, saying what to get from the release page (each app's own file).
  const { version: from = '', hint = 'Download opens the release page.' } = $props();

  const count = (k) => update.notes.filter((n) => n.kind === k).length;
  const STEPS = ['Downloading', 'Checking the download', 'Installing'];
  const mb = $derived((Math.min(update.p / 0.55, 1) * update.sizeMb).toFixed(1));
  const canClose = $derived(update.phase !== 'installing');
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
      {#if update.test || update.installable}
        <div class="btns">
          <button type="button" class="chip" onclick={hide}>Cancel</button>
          <button type="button" class="chip primary" data-autofocus onclick={() => install()}>Install</button>
        </div>
      {:else}
        <!-- A real update Wind cannot install itself (Windows; a Mac release without Developer ID): the release page opens. -->
        <p class="meta">{hint}</p>
        <div class="btns">
          <button type="button" class="chip" onclick={hide}>Later</button>
          <button type="button" class="chip primary" data-autofocus onclick={download}>Download</button>
        </div>
      {/if}
    {:else if update.phase === 'installing'}
      <h2 id="upd-t" class="plain">Updating Wind</h2>
      <p class="sub">{from} → {update.version}</p>
      <div class="bar" role="progressbar" aria-label="Update progress" aria-valuemin="0" aria-valuemax="100" aria-valuenow={Math.round(update.p * 100)}>
        <i style:width={update.p * 100 + '%'}></i>
      </div>
      <div class="stat"><span>{STEPS[update.step]}</span><span>{update.step === 0 ? mb + ' of ' + update.sizeMb + ' MB' : Math.round(update.p * 100) + '%'}</span></div>
      <ul class="steps">
        {#each STEPS as s, i (s)}<li class:done={i < update.step} class:now={i === update.step}><b>{i < update.step ? '✓' : i === update.step ? '•' : ''}</b>{s}</li>{/each}
      </ul>
      <div class="btns"><button type="button" class="chip" data-autofocus disabled={update.step >= 2} onclick={cancelInstall}>Cancel</button></div>
    {:else if update.phase === 'installed'}
      <h2 id="upd-t" class="plain">Update installed</h2>
      <p class="sub">Restart Wind to use {update.version}</p>
      <div class="bar"><i style:width="100%"></i></div>
      <ul class="steps">{#each STEPS as s (s)}<li class="done"><b>✓</b>{s}</li>{/each}</ul>
      <div class="btns">
        <button type="button" class="chip" onclick={hide}>Later</button>
        <button type="button" class="chip primary" data-autofocus onclick={restart}>Restart</button>
      </div>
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
    {:else}
      <h2 id="upd-t" class="plain">The update did not install</h2>
      <p class="sub">Wind {from} is still installed. Nothing was changed.</p>
      {#if update.reason}<p class="meta reason">{update.reason}</p>{/if}
      <div class="btns">
        <button type="button" class="chip" onclick={hide}>Close</button>
        {#if update.installable}
          <!-- Host-driven: the release page is always the way out; Try again only when it can help (a network error). -->
          <button type="button" class="chip" class:primary={!update.retry} data-autofocus={!update.retry || undefined} onclick={download}>Download</button>
        {/if}
        {#if !update.installable || update.retry}
          <button type="button" class="chip primary" data-autofocus onclick={() => install()}>Try again</button>
        {/if}
      </div>
    {/if}
    <span class="sr" role="status">{update.phase === 'installed' ? 'Update installed. Restart Wind to use it.' : ''}</span>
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
