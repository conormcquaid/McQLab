'use strict';

/* ---- State ---- */
let ws = null;
let project = { name: 'Untitled', bt_latency_ms: 150, bags: [] };
let audioFiles = [];
let projectFiles = [];
let activeProjectFile = null;

/* ---- WebSocket ---- */
function connect() {
  const url = `ws://${location.host}/ws`;
  ws = new WebSocket(url);
  ws.onopen = () => {
    setConn(true);
    send({ op: 'list_projects' });
    send({ op: 'list_audio' });
    send({ op: 'get_project' });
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
      renderProjectList();
      break;
    case 'audio_list':
      audioFiles = msg.files || [];
      document.querySelectorAll('.audio-select').forEach(refreshAudioSelect);
      break;
    case 'project_loaded':
    case 'project_state':
      if (msg.data && msg.data.project) {
        project = msg.data.project;
        syncUI();
      }
      break;
    case 'saved':
      toast('Project saved', 'ok');
      send({ op: 'list_projects' });
      break;
    case 'trick_fired': {
      const el = document.querySelector(`.trick-row[data-trick-id="${msg.id}"]`);
      if (el) { el.classList.add('trick-fired'); setTimeout(() => el.classList.remove('trick-fired'), 600); }
      break;
    }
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

/* ---- Project list sidebar ---- */
function renderProjectList() {
  const el = document.getElementById('project-list');
  el.innerHTML = '';
  projectFiles.forEach(f => {
    const d = document.createElement('div');
    d.className = 'project-item' + (f === activeProjectFile ? ' active' : '');
    d.textContent = f.replace(/\.json$/, '');
    d.title = f;
    d.onclick = () => { activeProjectFile = f; send({ op: 'load', name: f }); renderProjectList(); };
    el.appendChild(d);
  });
}

/* ---- Sync project state → UI ---- */
function syncUI() {
  document.getElementById('project-name-input').value = project.name || '';
  const latency = project.bt_latency_ms ?? 150;
  document.getElementById('bt-latency').value = latency;
  document.getElementById('bt-latency-val').textContent = `${latency} ms`;
  renderBags();
}

/* ---- Collect project state from UI ---- */
function collectProject() {
  project.name = document.getElementById('project-name-input').value.trim() || 'Untitled';
  project.bt_latency_ms = parseInt(document.getElementById('bt-latency').value, 10);
  /* Bags are kept in sync via event handlers */
  return project;
}

/* ---- Render all bags ---- */
function renderBags() {
  const container = document.getElementById('bags-container');
  container.innerHTML = '';
  (project.bags || []).forEach((bag, bi) => {
    container.appendChild(buildBagCard(bag, bi));
  });
}

/* ---- Bag card ---- */
function buildBagCard(bag, bi) {
  const card = document.createElement('div');
  card.className = 'bag-card open';
  card.dataset.bagId = bag.id;

  /* Header */
  const header = document.createElement('div');
  header.className = 'bag-header';
  header.innerHTML = `
    <span class="bag-chevron">&#9658;</span>
    <input class="bag-name-input" type="text" value="${escHtml(bag.name)}" placeholder="Bag name">
    <button class="now-btn">Now</button>
    <button class="bag-del-btn" title="Delete bag">&#10005;</button>
  `;
  header.querySelector('.bag-chevron').addEventListener('click', () => card.classList.toggle('open'));
  header.querySelector('.bag-name-input').addEventListener('input', e => { bag.name = e.target.value; });
  header.querySelector('.now-btn').addEventListener('click', e => {
    e.stopPropagation();
    send({ op: 'fire_now', bag_id: bag.id });
  });
  header.querySelector('.bag-del-btn').addEventListener('click', e => {
    e.stopPropagation();
    project.bags.splice(bi, 1);
    renderBags();
  });

  /* Body */
  const body = document.createElement('div');
  body.className = 'bag-body';
  body.appendChild(buildTriggerRow(bag));
  body.appendChild(buildTricksSection(bag));

  card.appendChild(header);
  card.appendChild(body);
  return card;
}

/* ---- Trigger row ---- */
function buildTriggerRow(bag) {
  const row = document.createElement('div');
  row.className = 'trigger-row';

  const types = ['ui_now', 'osc', 'gpio', 'timer'];
  const labels = ['UI Now button only', 'Incoming OSC', 'GPIO pin (switch)', 'Elapsed timer'];

  let sel = `<label>Trigger</label><select class="trigger-type-sel">`;
  types.forEach((t, i) => {
    sel += `<option value="${t}"${bag.trigger_type === t ? ' selected' : ''}>${labels[i]}</option>`;
  });
  sel += '</select>';

  row.innerHTML = sel;

  /* Extra fields */
  const extraOsc = document.createElement('div');
  extraOsc.className = 'trigger-extra' + (bag.trigger_type === 'osc' ? ' visible' : '');
  extraOsc.innerHTML = `<label>OSC endpoint</label>
    <input type="text" class="trig-osc-ep" value="${escHtml(bag.osc_endpoint || '')}" placeholder="/start" style="width:160px">`;

  const extraGpio = document.createElement('div');
  extraGpio.className = 'trigger-extra' + (bag.trigger_type === 'gpio' ? ' visible' : '');
  extraGpio.innerHTML = `<label>GPIO pin</label>
    <input type="number" class="trig-gpio-pin" value="${bag.gpio_pin || 17}" min="1" max="40" style="width:64px">`;

  const extraTimer = document.createElement('div');
  extraTimer.className = 'trigger-extra' + (bag.trigger_type === 'timer' ? ' visible' : '');
  extraTimer.innerHTML = `<label>Delay (s)</label>
    <input type="number" class="trig-timer-s" value="${bag.timer_seconds || 5}" min="0" step="0.1" style="width:80px">`;

  row.appendChild(extraOsc);
  row.appendChild(extraGpio);
  row.appendChild(extraTimer);

  /* Events */
  row.querySelector('.trigger-type-sel').addEventListener('change', e => {
    bag.trigger_type = e.target.value;
    extraOsc.classList.toggle('visible', bag.trigger_type === 'osc');
    extraGpio.classList.toggle('visible', bag.trigger_type === 'gpio');
    extraTimer.classList.toggle('visible', bag.trigger_type === 'timer');
  });
  extraOsc.querySelector('.trig-osc-ep').addEventListener('input', e => { bag.osc_endpoint = e.target.value; });
  extraGpio.querySelector('.trig-gpio-pin').addEventListener('input', e => { bag.gpio_pin = parseInt(e.target.value, 10); });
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
    const trick = { id: uuid(), type: 'play_audio', t: 0, file: '', start_ts: 0 };
    bag.tricks = bag.tricks || [];
    bag.tricks.push(trick);
    const row = buildTrickRow(trick, bag);
    list.appendChild(row);
  });
  wrap.appendChild(addBtn);

  return wrap;
}

/* ---- Trick row ---- */
function buildTrickRow(trick, bag) {
  const row = document.createElement('div');
  row.className = 'trick-row';
  row.dataset.trickId = trick.id;

  /* Type selector */
  const typeDiv = document.createElement('div');
  const types = ['play_audio', 'send_osc', 'send_pixelblaze'];
  const typeLabels = ['Play Audio', 'Send OSC', 'Pixelblaze WS'];
  let tSel = '<select class="trick-type-sel">';
  types.forEach((t, i) => { tSel += `<option value="${t}"${trick.type === t ? ' selected' : ''}>${typeLabels[i]}</option>`; });
  tSel += '</select>';
  typeDiv.innerHTML = tSel;
  row.appendChild(typeDiv);

  /* Delay t */
  const tWrap = document.createElement('div');
  tWrap.className = 'trick-t-wrap';
  tWrap.innerHTML = `<span>t=</span><input type="number" class="trick-t-in" value="${trick.t ?? 0}" min="0" step="0.1" title="Delay in seconds">s`;
  row.appendChild(tWrap);

  /* Fields container */
  const fields = document.createElement('div');
  fields.className = 'trick-fields';
  row.appendChild(fields);

  /* Delete */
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
      const startIn = document.createElement('input');
      startIn.type = 'number'; startIn.min = '0'; startIn.step = '0.1';
      startIn.value = trick.audio_start_ts ?? 0;
      startIn.placeholder = 'Start (s)'; startIn.title = 'Start timestamp (s)'; startIn.style.width = '80px';
      startIn.addEventListener('input', e => { trick.audio_start_ts = parseFloat(e.target.value); });
      fields.appendChild(sel);
      fields.appendChild(startIn);

    } else if (trick.type === 'send_osc') {
      const ipIn  = inp('text', trick.osc_ip || '', 'IP', '120px');
      const portIn = inp('number', trick.osc_port || 8000, 'Port', '64px');
      portIn.min = '1'; portIn.max = '65535';
      const epIn  = inp('text', trick.osc_endpoint || '', '/endpoint', '140px');
      const vtSel = document.createElement('select');
      ['float32','int32'].forEach(v => {
        const o = document.createElement('option');
        o.value = v; o.textContent = v;
        if (trick.osc_value_type === v) o.selected = true;
        vtSel.appendChild(o);
      });
      const valIn = inp('number', trick.value ?? 0, 'Value', '72px');
      valIn.step = 'any';
      ipIn.addEventListener('input',  e => { trick.osc_ip = e.target.value; });
      portIn.addEventListener('input', e => { trick.osc_port = parseInt(e.target.value, 10); });
      epIn.addEventListener('input',  e => { trick.osc_endpoint = e.target.value; });
      vtSel.addEventListener('change',e => { trick.osc_value_type = e.target.value; });
      valIn.addEventListener('input', e => { trick.value = parseFloat(e.target.value); });
      [ipIn, portIn, epIn, vtSel, valIn].forEach(el => fields.appendChild(el));

    } else if (trick.type === 'send_pixelblaze') {
      const ipIn  = inp('text', trick.pb_ip || '', 'Pixelblaze IP', '140px');
      const cmdIn = inp('text', trick.pb_command || '', 'JSON command', '220px');
      ipIn.addEventListener('input',  e => { trick.pb_ip = e.target.value; });
      cmdIn.addEventListener('input', e => { trick.pb_command = e.target.value; });
      [ipIn, cmdIn].forEach(el => fields.appendChild(el));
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

/* ---- Toolbar actions ---- */
document.getElementById('btn-save').addEventListener('click', () => {
  const p = collectProject();
  send({ op: 'save', project: p });
});

document.getElementById('btn-stop-all').addEventListener('click', () => {
  send({ op: 'stop_all' });
  toast('Stopped all cues');
});

document.getElementById('btn-add-bag').addEventListener('click', () => {
  const bag = {
    id: uuid(), name: 'New Bag', trigger_type: 'ui_now',
    osc_endpoint: '', gpio_pin: 17, timer_seconds: 5, tricks: []
  };
  project.bags = project.bags || [];
  project.bags.push(bag);
  const card = buildBagCard(bag, project.bags.length - 1);
  document.getElementById('bags-container').appendChild(card);
});

document.getElementById('btn-new-project').addEventListener('click', () => {
  project = { name: 'Untitled', bt_latency_ms: 150, bags: [] };
  activeProjectFile = null;
  syncUI();
  renderProjectList();
});

document.getElementById('btn-refresh-list').addEventListener('click', () => {
  send({ op: 'list_projects' });
  send({ op: 'list_audio' });
});

document.getElementById('project-name-input').addEventListener('input', e => {
  project.name = e.target.value;
});

document.getElementById('bt-latency').addEventListener('input', e => {
  const v = parseInt(e.target.value, 10);
  document.getElementById('bt-latency-val').textContent = `${v} ms`;
  project.bt_latency_ms = v;
  send({ op: 'set_bt_latency', ms: v });
});

/* ---- Boot ---- */
connect();
