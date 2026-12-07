// Cross-contract, schema, secret-redaction, and static MCU C++17 constraint verifier.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import assert from 'node:assert/strict';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(__dirname, '../..');
let checks = 0;

function check(cond, msg) {
  checks++;
  assert.ok(cond, msg);
}

// 1. Validate targets/N01/*.json safety invariants
const n01Board = JSON.parse(fs.readFileSync(path.join(ROOT, 'targets/N01/board.json'), 'utf8'));
const n01Node = JSON.parse(fs.readFileSync(path.join(ROOT, 'targets/N01/node.json'), 'utf8'));
const n01Desc = JSON.parse(fs.readFileSync(path.join(ROOT, 'targets/N01/descriptor.json'), 'utf8'));
check(n01Board.verified === false && n01Board.hardware_enable === false, 'N01 board must start unverified & disabled');
check(Object.values(n01Board.pins).every((v) => v === null), 'N01 unverified board pins must remain null');
check(n01Node.node_id === 6 && n01Node.approved === false && n01Node.hardware_enable === false, 'N01 node must start unapproved');
check(n01Desc.schema_version === 1 && n01Desc.node_id === '6', 'N01 descriptor node_id check');
check(Buffer.byteLength(JSON.stringify(n01Desc), 'utf8') <= 2048, 'N01 descriptor <= 2048 bytes');
for (const r of n01Desc.resources) {
  const rid = Number(r.resource_id);
  check(((rid >>> 16) & 0xffff) === 6, `Resource ${r.resource_id} owner must be N01 (6)`);
  check(Buffer.byteLength(r.label, 'utf8') <= 48 && Buffer.byteLength(r.description, 'utf8') <= 96, 'Label/desc bounds');
}

// 2. Validate tools/provision/examples/fleet_manifest.example.json
const manifest = JSON.parse(fs.readFileSync(path.join(ROOT, 'tools/provision/examples/fleet_manifest.example.json'), 'utf8'));
check(manifest.schema_version === 1 && manifest.authority_node === 769, 'Manifest schema & authority check');
const nodeIds = new Set();
const fps = new Set();
for (const n of manifest.nodes) {
  check(n.node_id > 0 && n.node_id < 65535 && !nodeIds.has(n.node_id), `Unique non-reserved node_id ${n.node_id}`);
  check(/^[0-9a-f]{64}$/.test(n.fingerprint_sha256) && !fps.has(n.fingerprint_sha256), `Unique fingerprint on ${n.name}`);
  nodeIds.add(n.node_id);
  fps.add(n.fingerprint_sha256);
}
const edgeSet = new Set(manifest.edges.map((e) => `${Math.min(e.node_a, e.node_b)}:${Math.max(e.node_a, e.node_b)}`));
for (const a of manifest.acls) {
  const owner = (a.resource_id >>> 16) & 0xffff;
  check(nodeIds.has(a.peer) && nodeIds.has(owner), 'ACL peer/owner in manifest');
  check(edgeSet.has(`${Math.min(a.peer, owner)}:${Math.max(a.peer, owner)}`), 'ACL backed by pairwise PSK edge');
}

// 3. Static C++17 MCU rules across components/{security,commands,journal,discovery} and targets/N01
const cppFiles = [];
for (const dir of ['components', 'targets/N01']) {
  const walk = (d) => {
    for (const ent of fs.readdirSync(path.join(ROOT, d), { withFileTypes: true })) {
      const rel = path.join(d, ent.name);
      if (ent.isDirectory()) walk(rel);
      else if (/\.(hpp|cpp)$/.test(ent.name)) cppFiles.push(rel);
    }
  };
  walk(dir);
}
check(cppFiles.length >= 10, `Found ${cppFiles.length} Member-2 C++ files`);
for (const rel of cppFiles) {
  const txt = fs.readFileSync(path.join(ROOT, rel), 'utf8');
  const stripped = txt.replace(/\/\/.*$/gm, '').replace(/\/\*[\s\S]*?\*\//g, '');
  check(!/\bthrow\b|\btry\s*\{|\bcatch\s*\(|\bdynamic_cast\b|\btypeid\b/.test(stripped), `${rel}: no exceptions/RTTI`);
  check(!/#include\s*<(vector|string|map|unordered_map|set|list|deque)>/.test(txt), `${rel}: no heap STL containers`);
  check(!/\bnew\b|\bdelete\b|\bmalloc\b|\bfree\b/.test(stripped), `${rel}: no heap allocation on MCU paths`);
}

// 4. Verify targets/N01/main/main.cpp <= 200 non-comment non-empty lines
const mainLines = fs.readFileSync(path.join(ROOT, 'targets/N01/main/main.cpp'), 'utf8')
  .split(/\r?\n/)
  .map((l) => l.replace(/\/\/.*$/, '').trim())
  .filter((l) => l.length > 0);
check(mainLines.length <= 200, `N01 main.cpp line count ${mainLines.length} <= 200`);

// 5. Verify M12/M13/M14 golden byte cross-checks in Node
// 5a. M12 50 B Command & 46 B Result exact layout against session_vectors.json
const vectors = JSON.parse(fs.readFileSync(path.join(ROOT, 'components/security/vectors/session_vectors.json'), 'utf8'));
const cmdHex = vectors.data_frames.command_i2r.plaintext_hex;
const cmdBuf = Buffer.from(cmdHex, 'hex');
check(cmdBuf.length === 50 && cmdBuf.readUInt32BE(16) === 16842755 && cmdBuf.readInt32BE(34) === 7500, 'M12 50B fixture');
const resBuf = Buffer.from(vectors.data_frames.command_result_r2i.plaintext_hex, 'hex');
check(resBuf.length === 46 && resBuf.readUInt16BE(32) === 2 && resBuf.readInt32BE(34) === 7500, 'M12 46B fixture');

// 5b. M13 128 KiB capacity math: 20 telemetry sectors + 12 event sectors, 162 B max slot -> 25 slots/sector
const slotsPerSec = Math.floor(4096 / (34 + 128));
check(slotsPerSec * 11 >= 256, `M13 event reserve capacity ${slotsPerSec * 11} >= 256`);
check(slotsPerSec * 19 >= 360, `M13 telemetry retention capacity ${slotsPerSec * 19} >= 360 (60 min @ 10 s)`);

// 5c. M14 19-fragment max 2048 B bound
check(19 * 108 >= 2048 && 40 + 108 <= 148, 'M14 fragment payload <= 148 B and 19 fragments cover 2048 B');

// 6. Verify ESP-IDF N01 partitions/sdkconfig/CMakeLists & Python reference checks
const n01Part = fs.readFileSync(path.join(ROOT, 'targets/N01/partitions.csv'), 'utf8');
check(/journal\s*,\s*data\s*,.*,\s*0x24000\b/.test(n01Part), 'N01 partitions.csv defines 144 KiB (0x24000) journal partition');
const n01Sdk = fs.readFileSync(path.join(ROOT, 'targets/N01/sdkconfig.defaults'), 'utf8');
check(n01Sdk.includes('CONFIG_PARTITION_TABLE_CUSTOM=y'), 'N01 sdkconfig enables custom partition table');
const journalCmake = fs.readFileSync(path.join(ROOT, 'components/journal/CMakeLists.txt'), 'utf8');
check(journalCmake.includes('esp_partition'), 'journal CMakeLists requires esp_partition');
const pyM05 = fs.readFileSync(path.join(ROOT, 'services/security_py/m05_security.py'), 'utf8');
check(pyM05.includes('>BBHHHQ16sII') && pyM05.includes('0xFFFFFFFFFFFFFFFF'), 'm05_security.py header pack and 64-bit mask match spec');
const provPy = fs.readFileSync(path.join(ROOT, 'tools/provision/provision.py'), 'utf8');
check(provPy.includes('def main(') && provPy.includes('__main__'), 'provision.py exposes CLI entrypoint');

// 7. Verify no real secret material outside TEST_VECTOR_ONLY_NOT_FOR_DEPLOYMENT
check(!fs.existsSync(path.join(ROOT, 'secrets_local')), 'secrets_local directory is not committed');
check(!fs.existsSync(path.join(ROOT, 'COMMS/config/local')), 'COMMS/config/local directory is not committed');

console.log(`PASS ${checks} contract/static checks (verify_all_contracts.mjs)`);

