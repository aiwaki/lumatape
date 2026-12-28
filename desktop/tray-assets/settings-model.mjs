// Shared by the bundled page and dependency-free behavior tests.
export function remainingSeconds(deadline, now = Date.now()) {
  const end = Date.parse(deadline);
  return Number.isFinite(end) ? Math.max(0, Math.ceil((end - now) / 1000)) : 0;
}
export function selected(entries = []) { return entries.find(entry => entry.checked === true); }
export function plainLabel(label = '') { return label.replaceAll('&&', '&'); }
export function settingGroups(model) {
  const group = prefix => model.settings.find(g => g.entries.some(e => e.id.startsWith(`model:${prefix}:`)));
  return { shape: group('shape'), format: group('format'), backend: group('backend'), extra: model.settings.filter(g => !['shape','format','backend'].some(p => g === group(p))) };
}
// Only the engine can confirm a resize. A saved preference or 4:3 dimensions
// alone do not tell us who changed the window.
export function formatSummary(snapshot, hasSource, labels) {
  const {config, runtime} = snapshot;
  const size = runtime.source_client;
  if (!hasSource && !runtime.format_active && !config.aspect.enabled) return labels.choose;
  const method = runtime.format_active ? runtime.format_method || config.aspect.method : config.aspect.enabled && config.aspect.method;
  if (method === 'system' || method === 'mask') {
    const target = method === 'system' ? labels.modeSystem : labels.modeMask;
    return target + ' · ' + (runtime.format_active ? labels.formatOn : labels.formatPending);
  }
  const state = runtime.format_active ? labels.formatWindow : config.aspect.enabled ? labels.formatPending : labels.formatOff;
  return hasSource && size?.width && size.height ? state + ' · ' + size.width + ' × ' + size.height : state;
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
export function bindPower(button, dispatch) {
  let intent = 'model:off';
  button.addEventListener('click', () => dispatch(intent));
  return (model, pending, offLabel) => {
    intent = powerIntent(model, pending, !model);
    const label = intent === 'model:off' ? offLabel : plainLabel(model.power.label);
    if (button.textContent !== label) button.textContent = label;
    button.disabled = intent !== 'model:off' && !model.power.enabled;
  };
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

// A cached sample belongs to the backend and display it was measured on.
// Never fill in a missing historical backend from today's selection.
export function performanceView(runtime) {
  const rates = runtime.frame_rates;
  const live = rates?.state === 'current' && (!rates.backend || !runtime.backend || rates.backend === runtime.backend);
  const sample = live ? rates : rates?.last_sample;
  const backend = sample?.backend || (live ? runtime.backend : '');
  const cpu = backend === 'full-compatibility';
  const cap = cpu && sample?.cpu_cap_fps > 0 ? sample.cpu_cap_fps : null;
  const gpuUnavailable = runtime.gpu?.state === 'unavailable' && runtime.gpu.code === 'gpu_interop_unavailable';
  const fallback = runtime.requested_transfer === 'auto' && gpuUnavailable && runtime.compatibility?.state !== 'unavailable';
  const fps = backend === 'lightweight' ? sample?.present_fps : sample?.fresh_frame_fps;
  return {sample, live, backend, cap, fps, fallback, gpuUnavailable};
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
