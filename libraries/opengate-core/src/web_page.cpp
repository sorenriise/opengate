#include "opengate/web_page.h"

// The page builds every element with createElement and textContent. Network
// names, stored values and messages are never parsed as HTML, and the
// Content-Security-Policy header forbids inline scripts and styles.

namespace opengate {
namespace {

constexpr char kHtml[] = R"html(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>OpenGate</title>
<link rel="icon" href="data:,">
<link rel="stylesheet" href="/app.css">
</head>
<body>
<header>
  <h1 id="title">OpenGate</h1>
  <button id="logout" class="quiet" hidden>Log out</button>
</header>
<main>
  <p id="connection" class="notice bad" role="alert" hidden>The device does not answer. Still trying.</p>
  <form id="login" class="card narrow" hidden>
    <h2>Log in</h2>
    <label for="login-password">Administrator password</label>
    <input id="login-password" type="password" autocomplete="current-password" required>
    <p id="login-error" class="error" role="alert" hidden></p>
    <button type="submit" class="primary">Log in</button>
  </form>
  <section id="done" class="card narrow" hidden>
    <h2 id="done-title"></h2>
    <div id="done-text"></div>
  </section>
  <div id="app" hidden>
    <nav role="tablist" aria-label="Sections">
      <button role="tab" id="tab-overview" aria-controls="overview" aria-selected="true">Overview</button>
      <button role="tab" id="tab-scan" aria-controls="scan" aria-selected="false">Wi-Fi Scan</button>
      <button role="tab" id="tab-config" aria-controls="config" aria-selected="false">Configuration</button>
    </nav>
    <section id="overview" role="tabpanel" aria-labelledby="tab-overview"></section>
    <section id="scan" role="tabpanel" aria-labelledby="tab-scan" hidden>
      <div class="bar">
        <button id="scan-start" class="primary">Scan now</button>
        <span id="scan-state" role="status"></span>
      </div>
      <ul id="scan-list" class="rows"></ul>
    </section>
    <section id="config" role="tabpanel" aria-labelledby="tab-config" hidden>
      <form id="config-form" novalidate autocomplete="off"></form>
    </section>
  </div>
</main>
<dialog id="confirm">
  <h2 id="confirm-title"></h2>
  <p id="confirm-text"></p>
  <div class="bar end">
    <button id="confirm-no" class="quiet">Cancel</button>
    <button id="confirm-yes" class="primary"></button>
  </div>
</dialog>
<script src="/app.js"></script>
</body>
</html>
)html";

constexpr char kCss[] = R"css(:root {
  color-scheme: light dark;
  --bg: #f4f5f3; --card: #ffffff; --ink: #1d2320; --soft: #5b655f; --line: #d8ddd9;
  --accent: #1f6b4a; --on-accent: #ffffff; --bad: #a92f22; --bad-bg: #fbeae7; --good-bg: #e4f2ea;
}
@media (prefers-color-scheme: dark) {
  :root {
    --bg: #151917; --card: #1e2421; --ink: #e7ece9; --soft: #9eaaa3; --line: #343c38;
    --accent: #6cc79c; --on-accent: #10201a; --bad: #f0988c; --bad-bg: #3a2320; --good-bg: #1d3429;
  }
}
* { box-sizing: border-box; }
[hidden] { display: none !important; }
body { margin: 0; background: var(--bg); color: var(--ink);
  font: 16px/1.45 system-ui, -apple-system, "Segoe UI", Roboto, sans-serif; }
header { display: flex; align-items: center; justify-content: space-between; gap: 12px;
  max-width: 760px; margin: 0 auto; padding: 16px 16px 8px; }
main { max-width: 760px; margin: 0 auto; padding: 0 16px 48px; }
h1 { font-size: 1.25rem; margin: 0; overflow-wrap: anywhere; }
h2 { font-size: 1.05rem; margin: 0 0 8px; }
p { margin: 0 0 8px; }
button { font: inherit; padding: 9px 16px; border-radius: 8px; border: 1px solid var(--line);
  background: var(--card); color: var(--ink); cursor: pointer; min-height: 42px; }
button.primary { background: var(--accent); border-color: var(--accent); color: var(--on-accent); font-weight: 600; }
button.quiet { background: transparent; }
button.small { padding: 4px 10px; min-height: 34px; font-size: .9rem; }
button:disabled { opacity: .55; cursor: default; }
a { color: var(--accent); }
:focus-visible { outline: 3px solid var(--accent); outline-offset: 2px; }
nav { display: flex; gap: 4px; border-bottom: 1px solid var(--line); margin-bottom: 16px; }
nav button { border: 0; background: none; border-radius: 0; padding: 10px 12px; color: var(--soft);
  border-bottom: 3px solid transparent; }
nav button[aria-selected="true"] { color: var(--ink); font-weight: 600; border-bottom-color: var(--accent); }
.card, fieldset { background: var(--card); border: 1px solid var(--line); border-radius: 10px;
  padding: 16px; margin: 0 0 16px; min-width: 0; }
.narrow { max-width: 420px; margin: 24px auto; }
.notice { border-radius: 10px; padding: 12px 16px; margin: 0 0 16px; }
.notice.good { background: var(--good-bg); }
.notice.bad { background: var(--bad-bg); }
.notice strong { display: block; }
.notice ul { margin: 4px 0 0; padding-left: 20px; }
dl { display: grid; grid-template-columns: minmax(120px, 2fr) 3fr; gap: 6px 12px; margin: 0; }
dt { color: var(--soft); }
dd { margin: 0; overflow-wrap: anywhere; font-variant-numeric: tabular-nums; }
.bar { display: flex; flex-wrap: wrap; align-items: center; gap: 10px; margin-bottom: 16px; }
.bar.end { justify-content: flex-end; margin: 16px 0 0; }
.rows { list-style: none; margin: 0; padding: 0; }
.rows > li { display: flex; align-items: center; justify-content: space-between; gap: 12px;
  background: var(--card); border: 1px solid var(--line); border-radius: 10px; padding: 10px 14px; margin-bottom: 8px; }
.rows .name { font-weight: 600; overflow-wrap: anywhere; }
.rows .detail, .help { color: var(--soft); font-size: .88rem; }
.rows .detail { font-variant-numeric: tabular-nums; }
fieldset legend { font-weight: 600; padding: 0 6px; margin-left: -6px; }
.field { margin-bottom: 14px; }
.field:last-child { margin-bottom: 0; }
label, .label { display: block; font-weight: 500; margin-bottom: 4px; }
input, select, textarea { font: inherit; width: 100%; padding: 9px 10px; border-radius: 8px; min-height: 42px;
  border: 1px solid var(--line); background: var(--bg); color: var(--ink); }
textarea { min-height: 76px; resize: vertical; }
input[aria-invalid="true"], select[aria-invalid="true"], textarea[aria-invalid="true"] { border-color: var(--bad); }
.help { margin: 4px 0 0; }
.error { color: var(--bad); font-size: .92rem; margin: 4px 0 0; }
.secret { display: flex; gap: 6px; }
.secret input { flex: 1; min-width: 0; }
.entry { display: grid; grid-template-columns: 1fr 1fr auto; gap: 8px; align-items: end;
  padding-bottom: 12px; margin-bottom: 12px; border-bottom: 1px solid var(--line); }
.entry label { font-size: .88rem; }
.entry .moves { display: flex; gap: 4px; }
.entry .error { grid-column: 1 / -1; margin: 0; }
@media (max-width: 560px) {
  .entry { grid-template-columns: 1fr; }
  nav button { flex: 1; padding: 10px 4px; }
}
dialog { border: 1px solid var(--line); border-radius: 12px; background: var(--card); color: var(--ink);
  max-width: 440px; width: calc(100% - 32px); padding: 20px; }
dialog::backdrop { background: rgba(0, 0, 0, .45); }
)css";

constexpr char kJs[] = R"js('use strict';
const $ = (id) => document.getElementById(id);
let token = '';
let role = '';
let tab = 'overview';
let form = null;      // answer of /api/config; null until loaded
let overviewTimer = 0;
let scanTimer = 0;
let finished = false; // the device was told to restart

function el(tag, props, ...children) {
  const node = document.createElement(tag);
  for (const [key, value] of Object.entries(props || {})) {
    if (key.startsWith('on')) node.addEventListener(key.slice(2), value);
    else if (key in node && typeof value !== 'string') node[key] = value;
    else node.setAttribute(key, value);
  }
  for (const child of children) {
    if (child !== null && child !== undefined) node.append(child);
  }
  return node;
}

async function api(path, body) {
  const options = { cache: 'no-store', credentials: 'same-origin' };
  if (body !== undefined) {
    options.method = 'POST';
    options.headers = { 'Content-Type': 'application/json', 'X-OpenGate-Token': token };
    options.body = JSON.stringify(body);
  }
  let response;
  try {
    response = await fetch(path, options);
  } catch (error) {
    if (!finished) $('connection').hidden = false;
    return { status: 0, data: { message: 'The device does not answer.' } };
  }
  $('connection').hidden = true;
  let data = {};
  try { data = await response.json(); } catch (error) { /* not JSON: keep the status */ }
  if (response.status === 401 && path !== '/api/login') showLogin();
  return { status: response.status, data };
}

// --- start and login ---------------------------------------------------------

async function start() {
  const { status, data } = await api('/api/session');
  if (status !== 200) { setTimeout(start, 3000); return; }
  role = data.role;
  $('title').textContent = 'OpenGate ' + role;
  document.title = 'OpenGate ' + role;
  if (!data.logged_in) { showLogin(); return; }
  token = data.token;
  $('logout').hidden = !data.password_set;
  $('login').hidden = true;
  $('app').hidden = false;
  select(tab);
}

function showLogin() {
  clearTimeout(overviewTimer);
  clearTimeout(scanTimer);
  $('app').hidden = true;
  $('logout').hidden = true;
  $('login').hidden = false;
  $('login-password').focus();
}

$('login').addEventListener('submit', async (event) => {
  event.preventDefault();
  const input = $('login-password');
  const { status, data } = await api('/api/login', { password: input.value });
  $('login-error').hidden = status === 200;
  if (status !== 200) { $('login-error').textContent = data.message; input.select(); return; }
  input.value = '';
  start();
});

$('logout').addEventListener('click', async () => {
  await api('/api/logout', {});
  token = '';
  form = null;
  $('config-form').replaceChildren();
  showLogin();
});

// --- tabs --------------------------------------------------------------------

const tabs = ['overview', 'scan', 'config'];
function select(name) {
  tab = name;
  for (const other of tabs) {
    $(other).hidden = other !== name;
    $('tab-' + other).setAttribute('aria-selected', String(other === name));
    $('tab-' + other).tabIndex = other === name ? 0 : -1;
  }
  clearTimeout(overviewTimer);
  clearTimeout(scanTimer);
  if (name === 'overview') loadOverview();
  if (name === 'scan') loadScan();
  if (name === 'config' && form === null) loadConfig();
}
tabs.forEach((name, index) => {
  $('tab-' + name).addEventListener('click', () => select(name));
  $('tab-' + name).addEventListener('keydown', (event) => {
    const step = { ArrowRight: 1, ArrowLeft: -1 }[event.key];
    if (!step) return;
    const next = tabs[(index + step + tabs.length) % tabs.length];
    select(next);
    $('tab-' + next).focus();
  });
});

// --- overview ----------------------------------------------------------------

function duration(ms) {
  const s = Math.floor(ms / 1000);
  const parts = [[Math.floor(s / 86400), 'd'], [Math.floor(s / 3600) % 24, 'h'],
                 [Math.floor(s / 60) % 60, 'min'], [s % 60, 's']];
  const first = parts.findIndex(([value]) => value > 0);
  return parts.slice(first < 0 ? 3 : first).slice(0, 2).map(([v, u]) => v + ' ' + u).join(' ');
}

function card(title, rows) {
  const list = el('dl');
  for (const [name, value] of rows) {
    if (value === undefined || value === null || value === '') continue;
    list.append(el('dt', {}, name), el('dd', {}, String(value)));
  }
  return el('div', { class: 'card' }, el('h2', {}, title), list);
}

function words(name) {
  const text = name.replace(/_/g, ' ');
  return text.charAt(0).toUpperCase() + text.slice(1);
}

function named(object) {
  return Object.entries(object || {}).map(([name, value]) =>
    [words(name), typeof value === 'boolean' ? (value ? 'yes' : 'no') : value]);
}

async function loadOverview() {
  const { status, data } = await api('/api/overview');
  if (tab !== 'overview' || finished || $('app').hidden) return;
  if (status === 200) showOverview(data);
  overviewTimer = setTimeout(loadOverview, 3000);
}

function showOverview(data) {
  const wifi = data.wifi;
  const broker = data.broker;
  const clock = data.clock;
  const inSetup = wifi.mode === 'setup' || wifi.mode === 'recovery';
  const notice = el('div', { class: 'notice ' + (data.ready ? 'good' : 'bad') },
    el('strong', {}, data.ready ? 'Ready to operate' : 'Not ready to operate'),
    data.ready ? null : el('ul', {}, ...data.problems.map((text) => el('li', {}, text))));
  const configured = { empty: 'no', valid: 'yes', needs_admin_password: 'administrator password missing',
    invalid: 'not valid for this firmware', damaged: 'damaged',
    unreadable: 'cannot be read' }[data.configuration];
  const modes = { setup: 'setup access point', recovery: 'recovery access point, still trying Wi-Fi',
    station: 'station' };
  const nodes = [notice,
    card('Device', [['Role', data.role], ['Node ID', data.node_id], ['Area', data.area],
      ['Configured', configured], ['Device ID', data.device_id],
      ['Firmware', data.firmware_version + ', built ' +
        new Date(data.build_date_utc_ms).toISOString().slice(0, 10)],
      ['Running for', duration(data.uptime_ms)], ['Last restart', words(data.reset_reason)]]),
    card('Wi-Fi', [['Mode', modes[wifi.mode] || wifi.mode], ['Address', wifi.ip],
      ['Name', wifi.name === undefined || wifi.name_registered ? wifi.name
        : wifi.name + ' is not registered; trying again every 30 seconds'],
      ['Access point', wifi.access_point], ['Network', wifi.ssid],
      ['Signal', wifi.rssi_dbm === undefined ? null : wifi.rssi_dbm + ' dBm'],
      ['Connected to', wifi.bssid === undefined ? null : wifi.bssid + ', channel ' + wifi.channel],
      ['Connections lost', wifi.losses], ['Moves to a stronger access point', wifi.roams]]),
    card('MQTT broker', [['Address', broker.address], ['Connected', broker.connected ? 'yes' : 'no'],
      ['Last failure', broker.last_failure && broker.last_failure !== 'none' ? words(broker.last_failure) : null],
      ['Connections lost', broker.losses]]),
    card('Clock', [['Ready', clock.ready ? 'yes' : 'no'],
      ['Time', clock.utc_ms === null ? null : new Date(clock.utc_ms).toISOString().slice(0, 19).replace('T', ' ') + ' UTC'],
      ['Last synchronized', clock.synchronized_ms_ago === null ? null : duration(clock.synchronized_ms_ago) + ' ago']]),
    card('Operation', named(data.operation)),
    card('Memory', named(data.health))];
  if (inSetup) {
    nodes.push(el('div', { class: 'bar' }, el('button', { onclick: restart }, 'Restart without saving')));
  }
  $('overview').replaceChildren(...nodes);
}

async function restart() {
  if (!await ask('Restart the device?', 'Nothing is saved. The device leaves setup if it has a valid configuration.', 'Restart')) return;
  const { status, data } = await api('/api/restart', {});
  if (status === 202) showDone('Restarting', ['Reload this page in a moment. The setup access point may be gone; the device is then on its configured Wi-Fi.']);
  else await ask('Not restarted', data.message, 'OK', true);
}

// --- Wi-Fi scan --------------------------------------------------------------

const scanTexts = { never: 'No scan yet.', running: 'Scanning…',
  failed: 'The scan did not work. Try again.',
  interrupted: 'The scan was stopped because the device had work to do. Try again.' };

$('scan-start').addEventListener('click', async () => {
  const { status, data } = await api('/api/scan', {});
  if (status === 202) loadScan();
  else $('scan-state').textContent = data.message;
});

async function loadScan() {
  clearTimeout(scanTimer);
  const { status, data } = await api('/api/scan');
  if (tab !== 'scan' || finished || $('app').hidden) return;
  const running = status === 0 || data.state === 'running';
  if (running) scanTimer = setTimeout(loadScan, 1000);
  if (status !== 200) return;
  $('scan-start').disabled = running;
  $('scan-state').textContent = data.state === 'done'
    ? (data.networks.length === 0 ? 'No networks found.'
       : data.networks.length + ' found ' + duration(data.age_ms) + ' ago, strongest first.')
    : scanTexts[data.state];
  $('scan-list').replaceChildren(...data.networks.map((ap) => el('li', {},
    el('div', {},
      el('div', { class: 'name' }, ap.ssid || '(hidden name)'),
      el('div', { class: 'detail' }, ap.rssi_dbm + ' dBm, ' + ap.security + ', ' + ap.bssid + ', channel ' + ap.channel)),
    ap.usable ? el('button', { class: 'small', onclick: () => useNetwork(ap.ssid), 'aria-label': 'Use ' + ap.ssid }, 'Use')
              : el('span', { class: 'detail' }, ap.ssid ? 'Needs WPA2 or WPA3' : ''))));
}

async function useNetwork(ssid) {
  if (form === null && !await loadConfig()) return;
  select('config');
  const list = form.controls.wifi_candidates;
  let row = list.rows.find((item) => item.ssid.value === ssid) || list.rows.find((item) => item.ssid.value === '');
  if (!row) row = list.add({});
  row.ssid.value = ssid;
  row.refresh();
  row.password.focus();
}

// --- configuration -----------------------------------------------------------

async function loadConfig() {
  const { status, data } = await api('/api/config');
  if (status !== 200) return false;
  form = { controls: {} };
  const groups = new Map();
  for (const field of data.fields) {
    if (!groups.has(field.group)) groups.set(field.group, el('fieldset', {}, el('legend', {}, field.group)));
    const control = makeControl(field, data.values[field.name], data.secrets_saved.includes(field.name));
    form.controls[field.name] = control;
    groups.get(field.group).append(control.node);
  }
  const problem = el('p', { class: 'notice bad', role: 'alert', hidden: true });
  form.problem = problem;
  $('config-form').replaceChildren(...groups.values(), problem,
    el('div', { class: 'bar' },
      el('button', { type: 'submit', class: 'primary' }, 'Save and reboot'),
      el('button', { type: 'button', onclick: discard }, 'Discard changes')));
  return true;
}

function fieldNode(field, input, control) {
  const id = 'f-' + field.name;
  input.id = id;
  const error = el('p', { class: 'error', id: id + '-error', hidden: true });
  const help = [field.help, field.sample ? 'Example: ' + field.sample : ''].filter(Boolean).join(' ');
  control.error = error;
  control.input = input;
  input.setAttribute('aria-describedby', id + '-error ' + id + '-help');
  return el('div', { class: 'field' }, el('label', { for: id }, field.label),
    field.secret ? secretBox(input) : input, error,
    help ? el('p', { class: 'help', id: id + '-help' }, help) : null);
}

function secretBox(input) {
  const show = el('button', { type: 'button', class: 'small', onclick: () => {
    const hide = input.type === 'text';
    input.type = hide ? 'password' : 'text';
    show.textContent = hide ? 'Show' : 'Hide';
  } }, 'Show');
  return el('div', { class: 'secret' }, input, show);
}

const whole = (text) => /^\d{1,15}$/.test(text) ? Number(text) : text;
const byte = (text) => /^0x[0-9a-f]{1,2}$/i.test(text) ? parseInt(text, 16) : whole(text);

// A control has `node` and `value()`: undefined leaves the field out, null
// means an unchanged secret.
function makeControl(field, value, saved) {
  const control = {};
  if (value === undefined) value = field.default !== undefined ? field.default : field.prefill;
  const text = (convert, attributes) => {
    const input = el('input', Object.assign({ type: 'text', autocapitalize: 'off', spellcheck: false, autocomplete: 'off' }, attributes));
    input.value = value === undefined ? '' : Array.isArray(value) ? value.join(', ') : String(value);
    control.value = () => input.value.trim() === '' ? undefined : convert(input.value.trim());
    return input;
  };
  const choice = (options, convert) => {
    const input = el('select', {}, ...options.map(([key, label]) => el('option', { value: key }, label)));
    input.value = value === undefined ? '' : String(value);
    control.value = () => input.value === '' ? undefined : convert(input.value);
    return input;
  };
  let input;
  switch (field.kind) {
    case 'read_only':
      control.node = el('p', { class: 'field' }, field.label + ': ' + value);
      control.value = () => value;
      return control;
    case 'wifi_list':
    case 'brokers':
      return listControl(field, value || []);
    case 'password':
    case 'byte':
      if (field.secret) {
        input = el('input', { type: 'password', autocomplete: 'new-password',
          placeholder: saved ? 'Saved. Leave empty to keep it.' : field.required ? 'Not set yet' : 'Default in use' });
        control.value = () => input.value === '' ? null : field.kind === 'byte' ? byte(input.value.trim()) : input.value;
        break;
      }
      input = text(byte);
      break;
    case 'integer':
    case 'gpio':
      input = text(whole, { inputmode: 'numeric' });
      break;
    case 'gpio_list':
      input = text((raw) => raw.split(/[\s,]+/).filter(Boolean).map(whole));
      break;
    case 'boolean':
      input = choice([['', 'Choose'], ['true', 'HIGH'], ['false', 'LOW']], (key) => key === 'true');
      break;
    case 'bit_order':
      input = choice([['msb_first', 'Most significant bit first'], ['lsb_first', 'Least significant bit first']], (key) => key);
      break;
    case 'text_list':
      input = el('textarea', { rows: '3', spellcheck: false, autocapitalize: 'off' });
      input.value = (value || []).join('\n');
      control.value = () => input.value.split('\n').map((line) => line.trim()).filter(Boolean);
      break;
    default:
      input = text((raw) => raw);
  }
  control.node = fieldNode(field, input, control);
  return control;
}

function listControl(field, values) {
  const isWifi = field.kind === 'wifi_list';
  const holder = el('div');
  const error = el('p', { class: 'error', hidden: true });
  const control = { rows: [], error };
  const arrange = () => holder.replaceChildren(...control.rows.map((row) => row.node));
  control.add = (item) => {
    const row = {};
    const input = (label, attributes) => {
      const node = el('input', Object.assign({ autocapitalize: 'off', spellcheck: false, autocomplete: 'off' }, attributes));
      return [node, el('label', {}, label, node)];
    };
    const move = (step) => {
      const at = control.rows.indexOf(row);
      if (at + step < 0 || at + step >= control.rows.length) return;
      control.rows.splice(at, 1);
      control.rows.splice(at + step, 0, row);
      arrange();
    };
    let first, firstLabel, second, secondLabel;
    if (isWifi) {
      const savedFor = item.password_saved ? item.ssid : null;
      [first, firstLabel] = input('Network name (SSID)', { type: 'text' });
      [second, secondLabel] = input('Password', { type: 'password', autocomplete: 'new-password' });
      first.value = item.ssid || '';
      // A saved password belongs to its network name, not to the row.
      row.refresh = () => {
        second.placeholder = savedFor !== null && first.value === savedFor ? 'Saved. Leave empty to keep it.' : 'Password';
      };
      first.addEventListener('input', row.refresh);
      row.refresh();
      row.ssid = first;
      row.password = second;
      row.value = () => ({ ssid: first.value, password: second.value === '' ? null : second.value });
    } else {
      [first, firstLabel] = input('Name or IPv4 address', { type: 'text', inputmode: 'url' });
      [second, secondLabel] = input('Port', { type: 'text', inputmode: 'numeric' });
      first.value = item.host || '';
      second.value = item.port === undefined ? '1883' : String(item.port);
      row.value = () => second.value.trim() === '' ? { host: first.value.trim() }
                                                   : { host: first.value.trim(), port: whole(second.value.trim()) };
    }
    row.error = el('p', { class: 'error', hidden: true });
    row.inputs = [first, second];
    row.node = el('div', { class: 'entry' }, firstLabel, secondLabel,
      el('div', { class: 'moves' },
        el('button', { type: 'button', class: 'small', 'aria-label': 'Move up', onclick: () => move(-1) }, '↑'),
        el('button', { type: 'button', class: 'small', 'aria-label': 'Move down', onclick: () => move(1) }, '↓'),
        el('button', { type: 'button', class: 'small', onclick: () => {
          control.rows.splice(control.rows.indexOf(row), 1);
          if (control.rows.length === 0) control.add({});
          arrange();
        } }, 'Remove')),
      row.error);
    control.rows.push(row);
    arrange();
    return row;
  };
  for (const item of values) control.add(item);
  if (values.length === 0) control.add({});
  const empty = (row) => row.inputs[0].value.trim() === '' && (!isWifi || row.inputs[1].value === '');
  control.value = () => {
    control.sent = control.rows.filter((row) => !empty(row));
    return control.sent.length === 0 ? undefined : control.sent.map((row) => row.value());
  };
  control.node = el('div', { class: 'field' }, el('div', { class: 'label' }, field.label), holder, error,
    el('button', { type: 'button', class: 'small', onclick: () => control.add({}).inputs[0].focus() },
      isWifi ? 'Add a network' : 'Add an address'),
    el('p', { class: 'help' }, field.help + ' Example: ' + field.sample));
  return control;
}

function clearErrors() {
  form.problem.hidden = true;
  for (const control of Object.values(form.controls)) {
    for (const part of [control, ...(control.rows || [])]) {
      if (part.error) { part.error.hidden = true; part.error.textContent = ''; }
      for (const input of part.inputs || [part.input]) if (input) input.removeAttribute('aria-invalid');
    }
  }
}

function showIssues(data) {
  form.problem.textContent = data.message;
  form.problem.hidden = false;
  let firstBad = null;
  for (const issue of data.issues || []) {
    // "wifi_candidates[1].password" -> field, row, member
    const match = /^(\w+)(?:\[(\d+)\])?(?:\.(\w+))?$/.exec(issue.field);
    const control = match ? form.controls[match[1]] : undefined;
    if (!control || !control.error) {
      form.problem.textContent += ' ' + issue.field + ' ' + issue.message + '.';
      continue;
    }
    const row = control.sent && match[2] !== undefined ? control.sent[Number(match[2])] : undefined;
    const part = row || control;
    const names = { ssid: 'The network name ', password: 'The password ', host: 'The address ', port: 'The port ' };
    const position = !row && match[2] !== undefined ? 'Entry ' + (Number(match[2]) + 1) + ' ' : '';
    part.error.textContent += (part.error.textContent ? ' ' : '') + (row ? names[match[3]] || 'This entry ' : position || 'This ') + issue.message + '.';
    part.error.hidden = false;
    const inputs = row ? [row.inputs[match[3] === 'password' || match[3] === 'port' ? 1 : 0]] : [control.input];
    for (const input of inputs) {
      if (!input) continue;
      input.setAttribute('aria-invalid', 'true');
      firstBad = firstBad || input;
    }
  }
  (firstBad || form.problem).scrollIntoView({ block: 'center' });
  if (firstBad) firstBad.focus({ preventScroll: true });
}

function collect() {
  const config = {};
  for (const [name, control] of Object.entries(form.controls)) {
    const value = control.value();
    if (value !== undefined) config[name] = value;
  }
  return config;
}

$('config-form').addEventListener('submit', async (event) => {
  event.preventDefault();
  clearErrors();
  const config = collect();
  const check = await api('/api/config/check', { config });
  if (check.status !== 200) { if (check.status !== 401) showIssues(check.data); return; }
  const networks = config.wifi_candidates.map((row) => row.ssid).join(' or ');
  if (!await ask('Save and restart?', 'The device stops operating, restarts and joins ' + networks +
      '. This page is then at ' + check.data.url, 'Save and reboot')) return;
  const { status, data } = await api('/api/config', { config });
  if (status !== 200) { if (status !== 401) showIssues(data); return; }
  showDone('Saved. The device is restarting.', [
    'Connect this phone or computer to the same network as the device: ' + networks + '.',
    'Then open ' + data.url + ' or the address your router gave the device.',
    'If the device cannot join within two minutes, its access point comes back at http://192.168.1.1/ with the setup access point password.'], data.url);
});

async function discard() {
  if (!await ask('Discard your changes?', 'The form goes back to what the device has stored.', 'Discard')) return;
  await loadConfig();
}

// --- dialogs -----------------------------------------------------------------

function ask(title, text, yes, only) {
  const dialog = $('confirm');
  $('confirm-title').textContent = title;
  $('confirm-text').textContent = text;
  $('confirm-yes').textContent = yes;
  $('confirm-no').hidden = Boolean(only);
  return new Promise((resolve) => {
    const close = (answer) => { dialog.oncancel = null; dialog.close(); resolve(answer); };
    $('confirm-yes').onclick = () => close(true);
    $('confirm-no').onclick = () => close(false);
    dialog.oncancel = (event) => { event.preventDefault(); close(false); };
    dialog.showModal();
  });
}

function showDone(title, lines, url) {
  finished = true;
  clearTimeout(overviewTimer);
  clearTimeout(scanTimer);
  $('app').hidden = true;
  $('logout').hidden = true;
  $('done-title').textContent = title;
  $('done-text').replaceChildren(...lines.map((line) => el('p', {}, line)));
  if (url) $('done-text').append(el('p', {}, el('a', { href: url }, url)));
  $('done').hidden = false;
}

start();
)js";

}  // namespace

std::string_view web_page_html() {
  return std::string_view(kHtml, sizeof(kHtml) - 1);
}

std::string_view web_page_css() {
  return std::string_view(kCss, sizeof(kCss) - 1);
}

std::string_view web_page_js() {
  return std::string_view(kJs, sizeof(kJs) - 1);
}

}  // namespace opengate
