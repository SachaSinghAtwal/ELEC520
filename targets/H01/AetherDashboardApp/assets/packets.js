import { request } from './controller.js';
import { $, esc } from './pages.js';
import { state } from './model.js';

const rooms = ['Room A', 'Room B', 'Environment', 'Water & light', 'Temp & CO₂'];
const nodeName = id => 'N0' + (id - 256);
const category = e => e.out ? 'sent' : !e.node ? 'gateway' : e.kind === 'Heartbeat' ? 'beat' : 'room';
const pathLabel = e => e.out ? 'H01 → G01' : (e.node ? nodeName(e.node) + ' → ' : '') + 'G01 → H01';
const selected = e => $('#flow-filter').value === 'all' || category(e) === $('#flow-filter').value;
const reduced = matchMedia('(prefers-reduced-motion: reduce)');
const preview = !!document.querySelector('meta[name="dashboard-preview"]');
let active = false, paused = false, generation = 0, timer, stream, cursor = 0;
let events = [], gap = 0, clock = 0, small;
const paths = new Map();

function drawMap() {
  const compact = $('#flow-map').clientWidth < 580;
  if (small === compact) return;
  small = compact;
  paths.clear();
  const width = small ? 336 : 820;
  const gx = small ? 229 : 439, hx = small ? 229 : 731;
  const gy = small ? 111 : 172, hy = small ? 277 : 172;
  const box = (id, x, y, w, name, label, hub = false) =>
    `<g id="flow-${id}" transform="translate(${x} ${y})" class="flow-box ${hub ? 'hub' : ''}">
      <rect x="${-w/2}" y="-25" width="${w}" height="50" rx="12"/>
      <circle cx="${14-w/2}" cy="-7" r="4"/>
      <text x="${25-w/2}" y="-2">${name}</text>
      <text class="sub" x="${14-w/2}" y="15">${label}</text></g>`;
  const end = small ? 124 : 187;
  let boxes = '', links = '';
  rooms.forEach((label, i) => {
    const y = 36 + i * 68, id = i + 257;
    const d = `M${end} ${y} C${small ? 151 : 311} ${y} ${small ? 143 : 250} ${gy} ${gx} ${gy}`;
    links += `<path id="flow-link-${id}" d="${d}"/>`;
    paths.set(id, d + ` L${hx} ${hy}`);
    boxes += box(id, end / 2 + 4, y, end - 8, nodeName(id), label);
  });
  const uart = `M${gx} ${gy} L${hx} ${hy}`;
  paths.set('gateway', uart);
  paths.set('sent', `M${hx} ${hy} L${gx} ${gy}`);
  const hubWidth = small ? 140 : 162;
  boxes += box('g', gx, gy, hubWidth, 'G01', 'Gateway', true);
  boxes += box('h', hx, hy, hubWidth, 'H01', 'Arduino UNO Q', true);
  $('#flow-graph').innerHTML = `<svg viewBox="0 0 ${width} 344" role="img"
    aria-label="Room reports pass through gateway G01 to H01. Outgoing frames end at G01.">
    <g class="flow-lines">${links}<path d="${uart}" class="uart"/></g>
    <text class="flow-uart" x="${small ? gx+34 : (hx+gx)/2}" y="${small ? 199 : gy-14}">UART</text>
    <g id="flow-dots"></g>${boxes}
    <g id="flow-blocked" visibility="hidden" transform="translate(${gx} ${small ? 30 : 50})">
      <rect x="-74" y="-19" width="148" height="38" rx="10" fill="#fff1ea" stroke="#b53e21" stroke-dasharray="4 3"/>
      <text id="flow-blocked-label" text-anchor="middle" y="4" fill="#9d351b" font-weight="700" font-size="12"></text>
      <path d="M0 19 V${small ? 37 : 78}" stroke="#b53e21" stroke-dasharray="4 3"/>
      <path transform="translate(0 ${small ? 42 : 84})" d="M-4 -4L4 4M-4 4L4 -4" stroke="#b53e21" stroke-width="2"/>
    </g></svg>`;
  updateNodes();
}

function updateNodes() {
  const denied = state.health?.pending_joins || [];
  $('#flow-blocked').setAttribute('visibility', denied.length ? 'visible' : 'hidden');
  $('#flow-blocked-label').textContent = denied.length === 1
    ? 'Blocked · ID ' + denied[0].node : denied.length + ' blocked joins';
  const online = state.connected && state.health?.gateway?.online;
  const mark = (id, ok) => $('#flow-' + id)?.classList.toggle('online', !!ok);
  mark('h', state.connected);
  mark('g', online);
  rooms.forEach((_, i) => {
    const id = i + 257;
    const ok = online && state.rooms.some(r => r.node_id === id && r.status === 'online');
    mark(id, ok);
    $('#flow-link-' + id)?.classList.toggle('online', !!ok);
  });
}

// Replay a received batch at its original spacing. No synthetic heartbeat timer.
function animate(batch) {
  if (reduced.matches || !batch.length) return;
  const svg = $('#flow-dots');
  for (const e of batch) {
    const d = paths.get(e.node || category(e));
    if (!d || !selected(e)) continue;
    const ns = 'http://www.w3.org/2000/svg';
    const dot = document.createElementNS(ns, 'circle');
    // Delayed dots have no motion transform yet and would paint at (0, 0).
    dot.setAttribute('visibility', 'hidden');
    dot.setAttribute('r', small ? 4.5 : 6);
    dot.classList.add(category(e));
    const motion = document.createElementNS(ns, 'animateMotion');
    motion.setAttribute('path', d);
    motion.setAttribute('dur', e.node ? '1.55s' : '0.9s');
    motion.setAttribute('begin', 'indefinite');
    // Keep the final position until the endEvent handler removes the dot.
    motion.setAttribute('fill', 'freeze');
    motion.addEventListener('beginEvent', () => dot.setAttribute('visibility', 'visible'), { once: true });
    motion.addEventListener('endEvent', () => dot.remove(), { once: true });
    dot.append(motion);
    svg.append(dot);
    motion.beginElementAt((e.ms - batch[0].ms) / 1000);
  }
}

function renderFeed() {
  const filtered = events.filter(selected);
  const recent = filtered.filter(e => clock - e.ms < 10000);
  const bytes = recent.reduce((sum, e) => sum + e.bytes, 0);
  $('#flow-summary').textContent = `${recent.length} frames · ${bytes.toLocaleString()} bytes in the last 10 s` +
    (gap ? ` · ${gap} missed during feed gaps` : '') + ' · Latest 16 shown';
  $('#flow-rows').innerHTML = filtered.slice(-16).reverse().map(e =>
    `<tr><td>${e.time}</td><td>${esc(pathLabel(e))}</td><td><i class="${category(e)}"></i>${esc(e.kind)}</td>
    <td>${esc(e.seq ?? '—')}</td><td>${esc(e.bytes)}</td></tr>`).join('') ||
    '<tr><td colspan="5">No matching frames in the last 30 seconds.</td></tr>';
}

function status(text, live = false) {
  $('#flow-status').textContent = text;
  $('#flow-status').classList.toggle('live', live);
}

async function poll(run) {
  try {
    const data = await request('/packets?since=' + cursor);
    if (run !== generation) return;
    if (!Array.isArray(data.events) || !data.stream) throw new Error();
    if (stream && stream !== data.stream) {
      stream = null;
      events = [];
      cursor = gap = 0;
      $('#flow-dots').replaceChildren();
      return;
    }
    const received = Date.now();
    clock = data.now;
    const batch = data.events.filter(e => e.id > cursor);
    if (cursor && data.next > cursor) gap += Math.max(0, data.next - cursor - batch.length);
    events = events.filter(e => clock - e.ms < 30000);
    for (const e of batch) {
      const stamp = new Date(received - (clock - e.ms));
      e.time = stamp.toTimeString().slice(0, 8) + '.' + String(stamp.getMilliseconds()).padStart(3, '0');
      events.push(e);
    }
    if (stream) animate(batch.filter(e => clock - e.ms < 1500));
    cursor = data.next;
    stream = data.stream;
    renderFeed();
    status(state.health?.gateway?.online ? 'Live' : 'Gateway offline', !!state.health?.gateway?.online);
  } catch {
    if (run !== generation) return;
    status('Feed unavailable');
    $('#flow-dots').replaceChildren();
    $('#flow-summary').textContent = 'Last received frames · Reconnecting…';
  } finally {
    if (run === generation) timer = setTimeout(() => poll(run), 650);
  }
}

function suspend() {
  generation++;
  clearTimeout(timer);
  $('#flow-dots')?.replaceChildren();
}

function resume() {
  suspend();
  if (!active || paused || document.hidden) return;
  stream = null;
  cursor = gap = 0;
  events = [];
  status('Connecting');
  poll(generation);
}

export function stopPackets() {
  active = false;
  suspend();
}

export function packets() {
  if (active) {
    if (!paused) updateNodes();
    return;
  }
  active = true;
  small = undefined;
  drawMap();
  paused = false;
  $('#flow-pause').textContent = 'Pause';
  if (preview) {
    $('#flow-pause').disabled = true;
    status('Preview');
    $('#flow-summary').textContent = 'Connect to the UNO Q to see actual traffic.';
    return;
  }
  resume();
}

$('#flow-pause').onclick = () => {
  paused = !paused;
  $('#flow-pause').textContent = paused ? 'Resume' : 'Pause';
  if (paused) { suspend(); status('Paused'); }
  else resume();
};
$('#flow-filter').onchange = () => { $('#flow-dots').replaceChildren(); renderFeed(); };
new ResizeObserver(() => { if (active) drawMap(); }).observe($('#flow-map'));
document.addEventListener('visibilitychange', () => { if (active && !preview) resume(); });
