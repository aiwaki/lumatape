import test from 'node:test';
import assert from 'node:assert/strict';
import {RequestGate, remainingSeconds, powerIntent, bindChoice, bindCommand, commandContext, bindPower, confirmationAllows, decisionToken, settingGroups, plainLabel} from '../tray-assets/settings-model.mjs';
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
 const button = {addEventListener(event, callback) { this[event] = callback; }};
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
test('a changing power label cannot reverse a held click or Space press',()=>{
 for (const kind of ['pointer','keyboard']) {
  const button = {addEventListener(type, handle){this[type]=handle}};
  const actions=[];
  const power = bindPower(button,id=>actions.push(id));
  const {model} = fixture('en');
  for(const off of [true,false]){
   model.wants_off=off;
   power(model,0,'Turn off');
   if (kind==='pointer') button.pointerdown({button:0});
   else button.keydown({key:' '});
   model.wants_off=!off;
   power(model,0,'Turn off');
   button.click();
   assert.deepEqual(actions,[]);
  }
  button.click(); // accessible activation without preceding mouse-down
  assert.deepEqual(actions,['model:off']);
 }
});
test('a held geometry command stays bound to its game, epoch and countdown',()=>{
 const data=fixture('ru');
 const button = {addEventListener(type, handle){this[type]=handle}};
 const actions=[];
 let id='model:fullscreen:on';
 bindCommand(button,()=>id,cmd=>actions.push(cmd),()=>commandContext(data));
 for (const mutate of [
  ()=>{data.model.sources[0].id='model:source:another'},
  ()=>{data.model.emergency_sequence++},
  ()=>{data.intent_epoch=1},
  ()=>{id='model:fullscreen:off'},
  ()=>{id='model:format:off'},
  ()=>{data.snapshot.confirmation_deadline='2026-10-11T00:00:15.523456789Z'}
 ]) {
  button.pointerdown({button:0}); mutate(); button.click();
  assert.deepEqual(actions,[]);
 }
 button.pointerdown({button:0});
 data.snapshot.runtime.phase='paused-focus'; // status-only polls are harmless
 button.click();
 assert.deepEqual(actions,['model:format:off']);
});
test('a dropdown opened before changing game or pressing Off discards its pending selection',()=>{
 const data=fixture('ru');
 const select={value:'model:preset:tape',addEventListener(type,handle){this[type]=handle}};
 const actions=[];
 let restores=0;
 bindChoice(select,id=>actions.push(id),()=>commandContext(data),()=>restores++);
 select.pointerdown({button:0});
 data.model.sources[0].id='model:source:another';
 select.change();
 select.keydown({key:' '});
 data.model.emergency_sequence++;
 select.keydown({key:'Enter'});
 select.change();
 assert.equal(restores,2);
 assert.deepEqual(actions,[]);
 select.pointerdown({button:0});
 select.change();
 assert.deepEqual(actions,[select.value]);
});
test('display confirmation keeps modal actions out of its countdown',()=>{
 for (const id of ['import','testcard','diagnostics','updates','autostart','about','hotkey-test','model:fullscreen:on','model:fullscreen:off']) assert.equal(confirmationAllows(id),false,id);
 for (const id of ['confirm','model:format:off','model:off','quit']) assert.equal(confirmationAllows(id),true,id);
});
test('Keep and Revert preserve the exact deadline without tagging ordinary actions',()=>{
 const token = '2026-10-11T00:00:15.523456789Z';
 for (const id of ['confirm','model:format:off']) {
  assert.equal(decisionToken(id,token),token);
  assert.equal(decisionToken(id,null),null);
  assert.equal(decisionToken(id,undefined),null);
 }
 for (const id of ['model:format:system','model:off','model:fullscreen:off']) assert.equal(decisionToken(id,token),null);
});
test('localized group identity does not depend on translated labels',()=>{
 for(const lang of ['ru','en']) { const data=fixture(lang),groups=settingGroups(data.model);assert.equal(groups.shape.entries[0].id,'model:shape:flat');assert.equal(groups.format.entries.length,3);assert.equal(groups.backend.entries.length,5); assert.equal(groups.extra.length,4); assert.deepEqual(groups.extra.find(group=>group.entries.some(entry=>entry.id==='model:dar:auto')).entries.map(entry=>entry.id),['model:dar:auto','model:dar:4:3']); }
 assert.equal(plainLabel('A && B'),'A & B');
});
test('preview is explicitly separate, shows countdown and rollback',async()=>{
 const data=fixture('ru');await invoke(data,'settings_action',{id:'model:format:system'});assert(data.snapshot.confirmation_deadline);await invoke(data,'settings_action',{id:'model:format:off'});assert.equal(data.snapshot.confirmation_deadline,null);assert.equal(data.snapshot.config.aspect.enabled,false);
});

import {nextTab, sourceOptions, sourceHint, performanceView, backendLabel, formatSummary, windowControls, samplePath} from '../tray-assets/settings-model.mjs';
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
  assert.equal(cpu.label,lang === 'ru' ? 'Захват окна · CPU' : 'Window capture · CPU');
  const sample = snapshot.runtime.frame_rates.last_sample;
  const live = performanceView({backend:sample.backend,frame_rates:{...sample,state:'current',refresh_hz:144,present_fps:143.9,fresh_frame_fps:142.8}});
  assert.equal(live.cap,null);
  assert.equal(live.fps,142.8);
 }
});

test('direct rendering never reports capture rates or an unavailable capture path as current', () => {
 for (const backend of ['vulkan', 'opengl', 'd3d9', 'd3d9-fullscreen', 'd3d11', 'd3d11-fullscreen', 'd3d12', 'd3d12-fullscreen']) {
  if (backend.endsWith('-fullscreen')) {
   const api = backend.split('-')[0].toUpperCase();
   assert.equal(backendLabel(backend, strings.ru), api + ', полноэкранный режим');
   assert.equal(backendLabel(backend, strings.en), api + ' fullscreen');
  } else {
   const label = {vulkan:'Vulkan', opengl:'OpenGL'}[backend] ?? 'Direct3D ' + backend.slice(3);
   assert.equal(backendLabel(backend, strings.ru), label);
   assert.equal(backendLabel(backend, strings.en), label);
  }
  const runtime = {...fixture('en','cpu').snapshot.runtime,backend,phase:'active',effect_active:true,surface_visible:true};
  const view = performanceView(runtime);
  assert.equal(view.direct,true);
  assert.equal(view.backend,backend);
  assert.equal(view.fallback,false);
  assert.equal(view.gpuUnavailable,false);
  assert.equal(view.sample,undefined);
  runtime.frame_rates = {state:'current',fresh_frame_fps:27};
  assert.equal(performanceView(runtime).fps,undefined);
  runtime.frame_rates = {state:'current',backend,fresh_frame_fps:119};
  assert.equal(performanceView(runtime).fps,119);
  runtime.surface_visible = false;
  assert.equal(performanceView(runtime).direct,false);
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

test('borderless can precede power and can be restored independently of the filter', async () => {
 for (const lang of ['ru','en']) {
  const data = fixture(lang), labels = strings[lang];
  const act = id => invoke(data,'settings_action',{id});
  const controls = () => windowControls(data,labels);
  const before = structuredClone(data.snapshot.config);
  assert.equal(controls().fullscreen.id,'model:fullscreen:on');
  await act(controls().fullscreen.id);
  assert.equal(controls().fullscreen.id,'model:fullscreen:off');
  assert.equal(controls().active,true);
  assert.equal(controls().owned,true);
  assert.equal(powerIntent(data.model,0),'model:power');
  assert.equal(formatSummary(data.snapshot,true,labels),labels.fullscreen+' · 1920 × 1080');
  assert.deepEqual(data.snapshot.config,before);
  assert.equal(settingGroups(data.model).format.entries.find(e=>e.id==='model:format:window').enabled,false);
  await assert.rejects(act('model:fullscreen:on'));
  await assert.rejects(act('model:format:window'));
  await act('model:power');
  await act(controls().fullscreen.id);
  assert.equal(controls().owned,false);
  assert.equal(powerIntent(data.model,0),'model:off');
  await act(controls().fullscreen.id);
  await act('model:off');
  assert.equal(controls().active,false);
  assert.equal(controls().owned,false);
  assert.equal(formatSummary(data.snapshot,true,labels),labels.formatOff+' · 1280 × 720');
  for (const method of ['window','system']) {
   await act('model:format:'+method);
   assert.equal(controls().fullscreen,null);
   await assert.rejects(act('model:fullscreen:on'));
   await act('model:format:off');
   assert.equal(controls().fullscreen.enabled,true);
  }
 }
});

test('a game-owned fullscreen is never restored, and a lost window retains the emergency exit',async()=>{
 for (const lang of ['ru','en']) {
  const data = fixture(lang), labels = strings[lang];
  const controls = () => windowControls(data,labels);
  assert.equal(windowControls(fixture(lang,'empty'),labels).fullscreen,null);
  data.snapshot.runtime.fullscreen_active = true;
  assert.equal(controls().fullscreen,null);
  assert.ok(controls().help.includes(labels.gameFullscreen));
  data.snapshot.runtime.fullscreen_active = false;
  await invoke(data,'settings_action',{id:'model:fullscreen:on'});
  data.snapshot.runtime.fullscreen_active = false;
  assert.equal(controls().fullscreen.id,'model:fullscreen:off');
  assert.equal(formatSummary(data.snapshot,true,labels),labels.fullscreenChanged);
  data.snapshot.runtime.recovery_pending = true;
  assert.equal(controls().fullscreen.id,'model:off');
  data.snapshot.runtime.recovery_pending = false;
  data.model.sources = [];
  assert.equal(controls().fullscreen.id,'model:off');
  assert.equal(controls().fullscreen.label,labels.restoreAll);
 }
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

test('active window is one selection while guarded commands retain the actual source',()=>{
 for (const language of ['ru','en']) {
  const ui=fixture(language,'auto'), labels=strings[language];
  assert.equal(sourceHint(ui,false,labels),labels.followHelp);
  const real=ui.model.sources[0];
  real.checked=true;
  ui.snapshot.runtime.phase='active';
  assert.deepEqual(sourceOptions(ui.model).filter(e=>e.checked),[ui.model.automatic]);
  assert.equal(real.checked,true);
  assert.equal(sourceHint(ui,false,labels),labels.following(plainLabel(real.label)));
  ui.snapshot.runtime.fullscreen_owned=true;
  assert.equal(sourceHint(ui,false,labels),labels.followPaused);
  ui.snapshot.runtime.fullscreen_owned=false;
  ui.snapshot.runtime.phase='disabled';
  assert.equal(sourceHint(ui,false,labels),labels.followStopped);
  ui.model.automatic.checked=false;
  assert.deepEqual(sourceOptions(ui.model).filter(e=>e.checked),[real]);
 }
});

test('first-run hint uses the actual shortcut only when foreground activation is available',()=>{
 for (const language of ['ru','en']) {
  const ui=fixture(language,'empty'), labels=strings[language];
  ui.snapshot.config.hotkeys.toggle='Ctrl+Alt+F9';
  assert.match(sourceHint(ui,false,labels), /Ctrl\+Alt\+F9/);
  assert.equal(sourceHint(ui,true,labels),labels.sceneHelp);
  for (const block of [
   s=>s.hotkeys.registered=false, s=>s.runtime.recovery_pending=true,
   s=>s.config.aspect.enabled=true, s=>s.runtime.fullscreen_owned=true,
   s=>s.source={id:'pinned'}, s=>s.config.enabled=true
  ]) {
   const copy=structuredClone(ui);
   block(copy.snapshot);
   assert.equal(sourceHint(copy,false,labels),labels.selectHelp);
  }
  assert.equal(sourceHint(fixture(language),false,labels),'');
 }
});

test('in-game waiting, scene, source and preset changes never opt in to capture', async () => {
 for (const language of ['ru', 'en']) {
  const ui = fixture(language,'direct'), labels = strings[language];
  const config = ui.snapshot.config;
  const act = id => invoke(ui, 'settings_action', {id});
  const entries = () => ui.model.settings.flatMap(g => g.entries);
  assert.equal(sourceHint(ui,false,labels),labels.directHelp);
  assert.equal(sourceHint(ui,true,labels),labels.directScene);
  assert.match(labels.install,/OpenGL/);
  assert.match(labels.addon,/\[ADDON\].+AddonPath.+add-ons.+LumaTape\.addon64/);
  assert.match(labels.addonExisting,/LumaTape\.addon64/);
  assert.match(labels.addonRisk,/ReShade/);
  const pause = {addEventListener(type, cb){this[type]=cb}};
  const calls = [];
  bindPower(pause,id=>calls.push(id))(ui.model,0,labels.turnOff);
  assert.equal(pause.textContent,language === 'ru' ? 'Пауза' : 'Pause');
  pause.click();
  assert.deepEqual(calls,['model:off']);
  ui.snapshot.runtime.reason = 'Recovery hint';
  assert.equal(sourceHint(ui,false,labels),'Recovery hint');
  for (const id of ['testcard','model:source:demo','model:preset:classic','model:shape:rounded','model:off','model:power']) {
   await act(id);
   assert.deepEqual(config.capture,{transfer:'direct',allow_window_capture:false},id);
   for (const key of ['format:window','format:system','scale:crop','dar:4:3']) {
    assert.equal(entries().find(e => e.id === 'model:' + key).enabled,false,key);
   }
  }
  for (const transfer of ['auto','gpu','compatibility']) {
   const before = commandContext(ui);
   await act('model:backend:full-' + transfer);
   assert.notEqual(commandContext(ui),before);
   assert.deepEqual(config.capture,{transfer,allow_window_capture:true});
   await act('model:backend:full-direct');
   assert.deepEqual(config.capture,{transfer:'direct',allow_window_capture:false});
  }
 }
});

test('direct idle hides old capture measurements, fallback and driver errors', () => {
 const runtime = fixture('en','cpu').snapshot.runtime;
 runtime.requested_transfer = 'direct';
 for (const phase of ['disabled','waiting-source','starting','error']) {
  runtime.phase = phase;
  const view = performanceView(runtime);
  assert.equal(view.sample,undefined);
  assert.equal(view.backend,'');
  assert.equal(view.fallback,false);
  assert.equal(view.gpuUnavailable,false);
  assert.equal(view.live,false);
 }
});

test('in-game frame buttons preserve shape, source, effect, power and capture policy', async () => {
 for (const lang of ['ru','en']) {
  const ui=fixture(lang,'direct');
  const {config}=ui.snapshot, {model}=ui;
  const act = id => invoke(ui,'settings_action',{id:'model:'+id});
  await act('shape:convex');
  const get = id=>model.settings.flatMap(g=>g.entries).find(e=>e.id==='model:'+id);
  assert.equal(get('backend:full-auto').enabled,false);
  for (const [frame,scale,dar] of [['fit43','fit',4/3],['crop43','crop',4/3],['native','fit',0]]) {
   await act('framing:'+frame);
   assert.equal(config.screen.shape,'convex');
   assert.equal(config.aspect.scale,scale);
   assert.equal(config.aspect.source_dar,dar);
   assert.equal(config.aspect.enabled,false);
   assert.equal(config.input_mode,'keyboard-gamepad');
   assert.equal(config.capture.allow_window_capture,false);
   assert.equal(config.capture.transfer,'direct');
   assert.equal(get('framing:'+frame).checked,true);
   assert.ok(get('scale:crop').enabled && get('scale:stretch').enabled && get('dar:4:3').enabled);
   assert.ok(model.wants_off && model.automatic.checked && model.effects.some(e=>e.checked && e.label==='VHS Tape'));
  }
  await act('scale:stretch');
  assert.ok(!settingGroups(model).framing.entries.some(e=>e.checked));
  await act('source:demo');
  assert.equal(get('backend:full-auto').enabled,true);
  await act('backend:full-auto');
  assert.equal(settingGroups(model).framing,undefined);
  await assert.rejects(act('framing:crop43'));
  assert.equal(config.aspect.scale,'stretch');
 }
});
