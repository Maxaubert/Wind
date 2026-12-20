<!-- Copyright (c) 2026 Max Aubert. All rights reserved.
     Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary -->
<script>
  // The sidebar's update button (a solid pill, picked 2026-12-20): shown only while there is an update.
  import { update, show } from './update.svelte.js';
  const text = $derived(
    update.phase === 'installing' ? 'Updating ' + Math.round(update.p * 100) + '%'
    : update.phase === 'installed' ? 'Restart to update'
    : update.phase === 'failed' ? 'Update failed'
    : 'Update to ' + update.version);
  const icon = $derived(update.phase === 'installed' ? 'M13 8a5 5 0 1 1-1.5-3.6M13 2.5V5h-2.5' : 'M8 13V3M3.5 7.5L8 3l4.5 4.5');
</script>

{#if ['available', 'installing', 'installed', 'failed'].includes(update.phase)}
  <button type="button" class="upd" class:busy={update.phase === 'installing'} style:--p={update.p} onclick={show}
          aria-haspopup="dialog">
    <svg viewBox="0 0 16 16" aria-hidden="true"><path d={icon} /></svg>{text}
  </button>
{/if}

<style>
  .upd { position: relative; overflow: hidden; isolation: isolate; width: 100%; height: 36px; margin-top: 12px; border-radius: var(--rp);
         background: var(--fill); color: var(--onfill); display: flex; align-items: center; justify-content: center; gap: 8px;
         font: 600 12.5px var(--nf); animation: in .3s ease-out; }
  .upd:hover { filter: brightness(1.08); }
  .upd:focus-visible { outline: 2px solid var(--focus); outline-offset: 2px; }
  /* While installing the pill is its own progress bar. */
  .upd.busy { background: var(--track); color: var(--fg); }
  .upd.busy::before { content: ''; position: absolute; inset: 0; z-index: -1; background: var(--fill); opacity: .55;
                      transform-origin: left; transform: scaleX(var(--p)); }
  svg { width: 15px; height: 15px; fill: none; stroke: currentColor; stroke-width: 1.7; stroke-linecap: round; stroke-linejoin: round; }
  @keyframes in { from { opacity: 0; transform: translateY(6px); } }
  @media (prefers-reduced-motion: reduce) { .upd { animation: none; } }
</style>
