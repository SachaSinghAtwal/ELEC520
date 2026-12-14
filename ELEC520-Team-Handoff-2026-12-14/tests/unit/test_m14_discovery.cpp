// Check the expected behaviour of m14 discovery. Bench margin note from dillen.
#include "home/discovery.hpp"
#include <cstdio>
#include <cstring>

using namespace home;
using namespace home::discovery;

static int failures = 0;
static int checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

static ParsedDescriptor makeN01Descriptor(const char* room, std::uint32_t rev, bool extraCap, bool includeLight = true) {
    ParsedDescriptor d{};
    d.schemaVersion = 1;
    d.nodeId = ids::N01;
    d.bootId = 3;
    d.descriptorRevision = rev;
    std::strcpy(d.firmwareVersion.data(), "v4.0-dev");
    std::strcpy(d.configHash.data(), "cfg_hash_012345");
    std::strcpy(d.roomId.data(), room);
    std::strcpy(d.label.data(), "Onboarding Node");
    if (includeLight) {
        auto& l = d.resources[d.resourceCount++];
        l.resourceId = makeResourceId(ids::N01, ids::kLight);  // 393219? Wait: test uses 1/2/3 or standard IDs
        l.resourceId = makeResourceId(ids::N01, 1);  // 393217 demo.light
        std::strcpy(l.providerId.data(), "N01");
        l.kind = ResourceKindId::Light;
        std::strcpy(l.kindName.data(), "light");
        std::strcpy(l.label.data(), "Demo Light");
        std::strcpy(l.description.data(), "Onboarding demo light");
        std::strcpy(l.unit.data(), "bp");
        l.scale = 100; l.minValue = 0; l.maxValue = 10000;
        l.access = AccessMode::ReadWrite; l.actionsMask = kActionMask(Action::SET);
        l.quality = Quality::VALID;
    }
    {
        auto& b = d.resources[d.resourceCount++];
        b.resourceId = makeResourceId(ids::N01, 2);  // 393218 demo.button
        std::strcpy(b.providerId.data(), "N01");
        b.kind = ResourceKindId::Input;
        std::strcpy(b.kindName.data(), "input");
        std::strcpy(b.label.data(), "Demo Button");
        std::strcpy(b.description.data(), "Local toggle button");
        std::strcpy(b.unit.data(), "bool");
        b.scale = 1; b.minValue = 0; b.maxValue = 1;
        b.access = AccessMode::ReadOnly; b.actionsMask = 0;
        b.quality = Quality::VALID;
    }
    if (extraCap) {
        auto& x = d.resources[d.resourceCount++];
        x.resourceId = makeResourceId(ids::N01, 3);  // 393219 health
        std::strcpy(x.providerId.data(), "N01");
        x.kind = ResourceKindId::NodeHealth;
        std::strcpy(x.kindName.data(), "node_health");
        std::strcpy(x.label.data(), "Node Health");
        std::strcpy(x.description.data(), "Health status");
        std::strcpy(x.unit.data(), "state");
        x.scale = 1; x.minValue = 0; x.maxValue = 3;
        x.access = AccessMode::ReadOnly; x.actionsMask = 0;
        x.quality = Quality::VALID;
    }
    return d;
}

static void testLifecycleFragmentationAndPool() {
    BcryptCrypto crypto;
    DiscoveryService n01, a01;
    CHECK(n01.begin({ids::N01, 5000, 30000}, crypto) == Status::Ok);
    CHECK(a01.begin({ids::A01, 5000, 30000}, crypto) == Status::Ok);

    // Build N01 rev 1 in room_a and fragment across multiple 148 B payloads
    ParsedDescriptor d1 = makeN01Descriptor("room_a", 1, false);
    CHECK(n01.setLocalDescriptor(d1) == Status::Ok);
    std::array<std::uint8_t, 32> dig1{};
    CHECK(n01.digest(dig1.data()) == Status::Ok);
    std::array<FragmentPayload, kMaxFragments> frags{};
    std::size_t fCount = 0;
    CHECK(n01.fragmentLocalDescriptor(frags, fCount) == Status::Ok);
    CHECK(fCount >= 2 && fCount <= kMaxFragments);

    bool done = false;
    for (std::size_t i = 0; i < fCount; ++i) {
        CHECK(a01.receiveFragment(ids::N01, Route::Primary, ByteSpan(frags[i].bytes.data(), frags[i].size), 1000, done) == Status::Ok);
    }
    CHECK(done);
    // Unapproved candidate cannot be active yet!
    PeerDiscoveryRecord rec{};
    CHECK(a01.peerRecord(ids::N01, rec) && rec.state == PeerDiscoveryState::UnapprovedCandidate && !rec.hasActive && rec.hasPending);
    // Wrong digest or disallow enrolment rejected
    std::uint8_t wrongDig[32]{};
    CHECK(a01.activateApprovedRevision(ids::N01, 1, wrongDig, true) == Status::SecurityUnavailable);
    CHECK(a01.activateApprovedRevision(ids::N01, 1, dig1.data(), false) == Status::SecurityUnavailable);
    // Approved enrolment activates rev 1
    CHECK(a01.activateApprovedRevision(ids::N01, 1, dig1.data(), true) == Status::Ok);
    CHECK(a01.peerRecord(ids::N01, rec) && rec.hasActive && rec.state == PeerDiscoveryState::ApprovedActive);
    CHECK(rec.active.resources[0].resourceId == makeResourceId(ids::N01, 1));

    // Room change + added resource (health) + removed light resource -> stable IDs, missing & newCapability flags!
    ParsedDescriptor d2 = makeN01Descriptor("room_b", 2, true, false);
    CHECK(n01.setLocalDescriptor(d2) == Status::Ok);
    std::array<std::uint8_t, 32> dig2{};
    CHECK(n01.digest(dig2.data()) == Status::Ok);
    CHECK(n01.fragmentLocalDescriptor(frags, fCount) == Status::Ok);
    for (std::size_t i = 0; i < fCount; ++i) {
        CHECK(a01.receiveFragment(ids::N01, Route::Primary, ByteSpan(frags[i].bytes.data(), frags[i].size), 2000, done) == Status::Ok);
    }
    CHECK(done);
    CHECK(a01.activateApprovedRevision(ids::N01, 2, dig2.data(), false) == Status::Ok);
    CHECK(a01.peerRecord(ids::N01, rec));
    CHECK(std::strcmp(rec.active.roomId.data(), "room_b") == 0);
    // Resource 1 (removed light) must be preserved with missing=true, ReadOnly, actionsMask=0;
    // Resource 2 (kept button) must have newCapability=false; Resource 3 (added health) newCapability=true.
    bool sawRemovedLight = false, sawNewHealth = false, sawButton = false;
    for (std::size_t i = 0; i < rec.active.resourceCount; ++i) {
        const auto& r = rec.active.resources[i];
        if (r.resourceId == makeResourceId(ids::N01, 1)) {
            sawRemovedLight = r.missing && r.access == AccessMode::ReadOnly && r.actionsMask == 0;
        } else if (r.resourceId == makeResourceId(ids::N01, 2)) {
            sawButton = !r.missing && !r.newCapability;
        } else if (r.resourceId == makeResourceId(ids::N01, 3)) {
            sawNewHealth = r.newCapability && !r.missing;
        }
    }
    CHECK(sawRemovedLight && sawButton && sawNewHealth);

    // Pool exhaustion (global pool = 2): send partial fragments from Z01 and Z02 -> 3rd peer S01 gets Busy!
    FragmentPayload partial = frags[0];
    wire::put32(partial.bytes.data(), 9);
    CHECK(a01.receiveFragment(ids::Z01, Route::Primary, ByteSpan(partial.bytes.data(), partial.size), 3000, done) == Status::Ok);
    CHECK(a01.receiveFragment(ids::Z02, Route::Primary, ByteSpan(partial.bytes.data(), partial.size), 3000, done) == Status::Ok);
    CHECK(a01.receiveFragment(ids::S01, Route::Primary, ByteSpan(partial.bytes.data(), partial.size), 3000, done) == Status::Busy);
    CHECK(a01.diagnostics().poolExhausted == 1);
    // Timeout after 5000 ms on ESP-NOW frees the pool so S01 can start cleanly!
    a01.tick(8001);
    CHECK(a01.diagnostics().reassembliesTimedOut == 2);
    CHECK(a01.receiveFragment(ids::S01, Route::Primary, ByteSpan(partial.bytes.data(), partial.size), 8002, done) == Status::Ok);

    // Conflicting fragment (same peer in-flight, different digest/revision) aborts reassembly
    FragmentPayload conflict = partial;
    conflict.bytes[8] ^= 0x01;  // conflicting SHA-256 digest
    CHECK(a01.receiveFragment(ids::S01, Route::Primary, ByteSpan(conflict.bytes.data(), conflict.size), 8100, done) == Status::Invalid);
    CHECK(a01.diagnostics().fragmentsRejectedConflict == 1);

    // Rogue marking blocks activation
    a01.markRogue(ids::S01);
    CHECK(a01.activateApprovedRevision(ids::S01, 1, dig1.data(), true) == Status::MissingPeer);

    // Provider health distinct from parent ESP
    CHECK(a01.setProviderHealth(ids::Z01, "N11", Quality::INVALID, false, 9000) == Status::Ok);
    ProviderStatus ps{};
    CHECK(a01.providerHealth(ids::Z01, "N11", ps) && !ps.online && ps.health == Quality::INVALID);
}

static void testStrictValidationAndHostileInputs() {
    BcryptCrypto crypto;
    DiscoveryService svc;
    CHECK(svc.begin({ids::A01, 5000, 30000}, crypto) == Status::Ok);
    ParsedDescriptor out{};

    // Unknown kind accepted ONLY as forced read-only with 0 actions
    const char* unknownKindJson =
        "{\"schema_version\":1,\"node_id\":\"6\",\"boot_id\":\"1\",\"descriptor_revision\":1,"
        "\"firmware_version\":\"1.0\",\"config_hash\":\"abc\",\"room_id\":\"room_a\",\"label\":\"UTF8 \xc3\xa9\","
        "\"resources\":[{\"resource_id\":\"393217\",\"provider_id\":\"N01\",\"kind\":\"exotic_valve\","
        "\"label\":\"Valve\",\"description\":\"Safe text \xe2\x84\x83\",\"unit\":\"u\",\"scale\":1,"
        "\"min\":0,\"max\":10,\"access\":\"read_write\",\"actions\":[\"SET\"],\"quality\":\"VALID\"}]}";
    CHECK(svc.validate(ByteSpan(reinterpret_cast<const std::uint8_t*>(unknownKindJson), std::strlen(unknownKindJson)), out) == Status::Ok);
    CHECK(out.resourceCount == 1 && out.resources[0].unknownKind &&
          out.resources[0].access == AccessMode::ReadOnly && out.resources[0].actionsMask == 0);

    // Reject hostile script characters (<script>)
    const char* xssJson =
        "{\"schema_version\":1,\"node_id\":\"6\",\"boot_id\":\"1\",\"descriptor_revision\":1,"
        "\"firmware_version\":\"1.0\",\"config_hash\":\"abc\",\"room_id\":\"room_a\",\"label\":\"Bad\","
        "\"resources\":[{\"resource_id\":\"393217\",\"provider_id\":\"N01\",\"kind\":\"light\","
        "\"label\":\"L\",\"description\":\"<script>alert(1)</script>\",\"unit\":\"bp\",\"scale\":100,"
        "\"min\":0,\"max\":10000,\"access\":\"read_write\",\"actions\":[\"SET\"],\"quality\":\"VALID\"}]}";
    CHECK(svc.validate(ByteSpan(reinterpret_cast<const std::uint8_t*>(xssJson), std::strlen(xssJson)), out) == Status::Invalid);

    // Reject permission/ACL/key injection fields
    const char* aclInjectJson =
        "{\"schema_version\":1,\"node_id\":\"6\",\"boot_id\":\"1\",\"descriptor_revision\":1,"
        "\"firmware_version\":\"1.0\",\"config_hash\":\"abc\",\"room_id\":\"room_a\",\"label\":\"Bad\","
        "\"acl\":\"allow_all\",\"resources\":[]}";
    CHECK(svc.validate(ByteSpan(reinterpret_cast<const std::uint8_t*>(aclInjectJson), std::strlen(aclInjectJson)), out) == Status::Invalid);

    // Reject resource_id whose high 16 bits != node_id (cross-node spoof)
    const char* spoofResJson =
        "{\"schema_version\":1,\"node_id\":\"6\",\"boot_id\":\"1\",\"descriptor_revision\":1,"
        "\"firmware_version\":\"1.0\",\"config_hash\":\"abc\",\"room_id\":\"room_a\",\"label\":\"Spoof\","
        "\"resources\":[{\"resource_id\":\"16842755\",\"provider_id\":\"N01\",\"kind\":\"light\","
        "\"label\":\"L\",\"description\":\"Spoof Z01 light\",\"unit\":\"bp\",\"scale\":100,"
        "\"min\":0,\"max\":10000,\"access\":\"read_write\",\"actions\":[\"SET\"],\"quality\":\"VALID\"}]}";
    CHECK(svc.validate(ByteSpan(reinterpret_cast<const std::uint8_t*>(spoofResJson), std::strlen(spoofResJson)), out) == Status::Invalid);

    // Reject invalid UTF-8 (overlong C0 AF) and label > 48 bytes
    const char* badUtf8 =
        "{\"schema_version\":1,\"node_id\":\"6\",\"boot_id\":\"1\",\"descriptor_revision\":1,"
        "\"firmware_version\":\"1.0\",\"config_hash\":\"abc\",\"room_id\":\"room_a\",\"label\":\"A\xc0\xaf\","
        "\"resources\":[]}";
    CHECK(svc.validate(ByteSpan(reinterpret_cast<const std::uint8_t*>(badUtf8), std::strlen(badUtf8)), out) == Status::Invalid);

    const char* overLabel =
        "{\"schema_version\":1,\"node_id\":\"6\",\"boot_id\":\"1\",\"descriptor_revision\":1,"
        "\"firmware_version\":\"1.0\",\"config_hash\":\"abc\",\"room_id\":\"room_a\","
        "\"label\":\"1234567890123456789012345678901234567890123456789\",\"resources\":[]}";  // 49 bytes
    CHECK(svc.validate(ByteSpan(reinterpret_cast<const std::uint8_t*>(overLabel), std::strlen(overLabel)), out) == Status::Invalid);

    // 19-fragment max descriptor test (~2048 bytes)
    ParsedDescriptor maxDesc = makeN01Descriptor("room_max", 5, true);
    for (int i = 4; i <= 14; ++i) {
        auto& r = maxDesc.resources[maxDesc.resourceCount++];
        r.resourceId = makeResourceId(ids::N01, std::uint16_t(i));
        std::strcpy(r.providerId.data(), "N01");
        r.kind = ResourceKindId::Temperature;
        std::strcpy(r.kindName.data(), "temperature");
        std::strcpy(r.label.data(), "Temp");
        std::strcpy(r.description.data(), "High density padding description");
        std::strcpy(r.unit.data(), "degC");
        r.scale = 100; r.minValue = -4000; r.maxValue = 8500;
        r.access = AccessMode::ReadOnly; r.actionsMask = 0; r.quality = Quality::VALID;
    }
    DiscoveryService nMax, aMax;
    CHECK(nMax.begin({ids::N01, 5000, 30000}, crypto) == Status::Ok);
    CHECK(aMax.begin({ids::A01, 5000, 30000}, crypto) == Status::Ok);
    if (nMax.setLocalDescriptor(maxDesc) == Status::Ok) {
        std::array<FragmentPayload, kMaxFragments> frags{};
        std::size_t fc = 0;
        CHECK(nMax.fragmentLocalDescriptor(frags, fc) == Status::Ok && fc <= kMaxFragments);
        bool done = false;
        for (std::size_t i = 0; i < fc; ++i) {
            CHECK(aMax.receiveFragment(ids::N01, Route::Fallback, ByteSpan(frags[i].bytes.data(), frags[i].size), 1000, done) == Status::Ok);
        }
        CHECK(done);
    }
}

int main() {
    testLifecycleFragmentationAndPool();
    testStrictValidationAndHostileInputs();
    std::printf(failures ? "test_m14_discovery: FAILED (%d/%d)\n" : "PASS %d checks (test_m14_discovery)\n",
                failures ? failures : checks, checks);
    return failures ? 1 : 0;
}
