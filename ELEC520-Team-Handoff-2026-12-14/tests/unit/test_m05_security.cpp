// Check the expected behaviour of m05 security. Bench margin note from Hayden.
#include "home/airtime_ledger.hpp"
#include "home/comms_security_adapter.hpp"
#include "home/crypto_adapter.hpp"
#include "home/lora.hpp"
#include "home/ra02.hpp"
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
    void report(const char*) override {}
};

struct MemoryReservationStore final : IReservationStore {
    Millis held = 0;
    bool load(Millis& out) override { out = held; return true; }
    bool save(Millis v) override { held = v; return true; }
};

struct LoopbackTransport final : ITransport {
    LoopbackTransport* peer = nullptr;
    NodeId localNode = 0;
    bool isUp = true;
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
            outcomes.push({r.peer, r.id, isUp && peer && peer->isUp, true, false});
        }
    }
    bool pollReceived(RxRecord& r) override { return rx.pop(r); }
    bool pollOutcome(TxOutcome& o) override { return outcomes.pop(o); }
    void shutdown() override { isUp = false; }
    TransportCounters counters() const override { return counts; }
    void cancelPeer(NodeId) override {}
};

struct LoopbackRa02Radio final : IRa02Radio {
    LoopbackRa02Radio* peer = nullptr;
    bool txPending = false, rxPending = false;
    Frame rxBuf{};

    Status begin(const Ra02Pins&, const LoRaConfig&) override { return Status::Ok; }
    Status startReceive() override { return Status::Ok; }
    Status startTransmit(const Frame& f) override {
        if (peer) { peer->rxBuf = f; peer->rxPending = true; }
        txPending = true;
        return Status::Ok;
    }
    Status poll(bool& txDone, bool& rxDone, bool& crcError) override {
        txDone = txPending; rxDone = rxPending; crcError = false;
        txPending = false;
        return Status::Ok;
    }
    Status read(Frame& out) override {
        if (!rxPending) return Status::Empty;
        out = rxBuf; rxPending = false;
        return Status::Ok;
    }
    Status standby() override { return Status::Ok; }
    void shutdown() override {}
};

static bool hexEq(const Frame& f, const char* hex) {
    const std::size_t n = std::strlen(hex);
    if (f.size * 2 != n) return false;
    for (std::size_t i = 0; i < f.size; ++i) {
        char buf[3]{};
        std::snprintf(buf, sizeof(buf), "%02x", f.bytes[i]);
        if (std::memcmp(buf, hex + i * 2, 2) != 0) return false;
    }
    return true;
}

static void pump(Communications& a, Communications& b, FakeClock& clk, int steps, Millis dt = 25) {
    for (int i = 0; i < steps; ++i) {
        clk.t += dt;
        a.tick();
        b.tick();
        for (DeliveryResult dr{}; a.pollDeliveryResult(dr);) {}
        for (DeliveryResult dr{}; b.pollDeliveryResult(dr);) {}
    }
}

static void testKeyBankAndGoldenVectors() {
    KeyBank bank;
    const MacAddr macN01{0x02, 0x00, 0x00, 0x00, 0x00, 0x06};
    const MacAddr macN02{0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x02};
    const MacAddr macRogue{0x02, 0x99, 0x99, 0x99, 0x99, 0x99};
    const MacAddr macZero{};
    const MacAddr macMulticast{0x03, 0x00, 0x00, 0x00, 0x00, 0x01};

    CHECK(bank.add(ids::N01, 0, macN01) == Status::Invalid);
    CHECK(bank.add(ids::N01, 0xA6, macZero) == Status::Invalid);
    CHECK(bank.add(ids::N01, 0xA6, macMulticast) == Status::Invalid);
    CHECK(bank.add(ids::N01, 0xA6, macN01, true) == Status::Ok);
    CHECK(bank.add(ids::N01, 0xB1, macN02) == Status::Invalid);  // duplicate node
    CHECK(bank.add(2, 0xA6, macN02) == Status::Invalid);         // duplicate key
    CHECK(bank.add(2, 0xA1, macN01) == Status::Invalid);         // duplicate MAC
    CHECK(bank.add(2, 0xA1, macN02, true) == Status::Ok);
    CHECK(bank.count() == 2);
    CHECK(bank.verify(ids::N01, 0xA6, macN01));
    CHECK(!bank.verify(ids::N01, 0xA6, macRogue));
    CHECK(!bank.verify(ids::N01, 0xA5, macN01));
    CHECK(bank.block(ids::N01) == Status::Ok);
    CHECK(!bank.verify(ids::N01, 0xA6, macN01));
    CHECK(bank.allow(ids::N01) == Status::Ok);
    CHECK(bank.verify(ids::N01, 0xA6, macN01));

    // Golden JOIN_REQ / JOIN_RESP matching Python + Arduino
    KeyStore gkKs{}; gkKs.local = ids::A01; gkKs.boot = 1; gkKs.localKey = 0x01; gkKs.isGatekeeper = true;
    KeyStore n01Ks{}; n01Ks.local = ids::N01; n01Ks.boot = 1; n01Ks.localKey = 0xA6; n01Ks.localMac = macN01;
    n01Ks.peers[0] = {ids::A01, 0, {}, false}; n01Ks.peerCount = 1;
    KeyStore rogueKs{}; rogueKs.local = ids::N01; rogueKs.boot = 1; rogueKs.localKey = 0xA6; rogueKs.localMac = macRogue;
    rogueKs.peers[0] = {ids::A01, 0, {}, false}; rogueKs.peerCount = 1;

    SecuritySessionManager gk, n01, rogue;
    CHECK(gk.begin(gkKs) == Status::Ok);
    CHECK(n01.begin(n01Ks) == Status::Ok);
    CHECK(rogue.begin(rogueKs) == Status::Ok);

    CHECK(!n01.ready(ids::A01));
    Frame req{}, resp{};
    CHECK(n01.buildJoinRequest(ids::A01, req) == Status::Ok);
    CHECK(hexEq(req, "0194000000060301a602000000000600019fa4"));

    bool allowed = false; NodeId who = 0;
    CHECK(gk.handleJoinRequest(bank, ByteSpan(req), resp, allowed, who) == Status::Ok);
    CHECK(allowed && who == ids::N01);
    CHECK(hexEq(resp, "0195000003010006010001bcf7"));
    CHECK(n01.consumeJoinResponse(ids::A01, ByteSpan(resp), allowed) == Status::Ok);
    CHECK(allowed && n01.ready(ids::A01) && gk.ready(ids::N01));

    // Stolen key + rogue MAC is blocked
    CHECK(rogue.buildJoinRequest(ids::A01, req) == Status::Ok);
    CHECK(gk.handleJoinRequest(bank, ByteSpan(req), resp, allowed, who) == Status::Ok);
    CHECK(!allowed && hexEq(resp, "01950000030100060000018bc7"));
    CHECK(rogue.consumeJoinResponse(ids::A01, ByteSpan(resp), allowed) == Status::Ok);
    CHECK(!allowed && !rogue.ready(ids::A01) && !gk.ready(ids::N01));

    // LoRa Node 2 -> Gatekeeper "NODE_2_OK" golden vector
    KeyStore lGkKs{}; lGkKs.local = 1; lGkKs.boot = 1; lGkKs.localKey = 0x01; lGkKs.isGatekeeper = true;
    lGkKs.peers[0] = {2, 0xA1, macN02, true}; lGkKs.peerCount = 1;
    KeyStore lN2Ks{}; lN2Ks.local = 2; lN2Ks.boot = 1; lN2Ks.localKey = 0xA1;
    lN2Ks.peers[0] = {1, 0, {}, true}; lN2Ks.peerCount = 1;
    SecuritySessionManager lGk, lN2;
    CHECK(lGk.begin(lGkKs) == Status::Ok);
    CHECK(lN2.begin(lN2Ks) == Status::Ok);
    const char* ascii = "NODE_2_OK";
    Frame lf{};
    CHECK(lN2.seal(1, MessageType::HEARTBEAT, 0, ByteSpan(reinterpret_cast<const std::uint8_t*>(ascii), 9), lf) == Status::Ok);
    CHECK(hexEq(lf, "010100000002000100010009eeeee6e6fb97f9e8e3ce0d"));
    VerifiedMessage vm{};
    CHECK(lGk.open(2, ByteSpan(lf), vm) == Status::Ok);
    CHECK(vm.size == 9 && std::memcmp(vm.plaintext.data(), ascii, 9) == 0);
}

static void testReplayTamperIsolationAndAuthorise() {
    KeyStore ksA{}; ksA.local = ids::A01; ksA.boot = 1; ksA.localKey = 0x01; ksA.isGatekeeper = true;
    ksA.peers[0] = {ids::Z01, 0x5A, {}, true};
    ksA.peers[1] = {ids::Z02, 0x7B, {}, true};
    ksA.peerCount = 2;
    KeyStore ksZ1{}; ksZ1.local = ids::Z01; ksZ1.boot = 1; ksZ1.localKey = 0x5A;
    ksZ1.peers[0] = {ids::A01, 0, {}, true}; ksZ1.peerCount = 1;

    SecuritySessionManager a, z1;
    CHECK(a.begin(ksA) == Status::Ok);
    CHECK(z1.begin(ksZ1) == Status::Ok);

    Frame f1{}, f2{}, f3{};
    const std::uint8_t p1[3]{1, 2, 3}, p2[3]{4, 5, 6}, p3[3]{7, 8, 9};
    CHECK(a.seal(ids::Z01, MessageType::TELEMETRY, 0, ByteSpan(p1, 3), f1) == Status::Ok);
    CHECK(a.seal(ids::Z01, MessageType::TELEMETRY, 0, ByteSpan(p2, 3), f2) == Status::Ok);
    CHECK(a.seal(ids::Z01, MessageType::TELEMETRY, 0, ByteSpan(p3, 3), f3) == Status::Ok);

    // Tampered frame rejected BEFORE replay commit -> original valid f2 still accepted
    Frame bad = f2; bad.bytes[12] ^= 0x01;
    VerifiedMessage vm{};
    CHECK(z1.open(ids::A01, ByteSpan(bad), vm) == Status::SecurityUnavailable);
    CHECK(z1.open(ids::A01, ByteSpan(f3), vm) == Status::Ok);
    CHECK(z1.open(ids::A01, ByteSpan(f2), vm) == Status::Ok);  // out-of-order inside 64 window
    CHECK(z1.open(ids::A01, ByteSpan(f2), vm) == Status::SecurityUnavailable);  // replay rejected
    CHECK(z1.open(ids::A01, ByteSpan(f1), vm) == Status::Ok);
    const AuthContext validAuth = vm.auth;

    // Key isolation: frame sealed for Z02 fails to decrypt on Z01
    Frame wrongKey{};
    CHECK(a.seal(ids::Z02, MessageType::TELEMETRY, 0, ByteSpan(p1, 3), wrongKey) == Status::Ok);
    CHECK(z1.open(ids::A01, ByteSpan(wrongKey), vm) == Status::SecurityUnavailable);

    // authorise() enforces local resource ownership & active session
    CHECK(z1.authorise(validAuth, makeResourceId(ids::Z01, ids::kLight), Action::SET));
    CHECK(!z1.authorise(validAuth, makeResourceId(ids::Z02, ids::kLight), Action::SET));
    z1.blockPeer(ids::A01);
    CHECK(!z1.authorise(validAuth, makeResourceId(ids::Z01, ids::kLight), Action::SET));

    // Counter exhaustion fails closed
    z1.invalidateAllSessions();
    CHECK(a.begin(ksA, 2) == Status::Ok);
    CHECK(a.seal(ids::Z01, MessageType::HEARTBEAT, 0, ByteSpan(p1, 3), f1) == Status::Ok);
    CHECK(a.seal(ids::Z01, MessageType::HEARTBEAT, 0, ByteSpan(p1, 3), f1) == Status::Ok);
    CHECK(a.seal(ids::Z01, MessageType::HEARTBEAT, 0, ByteSpan(p1, 3), f1) == Status::SecurityUnavailable);
    CHECK(!a.ready(ids::Z01));
}

static void testCommsEspNowAndLoRaIntegration() {
    FakeClock clock;
    DiagnosticsSink diag;

    const MacAddr macN01{0x02, 0x00, 0x00, 0x00, 0x00, 0x06};
    const MacAddr macRogue{0x02, 0x99, 0x99, 0x99, 0x99, 0x99};
    KeyBank bank;
    CHECK(bank.add(ids::N01, 0xA6, macN01, true) == Status::Ok);

    // Primary loopback (ESP-NOW stand-in) + Real LoRaTransport/Ra02Driver/M05LoRaPeerResolver
    LoopbackTransport espA, espN;
    espA.localNode = ids::A01; espN.localNode = ids::N01;
    espA.peer = &espN; espN.peer = &espA;

    KeyStore ksA{}; ksA.local = ids::A01; ksA.boot = 1; ksA.localKey = 0x01; ksA.isGatekeeper = true;
    KeyStore ksN{}; ksN.local = ids::N01; ksN.boot = 1; ksN.localKey = 0xA6; ksN.localMac = macN01;
    ksN.peers[0] = {ids::A01, 0, {}, false}; ksN.peerCount = 1;

    SecuritySessionManager mgrA, mgrN;
    CHECK(mgrA.begin(ksA) == Status::Ok);
    CHECK(mgrN.begin(ksN) == Status::Ok);

    M05SecureChannel chanA(mgrA), chanN(mgrN);
    M05AdmissionPolicy admA(mgrA), admN(mgrN);
    M05SecurityControlPlane ctrlA(mgrA, clock, ids::A01, &bank);
    M05SecurityControlPlane ctrlN(mgrN, clock, ids::A01);
    M05LoRaPeerResolver resA(mgrA), resN(mgrN);

    LoopbackRa02Radio radioA, radioN;
    radioA.peer = &radioN; radioN.peer = &radioA;
    const Ra02Pins pins{1, 2, 3, 4, 5};
    Ra02Driver drvA({pins, {ids::N01}, 1, 100}, clock, radioA, resA);
    Ra02Driver drvN({pins, {ids::A01}, 1, 100}, clock, radioN, resN);
    MemoryReservationStore storeA, storeN;
    ConservativeAirtimeLedger ledA(clock, storeA), ledN(clock, storeN);
    LoRaConfig loraCfg{true, 433500000, 433050000, 434790000, 125000, 7, 1, 8, true, true, false, 10, 10, 1000000, 3000};
    LoRaTransport loraA(loraCfg, clock, &drvA, &ledA), loraN(loraCfg, clock, &drvN, &ledN);

    Communications commsA, commsN;
    Dependencies depsA{clock, espA, loraA, chanA, diag, &admA};
    Dependencies depsN{clock, espN, loraN, chanN, diag, &admN};
    CHECK(commsA.begin({ids::A01, {ids::N01}, 1, Profile::Integrated, 500, 3000, 5000, false, true}, depsA) == Status::Ok);
    CHECK(commsN.begin({ids::N01, {ids::A01}, 1, Profile::Integrated, 500, 3000, 5000, false, true}, depsN) == Status::Ok);

    // 1. Before joining, unverified N01 cannot send application frames
    const std::uint8_t msg[5]{'H', 'E', 'L', 'L', 'O'};
    SealedMessage blockedApp{};
    CHECK(chanN.sealApplicationFrame(ids::A01, MessageType::TELEMETRY, 0, ByteSpan(msg, 5), blockedApp) == Status::SecurityUnavailable);

    // 2. Rogue JOIN_REQ (stolen N01 key, wrong MAC) -> Gatekeeper replies BLOCK, N01 stays unready
    KeyStore ksRogue = ksN; ksRogue.localMac = macRogue;
    SecuritySessionManager mgrRogue;
    CHECK(mgrRogue.begin(ksRogue) == Status::Ok);
    Frame rogueReq{};
    CHECK(mgrRogue.buildJoinRequest(ids::A01, rogueReq) == Status::Ok);
    CHECK(espN.rx.push({ids::N01, rogueReq}));
    commsA.tick();
    ctrlA.tick(commsA);
    CHECK(!mgrA.ready(ids::N01));
    for (DeliveryResult dr{}; commsA.pollDeliveryResult(dr);) {}
    // Drain Gatekeeper's BLOCK reply off espN so legitimate N01 starts clean
    RxRecord drop{};
    for (int i = 0; i < 4; ++i) { clock.t += 20; commsA.tick(); while (espN.rx.pop(drop)) {} }

    // 3. Legitimate N01 sends JOIN_REQ -> Gatekeeper verifies KeyBank -> JOIN_RESP(ALLOW)
    CHECK(ctrlN.requestJoin(commsN, clock.now() + 5000) == Status::Ok);
    for (int i = 0; i < 10 && !ctrlN.joinAllowed(); ++i) {
        clock.t += 25;
        commsN.tick(); ctrlN.tick(commsN);
        commsA.tick(); ctrlA.tick(commsA);
        for (DeliveryResult dr{}; commsA.pollDeliveryResult(dr);) {}
        for (DeliveryResult dr{}; commsN.pollDeliveryResult(dr);) {}
    }
    CHECK(ctrlN.joinAllowed() && mgrN.ready(ids::A01) && mgrA.ready(ids::N01));

    // 4. Encrypted application exchange over ESP-NOW primary
    SealedMessage appMsg{};
    CHECK(chanN.sealApplicationFrame(ids::A01, MessageType::TELEMETRY, kFlagExpectsAck, ByteSpan(msg, 5), appMsg) == Status::Ok);
    CHECK(commsN.enqueue(ids::A01, appMsg, Priority::Event, clock.now() + 4000) == Status::Ok);
    pump(commsA, commsN, clock, 3);
    ctrlA.tick(commsA);
    ReceivedSealed rxApp{};
    CHECK(ctrlA.pollAppReceived(commsA, rxApp) && rxApp.route == Route::Primary);
    VerifiedMessage opened{};
    CHECK(mgrA.open(rxApp.peer, ByteSpan(rxApp.frame), opened) == Status::Ok);
    CHECK(opened.size == 5 && std::memcmp(opened.plaintext.data(), msg, 5) == 0);

    // Send authenticated router ACK back from Gatekeeper
    std::uint8_t ackBytes[4]{}; wire::put32(ackBytes, appMsg.id);
    SealedMessage ackMsg{};
    CHECK(chanA.sealApplicationFrame(ids::N01, MessageType::HEARTBEAT, kFlagRouterAck, ByteSpan(ackBytes, 4), ackMsg) == Status::Ok);
    CHECK(commsA.enqueue(ids::N01, ackMsg, Priority::Event, clock.now() + 4000) == Status::Ok);
    bool gotAuthAck = false;
    for (int i = 0; i < 6; ++i) {
        clock.t += 25;
        commsA.tick(); commsN.tick();
        for (DeliveryResult dr{}; commsN.pollDeliveryResult(dr);) {
            if (dr.id == appMsg.id && dr.status == Status::Ok && dr.evidence == DeliveryEvidence::AuthenticatedAcknowledgement) {
                gotAuthAck = true;
            }
        }
        for (DeliveryResult dr{}; commsA.pollDeliveryResult(dr);) {}
    }
    CHECK(gotAuthAck);

    // 5. Primary ESP-NOW fails -> router fails over to LoRa (Ra02Driver + M05LoRaPeerResolver)
    espN.isUp = false;
    for (int i = 0; i < 4; ++i) {
        SealedMessage probe{};
        CHECK(chanN.sealApplicationFrame(ids::A01, MessageType::EVENT, 0, ByteSpan(msg, 5), probe) == Status::Ok);
        CHECK(commsN.enqueue(ids::A01, probe, Priority::Event, clock.now() + 400) == Status::Ok);
        clock.t += 600;
        commsN.tick(); commsA.tick();
        for (DeliveryResult dr{}; commsN.pollDeliveryResult(dr);) {}
        for (DeliveryResult dr{}; commsA.pollDeliveryResult(dr);) {}
    }
    SealedMessage loraMsg{};
    CHECK(chanN.sealApplicationFrame(ids::A01, MessageType::TELEMETRY, 0, ByteSpan(msg, 5), loraMsg) == Status::Ok);
    CHECK(commsN.enqueue(ids::A01, loraMsg, Priority::Event, clock.now() + 4000) == Status::Ok);
    pump(commsA, commsN, clock, 6, 50);
    ctrlA.tick(commsA);
    CHECK(ctrlA.pollAppReceived(commsA, rxApp) && rxApp.route == Route::Fallback);
    CHECK(mgrA.open(rxApp.peer, ByteSpan(rxApp.frame), opened) == Status::Ok);

    // 6. Blocking N01 on Gatekeeper immediately rejects both TX and RX for N01 in Communications
    const auto rejBefore = commsA.getStatistics().securityRejected;
    const auto dropBefore = commsA.getStatistics().dropped;
    mgrA.blockPeer(ids::N01);
    commsA.tick();
    CHECK(chanA.sealApplicationFrame(ids::N01, MessageType::TELEMETRY, 0, ByteSpan(msg, 5), loraMsg) == Status::SecurityUnavailable);
    CHECK(chanN.sealApplicationFrame(ids::A01, MessageType::TELEMETRY, 0, ByteSpan(msg, 5), loraMsg) == Status::Ok);
    CHECK(commsN.enqueue(ids::A01, loraMsg, Priority::Event, clock.now() + 4000) == Status::Ok);
    pump(commsA, commsN, clock, 4, 50);
    ctrlA.tick(commsA);
    CHECK(!ctrlA.pollAppReceived(commsA, rxApp));
    const auto after = commsA.getStatistics();
    CHECK(after.dropped > dropBefore || after.securityRejected > rejBefore);
}

int main() {
    testKeyBankAndGoldenVectors();
    testReplayTamperIsolationAndAuthorise();
    testCommsEspNowAndLoRaIntegration();
    std::printf("PASS %d checks (test_m05_security)\n", checks);
    return failures ? 1 : 0;
}
