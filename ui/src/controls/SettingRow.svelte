<!-- Copyright (c) 2026 Max Aubert. All rights reserved.
     Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary -->
<script>
  // One schema row: label and description left, the control for row.type right-aligned to the card
  // edge. Props only, no bridge calls: the page passes values and handlers.
  //   value     the row's own value (ini string or number)
  //   values    the whole map (keybind rows read their sibling keys from it)
  //   onChange  onChange(val) for the row's own key
  //   onSet     onSet(key, val) for a sibling key (the extra-key switches)
  //   live      live(patch) for keybind captures; a second argument 'arm' or 'cancel' marks those steps
  //   tab       optional quiet tab name shown beside the label (search results)
  //   extra     { runningModel, onRestart, version, onRepo, onAction(name) }
  //   onReset   set when a program has its own value for this row (Actions): draws the reset button
  import { tick } from 'svelte';
  import { iconSvg } from '$shared/design/icons.js';
  import Toggle from '$shared/controls/Toggle.svelte';
  import Slider from '$shared/controls/Slider.svelte';
  import Select from './Select.svelte';
  import Bindings from './Bindings.svelte';
  import PanBinding from './PanBinding.svelte';
  import '$shared/controls/bindings.css';
  import EngineRow from './EngineRow.svelte';
  import ThemePicker from '$shared/prefs/ThemePicker.svelte';
  import About from '$shared/controls/About.svelte';
  let { row, value = undefined, values = {}, onChange = () => {}, onSet = () => {}, live = () => {}, extra = {}, disabled = false, tab = '', onReset = undefined } = $props();

  // Ids so every control is named by its row: label (and the live value for value-bearing ones).
  const rid = $derived('row-' + String(row.key).replace(/[^A-Za-z0-9_-]/g, ''));
  const labelId = $derived(row.label ? rid + '-l' : undefined);
  const descId = $derived(row.desc ? rid + '-d' : undefined);
  const valueId = $derived(rid + '-v');
  // The reset button leaves with the own value, so the focus moves to the row's control.
  let ctl = $state();
  async function reset() {
    onReset();
    await tick();
    ctl?.querySelector('button, input, select, [tabindex="0"]')?.focus();
  }
  const withValue = $derived([labelId, valueId].filter(Boolean).join(' '));
</script>

{#if row.type === 'about'}
  <About version={extra.version} onRepo={extra.onRepo ?? (() => {})} note="A star helps others find Wind" />
{:else}
  <div class="row" class:disabled class:wide={row.wide} data-key={row.key}>
    <div class="meta">
      {#if row.label}<div class="lrow"><div class="label" id={labelId}>{row.label}</div>{#if row.tag}<span class="tag">{row.tag}</span>{/if}{#if tab}<span class="tab">{tab}</span>{/if}</div>{/if}
      {#if row.desc}<div class="desc" id={descId}>{row.desc}</div>{/if}
    </div>
    <div class="ctl" bind:this={ctl}>
      {#if onReset}
        <button type="button" class="rst" title="Use the normal setting" aria-label={'Reset ' + row.label + ' to the normal setting'}
                onclick={reset}>{@html iconSvg('reset', 16)}</button>
      {/if}
      {#if row.type === 'toggle'}
        <Toggle {value} {disabled} onChange={onChange} labelledby={labelId} describedby={descId} />
      {:else if row.type === 'slider'}
        <Slider {value} min={row.min} max={row.max} step={row.step} unit={row.unit} {disabled}
                onChange={onChange} labelledby={labelId} describedby={descId} />
      {:else if row.type === 'select'}
        <Select {value} options={row.options} labels={row.optionLabels} {disabled}
                onChange={onChange} labelledby={labelId} describedby={descId} />
      {:else if row.type === 'engine'}
        <EngineRow {value} options={row.options} labels={row.optionLabels} running={extra.runningModel}
                   onRestart={extra.onRestart} {disabled} onChange={onChange}
                   labelledby={labelId} describedby={descId} />
      {:else if row.type === 'keybind'}
        <!-- Extra keys carry an on/off switch right of the binding; off dims the binding (kept in the ini). -->
        <span class="kwrap" class:off={row.onKey && String(values[row.onKey]) === '0'}>
          {#if row.panArrows}
            <PanBinding {row} {values} {live} {disabled} labelledby={withValue} describedby={descId} {valueId} />
          {:else}
            <Bindings {row} {values} {live} {disabled} labelledby={withValue} describedby={descId} {valueId} />
          {/if}
        </span>
        {#if row.onKey}
          <span class="ksep" aria-hidden="true"></span>
          <Toggle value={values[row.onKey] ?? 1} {disabled} onChange={(v) => onSet(row.onKey, v)}
                  labelledby={labelId} describedby={descId} />
        {/if}
      {:else if row.type === 'palette'}
        <ThemePicker value={value ?? 'grey'} onChange={onChange}
                     labelledby={labelId} describedby={descId} />
      {:else if row.type === 'button'}
        <button type="button" class="chip" {disabled} id={valueId}
                aria-labelledby={withValue} aria-describedby={descId}
                onclick={() => extra.onAction && extra.onAction(row.action)}>{row.btn}</button>
      {/if}
    </div>
  </div>
{/if}

<style>
  .row { display: grid; grid-template-columns: minmax(0, 1fr) auto; align-items: center; gap: 12px 24px; min-height: 62px; padding: 8px 18px; }
  .row.disabled { opacity: .45; }
  .row.wide { grid-template-columns: minmax(0, 1fr); gap: 10px; padding-bottom: 12px; }   /* the control sits under the text, full width */
  .row.wide .ctl { justify-content: flex-start; min-width: 0; }
  .meta { min-width: 0; }
  .lrow { display: flex; flex-wrap: wrap; align-items: baseline; gap: 0 10px; }
  .tab { font: 11px var(--s); letter-spacing: .02em; color: var(--fg3); opacity: .8; }
  .tag { font: 500 10.5px var(--s); letter-spacing: .03em; color: var(--fg3); padding: 1px 6px;
         border: 1px solid var(--chipb); border-radius: 999px; }
  .label { font: 500 13.5px var(--s); color: var(--fg); }
  .desc { margin-top: 1px; font: 12.5px var(--s); color: var(--fg3); text-wrap: pretty; overflow-wrap: break-word; }
  .ctl { display: flex; align-items: center; justify-content: flex-end; gap: 6px; min-width: 0; max-width: 100%; flex-wrap: wrap; }
  /* A narrow card stacks the control under the label and subtext instead of squeezing the text. */
  @container (max-width: 640px) {
    .row { grid-template-columns: minmax(0, 1fr); gap: 8px; padding-bottom: 12px; }
    .row .ctl { justify-content: flex-start; }
    .row .ctl :global(.sl) { width: 100%; }
    .row .ctl :global(.sl input) { flex: 1 1 120px; width: auto; }
  }
  .rst { width: 28px; height: 28px; display: grid; place-items: center; flex: none; margin-right: 4px; border-radius: var(--srad); color: var(--fill); }
  .rst:hover { background: var(--hover); }
  .chip { height: 28px; padding: 0 12px; border-radius: var(--srad); background: var(--chip);
          border: 1px solid var(--chipb); color: var(--fg); font: 13px var(--s); }
  .chip:hover:not(:disabled) { border-color: var(--outline); }
</style>
