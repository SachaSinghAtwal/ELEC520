// Check the expected behaviour of m12 commands. Bench margin note from Liam.
#include "home/commands.hpp"
#include <cstdio>
#include <cstring>

using namespace home;
using namespace home::commands;

static int failures = 0;
static int checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

struct FakeAuthoriser final : IAuthoriser {
    NodeId allowedPeer = ids::A01;
    NodeId secondPeer = ids::UI01;
    ResourceId allowedResource = makeResourceId(ids::Z01, ids::kLight);
    std::uint16_t allowedMask = kActionMask(Action::SET) | kActionMask(Action::STOP);
    bool authorise(const AuthContext& ctx, ResourceId r, Action a) const override {
        return ctx.authenticated && (ctx.peer == allowedPeer || ctx.peer == secondPeer) &&
               r == allowedResource && (allowedMask & kActionMask(a)) != 0;
    }
};

struct FakeZoneController final : IResourceController {
    ResourceId lightId = makeResourceId(ids::Z01, ids::kLight);
    BootId boot = 7;
    StateVersion ver = 5;
    std::int32_t value = 0;
    bool inhibited = false;
    bool localLease = false;
    unsigned applyCalls = 0;

    bool readState(ResourceId r, StateVersion& outV, std::int32_t& outVal, bool& outInh,
                   bool& outLease) const override {
        if (r != lightId) return false;
        outV = ver; outVal = value; outInh = inhibited; outLease = localLease;
        return true;
    }
    WireStatus validateCommand(ResourceId r, Action a, std::int32_t v) const override {
        if (r != lightId) return WireStatus::UNSUPPORTED;
        if (a == Action::SET && (v < 0 || v > 10000)) return WireStatus::REJECTED_RANGE;
        if (a != Action::SET && a != Action::STOP) return WireStatus::UNSUPPORTED;
        return WireStatus::OK;
    }
    void applyAtomic(const Command& cmd, const AuthContext&, MonoMs nowMs, CommandResult& out) override {
        ++applyCalls;
        out.id = cmd.id;
        out.resource = cmd.resource;
        out.boot = boot;
        out.observedOwnerMono = nowMs;
        if (inhibited || localLease) {
            out.stateVersion = ver;
            out.status = WireStatus::INHIBITED;
            out.appliedValue = value;
            return;
        }
        if (cmd.expectedVersion != ver) {
            out.stateVersion = ver;
            out.status = WireStatus::REJECTED_STALE;
            out.appliedValue = value;
            return;
        }
        value = (cmd.action == Action::STOP) ? 0 : cmd.value;
        ++ver;
        out.stateVersion = ver;
        out.status = WireStatus::APPLIED;
        out.appliedValue = value;
    }
};

static void fromHex(const char* h, std::uint8_t* out, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) { unsigned v = 0; std::sscanf(h + 2 * i, "%2x", &v); out[i] = std::uint8_t(v); }
}

static CommandId makeId(std::uint32_t seq) {
    CommandId id{};
    wire::put32(id.data(), seq);
    id[15] = 0x5A;
    return id;
}

static void testGoldenCodecs() {
    std::uint8_t expCmd[50], expRes[46];
    fromHex("00112233445566778899aabbccddeeff01010003000000000000000700000005000100001d4c000927c0000000000001d4c0", expCmd, 50);
    fromHex("00112233445566778899aabbccddeeff01010003000000000000000700000006000200001d4c000000000001c200", expRes, 46);

    Command cmd{};
    fromHex("00112233445566778899aabbccddeeff", cmd.id.data(), 16);
    cmd.resource = 16842755; cmd.expectedBoot = 7; cmd.expectedVersion = 5;
    cmd.action = Action::SET; cmd.value = 7500; cmd.leaseMs = 600000; cmd.expiresAtOwnerMonoMs = 120000;

    std::array<std::uint8_t, 50> buf{}; std::size_t w = 0;
    CHECK(encodeCommand(cmd, MutableByteSpan(buf), w) == Status::Ok && w == 50);
    CHECK(std::memcmp(buf.data(), expCmd, 50) == 0);

    Command dec{};
    CHECK(decodeCommand(ByteSpan(buf), dec) == Status::Ok);
    CHECK(dec.resource == cmd.resource && dec.value == 7500 && dec.expiresAtOwnerMonoMs == 120000);

    // Negative signed two's complement round trip
    Command neg = cmd; neg.value = -2550;
    CHECK(encodeCommand(neg, MutableByteSpan(buf), w) == Status::Ok);
    CHECK(decodeCommand(ByteSpan(buf), dec) == Status::Ok && dec.value == -2550);

    // Truncated / unknown action
    CHECK(decodeCommand(ByteSpan(buf.data(), 49), dec) == Status::Invalid);
    auto badAct = buf; badAct[33] = 9;
    CHECK(decodeCommand(ByteSpan(badAct), dec) == Status::Invalid);

    CommandResult res{};
    res.id = cmd.id; res.resource = 16842755; res.boot = 7; res.stateVersion = 6;
    res.status = WireStatus::APPLIED; res.appliedValue = 7500; res.observedOwnerMono = 115200;
    std::array<std::uint8_t, 46> rbuf{};
    CHECK(encodeCommandResult(res, MutableByteSpan(rbuf), w) == Status::Ok && w == 46);
    CHECK(std::memcmp(rbuf.data(), expRes, 46) == 0);

    CommandResult rdec{};
    CHECK(decodeCommandResult(ByteSpan(rbuf), rdec) == Status::Ok && rdec.appliedValue == 7500);
    auto badSt = rbuf; badSt[33] = 99;
    CHECK(decodeCommandResult(ByteSpan(badSt), rdec) == Status::Invalid);
    CHECK(decodeCommandResult(ByteSpan(rbuf.data(), 45), rdec) == Status::Invalid);
}

static void testDedupeRaceCacheAndPrecedence() {
    BcryptCrypto crypto;
    FakeAuthoriser authz;
    FakeZoneController ctrl;
    CommandService svc;
    CommandConfig cfg{ids::Z01, 7, kMinResultRetentionMs, kDefaultMaxTtlMs, kMaxRemoteLeaseMs};
    CHECK(svc.begin(cfg, ctrl, authz, crypto) == Status::Ok);

    AuthContext authA01{ids::A01, 42, 1, true};
    AuthContext authUI01{ids::UI01, 99, 1, true};
    AuthContext authRoguePeer{ids::P01, 77, 1, true};
    AuthContext unauth{ids::A01, 42, 1, false};

    MonoMs now = 10000;
    Command c1{makeId(1), ctrl.lightId, 7, 5, Action::SET, 8000, 30000, now + 5000};

    // Unauthenticated / unauthorized rejected with zero applies
    CHECK(svc.submit(c1, unauth, now).status == WireStatus::REJECTED_AUTH);
    CHECK(svc.submit(c1, authRoguePeer, now).status == WireStatus::REJECTED_AUTH);
    Command cBadAct = c1; cBadAct.action = Action::ARM;
    CHECK(svc.submit(cBadAct, authA01, now).status == WireStatus::REJECTED_AUTH);

    // Race: two commands with same expectedVersion=5 submitted concurrently -> first applies, second REJECTED_STALE
    auto r1 = svc.submit(c1, authA01, now);
    CHECK(r1.status == WireStatus::QUEUED && r1.newlyQueued);
    // Retry identical command BEFORE apply -> returns QUEUED without queuing second work
    auto r1DupBefore = svc.submit(c1, authA01, now + 10);
    CHECK(r1DupBefore.duplicate && r1DupBefore.status == WireStatus::QUEUED);

    // Retry same ID with different semantic payload -> INVALID_MESSAGE
    Command c1Tampered = c1; c1Tampered.value = 1000;
    CHECK(svc.submit(c1Tampered, authA01, now + 20).status == WireStatus::INVALID_MESSAGE);

    // Competing command with different ID and same expectedVersion=5
    Command c2{makeId(2), ctrl.lightId, 7, 5, Action::SET, 2000, 30000, now + 5000};
    CHECK(svc.submit(c2, authA01, now + 30).status == WireStatus::QUEUED);

    CHECK(svc.executePending(now + 100) == 2);
    CHECK(ctrl.applyCalls == 1 && ctrl.value == 8000 && ctrl.ver == 6);

    CommandResult out{};
    CHECK(svc.lookupResult(c1.id, out) && out.status == WireStatus::APPLIED && out.stateVersion == 6);
    CHECK(svc.lookupResult(c2.id, out) && out.status == WireStatus::REJECTED_STALE && out.stateVersion == 6);

    // Lost result recovery: retry c1 -> returns saved APPLIED result without applying twice!
    auto r1RetryAfter = svc.submit(c1, authA01, now + 200);
    CHECK(r1RetryAfter.duplicate && r1RetryAfter.status == WireStatus::APPLIED && r1RetryAfter.cachedResult.appliedValue == 8000);
    // Retry same ID through second authorised backend (UI01) -> returns cached APPLIED without reapplying!
    auto r1UiRetry = svc.submit(c1, authUI01, now + 210);
    CHECK(r1UiRetry.duplicate && r1UiRetry.status == WireStatus::APPLIED && r1UiRetry.cachedResult.appliedValue == 8000);
    // Unauthenticated/unauthorised caller replaying cached c1.id gets REJECTED_AUTH (never leaks cache)
    CHECK(svc.submit(c1, unauth, now + 220).status == WireStatus::REJECTED_AUTH);
    CHECK(svc.submit(c1, authRoguePeer, now + 220).status == WireStatus::REJECTED_AUTH);
    CHECK(svc.submit(c1Tampered, authRoguePeer, now + 220).status == WireStatus::REJECTED_AUTH);
    CHECK(ctrl.applyCalls == 1);

    // Old boot rejected
    Command cOldBoot = c1; cOldBoot.id = makeId(3); cOldBoot.expectedBoot = 6; cOldBoot.expectedVersion = 6;
    CHECK(svc.submit(cOldBoot, authA01, now + 300).status == WireStatus::REJECTED_STALE);

    // Expired deadline & excessive TTL rejected
    Command cExp = c1; cExp.id = makeId(4); cExp.expectedVersion = 6; cExp.expiresAtOwnerMonoMs = now + 299;
    CHECK(svc.submit(cExp, authA01, now + 300).status == WireStatus::EXPIRED);
    Command cLongTtl = c1; cLongTtl.id = makeId(5); cLongTtl.expectedVersion = 6; cLongTtl.expiresAtOwnerMonoMs = now + 15000;
    CHECK(svc.submit(cLongTtl, authA01, now).status == WireStatus::REJECTED_RANGE);

    // Local manual lease / stop inhibits remote commands without modifying state
    ctrl.localLease = true;
    Command cBlocked = c1; cBlocked.id = makeId(6); cBlocked.expectedVersion = 6; cBlocked.expiresAtOwnerMonoMs = now + 5000;
    CHECK(svc.submit(cBlocked, authA01, now + 300).status == WireStatus::INHIBITED);
    ctrl.localLease = false;

    // Cache pressure (>= 64 results within 60 s): must return BUSY when full and no entry is >= 60 s old!
    for (std::uint32_t k = 10; k < 72; ++k) {
        Command ck{makeId(k), ctrl.lightId, 7, ctrl.ver, Action::SET, int(k * 10), 1000, now + 5000};
        auto rc = svc.submit(ck, authA01, now + 500);
        CHECK(rc.status == WireStatus::QUEUED);
        CHECK(svc.executePending(now + 600) == 1);
    }
    CHECK(svc.diagnostics().activeCacheCount == 64);
    Command cFull{makeId(99), ctrl.lightId, 7, ctrl.ver, Action::SET, 500, 1000, now + 5000};
    CHECK(svc.submit(cFull, authA01, now + 700).status == WireStatus::BUSY);

    // Advance >= 60,000 ms so completed entries are evictable; now cache accepts new command
    now += 61000;
    cFull.expiresAtOwnerMonoMs = now + 5000;
    CHECK(svc.submit(cFull, authA01, now).status == WireStatus::QUEUED);
    CHECK(svc.executePending(now + 10) == 1);
    CHECK(svc.diagnostics().evicted >= 1);
}

int main() {
    testGoldenCodecs();
    testDedupeRaceCacheAndPrecedence();
    std::printf(failures ? "test_m12_commands: FAILED (%d/%d)\n" : "PASS %d checks (test_m12_commands)\n",
                failures ? failures : checks, checks);
    return failures ? 1 : 0;
}

