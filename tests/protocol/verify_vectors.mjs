// Cross-language M05 golden test vector generator & independent verifier (Node.js / OpenSSL).
// Usage:
//   node tests/protocol/verify_vectors.mjs --generate   (writes components/security/vectors/session_vectors.json)
//   node tests/protocol/verify_vectors.mjs              (verifies existing session_vectors.json + negative cases)
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import assert from 'node:assert/strict';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(__dirname, '../..');
const VECTOR_PATH = path.join(ROOT, 'components/security/vectors/session_vectors.json');

const PROTO_VER = 1;
const SUITE_AES256GCM = 0x0001;
const HS_INIT = 0x81, HS_RESP = 0x82, HS_CONFIRM = 0x83;
const CTRL_CALLOUT = 0x91, CTRL_UPDATE = 0x92, CTRL_ACK = 0x93;

function u16be(n) { const b = Buffer.alloc(2); b.writeUInt16BE(n, 0); return b; }
function u32be(n) { const b = Buffer.alloc(4); b.writeUInt32BE(n >>> 0, 0); return b; }
function i32be(n) { const b = Buffer.alloc(4); b.writeInt32BE(n | 0, 0); return b; }
function u64be(n) { const b = Buffer.alloc(8); b.writeBigUInt64BE(BigInt(n), 0); return b; }
function sha256(buf) { return crypto.createHash('sha256').update(buf).digest(); }
function hmacSha256(key, data) { return crypto.createHmac('sha256', key).update(data).digest(); }
function hkdfSha256(salt, ikm, info, len) {
  return Buffer.from(crypto.hkdfSync('sha256', ikm, salt, info, len));
}

function buildTranscript(initNonce, respNonce, initBoot, respBoot, initId, respId, initFp, respFp) {
  return Buffer.concat([
    Buffer.from('ELEC520-M05-V1-TRANSCRIPT', 'ascii'),
    Buffer.from([PROTO_VER]),
    u16be(SUITE_AES256GCM),
    Buffer.from([1]), u16be(initId), u64be(initBoot),
    Buffer.from([2]), u16be(respId), u64be(respBoot),
    initNonce, respNonce,
    initFp, respFp,
  ]);
}

function deriveKeys(psk, tHash) {
  const kI2R = hkdfSha256(tHash, psk, Buffer.from('ELEC520-M05-V1-KEY-I2R'), 32);
  const kR2I = hkdfSha256(tHash, psk, Buffer.from('ELEC520-M05-V1-KEY-R2I'), 32);
  const pI2R = hkdfSha256(tHash, psk, Buffer.from('ELEC520-M05-V1-NONCE-I2R'), 4);
  const pR2I = hkdfSha256(tHash, psk, Buffer.from('ELEC520-M05-V1-NONCE-R2I'), 4);
  const sRaw = hkdfSha256(tHash, psk, Buffer.from('ELEC520-M05-V1-SESSID'), 8);
  let sessionId = sRaw.readBigUInt64BE(0);
  if (sessionId === 0n) sessionId = 1n;
  const kConfR = hkdfSha256(tHash, psk, Buffer.from('ELEC520-M05-V1-CONF-R'), 32);
  const kConfI = hkdfSha256(tHash, psk, Buffer.from('ELEC520-M05-V1-CONF-I'), 32);
  const respConfirm = hmacSha256(kConfR, Buffer.concat([Buffer.from('ELEC520-M05-V1-RESP-CONFIRM'), tHash]));
  const initConfirm = hmacSha256(kConfI, Buffer.concat([Buffer.from('ELEC520-M05-V1-INIT-CONFIRM'), tHash]));
  return { kI2R, kR2I, pI2R, pR2I, sessionId, kConfR, kConfI, respConfirm, initConfirm };
}

function buildHsInit({ psk, initId, respId, initBoot, initNonce, hsId, initFp, respFp }) {
  const hdr40 = Buffer.concat([
    Buffer.from([PROTO_VER, HS_INIT]), u16be(SUITE_AES256GCM),
    u16be(initId), u16be(respId), u64be(initBoot), initNonce, u32be(hsId), u32be(0),
  ]);
  assert.equal(hdr40.length, 40);
  const mac = hmacSha256(psk, Buffer.concat([Buffer.from('ELEC520-M05-V1-INIT'), hdr40, initFp, respFp]));
  return Buffer.concat([hdr40, mac]);
}

function buildHsResp({ respId, initId, respBoot, initNonce, respNonce, hsId, respConfirm }) {
  const frame = Buffer.concat([
    Buffer.from([PROTO_VER, HS_RESP]), u16be(SUITE_AES256GCM),
    u16be(respId), u16be(initId), u64be(respBoot), initNonce, respNonce, u32be(hsId), u32be(0), respConfirm,
  ]);
  assert.equal(frame.length, 88);
  return frame;
}

function buildHsConfirm({ initId, respId, sessionId, initBoot, hsId, initConfirm }) {
  const frame = Buffer.concat([
    Buffer.from([PROTO_VER, HS_CONFIRM]), u16be(SUITE_AES256GCM),
    u16be(initId), u16be(respId), u64be(sessionId), u64be(initBoot), u32be(hsId), u32be(0), initConfirm,
  ]);
  assert.equal(frame.length, 64);
  return frame;
}

function sealData({ msgType, flags, src, dst, sessionId, seq, key, prefix, plaintext }) {
  assert.ok(plaintext.length <= 148);
  const aad = Buffer.concat([
    Buffer.from([PROTO_VER, msgType]), u16be(flags), u16be(src), u16be(dst),
    u64be(sessionId), u64be(seq), u16be(plaintext.length), u16be(0),
  ]);
  assert.equal(aad.length, 28);
  const nonce = Buffer.concat([prefix, u64be(seq)]);
  const cipher = crypto.createCipheriv('aes-256-gcm', key, nonce);
  cipher.setAAD(aad);
  const ct = Buffer.concat([cipher.update(plaintext), cipher.final()]);
  const tag = cipher.getAuthTag();
  return Buffer.concat([aad, ct, tag]);
}

function openData(frame, key, prefix, expectedSrc, expectedDst, expectedSid) {
  assert.ok(frame.length >= 44 && frame.length <= 192);
  const aad = frame.subarray(0, 28);
  assert.equal(aad[0], PROTO_VER);
  assert.ok(aad[1] >= 1 && aad[1] <= 12);
  const flags = aad.readUInt16BE(2);
  assert.equal(flags & ~0x000F, 0);
  const src = aad.readUInt16BE(4);
  const dst = aad.readUInt16BE(6);
  assert.equal(src, expectedSrc);
  assert.equal(dst, expectedDst);
  const sid = aad.readBigUInt64BE(8);
  assert.equal(sid, expectedSid);
  const seq = aad.readBigUInt64BE(16);
  assert.ok(seq >= 1n);
  const ctLen = aad.readUInt16BE(24);
  assert.equal(aad.readUInt16BE(26), 0);
  assert.equal(44 + ctLen, frame.length);
  const ct = frame.subarray(28, 28 + ctLen);
  const tag = frame.subarray(28 + ctLen);
  const nonce = Buffer.concat([prefix, u64be(seq)]);
  const decipher = crypto.createDecipheriv('aes-256-gcm', key, nonce);
  decipher.setAAD(aad);
  decipher.setAuthTag(tag);
  return Buffer.concat([decipher.update(ct), decipher.final()]);
}

function controlKey(psk, authority, target) {
  return hkdfSha256(
    Buffer.from('ELEC520-CTRL-V1'),
    psk,
    Buffer.concat([Buffer.from('ELEC520-POLICY-CTRL'), u16be(authority), u16be(target)]),
    32,
  );
}

function generateVectors() {
  // Deterministic TEST-ONLY fixture bytes (never use for deployment)
  const pskA01Z01 = Buffer.from('a101a202a303a404a505a606a707a808b101b202b303b404b505b606b707b808', 'hex');
  const fpA01 = Buffer.from('1111111111111111111111111111111122222222222222222222222222222222', 'hex');
  const fpZ01 = Buffer.from('3333333333333333333333333333333344444444444444444444444444444444', 'hex');
  const fpUI01 = Buffer.from('5555555555555555555555555555555566666666666666666666666666666666', 'hex');
  const fpP01 = Buffer.from('7777777777777777777777777777777788888888888888888888888888888888', 'hex');

  const initId = 769; // A01
  const respId = 257; // Z01
  const initBoot = 12n;
  const respBoot = 7n;
  const initNonce = Buffer.from('0102030405060708090a0b0c0d0e0f10', 'hex');
  const respNonce = Buffer.from('1112131415161718191a1b1c1d1e1f20', 'hex');
  const hsId = 0x1a2b3c4d;

  const transcript = buildTranscript(initNonce, respNonce, initBoot, respBoot, initId, respId, fpA01, fpZ01);
  assert.equal(transcript.length, 146);
  const tHash = sha256(transcript);
  const keys = deriveKeys(pskA01Z01, tHash);

  const hsInit = buildHsInit({ psk: pskA01Z01, initId, respId, initBoot, initNonce, hsId, initFp: fpA01, respFp: fpZ01 });
  const hsResp = buildHsResp({ respId, initId, respBoot, initNonce, respNonce, hsId, respConfirm: keys.respConfirm });
  const hsConfirm = buildHsConfirm({ initId, respId, sessionId: keys.sessionId, initBoot, hsId, initConfirm: keys.initConfirm });

  // Sample 50-byte COMMAND payload (SET light resource 16842755 = (257<<16)|3 to 7500 basis points)
  const cmdId = Buffer.from('00112233445566778899aabbccddeeff', 'hex');
  const cmdPayload = Buffer.concat([
    cmdId, u32be(16842755), u64be(respBoot), u32be(5), u16be(1), i32be(7500), u32be(600000), u64be(120000n),
  ]);
  assert.equal(cmdPayload.length, 50);
  const dataCmd = sealData({
    msgType: 4, flags: 0x0001, src: initId, dst: respId, sessionId: keys.sessionId, seq: 1n,
    key: keys.kI2R, prefix: keys.pI2R, plaintext: cmdPayload,
  });

  // Sample 46-byte COMMAND_RESULT payload (APPLIED)
  const resPayload = Buffer.concat([
    cmdId, u32be(16842755), u64be(respBoot), u32be(6), u16be(2), i32be(7500), u64be(115200n),
  ]);
  assert.equal(resPayload.length, 46);
  const dataRes = sealData({
    msgType: 5, flags: 0x0000, src: respId, dst: initId, sessionId: keys.sessionId, seq: 1n,
    key: keys.kR2I, prefix: keys.pR2I, plaintext: resPayload,
  });

  // Policy control plane vectors (0x91..0x93)
  const kCtrl = controlKey(pskA01Z01, initId, respId);
  const targetBootToken = Buffer.from('0000000000000007aabbccddeeff0007', 'hex');
  const calloutReqId = 0x0102030405060708n;
  const calloutBody = Buffer.concat([
    Buffer.from([PROTO_VER, CTRL_CALLOUT]), u16be(0), u16be(respId), u16be(initId),
    u64be(calloutReqId), targetBootToken, fpZ01,
  ]);
  const calloutFrame = Buffer.concat([calloutBody, hmacSha256(kCtrl, Buffer.concat([Buffer.from('ELEC520-POLICY-CALLOUT-V1'), calloutBody]))]);
  assert.equal(calloutFrame.length, 96);

  const grants = [
    { peer: 769, lease_ms: 30000, fingerprint_hex: fpA01.toString('hex') },
    { peer: 513, lease_ms: 30000, fingerprint_hex: fpUI01.toString('hex') },
    { peer: 4, lease_ms: 30000, fingerprint_hex: fpP01.toString('hex') },
  ];
  const updateBody = Buffer.concat([
    Buffer.from([PROTO_VER, CTRL_UPDATE]), u16be(0), u16be(initId), u16be(respId),
    targetBootToken, u64be(42n), u64be(calloutReqId), Buffer.from([0, grants.length]),
    ...grants.map((g) => Buffer.concat([u16be(g.peer), u32be(g.lease_ms), Buffer.from(g.fingerprint_hex, 'hex')])),
  ]);
  const updateFrame = Buffer.concat([updateBody, hmacSha256(kCtrl, Buffer.concat([Buffer.from('ELEC520-POLICY-UPDATE-V1'), updateBody]))]);
  assert.equal(updateFrame.length, 188);

  const ackBody = Buffer.concat([
    Buffer.from([PROTO_VER, CTRL_ACK]), u16be(0), u16be(respId), u16be(initId),
    targetBootToken, u64be(42n),
  ]);
  const ackFrame = Buffer.concat([ackBody, hmacSha256(kCtrl, Buffer.concat([Buffer.from('ELEC520-POLICY-ACK-V1'), ackBody]))]);
  assert.equal(ackFrame.length, 64);

  // Negative vectors derived from dataCmd
  const flip = (buf, idx, mask) => { const c = Buffer.from(buf); c[idx] ^= mask; return c.toString('hex'); };

  return {
    warning: 'TEST_VECTOR_ONLY_NOT_FOR_DEPLOYMENT',
    protocol_version: PROTO_VER,
    cipher_suite: SUITE_AES256GCM,
    session_handshake: {
      psk_hex: pskA01Z01.toString('hex'),
      initiator_id: initId,
      responder_id: respId,
      initiator_boot: initBoot.toString(),
      responder_boot: respBoot.toString(),
      initiator_fp_hex: fpA01.toString('hex'),
      responder_fp_hex: fpZ01.toString('hex'),
      initiator_nonce_hex: initNonce.toString('hex'),
      responder_nonce_hex: respNonce.toString('hex'),
      handshake_id: hsId,
      transcript_hex: transcript.toString('hex'),
      transcript_hash_hex: tHash.toString('hex'),
      k_i2r_hex: keys.kI2R.toString('hex'),
      k_r2i_hex: keys.kR2I.toString('hex'),
      p_i2r_hex: keys.pI2R.toString('hex'),
      p_r2i_hex: keys.pR2I.toString('hex'),
      session_id_dec: keys.sessionId.toString(),
      session_id_hex: u64be(keys.sessionId).toString('hex'),
      k_conf_r_hex: keys.kConfR.toString('hex'),
      k_conf_i_hex: keys.kConfI.toString('hex'),
      hs_init_hex: hsInit.toString('hex'),
      hs_resp_hex: hsResp.toString('hex'),
      hs_confirm_hex: hsConfirm.toString('hex'),
    },
    data_frames: {
      command_i2r: {
        message_type: 4, flags: 1, seq: '1',
        plaintext_hex: cmdPayload.toString('hex'),
        frame_hex: dataCmd.toString('hex'),
      },
      command_result_r2i: {
        message_type: 5, flags: 0, seq: '1',
        plaintext_hex: resPayload.toString('hex'),
        frame_hex: dataRes.toString('hex'),
      },
    },
    policy_control: {
      authority_id: initId,
      target_id: respId,
      target_boot_token_hex: targetBootToken.toString('hex'),
      k_ctrl_hex: kCtrl.toString('hex'),
      request_id_dec: calloutReqId.toString(),
      revision: '42',
      grants,
      callout_frame_hex: calloutFrame.toString('hex'),
      signed_update_frame_hex: updateFrame.toString('hex'),
      applied_ack_frame_hex: ackFrame.toString('hex'),
    },
    negative_vectors: [
      { name: 'wrong_header_version', reason: 'Malformed', frame_hex: flip(dataCmd, 0, 0x02) },
      { name: 'unknown_flag_bit', reason: 'BadFlags', frame_hex: flip(dataCmd, 2, 0x80) },
      { name: 'nonzero_reserved', reason: 'Malformed', frame_hex: flip(dataCmd, 27, 0x01) },
      { name: 'wrong_destination', reason: 'WrongDestination', frame_hex: flip(dataCmd, 7, 0x01) },
      { name: 'session_mismatch', reason: 'SessionMismatch', frame_hex: flip(dataCmd, 8, 0x01) },
      { name: 'tampered_aad_seq', reason: 'AuthFailure', frame_hex: flip(dataCmd, 23, 0x02) },
      { name: 'tampered_ciphertext', reason: 'AuthFailure', frame_hex: flip(dataCmd, 28, 0x01) },
      { name: 'tampered_tag', reason: 'AuthFailure', frame_hex: flip(dataCmd, dataCmd.length - 1, 0x01) },
      { name: 'truncated_tag', reason: 'Malformed', frame_hex: dataCmd.subarray(0, dataCmd.length - 1).toString('hex') },
      { name: 'tampered_hs_init_mac', reason: 'AuthFailure', frame_hex: flip(hsInit, hsInit.length - 1, 0x01) },
      { name: 'tampered_policy_update_mac', reason: 'AuthFailure', frame_hex: flip(updateFrame, updateFrame.length - 1, 0x01) },
    ],
  };
}

function verifyVectors(doc) {
  let checks = 0;
  assert.equal(doc.warning, 'TEST_VECTOR_ONLY_NOT_FOR_DEPLOYMENT'); checks++;
  const h = doc.session_handshake;
  const psk = Buffer.from(h.psk_hex, 'hex');
  const initFp = Buffer.from(h.initiator_fp_hex, 'hex');
  const respFp = Buffer.from(h.responder_fp_hex, 'hex');
  const initNonce = Buffer.from(h.initiator_nonce_hex, 'hex');
  const respNonce = Buffer.from(h.responder_nonce_hex, 'hex');
  const transcript = buildTranscript(initNonce, respNonce, BigInt(h.initiator_boot), BigInt(h.responder_boot),
    h.initiator_id, h.responder_id, initFp, respFp);
  assert.equal(transcript.toString('hex'), h.transcript_hex); checks++;
  const tHash = sha256(transcript);
  assert.equal(tHash.toString('hex'), h.transcript_hash_hex); checks++;
  const keys = deriveKeys(psk, tHash);
  assert.equal(keys.kI2R.toString('hex'), h.k_i2r_hex); checks++;
  assert.equal(keys.kR2I.toString('hex'), h.k_r2i_hex); checks++;
  assert.equal(keys.pI2R.toString('hex'), h.p_i2r_hex); checks++;
  assert.equal(keys.pR2I.toString('hex'), h.p_r2i_hex); checks++;
  assert.equal(keys.sessionId.toString(), h.session_id_dec); checks++;

  const f1 = buildHsInit({ psk, initId: h.initiator_id, respId: h.responder_id, initBoot: BigInt(h.initiator_boot),
    initNonce, hsId: h.handshake_id, initFp, respFp });
  const f2 = buildHsResp({ respId: h.responder_id, initId: h.initiator_id, respBoot: BigInt(h.responder_boot),
    initNonce, respNonce, hsId: h.handshake_id, respConfirm: keys.respConfirm });
  const f3 = buildHsConfirm({ initId: h.initiator_id, respId: h.responder_id, sessionId: keys.sessionId,
    initBoot: BigInt(h.initiator_boot), hsId: h.handshake_id, initConfirm: keys.initConfirm });
  assert.equal(f1.toString('hex'), h.hs_init_hex); checks++;
  assert.equal(f2.toString('hex'), h.hs_resp_hex); checks++;
  assert.equal(f3.toString('hex'), h.hs_confirm_hex); checks++;

  // Decrypt positive data frames
  const pt1 = openData(Buffer.from(doc.data_frames.command_i2r.frame_hex, 'hex'), keys.kI2R, keys.pI2R,
    h.initiator_id, h.responder_id, keys.sessionId);
  assert.equal(pt1.toString('hex'), doc.data_frames.command_i2r.plaintext_hex); checks++;
  const pt2 = openData(Buffer.from(doc.data_frames.command_result_r2i.frame_hex, 'hex'), keys.kR2I, keys.pR2I,
    h.responder_id, h.initiator_id, keys.sessionId);
  assert.equal(pt2.toString('hex'), doc.data_frames.command_result_r2i.plaintext_hex); checks++;

  // Verify wrong PSK fails decryption
  const wrongPsk = Buffer.from(psk); wrongPsk[0] ^= 0xff;
  const wrongKeys = deriveKeys(wrongPsk, tHash);
  assert.throws(() => openData(Buffer.from(doc.data_frames.command_i2r.frame_hex, 'hex'),
    wrongKeys.kI2R, wrongKeys.pI2R, h.initiator_id, h.responder_id, keys.sessionId)); checks++;

  // Verify policy control MACs
  const pc = doc.policy_control;
  const kCtrl = controlKey(psk, pc.authority_id, pc.target_id);
  assert.equal(kCtrl.toString('hex'), pc.k_ctrl_hex); checks++;
  for (const [label, hex] of [
    ['ELEC520-POLICY-CALLOUT-V1', pc.callout_frame_hex],
    ['ELEC520-POLICY-UPDATE-V1', pc.signed_update_frame_hex],
    ['ELEC520-POLICY-ACK-V1', pc.applied_ack_frame_hex],
  ]) {
    const buf = Buffer.from(hex, 'hex');
    const body = buf.subarray(0, buf.length - 32);
    const mac = buf.subarray(buf.length - 32);
    const expected = hmacSha256(kCtrl, Buffer.concat([Buffer.from(label), body]));
    assert.ok(crypto.timingSafeEqual(mac, expected)); checks++;
  }

  // Verify every negative vector is rejected
  for (const nv of doc.negative_vectors) {
    const buf = Buffer.from(nv.frame_hex, 'hex');
    if (nv.name === 'tampered_hs_init_mac') {
      const mac = hmacSha256(psk, Buffer.concat([Buffer.from('ELEC520-M05-V1-INIT'), buf.subarray(0, 40), initFp, respFp]));
      assert.ok(!crypto.timingSafeEqual(mac, buf.subarray(40))); checks++;
    } else if (nv.name === 'tampered_policy_update_mac') {
      const mac = hmacSha256(kCtrl, Buffer.concat([Buffer.from('ELEC520-POLICY-UPDATE-V1'), buf.subarray(0, buf.length - 32)]));
      assert.ok(!crypto.timingSafeEqual(mac, buf.subarray(buf.length - 32))); checks++;
    } else {
      assert.throws(() => openData(buf, keys.kI2R, keys.pI2R, h.initiator_id, h.responder_id, keys.sessionId),
        `Negative vector ${nv.name} unexpectedly succeeded`);
      checks++;
    }
  }
  return checks;
}

if (process.argv.includes('--generate')) {
  fs.mkdirSync(path.dirname(VECTOR_PATH), { recursive: true });
  const vectors = generateVectors();
  fs.writeFileSync(VECTOR_PATH, JSON.stringify(vectors, null, 2) + '\n', 'utf8');
  console.log(`Generated ${path.relative(ROOT, VECTOR_PATH)}`);
}
const loaded = JSON.parse(fs.readFileSync(VECTOR_PATH, 'utf8'));
const passed = verifyVectors(loaded);
console.log(`PASS ${passed} vector checks (Node ${process.version} OpenSSL)`);

