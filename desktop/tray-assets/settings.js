import {strings} from './labels.mjs';
import {setupSample} from './sample.mjs';
import {remainingSeconds, sourceHint, sourceOptions, selected, plainLabel, settingGroups, formatSummary, windowControls, bindChoice, bindCommand, commandContext, bindPower, confirmationAllows, decisionToken, nextTab, performanceView, backendLabel, RequestGate} from './settings-model.mjs';
const $ = id => document.getElementById(id);
const setText = (element, value) => { if (element.textContent !== value) element.textContent = value; };
const params = new URLSearchParams(location.search);
const demo = !window.__TAURI__ && params.has('demo');
const gate = new RequestGate();
let data = null, language = 'en', deadline = null, reading = null;
let actionError = '', connectionError = '';
const tabs = Array.from(document.querySelectorAll('[role=tab]'));
let reloadCatalogues = false;
function activateTab(tab, focus = false) {
 if (deadline || !tab) return;
 sample.close();
 for (const item of tabs) {
  const active = item === tab;
  item.setAttribute('aria-selected', String(active));
  item.tabIndex = active ? 0 : -1;
  $(item.getAttribute('aria-controls')).hidden = !active;
 }
 document.querySelector('main').scrollTop = 0;
 if (focus) tab.focus();
}
tabs.forEach((tab, index) => {
 tab.addEventListener('click', () => activateTab(tab));
 tab.addEventListener('keydown', event => {
  const destination = nextTab(index, event.key, tabs.length);
  if (destination === null) return;
  event.preventDefault();
  activateTab(tabs[destination], true);
 });
});
for (const shortcut of document.querySelectorAll('[data-goto]')) {
 shortcut.addEventListener('click', () => {
  activateTab($('tab-' + shortcut.dataset.goto), true);
  if (shortcut.id === 'module-help') {
   $('addon-guide').open = true;
   $('addon-guide').querySelector('summary').focus();
  }
  if (shortcut.id === 'format-tip' || shortcut.id === 'pick-for-capture') ($('source').disabled ? $('refresh') : $('source')).focus();
 });
}
const t = key => strings[language][key];
const sample = setupSample(t);
let sceneRequested = false;
function localize(code) {
 language = String(code).toLowerCase().startsWith('ru') ? 'ru' : 'en'; document.documentElement.lang = language;
 document.title = t('title');
 for (const el of document.querySelectorAll('[data-label]')) el.setAttribute('aria-label', t(el.dataset.label));
 for (const el of document.querySelectorAll('button[data-label]')) el.title = t(el.dataset.label);
 for (const el of document.querySelectorAll('[data-i18n]')) setText(el, t(el.dataset.i18n));
}
function renderError() {
 const runtime = data?.snapshot.runtime;
 const message = actionError || connectionError || runtime?.last_error || (runtime?.capture_recovery?.state === 'blocked' ? runtime.reason : '') || '';
 $('error').textContent = String(message); $('error').hidden = !message;
}
function error(message) { actionError = String(message); renderError(); }
function options(select, entries = [], placeholder = false) {
 const signature = JSON.stringify([entries, placeholder, language]);
 if (select.dataset.entries !== signature) {
  const nodes = entries.filter(e => e.checked !== null).map(e => {
   const option = document.createElement('option'); option.value = e.id; option.textContent = plainLabel(e.label); option.disabled = !e.enabled; return option;
  });
  if (placeholder || !nodes.length) { const option = document.createElement('option'); option.value = ''; option.textContent = nodes.length ? t('choose') : t('none'); option.disabled = true; nodes.unshift(option); }
  select.replaceChildren(...nodes); select.dataset.entries = signature;
 }
 const value = selected(entries)?.id || '';
 // Keep the user's choice on screen until we get the authoritative snapshot.
 if (!gate.pending && select.value !== value) select.value = value;
 select.disabled = !!gate.pending || !!data?.busy || !!data?.model.confirmation_pending || !entries.some(e => e.enabled);
}
function countdown() {
 if (!deadline) return;
 const remaining = remainingSeconds(deadline);
 $('countdown').textContent = remaining ? t('remaining')(remaining) : t('restoring');
 $('keep').disabled = !remaining || !!gate.pending || !!data?.busy;
}
function renderPerformance(runtime, selection) {
 const inGame = selection?.id === 'model:backend:full-direct';
 const {sample, live, backend, cap, fps, fallback, gpuUnavailable, direct} = performanceView(runtime, inGame);
 const name = backendLabel(backend, strings[language]);
 const unit = (value, suffix, digits = 1) => Number.isFinite(value)
  ? value.toLocaleString(language, {minimumFractionDigits:digits, maximumFractionDigits:digits}) + '\u00a0' + t(suffix)
  : '—';
 const observed = Date.parse(sample?.observed_at);
 const status = live ? t('current') : sample
  ? [t('lastSample'), Number.isFinite(observed) && new Date(observed).toLocaleTimeString(language)].filter(Boolean).join(' · ')
  : runtime.frame_rates?.state === 'warming-up' ? t('warm') : t('stale');
 const display = sample?.refresh_hz > 0 ? unit(sample.refresh_hz, 'hz', 0) : '';
 const pacing = sample?.pacing === 'timer' ? t('timer') : sample?.pacing === 'vsync' ? 'VSync' : '';
 const overlay = selection?.id === 'model:backend:overlay';
 const automatic = selection?.id === 'model:backend:full-auto';
 $('addon-info').hidden = !inGame || !data.bundled_addon;
 $('addon-guide').hidden = direct;
 if (direct || $('addon-info').hidden) $('addon-guide').open = false;
 $('module-help').hidden = $('addon-info').hidden || direct;
 const hint = inGame ? t('directMode')
  : direct ? '' : overlay ? t('lightweight') :
  runtime.gpu?.state === 'unavailable' && runtime.compatibility?.state === 'unavailable' ? runtime.gpu.reason :
  automatic && fallback ? t('fallback') :
  gpuUnavailable && selection?.id === 'model:backend:full-gpu' ? t('gpuMissing') : automatic ? t('captureAuto') : '';
 $('readout').hidden = inGame && !sample;
 $('rate-help').hidden = inGame;
 setText($('speed-label'), t(sample ? 'frameRate' : 'processing'));
 setText($('backend-status'), hint || '');
 setText($('rate-status'), status);
 setText($('fresh-fps'), unit(sample?.fresh_frame_fps, 'fps'));
 setText($('present-fps'), unit(sample?.present_fps, 'fps'));
 setText($('measurement'), [name, display, pacing].filter(Boolean).join(' · '));
 const gaps = Number.isFinite(sample?.fresh_interval_p95_ms) && Number.isFinite(sample?.fresh_interval_max_ms);
 setText($('gaps'), gaps ? t('p95') + ' ' + unit(sample.fresh_interval_p95_ms, 'ms') + ' · ' + t('max') + ' ' + unit(sample.fresh_interval_max_ms, 'ms') : '');
 const repeated = Number.isFinite(sample?.fresh_frame_fps) && sample.present_fps > 1.5 * sample.fresh_frame_fps;
 setText($('rate-note'), [cap && t('cap')(cap), repeated && t('repeats')].filter(Boolean).join(' '));
 const keys = ['acquire','release','swap'];
 $('timing').hidden = !keys.some(key => Number.isFinite(sample?.[key+'_ms']));
 for (const key of keys) {
  const ms = sample?.[key+'_ms'];
  $(key).parentElement.hidden = !Number.isFinite(ms);
  setText($(key), unit(ms, 'ms', 2));
 }
 const summary = sample ? [live ? t('current') : t('last'), unit(fps, 'fps')].filter(Boolean).join(' · ')
  : direct ? name : '';
 setText($('speed-summary'), summary);
}
function renderFraming(group, busy) {
 if ($('scaling').dataset.mode !== (group ? 'game' : 'window')) {
  $('framing').hidden = !group;
  $('scaling').dataset.mode = group ? 'game' : 'window';
  if (group) $('framing').after($('scaling'));
  else $('screen').append($('scaling'));
 }
 if (!group) return;
 const current = selected(group.entries);
 for (const button of document.querySelectorAll('[data-frame]')) {
  const entry = group.entries.find(e => e.id === 'model:framing:' + button.dataset.frame);
  button.disabled = busy || !entry?.enabled;
  button.setAttribute('aria-pressed', String(!!entry?.checked));
  setText(button.firstElementChild, plainLabel(entry?.label));
 }
 const descriptions = {native:'frameOriginal',fit43:'frameFit',crop43:'frameCrop'};
 setText($('frame-help'), t(descriptions[current?.id.split(':')[2]] || 'frameCustom'));
}
function render(next) {
 data = next; localize(next.language);
 const model = data.model, snapshot = data.snapshot, runtime = snapshot.runtime, groups = settingGroups(model);
 setText($('status'), gate.pending ? t('working') : plainLabel(model.status));
 $('status').dataset.state = runtime.phase === 'active' && runtime.effect_active && runtime.surface_visible
  ? 'active' : runtime.phase?.includes('error') ? 'error' : model.wants_off ? 'waiting' : 'off';
 renderPower(model, gate.pending || data.busy || connectionError, t('turnOff'));
 $('power').classList.toggle('pause', !!model.wants_off && !!model.automatic?.checked && runtime.phase === 'waiting-source' &&
  !gate.pending && !data.busy && !connectionError && !model.confirmation_pending);
 setText($('testcard'), model.testcard_label || t('testcard'));
 const hasSource = !!selected(model.sources);
 $('source-help').classList.toggle('guidance', snapshot.config.capture?.transfer === 'direct' && runtime.phase !== 'active');
 setText($('source-help'), sourceHint(next, sceneRequested, strings[language]));
 options($('source'), sourceOptions(model), !hasSource && !model.automatic?.checked); options($('effect'), model.effects); options($('shape'), groups.shape?.entries); options($('backend'), groups.backend?.entries);
 const backend = selected(groups.backend?.entries);
 const inGame = backend?.id === 'model:backend:full-direct';
 options($('quick-backend'), groups.backend?.entries);
 const convex = selected(groups.shape?.entries)?.id === 'model:shape:convex';
 $('cursor-note').hidden = !inGame || !convex;
 $('pick-for-capture').hidden = !inGame || !convex || !model.automatic?.checked;
 renderFraming(inGame && groups.framing, !!gate.pending || !!data.busy || !!model.confirmation_pending);
 sample.update(selected(model.effects), selected(groups.shape?.entries), backend?.id === 'model:backend:overlay');

 for (const group of groups.extra) {
  const key = group.entries.find(e => e.checked !== null && e.id.split(':').length > 2)?.id.split(':')[1]; if (!key) continue;
  const extras = ['input','dar','scale'].includes(key) ? $('geometry') : $('extra-settings');
  let select = document.getElementById(`extra-${key}`);
  if (!select) {
   const label = document.createElement('label'); label.className = 'field';
   const name = document.createElement('span'); name.textContent = group.label;
   const choice = document.createElement('span'); choice.className = 'choice';
   select = document.createElement('select'); select.id = `extra-${key}`;
   bindChoice(select, action, context, restoreChoice);
   choice.append(select); label.append(name, choice); extras.append(label);
   const help = document.createElement('p'); help.className = 'help'; help.id = `help-${key}`; extras.append(help);
  }
  options(select, group.entries);
  setText(select.closest('label').firstElementChild, group.label);
  const help = $(`help-${key}`);
  const hints = group.entries.filter(e => e.checked === null).map(e => plainLabel(e.label));
  if (key === 'hotkeys' && hints.length) {
   const guide = $('key-guide');
   const signature = JSON.stringify(hints);
   if (guide.dataset.keys !== signature) {
    guide.replaceChildren();
    for (const hint of hints) {
     const [keys, description] = hint.split(' — ');
     const row = document.createElement('div'), label = document.createElement('dt'), value = document.createElement('dd');
     label.textContent = description || hint;
     value.textContent = description ? keys : '';
     row.append(label, value); guide.append(row);
    }
    guide.dataset.keys = signature;
   }
   select.setAttribute('aria-describedby', guide.id);
   continue;
  }
  setText(help, [key === 'dar' ? t('darHelp') : '', ...hints].filter(Boolean).join(' · '));
  if (help.textContent) select.setAttribute('aria-describedby', help.id); else select.removeAttribute('aria-describedby');
 }
 for (const button of document.querySelectorAll('[data-action]')) {
  const entry = groups.format?.entries.find(e => e.id === button.dataset.action);
  button.disabled = !!gate.pending || !!data.busy || (!!model.confirmation_pending && !confirmationAllows(button.dataset.action)) || (entry ? !entry.enabled : false);
 }
 $('refresh').disabled = !!gate.pending || !!data.busy || !!model.confirmation_pending;
 const {fullscreen, owned, active, format:canRestore, help} = windowControls(data, strings[language]);
 for (const button of document.querySelectorAll('.fullscreen')) {
  button.hidden = !fullscreen;
  button.disabled = !fullscreen?.enabled || !!gate.pending || !!data.busy || !!model.confirmation_pending;
  button.dataset.command = fullscreen?.id || '';
  setText(button, plainLabel(fullscreen?.label));
 }
 $('original').hidden = !canRestore;
 $('window43').hidden = inGame || owned || !hasSource || (runtime.format_active && snapshot.config.aspect.method === 'window');
 $('system43').closest('details').hidden = inGame || owned;
 $('capture-settings').hidden = !inGame;
 setText($('window-help'), help);
 const quick = $('quick-format');
 quick.hidden = owned || (!canRestore && (inGame || !hasSource));
 quick.disabled = canRestore ? $('original').disabled : $('window43').disabled;
 quick.dataset.command = canRestore ? 'model:format:off' : 'model:format:window';
 setText(quick, t(canRestore ? 'original' : 'quick43'));
 setText($('format-label'), t(inGame && groups.framing && !owned ? 'framing' : hasSource || owned ? 'screen' : 'format'));
 $('autostart').checked = !!data.autostart.enabled; $('autostart').disabled = !!gate.pending || !!data.busy || !!model.confirmation_pending || !data.autostart.can_toggle;
 setText($('autostart-help'), data.autostart.reason || '');
 renderPerformance(runtime, backend);
 const client = runtime.source_client;
 $('format-tip').hidden = hasSource;
 $('format-status').hidden = !hasSource && !canRestore && !owned;
 const summary = formatSummary(snapshot, hasSource, strings[language]);
 const changed = snapshot.config.aspect.enabled && snapshot.config.aspect.method === 'window' && !runtime.format_active;
 const reason = runtime.format_reason || (changed ? t('formatChanged') : '');
 setText($('format-status'), reason ? summary + ' · ' + reason : summary);
 const actualWindow = hasSource && !active && !owned && (!canRestore || (runtime.format_active && snapshot.config.aspect.method === 'window'));
 const frame = inGame && !owned && groups.framing;
 setText($('format-summary'), frame ? plainLabel(selected(frame.entries)?.label || t('customFrame')) :
   actualWindow && client?.width && client.height ? client.width + ' × ' + client.height : summary);
 renderError();
 const newDeadline = snapshot.confirmation_deadline;
 $('confirmation').hidden = !newDeadline;
 $('tabs').hidden = !!newDeadline;
 const previous = deadline;
 deadline = newDeadline;
 $('revert').disabled = !!gate.pending || !!data.busy;
 countdown();
 if (newDeadline && newDeadline !== previous) {
  sample.close();
  for (const panel of document.querySelectorAll('[role=tabpanel]')) panel.hidden = true;
  document.querySelector('main').scrollTop = 0;
 }
 if (newDeadline && !$('revert').disabled && (newDeadline !== previous || document.activeElement === document.body)) $('revert').focus();
 if (previous && !newDeadline) activateTab($('tab-screen'), true);
 $('version').textContent = `LumaTape ${data.version}`;
}
let demoData;
async function invoke(command, payload) {
 if (demo) { demoData ||= (await import('./preview.mjs')).fixture(language, params.get('sample') || 'direct'); return (await import('./preview.mjs')).invoke(demoData, command, payload); }
 if (!window.__TAURI__) throw new Error(t('notConnected'));
 return window.__TAURI__.core.invoke(command, payload);
}
async function refresh(catalogues = false) {
 const ticket = gate.beginRead();
 if (reading === ticket || gate.pending) {
  reloadCatalogues ||= catalogues;
  return;
 }
 catalogues = !deadline && (catalogues || reloadCatalogues);
 reloadCatalogues = false;
 // Don't wait for an obsolete catalogue query while the resolution timer runs.
 reading = ticket;
 try { const next = await invoke('settings_snapshot', {catalogues}); if (gate.acceptRead(ticket)) { connectionError = ''; render(next); } }
 catch (e) { if (gate.acceptRead(ticket)) { connectionError = String(e); renderError(); renderPower(null, false, t('turnOff')); } }
 finally {
  if (reading === ticket) {
   reading = null;
   if (reloadCatalogues && !gate.pending && !deadline) await refresh(true);
  }
 }
}
async function action(id) {
 if (data?.model.confirmation_pending && !confirmationAllows(id)) return;
 if (!id) return;
 const ticket = gate.beginAction(id === 'model:off');
 if (!ticket) return;
 const focus = document.activeElement;
 const expectedSource = selected(data?.model?.sources)?.id || '';
 error(''); if (data) render(data);
 try {
  await invoke('settings_action', {id, expectedSource, sequence:data?.model.emergency_sequence || 0, intentEpoch:data?.intent_epoch || 0, confirmationToken:decisionToken(id, deadline)});
  if (!gate.currentAction(ticket)) return;
  if (id === 'testcard') sceneRequested = true;
  if (id.startsWith('model:source:') || id === 'model:follow' || id === 'model:off') sceneRequested = false;
 }
 catch(e) { if (gate.currentAction(ticket)) error(e); }
 finally {
  gate.endAction();
  if (!gate.pending) {
   const timed = id === 'model:format:system' || !!deadline;
   if (timed) reloadCatalogues = false;
   await refresh(!timed);
   if (gate.currentAction(ticket) && !deadline && document.activeElement === document.body &&
       focus?.isConnected && !focus.disabled && !focus.closest('[hidden]')) focus.focus({preventScroll:true});
  }
 }
}
const context = () => commandContext(data);
const restoreChoice = () => { if (data) render(data); };
for (const id of ['source','effect','shape','backend','quick-backend']) bindChoice($(id), action, context, restoreChoice);
for (const button of document.querySelectorAll('[data-frame]')) bindCommand(button, () => 'model:framing:' + button.dataset.frame, action, context);
for (const button of document.querySelectorAll('[data-action]')) bindCommand(button, () => button.dataset.action, action, context);
$('refresh').addEventListener('click', () => refresh(true));
for (const button of document.querySelectorAll('#quick-format, .fullscreen')) bindCommand(button, () => button.dataset.command, action, context);
window.addEventListener('focus', () => { if (data && !deadline) refresh(true); });
const renderPower = bindPower($('power'), action, context);
bindCommand($('keep'), () => 'confirm', action, context);
bindCommand($('revert'), () => 'model:format:off', action, context);
$('autostart').addEventListener('change', () => action('autostart'));
localize(params.get('lang') || navigator.language);
if (demo) { $('demo').hidden = false; $('demo').textContent = t('demo'); }
await refresh(true);
setInterval(() => { if (!document.hidden && !gate.pending) refresh(); }, 1000);
setInterval(countdown, 200);
document.addEventListener('visibilitychange', () => { if (!document.hidden) refresh(true); });
