import {strings} from './labels.mjs';
import {setupSample} from './sample.mjs';
import {remainingSeconds, selected, plainLabel, settingGroups, formatSummary, bindPower, confirmationAllows, nextTab, performanceView, RequestGate} from './settings-model.mjs';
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
  if (shortcut.id === 'format-tip') ($('source').disabled ? $('refresh') : $('source')).focus();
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
 const {sample, live, backend, cap, fps, fallback, gpuUnavailable} = performanceView(runtime);
 const names = {'full-gpu':'GPU','full-compatibility':'CPU','lightweight':'Lightweight'};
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
 const hint = overlay ? t('lightweight') :
  runtime.gpu?.state === 'unavailable' && runtime.compatibility?.state === 'unavailable' ? runtime.gpu.reason :
  automatic && fallback ? t('fallback') :
  gpuUnavailable && selection?.id === 'model:backend:full-gpu' ? t('gpuMissing') : '';
 setText($('backend-status'), hint || '');
 setText($('rate-status'), status);
 setText($('fresh-fps'), unit(sample?.fresh_frame_fps, 'fps'));
 setText($('present-fps'), unit(sample?.present_fps, 'fps'));
 setText($('measurement'), [names[backend], display, pacing].filter(Boolean).join(' · '));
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
 const summary = sample ? [live ? t('current') : t('last'), names[backend], unit(fps, 'fps')].filter(Boolean).join(' · ')
  : t('auto');
 setText($('speed-summary'), summary);
}
function render(next) {
 data = next; localize(next.language);
 const model = data.model, snapshot = data.snapshot, runtime = snapshot.runtime, groups = settingGroups(model);
 setText($('status'), gate.pending ? t('working') : plainLabel(model.status));
 $('status').dataset.state = runtime.phase === 'active' && runtime.effect_active && runtime.surface_visible
  ? 'active' : runtime.phase?.includes('error') ? 'error' : model.wants_off ? 'waiting' : 'off';
 renderPower(model, gate.pending || data.busy, t('turnOff'));
 const hasSource = !!selected(model.sources);
 setText($('source-help'), sceneRequested ? t('sceneHelp') : hasSource ? '' : t('selectHelp'));
 options($('source'), model.sources, !selected(model.sources)); options($('effect'), model.effects); options($('shape'), groups.shape?.entries); options($('backend'), groups.backend?.entries);
 const backend = selected(groups.backend?.entries);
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
   select.addEventListener('change', () => action(select.value));
   choice.append(select); label.append(name, choice); extras.append(label);
   const help = document.createElement('p'); help.className = 'help'; help.id = `help-${key}`; extras.append(help);
  }
  options(select, group.entries);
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
 const canRestore = snapshot.config.aspect.enabled || runtime.format_active;
 $('original').hidden = !canRestore;
 $('window43').hidden = !hasSource || (runtime.format_active && snapshot.config.aspect.method === 'window');
 $('window-help').hidden = !hasSource;
 const quick = $('quick-format');
 quick.hidden = !canRestore && !hasSource;
 quick.disabled = canRestore ? $('original').disabled : $('window43').disabled;
 quick.dataset.command = canRestore ? 'model:format:off' : 'model:format:window';
 setText(quick, t(canRestore ? 'original' : 'quick43'));
 setText($('format-label'), t(hasSource ? 'screen' : 'format'));
 $('autostart').checked = !!data.autostart.enabled; $('autostart').disabled = !!gate.pending || !!data.busy || !!model.confirmation_pending || !data.autostart.can_toggle;
 setText($('autostart-help'), data.autostart.reason || '');
 renderPerformance(runtime, backend);
 const client = runtime.source_client;
 $('format-tip').hidden = hasSource;
 $('format-status').hidden = !hasSource && !snapshot.config.aspect.enabled;
 const summary = formatSummary(snapshot, hasSource, strings[language]);
 const changed = snapshot.config.aspect.enabled && snapshot.config.aspect.method === 'window' && !runtime.format_active;
 const reason = runtime.format_reason || (changed ? t('formatChanged') : '');
 setText($('format-status'), reason ? summary + ' · ' + reason : summary);
 const actualWindow = hasSource && (!canRestore || (runtime.format_active && snapshot.config.aspect.method === 'window'));
 setText($('format-summary'), actualWindow && client?.width && client.height ? client.width + ' × ' + client.height : summary);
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
 if (demo) { demoData ||= (await import('./preview.mjs')).fixture(language, params.get('sample')); return (await import('./preview.mjs')).invoke(demoData, command, payload); }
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
  await invoke('settings_action', {id, expectedSource, sequence:data?.model.emergency_sequence || 0, intentEpoch:data?.intent_epoch || 0, confirmationToken:id === 'confirm' ? deadline : null});
  if (!gate.currentAction(ticket)) return;
  if (id === 'testcard') sceneRequested = true;
  if (id.startsWith('model:source:') || id === 'model:off') sceneRequested = false;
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
for (const id of ['source','effect','shape','backend']) $(id).addEventListener('change', event => action(event.target.value));
for (const button of document.querySelectorAll('[data-action]')) button.addEventListener('click', () => action(button.dataset.action));
$('refresh').addEventListener('click', () => refresh(true));
$('quick-format').addEventListener('click', () => action($('quick-format').dataset.command));
window.addEventListener('focus', () => { if (data && !deadline) refresh(true); });
const renderPower = bindPower($('power'), action);
$('keep').addEventListener('click', () => action('confirm'));
$('revert').addEventListener('click', () => action('model:format:off'));
$('autostart').addEventListener('change', () => action('autostart'));
localize(params.get('lang') || navigator.language);
if (demo) { $('demo').hidden = false; $('demo').textContent = t('demo'); }
await refresh(true);
setInterval(() => { if (!document.hidden && !gate.pending) refresh(); }, 1000);
setInterval(countdown, 200);
document.addEventListener('visibilitychange', () => { if (!document.hidden) refresh(true); });
