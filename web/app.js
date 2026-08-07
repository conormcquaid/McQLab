'use strict';

/* ---- State ---- */
let ws = null;
let project = { name: 'Untitled', bt_latency_ms: 150, bags: [] };
let audioFiles = [];
let projectFiles = [];
let activeProjectFile = null;
let settings = { client_ssid: '', client_passphrase: '', pixelblazes: [], chromatiks: [] };
let pbPatternCache = {}; /* ip → [{id,name}] */
let openBagIds = new Set();
let goCursor = 0;        /* index of next bag to fire */
let pausedBagIds = new Set(); /* bags currently paused */

/* ---- WebSocket ---- */
function connect() {
  const url = `ws://${location.host}/ws`;
  ws = new WebSocket(url);
  ws.onopen = () => {
    setConn(true);
    send({ op: 'list_projects' });
    send({ op: 'list_audio' });
    send({ op: 'get_project' });
    send({ op: 'get_settings' });
  };
  ws.onclose = () => { setConn(false); setTimeout(connect, 2000); };
  ws.onerror = () => { ws.close(); };
  ws.onmessage = (e) => {
    let msg;
    try { msg = JSON.parse(e.data); } catch { return; }
    handleMsg(msg);
  };
}

function send(obj) {
  if (ws && ws.readyState === WebSocket.OPEN)
    ws.send(JSON.stringify(obj));
}

function setConn(ok) {
  document.getElementById('conn-dot').classList.toggle('ok', ok);
}

/* ---- Message handling ---- */
function handleMsg(msg) {
  switch (msg.ev) {
    case 'project_list':
      projectFiles = msg.files || [];
      renderProjectSelect();
      break;
    case 'audio_list':
      audioFiles = msg.files || [];
      document.querySelectorAll('.audio-select').forEach(refreshAudioSelect);
      break;
    case 'project_loaded':
    case 'project_state':
    case 'status':
      if (msg.data) {
        if (msg.data.project) {
          project = msg.data.project;
          syncUI();
        }
        if (typeof msg.data.go_cursor === 'number') {
          goCursor = msg.data.go_cursor;
          updateCursorHighlight();
        }
      }
      break;
    case 'cursor':
      goCursor = msg.pos;
      updateCursorHighlight();
      break;
    case 'saved':
      toast('Saved', 'ok');
      send({ op: 'list_projects' });
      break;
    case 'trick_fired': {
      const el = document.querySelector(`.trick-row[data-trick-id="${msg.id}"]`);
      if (el) { el.classList.add('trick-fired'); setTimeout(() => el.classList.remove('trick-fired'), 600); }
      break;
    }
    case 'settings':
      if (msg.data) { settings = msg.data; renderSettings(); }
      break;
    case 'settings_saved':
      toast('Settings saved', 'ok');
      break;
    case 'hid_learned': {
      const bag = (project.bags || []).find(b => b.id === msg.bag_id);
      if (bag) bag.hid_code = msg.code;
      const input = document.querySelector(`.trig-hid-code[data-bag-id="${msg.bag_id}"]`);
      if (input) input.value = msg.code;
      toast(`Learned code ${msg.code}`, 'ok');
      break;
    }
    case 'pb_patterns':
      if (msg.ip && msg.patterns) {
        pbPatternCache[msg.ip] = msg.patterns;
        document.querySelectorAll(`.pb-pattern-sel[data-ip="${msg.ip}"]`).forEach(sel => {
          populatePbPatterns(sel, msg.ip);
        });
      }
      break;
    case 'error':
      toast(msg.msg || 'Error', 'err');
      break;
  }
}

/* ---- UUID ---- */
function uuid() {
  return 'xxxxxxxx-xxxx-4xxx-yxxx-xxxxxxxxxxxx'.replace(/[xy]/g, c => {
    const r = Math.random() * 16 | 0;
    return (c === 'x' ? r : (r & 0x3 | 0x8)).toString(16);
  });
}

/* ---- Project select (top bar) ---- */
function renderProjectSelect() {
  const sel = document.getElementById('project-select');
  const prev = sel.value;
  sel.innerHTML = '<option value="">— load project —</option>';
  projectFiles.forEach(f => {
    const o = document.createElement('option');
    o.value = f;
    o.textContent = f.replace(/\.json$/, '');
    if (f === activeProjectFile) o.selected = true;
    sel.appendChild(o);
  });
  if (!activeProjectFile && prev) sel.value = prev;
}

/* ---- Sync project state → UI ---- */
function syncUI() {
  document.getElementById('project-name-input').value = project.name || '';
  const latency = project.bt_latency_ms ?? 150;
  document.getElementById('bt-latency').value = latency;
  document.getElementById('bt-latency-val').textContent = `${latency}ms`;
  openBagIds = new Set((project.bags || []).map(b => b.id));
  pausedBagIds.clear();
  renderBags();
}

/* ---- Cursor highlight ---- */
function updateCursorHighlight() {
  document.querySelectorAll('.bag-card').forEach((card, idx) => {
    card.classList.toggle('next-cue', idx === goCursor);
  });
}

/* ---- Collect project state from UI ---- */
function collectProject() {
  project.name = document.getElementById('project-name-input').value.trim() || 'Untitled';
  project.bt_latency_ms = parseInt(document.getElementById('bt-latency').value, 10);
  return project;
}

/* ---- Render all bags ---- */
function renderBags() {
  const container = document.getElementById('bags-container');
  container.innerHTML = '';
  (project.bags || []).forEach((bag, bi) => {
    container.appendChild(buildBagCard(bag, bi));
  });
  updateCursorHighlight();
}

/* ---- Bag card ---- */
function buildBagCard(bag, bi) {
  const card = document.createElement('div');
  card.className = 'bag-card' + (openBagIds.has(bag.id) ? ' open' : '');
  card.dataset.bagId = bag.id;

  /* Header */
  const header = document.createElement('div');
  header.className = 'bag-header';
  header.innerHTML = `
    <span class="bag-chevron">&#9658;</span>
    <img src="assets/bag.svg" class="icon" alt="">
    <input class="bag-name-input" type="text" value="${escHtml(bag.name)}" placeholder="Bag name">
    <button class="pause-btn" title="Pause/resume this bag">⏸</button>
    <button class="now-btn" title="Fire bag now">NOW</button>
    <button class="bag-del-btn" title="Delete bag">&#10005;</button>
  `;
  header.addEventListener('click', e => {
    if (e.target.classList.contains('bag-name-input')) return;
    if (e.target.classList.contains('bag-del-btn')) return;
    if (e.target.classList.contains('now-btn')) return;
    if (e.target.classList.contains('pause-btn')) return;
    card.classList.toggle('open');
    if (card.classList.contains('open')) openBagIds.add(bag.id);
    else openBagIds.delete(bag.id);
  });
  header.querySelector('.bag-name-input').addEventListener('input', e => { bag.name = e.target.value; });
  header.querySelector('.now-btn').addEventListener('click', e => {
    e.stopPropagation();
    send({ op: 'fire_now', bag_id: bag.id });
  });
  const pauseBtn = header.querySelector('.pause-btn');
  if (pausedBagIds.has(bag.id)) pauseBtn.classList.add('paused');
  pauseBtn.addEventListener('click', e => {
    e.stopPropagation();
    if (pausedBagIds.has(bag.id)) {
      pausedBagIds.delete(bag.id);
      pauseBtn.classList.remove('paused');
      send({ op: 'resume_bag', bag_id: bag.id });
    } else {
      pausedBagIds.add(bag.id);
      pauseBtn.classList.add('paused');
      send({ op: 'pause_bag', bag_id: bag.id });
    }
  });
  header.querySelector('.bag-del-btn').addEventListener('click', e => {
    e.stopPropagation();
    project.bags.splice(bi, 1);
    openBagIds.delete(bag.id);
    renderBags();
  });

  /* Body */
  const body = document.createElement('div');
  body.className = 'bag-body';
  body.appendChild(buildBagMeta(bag));
  body.appendChild(buildTriggerRow(bag));
  body.appendChild(buildTricksSection(bag));

  card.appendChild(header);
  card.appendChild(body);
  return card;
}

/* ---- Bag meta row: number, notes, continue mode ---- */
function buildBagMeta(bag) {
  const row = document.createElement('div');
  row.className = 'bag-meta';

  const numIn = document.createElement('input');
  numIn.type = 'text'; numIn.className = 'bag-number-input';
  numIn.value = bag.number || ''; numIn.placeholder = '#';
  numIn.title = 'Cue number';
  numIn.addEventListener('input', e => { bag.number = e.target.value; });

  const notesIn = document.createElement('input');
  notesIn.type = 'text'; notesIn.className = 'bag-notes-input';
  notesIn.value = bag.notes || ''; notesIn.placeholder = 'Notes…';
  notesIn.addEventListener('input', e => { bag.notes = e.target.value; });

  const contSel = document.createElement('select');
  contSel.style.cssText = 'font-size:11px;background:var(--surface2);border:1px solid var(--border);border-radius:4px;color:var(--muted);padding:3px 6px;outline:none;';
  [['none','No continue'],['auto_continue','Auto-continue'],['auto_follow','Auto-follow']].forEach(([v, l]) => {
    const o = document.createElement('option');
    o.value = v; o.textContent = l;
    if ((bag.continue_mode || 'none') === v) o.selected = true;
    contSel.appendChild(o);
  });
  contSel.addEventListener('change', e => { bag.continue_mode = e.target.value; });

  row.appendChild(numIn);
  row.appendChild(notesIn);
  row.appendChild(contSel);
  return row;
}

/* ---- Trigger row ---- */
function buildTriggerRow(bag) {
  const row = document.createElement('div');
  row.className = 'trigger-row';

  const types  = ['osc', 'gpio', 'hid', 'timer', 'none'];
  const labels = ['Incoming OSC', 'GPIO pin (switch)', 'USB HID button', 'Elapsed timer', 'Manual only'];

  let sel = `<label>Auto-trigger</label><select class="trigger-type-sel">`;
  types.forEach((t, i) => {
    const cur = bag.trigger_type === t || (!bag.trigger_type && t === 'osc');
    sel += `<option value="${t}"${cur ? ' selected' : ''}>${labels[i]}</option>`;
  });
  sel += '</select>';
  row.innerHTML = sel;

  const extraOsc = document.createElement('div');
  extraOsc.className = 'trigger-extra' + (bag.trigger_type === 'osc' ? ' visible' : '');
  extraOsc.innerHTML = `<label>OSC endpoint</label>
    <input type="text" class="trig-osc-ep" value="${escHtml(bag.osc_endpoint || '')}" placeholder="/start" style="width:160px">`;

  const extraGpio = document.createElement('div');
  extraGpio.className = 'trigger-extra' + (bag.trigger_type === 'gpio' ? ' visible' : '');
  extraGpio.innerHTML = `<label>GPIO pin</label>
    <input type="number" class="trig-gpio-pin" value="${bag.gpio_pin || 17}" min="1" max="40" style="width:64px">`;

  const extraHid = document.createElement('div');
  extraHid.className = 'trigger-extra' + (bag.trigger_type === 'hid' ? ' visible' : '');
  extraHid.innerHTML = `<label>HID button</label>
    <input type="number" class="trig-hid-code" data-bag-id="${bag.id}" value="${bag.hid_code || 0}" min="0" style="width:64px">
    <button type="button" class="btn-hid-learn">Learn…</button>`;

  const extraTimer = document.createElement('div');
  extraTimer.className = 'trigger-extra' + (bag.trigger_type === 'timer' ? ' visible' : '');
  extraTimer.innerHTML = `<label>Delay (s)</label>
    <input type="number" class="trig-timer-s" value="${bag.timer_seconds || 5}" min="0" step="0.1" style="width:80px">`;

  row.appendChild(extraOsc);
  row.appendChild(extraGpio);
  row.appendChild(extraHid);
  row.appendChild(extraTimer);

  row.querySelector('.trigger-type-sel').addEventListener('change', e => {
    bag.trigger_type = e.target.value;
    extraOsc.classList.toggle('visible',   bag.trigger_type === 'osc');
    extraGpio.classList.toggle('visible',  bag.trigger_type === 'gpio');
    extraHid.classList.toggle('visible',   bag.trigger_type === 'hid');
    extraTimer.classList.toggle('visible', bag.trigger_type === 'timer');
  });
  extraOsc.querySelector('.trig-osc-ep').addEventListener('input', e => { bag.osc_endpoint = e.target.value; });
  extraGpio.querySelector('.trig-gpio-pin').addEventListener('input', e => { bag.gpio_pin = parseInt(e.target.value, 10); });
  extraHid.querySelector('.trig-hid-code').addEventListener('input', e => { bag.hid_code = parseInt(e.target.value, 10) || 0; });
  extraHid.querySelector('.btn-hid-learn').addEventListener('click', () => {
    toast('Press the HID button now…', 'ok');
    send({ op: 'hid_learn_start', bag_id: bag.id });
  });
  extraTimer.querySelector('.trig-timer-s').addEventListener('input', e => { bag.timer_seconds = parseFloat(e.target.value); });

  return row;
}

/* ---- Tricks section ---- */
function buildTricksSection(bag) {
  const wrap = document.createElement('div');

  const lbl = document.createElement('div');
  lbl.className = 'tricks-label';
  lbl.textContent = 'Tricks';
  wrap.appendChild(lbl);

  const list = document.createElement('div');
  list.className = 'tricks-list';
  (bag.tricks || []).forEach(trick => list.appendChild(buildTrickRow(trick, bag)));
  wrap.appendChild(list);

  const addBtn = document.createElement('button');
  addBtn.className = 'btn small';
  addBtn.textContent = '+ Add Trick';
  addBtn.style.marginTop = '4px';
  addBtn.addEventListener('click', () => {
    const trick = { id: uuid(), type: 'play_audio', t: 0, file: '', start_ts: 0, gain: 1, loop: false };
    bag.tricks = bag.tricks || [];
    bag.tricks.push(trick);
    list.appendChild(buildTrickRow(trick, bag));
  });
  wrap.appendChild(addBtn);

  return wrap;
}

/* ---- Trick row ---- */
function buildTrickRow(trick, bag) {
  const row = document.createElement('div');
  row.className = 'trick-row';
  row.dataset.trickId = trick.id;

  const iconImg = document.createElement('img');
  iconImg.src = 'assets/trick.svg';
  iconImg.className = 'icon';
  iconImg.alt = '';
  row.appendChild(iconImg);

  const typeDiv = document.createElement('div');
  const types = ['play_audio', 'send_osc', 'send_pixelblaze', 'fade'];
  const typeLabels = ['Play Audio', 'Send OSC', 'Pixelblaze WS', 'Fade'];
  let tSel = '<select class="trick-type-sel">';
  types.forEach((t, i) => { tSel += `<option value="${t}"${trick.type === t ? ' selected' : ''}>${typeLabels[i]}</option>`; });
  tSel += '</select>';
  typeDiv.innerHTML = tSel;
  row.appendChild(typeDiv);

  const tWrap = document.createElement('div');
  tWrap.className = 'trick-t-wrap';
  tWrap.innerHTML = `<span>t=</span><input type="number" class="trick-t-in" value="${trick.t ?? 0}" min="0" step="0.1" title="Delay in seconds">s`;
  row.appendChild(tWrap);

  const fields = document.createElement('div');
  fields.className = 'trick-fields';
  row.appendChild(fields);

  const del = document.createElement('button');
  del.className = 'trick-del';
  del.title = 'Remove trick';
  del.textContent = '×';
  del.addEventListener('click', () => {
    bag.tricks = (bag.tricks || []).filter(t => t.id !== trick.id);
    row.remove();
  });
  row.appendChild(del);

  function renderFields() {
    fields.innerHTML = '';
    if (trick.type === 'play_audio') {
      const sel = document.createElement('select');
      sel.className = 'audio-select';
      refreshAudioSelect(sel);
      sel.value = trick.file || '';
      sel.addEventListener('change', e => { trick.file = e.target.value; });

      const startLbl = document.createElement('label');
      startLbl.textContent = 'Start at:';
      startLbl.style.cssText = 'font-size:11px;color:var(--muted);white-space:nowrap';
      const startIn = document.createElement('input');
      startIn.type = 'number'; startIn.min = '0'; startIn.step = '0.1';
      startIn.value = trick.audio_start_ts ?? 0;
      startIn.title = 'Start timestamp (s)'; startIn.style.width = '72px';
      startIn.addEventListener('input', e => { trick.audio_start_ts = parseFloat(e.target.value); });

      const gainLbl = document.createElement('label');
      gainLbl.textContent = 'Vol:';
      gainLbl.style.cssText = 'font-size:11px;color:var(--muted);white-space:nowrap';
      const gainIn = document.createElement('input');
      gainIn.type = 'number'; gainIn.min = '0'; gainIn.max = '2'; gainIn.step = '0.05';
      gainIn.value = trick.gain ?? 1;
      gainIn.title = 'Volume (0–2, default 1)'; gainIn.style.width = '60px';
      gainIn.addEventListener('input', e => { trick.gain = parseFloat(e.target.value); });

      const loopLbl = document.createElement('label');
      loopLbl.style.cssText = 'font-size:11px;color:var(--muted);white-space:nowrap;display:flex;align-items:center;gap:4px;cursor:pointer';
      const loopChk = document.createElement('input');
      loopChk.type = 'checkbox'; loopChk.checked = trick.loop || false;
      loopChk.addEventListener('change', e => { trick.loop = e.target.checked; });
      loopLbl.appendChild(loopChk);
      loopLbl.appendChild(document.createTextNode('Loop'));

      [sel, startLbl, startIn, gainLbl, gainIn, loopLbl].forEach(el => fields.appendChild(el));

    } else if (trick.type === 'send_osc') {
      const ipIn   = inp('text',   trick.osc_ip || '',      'IP',        '120px');
      const portIn = inp('number', trick.osc_port || 8000,  'Port',       '64px');
      portIn.min = '1'; portIn.max = '65535';
      const epIn   = inp('text',   trick.osc_endpoint || '', '/endpoint', '140px');
      const vtSel  = document.createElement('select');
      ['float32','int32'].forEach(v => {
        const o = document.createElement('option');
        o.value = v; o.textContent = v;
        if (trick.osc_value_type === v) o.selected = true;
        vtSel.appendChild(o);
      });
      const valIn = inp('number', trick.value ?? 0, 'Value', '72px');
      valIn.step = trick.osc_value_type === 'int32' ? '1' : 'any';
      ipIn.addEventListener('input',   e => { trick.osc_ip = e.target.value; });
      portIn.addEventListener('input', e => { trick.osc_port = parseInt(e.target.value, 10); });
      epIn.addEventListener('input',   e => { trick.osc_endpoint = e.target.value; });
      vtSel.addEventListener('change', e => {
        trick.osc_value_type = e.target.value;
        valIn.step = e.target.value === 'int32' ? '1' : 'any';
        if (e.target.value === 'int32') { trick.value = Math.round(trick.value || 0); valIn.value = trick.value; }
      });
      valIn.addEventListener('input',  e => {
        trick.value = trick.osc_value_type === 'int32' ? parseInt(e.target.value, 10) : parseFloat(e.target.value);
      });
      [ipIn, portIn, epIn, vtSel, valIn].forEach(el => fields.appendChild(el));

    } else if (trick.type === 'send_pixelblaze') {
      const ipIn  = inp('text', trick.pb_ip || '',      'Pixelblaze IP', '130px');
      const cmdIn = inp('text', trick.pb_command || '', 'JSON command',  '200px');
      ipIn.addEventListener('input',  e => { trick.pb_ip = e.target.value; });
      cmdIn.addEventListener('input', e => { trick.pb_command = e.target.value; });

      const browseBtn = document.createElement('button');
      browseBtn.className = 'btn small';
      browseBtn.textContent = 'Browse';
      browseBtn.addEventListener('click', () => {
        const ip = ipIn.value.trim();
        if (!ip) { toast('Enter Pixelblaze IP first', 'err'); return; }
        send({ op: 'pb_list_patterns', ip });
      });

      const patSel = document.createElement('select');
      patSel.className = 'pb-pattern-sel';
      patSel.dataset.ip = trick.pb_ip || '';
      patSel.style.display = 'none';
      patSel.addEventListener('change', e => {
        if (e.target.value) {
          trick.pb_command = `{"activeProgramId":"${e.target.value}"}`;
          cmdIn.value = trick.pb_command;
        }
      });
      if (trick.pb_ip && pbPatternCache[trick.pb_ip]) populatePbPatterns(patSel, trick.pb_ip);
      ipIn.addEventListener('input', e => { patSel.dataset.ip = e.target.value; });

      [ipIn, browseBtn, patSel, cmdIn].forEach(el => fields.appendChild(el));

    } else if (trick.type === 'fade') {
      /* Bag selector for target */
      const tgtSel = document.createElement('select');
      tgtSel.style.cssText = 'background:var(--bg);border:1px solid var(--border);border-radius:4px;color:var(--text);padding:4px 7px;font-size:12px;outline:none;max-width:180px;';
      tgtSel.title = 'Target bag to fade';
      tgtSel.innerHTML = '<option value="">— target bag —</option>';
      (project.bags || []).forEach(b => {
        if (b.id === bag.id) return; /* skip own bag */
        const o = document.createElement('option');
        o.value = b.id;
        o.textContent = (b.number ? b.number + ' ' : '') + (b.name || b.id.slice(0,8));
        if (b.id === trick.fade_bag_id) o.selected = true;
        tgtSel.appendChild(o);
      });
      tgtSel.addEventListener('change', e => { trick.fade_bag_id = e.target.value; });

      const gainLbl = document.createElement('label');
      gainLbl.textContent = '→';
      gainLbl.style.cssText = 'font-size:13px;color:var(--muted)';
      const gainIn = inp('number', trick.fade_target_gain ?? 0, 'Target vol', '64px');
      gainIn.min = '0'; gainIn.max = '2'; gainIn.step = '0.05';
      gainIn.title = 'Target volume (0 = silence)';
      gainIn.addEventListener('input', e => { trick.fade_target_gain = parseFloat(e.target.value); });

      const durLbl = document.createElement('label');
      durLbl.textContent = 'over';
      durLbl.style.cssText = 'font-size:11px;color:var(--muted)';
      const durIn = inp('number', trick.fade_duration ?? 2, 'Duration', '60px');
      durIn.min = '0.1'; durIn.step = '0.1';
      durIn.title = 'Fade duration (seconds)';
      durIn.addEventListener('input', e => { trick.fade_duration = parseFloat(e.target.value); });
      const durS = document.createTextNode('s');

      const stopLbl = document.createElement('label');
      stopLbl.style.cssText = 'font-size:11px;color:var(--muted);display:flex;align-items:center;gap:4px;cursor:pointer';
      const stopChk = document.createElement('input');
      stopChk.type = 'checkbox'; stopChk.checked = trick.fade_stop_when_done || false;
      stopChk.addEventListener('change', e => { trick.fade_stop_when_done = e.target.checked; });
      stopLbl.appendChild(stopChk);
      stopLbl.appendChild(document.createTextNode('Stop when done'));

      [tgtSel, gainLbl, gainIn, durLbl, durIn, durS, stopLbl].forEach(el => fields.appendChild(el));
    }
  }

  typeDiv.querySelector('.trick-type-sel').addEventListener('change', e => {
    trick.type = e.target.value;
    renderFields();
  });
  tWrap.querySelector('.trick-t-in').addEventListener('input', e => { trick.t = parseFloat(e.target.value); });

  renderFields();
  return row;
}

function inp(type, value, placeholder, width) {
  const el = document.createElement('input');
  el.type = type; el.value = value; el.placeholder = placeholder;
  if (width) el.style.width = width;
  return el;
}

function refreshAudioSelect(sel) {
  const cur = sel.value;
  sel.innerHTML = '<option value="">— select file —</option>';
  audioFiles.forEach(f => {
    const o = document.createElement('option');
    o.value = f; o.textContent = f;
    if (f === cur) o.selected = true;
    sel.appendChild(o);
  });
  if (cur) sel.value = cur;
}

/* ---- Toast ---- */
let toastTimer = null;
function toast(msg, type = '') {
  const el = document.getElementById('toast');
  el.textContent = msg;
  el.className = 'show ' + type;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { el.className = ''; }, 2500);
}

function escHtml(s) {
  return String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/"/g,'&quot;');
}

/* ---- Toolbar / project bar actions ---- */
document.getElementById('project-select').addEventListener('change', e => {
  const f = e.target.value;
  if (!f) return;
  activeProjectFile = f;
  send({ op: 'load', name: f });
  e.target.value = '';
});

document.getElementById('project-name-input').addEventListener('input', e => {
  project.name = e.target.value;
});

document.getElementById('btn-save').addEventListener('click', () => {
  const p = collectProject();
  send({ op: 'save', project: p });
});

document.getElementById('btn-go').addEventListener('click', () => {
  send({ op: 'go' });
});

document.getElementById('btn-stop-all').addEventListener('click', () => {
  send({ op: 'stop_all' });
  pausedBagIds.clear();
  document.querySelectorAll('.pause-btn.paused').forEach(b => b.classList.remove('paused'));
  toast('Stopped all cues');
});

document.getElementById('btn-new-project').addEventListener('click', () => {
  project = { name: 'Untitled', bt_latency_ms: 150, bags: [] };
  activeProjectFile = null;
  goCursor = 0;
  pausedBagIds.clear();
  syncUI();
  renderProjectSelect();
});

document.getElementById('btn-add-bag').addEventListener('click', () => {
  const bag = {
    id: uuid(), name: 'New Bag', number: '', notes: '',
    trigger_type: 'none', continue_mode: 'none',
    osc_endpoint: '', gpio_pin: 17, hid_code: 0, timer_seconds: 5, tricks: []
  };
  project.bags = project.bags || [];
  project.bags.push(bag);
  openBagIds.add(bag.id);
  const card = buildBagCard(bag, project.bags.length - 1);
  document.getElementById('bags-container').appendChild(card);
  updateCursorHighlight();
});

document.getElementById('bt-latency').addEventListener('input', e => {
  const v = parseInt(e.target.value, 10);
  document.getElementById('bt-latency-val').textContent = `${v}ms`;
  project.bt_latency_ms = v;
  send({ op: 'set_bt_latency', ms: v });
});

/* ---- Pixelblaze pattern selector ---- */
function populatePbPatterns(sel, ip) {
  const patterns = pbPatternCache[ip] || [];
  sel.innerHTML = '<option value="">— select pattern —</option>';
  patterns.forEach(p => {
    const o = document.createElement('option');
    o.value = p.id; o.textContent = p.name;
    sel.appendChild(o);
  });
  sel.style.display = patterns.length ? '' : 'none';
}

/* ---- Settings panel ---- */
function renderSettings() {
  document.getElementById('set-ap-ssid').value = settings.client_ssid || '';
  document.getElementById('set-ap-pass').value = settings.client_passphrase || '';
  renderIpList('set-pb-list', settings.pixelblazes || [], 'Pixelblaze IP');
  renderIpList('set-chr-list', settings.chromatiks || [], 'host:port');
}

function renderIpList(containerId, items, placeholder) {
  const container = document.getElementById(containerId);
  container.innerHTML = '';
  items.forEach((ip, i) => {
    const row = document.createElement('div');
    row.className = 'settings-ip-row';
    const inp2 = document.createElement('input');
    inp2.type = 'text'; inp2.value = ip; inp2.placeholder = placeholder;
    inp2.addEventListener('input', e => { items[i] = e.target.value; });
    const del = document.createElement('button');
    del.className = 'settings-ip-del'; del.textContent = '✕';
    del.addEventListener('click', () => { items.splice(i, 1); renderIpList(containerId, items, placeholder); });
    row.appendChild(inp2); row.appendChild(del);
    container.appendChild(row);
  });
}

function collectSettings() {
  settings.client_ssid = document.getElementById('set-ap-ssid').value.trim();
  settings.client_passphrase = document.getElementById('set-ap-pass').value.trim();
  return settings;
}

function openSettings()  {
  document.getElementById('settings-panel').classList.add('open');
  document.getElementById('settings-overlay').classList.add('open');
}
function closeSettings() {
  document.getElementById('settings-panel').classList.remove('open');
  document.getElementById('settings-overlay').classList.remove('open');
}

document.getElementById('btn-settings').addEventListener('click', openSettings);
document.getElementById('btn-settings-close').addEventListener('click', closeSettings);
document.getElementById('settings-overlay').addEventListener('click', closeSettings);

document.getElementById('btn-add-pb').addEventListener('click', () => {
  settings.pixelblazes = settings.pixelblazes || [];
  settings.pixelblazes.push('');
  renderIpList('set-pb-list', settings.pixelblazes, 'Pixelblaze IP');
});
document.getElementById('btn-add-chr').addEventListener('click', () => {
  settings.chromatiks = settings.chromatiks || [];
  settings.chromatiks.push('');
  renderIpList('set-chr-list', settings.chromatiks, 'host:port');
});

document.getElementById('btn-save-settings').addEventListener('click', () => {
  send({ op: 'save_settings', data: collectSettings() });
});

/* ---- Boot ---- */
connect();
