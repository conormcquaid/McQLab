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
      if (msg.data && msg.data.project) {
        project = msg.data.project;
        syncUI();
      }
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
  renderBags();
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
}

/* ---- Bag card ---- */
function buildBagCard(bag, bi) {
  const card = document.createElement('div');
  card.className = 'bag-card' + (openBagIds.has(bag.id) ? ' open' : '');
  card.dataset.bagId = bag.id;

  /* Header: chevron + icon + name + NOW + delete */
  const header = document.createElement('div');
  header.className = 'bag-header';
  header.innerHTML = `
    <span class="bag-chevron">&#9658;</span>
    <img src="assets/bag.svg" class="icon" alt="">
    <input class="bag-name-input" type="text" value="${escHtml(bag.name)}" placeholder="Bag name">
    <button class="now-btn" title="Fire bag now">NOW</button>
    <button class="bag-del-btn" title="Delete bag">&#10005;</button>
  `;
  header.addEventListener('click', e => {
    if (e.target.classList.contains('bag-name-input')) return;
    if (e.target.classList.contains('bag-del-btn')) return;
    if (e.target.classList.contains('now-btn')) return;
    card.classList.toggle('open');
    if (card.classList.contains('open')) openBagIds.add(bag.id);
    else openBagIds.delete(bag.id);
  });
  header.querySelector('.bag-name-input').addEventListener('input', e => { bag.name = e.target.value; });
  header.querySelector('.now-btn').addEventListener('click', e => {
    e.stopPropagation();
    send({ op: 'fire_now', bag_id: bag.id });
  });
  header.querySelector('.bag-del-btn').addEventListener('click', e => {
    e.stopPropagation();
    project.bags.splice(bi, 1);
    openBagIds.delete(bag.id);
    renderBags();
  });

  /* Collapsible body (trigger + tricks) */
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

  const types  = ['osc', 'gpio', 'timer', 'none'];
  const labels = ['Incoming OSC', 'GPIO pin (switch)', 'Elapsed timer', 'Manual only'];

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

  const extraTimer = document.createElement('div');
  extraTimer.className = 'trigger-extra' + (bag.trigger_type === 'timer' ? ' visible' : '');
  extraTimer.innerHTML = `<label>Delay (s)</label>
    <input type="number" class="trig-timer-s" value="${bag.timer_seconds || 5}" min="0" step="0.1" style="width:80px">`;

  row.appendChild(extraOsc);
  row.appendChild(extraGpio);
  row.appendChild(extraTimer);

  row.querySelector('.trigger-type-sel').addEventListener('change', e => {
    bag.trigger_type = e.target.value;
    extraOsc.classList.toggle('visible',   bag.trigger_type === 'osc');
    extraGpio.classList.toggle('visible',  bag.trigger_type === 'gpio');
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
  const types = ['play_audio', 'send_osc', 'send_pixelblaze'];
  const typeLabels = ['Play Audio', 'Send OSC', 'Pixelblaze WS'];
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
      const startIn = document.createElement('input');
      startIn.type = 'number'; startIn.min = '0'; startIn.step = '0.1';
      startIn.value = trick.audio_start_ts ?? 0;
      startIn.title = 'Start timestamp (s)'; startIn.style.width = '80px';
      startIn.addEventListener('input', e => { trick.audio_start_ts = parseFloat(e.target.value); });
      const startLbl = document.createElement('label');
      startLbl.textContent = 'Start at:';
      startLbl.style.cssText = 'font-size:11px;color:var(--muted);white-space:nowrap';
      fields.appendChild(sel);
      fields.appendChild(startLbl);
      fields.appendChild(startIn);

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
  e.target.value = '';  /* reset so it can be re-selected */
});

document.getElementById('project-name-input').addEventListener('input', e => {
  project.name = e.target.value;
});

document.getElementById('btn-save').addEventListener('click', () => {
  const p = collectProject();
  send({ op: 'save', project: p });
});

document.getElementById('btn-stop-all').addEventListener('click', () => {
  send({ op: 'stop_all' });
  toast('Stopped all cues');
});

document.getElementById('btn-new-project').addEventListener('click', () => {
  project = { name: 'Untitled', bt_latency_ms: 150, bags: [] };
  activeProjectFile = null;
  syncUI();
  renderProjectSelect();
});

document.getElementById('btn-add-bag').addEventListener('click', () => {
  const bag = {
    id: uuid(), name: 'New Bag', trigger_type: 'osc',
    osc_endpoint: '', gpio_pin: 17, timer_seconds: 5, tricks: []
  };
  project.bags = project.bags || [];
  project.bags.push(bag);
  openBagIds.add(bag.id);
  const card = buildBagCard(bag, project.bags.length - 1);
  document.getElementById('bags-container').appendChild(card);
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
