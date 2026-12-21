<!-- Copyright (c) 2026 Max Aubert. All rights reserved.
     Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary -->
<script>
  // Settings window: every change is written to the live ini at once (setConfig) and takes effect
  // immediately. `values` is what the ini holds right now; the program rules (Actions) are its `actions`.
  import { onMount, tick } from 'svelte';
  import './design/tokens.css';
  import '$shared/design/themes.css';
  import { groups } from './settings-schema.js';
  import { getSession, setConfig, openIni, exportDiagnostics, openRepo, windowControl, onMessage, post } from './bridge.js';
  import { fill } from './session.js';
  import { parseActions, writeActions } from './actions/actionsModel.js';
  import { themes, normalizePalette } from '$shared/design/themes.js';
  import { droppedBinds } from './lib/keybindRules.js';
  import { capturing } from '$shared/lib/capture.js';
  import TitleBar from './shell/TitleBar.svelte';
  import Sidebar from '$shared/shell/Sidebar.svelte';
  import UpdateButton from '$shared/update/UpdateButton.svelte';
  import UpdatePanel from '$shared/update/UpdatePanel.svelte';
  import { update, check as checkUpdate, listen as listenUpdate, useBridge, installFailed } from '$shared/update/update.svelte.js';
  useBridge({ post, onMessage, windowControl });
  import ScrollChip from '$shared/shell/ScrollChip.svelte';
  import Banner from '$shared/shell/Banner.svelte';
  import Card from '$shared/shell/Card.svelte';
  import SettingRow from './controls/SettingRow.svelte';
  import Prompt from '$shared/prompts/Prompt.svelte';
  import Results from '$shared/search/Results.svelte';
  import ActionsPage from './actions/ActionsPage.svelte';
  import AddProgram from './actions/AddProgram.svelte';
  import ItemListsPage from '$shared/tray/ItemListsPage.svelte';
  import * as trayModel from './tray/trayModel.js';
  import { search } from '$shared/search/search.js';

  // Replaced at build time with src/version.h's WIND_VERSION_STR (vite.config.js); empty in tests.
  const VERSION = typeof __WIND_VERSION__ === 'string' ? __WIND_VERSION__ : '';

  let values = $state({});
  let activeId = $state('hotkeys');   // Settings opens on Hotkeys
  let loaded = $state(false);
  let main = $state();
  let maximized = $state(false);

  const top = groups.filter((g) => !g.bottom);
  const bottom = groups.filter((g) => g.bottom);   // below the sidebar divider
  const group = $derived(groups.find((g) => g.id === activeId) || groups[0]);

  // The built-in theme (uiPalette, a global key) picks the token block in design/themes.css. Always dark (#324).
  // Until the session is loaded, use the palette the host injected with the first-paint config (window.__windInit),
  // so the very first frame already has the user's theme instead of Wind grey's tokens.
  const initPalette = normalizePalette(window.__windInit && window.__windInit.values && window.__windInit.values.uiPalette);
  const palette = $derived(loaded ? normalizePalette(values.uiPalette) : initPalette);

  // --- Screen-reader announcements ------------------------------------------------------------
  let announcement = $state('');
  function announce(msg) { announcement = announcement === msg ? msg + '​' : msg; }

  // --- Loading --------------------------------------------------------------------------------
  let dropped = $state([]);
  let runningModel = $state('');   // the engine the live Wind process runs (read once at launch)
  async function load(session) {
    const s = session || await getSession();
    const v = fill(s.values);
    // Binds from an older version that the safety rules now refuse (#285): reset once, say why.
    const found = droppedBinds(v);
    if (found.length) {
      for (const d of found) for (const k of d.keys) { v[k] = '0'; setConfig(k, '0'); }
      dropped = found;
    }
    // The open program's page follows the program, not its place in the list: an outside edit (the
    // ini file, the tray) can add or remove rules before it. Gone: back to the list.
    const was = openRule >= 0 ? rules[openRule] : null;
    values = v;
    if (was) {
      const now = parseActions(v.actions);
      const i = now.findIndex((r) => r.when === was.when && r.exe.toLowerCase() === was.exe.toLowerCase());
      if (i !== openRule) openRule = i;
    }
    // Opened by WindTray: its startup check (--update) shows the update panel at once; after a restart
    // to update that did not install (--update-failed <version>) the panel says so.
    if (s.openUpdate && !loaded) {
      const o = String(s.openUpdate);
      if (o.startsWith('failed:')) installFailed(o.slice(7));
      else checkUpdate(true);
    }
    // The host reports the engine Wind really runs; the ini only says what it will run next start.
    if (!runningModel) runningModel = s.runningModel || String(v.model);
    loaded = true;
  }

  // --- Changes --------------------------------------------------------------------------------
  // Smooth transform scaling notice (#441, formerly the High resolution cursor toggle): choosing Smooth asks first, unless the user opted out
  // (uiHighResNoticeOff, a global UI-only key). Every row that renders the key (page, search,
  // a program's page) comes here: `apply` stores the choice wherever it belongs.
  let highResPrompt = $state(null);   // the pending apply(), null = closed
  let highResSkip = $state(false);
  function acceptHighRes() {
    const go = highResPrompt;
    if (highResSkip) set('uiHighResNoticeOff', '1');
    highResPrompt = null; highResSkip = false;
    go();
  }
  function cancelHighRes() { highResPrompt = null; highResSkip = false; }
  function guard(key, val, current, apply) {
    if (key === 'txSamplingMode' && Number(val) === 1 && Number(current.txSamplingMode) !== 1 &&
        String(values.uiHighResNoticeOff) !== '1') { highResSkip = false; highResPrompt = apply; return; }
    apply();
  }
  let writes = 0;   // counts the page's own changes, so a re-read that started before one is dropped
  function set(key, val) { writes++; values = { ...values, [key]: val }; setConfig(key, val); }
  function change(key, val) {
    if (key === 'model') announce('Magnifier model set to ' + val + '. Some display options changed.');
    if (key === 'uiPalette') announce('Theme ' + (themes.find((t) => t.id === val)?.label ?? val));
    guard(key, val, values, () => set(key, val));
  }
  // Keybind captures.
  function live(patch) {
    for (const k of Object.keys(patch)) setConfig(k, patch[k]);
    values = { ...values, ...patch };
  }
  // The ini is shared with the tray flyout and hand edits, so the page can fall behind it. Re-read it
  // when the window regains focus (that is when the user comes back from the flyout or an editor),
  // and after a failed write (the page then shows a value the ini never took). Only a real
  // difference touches the page, so nothing flickers.
  async function refresh() {
    if (!loaded) return;
    // Coming back from the file picker in Add a program fires this, and the picked program is saved
    // while the read is under way: the read then holds the old list and must not put it back.
    const before = writes;
    const s = await getSession();
    if (writes !== before) return;
    if (JSON.stringify(fill(s.values)) === JSON.stringify(values)) return;
    await load(s);
  }
  let restartError = $state(false);
  let writeError = $state('');
  onMount(() => {
    const offs = [
      listenUpdate(),
      onMessage((m) => { if (m && m.type === 'configWriteFailed') { writeError = m.key || 'a setting'; refresh(); } }),
      // Maximized: no window outline (the host reports the state on every resize).
      onMessage((m) => { if (m && m.type === 'windowState') { maximized = !!m.maximized; document.documentElement.toggleAttribute('data-maximized', maximized); } }),
      onMessage((m) => {
        if (m && m.type === 'restartFailed') {
          values = { ...values, model: runningModel }; setConfig('model', runningModel);
          restartError = true;
        }
      }),
    ];
    (async () => {
      await load();
      // Start on the page, not on the window buttons (#514): focus the page region, named after its
      // heading, unless the user already put focus somewhere.
      await tick();
      if (main && (!document.activeElement || document.activeElement === document.body)) main.focus({ preventScroll: true });
    })();
    window.addEventListener('focus', refresh);
    return () => { offs.forEach((o) => o()); window.removeEventListener('focus', refresh); };
  });

  // --- Actions --------------------------------------------------------------------------------
  const rules = $derived(parseActions(values.actions));
  let openRule = $state(-1);       // the program whose page is open, -1 = the list
  let adding = $state(false);      // the Add a program dialog
  const program = $derived(activeId === 'actions' ? rules[openRule] : undefined);
  const setRules = (r) => set('actions', writeActions(r));
  async function showRule(i) {
    openRule = i;
    await tick();
    if (main) { main.scrollTop = 0; main.focus({ preventScroll: true }); }
  }
  async function addProgram(exe) {
    adding = false;
    let i = rules.findIndex((r) => r.when === 'front' && r.exe.toLowerCase() === exe.toLowerCase());
    if (i < 0) { i = rules.length; setRules([...rules, { exe, when: 'front', on: true, set: {} }]); }
    clearSearch();
    await select('actions');
    await showRule(i);
  }
  // The hold-to-confirm button on the program's page is the confirmation. The rule is saved as gone at
  // once; the list draws it one more time while its row folds away.
  let leaving = $state(null);
  let leavingTimer = 0;
  async function removeProgram(i) {
    const name = rules[i].exe;
    clearTimeout(leavingTimer);
    leaving = { index: i, rule: rules[i] };
    leavingTimer = setTimeout(() => (leaving = null), 900);
    setRules(rules.filter((_, j) => j !== i));
    announce('Removed ' + name);
    await showRule(-1);
  }

  // --- Search ---------------------------------------------------------------------------------
  let query = $state('');
  const results = $derived(search(groups, query));
  const searching = $derived(query.trim() !== '');
  const searchInput = () => document.querySelector('.side .search input');
  function onSearch(q) { query = q; }
  function clearSearch() { query = ''; const i = searchInput(); if (i) i.value = ''; }
  // A result's control is the real one; a row hidden on its page by showIf (it only applies under another
  // setting) shows dimmed, like the rest of the app shows a gated control.
  const isDisabled = (r) => !visible(r) || isOff(r);
  // Enter or Down in the search box moves into the best result's control (Tab then walks the rest).
  function focusFirstResult() {
    const c = main && main.querySelector('.res .hit button, .res .hit input, .res .hit select, .res .hit [tabindex="0"]');
    if (c) c.focus();
  }
  function onKeydown(e) {
    if (capturing()) return;   // the keys belong to the binding being recorded
    const mod = e.ctrlKey && !e.altKey && !e.shiftKey;
    if (mod && e.key.toLowerCase() === 'f') { e.preventDefault(); const i = searchInput(); if (i) { i.focus(); i.select(); } return; }
    if (e.key === 'Escape' && (searching || e.target === searchInput())) {
      e.preventDefault(); clearSearch(); if (main) main.focus({ preventScroll: true }); return;
    }
    if ((e.key === 'Enter' || e.key === 'ArrowDown') && e.target === searchInput() && results.length) { e.preventDefault(); focusFirstResult(); return; }
    if (mod && e.key.toLowerCase() === 'q') { e.preventDefault(); windowControl('quitWind'); }
  }

  // --- Navigation -----------------------------------------------------------------------------
  let navigated = $state(false);   // the page cross-fade stays off until the first navigation (none on first paint)
  async function select(id) {
    navigated = true;
    activeId = id; openRule = -1;
    await tick();
    if (main) { main.scrollTop = 0; main.focus({ preventScroll: true }); }
  }
  function onAction(a) {
    if (a === 'openIni') openIni();
    else if (a === 'exportDiagnostics') exportDiagnostics();
    else if (a === 'addProgram') adding = true;
    else if (a === 'checkUpdate') checkUpdate();
  }
  // offIf: the row stays in place but dimmed and inert while another setting has that value (#427).
  const isOff = (r) => !!r.offIf && String(values[r.offIf.key]) === String(r.offIf.eq);
  const visible = (r) => !r.showIf || (r.showIf.ne !== undefined ? String(values[r.showIf.key]) !== String(r.showIf.ne) : String(values[r.showIf.key]) === String(r.showIf.eq));
  // Advanced rows show on their page only while the global switch is on; search results show them always.
  const advOn = $derived(Number(values.showAdvanced) === 1);
  const shown = (r) => visible(r) && (!r.adv || advOn);
  const extra = $derived({
    runningModel, version: VERSION, onRepo: openRepo,
    onAction,
    onRestart: () => { restartError = false; windowControl('restartWind'); },
  });
</script>

<svelte:window onkeydown={onKeydown} />

<div class="wnd app" class:pending={!loaded} data-palette={palette}>
  <div class="body">
    <Sidebar groups={top} {bottom} active={searching ? '' : activeId} version={VERSION} {query} {onSearch} searchHint="Ctrl F"
             onSelect={(id) => { clearSearch(); select(id); }}>
      {#snippet footer()}<UpdateButton />{/snippet}
    </Sidebar>
    <main class="main" data-page={searching ? 'search' : group.id} bind:this={main} tabindex="-1" aria-label={searching ? 'Search results' : program ? program.exe : group.label}>
      {#key searching ? '?search' : activeId}
      <div class="page" class:fade={navigated}>
      {#if searching}
        <Results Row={SettingRow} {results} {query} {values} {extra} {live} onChange={change} onSet={change} {isDisabled} />
      {:else}
      <Banner title={program ? program.exe : group.label} icon={group.icon}
              description={program ? 'Change a setting to give this program its own' : group.desc} />
      {#each program ? [] : group.cards as card, i (group.id + i)}
        {@const rows = card.rows.filter(shown)}
        {#if rows.length}
        <Card caption={card.caption}>
          {#each rows as r (r.key)}
            <SettingRow row={r} value={values[r.key]} {values} {extra} {live} disabled={isOff(r)}
                        onChange={(v) => change(r.key, v)} onSet={change} />
          {/each}
        </Card>
        {/if}
      {/each}
      {#if group.custom === 'tray'}
        <ItemListsPage {values} onChange={change} {announce} model={trayModel} where="in the tray" />
      {:else if group.custom === 'actions'}
        <ActionsPage {rules} {values} open={openRule} onRules={setRules} onOpen={showRule} onRemove={removeProgram} {leaving}
                     {guard} {announce} {extra} />
      {/if}
      {/if}
      </div>
      {/key}
      <div class="tail"></div>
    </main>
    <ScrollChip target={main} />
  </div>
  <!-- After the page in the DOM, drawn on top by grid-row (#514): see TitleBar.svelte. -->
  <TitleBar {maximized} onMinimize={() => windowControl('minimize')} onMaximize={() => windowControl('maximize')} onClose={() => windowControl('close')} />
  <div class="sr-only" role="status" aria-live="polite" aria-atomic="true">{announcement}</div>

  {#if highResPrompt}
    <Prompt id="hires" title="Smooth scaling is experimental"
            text="It makes the zoomed image and the pointer smoother. Windows smooths the image as it scales it, which can make the view and pointer shake slightly while you zoom. Wind compensates as well as it can, but this limits some features, such as the zoom glide after you let go, which stops a little early."
            checkLabel="Don't show this again" bind:checked={highResSkip}
            onEsc={cancelHighRes}
            buttons={[{ label: 'Cancel', onClick: cancelHighRes },
                      { label: 'Use Smooth', kind: 'primary', onClick: acceptHighRes }]} />
  {/if}
  {#if update.open}<UpdatePanel version={VERSION || '0.34.0'} hint="Download opens the release page. Run Wind-Setup-x64.exe from there." />{/if}
  {#if adding}<AddProgram onPick={addProgram} onClose={() => (adding = false)} />{/if}

  {#if restartError}
    <Prompt id="rst" title="Couldn't restart Wind"
            text="Wind.exe could not be launched. The magnifier is still running with the previous engine."
            onEsc={() => (restartError = false)}
            buttons={[{ label: 'Close', kind: 'primary', onClick: () => (restartError = false) }]} />
  {/if}
  {#if dropped.length}
    <Prompt id="drop" title="Some keybinds were removed"
            text={'Wind no longer allows binds that would stop you typing a key or clash with Windows, so these are now unbound: ' + dropped.map((d) => d.label).join(', ') + '. Set them again with a modifier such as Ctrl, Alt or Win.'}
            onEsc={() => (dropped = [])}
            buttons={[{ label: 'OK', kind: 'primary', onClick: () => (dropped = []) }]} />
  {/if}
  {#if writeError}
    <Prompt id="wr" title="Couldn't save the setting"
            text={'Wind could not write "' + writeError + '" to its settings file, so the change did not stick. Another program may be holding the file. Try again in a moment.'}
            onEsc={() => (writeError = '')}
            buttons={[{ label: 'Close', kind: 'primary', onClick: () => (writeError = '') }]} />
  {/if}
</div>

<style>
  /* Hidden until the session is loaded, so no empty controls flash; the host paints the theme background behind it. */
  .app.pending { visibility: hidden; }
  .app { --side-w: 240px; width: 100vw; height: 100vh; display: grid; grid-template-rows: 38px 1fr; position: relative; overflow: hidden; }
  .body { display: grid; grid-template-columns: var(--side-w) minmax(0, 1fr); min-height: 0; grid-row: 2; }
  .app > :global(.tb) { grid-row: 1; }   /* the title bar follows the page in the DOM but sits on top */
  /* Narrow window: the sidebar moves above the page as a wrapped strip instead of eating the content. */
  @media (max-width: 700px) {
    .app { --side-w: 0px; }
    .body { grid-template-columns: minmax(0, 1fr); grid-template-rows: auto minmax(0, 1fr); }
  }
  .body { position: relative; }   /* the scroll chip sits on the right edge of the page column */
  /* No native scrollbar on the page: ScrollChip shows the position instead (#329). */
  /* The page is a size container: --gx is the side gutter (smaller when narrow) and caps the content at 960px on wide windows. */
  .main { position: relative; min-height: 0; min-width: 0; overflow-y: auto; overflow-x: hidden; padding: 0; outline: none; scrollbar-width: none;
          container-type: inline-size; }
  .page, .tail { --gx: max(clamp(16px, 4cqw, 40px), calc((100cqw - 960px) / 2)); padding-inline: var(--gx); }
  :is(.main[data-page="tray"], .main[data-page="actions"]) :global(.banner + .card) { margin-top: 20px; }   /* k01: a caption-less first card sits 20px under the band */
  .page.fade { animation: pagein var(--dur-fast) var(--ease); }
  @keyframes pagein { from { opacity: 0; } }
  .tail { height: 48px; padding: 0; }
  /* About: its one card sits centred in the space under the banner, not right up against it (as on the Mac, #531). */
  .main[data-page="about"] .page { min-height: calc(100% - 48px); display: flex; flex-direction: column; }
  /* The About card and the Updates card under it, centred together as one group. */
  .main[data-page="about"] .page > :global(.card) { margin-block: 0; }
  .main[data-page="about"] .page > :global(.card:nth-child(1 of .card)) { margin-top: auto; }
  .main[data-page="about"] .page > :global(.card:nth-last-child(1 of .card)) { margin-bottom: auto; }
  .main[data-page="about"] .page > :global(.card + .card) { margin-top: 14px; }
  .sr-only { position: absolute; width: 1px; height: 1px; margin: -1px; padding: 0; overflow: hidden;
             clip: rect(0 0 0 0); white-space: nowrap; border: 0; }
</style>
