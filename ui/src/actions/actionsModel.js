// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// Pure model of the Actions page: settings that differ while a program is running or in front. The text
// format is the core's (src/config/actions.h), one ini key for every rule:
//   <exe>:<front|running>:<on|off>:<key>=<value>,<key>=<value>|<next rule>
// A setting is the program's own when the rule stores it, whatever its value; every other setting follows
// the global one, also when that changes later. No DOM, no bridge.
import { groups, bindKeys } from '../settings-schema.js';
import { unitsOf } from '../lib/bindings.js';

const RULE_PAGES = ['hotkeys', 'zoom', 'view'];
// The pages whose rows a program can have its own values for.
export const ruleGroups = groups.filter((g) => RULE_PAGES.includes(g.id));

// Switches that only exist per program, while it is in front. Own and reset work as on every other row.
export const programRows = [
  { key: 'appMouseLocked', type: 'toggle', label: 'Mouse-locked game', desc: 'For games that hold the pointer still' },
  { key: 'appShareKeys', type: 'toggle', label: 'Share zoom keys', desc: 'Zoom keys also reach this program' },
  { key: 'appAnchor', type: 'toggle', label: 'Anchor to centre', desc: 'Keeps the zoomed view on the middle of the screen' },
];

// [{ exe, when: 'front' | 'running', on, set: { key: value } }] in priority order. Malformed parts are skipped.
export function parseActions(text) {
  const out = [];
  for (const part of String(text ?? '').split('|')) {
    const f = part.split(':').map((s) => s.trim());
    if (f.length !== 4 || !f[0] || !['front', 'running'].includes(f[1]) || !['on', 'off'].includes(f[2])) continue;
    const set = {};
    for (const kv of f[3].split(',')) {
      const i = kv.indexOf('=');
      if (i > 0) set[kv.slice(0, i).trim()] = kv.slice(i + 1).trim();
    }
    out.push({ exe: f[0], when: f[1], on: f[2] === 'on', set });
  }
  return out;
}
export const writeActions = (rules) => rules.map((r) =>
  [r.exe, r.when, r.on ? 'on' : 'off', Object.entries(r.set).map(([k, v]) => k + '=' + v).join(',')].join(':')).join('|');

// Every ini key behind a row: a keybind row stores and resets all of its keys together.
export const keysOf = (row) =>
  (row.type === 'keybind' ? [...new Set([...bindKeys(row), ...(row.onKey ? [row.onKey] : [])])] : [row.key]);
export const isOwn = (rule, row) => keysOf(row).some((k) => k in rule.set);
export const ownCount = (rule) =>
  [...ruleGroups.flatMap((g) => g.cards.flatMap((c) => c.rows)), ...(rule.when === 'front' ? programRows : [])]
    .filter((r) => isOwn(rule, r)).length;

// The program's own settings as { label, value } text, in page order, for the info card. `values` are the
// global ones; the rule's own values go on top.
export function ownList(rule, values) {
  const eff = { ...values, ...rule.set };
  const rows = [...(rule.when === 'front' ? programRows : []), ...ruleGroups.flatMap((g) => g.cards.flatMap((c) => c.rows))];
  return rows.filter((r) => isOwn(rule, r)).map((r) => ({ label: r.label, value: valueText(r, eff) }));
}
function valueText(row, v) {
  const x = v[row.key];
  if (row.type === 'keybind') {
    let units = [];
    try { units = unitsOf(row, v); } catch { /* a row with its own layout (pan) */ }
    return units.length ? units.map((u) => u.caps.join(' + ')).join(', ') : (row.key === '__pan' ? 'Own keys' : 'None');
  }
  if (row.type === 'toggle') return String(x) === '1' ? 'On' : 'Off';
  if (row.optionLabels) return row.optionLabels[x] ?? String(x);
  if (row.type === 'slider') return String(x) + (row.unit || '');
  return String(x ?? '');
}

// The rule with `patch` stored for `row`; the row's other keys keep the value they have now.
export function withOwn(rule, row, patch, values) {
  const set = { ...rule.set };
  for (const k of keysOf(row)) set[k] = String(patch[k] ?? set[k] ?? values[k] ?? '0');
  return { ...rule, set };
}
export function withoutOwn(rule, row) {
  const set = { ...rule.set };
  for (const k of keysOf(row)) delete set[k];
  return { ...rule, set };
}
