import test from 'node:test';
import assert from 'node:assert/strict';
import {RequestGate, remainingSeconds, powerIntent, bindPower, confirmationAllows, settingGroups, plainLabel} from '../tray-assets/settings-model.mjs';
import {fixture,invoke} from '../tray-assets/preview.mjs';
test('late reads cannot overwrite changes or emergency state', () => {
 const gate=new RequestGate(), read=gate.beginRead(); assert(gate.acceptRead(read)); assert(gate.beginAction()); assert(!gate.beginAction()); assert(!gate.acceptRead(read));
 assert(gate.beginAction(true)); gate.endAction(); assert(!gate.acceptRead(gate.beginRead())); gate.endAction(); assert(!gate.acceptRead(read)); assert(gate.acceptRead(gate.beginRead()));
});
test('only a valid unexpired engine deadline enables Keep',()=>{
 const now=Date.parse('2026-10-11T00:00:00Z'); assert.equal(remainingSeconds('2026-10-11T00:00:15Z',now),15); assert.equal(remainingSeconds('2026-10-11T00:00:15Z',now+14999),1); assert.equal(remainingSeconds('2026-10-11T00:00:15Z',now+15000),0); assert.equal(remainingSeconds('invalid',now),0);
});
test('pending work and wanted-on state always make power an Off intent',()=>{
 assert.equal(powerIntent({wants_off:false},0),'model:power'); assert.equal(powerIntent({wants_off:true},0),'model:off'); assert.equal(powerIntent({wants_off:false},1),'model:off');
 assert.equal(powerIntent({wants_off:false,confirmation_pending:true},0),'model:off');
});
test('failed refresh keeps the visible Turn off action safe with an older off snapshot',()=>{
 const oldModel={wants_off:false};
 assert.equal(powerIntent(oldModel,0,true),'model:off');
 assert.equal(powerIntent(oldModel,0,false),'model:power');
});
test('Turn off stays an emergency action between a completed change and its next snapshot',()=>{
 const gate = new RequestGate();
 const {model} = fixture('en');
 const button = {addEventListener(event, callback) { assert.equal(event, 'click'); this.click = callback; }};
 const actions = [];
 const renderPower = bindPower(button, id => actions.push(id));
 renderPower(model, gate.pending, 'Turn off');
 assert.equal(button.textContent,'Turn on');
 assert.ok(gate.beginAction());
 renderPower(model, gate.pending, 'Turn off');
 gate.endAction();
 const ticket = gate.beginRead();
 assert.equal(button.textContent,'Turn off');
 assert.equal(button.disabled,false);
 button.click();
 assert.deepEqual(actions,['model:off']);
 assert.ok(gate.acceptRead(ticket));
 renderPower(model, gate.pending, 'Turn off');
 button.click();
 renderPower(null, false, 'Turn off');
 button.click();
 assert.deepEqual(actions,['model:off','model:power','model:off']);
});
test('display confirmation keeps modal actions out of its countdown',()=>{
 for (const id of ['import','testcard','diagnostics','updates','autostart','about','hotkey-test']) assert.equal(confirmationAllows(id),false,id);
 for (const id of ['confirm','model:format:off','model:off','quit']) assert.equal(confirmationAllows(id),true,id);
});
test('localized group identity does not depend on translated labels',()=>{
 for(const lang of ['ru','en']) { const data=fixture(lang),groups=settingGroups(data.model);assert.equal(groups.shape.entries[0].id,'model:shape:flat');assert.equal(groups.format.entries.length,3);assert.equal(groups.backend.entries.length,4); assert.equal(groups.extra.length,4); assert.deepEqual(groups.extra.find(group=>group.entries.some(entry=>entry.id==='model:dar:auto')).entries.map(entry=>entry.id),['model:dar:auto','model:dar:4:3']); }
 assert.equal(plainLabel('A && B'),'A & B');
});
test('preview is explicitly separate, shows countdown and rollback',async()=>{
 const data=fixture('ru');await invoke(data,'settings_action',{id:'model:format:system'});assert(data.snapshot.confirmation_deadline);await invoke(data,'settings_action',{id:'model:format:off'});assert.equal(data.snapshot.confirmation_deadline,null);assert.equal(data.snapshot.config.aspect.enabled,false);
});

import {nextTab, performanceView, formatSummary, samplePath} from '../tray-assets/settings-model.mjs';
import {strings} from '../tray-assets/labels.mjs';
import {readFileSync} from 'node:fs';

test('settings use the original 64px Windows icon, including on high DPI displays', () => {
 const read = path => readFileSync(new URL(path, import.meta.url));
 const html = read('../tray-assets/index.html').toString();
 const ico = read('../src-tauri/icons/icon.ico');
 assert.match(html, /<img src="lumatape\.png"[^>]+alt=""/);
 const png = read('../tray-assets/lumatape.png');
 const entries = Array.from({length:ico.readUInt16LE(4)}, (_,i) => 6 + 16*i);
 const entry = entries.find(i => ico[i] === 64 && ico[i+1] === 64);
 assert.notEqual(entry, undefined);
 const start = ico.readUInt32LE(entry+12);
 assert.deepEqual(png, ico.subarray(start, start+ico.readUInt32LE(entry+8)));
});

test('tab navigation wraps and labels have both languages', () => {
 assert.equal(nextTab(0,'ArrowLeft',4),3);
 assert.equal(nextTab(3,'ArrowRight',4),0);
 assert.equal(nextTab(2,'End',4),3);
 assert.equal(nextTab(2,'Home',4),0);
 assert.equal(nextTab(2,'Enter',4),null);
 const page = readFileSync(new URL('../tray-assets/index.html',import.meta.url),'utf8');
 const tabs = Array.from(page.matchAll(/aria-controls="([^"]+)"/g), match => match[1]);
 assert.deepEqual(tabs,['game','screen','performance','more']);
 for (const id of tabs) assert.ok(page.includes('id="'+id+'" role="tabpanel" aria-labelledby="tab-'+id+'"'));
 assert.deepEqual(Object.keys(strings.en).sort(),Object.keys(strings.ru).sort());
 for (const [,key] of page.matchAll(/data-(?:i18n|label)="([^"]+)"/g)) {
  for (const lang of ['ru','en']) assert.ok(strings[lang][key],key);
 }
});

test('CPU follows the display without a fixed limit in either language', () => {
 for (const lang of ['ru','en']) {
  const {model,snapshot} = fixture(lang,'cpu');
  const cpu = settingGroups(model).backend.entries.find(entry => entry.id === 'model:backend:full-compatibility');
  assert.equal(cpu.label,lang === 'ru' ? 'Режим совместимости CPU' : 'CPU compatibility mode');
  const sample = snapshot.runtime.frame_rates.last_sample;
  const live = performanceView({backend:sample.backend,frame_rates:{...sample,state:'current',refresh_hz:144,present_fps:143.9,fresh_frame_fps:142.8}});
  assert.equal(live.cap,null);
  assert.equal(live.fps,142.8);
 }
});

test('motion uses fresh captures and a paused reading retains the measured transfer', () => {
 const runtime = fixture('ru','gpu').snapshot.runtime;
 runtime.backend = 'full-compatibility';
 const gpu = performanceView(runtime);
 assert.equal(gpu.backend,'full-gpu');
 assert.equal(gpu.live,false);
 assert.equal(gpu.cap,null);
 assert.equal(gpu.fps,30.2);
 assert.equal(gpu.sample.present_fps,119.7);
 assert.equal(gpu.sample.fresh_interval_max_ms,49.9);
 const cpu = fixture('en','cpu').snapshot.runtime;
 cpu.backend = 'full-gpu';
 assert.equal(performanceView(cpu).cap,null);
 assert.equal(performanceView(cpu).fps,26.4);
 assert.equal(performanceView(cpu).sample.present_fps,29.1);
 // A reading from an older engine retains its original limit.
 for (const limit of [30,60]) {
  cpu.frame_rates.last_sample.cpu_cap_fps = limit;
  assert.equal(performanceView(cpu).cap,limit);
 }
 assert.equal(performanceView(cpu).fps,26.4);
 assert.equal(performanceView(cpu).fallback,true);
 cpu.gpu.state = 'failed';
 assert.equal(performanceView(cpu).fallback,false);
 cpu.frame_rates = {state:'current',backend:'full-gpu',cpu_cap_fps:30,present_fps:60,fresh_frame_fps:0};
 assert.equal(performanceView(cpu).cap,null);
 assert.equal(performanceView(cpu).fps,0);
 cpu.frame_rates = {state:'stale',last_sample:{present_fps:60}};
 assert.equal(performanceView(cpu).backend,'');
 assert.equal(performanceView(cpu).fps,undefined);
 cpu.frame_rates = {state:'current',backend:'lightweight',present_fps:60};
 assert.equal(performanceView(cpu).live,false);
 cpu.backend = 'lightweight';
 assert.equal(performanceView(cpu).fps,60);
});

test('4:3 allows start, off restores it and an expired change cannot be kept', async () => {
 const data = fixture('ru');
 const act = id => invoke(data,'settings_action',{id});
 await act('model:format:window');
 assert.equal(powerIntent(data.model,0),'model:power');
 await act('model:power');
 assert.equal(data.snapshot.runtime.format_active,true);
 assert.equal(powerIntent(data.model,0),'model:off');
 await act('model:off');
 assert.equal(data.snapshot.runtime.format_active,false);
 await act('model:format:system');
 data.snapshot.confirmation_deadline=new Date(0).toISOString();
 await act('confirm');
 assert.equal(data.model.confirmation_pending,false);
 assert.equal(data.snapshot.config.aspect.enabled,false);
});

test('the 4:3 shortcut distinguishes original size, pending, applied and missing windows', () => {
 for (const lang of ['ru', 'en']) {
  const {snapshot} = fixture(lang);
  const labels = strings[lang];
  assert.equal(formatSummary(snapshot,false,labels),labels.choose);
  assert.equal(formatSummary(snapshot,true,labels),labels.formatOff + ' · 1280 × 720');
  snapshot.runtime.source_client = {width:960,height:720};
  assert.equal(formatSummary(snapshot,true,labels),labels.formatOff + ' · 960 × 720');
  snapshot.config.aspect.enabled = true;
  assert.equal(formatSummary(snapshot,true,labels),labels.formatPending + ' · 960 × 720');
  snapshot.runtime.format_active = true;
  assert.equal(formatSummary(snapshot,true,labels),labels.formatWindow + ' · 960 × 720');
  assert.equal(formatSummary(snapshot,false,labels),labels.formatWindow);
  for (const [method, name] of [['system',labels.modeSystem],['mask',labels.modeMask]]) {
   snapshot.runtime.format_method = method;
   assert.equal(formatSummary(snapshot,true,labels),name + ' · ' + labels.formatOn);
  }
 }
});

test('emergency result wins in both completion orders, including duplicate clicks', () => {
 for (const emergencyFirst of [true,false]) {
  const gate = new RequestGate();
  const stale = gate.beginRead();
  const resize = gate.beginAction();
  const stop = gate.beginAction(true);
  assert.ok(stop);
  assert.equal(gate.beginAction(true),false);
  const shown = [];
  for (const ticket of emergencyFirst ? [stop,resize] : [resize,stop]) {
   if (gate.currentAction(ticket)) shown.push(ticket);
   gate.endAction();
   assert.equal(gate.acceptRead(stale),false);
  }
  assert.deepEqual(shown,[stop]);
  assert.ok(gate.acceptRead(gate.beginRead()));
  assert.ok(gate.beginAction());
 }
});

test('all built-in previews ship with the original, custom shader names cannot spoof them', () => {
 const {model} = fixture('en');
 const files = new Set(['samples/original.webp']);
 for (const {label} of model.effects) {
  const id = 'model:preset:' + Buffer.from(label).toString('hex');
  for (const shape of settingGroups(model).shape.entries) {
   files.add(samplePath({id,label},shape));
   assert.equal(samplePath({id:'model:shader:0000',label},shape),null);
   assert.equal(samplePath({id,label},{id:'model:shape:../flat'}),null);
  }
 }
 assert.equal(files.size,16);
 for (const file of files) {
  const bytes = readFileSync(new URL('../tray-assets/' + file,import.meta.url));
  assert.equal(bytes.toString('ascii',0,4),'RIFF');
  assert.equal(bytes.toString('ascii',8,12),'WEBP');
  assert.equal(bytes.readUInt32LE(4) + 8,bytes.length);
 }
});

test('demo uses actual profile keys and blocks incompatible geometry', async () => {
 for (const lang of ['ru','en']) {
  const data = fixture(lang,'empty');
  assert.equal(data.model.power.enabled,false);
  const act = id => invoke(data,'settings_action',{id:'model:'+id});
  const entries = () => data.model.settings.flatMap(g=>g.entries);
  const get = id => entries().find(e=>e.id==='model:'+id);
  await act('source:demo');
  assert.equal(data.model.power.enabled,true);
  assert.equal(get('scale:crop').enabled,false);
  await act('input:keyboard-gamepad');
  assert.equal(get('scale:crop').enabled,true);
  await act('scale:crop');
  assert.equal(get('input:mouse-exact').enabled,false);
  await act('hotkeys:compact');
  assert.deepEqual(entries().filter(e=>e.checked===null).map(e=>e.label.split(' — ')[0]),['Ctrl+Shift+9','Ctrl+Shift+0']);
 }
});
