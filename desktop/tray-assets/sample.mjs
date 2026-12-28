import {samplePath} from './settings-model.mjs';

// This view is local. Comparing, zooming and opening it never dispatch engine
// commands. Move the same picture between views to preserve its split point.
export function setupSample(t) {
 const $ = id => document.getElementById(id);
 const main = document.querySelector('main');
 const compareButtons = document.querySelectorAll('.compare');
 const picture = $('picture'), image = $('image'), split = $('split'), viewer = $('viewer');
 const original = $('original-frame'), viewport = $('viewport');
 let current = '', revision = 0, originalMissing = false;

 function position() {
  picture.style.setProperty('--split', split.value + '%');
  split.setAttribute('aria-valuetext', t('before') + ' ' + split.value + '%, ' + t('after') + ' ' + (100 - split.value) + '%');
 }
 function compare(on) {
  original.hidden = split.hidden = !on;
  picture.classList.toggle('split', on);
  $('sample-label').textContent = on ? t('before') + ' / ' + t('after') : t('example');
  for (const button of compareButtons) {
   button.setAttribute('aria-pressed', String(on));
   button.textContent = t(on ? 'done' : 'compare');
  }
  if (on) position();
 }
 function zoom(on) {
  viewport.classList.toggle('actual', on);
  $('zoom').setAttribute('aria-pressed', String(on));
  $('zoom').textContent = t(on ? 'fit' : 'zoom');
  viewport.scrollLeft = (viewport.scrollWidth - viewport.clientWidth) / 2;
  viewport.scrollTop = (viewport.scrollHeight - viewport.clientHeight) / 2;
 }
 function close(focus = false) {
  if (viewer.hidden) return;
  viewer.hidden = true;
  $('sample').prepend(picture);
  $('game').classList.remove('viewing');
  $('enlarge').hidden = false;
  zoom(false);
  if (focus) $('enlarge').focus();
 }
 $('enlarge').addEventListener('click', () => {
  $('game').classList.add('viewing');
  viewer.hidden = false;
  viewport.append(picture);
  $('enlarge').hidden = true;
  zoom(false);
  main.scrollTop = 0;
  $('collapse').focus();
 });
 $('collapse').addEventListener('click', () => close(true));
 $('zoom').addEventListener('click', () => zoom(!viewport.classList.contains('actual')));
 split.addEventListener('input', position);
 for (const button of compareButtons) {
  button.addEventListener('click', () => {
   compare(split.hidden);
   if (!split.hidden) split.focus({preventScroll:true});
  });
 }
 document.addEventListener('keydown', event => {
  if (event.key !== 'Escape' || $('game').hidden || event.defaultPrevented) return;
  if (!viewer.hidden) close(true);
  else if (!split.hidden && $('sample').contains(document.activeElement)) {
   compare(false);
   $('sample').querySelector('.compare').focus();
  }
 });
 function fallback(reason) {
  close();
  compare(false);
  $('sample').hidden = true;
  $('sample-missing').hidden = false;
  $('sample-missing').textContent = t(reason);
 }
 original.addEventListener('error', () => {
  originalMissing = true;
  compare(false);
  for (const button of compareButtons) button.hidden = true;
 });
 if (original.complete && !original.naturalWidth) original.dispatchEvent(new Event('error'));
 return {
  close,
  update(effect, shape, light) {
   const path = samplePath(effect, shape);
   const key = (light ? 'light' : path || 'custom') + ':' + t('example');
   if (key === current) return;
   current = key;
   const request = ++revision;
   if (!path || light) return fallback(light ? 'lightSample' : 'customSample');
   image.alt = t('example') + ' · ' + effect.label + ' · ' + shape.label;
   $('viewer-label').textContent = effect.label + ' · ' + shape.label;
   compare(!originalMissing && !split.hidden);
   // Never label the previous frame with the name of a newly selected preset.
   image.style.visibility = 'hidden';
   image.src = path;
   image.decode().then(() => {
    if (request === revision) image.style.visibility = '';
   }, () => {
    if (request === revision) fallback('unavailableSample');
   });
   $('sample').hidden = false;
   $('sample-missing').hidden = true;
  }
 };
}
