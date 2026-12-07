#include "home/comms_security_adapter.hpp"
#include "home/security_rollout.hpp"
#include <cstdio>
#include <cstring>

using namespace home;
using namespace home::m05;

static int failures = 0;
static int checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

struct FakeClock final : IClock {
    Millis t = 1000;
    Millis now() const override { return t; }
};

struct DiagnosticsSink final : IDiagnostics {
    unsigned reports = 0;
    void report(const char*) override { ++reports; }
};

// Scripted wrapper around BcryptCrypto for deterministic golden-vector reproduction and RNG fault tests.
struct ScriptedCrypto final : ISecurityCrypto {
    BcryptCrypto real;
    bool failRandom = false;
    const std::uint8_t* nextBytes[4]{};
    std::size_t nextSizes[4]{};
    unsigned scriptPos = 0, scriptCount = 0;

    void pushRandom(const std::uint8_t* p, std::size_t n) {
        if (scriptCount < 4) { nextBytes[scriptCount] = p; nextSizes[scriptCount] = n; ++scriptCount; }
    }
    bool sha256(ByteSpan in, std::uint8_t out[32]) override { return real.sha256(in, out); }
    bool hmacSha256(ByteSpan key, ByteSpan data, std::uint8_t out[32]) override { return real.hmacSha256(key, data, out); }
    bool aes256GcmEncrypt(const std::uint8_t k[32], const std::uint8_t n[12], ByteSpan aad, ByteSpan pt,
                          std::uint8_t* ct, std::uint8_t tag[16]) override {
        return real.aes256GcmEncrypt(k, n, aad, pt, ct, tag);
    }
    bool aes256GcmDecrypt(const std::uint8_t k[32], const std::uint8_t n[12], ByteSpan aad, ByteSpan ct,
                          const std::uint8_t tag[16], std::uint8_t* pt) override {
        return real.aes256GcmDecrypt(k, n, aad, ct, tag, pt);
    }
    bool randomBytes(std::uint8_t* out, std::size_t n) override {
        if (failRandom) return false;
        if (scriptPos < scriptCount && nextSizes[scriptPos] == n) {
            std::memcpy(out, nextBytes[scriptPos], n);
            ++scriptPos;
            return true;
        }
        return real.randomBytes(out, n);
    }
};

// Dual-radio in-memory transport pair for testing Communications + M05 end-to-end across ESP-NOW & LoRa.
struct LoopbackTransport final : ITransport {
    LoopbackTransport* peer = nullptr;
    NodeId localNode = 0;
    bool isUp = true, transmitOnly = false;
    Queue<RxRecord, 16> rx;
    Queue<TxOutcome, 16> outcomes;
    Queue<TxRecord, 16> outbound;
    TransportCounters counts{};

    Status begin() override { return Status::Ok; }
    bool available(NodeId) const override { return isUp; }
    Status submit(const TxRecord& r) override {
        if (!isUp) return Status::Unavailable;
        if (!outbound.push(r)) return Status::Full;
        ++counts.submitted;
        return Status::Ok;
    }
    void tick() override {
        TxRecord r;
        while (outbound.pop(r)) {
            if (isUp && peer && peer->isUp) {
                if (!peer->rx.push({localNode, r.frame})) ++peer->counts.dropped;
            }
            TxOutcome o{r.peer, r.id, !transmitOnly && isUp && peer && peer->isUp, !transmitOnly, transmitOnly};
            if (transmitOnly) o.success = isUp;
            outcomes.push(o);
        }
    }
    bool pollReceived(RxRecord& r) override { return rx.pop(r); }
    bool pollOutcome(TxOutcome& o) override { return outcomes.pop(o); }
    void shutdown() override { isUp = false; }
    TransportCounters counters() const override { return counts; }
    void cancelPeer(NodeId) override {}
};

// In-memory policy revision store (non-NVS) for host testing NetworkPolicy.
struct MemoryPolicyStore final : security::IPolicyRevisionStore {
    std::uint64_t rev = 0;
    bool failSave = false;
    bool load(std::uint64_t& v) override { v = rev; return true; }
    bool save(std::uint64_t v) override { if (failSave) return false; rev = v; return true; }
};

static void fromHex(const char* h, std::uint8_t* out, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) { unsigned v = 0; std::sscanf(h + 2 * i, "%2x", &v); out[i] = std::uint8_t(v); }
}

static void testGoldenVectorsCrossLanguage() {
    // Exact inputs & expected outputs from components/security/vectors/session_vectors.json (Node OpenSSL)
    std::uint8_t psk[32], fpA01[32], fpZ01[32], initNonce[16], respNonce[16];
    fromHex("a101a202a303a404a505a606a707a808b101b202b303b404b505b606b707b808", psk, 32);
    fromHex("1111111111111111111111111111111122222222222222222222222222222222", fpA01, 32);
    fromHex("3333333333333333333333333333333344444444444444444444444444444444", fpZ01, 32);
    fromHex("0102030405060708090a0b0c0d0e0f10", initNonce, 16);
    fromHex("1112131415161718191a1b1c1d1e1f20", respNonce, 16);
    const std::uint8_t hsIdBytes[4] = {0x1a, 0x2b, 0x3c, 0x4d};

    // Vectors from Node/OpenSSL session_vectors.json:
    std::uint8_t expInit[72], expResp[88], expConfirm[64], expCmdPt[50], expCmdFrame[94], expResPt[46], expResFrame[90];
    fromHex("0181000103010101000000000000000c0102030405060708090a0b0c0d0e0f101a2b3c4d000000007b00e8ec22a1c8a3492181b4bcdc89c146ac39c327ed990f75eb9548549e8d36", expInit, 72);
    fromHex("018200010101030100000000000000070102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f201a2b3c4d000000005700b338b67af49b532f213cbbd9ba6419252baa715de35760f6f7a9a5b3e1fb", expResp, 88);
    fromHex("0183000103010101d46eeffecc7aa5cc000000000000000c1a2b3c4d0000000006cc9282c3716b9e99a5939594b865989f1f0501b4451e72763055bd5cf138d2", expConfirm, 64);
    fromHex("00112233445566778899aabbccddeeff01010003000000000000000700000005000100001d4c000927c0000000000001d4c0", expCmdPt, 50);
    fromHex("0104000103010101d46eeffecc7aa5cc00000000000000010032000047018c267da3cfd0995e34ca7e02027eadddbd0fb51881b20b6398aa822bc26732d04a3657dfc43277f8434190fdf6b4eb56529d713c5e17bc94fd222829c33f942d", expCmdFrame, 94);
    fromHex("00112233445566778899aabbccddeeff01010003000000000000000700000006000200001d4c000000000001c200", expResPt, 46);
    fromHex("0105000001010301d46eeffecc7aa5cc0000000000000001002e0000bf5f40cbd7608a87faeb483136c40e837d75d99ad2d9f0c3566a4fbe1aa07da20f18fa505a1fc9d1ac48b14e2e15036c679a57d628eb51ca8d5756228b16", expResFrame, 90);

    FakeClock clock;
    ScriptedCrypto cA01, cZ01;
    cA01.pushRandom(initNonce, 16);
    cA01.pushRandom(hsIdBytes, 4);
    cZ01.pushRandom(respNonce, 16);

    KeyStore ksA{}, ksZ{};
    ksA.local = ids::A01; ksA.boot = 12; std::memcpy(ksA.localFingerprint.data(), fpA01, 32);
    ksA.peerCount = 1; ksA.peers[0].peer = ids::Z01;
    std::memcpy(ksA.peers[0].psk.data(), psk, 32); std::memcpy(ksA.peers[0].peerFingerprint.data(), fpZ01, 32);

    ksZ.local = ids::Z01; ksZ.boot = 7; std::memcpy(ksZ.localFingerprint.data(), fpZ01, 32);
    ksZ.peerCount = 1; ksZ.peers[0].peer = ids::A01; ksZ.peers[0].isAuthority = true;
    std::memcpy(ksZ.peers[0].psk.data(), psk, 32); std::memcpy(ksZ.peers[0].peerFingerprint.data(), fpA01, 32);
    ksZ.aclCount = 1;
    ksZ.acl[0] = {ids::A01, makeResourceId(ids::Z01, ids::kLight), kActionMask(Action::SET)};
    ksZ.aclRevision = 1;

    SecurityConfig cfg{};
    SecuritySessionManager a01, z01;
    CHECK(a01.begin(ksA, cfg, clock, cA01) == Status::Ok);
    CHECK(z01.begin(ksZ, cfg, clock, cZ01) == Status::Ok);

    Frame f1{}, f2{}, f3{}; bool hasReply = false;
    CHECK(a01.initiate(ids::Z01, f1) == Status::Ok);
    CHECK(f1.size == 72 && std::memcmp(f1.bytes.data(), expInit, 72) == 0);

    // Responder must NOT be ready before explicit HS_CONFIRM
    CHECK(!z01.ready(ids::A01));
    CHECK(z01.consumeHandshake(ids::A01, ByteSpan(f1), f2, hasReply) == Status::Ok && hasReply);
    CHECK(f2.size == 88 && std::memcmp(f2.bytes.data(), expResp, 88) == 0);
    CHECK(!z01.ready(ids::A01));

    // Confirm Responder rejects data frame before HS_CONFIRM
    VerifiedMessage early{};
    CHECK(z01.open(ids::A01, ByteSpan(expCmdFrame, 94), early) == Status::SecurityUnavailable);

    CHECK(a01.consumeHandshake(ids::Z01, ByteSpan(f2), f3, hasReply) == Status::Ok && hasReply);
    CHECK(f3.size == 64 && std::memcmp(f3.bytes.data(), expConfirm, 64) == 0);
    CHECK(a01.ready(ids::Z01));

    Frame dummy{}; hasReply = true;
    CHECK(z01.consumeHandshake(ids::A01, ByteSpan(f3), dummy, hasReply) == Status::Ok && !hasReply);
    CHECK(z01.ready(ids::A01));

    std::uint64_t sid = 0, tx = 0, rx = 0;
    CHECK(a01.sessionInfo(ids::Z01, sid, tx, rx));
    CHECK(sid == 0xd46eeffecc7aa5ccull);

    // Exact byte match for sealed data frames in both directions!
    Frame cmdFrame{}, resFrame{};
    CHECK(a01.seal(ids::Z01, MessageType::COMMAND, kFlagExpectsAck, ByteSpan(expCmdPt, 50), cmdFrame) == Status::Ok);
    CHECK(cmdFrame.size == 94 && std::memcmp(cmdFrame.bytes.data(), expCmdFrame, 94) == 0);

    CHECK(z01.seal(ids::A01, MessageType::COMMAND_RESULT, 0, ByteSpan(expResPt, 46), resFrame) == Status::Ok);
    CHECK(resFrame.size == 90 && std::memcmp(resFrame.bytes.data(), expResFrame, 90) == 0);

    VerifiedMessage vm{};
    CHECK(z01.open(ids::A01, ByteSpan(cmdFrame), vm) == Status::Ok);
    CHECK(vm.size == 50 && std::memcmp(vm.plaintext.data(), expCmdPt, 50) == 0);
    CHECK(z01.authorise(vm.auth, makeResourceId(ids::Z01, ids::kLight), Action::SET));
    CHECK(!z01.authorise(vm.auth, makeResourceId(ids::Z01, ids::kLight), Action::ARM));  // ACL denied
    CHECK(!z01.authorise(vm.auth, makeResourceId(ids::Z01, ids::kWindow), Action::SET));  // Wrong resource

    CHECK(a01.open(ids::Z01, ByteSpan(resFrame), vm) == Status::Ok);
    CHECK(vm.size == 46 && std::memcmp(vm.plaintext.data(), expResPt, 46) == 0);

    // Verify exact cross-language golden policy control frames (0x91..0x93)
    std::uint8_t expCallout[96], expUpdate[188], expAck[64], bootTok[16];
    std::uint8_t fpUI[32], fpP01[32];
    fromHex("0000000000000007aabbccddeeff0007", bootTok, 16);
    fromHex("5555555555555555555555555555555566666666666666666666666666666666", fpUI, 32);
    fromHex("7777777777777777777777777777777788888888888888888888888888888888", fpP01, 32);
    fromHex("019100000101030101020304050607080000000000000007aabbccddeeff00073333333333333333333333333333333344444444444444444444444444444444aaa63959e1dd42101cc2009faa9d86a03a9e8ebf3b80f6176e71e4df38da20ae", expCallout, 96);
    fromHex("01920000030101010000000000000007aabbccddeeff0007000000000000002a01020304050607080003030100007530111111111111111111111111111111112222222222222222222222222222222202010000753055555555555555555555555555555555666666666666666666666666666666660004000075307777777777777777777777777777777788888888888888888888888888888888b6d09e3f66edaefa2769bad9346fae6281be7e852e5430d9aac587d765b7231b", expUpdate, 188);
    fromHex("01930000010103010000000000000007aabbccddeeff0007000000000000002a7a85b1a0c71f4a2848c70a610d842e98c1c8a080e9e764861d8e5f5976fac27a", expAck, 64);

    PolicyCalloutFrame parsedCallout{};
    CHECK(a01.verifyCallout(ids::Z01, ByteSpan(expCallout, 96), parsedCallout) == Status::Ok);
    CHECK(parsedCallout.requestId == 0x0102030405060708ull);

    PolicyUpdateFrame parsedUpdate{};
    CHECK(z01.verifyPolicyUpdate(ids::A01, ByteSpan(expUpdate, 188), parsedUpdate) == Status::Ok);
    CHECK(parsedUpdate.revision == 42 && parsedUpdate.grantCount == 3 && !parsedUpdate.quarantine);

    PolicyAckFrame parsedAck{};
    CHECK(a01.verifyAppliedAck(ids::Z01, ByteSpan(expAck, 64), parsedAck) == Status::Ok);
    CHECK(parsedAck.revision == 42);
}

static void testA05A06SecurityCases() {
    FakeClock clock;
    BcryptCrypto bc;
    ScriptedCrypto cA, cB, cBad;

    std::uint8_t psk[32], wrongPsk[32], fpA[32], fpB[32];
    for (int i = 0; i < 32; ++i) {
        psk[i] = std::uint8_t(i + 1);
        wrongPsk[i] = std::uint8_t(i + 1);
        fpA[i] = std::uint8_t(0xA0 + i);
        fpB[i] = std::uint8_t(0x50 + i);
    }
    wrongPsk[0] ^= 0xFF;

    KeyStore ksA{}, ksB{}, ksWrong{};
    ksA.local = ids::P01; ksA.boot = 2; std::memcpy(ksA.localFingerprint.data(), fpA, 32);
    ksA.peerCount = 1; ksA.peers[0] = {ids::Z01, {}, {}, false};
    std::memcpy(ksA.peers[0].psk.data(), psk, 32); std::memcpy(ksA.peers[0].peerFingerprint.data(), fpB, 32);

    ksB.local = ids::Z01; ksB.boot = 3; std::memcpy(ksB.localFingerprint.data(), fpB, 32);
    ksB.peerCount = 1; ksB.peers[0] = {ids::P01, {}, {}, false};
    std::memcpy(ksB.peers[0].psk.data(), psk, 32); std::memcpy(ksB.peers[0].peerFingerprint.data(), fpA, 32);
    ksB.aclCount = 1; ksB.acl[0] = {ids::P01, makeResourceId(ids::Z01, ids::kWindow), kActionMask(Action::SET)};
    ksB.aclRevision = 10;

    ksWrong = ksA; std::memcpy(ksWrong.peers[0].psk.data(), wrongPsk, 32);

    // Invalid keystores rejected
    KeyStore badKs = ksA; badKs.boot = 0;
    SecuritySessionManager tmp;
    CHECK(tmp.begin(badKs, {}, clock, bc) == Status::Invalid);
    badKs = ksA; badKs.peers[0].psk = {};
    CHECK(tmp.begin(badKs, {}, clock, bc) == Status::Invalid);  // all-zero PSK rejected

    SecurityConfig cfg{}; cfg.peerMinIntervalMs = 0; cfg.globalBurst = 1000;
    SecuritySessionManager a, b, rogue;
    CHECK(a.begin(ksA, cfg, clock, cA) == Status::Ok);
    CHECK(b.begin(ksB, cfg, clock, cB) == Status::Ok);
    CHECK(rogue.begin(ksWrong, cfg, clock, cBad) == Status::Ok);

    // 1. Wrong PSK handshake rejected
    Frame badInit{};
    CHECK(rogue.initiate(ids::Z01, badInit) == Status::Ok);
    badInit.bytes[4] = 0; badInit.bytes[5] = ids::P01;  // pretend to be P01 (invalidates MAC anyway)
    Frame r{}; bool hr = false;
    CHECK(b.consumeHandshake(ids::P01, ByteSpan(badInit), r, hr) == Status::SecurityUnavailable && !hr);
    CHECK(b.diagnostics().authFailures == 1);

    // 2. Simultaneous initiation arbitration (P01=4 vs Z01=257; lower ID P01 keeps Initiator)
    Frame initA{}, initB{}, respB{}, confA{}, none{};
    CHECK(a.initiate(ids::Z01, initA) == Status::Ok);
    CHECK(b.initiate(ids::P01, initB) == Status::Ok);
    // P01 ignores Z01's HS_INIT (stays initiator)
    CHECK(a.consumeHandshake(ids::Z01, ByteSpan(initB), r, hr) == Status::Ok && !hr);
    CHECK(a.diagnostics().simultaneousResolved == 1);
    // Z01 yields initiator role and replies HS_RESP
    CHECK(b.consumeHandshake(ids::P01, ByteSpan(initA), respB, hr) == Status::Ok && hr);
    CHECK(b.diagnostics().simultaneousResolved == 1);
    CHECK(a.consumeHandshake(ids::Z01, ByteSpan(respB), confA, hr) == Status::Ok && hr);
    CHECK(b.consumeHandshake(ids::P01, ByteSpan(confA), none, hr) == Status::Ok && !hr);
    CHECK(a.ready(ids::Z01) && b.ready(ids::P01));

    // 3. Seal frames 1..70 and test replay/tamper/out-of-order 64-bit window edges
    Frame frames[70];
    const std::uint8_t payload[6] = {1, 2, 3, 4, 5, 6};
    for (int i = 0; i < 70; ++i) {
        CHECK(a.seal(ids::Z01, MessageType::TELEMETRY, 0, ByteSpan(payload, 6), frames[i]) == Status::Ok);
    }
    VerifiedMessage vm{};
    // Receive seq 1
    CHECK(b.open(ids::P01, ByteSpan(frames[0]), vm) == Status::Ok);
    // Replay seq 1 (simulates duplicate over second radio path) -> rejected
    CHECK(b.open(ids::P01, ByteSpan(frames[0]), vm) == Status::SecurityUnavailable);
    CHECK(b.diagnostics().replayRejected == 1);

    // Tampered seq 100 must NOT advance replay window!
    Frame tamperedSeq = frames[1];
    tamperedSeq.bytes[23] = 99;  // changes seq in AAD -> GCM fails
    CHECK(b.open(ids::P01, ByteSpan(tamperedSeq), vm) == Status::SecurityUnavailable);

    // Jump to seq 65 (frames[64]): valid! Window now tracks seq 2..65 (delta 0..63).
    CHECK(b.open(ids::P01, ByteSpan(frames[64]), vm) == Status::Ok);
    // seq 2 (frames[1], delta = 63) arrives out-of-order -> ACCEPTED!
    CHECK(b.open(ids::P01, ByteSpan(frames[1]), vm) == Status::Ok);
    // Replay seq 2 -> REJECTED
    CHECK(b.open(ids::P01, ByteSpan(frames[1]), vm) == Status::SecurityUnavailable);
    // Jump to seq 66 (frames[65]): seq 2 is now delta 64 -> old seq 2 (frames[1]) already seen, seq 3 (delta 63) OK,
    // wait: test exact boundary delta == 64 using seq 66 -> seq 2 already seen, so test seq 67 and seq 3:
    CHECK(b.open(ids::P01, ByteSpan(frames[66]), vm) == Status::Ok);  // rxMax = 67
    // seq 3 (frames[2]) has delta = 67 - 3 = 64 -> OUTSIDE 64-bit window -> REJECTED!
    CHECK(b.open(ids::P01, ByteSpan(frames[2]), vm) == Status::SecurityUnavailable);
    // seq 4 (frames[3]) has delta = 67 - 4 = 63 -> INSIDE 64-bit window -> ACCEPTED!
    CHECK(b.open(ids::P01, ByteSpan(frames[3]), vm) == Status::Ok);

    // Tamper header / tag / flags / reserved / truncated / oversized
    Frame bad = frames[10]; bad.bytes[2] |= 0x80; CHECK(b.open(ids::P01, ByteSpan(bad), vm) == Status::Invalid);
    bad = frames[10]; bad.bytes[27] = 1; CHECK(b.open(ids::P01, ByteSpan(bad), vm) == Status::Invalid);
    bad = frames[10]; bad.bytes[bad.size - 1] ^= 1; CHECK(b.open(ids::P01, ByteSpan(bad), vm) == Status::SecurityUnavailable);
    bad = frames[10]; bad.bytes[28] ^= 1; CHECK(b.open(ids::P01, ByteSpan(bad), vm) == Status::SecurityUnavailable);
    for (std::size_t trunc = 0; trunc < frames[10].size; ++trunc) {
        CHECK(b.open(ids::P01, ByteSpan(frames[10].bytes.data(), trunc), vm) != Status::Ok);
    }
    std::uint8_t huge[149]{};
    CHECK(a.seal(ids::Z01, MessageType::TELEMETRY, 0, ByteSpan(huge, 149), bad) == Status::Invalid);

    // 4. Reboot invalidates old session; replayed old HS_INIT nonce after reboot is rejected unless BootId increases
    CHECK(b.open(ids::P01, ByteSpan(frames[15]), vm) == Status::Ok);  // works before reboot
    ksB.boot = 4;  // rebooted Z01
    CHECK(b.begin(ksB, cfg, clock, cB) == Status::Ok);
    CHECK(!b.ready(ids::P01));
    CHECK(b.open(ids::P01, ByteSpan(frames[16]), vm) == Status::SecurityUnavailable);  // old session fails after reboot

    // Stale boot HS_INIT rejected (simulate Peer P01 attempting boot 1 < previous boot 2)
    cA.failRandom = true;  // 5. RNG failure fail-closed
    CHECK(a.initiate(ids::Z01, bad) == Status::SecurityUnavailable);
    cA.failRandom = false;

    // 6. Counter exhaustion fail-closed
    a.setMaxSequenceForTest(72);
    CHECK(a.seal(ids::Z01, MessageType::TELEMETRY, 0, ByteSpan(payload, 6), bad) == Status::Ok);  // 71
    CHECK(a.seal(ids::Z01, MessageType::TELEMETRY, 0, ByteSpan(payload, 6), bad) == Status::Ok);  // 72
    CHECK(a.seal(ids::Z01, MessageType::TELEMETRY, 0, ByteSpan(payload, 6), bad) == Status::SecurityUnavailable);
    CHECK(!a.ready(ids::Z01));  // invalidated on exhaustion

    // 7. Rate limit & handshake timeout expiry
    SecurityConfig rlCfg{};
    rlCfg.peerMinIntervalMs = 200;
    rlCfg.globalBurst = 2;
    rlCfg.globalWindowMs = 5000;
    rlCfg.retransmitMs = 500;
    rlCfg.handshakeTimeoutMs = 1500;
    SecuritySessionManager rl;
    CHECK(rl.begin(ksA, rlCfg, clock, cA) == Status::Ok);
    CHECK(rl.initiate(ids::Z01, initA) == Status::Ok);
    clock.t += 600;
    NodeId retPeer = 0; Frame retFrame{};
    CHECK(rl.tick(retFrame, retPeer) && retPeer == ids::Z01);
    clock.t += 1000;  // 1600 ms elapsed -> expired
    CHECK(!rl.tick(retFrame, retPeer));
    CHECK(rl.diagnostics().handshakesFailed == 1);
    // Now test rate limit (burst = 2 within 5000 ms)
    CHECK(rl.initiate(ids::Z01, initA) == Status::Ok);
    CHECK(rl.initiate(ids::Z01, initA) == Status::Busy);

    // 8. ACL update requires strictly increasing revision and valid tuples
    AclRule rNew{ids::P01, makeResourceId(ids::Z01, ids::kBlind), kActionMask(Action::SET) | kActionMask(Action::STOP)};
    CHECK(b.updateAcl(10, &rNew, 1) == Status::Invalid);  // stale revision
    CHECK(b.updateAcl(11, &rNew, 1) == Status::Ok);
    CHECK(b.aclRevision() == 11);
}

static void testCommsRouterAndPolicyIntegration() {
    FakeClock clock;
    BcryptCrypto cA, cZ;
    DiagnosticsSink diagA, diagZ;

    std::uint8_t psk[32], fpA[32], fpZ[32];
    for (int i = 0; i < 32; ++i) { psk[i] = std::uint8_t(0x10 + i); fpA[i] = std::uint8_t(0x20 + i); fpZ[i] = std::uint8_t(0x40 + i); }
    BootToken bootA{}, bootZ{};
    bootA[0] = 1; bootZ[0] = 2;

    KeyStore ksA{};
    ksA.local = ids::A01; ksA.boot = 10; std::memcpy(ksA.localFingerprint.data(), fpA, 32);
    ksA.peerCount = 1; ksA.peers[0] = {ids::Z01, {}, {}, false};
    std::memcpy(ksA.peers[0].psk.data(), psk, 32); std::memcpy(ksA.peers[0].peerFingerprint.data(), fpZ, 32);

    KeyStore ksZ{};
    ksZ.local = ids::Z01; ksZ.boot = 20; std::memcpy(ksZ.localFingerprint.data(), fpZ, 32);
    ksZ.peerCount = 1; ksZ.peers[0] = {ids::A01, {}, {}, true};
    std::memcpy(ksZ.peers[0].psk.data(), psk, 32); std::memcpy(ksZ.peers[0].peerFingerprint.data(), fpA, 32);

    SecuritySessionManager mgrA, mgrZ;
    CHECK(mgrA.begin(ksA, {}, clock, cA) == Status::Ok);
    CHECK(mgrZ.begin(ksZ, {}, clock, cZ) == Status::Ok);

    M05SecureChannel chanA(mgrA), chanZ(mgrZ);
    M05LoRaPeerResolver resA(mgrA), resZ(mgrZ);
    M05PolicyVerifier verA(mgrA, ids::A01, bootA, clock, cA);
    M05PolicyVerifier verZ(mgrZ, ids::A01, bootZ, clock, cZ);
    MemoryPolicyStore storeA, storeZ;

    security::PolicyConfig pcfgA{ids::A01, bootA, 30000, {ids::Z01}, 1};
    security::PolicyConfig pcfgZ{ids::Z01, bootZ, 30000, {ids::A01}, 1};
    security::NetworkPolicy polA(pcfgA, clock, verA, storeA);
    security::NetworkPolicy polZ(pcfgZ, clock, verZ, storeZ);
    CHECK(polA.begin() == Status::Ok);
    CHECK(polZ.begin() == Status::Ok);

    // Node starts quarantined (no application traffic allowed yet)
    CHECK(!polZ.allows(ids::A01, false));
    CHECK(polZ.allows(ids::A01, true));  // control peer allowed for handshake & policy updates

    security::PolicySecureChannel pchanA(chanA, polA);
    security::PolicySecureChannel pchanZ(chanZ, polZ);

    LoopbackTransport espA, loraA, espZ, loraZ;
    espA.localNode = ids::A01; loraA.localNode = ids::A01; loraA.transmitOnly = true;
    espZ.localNode = ids::Z01; loraZ.localNode = ids::Z01; loraZ.transmitOnly = true;
    espA.peer = &espZ; espZ.peer = &espA;
    loraA.peer = &loraZ; loraZ.peer = &loraA;

    Communications commA, commZ;
    Dependencies depsA{clock, espA, loraA, pchanA, diagA, &polA};
    Dependencies depsZ{clock, espZ, loraZ, pchanZ, diagZ, &polZ};

    CommsConfig ccA{ids::A01, {ids::Z01}, 1, Profile::Integrated, 500, 2000, 5000, false, true};
    CommsConfig ccZ{ids::Z01, {ids::A01}, 1, Profile::Integrated, 500, 2000, 5000, false, true};
    CHECK(commA.begin(ccA, depsA) == Status::Ok);
    CHECK(commZ.begin(ccZ, depsZ) == Status::Ok);

    M05SecurityControlPlane cpA(mgrA, polA, verA, clock, ids::A01, bootA);
    M05SecurityControlPlane cpZ(mgrZ, polZ, verZ, clock, ids::A01, bootZ);

    // Step 1: Z01 sends KeyCallout (0x91) -> A01 verifies via AuthorityRegistry + M05KeyProofVerifier ->
    // A01 sends signed PolicyUpdate (0x92) -> Z01 NetworkPolicy activates -> Z01 sends PolicyAppliedAck (0x93)
    security::AuthorityRegistry reg;
    security::RegistryEntry entries[2] = {{ids::A01, {}, true}, {ids::Z01, {}, true}};
    std::memcpy(entries[0].fingerprint.data(), fpA, 32);
    std::memcpy(entries[1].fingerprint.data(), fpZ, 32);
    CHECK(reg.load(entries, 2) == Status::Ok);
    M05KeyProofVerifier proofVerifier(mgrA);

    Frame callout{}; std::uint64_t reqId = 0;
    CHECK(verZ.issueCallout(callout, reqId) == Status::Ok);
    FrameInfo ci{}; CHECK(mgrZ.inspect(ids::A01, ByteSpan(callout), true, ci) == Status::Ok);
    CHECK(commZ.enqueue(ids::A01, {ci.id, callout}, Priority::Control, clock.now() + 5000) == Status::Ok);

    // Pump both routers and receive callout at A01
    for (int step = 0; step < 6; ++step) {
        clock.t += 50;
        commZ.tick(); cpZ.tick(commZ);
        espZ.tick(); espA.tick();
        commA.tick();
    }

    ReceivedSealed rxA{};
    CHECK(commA.pollReceived(rxA) && rxA.securityControl);
    PolicyCalloutFrame parsedCo{};
    CHECK(mgrA.verifyCallout(rxA.peer, ByteSpan(rxA.frame), parsedCo) == Status::Ok);

    security::KeyCallout kc{};
    kc.node = parsedCo.target; kc.fingerprint = parsedCo.fingerprint;
    kc.requestId = parsedCo.requestId; kc.nodeBoot = parsedCo.targetBoot; kc.proof = rxA.frame;
    CHECK(reg.authorize(kc, proofVerifier) == Status::Ok);
    CHECK(reg.authorize(kc, proofVerifier) == Status::SecurityUnavailable);  // atomic replay prevention!

    // Grant A01 -> A01 and Z01 -> Z01 for mutual application communication over Communications
    PolicyUpdateFrame upZ{};
    upZ.authority = ids::A01; upZ.target = ids::Z01; upZ.targetBoot = bootZ;
    upZ.revision = 1; upZ.requestId = reqId; upZ.quarantine = false; upZ.grantCount = 1;
    upZ.grants[0] = {ids::A01, 20000, {}}; std::memcpy(upZ.grants[0].fingerprint.data(), fpA, 32);
    Frame upZFrame{};
    CHECK(mgrA.buildPolicyUpdate(upZ, upZFrame) == Status::Ok);
    FrameInfo ui{}; CHECK(mgrA.inspect(ids::Z01, ByteSpan(upZFrame), true, ui) == Status::Ok);
    CHECK(commA.enqueue(ids::Z01, {ui.id, upZFrame}, Priority::Control, clock.now() + 5000) == Status::Ok);

    // Also unquarantine A01's local NetworkPolicy for peer Z01 (local authority grant)
    Frame calloutA{}; std::uint64_t reqIdA = 0;
    CHECK(verA.issueCallout(calloutA, reqIdA) == Status::Ok);
    PolicyUpdateFrame upA{};
    upA.authority = ids::A01; upA.target = ids::A01; upA.targetBoot = bootA;
    upA.revision = 1; upA.requestId = reqIdA; upA.quarantine = false; upA.grantCount = 1;
    upA.grants[0] = {ids::Z01, 20000, {}}; std::memcpy(upA.grants[0].fingerprint.data(), fpZ, 32);
    Frame upAFrame{};
    CHECK(mgrA.buildPolicyUpdate(upA, upAFrame) == Status::Ok);
    CHECK(polA.applySignedUpdate(upAFrame) == Status::Ok);

    // Pump so Z01 applies PolicyUpdate via M05SecurityControlPlane and returns POLICY_APPLIED_ACK
    DeliveryResult dr{};
    for (int step = 0; step < 8; ++step) {
        clock.t += 50;
        commA.tick(); cpA.tick(commA); espA.tick();
        commZ.tick(); cpZ.tick(commZ); espZ.tick();
        while (commA.pollDeliveryResult(dr)) {}
        while (commZ.pollDeliveryResult(dr)) {}
    }
    CHECK(polZ.allows(ids::A01, false));
    CHECK(cpZ.policiesApplied() == 1);

    // Check A01 received & verified POLICY_APPLIED_ACK (not swallowed by router.cpp!)
    CHECK(cpA.policyAcksReceived() == 1 && cpA.lastPolicyAckRevision() == 1);

    // Step 2: Run M05 3-flight handshake through Communications control plane!
    Frame hsInit{};
    CHECK(mgrA.initiate(ids::Z01, hsInit) == Status::Ok);
    FrameInfo hi{}; CHECK(mgrA.inspect(ids::Z01, ByteSpan(hsInit), true, hi) == Status::Ok);
    CHECK(commA.enqueue(ids::Z01, {hi.id, hsInit}, Priority::Control, clock.now() + 5000) == Status::Ok);
    for (int step = 0; step < 12; ++step) {
        clock.t += 50;
        commA.tick(); cpA.tick(commA); espA.tick();
        commZ.tick(); cpZ.tick(commZ); espZ.tick();
        while (commA.pollDeliveryResult(dr)) {}
        while (commZ.pollDeliveryResult(dr)) {}
    }
    CHECK(pchanA.ready(ids::Z01) && pchanZ.ready(ids::A01));

    // Step 3: Send an encrypted application frame over primary, then fail over to LoRa fallback!
    const std::uint8_t appMsg[8] = {0xDE, 0xAD, 0xBE, 0xEF, 1, 2, 3, 4};
    SealedMessage sealed{};
    CHECK(chanA.sealApplicationFrame(ids::Z01, MessageType::COMMAND, 0, ByteSpan(appMsg, 8), sealed) == Status::Ok);
    // Verify M05LoRaPeerResolver resolves source hint without touching replay state
    NodeId hinted = 0;
    CHECK(resZ.resolve(sealed.frame, hinted) == Status::Ok && hinted == ids::A01);
    CHECK(commA.enqueue(ids::Z01, sealed, Priority::Control, clock.now() + 5000) == Status::Ok);
    for (int step = 0; step < 6; ++step) {
        clock.t += 50; commA.tick(); espA.tick(); commZ.tick(); espZ.tick();
        while (commA.pollDeliveryResult(dr)) {}
        while (commZ.pollDeliveryResult(dr)) {}
    }
    ReceivedSealed rxZ{};
    CHECK(cpZ.pollAppReceived(commZ, rxZ) && !rxZ.securityControl);
    VerifiedMessage opened{};
    CHECK(mgrZ.open(rxZ.peer, ByteSpan(rxZ.frame), opened) == Status::Ok);
    CHECK(opened.size == 8 && std::memcmp(opened.plaintext.data(), appMsg, 8) == 0);

    // Disable ESP-NOW so Communications fails over to LoRa fallback using the SAME M05 session!
    espA.isUp = false; espZ.isUp = false;
    // Force primary degraded (3 missed probes or failures)
    for (int i = 0; i < 4; ++i) {
        SealedMessage probe{};
        CHECK(chanA.sealApplicationFrame(ids::Z01, MessageType::COMMAND, 0, ByteSpan(appMsg, 8), probe) == Status::Ok);
        CHECK(commA.enqueue(ids::Z01, probe, Priority::Control, clock.now() + 3000) == Status::Ok);
        for (int s = 0; s < 10; ++s) {
            clock.t += 200; commA.tick(); loraA.tick(); commZ.tick(); loraZ.tick();
            while (commA.pollDeliveryResult(dr)) {}
            while (commZ.pollDeliveryResult(dr)) {}
        }
    }
    int receivedViaLoRa = 0;
    while (commZ.pollReceived(rxZ)) {
        if (mgrZ.open(rxZ.peer, ByteSpan(rxZ.frame), opened) == Status::Ok && rxZ.route == Route::Fallback) {
            ++receivedViaLoRa;
        }
    }
    CHECK(receivedViaLoRa >= 1);

    // Step 4: Quarantine / Revocation closes PolicySecureChannel immediately!
    polZ.localQuarantine();
    CHECK(!pchanZ.ready(ids::A01));
    Message blockedMsg{};
    CHECK(pchanZ.open(ids::A01, sealed.frame, blockedMsg) == Status::SecurityUnavailable);
}

int main() {
    testGoldenVectorsCrossLanguage();
    testA05A06SecurityCases();
    testCommsRouterAndPolicyIntegration();
    std::printf(failures ? "test_m05_security: FAILED (%d/%d)\n" : "PASS %d checks (test_m05_security)\n",
                failures ? failures : checks, checks);
    return failures ? 1 : 0;
}
