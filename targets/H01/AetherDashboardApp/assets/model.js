// Turn controller values and freshness into data the views can use. Bench margin note from Liam.
export const measurements = [
  { kind: 'temperature', label: 'Temperature', icon: 'temperature' },
  { kind: 'humidity', label: 'Humidity', icon: 'humidity' },
  { kind: 'pressure', label: 'Pressure', icon: 'pressure' },
  { kind: 'soil', label: 'Soil moisture', icon: 'soil' },
  { kind: 'water_level', label: 'Water level', icon: 'water_level' },
  { kind: 'illuminance', label: 'Ambient light', icon: 'light' },
  { kind: 'co2', label: 'CO2', icon: 'co2' }
];
export const delay = 2500;
export const state = {
  connected: null, health: null, rooms: [], selectedRoom: '', commands: new Map(), drafts: new Map(),
  history: new Map(), logs: [], logCursor: 0, logError: false, blocked: []
};

export const allResources = () => state.rooms.flatMap(room =>
  room.resources.map(resource => ({ room, resource })));
export const fresh = (room, resource) => state.connected === true &&
  room.status === 'online' && resource.quality === 'VALID' && Number.isFinite(resource.value);
export const scaled = resource => resource.value / (resource.scale || 1);
export const isCover = resource => resource.kind === 'cover' || resource.kind === 'servo';
export const isBinary = resource => resource.kind === 'light' &&
  resource.step > 0 && resource.step === resource.max - resource.min;
export const isOpen = resource => resource.kind === 'window_contact' ||
  resource.kind === 'window_open';
export const liveRoomStatus = room => state.connected ? (room.connection || room.status) : 'unavailable';

export function canWrite(room, resource) {
  return fresh(room, resource) && state.health?.gateway.online &&
    liveRoomStatus(room) === 'online' && resource.access === 'RW' &&
    ['light', 'cover', 'setpoint'].includes(resource.kind) && resource.actions?.includes('SET') &&
    Number.isInteger(resource.min) && Number.isInteger(resource.max) && resource.min < resource.max &&
    resource.owner_boot_id != null && Number.isInteger(resource.state_version) &&
    (!(isBinary(resource) || isCover(resource)) || state.health.gateway.security_ready);
}

export function addReading(id, value, timestamp, now = Date.now()) {
  if (!state.history.has(id)) state.history.set(id, []);
  const series = state.history.get(id);
  const last = series.at(-1);
  if (!last || Math.floor(last.time / 60000) !== Math.floor(timestamp / 60000)) {
    if (!last || timestamp > last.time) series.push({ time: timestamp, value });
  }
  while (series[0]?.time < now - 86400000) series.shift();
}

const sensorKinds = new Set(measurements.map(item => item.kind));
export function recordReadings(now = Date.now()) {
  const active = new Set();
  for (const room of state.rooms) {
    for (const resource of room.resources) {
      if (!sensorKinds.has(resource.kind)) continue;
      active.add(resource.resource_id);
      if (!fresh(room, resource) || !Number.isFinite(resource.age_ms)) continue;
      addReading(resource.resource_id, scaled(resource), now - resource.age_ms, now);
    }
  }
  for (const id of state.history.keys()) if (!active.has(id)) state.history.delete(id);
}
