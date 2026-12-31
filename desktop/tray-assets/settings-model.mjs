// Shared by the bundled page and dependency-free behavior tests.
export function remainingSeconds(deadline, now = Date.now()) {
  const end = Date.parse(deadline);
  return Number.isFinite(end) ? Math.max(0, Math.ceil((end - now) / 1000)) : 0;
}
export function selected(entries = []) { return entries.find(entry => entry.checked === true); }
export function plainLabel(label = '') { return label.replaceAll('&&', '&'); }
// Keep the real window ID for guarded actions. Selecting it from this list
// pins it, even when it happens to be the current automatic target.
export function sourceOptions({automatic, sources}) {
  if (!automatic) return sources;
  return [automatic, ...sources.map(entry => automatic.checked ? {...entry, checked:false} : entry)];
}
// Show the shortcut that Windows actually registered for this profile.
// A selected source may temporarily disappear from the window catalogue.
export function sourceHint({snapshot, model}, sceneRequested, labels) {
  if (snapshot.config.capture?.transfer === 'direct') {
    if (sceneRequested) return labels.directScene;
    if (snapshot.runtime.phase === 'waiting-source' && snapshot.runtime.reason) return snapshot.runtime.reason;
    if (snapshot.runtime.phase === 'active' && snapshot.runtime.effect_active && snapshot.runtime.surface_visible) {
      const current = selected(model.sources);
      return current ? labels.following(plainLabel(current.label)) : '';
    }
    return labels.directHelp;
  }
  if (model.automatic?.checked) {
    if (snapshot.runtime.fullscreen_owned || snapshot.config.aspect.enabled) return labels.followPaused;
    if (snapshot.runtime.phase === 'disabled') return labels.followStopped;
    if (snapshot.runtime.phase === 'error') return '';
    const live = selected(model.sources);
    return live ? labels.following(plainLabel(live.label)) : labels.followHelp;
  }
  if (sceneRequested) return labels.sceneHelp;
  if (selected(model.sources)) return '';
  const {config, runtime, hotkeys, source} = snapshot;
  const toggle = config.hotkeys?.toggle;
  const blocked = source || config.aspect.enabled || runtime.recovery_pending || runtime.fullscreen_owned ||
    model.confirmation_pending || (config.enabled && config.target?.kind !== 'window');
  return !blocked && hotkeys?.registered && toggle ? labels.shortcutHelp(toggle) : labels.selectHelp;
}
export function settingGroups(model) {
  const group = prefix => model.settings.find(g => g.entries.some(e => e.id.startsWith(`model:${prefix}:`)));
  const shape = group('shape'), format = group('format'), framing = group('framing'), backend = group('backend');
  return {shape, format, framing, backend, extra: model.settings.filter(g => ![shape, format, framing, backend].includes(g))};
}
// Only the engine can confirm a resize. A saved preference or 4:3 dimensions
// alone do not tell us who changed the window.
export function formatSummary(snapshot, hasSource, labels) {
  const {config, runtime} = snapshot;
  const size = runtime.source_client;
  if (runtime.fullscreen_owned && !runtime.fullscreen_active) return labels.fullscreenChanged;
  if (hasSource && runtime.fullscreen_active && !runtime.format_active && !config.aspect.enabled) {
    return labels.fullscreen + (size?.width && size.height ? ' · ' + size.width + ' × ' + size.height : '');
  }
  if (!hasSource && !runtime.format_active && !config.aspect.enabled) return labels.choose;
  const method = runtime.format_active ? runtime.format_method || config.aspect.method : config.aspect.enabled && config.aspect.method;
  if (method === 'system' || method === 'mask') {
    const target = method === 'system' ? labels.modeSystem : labels.modeMask;
    return target + ' · ' + (runtime.format_active ? labels.formatOn : labels.formatPending);
  }
  const state = runtime.format_active ? labels.formatWindow : config.aspect.enabled ? labels.formatPending : labels.formatOff;
  return hasSource && size?.width && size.height ? state + ' · ' + size.width + ' × ' + size.height : state;
}
// A game can cover the monitor without our help. Only the engine can grant
// Restore. A vanished source can use the general off-and-restore path only.
export function windowControls({model, snapshot}, labels) {
  const {runtime, config} = snapshot;
  const hasSource = !!selected(model.sources);
  const owned = runtime.fullscreen_owned === true;
  const active = hasSource && runtime.fullscreen_active === true;
  const format = config.aspect.enabled || runtime.format_active;
  const entry = model.fullscreen;
  const restoreAll = owned && (!hasSource || runtime.recovery_pending || runtime.phase === 'recovery-error' || runtime.phase === 'source-closed' || runtime.phase === 'waiting-source');
  const fullscreen = restoreAll ? {label:labels.restoreAll,id:'model:off',enabled:true}
    : (owned || (hasSource && !active && !format)) ? entry : null;
  const hints = [];
  if (hasSource) {
    if (owned) hints.push(labels.fullscreenOwned);
    else {
      if (active) hints.push(labels.gameFullscreen);
      else if (format && entry) hints.push(labels.beforeFullscreen);
      else if (entry) hints.push(labels.fullscreenHelp);
      if (config.capture?.transfer !== 'direct') hints.push(labels.windowHelp);
    }
  }
  return {fullscreen, owned, active, format, help:hints.join(' ')};
}
// A custom shader can share a display name with a built-in effect.
const samples = new Map([
  ['Subtle CRT', 'subtle'], ['CRT Classic', 'crt-classic'], ['Soft TV', 'soft-tv'],
  ['VHS Light', 'vhs-light'], ['VHS Tape', 'vhs-tape']
]);
export function samplePath(effect, shape) {
  const preset = effect?.id?.startsWith('model:preset:') && samples.get(effect.label);
  const form = /^model:shape:(flat|rounded|convex)$/.exec(shape?.id)?.[1];
  return preset && form ? 'samples/' + preset + '-' + form + '.webp' : null;
}
export function powerIntent(model, pending, unavailable = false) { return unavailable || pending || model.confirmation_pending || model.wants_off ? 'model:off' : 'model:power'; }
// A mutation can finish before its follow-up snapshot arrives. Clicks during
// that gap must still perform the action shown on the button.
// A poll may land after a press but before mouse-up or Space release.
// Discard the click if the control changed its meaning or its game.
export function bindCommand(button, command, dispatch, context = () => '') {
  let pressed;
  const remember = () => { pressed = {id:command(), context:context()}; };
  button.addEventListener('pointerdown', event => { if (event.button === 0) remember(); });
  button.addEventListener('pointercancel', () => { pressed = undefined; });
  button.addEventListener('keydown', event => {
    if (event.key !== ' ' && event.key !== 'Enter') return;
    if (event.repeat) event.preventDefault();
    else remember();
  });
  button.addEventListener('click', () => {
    const previous = pressed, id = command();
    pressed = undefined;
    if (previous && (previous.id !== id || previous.context !== context())) return;
    dispatch(id);
  });
}
export function commandContext(data) {
  return JSON.stringify([selected(data?.model?.sources)?.id, data?.model?.emergency_sequence,
    data?.intent_epoch, data?.snapshot?.confirmation_deadline, data?.model?.automatic?.checked,
    data?.snapshot?.config?.capture?.transfer, data?.snapshot?.config?.capture?.allow_window_capture]);
}
// A native select popup can stay open across several snapshots. Its change
// event contains only the chosen value, not the game visible at opening.
export function bindChoice(select, dispatch, context, restore) {
  let opened;
  const reset = () => { opened = undefined; };
  select.addEventListener('pointerdown', event => { if (event.button === 0) opened = context(); });
  select.addEventListener('keydown', event => {
    if (event.key === 'Escape' || event.key === 'Tab') reset();
    else opened ??= context();
  });
  select.addEventListener('blur', reset);
  select.addEventListener('change', () => {
    const stale = opened !== undefined && opened !== context();
    reset();
    if (stale) restore();
    else dispatch(select.value);
  });
}
export function bindPower(button, dispatch, context) {
  let intent = 'model:off';
  bindCommand(button, () => intent, dispatch, context);
  return (model, pending, offLabel) => {
    intent = powerIntent(model, pending, !model);
    const label = !model || pending || model.confirmation_pending ? offLabel : plainLabel(model.power.label);
    if (button.textContent !== label) button.textContent = label;
    button.disabled = intent !== 'model:off' && !model.power.enabled;
  };
}
// Both decisions belong to the exact countdown on screen. Preserve the
// engine's sub-millisecond precision instead of round-tripping via Date.
export function decisionToken(id, deadline) {
  return id === 'confirm' || id === 'model:format:off' ? deadline ?? null : null;
}
export function confirmationAllows(id) { return ['confirm','model:format:off','model:off','quit'].includes(id); }
// Responses started before a mutation cannot overwrite its result or resurrect
// controls after an emergency. Only one ordinary mutation is admitted in the UI.
export class RequestGate {
  generation = 0; pending = 0; action = 0; stopping = false;
  beginRead() { return this.generation; }
  acceptRead(ticket) { return ticket === this.generation && this.pending === 0; }
  beginAction(off = false) {
    if (this.pending && (!off || this.stopping)) return false;
    this.stopping = off;
    this.generation++;
    this.pending++;
    return ++this.action;
  }
  currentAction(ticket) { return this.action === ticket; }
  endAction() {
    this.pending = Math.max(0, this.pending - 1);
    if (!this.pending) this.stopping = false;
    this.generation++;
  }
}

const direct3D = /^d3d(9|11|12)(-fullscreen)?$/;
export function backendLabel(backend, labels) {
  const match = direct3D.exec(backend);
  if (match) return match[2] ? labels.directFullscreen('D3D' + match[1]) : 'Direct3D ' + match[1];
  return {'vulkan':'Vulkan','opengl':'OpenGL','full-gpu':'GPU','full-compatibility':'CPU','lightweight':'Lightweight'}[backend] || '';
}

// A cached sample belongs to the backend and display it was measured on.
// Never fill in a missing historical backend from today's selection.
export function performanceView(runtime, inGame = runtime.requested_transfer === 'direct') {
  const rates = runtime.frame_rates;
  const direct = (direct3D.test(runtime.backend) || runtime.backend === 'vulkan' || runtime.backend === 'opengl')
    && runtime.phase === 'active' && runtime.effect_active && runtime.surface_visible;
  if (inGame && !direct) {
    return {direct:false, live:false, backend:'', cap:null, fallback:false, gpuUnavailable:false};
  }
  const live = rates?.state === 'current' && ((!rates.backend && !direct) || !runtime.backend || rates.backend === runtime.backend);
  // Capture statistics and interop failures say nothing about a game rendering directly.
  const cached = rates?.last_sample;
  const sample = live ? rates : direct && cached?.backend !== runtime.backend ? undefined : cached;
  const backend = sample?.backend || (live || direct ? runtime.backend : '');
  const cpu = backend === 'full-compatibility';
  const cap = cpu && sample?.cpu_cap_fps > 0 ? sample.cpu_cap_fps : null;
  const gpuUnavailable = !direct && runtime.gpu?.state === 'unavailable' && runtime.gpu.code === 'gpu_interop_unavailable';
  const fallback = runtime.requested_transfer === 'auto' && gpuUnavailable && runtime.compatibility?.state !== 'unavailable';
  const fps = backend === 'lightweight' ? sample?.present_fps : sample?.fresh_frame_fps;
  return {sample, live, backend, cap, fps, fallback, gpuUnavailable, direct};
}

export function nextTab(index, key, count) {
  switch (key) {
    case 'ArrowLeft': return (index + count - 1) % count;
    case 'ArrowRight': return (index + 1) % count;
    case 'Home': return 0;
    case 'End': return count - 1;
    default: return null;
  }
}
