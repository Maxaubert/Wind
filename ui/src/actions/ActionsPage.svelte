<!-- Copyright (c) 2026 Max Aubert. All rights reserved.
     Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary -->
<script>
  // Actions: the list of programs, or (open >= 0) one program's own page with every row of Hotkeys, Zoom
  // and View. Each change hands the whole new list to onRules(rules). A row the program has its own value
  // for carries a reset button; that button is the only sign of it.
  //   guard(key, value, values, apply)  runs apply(), after a notice when the page shows one for that change
  import { tick } from 'svelte';
  import { iconSvg } from '$shared/design/icons.js';
  import Card from '$shared/shell/Card.svelte';
  import Toggle from '$shared/controls/Toggle.svelte';
  import DragList from '$shared/tray/DragList.svelte';
  import SettingRow from '../controls/SettingRow.svelte';
  import HoldButton from '../controls/HoldButton.svelte';
  import InfoCard from './InfoCard.svelte';
  import { ruleGroups, programRows, isOwn, ownCount, ownList, withOwn, withoutOwn } from './actionsModel.js';
  // leaving: a program just removed ({ index, rule }), drawn once more at its place while its row folds away.
  let { rules = [], values = {}, open = -1, onRules = () => {}, onOpen = () => {}, onRemove = () => {}, leaving = null,
        guard = (_k, _v, _values, apply) => apply(), announce = () => {}, extra = {} } = $props();

  const rule = $derived(rules[open]);
  const eff = $derived(rule ? { ...values, ...rule.set } : values);
  const put = (i, r) => onRules(rules.map((x, j) => (j === i ? r : x)));

  // --- The list. Ids stay with their rule when the order changes.
  const items = $derived.by(() => {
    const seen = new Map();
    const out = rules.map((r, index) => {
      const base = r.exe.toLowerCase() + ':' + r.when, n = seen.get(base) || 0;
      seen.set(base, n + 1);
      return { key: n ? base + '#' + n : base, name: r.exe, rule: r, index };
    });
    if (leaving) out.splice(leaving.index, 0, { key: '__leaving', name: leaving.rule.exe, rule: leaving.rule, index: -1, gone: true });
    return out;
  });
  const summary = (r) => {
    const n = ownCount(r);
    return (r.when === 'front' ? 'In front' : 'Running') + ', ' + (n === 0 ? 'no own settings yet' : n === 1 ? '1 own setting' : n + ' own settings');
  };

  // --- One program's page
  const WHEN = { key: '__when', type: 'select', label: 'Use these settings', desc: 'Running also counts behind other windows',
                 options: ['front', 'running'], optionLabels: { front: 'While in front', running: 'While running' } };
  const visible = (r) => !r.showIf || (r.showIf.ne !== undefined ? String(eff[r.showIf.key]) !== String(r.showIf.ne) : String(eff[r.showIf.key]) === String(r.showIf.eq));

  function store(row, patch) {
    if (!isOwn(rule, row)) announce(row.label + ' is now set for ' + rule.exe + ' only');
    put(open, withOwn(rule, row, patch, values));
  }
  function change(row, key, val) { guard(key, val, eff, () => store(row, { [key]: val })); }
  // Recording a key first clears the old one. Cancelling must leave the row as it was: following the
  // normal setting again when it did before.
  let before = null;
  function live(row, patch, phase) {
    if (!rule) return;
    if (phase === 'cancel' && before) { put(open, { ...rule, set: before }); before = null; return; }
    before = phase === 'arm' ? rule.set : null;
    if (phase === 'arm') put(open, withOwn(rule, row, patch, values));
    else store(row, patch);
  }
  function reset(row) {
    put(open, withoutOwn(rule, row));
    announce(row.label + ' follows the normal setting again');
  }
  async function back() {
    const i = open;
    await onOpen(-1);
    await tick();
    document.querySelectorAll('.tlist .open')[i]?.focus();
  }
  // The info card: one open at a time, toggled by its icon.
  let infoKey = $state(null), infoAnchor = $state(null);
  const infoItem = $derived(items.find((i) => i.key === infoKey));
  function toggleInfo(it, el) { if (infoKey === it.key) infoKey = null; else { infoKey = it.key; infoAnchor = el; } }
  // 'live': a program's engine applies by itself, so its row never offers a restart.
  const pageExtra = $derived({ ...extra, runningModel: 'live' });
</script>

{#if rule}
  <button type="button" class="back" onclick={back}>{@html iconSvg('back', 16)}All programs</button>
  <Card>
    <SettingRow row={WHEN} value={rule.when} onChange={(v) => put(open, { ...rule, when: v })} />
    <div class="row rm">
      <div><div class="label">Remove program</div><div class="desc">Its own settings are deleted</div></div>
      <HoldButton label="Hold to remove" doneLabel="Removed" ariaLabel={'Hold to remove ' + rule.exe} onConfirm={() => onRemove(open)} />
    </div>
  </Card>
  {#if rule.when === 'front'}
    <h2>This program only</h2>
    <Card>
      {#each programRows as r (r.key)}
        <SettingRow row={r} value={eff[r.key] ?? 0} onChange={(v) => store(r, { [r.key]: v })}
                    onReset={isOwn(rule, r) ? () => reset(r) : undefined} />
      {/each}
    </Card>
  {/if}
  {#each ruleGroups as g (g.id)}
    <h2>{g.label}</h2>
    {#each g.cards as card (card.caption)}
      {@const rows = card.rows.filter(visible)}
      {#if rows.length}
        <Card caption={card.caption}>
          {#each rows as r (r.key)}
            <SettingRow row={r} value={eff[r.key]} values={eff} extra={pageExtra}
                        onChange={(v) => change(r, r.key, v)} onSet={(k, v) => change(r, k, v)}
                        live={(patch, phase) => live(r, patch, phase)}
                        onReset={isOwn(rule, r) ? () => reset(r) : undefined} />
          {/each}
        </Card>
      {/if}
    {/each}
  {/each}
{:else if items.length}
  <h2>Programs</h2>
  <!-- While a removed row folds away (0.9 s) the list takes no drag or pick-up: the fading row is still in
       it, so an order made then would count it, bring the removed program back or land one row off. -->
  <!-- svelte-ignore a11y_no_static_element_interactions -->
  <div class="lst" onpointerdowncapture={(e) => { if (leaving) e.stopPropagation(); }}
       onkeydowncapture={(e) => { if (leaving && (e.key === ' ' || e.key === 'Enter') && e.target.closest('.grip')) { e.preventDefault(); e.stopPropagation(); } }}>
  <DragList {items} label="Programs" {announce} onRowClick={(it) => { if (!it.gone) onOpen(it.index); }}
            onReorder={(keys) => onRules(keys.filter((k) => k !== '__leaving').map((k) => items.find((i) => i.key === k).rule))}>
    {#snippet row(it)}
      <span class="ic">{@html iconSvg('actions', 24)}</span>
      <!-- The click bubbles to the row, which opens the page. -->
      <button type="button" class="open" class:off={!it.rule.on} aria-label={'Settings for ' + it.name + '. ' + summary(it.rule)}>
        <span class="k">{it.name}</span>
        <span class="d">{summary(it.rule)}</span>
      </button>
      <!-- svelte-ignore a11y_click_events_have_key_events, a11y_no_static_element_interactions -->
      <div class="chk" onclick={(e) => e.stopPropagation()}>
        <span class="sr-only" id={'act-' + it.index}>Use the settings for {it.name}</span>
        {#if it.gone}<span class="gone" aria-hidden="true"></span>{/if}
        <button type="button" class="del" class:on={infoKey === it.key} aria-label={'Own settings of ' + it.name}
                aria-expanded={infoKey === it.key} aria-controls={infoKey === it.key ? 'info-card' : undefined}
                onclick={(e) => toggleInfo(it, e.currentTarget)}>{@html iconSvg('info', 16)}</button>
        <Toggle value={it.rule.on ? 1 : 0} labelledby={'act-' + it.index}
                onChange={(v) => put(it.index, { ...it.rule, on: Number(v) === 1 })} />
      </div>
    {/snippet}
  </DragList>
  </div>
  {#if infoItem}
    <InfoCard id="info-card" anchor={infoAnchor} items={ownList(infoItem.rule, values)} onClose={() => (infoKey = null)} />
  {/if}
{/if}

<style>
  .rm { display: grid; grid-template-columns: minmax(0, 1fr) auto; align-items: center; gap: 12px 24px; min-height: 62px; padding: 8px 18px; }
  .rm .label { font: 500 13.5px var(--s); color: var(--fg); }
  .rm .desc { margin-top: 1px; font: 12.5px var(--s); color: var(--fg3); }
  .hint { margin: 18px 2px 10px; font: 12.5px var(--s); color: var(--fg3); text-wrap: pretty; }
  h2 { margin: 34px 0 0 2px; font: 600 18px var(--s); color: var(--fg); }
  h2 + :global(.card) { margin-top: 12px; }
  .back { margin: 18px 0 12px; height: 30px; padding: 0 12px 0 8px; display: inline-flex; align-items: center; gap: 6px; border-radius: var(--srad);
          background: var(--chip); border: 1px solid var(--chipb); color: var(--fg); font: 13px var(--s); }
  .back:hover { border-color: var(--outline); }
  .ic { width: 24px; height: 36px; display: grid; place-items: center; color: var(--fg2); }
  .ic :global(svg.ic) { stroke-width: 1; }
  .open { min-width: 0; text-align: left; border-radius: var(--srad); display: block; cursor: pointer; }
  .open.off { opacity: .6; }
  .k, .d { display: block; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
  .k { font: 500 13.5px var(--s); color: var(--fg); }
  .d { margin-top: 1px; font: 12.5px var(--s); color: var(--fg3); }
  .chk { position: relative; display: flex; align-items: center; gap: 12px; cursor: default; }
  .del { width: 28px; height: 28px; display: grid; place-items: center; border-radius: var(--srad); color: var(--fg3); }
  .del:hover, .del.on { background: var(--hover); color: var(--fg); }
  /* A removed program's row slides out and folds shut, then the page drops it. */
  :global(.trow:has(.gone)) { pointer-events: none; overflow: hidden; animation: fold .45s .2s cubic-bezier(.4, 0, .2, 1) forwards; }
  @keyframes fold {
    0% { opacity: 1; max-height: 80px; }
    40% { opacity: 0; transform: translateX(24px); max-height: 80px; }
    100% { opacity: 0; transform: translateX(24px); max-height: 0; min-height: 0; padding-top: 0; padding-bottom: 0; border-top-width: 0; }
  }
  @media (prefers-reduced-motion: reduce) { :global(.trow:has(.gone)) { display: none; } }
  .sr-only { position: absolute; width: 1px; height: 1px; margin: -1px; padding: 0; overflow: hidden;
             clip: rect(0 0 0 0); white-space: nowrap; border: 0; }
</style>
