// Keep key handling and trust decisions at the security boundary. Bench margin note from Hayden.
#pragma once
// Adapters plugging Simple8 + KeyBank security into Member 1's COMMS interfaces:
//   - M05SecureChannel        -> home::ISecureChannel
//   - M05LoRaPeerResolver     -> home::ILoRaPeerResolver
//   - M05AdmissionPolicy      -> home::IAdmissionPolicy (blocks unverified/revoked peers)
//   - M05SecurityControlPlane -> home::ISecurityControlPlane (0x94/0x95 join handshake)
#include "home/ra02.hpp"
#include "home/router.hpp"
#include "home/security.hpp"
#include "home/security_integration.hpp"

namespace home::m05 {

class M05SecureChannel final : public home::ISecureChannel {
    SecuritySessionManager& mgr_;

public:
    explicit M05SecureChannel(SecuritySessionManager& mgr) : mgr_(mgr) {}

    bool productionReady() const override { return mgr_.productionReady(); }
    bool ready(NodeId peer) const override { return mgr_.ready(peer); }
    Status seal(const Message&, Frame&) override;
    Status open(NodeId expectedPeer, const Frame&, Message&) override;
    Status inspectOutbound(NodeId peer, const Frame& frame, SecureMetadata& meta) override;
    Status inspectInbound(NodeId peer, const Frame& frame, SecureMetadata& meta) override;
    bool peerKeyFingerprint(NodeId peer, std::array<std::uint8_t, 32>& out) const override {
        return mgr_.peerKeyFingerprint(peer, out);
    }
    Status sealApplicationFrame(NodeId peer, MessageType type, std::uint16_t flags, ByteSpan plaintext,
                                SealedMessage& out);
};

class M05LoRaPeerResolver final : public home::ILoRaPeerResolver {
    const SecuritySessionManager& mgr_;

public:
    explicit M05LoRaPeerResolver(const SecuritySessionManager& mgr) : mgr_(mgr) {}
    Status resolve(const Frame& frame, NodeId& outSource) override {
        return mgr_.parseUntrustedSourceHint(ByteSpan(frame), outSource);
    }
};

class M05AdmissionPolicy final : public home::IAdmissionPolicy {
    const SecuritySessionManager& mgr_;

public:
    explicit M05AdmissionPolicy(const SecuritySessionManager& mgr) : mgr_(mgr) {}
    bool allows(NodeId peer, bool securityControl = false) const override {
        return securityControl || mgr_.ready(peer);
    }
    bool allowsKey(NodeId peer, const std::array<std::uint8_t, 32>& key) const override;
};

class M05SecurityControlPlane final : public home::ISecurityControlPlane {
public:
    M05SecurityControlPlane(SecuritySessionManager& mgr, IClock& clock, NodeId gatekeeperId,
                            const KeyBank* keyBank = nullptr)
        : mgr_(mgr), clock_(clock), gatekeeperId_(gatekeeperId), keyBank_(keyBank) {}

    void setKeyBank(const KeyBank* keyBank) { keyBank_ = keyBank; }
    Status requestJoin(Communications& comms, Millis deadlineMs);
    void tick(Communications& comms) override;
    bool pollAppReceived(Communications& comms, ReceivedSealed& out);
    bool joinAllowed() const { return joinAllowed_; }

private:
    SecuritySessionManager& mgr_;
    IClock& clock_;
    NodeId gatekeeperId_;
    const KeyBank* keyBank_ = nullptr;
    bool joinAllowed_ = false;
    Queue<ReceivedSealed, kQueueSize> deferredApp_{};
};

}  // namespace home::m05
