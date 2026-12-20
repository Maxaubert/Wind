<!-- Copyright (c) 2026 Max Aubert. All rights reserved.
     Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary -->
<script>
  // Hold to confirm: the button fills while the pointer (or Space/Enter) is held and acts only when the
  // fill is complete. Letting go early drains it and nothing happens. For actions that cannot be undone.
  import { onDestroy } from 'svelte';
  import { iconSvg } from '$shared/design/icons.js';
  let { label = 'Hold to remove', doneLabel = 'Removed', icon = 'trash', ms = 1000, onConfirm = () => {}, ariaLabel = undefined } = $props();
  let p = $state(0), holding = false, last = 0, raf = 0, timer = 0;
  let done = $state(false);
  let status = $state('');
  function frame(t) {
    const dt = last ? t - last : 16; last = t;
    p = Math.max(0, Math.min(1, p + (holding ? dt / ms : -dt / 250)));
    // Full: the success state shows for a moment (tick, done label, a small pop), then the action runs.
    if (p >= 1 && !done) { done = true; holding = false; raf = 0; status = doneLabel; timer = setTimeout(() => { timer = 0; onConfirm(); }, 650); return; }
    if (p > 0 || holding) raf = requestAnimationFrame(frame); else { raf = 0; last = 0; }
  }
  function start() { if (done) return; holding = true; status = ''; if (!raf) { last = 0; raf = requestAnimationFrame(frame); } }
  function stop() { if (!holding) return; holding = false; if (p < 1) status = 'Not removed'; }
  const keyDown = (e) => { if ((e.key === ' ' || e.key === 'Enter') && !e.repeat) { e.preventDefault(); start(); } };
  const keyUp = (e) => { if (e.key === ' ' || e.key === 'Enter') { e.preventDefault(); stop(); } };
  // Closing the page during the success pause still runs the action: the button already said it was done.
  onDestroy(() => { cancelAnimationFrame(raf); if (timer) { clearTimeout(timer); timer = 0; onConfirm(); } });
</script>

<button type="button" class="hold" class:done style:--p={p} aria-label={ariaLabel ?? label}
        onpointerdown={(e) => { e.currentTarget.setPointerCapture?.(e.pointerId); start(); }}
        onpointerup={stop} onpointercancel={stop} onlostpointercapture={stop}
        onkeydown={keyDown} onkeyup={keyUp} onblur={stop} oncontextmenu={(e) => e.preventDefault()}>
  <span class="t">{@html iconSvg(icon, 15)}{label}</span>
  <!-- The same text in the fill colour, clipped to the filled part, so the text changes colour at the fill edge. -->
  <span class="t on" aria-hidden="true">{@html iconSvg(icon, 15)}{label}</span>
  <span class="t ok" aria-hidden="true">{@html iconSvg('check', 15)}{doneLabel}</span>
</button>
<span class="sr" role="status">{status}</span>

<style>
  .hold { position: relative; overflow: hidden; isolation: isolate; height: 32px; padding: 0 16px; border-radius: var(--rp);
          background: var(--chip); border: 1px solid var(--danger); color: var(--danger);
          font: 600 12.5px var(--s); touch-action: none; user-select: none; }
  .hold::before { content: ''; position: absolute; inset: 0; z-index: -1; background: var(--dangerbtn);
                  transform-origin: left; transform: scaleX(var(--p)); }
  .t { display: inline-flex; align-items: center; gap: 7px; }
  .on { position: absolute; inset: 0; justify-content: center; color: var(--dangerbtnfg);
        clip-path: inset(0 calc((1 - var(--p)) * 100%) 0 0); }
  .ok { display: none; }
  /* Done: the fill stays full and the text becomes a tick and the done label, in the same width. */
  .done .t:not(.ok) { visibility: hidden; }
  .done .ok { display: inline-flex; position: absolute; inset: 0; justify-content: center; color: var(--dangerbtnfg); }
  .done { animation: pop .32s cubic-bezier(.3, 1.6, .5, 1); }
  .done .ok :global(svg) { animation: tick .35s ease-out both; stroke-width: 2; }
  @keyframes pop { 45% { transform: scale(1.07); } }
  @keyframes tick { from { opacity: 0; transform: scale(.4) rotate(-20deg); } }
  @media (prefers-reduced-motion: reduce) { .done, .done .ok :global(svg) { animation: none; } }
  .sr { position: absolute; width: 1px; height: 1px; overflow: hidden; clip: rect(0 0 0 0); white-space: nowrap; }
</style>
