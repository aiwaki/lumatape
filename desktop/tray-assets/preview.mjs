// Explicit browser-only preview. Never used in a Tauri window or engine path.
const clone = x => structuredClone(x);
export function fixture(language='en', sample) {
 const ru = language === 'ru';
 const entry = (id,label,checked=false) => ({id,label,checked,enabled:true});
 const choices = (kind,items) => items.map(([id,label],i)=>entry(`model:${kind}:${id}`,label,!i));
 const data = {language,bundled_addon:true,version:'preview',busy:false,autostart:{enabled:false,can_toggle:true},model:{emergency_sequence:0,status:ru?'Эффект выключен':'Effect off',wants_off:false,power:entry('model:power',ru?'Включить':'Turn on',null),confirmation_pending:false,sources:[entry('model:source:demo','LumaTape test card',true)],effects:choices('preset',[['subtle','Subtle CRT'],['classic','CRT Classic'],['soft','Soft TV'],['light','VHS Light'],['tape','VHS Tape']]),settings:[
  {label:ru?'Форма экрана':'Screen shape',entries:choices('shape',[['flat',ru?'Плоский':'Flat'],['rounded',ru?'Скруглённый CRT':'Rounded CRT'],['convex',ru?'Выпуклый CRT':'Curved CRT']])},
  {label:'4:3',entries:choices('format',[['off',ru?'Исходный формат':'Original aspect ratio'],['window',ru?'Окно игры 4:3':'4:3 game window'],['system',ru?'Разрешение Windows':'Windows resolution']])},
  {label:ru?'Обработка':'Processing',entries:choices('backend',[['full-direct',ru?'В игре':'In-game'],['full-auto',ru?'Захват окна Windows':'Windows capture'],['full-gpu',ru?'Захват окна · GPU':'Window capture · GPU'],['full-compatibility',ru?'Захват окна · CPU':'Window capture · CPU'],['overlay','Lightweight']])},
  {label:ru?'Искажения':'Distortion',entries:choices('input',[['mouse-exact',ru?'Точные клики':'Accurate clicks'],['keyboard-gamepad',ru?'Произвольные искажения':'Arbitrary distortion']])},
  {label:ru?'Масштаб':'Scaling',entries:choices('scale',[['fit',ru?'Вписать целиком':'Fit entire image'],['crop',ru?'Заполнить с обрезкой':'Fill and crop'],['stretch',ru?'Растянуть':'Stretch']])},
  {label:ru?'Пропорции старой игры':'Legacy game aspect ratio',entries:choices('dar',[['auto',ru?'Как в окне':'As in the window'],['4:3',ru?'4:3 · например 320×200':'4:3 · e.g. 320×200']])},
  {label:ru?'Горячие клавиши':'Hotkeys',entries:choices('hotkeys',[['standard','Ctrl+Alt+F9 / Ctrl+Alt+F10'],['compact','Ctrl+Shift+9 / Ctrl+Shift+0']])}
 ]},snapshot:{confirmation_deadline:null,config:{aspect:{enabled:false,method:'window'}},runtime:{phase:'disabled',backend:'none',format_active:false,fullscreen_owned:false,fullscreen_active:false,source_client:{width:1280,height:720},frame_rates:{state:'unavailable',present_fps:null,fresh_frame_fps:null}}}};
 if (sample === 'cpu' || sample === 'gpu') {
  const cpu = sample === 'cpu';
  const runtime = data.snapshot.runtime;
  runtime.requested_transfer = 'auto';
  runtime.gpu = cpu ? {state:'unavailable',code:'gpu_interop_unavailable'} : {state:'available'};
  runtime.frame_rates = {state:'stale',last_sample:{
   backend:cpu?'full-compatibility':'full-gpu',refresh_hz:120,pacing:cpu?'timer':'vsync',
   observed_at:new Date().toISOString(),
   fresh_frame_fps:cpu?26.4:30.2,present_fps:cpu?29.1:119.7,
   fresh_interval_p95_ms:cpu?51.6:33.9,fresh_interval_max_ms:cpu?63.3:49.9,
   acquire_ms:cpu?4.21:0.54,release_ms:0.31,swap_ms:cpu?0.12:6.12
  }};
 }
 const inGame = sample === 'direct';
 for (const e of data.model.settings[2].entries) e.checked = e.id === (inGame ? 'model:backend:full-direct' : 'model:backend:full-auto');
 if (inGame) {
  for (const e of data.model.effects) e.checked = e.label === 'VHS Tape';
  for (const e of data.model.settings[6].entries) e.checked = e.id === 'model:hotkeys:compact';
 }
 data.model.automatic = {id:'model:follow',label:ru?'Активное окно':'Active window',enabled:true,checked:inGame || sample==='auto'};
 if (inGame || sample === 'auto') {
   data.snapshot.config.auto_window=true;
   data.snapshot.runtime.phase='waiting-source';
   data.model.wants_off=true;
   data.model.status=ru?'Жду активное окно':'Waiting for an active window';
 }
 if (inGame || sample === 'empty' || sample === 'auto') {
  data.model.sources[0].checked = false;
  data.snapshot.runtime.source_client = null;
 }
 syncDemo(data);
 return data;
}
function syncDemo({language, model, snapshot}) {
 const ru = language === 'ru';
 const group = key => model.settings.find(g => g.entries[0].id.startsWith('model:' + key + ':'));
 const entries = model.settings.flatMap(g => g.entries);
 const item = id => entries.find(e => e.id === 'model:' + id);
 const backend = group('backend').entries.find(e => e.checked).id.split(':')[2];
 const inGame = backend === 'full-direct';
 model.testcard_label = inGame ? (ru?'Тестовая сцена · без эффекта':'Test scene · no effect') : (ru?'Тестовая сцена':'Test scene');
 const autoConvex = model.automatic.checked && item('shape:convex').checked;
 item('input:mouse-exact').label = inGame ? (ru?'Без обрезки и растяжения':'No cropping or stretching') : (ru?'Точные клики':'Accurate clicks');
 snapshot.config.aspect.source_dar = item('dar:4:3').checked ? 4/3 : 0;
 snapshot.config.aspect.scale = group('scale').entries.find(e=>e.checked).id.split(':')[2];
 snapshot.config.input_mode = group('input').entries.find(e=>e.checked).id.split(':')[2];
 snapshot.config.screen = {shape:group('shape').entries.find(e=>e.checked).id.split(':')[2]};
 model.settings = model.settings.filter(g => !g.entries[0].id.startsWith('model:framing:'));
 if (inGame) {
  const active = item('scale:fit').checked ? (item('dar:auto').checked ? 'native' : 'fit43') :
   item('scale:crop').checked && item('dar:4:3').checked ? 'crop43' : '';
  const frames = [['native',ru?'Исходный':'Original'],['fit43',ru?'Вписать 4:3':'Fit 4:3'],['crop43',ru?'4:3 с обрезкой':'Crop 4:3']];
  model.settings.push({label:ru?'Кадр':'Framing', entries:frames.map(([id,label])=>({id:'model:framing:'+id,label,checked:id===active,enabled:true}))});
 }
 snapshot.config.capture = {transfer:backend === 'overlay' ? 'gpu' : backend.slice(5),allow_window_capture:!inGame && backend !== 'overlay'};
 snapshot.runtime.requested_transfer = snapshot.config.capture.transfer;
 if (model.wants_off && model.automatic?.checked) {
  snapshot.runtime.phase='waiting-source';
  model.power.label = ru?'Пауза':'Pause';
  model.status = inGame ? (ru?'Ждём совместимую игру':'Waiting for a compatible game')
   : (ru?'Жду активное окно':'Waiting for an active window');
 }
 const source = model.sources.some(e => e.checked);
 const {fullscreen_owned:owned, fullscreen_active:active} = snapshot.runtime;
 model.power.enabled = source || owned || !!model.automatic?.checked;
 item('format:system').enabled = item('format:window').enabled = !inGame && source && !owned;
 model.fullscreen = {id:'model:fullscreen:' + (owned ? 'off' : 'on'),checked:active,
  label:owned ? (ru ? 'Вернуть окно' : 'Restore window') : (ru ? 'На весь экран' : 'Go fullscreen'),
  enabled:source && !model.confirmation_pending && (owned || (!active && !snapshot.config.aspect.enabled))};
 const canWarp = item('input:keyboard-gamepad').checked && !item('backend:overlay').checked;
 for (const id of ['scale:crop','scale:stretch','dar:4:3']) item(id).enabled = canWarp;
 item('input:mouse-exact').enabled = item('scale:fit').checked && item('dar:auto').checked;
 item('backend:full-direct').enabled = !snapshot.config.aspect.enabled;
 item('shape:convex').enabled = inGame || (!model.automatic.checked && !item('backend:overlay').checked);
 for (const id of ['full-auto','full-gpu','full-compatibility']) item('backend:'+id).enabled = !autoConvex;
 item('backend:overlay').enabled = item('input:mouse-exact').enabled && !item('shape:convex').checked;
 const hotkeys = group('hotkeys');
 const keys = hotkeys.entries.find(e => e.checked).label.split(' / ');
 snapshot.hotkeys = {registered:true};
 snapshot.config.hotkeys = {toggle:keys[0], emergency:keys[1]};
 const actions = ru ? ['Включить / выключить эффект','Аварийно отключить и восстановить'] : ['Toggle effect','Emergency off and restore'];
 hotkeys.entries = hotkeys.entries.filter(e => e.checked !== null).concat(actions.map((text,i) => ({
  id:'model:hotkey-help-' + i,label:keys[i] + ' — ' + text,checked:null,enabled:false
 })));
}
export async function invoke(data, command, payload) {
 const {snapshot,model} = data;
 const ru = data.language === 'ru';
 const expired = Date.parse(snapshot.confirmation_deadline) <= Date.now();
 const id = expired ? 'model:format:off' : payload?.id || '';
 const format = id === 'model:off' ? 'model:format:off' : id;
 if (id.startsWith('model:fullscreen:') || id === 'model:off') {
  if (id !== 'model:off' && (id !== model.fullscreen.id || !model.fullscreen.enabled)) throw new Error('Fullscreen action unavailable');
  const enter = id === 'model:fullscreen:on';
  snapshot.runtime.fullscreen_owned = snapshot.runtime.fullscreen_active = enter;
  snapshot.runtime.source_client = enter ? {width:1920,height:1080} : {width:1280,height:720};
 }
 if(id==='model:follow' || id.startsWith('model:source:')) snapshot.config.auto_window=model.automatic.checked=id==='model:follow';
 if (id.startsWith('model:source:')) snapshot.runtime.source_client = {width:1280,height:720};
 if(id==='model:off'||id==='model:power') {
  model.wants_off = id === 'model:power';
  snapshot.runtime.phase = model.wants_off ? 'paused-settings' : 'disabled';
  model.power.label = model.wants_off ? (ru?'Выключить':'Turn off') : (ru?'Включить':'Turn on');
  model.status = model.wants_off ? (ru?'Пауза · вернитесь в игру':'Paused · return to the game') : (ru?'Эффект выключен':'Effect off');
 }
 if(format.startsWith('model:format:')) {
  if (snapshot.runtime.fullscreen_owned) throw new Error('Restore the window first');
  const method = format.split(':')[2];
  snapshot.config.aspect = {enabled:method!=='off',method};
  snapshot.runtime.format_active = method!=='off';
  snapshot.runtime.source_client = {width:method==='window'?960:1280,height:720};
  snapshot.confirmation_deadline = method==='system' ? new Date(Date.now()+15000).toISOString() : null;
  model.confirmation_pending = method==='system';
 }
 if(id==='confirm') {
  snapshot.confirmation_deadline = null;
  model.confirmation_pending = false;
 }
 if(id==='autostart') data.autostart.enabled=!data.autostart.enabled;
 if (id.startsWith('model:framing:')) {
  if (!model.settings.some(g => g.entries.some(e => e.id===id && e.enabled))) throw new Error('Framing unavailable');
  const native = id === 'model:framing:native';
  const choices = {dar:native?'auto':'4:3',scale:id.endsWith('crop43')?'crop':'fit'};
  if (!native) choices.input = 'keyboard-gamepad';
  for (const e of model.settings.flatMap(g=>g.entries)) {
   const [,group] = e.id.split(':');
   if (choices[group] && e.checked !== null) e.checked = e.id === 'model:'+group+':'+choices[group];
  }
 }
 for(const entries of [model.sources,model.effects,...model.settings.map(g=>g.entries)]) {
  if(entries.some(e=>e.id===format)) for(const e of entries) if(e.checked!==null)e.checked=e.id===format;
 }
 syncDemo(data);
 if(command==='settings_snapshot') return clone(data);
}
