#include "home/discovery.hpp"
#include "home/security.hpp"
#include <cstdio>
#include <cstring>

using namespace home;
using namespace home::m05;
using namespace home::discovery;

static int failures = 0;
static int checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

static MacAddr makeMac(std::uint16_t id) {
    return MacAddr{0x02, 0x52, 0x00, 0x00, std::uint8_t((id >> 8) & 0xFFu), std::uint8_t(id & 0xFFu)};
}

static void testKeyBankAndPeerCeilings() {
    KeyBank bank;
    for (std::size_t i = 0; i < kMaxKeyBankEntries; ++i) {
        const NodeId nid = NodeId(101 + i);
        const DeviceKey8 key = DeviceKey8(1 + i);
        CHECK(bank.add(nid, key, makeMac(nid), true) == Status::Ok);
    }
    CHECK(bank.count() == kMaxKeyBankEntries);
    // 17th entry hits embedded kMaxKeyBankEntries (16) ceiling fail-closed.
    CHECK(bank.add(200, 99, makeMac(200), true) == Status::Full);
    CHECK(bank.count() == kMaxKeyBankEntries);

    SecuritySessionManager gk;
    KeyStore gkKeys{};
    gkKeys.local = ids::G01;
    gkKeys.boot = 1001;
    gkKeys.localKey = 255;
    gkKeys.localMac = makeMac(ids::G01);
    gkKeys.isGatekeeper = true;
    gkKeys.peerCount = 0;
    CHECK(gk.begin(gkKeys) == Status::Ok);

    // First kPeersMax (6) provisioned nodes join and exchange encrypted data.
    for (std::size_t i = 0; i < kPeersMax; ++i) {
        const NodeId nid = NodeId(101 + i);
        const DeviceKey8 key = DeviceKey8(1 + i);
        SecuritySessionManager node;
        KeyStore nk{};
        nk.local = nid;
        nk.boot = BootId(2000 + i);
        nk.localKey = key;
        nk.localMac = makeMac(nid);
        nk.peers[0] = {ids::G01, key, gkKeys.localMac, false};
        nk.peerCount = 1;
        CHECK(node.begin(nk) == Status::Ok);

        Frame req{}, resp{};
        bool allowed = false;
        NodeId joined = 0;
        CHECK(node.buildJoinRequest(ids::G01, req) == Status::Ok);
        CHECK(gk.handleJoinRequest(bank, ByteSpan(req.bytes.data(), req.size), resp, allowed, joined) == Status::Ok);
        CHECK(allowed && joined == nid);
        bool nodeAllowed = false;
        CHECK(node.consumeJoinResponse(ids::G01, ByteSpan(resp.bytes.data(), resp.size), nodeAllowed) == Status::Ok);
        CHECK(nodeAllowed);

        const std::uint8_t msg[4] = {'T', 'E', 'M', 'P'};
        Frame sealed{};
        VerifiedMessage opened{};
        CHECK(node.seal(ids::G01, MessageType::TELEMETRY, 0, ByteSpan(msg, sizeof(msg)), sealed) == Status::Ok);
        CHECK(gk.open(nid, ByteSpan(sealed.bytes.data(), sealed.size), opened) == Status::Ok);
        CHECK(opened.size == 4 && std::memcmp(opened.plaintext.data(), msg, 4) == 0);
    }

    // 7th valid KeyBank node exceeds kPeersMax (6) and is rejected fail-closed.
    const NodeId nid7 = NodeId(101 + kPeersMax);
    const DeviceKey8 key7 = DeviceKey8(1 + kPeersMax);
    SecuritySessionManager node7;
    KeyStore nk7{};
    nk7.local = nid7;
    nk7.boot = 2099;
    nk7.localKey = key7;
    nk7.localMac = makeMac(nid7);
    nk7.peers[0] = {ids::G01, key7, gkKeys.localMac, false};
    nk7.peerCount = 1;
    CHECK(node7.begin(nk7) == Status::Ok);

    Frame req7{}, resp7{};
    bool allowed7 = true;
    NodeId outNode7 = 0;
    CHECK(node7.buildJoinRequest(ids::G01, req7) == Status::Ok);
    CHECK(gk.handleJoinRequest(bank, ByteSpan(req7.bytes.data(), req7.size), resp7, allowed7, outNode7) == Status::Ok);
    CHECK(!allowed7 && outNode7 == nid7);
    bool node7Allowed = true;
    CHECK(node7.consumeJoinResponse(ids::G01, ByteSpan(resp7.bytes.data(), resp7.size), node7Allowed) == Status::Ok);
    CHECK(!node7Allowed);
}

static void testDiscoveryPoolCeiling() {
    BcryptCrypto crypto;
    DiscoveryService src, gw;
    CHECK(src.begin({ids::N01, 5000, 30000}, crypto) == Status::Ok);
    CHECK(gw.begin({ids::G01, 5000, 30000}, crypto) == Status::Ok);

    ParsedDescriptor d{};
    d.schemaVersion = 1;
    d.nodeId = ids::N01;
    d.bootId = 3;
    d.descriptorRevision = 1;
    std::strcpy(d.firmwareVersion.data(), "v4.0-scale");
    std::strcpy(d.configHash.data(), "cfg_hash_scale_test");
    std::strcpy(d.roomId.data(), "room_scale");
    std::strcpy(d.label.data(), "Scale Probe Node");
    auto& r = d.resources[d.resourceCount++];
    r.resourceId = makeResourceId(ids::N01, 1);
    std::strcpy(r.providerId.data(), "N01");
    r.kind = ResourceKindId::Light;
    std::strcpy(r.kindName.data(), "light");
    std::strcpy(r.label.data(), "Room Light");
    std::strcpy(r.description.data(), "Bounded discovery fragmentation ceiling probe");
    std::strcpy(r.unit.data(), "%");
    r.scale = 1; r.minValue = 0; r.maxValue = 100;
    r.access = AccessMode::ReadWrite; r.actionsMask = kActionMask(Action::SET);
    r.quality = Quality::VALID;

    CHECK(src.setLocalDescriptor(d) == Status::Ok);
    std::array<FragmentPayload, kMaxFragments> frags{};
    std::size_t fCount = 0;
    CHECK(src.fragmentLocalDescriptor(frags, fCount) == Status::Ok);
    CHECK(fCount >= 2);

    // Hold both slots of kGlobalPoolCapacity (2) with partial multi-fragment transfers.
    bool done = false;
    CHECK(gw.receiveFragment(ids::N01, Route::Primary, ByteSpan(frags[0].bytes.data(), frags[0].size), 1000, done) == Status::Ok);
    CHECK(!done);
    CHECK(gw.receiveFragment(ids::Z01, Route::Primary, ByteSpan(frags[0].bytes.data(), frags[0].size), 1000, done) == Status::Ok);
    CHECK(!done);
    CHECK(gw.receiveFragment(ids::S01, Route::Primary, ByteSpan(frags[0].bytes.data(), frags[0].size), 1000, done) == Status::Busy);
    CHECK(gw.diagnostics().poolExhausted == 1);

    // Completing N01 frees one reassembly slot so S01 can proceed immediately.
    for (std::size_t i = 1; i < fCount; ++i) {
        CHECK(gw.receiveFragment(ids::N01, Route::Primary, ByteSpan(frags[i].bytes.data(), frags[i].size), 1050, done) == Status::Ok);
    }
    CHECK(done);
    CHECK(gw.receiveFragment(ids::S01, Route::Primary, ByteSpan(frags[0].bytes.data(), frags[0].size), 1100, done) == Status::Ok);
}

static void testDirectPeerToPeerNoGatekeeper() {
    // Proves direct ESP32 <-> ESP32 M05 encryption works with zero Gatekeeper involvement.
    constexpr DeviceKey8 kPairKey = 0x5A;
    SecuritySessionManager roomA, roomB;
    KeyStore ka{}, kb{};
    ka.local = ids::N01;
    ka.boot = 10;
    ka.localKey = 0x11;
    ka.localMac = makeMac(ids::N01);
    ka.isGatekeeper = false;
    ka.peers[0] = {ids::Z01, kPairKey, makeMac(ids::Z01), true};
    ka.peerCount = 1;

    kb.local = ids::Z01;
    kb.boot = 20;
    kb.localKey = 0x22;
    kb.localMac = makeMac(ids::Z01);
    kb.isGatekeeper = false;
    kb.peers[0] = {ids::N01, kPairKey, makeMac(ids::N01), true};
    kb.peerCount = 1;

    CHECK(roomA.begin(ka) == Status::Ok);
    CHECK(roomB.begin(kb) == Status::Ok);

    const std::uint8_t alert[4] = {'F', 'I', 'R', 'E'};
    Frame sealedAB{};
    VerifiedMessage openedAB{};
    CHECK(roomA.seal(ids::Z01, MessageType::EVENT, 0, ByteSpan(alert, sizeof(alert)), sealedAB) == Status::Ok);
    CHECK(roomB.open(ids::N01, ByteSpan(sealedAB.bytes.data(), sealedAB.size), openedAB) == Status::Ok);
    CHECK(openedAB.source == ids::N01 && openedAB.size == 4 && std::memcmp(openedAB.plaintext.data(), alert, 4) == 0);

    const std::uint8_t reply[4] = {'O', 'P', 'E', 'N'};
    Frame sealedBA{};
    VerifiedMessage openedBA{};
    CHECK(roomB.seal(ids::N01, MessageType::TELEMETRY, 0, ByteSpan(reply, sizeof(reply)), sealedBA) == Status::Ok);
    CHECK(roomA.open(ids::Z01, ByteSpan(sealedBA.bytes.data(), sealedBA.size), openedBA) == Status::Ok);
    CHECK(openedBA.source == ids::Z01 && openedBA.size == 4 && std::memcmp(openedBA.plaintext.data(), reply, 4) == 0);

    // Replay and bit-flip tamper fail closed on direct P2P links too.
    CHECK(roomB.open(ids::N01, ByteSpan(sealedAB.bytes.data(), sealedAB.size), openedAB) != Status::Ok);
    Frame tampered{};
    CHECK(roomA.seal(ids::Z01, MessageType::EVENT, 0, ByteSpan(alert, sizeof(alert)), tampered) == Status::Ok);
    tampered.bytes[tampered.size - 3] ^= 0x55u;
    CHECK(roomB.open(ids::N01, ByteSpan(tampered.bytes.data(), tampered.size), openedAB) != Status::Ok);
}

int main() {
    testKeyBankAndPeerCeilings();
    testDiscoveryPoolCeiling();
    testDirectPeerToPeerNoGatekeeper();
    std::printf("test_m05_scale: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
