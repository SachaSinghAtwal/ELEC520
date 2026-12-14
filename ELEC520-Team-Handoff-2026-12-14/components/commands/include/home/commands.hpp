// Apply room commands using the current owner and state version. Bench margin note from Jamie.
#pragma once
// M12 - commands: Authenticated command validation, deduplication, bounded result cache,
// owner-task atomic execution, and 50 B / 46 B Contract v1 codecs.
// Owner: Member 2. Targets: Actuator owners (Z01, Z02, S01, H01, N01) and API client adapters.
//
// Threading & lifetimes:
//   - All methods are called from ONE owning task (the actuator owner task), or serialized via
//     immutable Command/AuthContext values passed across a bounded queue.
//   - No method allocates memory, blocks on radio/flash, or retains caller stack buffers.
#include "home/contract_v1_types.hpp"
#include "home/crypto_adapter.hpp"
#include "home/security.hpp"

namespace home::commands {

constexpr std::size_t kResultCacheCapacity = 64;
constexpr std::size_t kPendingCapacity = 8;
constexpr Millis kMinResultRetentionMs = 60000;
constexpr Millis kDefaultMaxTtlMs = 10000;
constexpr std::uint32_t kMaxRemoteLeaseMs = 600000;  // 10 minutes per Master Control Policy

// Explicit big-endian Contract v1 binary codecs (50 B Command, 46 B CommandResult).
// Never memcpy a C struct onto the wire.
Status encodeCommand(const Command& cmd, MutableByteSpan out, std::size_t& written);
Status decodeCommand(ByteSpan in, Command& out);
Status encodeCommandResult(const CommandResult& res, MutableByteSpan out, std::size_t& written);
Status decodeCommandResult(ByteSpan in, CommandResult& out);

// Injectable authorisation check (defaults to wrapping m05::SecuritySessionManager::authorise).
struct IAuthoriser {
    virtual ~IAuthoriser() = default;
    virtual bool authorise(const AuthContext& ctx, ResourceId resource, Action action) const = 0;
};

class M05Authoriser final : public IAuthoriser {
    const m05::SecuritySessionManager& mgr_;

public:
    explicit M05Authoriser(const m05::SecuritySessionManager& mgr) : mgr_(mgr) {}
    bool authorise(const AuthContext& ctx, ResourceId resource, Action action) const override {
        return mgr_.authorise(ctx, resource, action);
    }
};

// Owner-side resource controller hook (implemented by M11 Zone, M16 Alarm, or host test mock).
struct IResourceController {
    virtual ~IResourceController() = default;
    virtual bool readState(ResourceId resource, StateVersion& outVersion, std::int32_t& outValue,
                           bool& outInhibited, bool& outLocalLeaseActive) const = 0;
    // Returns WireStatus::OK if action and value are within policy bounds for this resource kind.
    virtual WireStatus validateCommand(ResourceId resource, Action action, std::int32_t value) const = 0;
    // Called atomically on the owner task after CommandService rechecks deadline/boot/version.
    // Implementation MUST recheck inhibit/priority/version, apply setpoint, increment StateVersion,
    // and populate outResult (status=APPLIED or INHIBITED/REJECTED_STALE/REJECTED_RANGE).
    virtual void applyAtomic(const Command& cmd, const AuthContext& auth, MonoMs nowMs,
                             CommandResult& outResult) = 0;
};

struct CommandConfig {
    NodeId localNode = 0;
    BootId boot = 0;
    Millis minRetentionMs = kMinResultRetentionMs;
    Millis maxTtlMs = kDefaultMaxTtlMs;
    std::uint32_t maxLeaseMs = kMaxRemoteLeaseMs;
};

struct CommandReceipt {
    WireStatus status = WireStatus::UNKNOWN;
    bool duplicate = false;
    bool newlyQueued = false;
    CommandResult cachedResult{};  // populated when duplicate == true or immediate rejection occurs
};

struct CommandDiagnostics {
    std::uint32_t submitted = 0;
    std::uint32_t applied = 0;
    std::uint32_t rejectedAuth = 0;
    std::uint32_t rejectedStale = 0;
    std::uint32_t rejectedRange = 0;
    std::uint32_t inhibited = 0;
    std::uint32_t expired = 0;
    std::uint32_t duplicateIdentical = 0;
    std::uint32_t duplicateConflict = 0;
    std::uint32_t cacheBusy = 0;
    std::uint32_t queueFull = 0;
    std::uint32_t evicted = 0;
    std::size_t activeCacheCount = 0;
    std::size_t pendingCount = 0;
};

class CommandService {
public:
    Status begin(const CommandConfig& cfg, IResourceController& controller, const IAuthoriser& authoriser,
                 ISecurityCrypto& crypto);

    // Validates ACL, bounds, boot/version, expiry, and deduplicates by CommandId + SHA-256 payload digest.
    // Reserves a cache entry BEFORE accepting into pending queue; returns BUSY if cache is full with
    // un-evictable recent entries. Never applies actuation directly.
    CommandReceipt submit(const Command& cmd, const AuthContext& auth, MonoMs nowMs);

    // Runs on the owner task: rechecks expiry, boot, version, and local inhibit/lease atomically,
    // executes via IResourceController::applyAtomic, and commits result into the reserved cache slot.
    std::size_t executePending(MonoMs nowMs, std::size_t maxToRun = kPendingCapacity);

    bool lookupResult(const CommandId& id, CommandResult& outResult) const;
    std::size_t expire(MonoMs nowMs);
    CommandDiagnostics diagnostics() const;

private:
    struct CacheSlot {
        bool occupied = false;
        bool completed = false;
        CommandId id{};
        std::array<std::uint8_t, 32> payloadDigest{};
        CommandResult result{};
        MonoMs createdAt = 0;
        MonoMs completedAt = 0;
        std::uint64_t lruSeq = 0;
    };
    struct PendingEntry {
        bool used = false;
        std::size_t cacheIndex = 0;
        Command cmd{};
        AuthContext auth{};
    };

    bool semanticDigest(const Command& cmd, std::uint8_t outDigest[32]) const;
    int findCache(const CommandId& id) const;
    int reserveCacheSlot(MonoMs nowMs);
    CommandResult makeErrorResult(const Command& cmd, WireStatus st, StateVersion ver, MonoMs nowMs) const;

    bool begun_ = false;
    CommandConfig cfg_{};
    IResourceController* controller_ = nullptr;
    const IAuthoriser* authoriser_ = nullptr;
    ISecurityCrypto* crypto_ = nullptr;
    std::array<CacheSlot, kResultCacheCapacity> cache_{};
    std::array<PendingEntry, kPendingCapacity> pending_{};
    std::size_t pendingHead_ = 0;
    std::size_t pendingCount_ = 0;
    std::uint64_t seqCounter_ = 0;
    CommandDiagnostics diag_{};
};

}  // namespace home::commands

