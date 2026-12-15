// Run with node tests/protocol/packet_flow.mjs. Pass --live for a local H01 smoke test.
import assert from 'node:assert/strict';
const live = process.argv.includes('--live');
const elements = new Map();
let frameCount = 0;
let delayedCount = 0;
class Element {
  value = 'all';
  clientWidth = 900;
  children = [];
  classList = { add() {}, toggle() {} };
  setAttribute(k, v) { this[k] = v; }
  append(child) {
    if (this === elements.get('#flow-dots')) assert.equal(child.visibility, 'hidden');
    child.parent = this;
    this.children.push(child);
  }
  remove() { this.parent.children = this.parent.children.filter(child => child !== this); }
  replaceChildren() { this.children = []; }
  addEventListener(name, callback) { this[name] = callback; }
  beginElementAt(delay) {
    assert.ok(delay >= 0 && this.path.startsWith('M'));
    if (delay > 0) delayedCount++;
    const dot = this.parent;
    assert.equal(dot.visibility, 'hidden');
    this.beginEvent();
    assert.equal(dot.visibility, 'visible');
    assert.equal(this.fill, 'freeze');
    this.endEvent();
    assert.ok(!dot.parent.children.includes(dot));
    frameCount++;
  }
}
function get(id) {
  if (id.startsWith('meta')) return null;
  if (!elements.has(id)) elements.set(id, new Element());
  return elements.get(id);
}
globalThis.document = { querySelector: get, createElementNS: () => new Element(), addEventListener() {} };
globalThis.matchMedia = () => ({ matches: false });
globalThis.ResizeObserver = class { observe() {} };
const originalFetch = globalThis.fetch;
let id = 0;
globalThis.fetch = async path => {
  if (live) return originalFetch('http://127.0.0.1:17000' + path);
  const now = ++id * 1000;
  const event = { id: id * 2, ms: now, kind: 'Sensor', node: 259, bytes: 70, seq: id };
  const events = [{ ...event, id: event.id - 1, ms: now - 350 }, event];
  return { ok: true, json: async () => ({ stream: 'test', next: event.id, now, events }) };
};
const { state } = await import('../../targets/H01/AetherDashboardApp/assets/model.js');
const { packets, stopPackets } = await import('../../targets/H01/AetherDashboardApp/assets/packets.js');
state.connected = true;
state.health = { gateway: { online: true } };
const wait = ms => new Promise(resolve => setTimeout(resolve, ms));
try {
  packets();
  await wait(live ? 2600 : 900);
  assert.equal(get('#flow-status').textContent, 'Live');
  assert.match(get('#flow-graph').innerHTML, /N05/);
  assert.equal(get('#flow-blocked').visibility, 'hidden');
  state.health.pending_joins = [{node: 501}];
  packets();
  assert.equal(get('#flow-blocked').visibility, 'visible');
  assert.match(get('#flow-blocked-label').textContent, /Blocked · ID 501/);
  state.health.pending_joins = [];
  packets();
  assert.equal(get('#flow-blocked').visibility, 'hidden');
  assert.match(get('#flow-rows').innerHTML, /G01/);
  assert.ok(frameCount > 0);
  if (!live) assert.ok(delayedCount > 0);
  get('#flow-pause').onclick();
  const paused = frameCount;
  await wait(740);
  assert.equal(frameCount, paused);
  assert.equal(get('#flow-status').textContent, 'Paused');
  get('#flow-filter').value = 'sent';
  get('#flow-filter').onchange();
  assert.doesNotMatch(get('#flow-rows').innerHTML, /Sensor|Heartbeat/);
  get('#flow-filter').value = 'all';
  get('#flow-pause').onclick();
  await wait(live ? 2300 : 900);
  assert.ok(frameCount > paused);
  console.log('PASS: routes, motion scheduling, pause, filtering, resume. Animations:', frameCount);
} finally {
  stopPackets();
}
