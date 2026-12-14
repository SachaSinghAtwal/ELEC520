// Track which devices can join and how their identities are recognised. Bench margin note from Sacha.
#pragma once
// M14 - discovery: Bounded capability descriptors, digest & 19-fragment reassembly,
// strict UTF-8 / schema / injection validation, registry-approval activation gate, and
// independent peripheral provider health tracking.
// Owner: Member 2. Targets: All endpoint nodes and A01/UI01 registry adapters.
//
// Threading & lifetimes:
//   - All methods run on the owning communications/discovery task; no heap allocation,
//     no retained caller buffers, bounded fixed pool (2 concurrent peers, 1 per peer).
#include "home/contract_v1_types.hpp"
#include "home/crypto_adapter.hpp"

namespace home::discovery {

constexpr std::size_t kMaxDescriptorBytes = 2048;
constexpr std::size_t kMaxResources = 16;
constexpr std::size_t kMaxLabelBytes = 48;
constexpr std::size_t kMaxDescriptionBytes = 96;
constexpr std::size_t kMaxIdStrBytes = 32;
constexpr std::size_t kMaxShortStrBytes = 32;
constexpr std::size_t kFragmentHeaderBytes = 40;   // rev(4)+total(2)+idx(1)+cnt(1)+digest(32)
constexpr std::size_t kMaxFragmentChunk = 108;
constexpr std::size_t kMaxFragmentPayload = kFragmentHeaderBytes + kMaxFragmentChunk;  // 148
constexpr std::size_t kMaxFragments = 19;          // 19 * 108 = 2052 >= 2048
constexpr std::size_t kDigestPayloadBytes = 38;    // rev(4)+total(2)+digest(32)
constexpr std::size_t kGlobalPoolCapacity = 2;
constexpr std::size_t kMaxTrackedPeers = 16;
constexpr std::size_t kMaxProviders = 16;
constexpr Millis kDefaultEspNowTimeoutMs = 5000;
constexpr Millis kDefaultLoraTimeoutMs = 30000;

enum class ResourceKindId : std::uint8_t {
    Temperature = 1, Humidity = 2, Light = 3, Cover = 4, Presence = 5,
    Alarm = 6, Setpoint = 7, Tilt = 8, Input = 9, NodeHealth = 10,
    Unknown = 255
};

enum class AccessMode : std::uint8_t { ReadOnly = 0, ReadWrite = 1 };

struct ResourceDescriptor {
    ResourceId resourceId = 0;
    std::array<char, kMaxIdStrBytes + 1> providerId{};
    ResourceKindId kind = ResourceKindId::Unknown;
    std::array<char, kMaxShortStrBytes + 1> kindName{};
    bool unknownKind = false;
    std::array<char, kMaxLabelBytes + 1> label{};
    std::array<char, kMaxDescriptionBytes + 1> description{};
    std::array<char, kMaxShortStrBytes + 1> unit{};
    std::int32_t scale = 1;
    std::int32_t minValue = 0;
    std::int32_t maxValue = 0;
    AccessMode access = AccessMode::ReadOnly;
    std::uint16_t actionsMask = 0;  // bitmask of kActionMask(Action)
    Quality quality = Quality::INVALID;
    bool missing = false;           // flagged when removed in a newer approved revision
    bool newCapability = false;     // flagged when newly introduced; never auto-bound to rules
};

struct ParsedDescriptor {
    std::uint32_t schemaVersion = 1;
    NodeId nodeId = 0;
    BootId bootId = 0;
    std::uint32_t descriptorRevision = 1;
    std::array<char, kMaxShortStrBytes + 1> firmwareVersion{};
    std::array<char, 65> configHash{};
    std::array<char, kMaxIdStrBytes + 1> roomId{};
    std::array<char, kMaxLabelBytes + 1> label{};
    std::array<ResourceDescriptor, kMaxResources> resources{};
    std::size_t resourceCount = 0;
    std::array<std::uint8_t, 32> sha256Digest{};
};

struct DiscoveryConfig {
    NodeId localNode = 0;
    Millis espNowTimeoutMs = kDefaultEspNowTimeoutMs;
    Millis loraTimeoutMs = kDefaultLoraTimeoutMs;
};

struct DescriptorBuffer {
    std::array<std::uint8_t, kMaxDescriptorBytes> bytes{};
    std::size_t size = 0;
};

struct FragmentPayload {
    std::array<std::uint8_t, kMaxFragmentPayload> bytes{};
    std::size_t size = 0;
};

enum class PeerDiscoveryState : std::uint8_t {
    Empty = 0, UnapprovedCandidate = 1, ApprovedActive = 2, QuarantinedRogue = 3
};

struct PeerDiscoveryRecord {
    NodeId peer = 0;
    PeerDiscoveryState state = PeerDiscoveryState::Empty;
    bool hasActive = false;
    ParsedDescriptor active{};
    bool hasPending = false;
    ParsedDescriptor pending{};
};

struct ProviderStatus {
    NodeId parentNode = 0;
    std::array<char, kMaxIdStrBytes + 1> providerId{};
    Quality health = Quality::INVALID;
    MonoMs updatedAt = 0;
    bool online = false;
};

struct DiscoveryDiagnostics {
    std::uint32_t fragmentsAccepted = 0;
    std::uint32_t fragmentsRejectedFormat = 0;
    std::uint32_t fragmentsRejectedConflict = 0;
    std::uint32_t poolExhausted = 0;
    std::uint32_t reassembliesCompleted = 0;
    std::uint32_t reassembliesTimedOut = 0;
    std::uint32_t validationFailures = 0;
    std::uint32_t digestMismatches = 0;
    std::uint32_t approvalsSucceeded = 0;
    std::uint32_t approvalsRejected = 0;
};

// Strict validation & parsing of bounded UTF-8 capability JSON into ParsedDescriptor.
// Never allocates; rejects invalid UTF-8, control chars, script/shell characters (< > & ` ' \),
// permission/ACL/key/secret fields, duplicate keys/IDs, owner mismatch, and out-of-schema actions.
Status validateAndParseDescriptorJson(ByteSpan jsonBytes, ISecurityCrypto& crypto,
                                      ParsedDescriptor& out);

class DiscoveryService {
public:
    Status begin(const DiscoveryConfig& cfg, ISecurityCrypto& crypto);

    // Local descriptor configuration & serialization (does NOT auto-bind rules or permissions).
    Status setLocalDescriptor(const ParsedDescriptor& desc);
    Status localDescriptor(DescriptorBuffer& outJson) const;
    Status digest(std::uint8_t outSha256[32]) const;
    Status buildDigestPayload(std::array<std::uint8_t, kDigestPayloadBytes>& out) const;
    Status fragmentLocalDescriptor(std::array<FragmentPayload, kMaxFragments>& outFragments,
                                   std::size_t& outCount) const;

    // Registry/adapter reassembly of authenticated peer fragments (Route controls 5 s vs 30 s timeout).
    Status receiveFragment(NodeId authenticatedPeer, Route route, ByteSpan fragmentPayload, MonoMs nowMs,
                           bool& outCompleted);
    Status validate(ByteSpan jsonBytes, ParsedDescriptor& out) const;

    // Explicit registry approval gate: only activates a validated pending revision matching expectedDigest.
    // Marks removed resources missing and flags new capabilities without binding any rules.
    Status activateApprovedRevision(NodeId peer, std::uint32_t revision,
                                    const std::uint8_t expectedDigest[32], bool allowNodeEnrolment);
    void markRogue(NodeId peer);

    // Independent peripheral provider health (separate from parent ESP connectivity).
    Status setProviderHealth(NodeId parentNode, const char* providerId, Quality health, bool online,
                             MonoMs nowMs);
    bool providerHealth(NodeId parentNode, const char* providerId, ProviderStatus& out) const;

    void tick(MonoMs nowMs);
    bool peerRecord(NodeId peer, PeerDiscoveryRecord& out) const;
    DiscoveryDiagnostics diagnostics() const { return diag_; }

private:
    struct ReassemblySlot {
        bool inFlight = false;
        NodeId peer = 0;
        Route route = Route::Primary;
        std::uint32_t revision = 0;
        std::uint16_t totalLength = 0;
        std::uint8_t fragmentCount = 0;
        std::array<std::uint8_t, 32> digest{};
        std::array<bool, kMaxFragments> received{};
        std::array<std::uint8_t, kMaxDescriptorBytes> buf{};
        MonoMs startedAt = 0;
        MonoMs lastActivityAt = 0;
    };

    PeerDiscoveryRecord* findOrAllocPeer(NodeId peer);
    const PeerDiscoveryRecord* findPeer(NodeId peer) const;
    ReassemblySlot* findReassembly(NodeId peer);
    void abortReassembly(ReassemblySlot& slot);

    bool begun_ = false;
    DiscoveryConfig cfg_{};
    ISecurityCrypto* crypto_ = nullptr;
    bool hasLocal_ = false;
    ParsedDescriptor local_{};
    DescriptorBuffer localJson_{};
    std::array<std::uint8_t, 32> localDigest_{};

    std::array<ReassemblySlot, kGlobalPoolCapacity> pool_{};
    std::array<PeerDiscoveryRecord, kMaxTrackedPeers> peers_{};
    std::array<ProviderStatus, kMaxProviders> providers_{};
    DiscoveryDiagnostics diag_{};
};

}  // namespace home::discovery

