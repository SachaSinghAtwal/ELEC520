// Apply room commands using the current owner and state version. Bench margin note from Hayden.
#include "home/commands.hpp"
#include <algorithm>
#include <cstring>

namespace home::commands {
namespace {
bool nonzeroId(const CommandId& id) {
    std::uint8_t any = 0;
    for (auto b : id) any = std::uint8_t(any | b);
    return any != 0;
}
}  // namespace

Status encodeCommand(const Command& cmd, MutableByteSpan out, std::size_t& written) {
    written = 0;
    if (!out.data || out.size < kCommandWireSize) return Status::Invalid;
    if (!nonzeroId(cmd.id) || cmd.resource == 0 || unsigned(cmd.action) < 1 || unsigned(cmd.action) > 5) {
        return Status::Invalid;
    }
    auto* b = out.data;
    std::memcpy(b, cmd.id.data(), 16);
    wire::put32(b + 16, cmd.resource);
    wire::put64(b + 20, cmd.expectedBoot);
    wire::put32(b + 28, cmd.expectedVersion);
    wire::put16(b + 32, std::uint16_t(cmd.action));
    wire::putI32(b + 34, cmd.value);
    wire::put32(b + 38, cmd.leaseMs);
    wire::put64(b + 42, cmd.expiresAtOwnerMonoMs);
    written = kCommandWireSize;
    return Status::Ok;
}

Status decodeCommand(ByteSpan in, Command& out) {
    out = {};
    if (!in.data || in.size != kCommandWireSize) return Status::Invalid;
    const auto* b = in.data;
    std::memcpy(out.id.data(), b, 16);
    out.resource = wire::get32(b + 16);
    out.expectedBoot = wire::get64(b + 20);
    out.expectedVersion = wire::get32(b + 28);
    const std::uint16_t act = wire::get16(b + 32);
    out.value = wire::getI32(b + 34);
    out.leaseMs = wire::get32(b + 38);
    out.expiresAtOwnerMonoMs = wire::get64(b + 42);
    if (!nonzeroId(out.id) || out.resource == 0 || act < 1 || act > 5) {
        out = {};
        return Status::Invalid;
    }
    out.action = Action(act);
    return Status::Ok;
}

Status encodeCommandResult(const CommandResult& res, MutableByteSpan out, std::size_t& written) {
    written = 0;
    if (!out.data || out.size < kCommandResultWireSize) return Status::Invalid;
    if (!nonzeroId(res.id) || res.resource == 0 || unsigned(res.status) > unsigned(WireStatus::INHIBITED)) {
        return Status::Invalid;
    }
    auto* b = out.data;
    std::memcpy(b, res.id.data(), 16);
    wire::put32(b + 16, res.resource);
    wire::put64(b + 20, res.boot);
    wire::put32(b + 28, res.stateVersion);
    wire::put16(b + 32, std::uint16_t(res.status));
    wire::putI32(b + 34, res.appliedValue);
    wire::put64(b + 38, res.observedOwnerMono);
    written = kCommandResultWireSize;
    return Status::Ok;
}

Status decodeCommandResult(ByteSpan in, CommandResult& out) {
    out = {};
    if (!in.data || in.size != kCommandResultWireSize) return Status::Invalid;
    const auto* b = in.data;
    std::memcpy(out.id.data(), b, 16);
    out.resource = wire::get32(b + 16);
    out.boot = wire::get64(b + 20);
    out.stateVersion = wire::get32(b + 28);
    const std::uint16_t st = wire::get16(b + 32);
    out.appliedValue = wire::getI32(b + 34);
    out.observedOwnerMono = wire::get64(b + 38);
    if (!nonzeroId(out.id) || out.resource == 0 || st > std::uint16_t(WireStatus::INHIBITED)) {
        out = {};
        return Status::Invalid;
    }
    out.status = WireStatus(st);
    return Status::Ok;
}

Status CommandService::begin(const CommandConfig& cfg, IResourceController& controller,
                             const IAuthoriser& authoriser, ISecurityCrypto& crypto) {
    begun_ = false;
    cache_ = {};
    pending_ = {};
    pendingHead_ = 0;
    pendingCount_ = 0;
    seqCounter_ = 0;
    diag_ = {};
    if (cfg.localNode == ids::kReserved0 || cfg.localNode == ids::kReservedFFFF || cfg.boot == 0 ||
        cfg.minRetentionMs < kMinResultRetentionMs || cfg.maxTtlMs == 0 || cfg.maxTtlMs > kDefaultMaxTtlMs ||
        cfg.maxLeaseMs == 0 || cfg.maxLeaseMs > kMaxRemoteLeaseMs) {
        return Status::Invalid;
    }
    cfg_ = cfg;
    controller_ = &controller;
    authoriser_ = &authoriser;
    crypto_ = &crypto;
    begun_ = true;
    return Status::Ok;
}

bool CommandService::semanticDigest(const Command& cmd, std::uint8_t outDigest[32]) const {
    std::array<std::uint8_t, kCommandWireSize> wireBuf{};
    std::size_t written = 0;
    if (encodeCommand(cmd, MutableByteSpan(wireBuf), written) != Status::Ok || written != kCommandWireSize) {
        return false;
    }
    return crypto_->sha256(ByteSpan(wireBuf.data(), written), outDigest);
}

int CommandService::findCache(const CommandId& id) const {
    for (std::size_t i = 0; i < kResultCacheCapacity; ++i) {
        if (cache_[i].occupied && std::memcmp(cache_[i].id.data(), id.data(), 16) == 0) return int(i);
    }
    return -1;
}

int CommandService::reserveCacheSlot(MonoMs nowMs) {
    for (std::size_t i = 0; i < kResultCacheCapacity; ++i) {
        if (!cache_[i].occupied) return int(i);
    }
    int best = -1;
    std::uint64_t bestSeq = ~std::uint64_t(0);
    for (std::size_t i = 0; i < kResultCacheCapacity; ++i) {
        const auto& c = cache_[i];
        if (!c.completed) continue;
        if (nowMs >= c.completedAt && (nowMs - c.completedAt) >= cfg_.minRetentionMs) {
            if (c.lruSeq < bestSeq) { bestSeq = c.lruSeq; best = int(i); }
        }
    }
    if (best >= 0) {
        cache_[best] = {};
        ++diag_.evicted;
    }
    return best;
}

CommandResult CommandService::makeErrorResult(const Command& cmd, WireStatus st, StateVersion ver,
                                              MonoMs nowMs) const {
    CommandResult r{};
    r.id = cmd.id;
    r.resource = cmd.resource;
    r.boot = cfg_.boot;
    r.stateVersion = ver;
    r.status = st;
    r.appliedValue = 0;
    r.observedOwnerMono = nowMs;
    return r;
}

CommandReceipt CommandService::submit(const Command& cmd, const AuthContext& auth, MonoMs nowMs) {
    CommandReceipt out{};
    if (!begun_) {
        out.status = WireStatus::UNKNOWN;
        out.cachedResult = makeErrorResult(cmd, out.status, 0, nowMs);
        return out;
    }
    ++diag_.submitted;

    if (!nonzeroId(cmd.id) || cmd.resource == 0 || unsigned(cmd.action) < 1 || unsigned(cmd.action) > 5) {
        out.status = WireStatus::INVALID_MESSAGE;
        out.cachedResult = makeErrorResult(cmd, out.status, 0, nowMs);
        return out;
    }

    // 1. Authenticate + ACL check BEFORE touching cache or controller so unauthorised
    // callers can never probe cached CommandId results.
    if (!auth.authenticated || !authoriser_->authorise(auth, cmd.resource, cmd.action)) {
        ++diag_.rejectedAuth;
        out.status = WireStatus::REJECTED_AUTH;
        out.cachedResult = makeErrorResult(cmd, out.status, 0, nowMs);
        return out;
    }

    std::uint8_t digest[32]{};
    if (!semanticDigest(cmd, digest)) {
        out.status = WireStatus::INVALID_MESSAGE;
        out.cachedResult = makeErrorResult(cmd, out.status, 0, nowMs);
        return out;
    }

    // 2. Dedupe check by CommandId BEFORE execution (cross-path & cross-backend)
    const int existing = findCache(cmd.id);
    if (existing >= 0) {
        const auto& slot = cache_[existing];
        if (!constantTimeEqual(slot.payloadDigest.data(), digest, 32)) {
            ++diag_.duplicateConflict;
            out.status = WireStatus::INVALID_MESSAGE;
            out.duplicate = true;
            out.cachedResult = makeErrorResult(cmd, out.status, slot.result.stateVersion, nowMs);
            return out;
        }
        ++diag_.duplicateIdentical;
        out.duplicate = true;
        out.status = slot.result.status;
        out.cachedResult = slot.result;
        return out;
    }

    // 3. Ownership & bounds validation
    if (resourceOwner(cmd.resource) != cfg_.localNode) {
        ++diag_.rejectedRange;
        out.status = WireStatus::UNSUPPORTED;
        out.cachedResult = makeErrorResult(cmd, out.status, 0, nowMs);
        return out;
    }
    StateVersion curVer = 0;
    std::int32_t curVal = 0;
    bool inhibited = false, localLease = false;
    if (!controller_->readState(cmd.resource, curVer, curVal, inhibited, localLease)) {
        ++diag_.rejectedRange;
        out.status = WireStatus::UNSUPPORTED;
        out.cachedResult = makeErrorResult(cmd, out.status, 0, nowMs);
        return out;
    }
    if (cmd.expectedBoot != cfg_.boot) {
        ++diag_.rejectedStale;
        out.status = WireStatus::REJECTED_STALE;
        out.cachedResult = makeErrorResult(cmd, out.status, curVer, nowMs);
        return out;
    }
    if (cmd.expiresAtOwnerMonoMs <= nowMs) {
        ++diag_.expired;
        out.status = WireStatus::EXPIRED;
        out.cachedResult = makeErrorResult(cmd, out.status, curVer, nowMs);
        return out;
    }
    if ((cmd.expiresAtOwnerMonoMs - nowMs) > cfg_.maxTtlMs || cmd.leaseMs > cfg_.maxLeaseMs) {
        ++diag_.rejectedRange;
        out.status = WireStatus::REJECTED_RANGE;
        out.cachedResult = makeErrorResult(cmd, out.status, curVer, nowMs);
        return out;
    }
    const WireStatus vs = controller_->validateCommand(cmd.resource, cmd.action, cmd.value);
    if (vs != WireStatus::OK) {
        if (vs == WireStatus::REJECTED_RANGE) ++diag_.rejectedRange;
        out.status = vs;
        out.cachedResult = makeErrorResult(cmd, vs, curVer, nowMs);
        return out;
    }
    if (inhibited || localLease) {
        ++diag_.inhibited;
        out.status = WireStatus::INHIBITED;
        out.cachedResult = makeErrorResult(cmd, out.status, curVer, nowMs);
        return out;
    }
    if (cmd.expectedVersion != curVer) {
        ++diag_.rejectedStale;
        out.status = WireStatus::REJECTED_STALE;
        out.cachedResult = makeErrorResult(cmd, out.status, curVer, nowMs);
        return out;
    }

    // 4. Reserve pending queue + cache entry BEFORE accepting work
    if (pendingCount_ >= kPendingCapacity) {
        ++diag_.queueFull;
        out.status = WireStatus::BUSY;
        out.cachedResult = makeErrorResult(cmd, out.status, curVer, nowMs);
        return out;
    }
    const int slotIdx = reserveCacheSlot(nowMs);
    if (slotIdx < 0) {
        ++diag_.cacheBusy;
        out.status = WireStatus::BUSY;
        out.cachedResult = makeErrorResult(cmd, out.status, curVer, nowMs);
        return out;
    }

    CacheSlot& cs = cache_[slotIdx];
    cs.occupied = true;
    cs.completed = false;
    cs.id = cmd.id;
    std::memcpy(cs.payloadDigest.data(), digest, 32);
    cs.createdAt = nowMs;
    cs.completedAt = 0;
    cs.lruSeq = ++seqCounter_;
    cs.result = makeErrorResult(cmd, WireStatus::QUEUED, curVer, nowMs);

    const std::size_t tail = (pendingHead_ + pendingCount_) % kPendingCapacity;
    pending_[tail] = {true, std::size_t(slotIdx), cmd, auth};
    ++pendingCount_;

    out.status = WireStatus::QUEUED;
    out.newlyQueued = true;
    out.cachedResult = cs.result;
    return out;
}

std::size_t CommandService::executePending(MonoMs nowMs, std::size_t maxToRun) {
    if (!begun_) return 0;
    std::size_t processed = 0;
    while (pendingCount_ > 0 && processed < maxToRun) {
        PendingEntry entry = pending_[pendingHead_];
        pending_[pendingHead_] = {};
        pendingHead_ = (pendingHead_ + 1) % kPendingCapacity;
        --pendingCount_;
        ++processed;

        if (!entry.used || entry.cacheIndex >= kResultCacheCapacity) continue;
        CacheSlot& cs = cache_[entry.cacheIndex];
        const Command& cmd = entry.cmd;

        StateVersion curVer = 0;
        std::int32_t curVal = 0;
        bool inhibited = false, localLease = false;
        if (!controller_->readState(cmd.resource, curVer, curVal, inhibited, localLease)) {
            cs.result = makeErrorResult(cmd, WireStatus::UNSUPPORTED, 0, nowMs);
            cs.completed = true;
            cs.completedAt = nowMs;
            continue;
        }
        if (cmd.expiresAtOwnerMonoMs <= nowMs) {
            ++diag_.expired;
            cs.result = makeErrorResult(cmd, WireStatus::EXPIRED, curVer, nowMs);
            cs.completed = true;
            cs.completedAt = nowMs;
            continue;
        }
        if (cmd.expectedBoot != cfg_.boot || cmd.expectedVersion != curVer) {
            ++diag_.rejectedStale;
            cs.result = makeErrorResult(cmd, WireStatus::REJECTED_STALE, curVer, nowMs);
            cs.completed = true;
            cs.completedAt = nowMs;
            continue;
        }
        if (inhibited || localLease) {
            ++diag_.inhibited;
            cs.result = makeErrorResult(cmd, WireStatus::INHIBITED, curVer, nowMs);
            cs.completed = true;
            cs.completedAt = nowMs;
            continue;
        }

        CommandResult res{};
        controller_->applyAtomic(cmd, entry.auth, nowMs, res);
        cs.result = res;
        cs.completed = true;
        cs.completedAt = nowMs;
        if (res.status == WireStatus::APPLIED) ++diag_.applied;
        else if (res.status == WireStatus::INHIBITED) ++diag_.inhibited;
        else if (res.status == WireStatus::REJECTED_STALE) ++diag_.rejectedStale;
        else if (res.status == WireStatus::REJECTED_RANGE) ++diag_.rejectedRange;
    }
    return processed;
}

bool CommandService::lookupResult(const CommandId& id, CommandResult& outResult) const {
    outResult = {};
    if (!begun_) return false;
    const int idx = findCache(id);
    if (idx < 0) return false;
    outResult = cache_[idx].result;
    return true;
}

std::size_t CommandService::expire(MonoMs nowMs) {
    if (!begun_) return 0;
    std::size_t expiredCount = 0;
    std::array<PendingEntry, kPendingCapacity> kept{};
    std::size_t keptCount = 0;
    while (pendingCount_ > 0) {
        PendingEntry entry = pending_[pendingHead_];
        pending_[pendingHead_] = {};
        pendingHead_ = (pendingHead_ + 1) % kPendingCapacity;
        --pendingCount_;
        if (!entry.used || entry.cacheIndex >= kResultCacheCapacity) continue;
        if (entry.cmd.expiresAtOwnerMonoMs <= nowMs) {
            CacheSlot& cs = cache_[entry.cacheIndex];
            StateVersion curVer = 0; std::int32_t curVal = 0; bool inh = false, ll = false;
            controller_->readState(entry.cmd.resource, curVer, curVal, inh, ll);
            cs.result = makeErrorResult(entry.cmd, WireStatus::EXPIRED, curVer, nowMs);
            cs.completed = true;
            cs.completedAt = nowMs;
            ++diag_.expired;
            ++expiredCount;
        } else {
            kept[keptCount++] = entry;
        }
    }
    pending_ = kept;
    pendingHead_ = 0;
    pendingCount_ = keptCount;
    return expiredCount;
}

CommandDiagnostics CommandService::diagnostics() const {
    CommandDiagnostics d = diag_;
    std::size_t active = 0;
    for (const auto& c : cache_) if (c.occupied) ++active;
    d.activeCacheCount = active;
    d.pendingCount = pendingCount_;
    return d;
}

}  // namespace home::commands

