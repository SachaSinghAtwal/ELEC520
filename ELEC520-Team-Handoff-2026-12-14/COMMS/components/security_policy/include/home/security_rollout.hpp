// Keep key handling and trust decisions at the security boundary. Bench margin note from Liam.
#pragma once
#include "home/security_policy.hpp"
namespace home::security {
enum class FleetAction { Quarantine, RevokePeer, RefreshSecureOnly };
struct FleetChange {FleetAction action=FleetAction::Quarantine;NodeId revokedPeer=0;};
struct PolicyAcknowledgement {NodeId target=0;std::uint64_t revision=0;};
struct IPolicyDistribution {
    virtual ~IPolicyDistribution()=default;
    // UNO Q produces an end-to-end authenticated policy bound to target and its fresh boot token.
    // Busy means signing/serial exchange is still pending. Never return a bridge-only attestation.
    virtual Status prepare(NodeId target,const FleetChange&,std::uint64_t revision,SealedMessage&)=0;
    // ESP-C6 forwards the sealed management frame through Communications; static routes only.
    virtual Status enqueue(NodeId,const SealedMessage&,Millis originalDeadline)=0;
    // Only after Member 2 verifies a policy-APPLIED acknowledgement for target boot/revision.
    // A radio MAC send result is not a policy acknowledgement.
    virtual bool pollAcknowledgement(PolicyAcknowledgement&)=0;
};
enum class RolloutState { Preparing, Ready, AwaitingAcknowledgement, Applied, Failed, Expired };
struct RolloutTarget {NodeId node=0;RolloutState state=RolloutState::Preparing;Status error=Status::Ok;};
// UNO Q/bridge coordinator: bounded unicast rollout to all known ESPs, no insecure broadcast.
// Offline devices remain Awaiting/Expired, not falsely "forced". Their grant leases fail closed.
class FleetPolicyRollout {
    struct Job {RolloutTarget status{};SealedMessage prepared{};};
    IClock& clock_;IPolicyDistribution& link_;std::array<Job,kAuthorityMaxNodes> jobs_{};
    std::size_t count_=0,cursor_=0;std::uint64_t revision_=0;Millis deadline_=0;FleetChange change_{};
public:
    FleetPolicyRollout(IClock& c,IPolicyDistribution& d):clock_(c),link_(d){}
    Status start(const FleetChange&,std::uint64_t revision,const NodeId*,std::size_t,Millis deadline);
    void tick();
    bool target(NodeId,RolloutTarget&)const;
    bool allApplied()const;
};
}
