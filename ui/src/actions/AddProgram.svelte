<!-- Copyright (c) 2026 Max Aubert. All rights reserved.
     Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary -->
<script>
  // "Add a program": the programs that have a window open now, plus Browse for any other. The list is
  // the way in for Store apps: their folder is locked, so a file picker cannot reach them.
  import { onMount } from 'svelte';
  import { listPrograms, pickExe } from '../bridge.js';
  import { dialog } from '$shared/lib/dialog.js';
  let { onPick = () => {}, onClose = () => {} } = $props();
  let programs = $state([]);
  onMount(async () => { programs = await listPrograms(); });
  // The panel stays open while the file picker is up, and after a cancel or a file that is not a program,
  // so the list is still there to pick from.
  let busy = $state(false), missed = $state(false);
  async function browse() {
    if (busy) return;
    busy = true; missed = false;
    const exe = await pickExe();
    busy = false;
    if (exe && /\.exe$/i.test(exe)) onPick(exe); else if (exe) missed = true;
  }
</script>

<div class="back">
  <div class="box" role="dialog" aria-modal="true" aria-labelledby="addp-t" use:dialog={{ onClose: () => { if (!busy) onClose(); } }}>
    <h2 id="addp-t">Add a program</h2>
    {#if programs.length}
      <p>Open now</p>
      <ul>
        {#each programs as exe (exe)}<li><button type="button" class="prog" onclick={() => onPick(exe)}>{exe}</button></li>{/each}
      </ul>
    {/if}
    {#if missed}<p class="miss" role="status">That file is not a program. Pick an .exe, or a program from the list.</p>{/if}
    <div class="btns">
      <button type="button" class="chip" onclick={onClose}>Cancel</button>
      <button type="button" class="chip" data-autofocus onclick={browse}>Browse...</button>
    </div>
  </div>
</div>

<style>
  .back { position: fixed; inset: 0; background: var(--scrim); display: flex; align-items: center; justify-content: center; z-index: 50;
          animation: fade var(--dur) var(--ease); }
  .box { background: var(--card); color: var(--fg); border: 1px solid var(--line2); border-radius: var(--rc); padding: 22px 24px;
         width: 440px; max-width: calc(100vw - 48px); max-height: calc(100vh - 32px); display: flex; flex-direction: column;
         box-shadow: var(--shadow); animation: pop var(--dur) var(--ease); }
  @keyframes fade { from { opacity: 0; } }
  @keyframes pop { from { opacity: 0; transform: scale(.98); } }
  h2 { margin: 0 0 10px; font: 600 15px var(--s); }
  p { margin: 0 0 6px; font: 12.5px var(--s); color: var(--fg3); }
  ul { list-style: none; margin: 0; padding: 2px; max-height: 300px; min-height: 0; overflow-y: auto; }
  .prog { width: 100%; padding: 9px 10px; text-align: left; border-radius: var(--srad); color: var(--fg); font: 13px var(--s);
          overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
  .prog:hover { background: var(--hover); }
  .miss { margin: 12px 0 0; color: var(--fg2); }
  .btns { display: flex; justify-content: flex-end; gap: 8px; margin-top: 16px; }
  .chip { height: 32px; padding: 0 16px; border-radius: var(--rp); background: var(--chip); border: 1px solid var(--chipb);
          color: var(--fg); font: 600 12.5px var(--s); }
  .chip:hover { border-color: var(--outline); }
</style>
