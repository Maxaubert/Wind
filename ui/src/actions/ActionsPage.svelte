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
  import { ruleGroups, programRows, isOwn, ownCount, withOwn, withoutOwn } from './actionsModel.js';
  let { rules = [], values = {}, open = -1, onRules = () => {}, onOpen = () => {}, onRemove = () => {},
        guard = (_k, _v, _values, apply) => apply(), announce = () => {}, extra = {} } = $props();

  const rule = $derived(rules[open]);
  const eff = $derived(rule ? { ...values, ...rule.set } : values);
  const put = (i, r) => onRules(rules.map((x, j) => (j === i ? r : x)));

  // --- The list. Ids stay with their rule when the order changes.
  const items = $derived.by(() => {
    const seen = new Map();
    return rules.map((r, index) => {
      const base = r.exe.toLowerCase() + ':' + r.when, n = seen.get(base) || 0;
      seen.set(base, n + 1);
      return { key: n ? base + '#' + n : base, name: r.exe, rule: r, index };
    });
  });
  const summary = (r) => {
    const n = ownCount(r);
    return (r.when === 'front' ? 'In front' : 'Running') + ', ' + (n === 0 ? 'no own settings yet' : n === 1 ? '1 own setting' : n + ' own settings');
  };

  // --- One program's page
  const WHEN = { key: '__when', type: 'select', label: 'Use these settings', desc: 'Running also counts behind other windows',
                 options: ['front', 'running'], optionLabels: { front: 'While in front', running: 'While running' } };
  const ON = { key: '__on', type: 'toggle', label: 'Active', desc: 'Turn off to use the normal settings' };
  const REMOVE = { key: '__remove', type: 'button', label: 'Remove program', desc: 'Deletes its own settings', btn: 'Remove', action: 'remove' };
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
  const flip = (row, v) => put(open, Number(v) === 1 ? withOwn(rule, row, { [row.key]: 1 }, values) : withoutOwn(rule, row));
  async function back() {
    const i = open;
    await onOpen(-1);
    await tick();
    document.querySelectorAll('.tlist .open')[i]?.focus();
  }
  // 'live': a program's engine applies by itself, so its row never offers a restart.
  const pageExtra = $derived({ ...extra, runningModel: 'live', onAction: () => onRemove(open) });
</script>

{#if rule}
  <button type="button" class="back" onclick={back}>{@html iconSvg('back', 16)}All programs</button>
  <Card>
    <SettingRow row={WHEN} value={rule.when} onChange={(v) => put(open, { ...rule, when: v })} />
    <SettingRow row={ON} value={rule.on ? 1 : 0} onChange={(v) => put(open, { ...rule, on: Number(v) === 1 })} />
    <SettingRow row={REMOVE} extra={pageExtra} />
  </Card>
  {#if rule.when === 'front'}
    <h2>This program only</h2>
    <Card>
      {#each programRows as r (r.key)}
        <SettingRow row={r} value={rule.set[r.key] ?? 0} onChange={(v) => flip(r, v)} />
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
{:else if rules.length}
  <p class="hint">A program in front wins over one that is only running. After that, the highest in the list wins. Drag to reorder.</p>
  <DragList {items} label="Programs" {announce} onRowClick={(it) => onOpen(it.index)}
            onReorder={(keys) => onRules(keys.map((k) => items.find((i) => i.key === k).rule))}>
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
        <button type="button" class="del" aria-label={'Remove ' + it.name} onclick={() => onRemove(it.index)}>{@html iconSvg('trash', 16)}</button>
        <Toggle value={it.rule.on ? 1 : 0} labelledby={'act-' + it.index}
                onChange={(v) => put(it.index, { ...it.rule, on: Number(v) === 1 })} />
      </div>
    {/snippet}
  </DragList>
{/if}

<style>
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
  .del:hover { background: var(--hover); color: var(--fg); }
  .sr-only { position: absolute; width: 1px; height: 1px; margin: -1px; padding: 0; overflow: hidden;
             clip: rect(0 0 0 0); white-space: nowrap; border: 0; }
</style>
