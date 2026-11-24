#pragma once
// Adapters plugging Member 2's M05 SecuritySessionManager into Member 1's COMMS interfaces:
//   - M05SecureChannel        -> home::ISecureChannel
//   - M05LoRaPeerResolver     -> home::ILoRaPeerResolver
//   - M05PolicyVerifier       -> home::security::IPolicyVerifier
//   - M05KeyProofVerifier     -> home::security::IKeyProofVerifier
//   - M05SecurityControlPlane -> home::ISecurityControlPlane
//
// Zero changes to COMMS/ are required. Keep lifetime static/application-wide as required by
// home::SecurityIntegration.
#include "home/ra02.hpp"
#include "home/router.hpp"
#include "home/security.hpp"
#include "home/security_integration.hpp"
#include "home/security_policy.hpp"

namespace home::m05 {

class M05SecureChannel final : public home::ISecureChannel {
    SecuritySessionManager& mgr_;

public:
    explicit M05SecureChannel(SecuritySessionManager& mgr) : mgr_(mgr) {}

    bool productionReady() const override { return mgr_.productionReady(); }
    bool ready(NodeId peer) const override { return mgr_.ready(peer); }
    // Diagnostic Ping/Echo path (not Profile::Integrated): maps Kind -> MessageType::HEARTBEAT/EVENT.
    Status seal(const Message&, Frame&) override;
    Status open(NodeId expectedPeer, const Frame&, Message&) override;
    // Production Profile::Integrated inspection hooks used by home::Communications.
    Status inspectOutbound(NodeId peer, const Frame& frame, SecureMetadata& meta) override;
    Status inspectInbound(NodeId peer, const Frame& frame, SecureMetadata& meta) override;
    bool peerKeyFingerprint(NodeId peer, std::array<std::uint8_t, 32>& out) const override {
        return mgr_.peerKeyFingerprint(peer, out);
    }
    // Convenience helper for application/owner callers using Communications::enqueue(peer, SealedMessage).
    Status sealApplicationFrame(NodeId peer, MessageType type, std::uint16_t flags, ByteSpan plaintext,
                                SealedMessage& out);
};

// Pure, non-consuming routing hint for LoRa multi-peer RX. Never advances replay or trusts claims.
class M05LoRaPeerResolver final : public home::ILoRaPeerResolver {
    const SecuritySessionManager& mgr_;

public:
    explicit M05LoRaPeerResolver(const SecuritySessionManager& mgr) : mgr_(mgr) {}
    Status resolve(const Frame& frame, NodeId& outSource) override {
        return mgr_.parseUntrustedSourceHint(ByteSpan(frame), outSource);
    }
};

// Verifies UNO Q PolicyUpdate frames (0x92) bound to a fresh local challenge/requestId and
// returns the original local issue timestamp as leaseAnchorMs so delayed grants expire accurately.
class M05PolicyVerifier final : public home::security::IPolicyVerifier {
public:
    static constexpr std::size_t kMaxPendingChallenges = 8;

    M05PolicyVerifier(SecuritySessionManager& mgr, NodeId authorityId, BootToken localBootToken,
                      IClock& clock, ISecurityCrypto& crypto)
        : mgr_(mgr), authorityId_(authorityId), bootToken_(localBootToken), clock_(clock), crypto_(crypto) {}

    // Generates a signed 0x91 KeyCallout frame and records its local issue time.
    Status issueCallout(Frame& outCallout, std::uint64_t& outRequestId);
    Status verify(const Frame& signedUpdate, home::security::PolicyUpdate& out) override;
    std::uint64_t lastRequestId() const { return lastRequestId_; }

private:
    struct Challenge { bool used = false; std::uint64_t requestId = 0; Millis issuedAt = 0; };
    SecuritySessionManager& mgr_;
    NodeId authorityId_;
    BootToken bootToken_{};
    IClock& clock_;
    ISecurityCrypto& crypto_;
    std::array<Challenge, kMaxPendingChallenges> challenges_{};
    std::size_t cursor_ = 0;
    std::uint64_t lastRequestId_ = 0;
};

// UNO Q authority-side proof verifier: verifies possession MAC on 0x91 KeyCallout and checks
// anti-replay (requestId must be fresh per node).
class M05KeyProofVerifier final : public home::security::IKeyProofVerifier {
public:
    static constexpr std::size_t kSeenRequests = 32;

    explicit M05KeyProofVerifier(SecuritySessionManager& mgr) : mgr_(mgr) {}
    bool verifyAndConsume(const home::security::KeyCallout& callout) override;

private:
    struct Seen { NodeId node = 0; std::uint64_t requestId = 0; };
    SecuritySessionManager& mgr_;
    std::array<Seen, kSeenRequests> seen_{};
    std::size_t pos_ = 0;
};

// Control-plane driver invoked on the communications owner task by Communications/NodeRuntime.
class M05SecurityControlPlane final : public home::ISecurityControlPlane {
public:
    M05SecurityControlPlane(SecuritySessionManager& mgr, home::security::NetworkPolicy& policy,
                            M05PolicyVerifier& verifier, IClock& clock, NodeId authorityId,
                            BootToken localBootToken)
        : mgr_(mgr), policy_(policy), verifier_(verifier), clock_(clock),
          authorityId_(authorityId), bootToken_(localBootToken) {}

    // Initiates or renews a lease callout with the UNO Q authority if allowed by rate/cooldown.
    Status requestPolicyRefresh(Communications& comms, Millis deadlineMs);
    // Drives handshake retransmits/timeouts and processes inbound security control frames.
    void tick(Communications& comms) override;
    // Retrieves application frames received via Communications (preserving any popped during tick).
    bool pollAppReceived(Communications& comms, ReceivedSealed& out);

    std::uint32_t handshakesCompleted() const { return mgr_.diagnostics().handshakesCompleted; }
    std::uint32_t policiesApplied() const { return policiesApplied_; }
    std::uint32_t policyAcksReceived() const { return policyAcksReceived_; }
    std::uint64_t lastPolicyAckRevision() const { return lastPolicyAckRevision_; }

private:
    SecuritySessionManager& mgr_;
    home::security::NetworkPolicy& policy_;
    M05PolicyVerifier& verifier_;
    IClock& clock_;
    NodeId authorityId_;
    BootToken bootToken_{};
    Millis lastCalloutAt_ = 0;
    bool everCallout_ = false;
    std::uint32_t policiesApplied_ = 0;
    std::uint32_t policyAcksReceived_ = 0;
    std::uint64_t lastPolicyAckRevision_ = 0;
    Queue<ReceivedSealed, kQueueSize> deferredApp_{};

    void enqueueControl(Communications& comms, NodeId peer, const Frame& f, Millis deadlineMs);
};

}  // namespace home::m05
