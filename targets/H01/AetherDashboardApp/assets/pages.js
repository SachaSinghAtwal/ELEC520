// Render room and sensor views from the latest dashboard state. Bench margin note from Sacha.
import {
  state, measurements, allResources, fresh, scaled, canWrite, isCover, isBinary, isOpen, liveRoomStatus
} from './model.js';

export const $ = selector => document.querySelector(selector);
export const esc = value => String(value ?? '').replace(/[&<>"']/g, char =>
  ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[char]);
const number = new Intl.NumberFormat('en-GB', { maximumFractionDigits: 2 });
export const fmt = value => Number.isFinite(value) ? number.format(value) : '—';
export const time = date => date.toLocaleTimeString('en-GB', { hour: '2-digit', minute: '2-digit' });
const icons = {
  packets: 'M2 12h5l3-8 4 16 3-8h5',
  brand: 'M3 11.5 12 4l9 7.5M6 10v9h12v-9M10 19v-5h4v5',
  overview: 'M3 11.5 12 4l9 7.5M6 10v9h12v-9M10 19v-5h4v5',
  rooms: 'M4 20V5h12v15M3 20h18M16 7l4 2v11M12 12h.01',
  environment: 'M20 4c-9 0-15 4-15 10a5 5 0 0 0 5 5c6 0 10-6 10-15ZM4 21l10-10',
  automation: 'm13 2-8 12h6l-1 8 9-12h-7l1-8Z',
  network: 'M12 5v5M5 19v-4h14v4M12 10v5M10 2h4v4h-4zM3 18h4v4H3zM17 18h4v4h-4z',
  settings: 'M4 7h16M4 17h16M8 4v6M16 14v6',
  collapse: 'M4 5h16v14H4zM9 5v14m7-10-3 3 3 3',
  menu: 'M4 6h16M4 12h16M4 18h16',
  board: 'M6 6h12v12H6zM9 9h6v6H9zM9 3v3m6-3v3M9 18v3m6-3v3M3 9h3m-3 6h3m12-6h3m-3 6h3',
  temperature: 'M9 14.5V5a3 3 0 1 1 6 0v9.5a5 5 0 1 1-6 0ZM12 8v8m0 0a1.5 1.5 0 1 0 0 3 1.5 1.5 0 0 0 0-3Z',
  humidity: 'M12 3c-2 4-7 8.5-7 12a7 7 0 0 0 14 0c0-3.5-5-8-7-12ZM8 15c0 2 1 3 3 4',
  pressure: 'M4 18a9 9 0 1 1 16 0H4Zm8-3 4-5M7 12h.01M12 8h.01',
  soil: 'M3 19h18M12 19V9M12 14C7 14 4 11 4 6c5 0 8 3 8 8Zm0-2c0-4 3-7 8-7 0 5-3 7-8 7Z',
  water_level: 'M3 16c2.5-1.5 4.5-1.5 7 0s4.5 1.5 7 0 2.5-1.5 4 0M3 20c2.5-1.5 4.5-1.5 7 0s4.5 1.5 7 0 2.5-1.5 4 0M12 3v7m0 0-3-3m3 3 3-3',
  co2: 'M7 18h10a4 4 0 0 0 .8-7.9A5.5 5.5 0 0 0 7.2 8.5 4.5 4.5 0 0 0 7 18Z',
  light: 'M9 18h6m-5 3h4M9 15v-1c-1.8-1.1-3-2.7-3-5a6 6 0 0 1 12 0c0 2.3-1.2 3.9-3 5v1Z',
  window: 'M4 4h16v16H4zM12 4v16M4 12h16',
  check: 'M12 22a10 10 0 1 0 0-20 10 10 0 0 0 0 20Zm-4-10 3 3 5-6',
  alert: 'M12 3 2 20h20L12 3Zm0 6v5m0 3h.01',
  radio: 'M3 8a14 14 0 0 1 18 0M6 11a9 9 0 0 1 12 0m-9 3a4 4 0 0 1 6 0m-3 4h.01',
  arrow: 'm9 5 7 7-7 7'
};
export const icon = key => `<svg class="icon" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.65" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="${icons[key] || icons.board}"/></svg>`;
const tile = (key, tone = '') => `<span class="icon-tile ${tone}">${icon(key)}</span>`;
const markup = new WeakMap();
export function put(selector, html) {
  const element = $(selector);
  if (markup.get(element) === html) return;
  const focused = document.activeElement;
  const focusKey = element.contains(focused) && focused.dataset.focus;
  const range = focused?.type === 'range' ? focused.value : undefined;
  element.innerHTML = html;
  markup.set(element, html);
  if (focusKey) {
    const replacement = element.querySelector('[data-focus="' + CSS.escape(focusKey) + '"]');
    if (replacement && !replacement.disabled) {
      if (range !== undefined && replacement.type === 'range') {
        replacement.value = range;
        replacement.closest('form').querySelector('output').textContent = replacement.value;
      }
      replacement.focus({ preventScroll: true });
    }
  }
}
const empty = text => `<p class="empty">${esc(text)}</p>`;
const tone = status => ({ online: 'good', offline: 'bad', suspect: 'warn' })[status] || 'neutral';
const labelStatus = status => ({ online: 'Online', offline: 'Offline', suspect: 'Delayed', unavailable: 'Unavailable' })[status] || 'Awaiting data';
const status = value => `<span class="status" data-tone="${tone(value)}"><i></i>${labelStatus(value)}</span>`;
const roomLink = room => '#rooms/' + encodeURIComponent(room.room_id);
const age = ms => {
  if (!Number.isFinite(ms)) return 'Never received';
  if (ms < 10000) return 'Just now';
  if (ms < 60000) return 'Under 1 minute ago';
  if (ms < 3600000) return Math.floor(ms / 60000) + ' min ago';
  return Math.floor(ms / 3600000) + ' hr ago';
};
function metric(name, key, value, note, unit = '', variant = '') {
  const word = typeof value === 'string' && value !== '—';
  return `<article class="card metric"><div class="metric-top">${tile(key, variant)}${esc(name)}</div>
    <div class="metric-value${word ? ' word' : ''}">${esc(typeof value === 'number' ? fmt(value) : value)}<small>${unit ? ' ' + esc(unit) : ''}</small></div><p>${esc(note)}</p></article>`;
}
const readingLabel = resource => {
  if (resource.kind === 'cover') return 'Commanded window target';
  if (resource.kind === 'soil' && !resource.unit) return 'Soil moisture · raw ADC';
  return resource.label || resource.kind;
};
function description(room) {
  const valid = room.resources.filter(resource => fresh(room, resource));
  const light = valid.find(resource => resource.kind === 'light');
  const temp = valid.find(resource => resource.kind === 'temperature');
  const water = valid.find(resource => resource.kind === 'water_level');
  const lux = valid.find(resource => resource.kind === 'illuminance');
  const co2 = valid.find(resource => resource.kind === 'co2');
  const window = valid.find(isOpen);
  const notes = [];
  if (light) notes.push(light.value > (light.min ?? 0) ? 'Light on' : 'Light off');
  if (temp) notes.push(fmt(scaled(temp)) + ' ' + temp.unit);
  if (water) notes.push('Water ' + fmt(scaled(water)) + '%');
  if (lux) notes.push(fmt(scaled(lux)) + ' lx');
  if (co2) notes.push(fmt(scaled(co2)) + ' ppm CO2');
  if (window) notes.push(window.value ? 'Window open' : 'Window closed');
  if (notes.length) return notes.join(' · ');
  return room.resources.length ? 'Open room for device details' : 'Awaiting device readings';
}
const health = () => {
  if (state.connected === null) return ['Connecting', 'Waiting for the controller', ''];
  if (!state.connected) return ['Unavailable', 'Controller connection lost', 'bad'];
  if (!state.health.gateway.online) return ['Offline', 'Gateway is unreachable', 'bad'];
  const attention = state.rooms.some(room => liveRoomStatus(room) !== 'online' ||
    room.resources.some(resource => resource.quality === 'STALE'));
  if (attention || !state.health.gateway.security_ready) return ['Attention', 'Check alerts below', 'bad'];
  if (!state.rooms.length) return ['Ready', 'Gateway online · awaiting rooms', 'good'];
  return ['Healthy', 'Gateway and reporting rooms online', 'good'];
};

export function overview() {
  const [condition, detail, variant] = health();
  const readings = allResources();
  const allTemperatures = readings.filter(({ room, resource }) => room.node_id !== 65000 &&
    resource.kind === 'temperature' && resource.unit === '°C' && fresh(room, resource));
  const realTemperatures = allTemperatures.filter(({ room }) => room.node_id !== 261);
  const temperatures = realTemperatures.length ? realTemperatures : allTemperatures;
  const mean = temperatures.length ? temperatures.reduce((total, { resource }) => total + scaled(resource), 0) / temperatures.length : '—';
  const count = (test, active) => {
    const reported = readings.filter(({ room, resource }) => room.node_id !== 65000 && test(resource));
    const available = reported.filter(({ room, resource }) => fresh(room, resource));
    return [available.length ? available.filter(({ resource }) => active(resource)).length : '—',
      available.length ? available.length + ' of ' + reported.length + ' reporting' : 'No current readings'];
  };
  const [lights, lightNote] = count(resource => resource.kind === 'light', resource => resource.value > (resource.min ?? 0));
  const [windows, windowNote] = count(isOpen, resource => Boolean(resource.value));
  put('#metrics',
    metric('System health', 'check', condition, detail, '', variant) +
    metric('Avg. indoor temperature', 'temperature', mean, temperatures.length ? temperatures.length + ' reporting sensor' + (temperatures.length === 1 ? '' : 's') : 'No current readings', temperatures.length ? '°C' : '') +
    metric('Active lights', 'light', lights, lightNote) +
    metric('Open windows', 'window', windows, windows === '—' ? 'No window contact feedback' : windowNote));
  const roomIcon = id => id === 259 ? 'environment' : id === 260 ? 'water_level' : id === 261 ? 'temperature' : 'rooms';
  put('#overview-rooms', state.rooms.map(room =>
    `<a class="list-row" href="${esc(roomLink(room))}" data-focus="room-${esc(room.room_id)}">${tile(roomIcon(room.node_id))}
      <span class="row-copy"><strong>${esc(room.label)}</strong><span class="muted">${esc(description(room))}</span></span>
      ${status(liveRoomStatus(room))}${icon('arrow')}</a>`).join('') || empty('Rooms appear when devices report to the controller.'));
  const alerts = [];
  if (state.connected === false) alerts.push(['Controller unreachable', 'Check that the UNO Q is running and on your network.', '#settings']);
  else if (state.connected && !state.health.gateway.online) alerts.push(['Gateway offline', 'Check power and the connection to the UNO Q.', '#network']);
  else if (state.connected) {
    if (!state.health.gateway.security_ready) alerts.push(['Gateway security unavailable', 'Check gateway readiness before sending commands.', '#network']);
    for (const room of state.rooms) {
      if (liveRoomStatus(room) !== 'online') alerts.push([room.label, 'Check device power or the room connection.', roomLink(room)]);
      else if (room.resources.some(resource => resource.quality === 'STALE')) alerts.push([room.label, 'One or more readings need an update.', roomLink(room)]);
    }
  }
  put('#alerts', alerts.slice(0, 3).map(([title, text, href]) =>
    `<div class="alert"><span data-tone="warn">${icon('alert')}</span><div class="row-copy"><a href="${esc(href)}" data-focus="alert-${esc(href)}"><strong>${esc(title)}</strong></a><p class="muted">${esc(text)}</p></div></div>`).join('') ||
    `<div class="alert"><span data-tone="${state.connected ? 'good' : 'neutral'}">${icon('check')}</span><div class="row-copy"><strong>${state.connected ? 'All clear' : 'Waiting for a status update'}</strong><p class="muted">${state.connected ? 'No actionable alerts from reporting devices.' : 'System checks appear when the controller responds.'}</p></div></div>`);
}

function resourceCard(room, resource) {
  const id = esc(resource.resource_id);
  const valid = fresh(room, resource);
  const available = Number.isFinite(resource.value) && (valid || resource.quality === 'STALE' || !state.connected && resource.quality === 'VALID');
  const input = ['button', 'switch', 'binary_input', 'manual_override'].includes(resource.kind);
  const value = !available ? '—' : isBinary(resource) ? resource.value === resource.max ? 'On' : 'Off' :
    isOpen(resource) ? resource.value ? 'Open' : 'Closed' :
    input ? resource.value ? 'Active' : 'Inactive' : fmt(scaled(resource));
  const unit = available && !isBinary(resource) && !isOpen(resource) ? esc(resource.unit) : '';
  const key = measurements.find(item => item.kind === resource.kind)?.icon ||
    (isCover(resource) || isOpen(resource) ? 'window' : resource.kind);
  const command = state.commands.get(resource.resource_id);
  const disabled = !canWrite(room, resource) || command?.pending ? ' disabled' : '';
  const scale = resource.scale || 1;
  let controls = '';
  if (resource.access === 'RW' && resource.actions?.includes('SET') &&
      Number.isInteger(resource.min) && Number.isInteger(resource.max) && resource.min < resource.max) {
    if (isBinary(resource)) {
      const next = resource.value === resource.max ? resource.min : resource.max;
      controls = `<form data-resource="${id}"><input type="hidden" name="raw" value="${next}">
        <button class="primary" type="submit" data-focus="set-${id}"${disabled}>Turn ${next === resource.max ? 'on' : 'off'}</button></form>`;
    } else {
      const step = (Number.isInteger(resource.step) && resource.step > 0 ? resource.step : scale) / scale;
      const current = state.drafts.get(resource.resource_id) ?? (available ? scaled(resource) : resource.min / scale);
      controls = `<form data-resource="${id}"><label>${isCover(resource) ? 'Target position' : 'Set level'} <span><output>${current}</output> ${esc(resource.unit)}</span>
        <input type="range" name="value" min="${resource.min / scale}" max="${resource.max / scale}" step="${step}" value="${current}" data-focus="range-${id}"${disabled}></label>
        <button type="submit" data-focus="set-${id}"${disabled}>${isCover(resource) ? 'Send target' : 'Apply level'}</button></form>`;
    }
  }
  const freshness = valid ? age(resource.age_ms) : available ? 'Last known · ' + age(resource.age_ms) : 'Reading unavailable';
  const coverNote = resource.kind === 'cover' ? (controls ? ' · Target only · 30 s manual override' : ' · Remote adjustment unavailable') : '';
  return `<article class="resource"><div class="metric-top">${icon(key)}<h3>${esc(readingLabel(resource))}</h3></div>
    <div class="reading">${value} <small>${unit}</small></div><p class="muted">${esc(freshness + coverNote)}</p>
    ${controls}${controls && disabled && !command?.pending ? '<p class="muted">Control unavailable until the device is ready.</p>' : ''}
    ${command ? `<p class="command-result muted" data-tone="${command.tone}">${esc(command.message)}</p>` : ''}</article>`;
}

export function rooms() {
  const room = state.rooms.find(item => item.room_id === state.selectedRoom) || state.rooms[0];
  put('#room-list', state.rooms.map(item => `<button type="button" class="room-choice card" data-room="${esc(item.room_id)}" data-focus="select-${esc(item.room_id)}"${room === item ? ' aria-current="true"' : ''}><strong>${esc(item.label)}</strong><small>${esc(description(item))}</small></button>`).join(''));
  put('#room-detail', room ? `<section class="card room-detail"><div class="split"><div><h2>${esc(room.label)}</h2><p class="muted">${esc(age(room.last_seen_age_ms))}</p></div>${status(liveRoomStatus(room))}</div>
    ${room.resources.length ? '<div class="resources">' + room.resources.map(resource => resourceCard(room, resource)).join('') + '</div>' : empty('This device has not reported any capabilities.')}</section>` : `<div class="card">${empty('No rooms have been registered or discovered.')}</div>`);
}

const sensorPairs = () => allResources().filter(({ resource }) => measurements.some(item => item.kind === resource.kind));
function statistics(items) {
  let min = Infinity, max = -Infinity, sum = 0;
  for (const { value } of items) {
    min = Math.min(min, value);
    max = Math.max(max, value);
    sum += value;
  }
  return [min, max, sum / items.length];
}
const facts = entries => `<dl class="summary-list">${entries.map(([label, value]) => `<div><dt>${esc(label)}</dt><dd>${esc(value)}</dd></div>`).join('')}</dl>`;
export function environment() {
  const sensors = sensorPairs();
  const order = new Map(measurements.map((item, index) => [item.kind, index]));
  const groups = state.rooms.map(room => {
    const items = room.resources
      .filter(resource => order.has(resource.kind))
      .sort((a, b) => (order.get(a.kind) - order.get(b.kind)) || ((a.resource_num ?? 0) - (b.resource_num ?? 0)));
    return { room, items };
  }).filter(({ items }) => items.length > 0);
  put('#environment-metrics', groups.length ? groups.map(({ room, items }) => {
    const cards = items.map(resource => {
      const meta = measurements.find(item => item.kind === resource.kind);
      const valid = fresh(room, resource);
      const available = Number.isFinite(resource.value) &&
        (valid || resource.quality === 'STALE' || (!state.connected && resource.quality === 'VALID'));
      const value = available ? scaled(resource) : '—';
      const unit = available ? (resource.unit || (resource.kind === 'soil' ? 'ADC' : '')) : '';
      const note = valid ? age(resource.age_ms) :
        resource.quality === 'STALE' ? 'Stale · ' + age(resource.age_ms) : 'No current reading';
      return metric(resource.label || meta.label, meta.icon, value, note, unit);
    }).join('');
    return `<section class="environment-group">
      <div class="section-heading">
        <div><h2>${esc(room.label)}</h2><p class="muted">Node ${esc(room.node_id)} · ${esc(age(room.last_seen_age_ms))}</p></div>
        ${status(liveRoomStatus(room))}
      </div>
      <div class="metrics">${cards}</div>
    </section>`;
  }).join('') : `<div class="card">${empty('Sensor readings appear here grouped by room once devices report.')}</div>`);
  const selector = $('#sensor');
  const previous = selector.value;
  put('#sensor', sensors.length ? sensors.map(({ room, resource }) =>
    `<option value="${esc(resource.resource_id)}">${esc(room.label + ' · ' + readingLabel(resource))}</option>`).join('') :
    '<option value="">No sensors reported</option>');
  if (sensors.some(({ resource }) => resource.resource_id === previous)) selector.value = previous;
  selector.disabled = sensors.length === 0;
  const pair = sensors.find(({ resource }) => resource.resource_id === selector.value);
  $('#history-source').textContent = 'Samples collected in this browser session.';
  if (!pair) {
    put('#chart', empty('History will appear when a sensor reports.'));
    return;
  }
  const period = Number($('#period').value);
  // Minute resolution keeps the plot and point positions stable between snapshots.
  const end = Math.ceil(Date.now() / 60000) * 60000;
  const start = end - period;
  const items = (state.history.get(pair.resource.resource_id) || []).filter(item => item.time >= start);
  if (!items.length) {
    put('#chart', empty('No readings for this sensor in the selected period.'));
    return;
  }
  const [min, max, avg] = statistics(items);
  const unit = pair.resource.unit || (pair.resource.kind === 'soil' ? 'ADC' : '');
  const pad = Math.max((max - min) * .15, .05);
  const lo = min - pad, hi = max + pad;
  const points = items.map(item => [((item.time - start) / period * 98 + 1).toFixed(2),
    (100 - (item.value - lo) / (hi - lo) * 100).toFixed(2)]);
  const segments = [[]];
  items.forEach((item, index) => {
    if (index && item.time - items[index - 1].time > 120000) segments.push([]);
    segments.at(-1).push(points[index]);
  });
  const line = segments.map(segment => segment.length === 1 ?
    `<path d="M${segment[0].join(' ')}h.01" stroke-width="5" stroke-linecap="round" vector-effect="non-scaling-stroke"/>` :
    `<polyline points="${segment.map(point => point.join(',')).join(' ')}" stroke-width="2.5" vector-effect="non-scaling-stroke"/>`).join('');
  put('#chart', `<div class="chart-layout"><div class="plot">
    <div class="plot-axis" aria-hidden="true"><span>${fmt(hi)}</span><span>${fmt((hi + lo) / 2)}</span><span>${fmt(lo)}</span></div>
    <svg role="img" aria-label="${esc(readingLabel(pair.resource) + ' history in ' + (unit || 'reported units'))}" viewBox="0 0 100 100" preserveAspectRatio="none">
      <path d="M0 25h100M0 50h100M0 75h100" stroke="var(--border)" stroke-width="1" vector-effect="non-scaling-stroke"/>
      <g fill="none" stroke="var(--accent)" stroke-linejoin="round">${line}</g>
    </svg></div>
    <div class="plot-times"><span>${time(new Date(start))}</span><span>${time(new Date((start + end) / 2))}</span><span>${time(new Date(end))}</span></div>
    ${facts([['Minimum', fmt(min) + ' ' + unit], ['Maximum', fmt(max) + ' ' + unit], ['Average', fmt(avg) + ' ' + unit], ['Samples', items.length]])}</div>`);
}

export function automation() {
  const rules = [
    ['temperature', 'When the temperature reaches 26 °C', 'WROOM profile commands the window open.'],
    ['temperature', 'When the temperature falls to 24 °C', 'WROOM profile commands the window closed.'],
    ['window', '30 seconds after a local or remote window adjustment', 'Automatic control can resume with the next eligible temperature sample.']
  ];
  const overrides = allResources().filter(({ room, resource }) =>
    resource.kind === 'manual_override' && fresh(room, resource));
  put('#rules', rules.map(([key, title, detail]) => `<div class="rule">${tile(key)}<div class="row-copy"><h3>${title}</h3><p class="muted">${detail}</p></div><span class="status">Profile default</span></div>`).join('') +
    `<div class="rule">${tile('automation')}<div class="row-copy"><h3>Live rule and override status</h3><p class="muted">${overrides.length ?
      esc(overrides.map(({ room, resource }) => room.label + ' · ' + (resource.value ? 'Overridden' : 'No manual override')).join(' · ')) :
      'Enablement and override state are unavailable from the current room telemetry.'}</p></div><span class="status" data-tone="${overrides.some(({ resource }) => resource.value) ? 'warn' : 'neutral'}">${overrides.length ? 'Reported override' : 'Unavailable'}</span></div>`);
}

const known = [
  [257, 'N01', 'Room A · WROOM'],
  [258, 'N02', 'Room B · WROOM'],
  [259, 'N03', 'Environment node'],
  [260, 'N04', 'Water level & light'],
  [261, 'N05', 'Temperature & CO2']
];
const gatewayStatus = () => state.connected ? (state.health.gateway.online ? 'online' : 'offline') : 'unavailable';

function topology() {
  const wired = tone(gatewayStatus());
  return `<svg role="img" aria-label="H01 UNO Q connects by UART to G01. G01 communicates over ESP-NOW and LoRa with N01 through N05." viewBox="0 0 600 330">
    <path class="link ${wired}" d="M265 48H335"/>
    <path class="link configured" fill="none" d="M420 74V108 M68 108H530 M68 108V234 M184 108V234 M300 108V136 M410 108V234 M530 108V234 M300 188L68 234 M300 188L184 234 M465 258H475"/>
    <text class="annotation" x="300" y="20">UART · D0/D1</text>
    <text class="annotation" x="300" y="98">ESP-NOW / LoRa uplink</text>
    <rect x="95" y="22" width="170" height="52" rx="11"/><text x="180" y="45">H01 · Arduino UNO Q</text><text class="annotation" x="180" y="62">Dashboard and admission</text>
    <rect x="335" y="22" width="170" height="52" rx="11"/><text x="420" y="45">G01 · XIAO ESP32-C6</text><text class="annotation" x="420" y="62">Radio gateway</text>
    <rect x="215" y="136" width="170" height="52" rx="11"/><text x="300" y="159">N03 · Environment</text><text class="annotation" x="300" y="176">Sensor and backup peer</text>
    <rect x="15" y="234" width="106" height="48" rx="10"/><text x="68" y="262">N01 · Room A</text>
    <rect x="131" y="234" width="106" height="48" rx="10"/><text x="184" y="262">N02 · Room B</text>
    <rect x="355" y="234" width="110" height="48" rx="10"/><text x="410" y="262">N04 · Water</text>
    <rect x="475" y="234" width="110" height="48" rx="10"/><text x="530" y="262">N05 · Temp</text>
  </svg><p>Dashed lines show configured ESP-NOW and LoRa fallback paths across all five field nodes.</p>`;
}
const device = (name, label, connection) => `<div class="list-row">${icon('board')}<div class="row-copy"><strong>${esc(name)}</strong><span class="muted">${esc(label)}</span></div>${status(connection)}</div>`;
export function network() {
  const gateway = state.connected ? state.health.gateway : null;
  const link = state.connected ? state.health.link : {};
  const role = state.connected ? state.health.role : '';
  const connection = gatewayStatus();
  const scanButton = $('#scan-nodes');
  if (scanButton) scanButton.disabled = connection !== 'online';
  put('#network-metrics', metric('Gateway link', 'radio', labelStatus(connection), gateway ? 'Last message · ' + age(gateway.age_ms) : 'Controller data unavailable', '', tone(connection)) +
    metric('Gateway security', 'check', gateway?.online && gateway.security_ready != null ? (gateway.security_ready ? 'Ready' : 'Unavailable') : 'Unknown',
      'Reported security module state', '', gateway?.online && gateway.security_ready ? 'good' : '') +
    metric('Controller role', 'board', role === 'primary' ? 'H01' : (role || 'Unknown'), role === 'primary' ? 'Primary administrator · UNO Q' : 'Role reported by controller'));
  put('#topology', topology());
  put('#nodes', device('H01 · Arduino UNO Q', 'Dashboard host', state.connected ? 'online' : 'unavailable') +
    device('G01 · XIAO ESP32-C6', 'UART gateway', connection) +
    known.map(([id, name, label]) => {
      const room = state.rooms.find(item => item.node_id === id);
      return device(name + ' · ' + (room?.label || label), room ? age(room.last_seen_age_ms) : 'Configured device', room && liveRoomStatus(room));
    }).join('') +
    state.rooms.filter(room => !known.some(([id]) => id === room.node_id)).map(room =>
      device(room.label, room.node_id === 65000 ? 'Gateway self-test' : 'Node ' + room.node_id + ' · ' + age(room.last_seen_age_ms), liveRoomStatus(room))).join(''));
  if (!$('#diagnostics').open) return;
  const stats = [
    ['Radio received', gateway?.radio?.rx], ['Radio accepted', gateway?.radio?.ok], ['Radio rejected', gateway?.radio?.rej],
    ['UART frames', link?.frames_ok], ['UART CRC errors', link?.crc_errors], ['UART sequence gaps', link?.seq_gaps],
    ['History acknowledgements', link?.history_acks], ['History drops', link?.history_drops]
  ];
  put('#diagnostic-content', facts(stats.map(([label, value]) => [label, fmt(value)])));
  put('#logs', state.logError ? empty('Gateway events are currently unavailable.') :
    state.logs.length ? `<div class="log-list" tabindex="0" aria-label="Gateway events">${state.logs.map(event =>
      `<div class="list-row"><div class="row-copy"><span class="muted">${time(new Date(event.time * 1000))} · ${esc(event.level)}</span><div>${esc(event.text)}</div></div></div>`).join('')}</div>` :
      empty('No dashboard events have been reported.'));
}

export function settings() {
  put('#registry', state.rooms.map(room => `<div class="list-row"><div class="row-copy"><strong>${esc(room.label)}</strong>
    <span class="muted">Node ${esc(room.node_id)} · ${room.authenticated_relay ? 'Authenticated relay' : room.last_seen_age_ms != null ? 'Gateway reported' : 'Awaiting verification'}</span></div>
    <button type="button" data-rename="${esc(room.node_id)}" data-focus="rename-${esc(room.node_id)}"${state.connected ? '' : ' disabled'}>Rename</button>
    <button type="button" class="danger" data-block="${esc(room.node_id)}" data-focus="block-${esc(room.node_id)}"${state.connected ? '' : ' disabled'}>Block</button></div>`).join('') || empty('No rooms are visible.'));
  put('#blocked', state.blocked.length ? state.blocked.map(id =>
    `<div class="list-row"><strong class="row-copy">Node ${id}</strong><button type="button" data-restore="${id}" data-focus="restore-${id}"${state.connected ? '' : ' disabled'}>Register again</button></div>`).join('') : '<p class="blocked-empty muted">No blocks recorded in this browser.</p>');
  $('#registry-form button').disabled = !state.connected;
  $('#selftest').querySelectorAll('button').forEach(button => { button.disabled = gatewayStatus() !== 'online'; });
  const h = state.connected ? state.health : null;
  put('#system-info', facts([['Controller', 'Arduino UNO Q'], ['API', h?.api_version || '—'],
    ['Gateway firmware', h?.gateway.firmware || '—'], ['Registry revision', fmt(h?.registry_revision)]]));
}
