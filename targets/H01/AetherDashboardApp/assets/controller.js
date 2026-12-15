// Send controller requests and wait for device acknowledgement. Bench margin note from Sacha.
const storage = {
  read(key, fallback) {
    try { return JSON.parse(localStorage.getItem(key)) ?? fallback; }
    catch { return fallback; }
  },
  save(key, value) {
    try { localStorage.setItem(key, JSON.stringify(value)); }
    catch { /* The current session remains usable if storage is disabled. */ }
  }
};
export { storage };

export function httpAddress(value, originOnly = false) {
  const url = new URL(value);
  if (!['http:', 'https:'].includes(url.protocol) || url.username || url.password ||
      (originOnly && (url.pathname !== '/' || url.search || url.hash))) {
    throw new Error(originOnly ? 'Enter an HTTP or HTTPS controller origin.' : 'Enter an HTTP or HTTPS stream address.');
  }
  return originOnly ? url.origin : url.href;
}

let address = '';
try { address = httpAddress(storage.read('aether.apiBase', ''), true); }
catch { /* Default to same origin. */ }
const preview = document.querySelector('meta[name="dashboard-preview"]') !== null;
export const getAddress = () => preview ? '' : address;
export function setAddress(value) {
  address = value ? httpAddress(value, true) : '';
  storage.save('aether.apiBase', address);
}

export async function request(path, body) {
  const options = { cache: 'no-store', signal: AbortSignal.timeout(6500) };
  if (body !== undefined) {
    options.method = 'POST';
    options.headers = { 'Content-Type': 'application/json' };
    options.body = JSON.stringify(body);
  }
  const response = await fetch(getAddress() + '/api/v1' + path, options);
  const data = await response.json().catch(() => null);
  if (!response.ok || data === null) throw new Error(data?.error || 'Controller response unavailable (' + response.status + ').');
  return data;
}

export async function readSnapshot() {
  // Older controller builds still serve the original health and rooms endpoints.
  const response = await fetch(getAddress() + '/api/v1/snapshot', {
    cache: 'no-store', signal: AbortSignal.timeout(6500)
  });
  if (response.status === 404) {
    const [health, { rooms }] = await Promise.all([request('/health'), request('/rooms')]);
    return { health, rooms };
  }
  if (!response.ok) throw new Error('Controller response unavailable (' + response.status + ').');
  return response.json();
}

const wait = ms => new Promise(resolve => setTimeout(resolve, ms));

export async function sendCommand(resource, raw, pending) {
  // getRandomValues also works on a UNO Q served over plain local HTTP.
  const commandId = Array.from(crypto.getRandomValues(new Uint8Array(16)), byte => byte.toString(16).padStart(2, '0')).join('');
  const body = {
    command_id: commandId,
    resource_id: resource.resource_id,
    action: 'SET',
    value: raw,
    expected_owner_boot_id: resource.owner_boot_id,
    expected_state_version: resource.state_version,
    lease_ms: resource.kind === 'cover' || (resource.kind === 'light' && resource.step === resource.max - resource.min) ? 0 : 600000,
    ttl_ms: 10000
  };
  let result = await request('/commands', body);
  const deadline = Date.now() + 20000;
  pending();
  while (result.status === 'QUEUED' && Date.now() < deadline) {
    await wait(700);
    try { result = await request('/commands/' + commandId); }
    catch { /* A transient disconnect may clear before the owner result expires. */ }
  }
  return result.status === 'QUEUED' ? { status: 'UNKNOWN' } : result;
}
