<!-- Copyright (c) 2026 Max Aubert. All rights reserved.
     Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary -->
<script>
  // The info card next to a program in the Actions list: only the settings this program changes. Opened by
  // a click on the info icon (not by hover), closed by another click, Escape, or a click elsewhere.
  // Card and arrow are ONE shape (an SVG outline), centred on the icon and kept inside the window; a long
  // list scrolls inside the card.
  import { onMount, tick } from 'svelte';
  let { anchor, items = [], id, onClose = () => {} } = $props();
  let card = $state(), w = $state(0), h = $state(0), x = $state(0), y = $state(0), ay = $state(0);

  async function place() {
    await tick();
    if (!card || !anchor) return;
    const b = anchor.getBoundingClientRect();
    w = card.offsetWidth; h = card.offsetHeight;
    const iconY = b.top + b.height / 2;
    x = b.left - w - 12;
    y = Math.max(8, Math.min(window.innerHeight - h - 8, iconY - h / 2));
    ay = Math.max(18, Math.min(h - 18, iconY - y));
  }
  // One outline: a rounded card whose right edge flows into the arrow (soft curves where they meet, a
  // rounded tip). The arrow sits at height a.
  const shape = (w, h, a) => {
    const R = 10, hw = 9, d = 8, f = 5;
    return [`M${R},0 H${w - R} A${R},${R} 0 0 1 ${w},${R}`, `V${a - hw - f}`,
      `C${w},${a - hw - f / 2} ${w + 0.6},${a - hw + 0.6} ${w + 2},${a - hw + 2}`, `L${w + d - 1.6},${a - 1.7}`,
      `Q${w + d + 0.2},${a} ${w + d - 1.6},${a + 1.7}`, `L${w + 2},${a + hw - 2}`,
      `C${w + 0.6},${a + hw - 0.6} ${w},${a + hw + f / 2} ${w},${a + hw + f}`,
      `V${h - R} A${R},${R} 0 0 1 ${w - R},${h} H${R} A${R},${R} 0 0 1 0,${h - R} V${R} A${R},${R} 0 0 1 ${R},0 Z`].join(' ');
  };

  onMount(() => {
    place();
    const away = (e) => { if (!card?.contains(e.target) && !anchor?.contains(e.target)) onClose(); };
    const key = (e) => { if (e.key === 'Escape') { e.stopPropagation(); onClose(); anchor?.focus(); } };
    const moved = () => onClose();
    document.addEventListener('pointerdown', away, true);
    document.addEventListener('keydown', key, true);
    window.addEventListener('resize', place);
    document.querySelector('.main')?.addEventListener('scroll', moved, { passive: true });
    return () => {
      document.removeEventListener('pointerdown', away, true);
      document.removeEventListener('keydown', key, true);
      window.removeEventListener('resize', place);
      document.querySelector('.main')?.removeEventListener('scroll', moved);
    };
  });
</script>

<div class="info" {id} role="group" aria-label="Own settings" bind:this={card} style:left={x + 'px'} style:top={y + 'px'}>
  {#if w}<svg class="shape" width={w} height={h} aria-hidden="true"><path d={shape(w, h, ay)} /></svg>{/if}
  <div class="hd">Own settings{#if items.length > 6}<span class="n">{items.length}</span>{/if}</div>
  {#if items.length}
    <ul>{#each items as it, i (i)}<li><span>{it.label}</span><b>{it.value}</b></li>{/each}</ul>
  {:else}
    <p>None yet. Uses the normal settings.</p>
  {/if}
</div>

<style>
  .info { position: fixed; z-index: 40; width: 300px; padding: 11px 14px 12px; isolation: isolate; color: #ededed; font: 13px var(--s);
          animation: show .14s ease-out; }
  .shape { position: absolute; left: 0; top: 0; z-index: -1; overflow: visible; pointer-events: none;
           filter: drop-shadow(0 8px 20px rgba(0, 0, 0, .55)); }
  .shape path { fill: #262626; }
  .hd { margin: 0 0 6px; font-weight: 600; color: #fff; }
  .n { margin-left: 6px; font-weight: 400; color: #b5b5b5; }
  ul { list-style: none; margin: 0; padding: 0 6px 0 0; max-height: 260px; overflow-y: auto; scrollbar-width: thin; scrollbar-color: #555 transparent; }
  li { display: flex; justify-content: space-between; gap: 12px; padding: 3px 0; }
  li span { color: #c9c9c9; }
  li b { color: #fff; font-weight: 600; text-align: right; }
  p { margin: 0; color: #b5b5b5; }
  @keyframes show { from { opacity: 0; transform: translateX(4px); } }
  @media (prefers-reduced-motion: reduce) { .info { animation: none; } }
</style>
