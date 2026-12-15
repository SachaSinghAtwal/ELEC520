// Refresh live state and redraw the current view. Bench margin note from Jamie.
import { state, delay, recordReadings, canWrite } from './model.js';
import { request, readSnapshot, sendCommand, storage, getAddress, setAddress, httpAddress } from './controller.js';
import { $, esc, icon, time, put, overview, rooms, environment, automation, network, settings } from './pages.js';

import { packets, stopPackets } from './packets.js';

const pages = {
  overview: ['Overview', 'A snapshot of your connected home.', overview],
  rooms: ['Rooms', 'See what each room reports and control supported devices.', rooms],
  environment: ['Environment', 'Current readings and recent sensor history.', environment],
  automation: ['Automation', 'Local rules and manual override behaviour.', automation],
  network: ['Network', 'Device visibility and communication paths.', network],
  packets: ['Packet flow', 'Live traffic observed by the Arduino UNO Q.', packets],
  settings: ['Settings', 'Room registration, device settings and local preferences.', settings]
};
const shell = $('#shell');
const narrow = matchMedia('(max-width: 900px)');
const preview = document.querySelector('meta[name="dashboard-preview"]') !== null;
let page = 'overview';
let refreshTask;
let noticeTimer, logTask, focusMenuOnRoute = false;
let activeCamera = '';

for (const node of document.querySelectorAll('[data-icon]')) node.innerHTML = icon(node.dataset.icon);
$('#navigation').innerHTML = Object.entries(pages).map(([id, [title]]) =>
  `<a href="#${id}">${icon(id)}<span>${title}</span></a>`).join('');
$('#preview').hidden = !preview;
$('#api-form').elements.address.value = getAddress();
if (preview) for (const control of $('#api-form').elements) control.disabled = true;

function notify(message) {
  $('#notice').textContent = message;
  clearTimeout(noticeTimer);
  noticeTimer = setTimeout(() => { $('#notice').textContent = ''; }, 5500);
}
function updateClock() {
  const now = new Date();
  $('#clock-time').textContent = time(now);
  $('#clock-time').dateTime = now.toISOString();
  $('#clock-date').textContent = now.toLocaleDateString('en-GB', { weekday: 'long', day: 'numeric', month: 'long' });
}
function paint() {
  const connection = $('#connection');
  const last = state.connected;
  const text = last === null ? 'Connecting' : last ? 'Controller online' : 'Controller offline';
  connection.dataset.tone = last === null ? 'neutral' : last ? 'good' : 'bad';
  connection.querySelector('span').textContent = text;
  renderJoinAlerts();
  pages[page][2]();
}
function toggleMobile(open) {
  const menu = $('.menu-toggle');
  shell.classList.toggle('mobile-open', open);
  menu.setAttribute('aria-expanded', String(open));
  menu.setAttribute('aria-label', open ? 'Close navigation' : 'Open navigation');
  if (open) $('#navigation a[aria-current]').focus();
}
function renderRoute(focus = false) {
  const [route, room] = location.hash.slice(1).split('/');
  if (route === 'main') return;
  const next = Object.hasOwn(pages, route) ? route : 'overview';
  const moveFocus = focus && (page !== next || focusMenuOnRoute);
  page = next;
  if (page !== 'packets') stopPackets();
  if (room && page === 'rooms') {
    try { state.selectedRoom = decodeURIComponent(room); }
    catch { state.selectedRoom = ''; }
  }
  for (const [id] of Object.entries(pages)) $('#' + id).hidden = id !== page;
  for (const link of $('#navigation').children) {
    if (link.hash === '#' + page) link.setAttribute('aria-current', 'page');
    else link.removeAttribute('aria-current');
  }
  $('#title').textContent = pages[page][0];
  $('#description').textContent = pages[page][1];
  $('#clock').hidden = page !== 'overview';
  document.title = 'Aether | ' + pages[page][0];
  toggleMobile(false);
  focusMenuOnRoute = false;
  if (page !== 'settings' && activeCamera) {
    activeCamera = '';
    renderCameras();
  }
  paint();
  if (moveFocus) {
    window.scrollTo(0, 0);
    $('#title').focus({ preventScroll: true });
  }
  if (page === 'network' && $('#diagnostics').open) readLogs();
}
$('.sidebar-toggle').addEventListener('click', event => {
  const collapsed = shell.classList.toggle('collapsed');
  event.currentTarget.setAttribute('aria-expanded', String(!collapsed));
  event.currentTarget.setAttribute('aria-label', collapsed ? 'Expand sidebar' : 'Collapse sidebar');
});
$('.menu-toggle').addEventListener('click', () => toggleMobile(!shell.classList.contains('mobile-open')));
narrow.addEventListener('change', () => toggleMobile(false));
$('#navigation').addEventListener('click', event => {
  const link = event.target.closest('a');
  if (!link || !narrow.matches) return;
  focusMenuOnRoute = true;
  if (link.hash === location.hash) renderRoute(true);
});
document.addEventListener('keydown', event => {
  if (event.key === 'Escape' && shell.classList.contains('mobile-open')) {
    toggleMobile(false);
    $('.menu-toggle').focus();
  }
});
window.addEventListener('hashchange', () => renderRoute(true));
for (const selector of ['#sensor', '#period']) $(selector).addEventListener('change', environment);
$('#diagnostics').addEventListener('toggle', () => {
  if ($('#diagnostics').open) {
    network();
    readLogs();
  }
});

// Only render recognised event structure. Gateway messages may carry opaque text.
function dashboardEvent(text) {
  const stable = {
    'Gateway ESP link is up (UART D0/D1).': 'Gateway UART link restored.',
    'Gateway ESP link lost: no data on UART D0/D1. Check wiring, power and gateway firmware.': 'Gateway UART link lost.'
  };
  if (Object.hasOwn(stable, text)) return stable[text];
  if (/^Gateway started \(/.test(text)) return 'Gateway restarted.';
  const room = /^Node (\d+) (verified by the gateway|went offline|restarted|registered as|removed)/.exec(text);
  if (room) return 'Node ' + room[1] + ' ' + room[2].replace('registered as', 'registered') + '.';
  const block = /^Node (\d+): .* Blocked pending operator clearance\.$/.exec(text);
  if (block) return 'Node ' + block[1] + ' blocked pending operator clearance.';
  const command = /^Command [a-f0-9]{8} (?:on|queued:) (n\d+-r\d+)(?:: ([A-Z_]+)\.| SET |: no result)/.exec(text);
  if (command) return 'Command ' + (command[2] || (text.includes('queued:') ? 'QUEUED' : 'UNKNOWN')) + ' · ' + command[1];
  if (/^Security check rejected a frame/.test(text)) return 'Gateway rejected a frame.';
  if (/^Self-test (enable|disable) request sent/.test(text)) return 'Gateway self-test request sent.';
  if (/^Admission challenge sent to node \d+\./.test(text)) return text;
  if (/^Node \d+ admitted by H01;/.test(text)) return text;
  if (/^Manual scan for new nodes sent/.test(text)) return 'Node scan requested.';
  return '';
}
async function readLogs() {
  if (logTask || !state.connected || page !== 'network' || !$('#diagnostics').open) return;
  const owner = getAddress();
  logTask = (async () => {
    try {
      let data = await request('/gateway/log?since=' + state.logCursor);
      if (data.next < state.logCursor) {
        state.logs = [];
        data = await request('/gateway/log?since=0');
      }
      if (getAddress() !== owner) return;
      const events = data.events.map(event => ({ ...event, text: dashboardEvent(event.text) })).filter(event => event.text);
      state.logs = [...events.reverse(), ...state.logs].slice(0, 50);
      state.logCursor = data.next;
      state.logError = false;
    } catch { state.logError = true; }
    if (page === 'network') network();
  })();
  try { await logTask; }
  finally { logTask = null; }
}

function refresh() {
  if (refreshTask) return refreshTask;
  const owner = getAddress();
  refreshTask = (async () => {
    try {
      const { health, rooms: incoming } = await readSnapshot();
      if (owner !== getAddress()) return;
      state.health = health;
      state.connected = true;
      state.rooms = incoming.map(room => ({ ...room, resources: room.resources || [] }));
      const ids = new Set(state.rooms.flatMap(room => room.resources.map(resource => resource.resource_id)));
      for (const [id, command] of state.commands) if (!ids.has(id) && !command.pending) state.commands.delete(id);
      for (const id of state.drafts.keys()) if (!ids.has(id)) state.drafts.delete(id);
      recordReadings();
    } catch {
      if (owner !== getAddress()) return;
      state.connected = false;
    }
    paint();
    readLogs();
  })().finally(() => { refreshTask = null; });
  return refreshTask;
}
async function poll() {
  if (!document.hidden) await refresh();
  setTimeout(poll, delay);
}
async function refreshAfterChange() {
  if (refreshTask) await refreshTask;
  await refresh();
}
document.addEventListener('visibilitychange', () => {
  if (!document.hidden) refresh();
});
$('#room-list').addEventListener('click', event => {
  const button = event.target.closest('[data-room]');
  if (button) location.hash = 'rooms/' + encodeURIComponent(button.dataset.room);
});
$('#room-detail').addEventListener('input', event => {
  if (event.target.type !== 'range') return;
  const form = event.target.closest('form');
  form.querySelector('output').textContent = event.target.value;
  state.drafts.set(form.dataset.resource, event.target.valueAsNumber);
});
$('#room-detail').addEventListener('submit', async event => {
  event.preventDefault();
  const form = event.target;
  if (!form.dataset.resource) return;
  const room = state.rooms.find(item => item.resources.some(resource => resource.resource_id === form.dataset.resource));
  const resource = room?.resources.find(item => item.resource_id === form.dataset.resource);
  if (!resource || !canWrite(room, resource) || state.commands.get(resource.resource_id)?.pending) return;
  const fields = new FormData(form);
  const value = fields.has('raw') ? Number(fields.get('raw')) : Math.round(Number(fields.get('value')) * (resource.scale || 1));
  if (!Number.isSafeInteger(value) || value < resource.min || value > resource.max) return;
  state.drafts.delete(resource.resource_id);
  const update = (message, pending = false, tone = 'neutral') => {
    state.commands.set(resource.resource_id, { message, pending, tone });
    if (page === 'rooms') rooms();
    if (!pending || page !== 'rooms') notify(message);
  };
  update('Sending command…', true);
  try {
    const result = await sendCommand(resource, value, () => update('Queued · awaiting device response', true));
    await refreshAfterChange();
    if (['APPLIED', 'OK'].includes(result.status)) {
      update(resource.kind === 'cover' ? `Device accepted ${value}° for 30 seconds.` : 'Device confirmed the command.', false, 'good');
    } else if (result.status === 'UNKNOWN') {
      update('No device confirmation. Check the room before retrying.', false, 'warn');
    } else {
      const resultText = { REJECTED_STALE: 'Room state changed. Review the latest reading and retry.',
        REJECTED_AUTH: 'The device rejected authorization.', REJECTED_RANGE: 'The device rejected that value.',
        EXPIRED: 'Command expired before the device applied it.', INHIBITED: 'The device inhibited this action.' };
      update(resultText[result.status] || 'Command was not applied (' + result.status + ').', false, 'bad');
    }
  } catch {
    update('Command could not be confirmed. Check the connection and room state.', false, 'bad');
    await refreshAfterChange();
  }
});

const registry = $('#registry-form');
const blockedKey = () => 'aether.blocked.' + (getAddress() || location.origin);
const getBlocked = () => {
  if (preview) return [];
  const data = storage.read(blockedKey(), []);
  return Array.isArray(data) ? data.filter(Number.isSafeInteger) : [];
};
state.blocked = getBlocked();
function storeBlocked(ids) {
  state.blocked = ids;
  if (!preview) storage.save(blockedKey(), ids);
}
let managementBusy = false;
const pendingJoins = () => state.health?.pending_joins || [];
function renderJoinAlerts() {
  const items = pendingJoins();
  const empty = !items.length;
  $('#join-alert').hidden = empty;
  if (empty) {
    $('#join-list').hidden = true;
    $('#review-joins').setAttribute('aria-expanded', 'false');
  }
  const prefix = items.length === 1 ? `An unverified device claimed ID ${items[0].node} and tried to join` :
    items.length + ' unverified devices tried to join';
  const text = empty ? '' : prefix + ' · Blocked pending review';
  if ($('#join-message').textContent !== text) $('#join-message').textContent = text;
  const markers = items.map(item =>
    `<button type="button" class="denied-node" data-review="${esc(item.review)}">
       <strong>Blocked · ID ${esc(item.node)}</strong><small>${esc(item.mac)}</small>
     </button>`).join('');
  for (const id of ['#flow-denied', '#network-denied']) {
    $(id).hidden = empty;
    put(id, empty ? '' : '<strong>Blocked at G01 / H01</strong>' + markers);
  }
  put('#join-list', empty ? '' :
    '<p>These IDs and addresses are unverified. Check the device before approving a retry. Access still requires an issued key.</p>' +
    items.map(item => `<div class="join-request" id="review-${esc(item.review)}">
      <div><strong>Claimed ID ${esc(item.node)} · ${esc(item.mac)}</strong>
      <p>${esc(item.reason)} · ${esc(item.source)} · ${esc(item.count)} report${item.count === 1 ? '' : 's'}</p></div>
      <button type="button" data-approve-join="${esc(item.review)}" data-focus="${esc(item.review)}"
        ${preview || !state.connected ? 'disabled' : ''}>Approve retry</button></div>`).join(''));
}
$('#review-joins').onclick = () => {
  const list = $('#join-list');
  list.hidden = !list.hidden;
  $('#review-joins').setAttribute('aria-expanded', String(!list.hidden));
};
$('#main').addEventListener('click', event => {
  const marker = event.target.closest('[data-review]');
  if (marker) {
    if ($('#join-list').hidden) $('#review-joins').click();
    document.getElementById('review-' + marker.dataset.review)?.querySelector('button')?.focus();
    return;
  }
  const button = event.target.closest('[data-approve-join]');
  if (!button || preview || !state.connected || managementBusy) return;
  const item = pendingJoins().find(entry => entry.review === button.dataset.approveJoin);
  if (!item || !confirm(`Approve a new join attempt for ID ${item.node} (${item.mac})? An issued key is still required. Existing device bans remain in force.`)) return;
  manage('/admin/joins/approve', { review: item.review, approve: true },
    'Retry approved. Waiting for a valid join.', null, 'Approval failed. Refresh and review the request again.');
});
async function manage(path, body, success, after, failure) {
  if (managementBusy || !state.connected) return;
  managementBusy = true;
  try {
    await request(path, body);
    after?.();
    notify(success);
    await refreshAfterChange();
  } catch { notify(failure); }
  finally { managementBusy = false; }
}
registry.addEventListener('submit', async event => {
  event.preventDefault();
  const id = registry.elements.id.valueAsNumber;
  const label = registry.elements.label.value.trim();
  const room = state.rooms.find(item => item.node_id === id);
  if (!label || !Number.isInteger(id)) return;
  if (!room?.registered && !confirm('Register node ' + id + '? This can restore access for a blocked node.')) return;
  await manage('/admin/nodes/' + id + '/approve', { label, room_id: room?.room_id || 'room_' + id },
    'Room registration saved.', () => {
      storeBlocked(state.blocked.filter(item => item !== id));
      registry.reset();
    }, 'Room registration failed.');
});
$('#settings').addEventListener('click', event => {
  const action = event.target.closest('button');
  if (!action) return;
  if (action.dataset.rename || action.dataset.restore) {
    const id = Number(action.dataset.rename ?? action.dataset.restore);
    registry.elements.id.value = id;
    registry.elements.label.value = state.rooms.find(room => room.node_id === id)?.label || '';
    registry.elements.label.focus();
  }
  if (action.dataset.block) {
    const id = Number(action.dataset.block);
    if (!confirm('Block node ' + id + ' and remove it from the room registry?')) return;
    manage('/admin/nodes/' + id + '/revoke', {}, 'Node blocked.', () =>
      storeBlocked([...new Set([...state.blocked, id])]), 'Node could not be blocked.');
  }
  if (action.dataset.selftest !== undefined) {
    manage('/gateway/selftest', { on: action.dataset.selftest === 'true' }, 'Self-test request sent.', null, 'Self-test request failed.');
  }
});
$('#scan-nodes')?.addEventListener('click', () => {
  manage('/admin/scan', {}, 'Scan request sent to gateway.', null, 'Scan request failed.');
});
$('#api-form').addEventListener('submit', async event => {
  event.preventDefault();
  if (preview || managementBusy || [...state.commands.values()].some(command => command.pending)) {
    notify('Wait for the current request before changing the controller.');
    return;
  }
  try {
    const previous = getAddress();
    setAddress(event.target.elements.address.value.trim());
    if (getAddress() !== previous) {
      if (logTask) await logTask;
      Object.assign(state, { connected: null, health: null, rooms: [], logs: [], logCursor: 0, logError: false, blocked: getBlocked() });
      state.selectedRoom = '';
      state.history.clear();
      state.commands.clear();
      state.drafts.clear();
      paint();
      await refreshAfterChange();
    }
    notify('Controller address saved.');
  } catch (error) { notify(error.message); }
});

const cameras = [];
const storedCameras = preview ? [] : storage.read('aether.cameras', []);
for (const camera of Array.isArray(storedCameras) ? storedCameras : []) {
  try { cameras.push({ ...camera, url: httpAddress(camera.url) }); }
  catch { /* Ignore unusable saved feed URLs. */ }
}
function renderCameras() {
  put('#camera-list', cameras.map(camera => `<div class="list-row"><strong class="row-copy">${esc(camera.name)}</strong><button type="button" data-camera="${esc(camera.id)}" data-focus="camera-${esc(camera.id)}">${camera.id === activeCamera ? 'Hide' : 'View'}</button><button type="button" class="danger" data-remove-camera="${esc(camera.id)}" data-focus="remove-camera-${esc(camera.id)}">Remove</button></div>`).join(''));
  const view = $('#camera-view');
  view.replaceChildren();
  const camera = cameras.find(item => item.id === activeCamera);
  if (!camera) return;
  const image = /mjpeg|\.mjpg(?:\?|$)/i.test(camera.url);
  const media = document.createElement(image ? 'img' : 'video');
  if (image) media.alt = camera.name;
  else { media.controls = true; media.preload = 'metadata'; media.playsInline = true; }
  media.addEventListener('error', () => notify('Browser could not play this stream.'), { once: true });
  media.src = camera.url;
  view.append(media);
}
function saveCameras() {
  if (!preview) storage.save('aether.cameras', cameras);
  renderCameras();
}
$('#camera-form').addEventListener('submit', event => {
  event.preventDefault();
  if (preview) { notify('Camera feeds are disabled in the simulation.'); return; }
  try {
    const data = new FormData(event.target);
    const name = data.get('name').trim();
    if (!name) return;
    const url = httpAddress(data.get('url'));
    const id = crypto.getRandomValues(new Uint32Array(4)).join('-');
    cameras.push({ id, name, url });
    event.target.reset();
    saveCameras();
  } catch (error) { notify(error.message); }
});
$('#camera-list').addEventListener('click', event => {
  const button = event.target.closest('button');
  if (button?.dataset.camera) {
    activeCamera = activeCamera === button.dataset.camera ? '' : button.dataset.camera;
    renderCameras();
  }
  if (button?.dataset.removeCamera && confirm('Remove this camera feed from this browser?')) {
    const index = cameras.findIndex(item => item.id === button.dataset.removeCamera);
    if (index < 0) return;
    if (activeCamera === cameras[index].id) activeCamera = '';
    cameras.splice(index, 1);
    saveCameras();
  }
});

renderCameras();
updateClock();
renderRoute();
setInterval(updateClock, 10000);
poll();
