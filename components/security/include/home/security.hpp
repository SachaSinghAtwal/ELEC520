#pragma once
// M05 - security: PSK-authenticated session protocol (3-flight handshake with explicit key
// confirmation + AES-256-GCM secure data frames + UNO Q policy control frames).
// Contract v1. Owner: Member 2.
// Normative wire specification: docs/security/M05_HANDSHAKE_AND_SECURITY_SPEC.md
//
// Threading: every operation must be called from ONE owning task (the same task that calls
// home::Communications::tick()). No operation blocks, allocates, or retains caller buffers.
// Fail-closed: key absence, RNG failure, transcript failure, or counter exhaustion refuse
// remote traffic; local control remains unaffected because M05 never touches actuators.
#include "home/contract_v1_types.hpp"
#include "home/crypto_adapter.hpp"
#include "home/hal.hpp"

namespace home::m05 {

using Psk = std::array<std::uint8_t, 32>;
using Fingerprint = std::array<std::uint8_t, 32>;  // == home::security::KeyFingerprint layout
using BootToken = std::array<std::uint8_t, 16>;    // == home::security::BootToken layout

constexpr std::uint8_t kProtocolVersion = 1;
constexpr std::uint16_t kSuiteHkdfSha256Aes256Gcm = 0x0001;
constexpr std::size_t kHeaderSize = 28, kTagSize = 16, kOverhead = kHeaderSize + kTagSize;  // 44
constexpr std::size_t kMaxPlaintext = kPayloadMax;                                           // 148
constexpr std::size_t kMaxDataFrame = kOverhead + kMaxPlaintext;                             // 192
constexpr std::size_t kMaxAclRules = 32;

// Data-frame flags (unknown bits are rejected).
constexpr std::uint16_t kFlagExpectsAck = 0x0001;
constexpr std::uint16_t kFlagRecoveryProbe = 0x0002;
constexpr std::uint16_t kFlagRouterAck = 0x0004;
constexpr std::uint16_t kFlagReplayHistory = 0x0008;
constexpr std::uint16_t kValidFlagsMask = 0x000F;

// Handshake frames (all big-endian, authenticated, separate from data-plane 1..12).
constexpr std::size_t kHsInitSize = 72;
constexpr std::size_t kHsRespSize = 88;
constexpr std::size_t kHsConfirmSize = 64;

// Policy control-plane frames (0x91..0x93, authenticated with K_ctrl bound to authority+target).
constexpr std::size_t kCalloutSize = 96;
constexpr std::size_t kAppliedAckSize = 64;
constexpr std::size_t kUpdateFixed = 42;
constexpr std::size_t kGrantSize = 38;
constexpr std::size_t kMacSize = 32;
constexpr std::size_t kMaxGrantsPerFrame = (kFrameMax - kUpdateFixed - kMacSize) / kGrantSize;  // 3
static_assert(kMaxGrantsPerFrame == 3, "200-byte frame budget: header 42 + 3*38 + mac 32 = 188");
static_assert(kUpdateFixed + kMaxGrantsPerFrame * kGrantSize + kMacSize <= kFrameMax, "update fits one frame");

struct PeerKeyRecord {
    NodeId peer = 0;
    Psk psk{};
    Fingerprint peerFingerprint{};  // non-secret 32-byte public identity fingerprint
    bool isAuthority = false;
};

struct AclRule {
    NodeId peer = 0;
    ResourceId resource = 0;
    std::uint16_t actions = 0;  // bitmask of kActionMask(Action)
};

struct KeyStore {
    NodeId local = 0;
    BootId boot = 0;  // persistent monotonic M13 boot counter, committed before use; 0 rejected
    Fingerprint localFingerprint{};
    std::array<PeerKeyRecord, kPeersMax> peers{};
    std::size_t peerCount = 0;
    std::array<AclRule, kMaxAclRules> acl{};
    std::size_t aclCount = 0;
    std::uint32_t aclRevision = 0;
};

struct SecurityConfig {
    Millis handshakeTimeoutMs = 5000;   // incomplete handshakes expire
    Millis retransmitMs = 1000;         // handshake flight retransmission interval
    unsigned maxRetransmits = 3;
    Millis peerMinIntervalMs = 250;     // per-peer minimum spacing before costly handshake crypto
    unsigned globalBurst = 8;           // max costly handshake operations ...
    Millis globalWindowMs = 10000;      // ... per sliding/tumbling window across all peers
    std::uint64_t maxSequence = 0xfffffffffffffff0ull;  // hard stop before counter wrap
};

enum class RejectReason : std::uint8_t {
    None, Malformed, UnknownPeer, WrongDestination, NoSession, SessionMismatch, BadFlags, AuthFailure,
    Replay, AclDenied, RateLimited, StaleBoot, StaleDuplicate, CounterExhausted, RngFailure,
    CryptoFailure, BadState, PayloadTooLarge
};

struct SecurityDiagnostics {  // bounded diagnostic counters; zero secrets
    std::uint32_t handshakesStarted = 0, handshakesCompleted = 0, handshakesFailed = 0,
                  simultaneousResolved = 0, rateLimited = 0, sealedFrames = 0, openedFrames = 0,
                  authFailures = 0, replayRejected = 0, aclDenied = 0, malformedFrames = 0,
                  counterExhausted = 0, rngFailures = 0, retransmits = 0;
    RejectReason lastReject = RejectReason::None;
};

struct VerifiedMessage {
    NodeId source = 0, destination = 0;
    MessageType type = MessageType::HEARTBEAT;
    std::uint16_t flags = 0;
    std::uint64_t sessionId = 0, sequence = 0;
    std::array<std::uint8_t, kMaxPlaintext> plaintext{};
    std::size_t size = 0;
    AuthContext auth{};
};

enum class FrameClass : std::uint8_t { Data, Handshake, PolicyControl };

// Result of inspect(): what Communications needs, derived strictly from AUTHENTICATED bytes.
struct FrameInfo {
    FrameClass cls = FrameClass::Data;
    MessageType type = MessageType::HEARTBEAT;
    MessageId id = 0;              // never 0 for an accepted frame
    MessageId acknowledgementFor = 0;
    bool expectsAcknowledgement = false, recoveryProbe = false, securityControl = false;
    NodeId source = 0, destination = 0;
};

// Authority-side structures for 0x91..0x93 policy control frames.
struct PolicyGrant { NodeId peer = 0; std::uint32_t leaseMs = 0; Fingerprint fingerprint{}; };
struct PolicyUpdateFrame {
    NodeId authority = 0, target = 0;
    BootToken targetBoot{};
    std::uint64_t revision = 0, requestId = 0;
    bool quarantine = true;
    std::array<PolicyGrant, kMaxGrantsPerFrame> grants{};
    std::size_t grantCount = 0;
};
struct PolicyCalloutFrame {
    NodeId target = 0, authority = 0;
    BootToken targetBoot{};
    std::uint64_t requestId = 0;
    Fingerprint fingerprint{};
};
struct PolicyAckFrame {
    NodeId target = 0, authority = 0;
    BootToken targetBoot{};
    std::uint64_t revision = 0;
};

class SecuritySessionManager {
public:
    // ---- lifecycle ---------------------------------------------------------------------------
    // Validates the key store (non-zero local/boot, non-zero localFingerprint, unique non-zero
    // peers != 0/65535 != local, non-zero unique PSKs and fingerprints). Caller must keep clock
    // and crypto alive for the lifetime of this object.
    Status begin(const KeyStore& keys, const SecurityConfig& cfg, IClock& clock, ISecurityCrypto& crypto);
    bool productionReady() const { return begun_; }
    void wipe();  // zeroises every key, session, and pending handshake

    // ---- handshake ---------------------------------------------------------------------------
    Status initiate(NodeId peer, Frame& outInit);
    Status consumeHandshake(NodeId expectedPeer, ByteSpan frame, Frame& outReply, bool& hasReply);
    // Retransmits/expires pending handshakes. Call repeatedly until it returns false.
    bool tick(Frame& outFrame, NodeId& outPeer);

    // ---- data plane --------------------------------------------------------------------------
    Status seal(NodeId endpoint, MessageType type, std::uint16_t flags, ByteSpan plaintext, Frame& out);
    // Full verification; advances the 64-bit replay window ONLY AFTER AES-256-GCM tag succeeds.
    Status open(NodeId expectedPeer, ByteSpan frame, VerifiedMessage& out);
    // Authenticates and classifies a frame for Communications without consuming data replay state.
    // Dedicated router ACKs (HEARTBEAT + kFlagRouterAck) are the only frames whose replay state
    // is committed here, because router.cpp consumes them and open() is never called on them.
    Status inspect(NodeId expectedPeer, ByteSpan frame, bool outbound, FrameInfo& out);
    // Pure, non-consuming routing hint: validates bounded header fields and extracts claimed source.
    Status parseUntrustedSourceHint(ByteSpan frame, NodeId& source) const;
    static MessageId messageIdFor(std::uint64_t sessionId, std::uint64_t sequence);

    // ---- session & ACL state -----------------------------------------------------------------
    bool ready(NodeId peer) const;
    bool peerKeyFingerprint(NodeId peer, Fingerprint& out) const;
    bool authorise(const AuthContext& ctx, ResourceId resource, Action action) const;
    Status updateAcl(std::uint32_t revision, const AclRule* rules, std::size_t count);
    void invalidateSession(NodeId peer);
    void invalidateAllSessions();
    SecurityDiagnostics diagnostics() const { return diag_; }
    std::uint32_t aclRevision() const { return keys_.aclRevision; }
    NodeId local() const { return keys_.local; }
    BootId boot() const { return keys_.boot; }
    const Fingerprint& localFingerprint() const { return keys_.localFingerprint; }
    // Test hook (never use in production firmware): lowers tx sequence exhaustion threshold.
    void setMaxSequenceForTest(std::uint64_t v) { cfg_.maxSequence = v; }
    bool sessionInfo(NodeId peer, std::uint64_t& sessionId, std::uint64_t& txSeq, std::uint64_t& rxMax) const;

    // ---- UNO Q policy control frames (0x91..0x93) --------------------------------------------
    Status buildCallout(const PolicyCalloutFrame&, Frame& out);
    Status verifyCallout(NodeId expectedSource, ByteSpan frame, PolicyCalloutFrame& out);
    Status buildPolicyUpdate(const PolicyUpdateFrame&, Frame& out);
    Status verifyPolicyUpdate(NodeId expectedSource, ByteSpan frame, PolicyUpdateFrame& out);
    Status buildAppliedAck(const PolicyAckFrame&, Frame& out);
    Status verifyAppliedAck(NodeId expectedSource, ByteSpan frame, PolicyAckFrame& out);

private:
    struct Session {
        bool active = false, initiator = false;
        std::uint64_t id = 0, txSeq = 0, rxMax = 0, rxMask = 0;
        std::array<std::uint8_t, 32> kTx{}, kRx{};
        std::array<std::uint8_t, 4> pTx{}, pRx{};
        std::array<std::uint8_t, 32> respConfirm{};
        Frame lastConfirm{};
    };
    enum class PState : std::uint8_t { None, InitSent, RespSent };
    struct Pending {
        PState state = PState::None;
        std::array<std::uint8_t, 16> initNonce{}, respNonce{};
        BootId initBoot = 0, respBoot = 0;
        std::uint32_t hsId = 0;
        std::uint64_t sessionId = 0;
        std::array<std::uint8_t, 32> kI2R{}, kR2I{}, confI{}, respConfirm{};
        std::array<std::uint8_t, 4> pI2R{}, pR2I{};
        Millis startedAt = 0, nextRetransmit = 0;
        unsigned attempts = 0;
        Frame lastFrame{};
    };
    struct Peer {
        NodeId id = 0;
        Psk psk{};
        Fingerprint fp{};
        bool isAuthority = false;
        Session session{};
        Pending pending{};
        BootId lastPeerBoot = 0;
        std::array<std::uint8_t, 16> lastInitNonce{};
        bool haveInitNonce = false;
        std::uint32_t lastHsId = 0;
        Millis lastCostlyAt = 0;
        bool everCostly = false;
    };

    Peer* find(NodeId);
    const Peer* find(NodeId) const;
    void wipeSession(Session&);
    void wipePending(Pending&);
    void reject(RejectReason, std::uint32_t SecurityDiagnostics::*counter = nullptr);
    bool rateAllow(Peer&);
    bool computeInitMac(const Peer& p, const std::uint8_t hdr40[40], NodeId initId, NodeId respId,
                        std::uint8_t out[32]) const;
    bool derive(const Peer& p, const std::array<std::uint8_t, 16>& initNonce,
                const std::array<std::uint8_t, 16>& respNonce, BootId initBoot, BootId respBoot,
                NodeId initId, NodeId respId, Pending& out, std::uint8_t transcriptHash[32]) const;
    bool buildInit(Peer&, Frame&);
    bool buildResp(Peer&, Frame&);
    bool buildConfirm(Peer&, const Session&, Frame&);
    Status handleInit(Peer&, ByteSpan, Frame&, bool&);
    Status handleResp(Peer&, ByteSpan, Frame&, bool&);
    Status handleConfirm(Peer&, ByteSpan, Frame&, bool&);
    bool replayOk(const Session&, std::uint64_t seq) const;
    void replayCommit(Session&, std::uint64_t seq);
    Status decryptData(const Peer&, const Session&, ByteSpan frame, VerifiedMessage& out, bool outboundOwn);
    bool controlKey(NodeId authority, NodeId target, std::uint8_t out[32]) const;
    bool controlMac(NodeId authority, NodeId target, const char* label, const std::uint8_t* data,
                    std::size_t n, std::uint8_t out[32]) const;

    bool begun_ = false;
    KeyStore keys_{};
    SecurityConfig cfg_{};
    IClock* clock_ = nullptr;
    ISecurityCrypto* crypto_ = nullptr;
    std::array<Peer, kPeersMax> peers_{};
    SecurityDiagnostics diag_{};
    Millis windowStart_ = 0;
    unsigned windowCount_ = 0;
    bool windowOpen_ = false;
};

}  // namespace home::m05
