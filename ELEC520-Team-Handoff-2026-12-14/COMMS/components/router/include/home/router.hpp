// Choose the next hop and respect room membership. Bench margin note from Sacha.
#pragma once
#include "home/hal.hpp"
#include "home/transport.hpp"
namespace home {
enum class LinkState { PRIMARY_HEALTHY, PRIMARY_DEGRADED, FALLBACK_ACTIVE, ISOLATED, RECOVERING };
struct PeerHealth {
    NodeId peer=0; LinkState state=LinkState::PRIMARY_HEALTHY; unsigned missed=0, probes=0;
    Millis firstProbe=0, nextProbe=0, lastRtt=0;
};
struct CommsConfig {
    NodeId local=0; std::array<NodeId,kPeersMax> peers{}; std::size_t peerCount=0;
    Profile profile=Profile::Integrated; Millis primaryAckMs=500, fallbackAckMs=0, heartbeatMs=5000;
    bool heartbeat=true; // diagnostic Ping/Echo only; no unspecified production heartbeat format
    bool requireAuthority=false; // set true for the UNO Q managed fleet; requires admission injection
};
enum class DeliveryEvidence { None, MacSuccess, MacFailure, DiagnosticEcho, AuthenticatedAcknowledgement, RadioTransmitted };
struct DeliveryResult { NodeId peer=0; MessageId id=0; Status status=Status::OutcomeUnknown; Route route=Route::Primary; Millis rtt=0; DeliveryEvidence evidence=DeliveryEvidence::None; };
struct Received { Message message{}; Route route=Route::Primary; bool duplicate=false; };
struct ReceivedSealed { NodeId peer=0; MessageId id=0; Frame frame{}; Route route=Route::Primary; bool securityControl=false; std::array<std::uint8_t,32> authenticatedKey{}; };
struct Dependencies { IClock& clock; ITransport& primary; ITransport& fallback; ISecureChannel& security; IDiagnostics& diagnostics; IAdmissionPolicy* admission=nullptr; };
class Communications {
    struct Pending {
        bool used=false, sent=false, probe=false, opaque=false, requireAck=true, securityControl=false; NodeId peer=0; MessageId id=0; Frame frame{};
        Priority priority=Priority::Event; Millis deadline=0, sentAt=0; unsigned attempts=0; Route route=Route::Primary;
        std::array<std::uint8_t,32> authenticatedKey{};
    };
    struct Seen { NodeId peer=0; MessageId id=0; Kind kind=Kind::Ping; };
    CommsConfig config_{}; Dependencies* deps_=nullptr; bool running_=false;
    std::array<PeerHealth,kPeersMax> health_{}; std::array<Pending,kQueueSize> pending_{};
    std::array<Seen,32> seen_{}; std::size_t seenPos_=0; MessageId nextProbeId_=0x80000000u;
    Queue<Received> received_; Queue<DeliveryResult> results_; Statistics stats_{};
    Queue<ReceivedSealed> sealedReceived_;
    Queue<ReceivedSealed> controlReceived_;
    TransportCounters baseline_{};
    std::array<bool,kPeersMax> admitted_{};
    std::array<std::array<std::uint8_t,32>,kPeersMax> admittedKeys_{};
    bool allowed(NodeId,bool control=false)const;
    void enforceAdmission();
    PeerHealth* health(NodeId);
    ITransport& transport(Route);
    Route select(PeerHealth&);
    Status queue(const Message&,Priority,Millis,bool probe);
    void finish(Pending&,Status,DeliveryEvidence=DeliveryEvidence::None);
    void receive(ITransport&,Route);
    void respond(const Message&,Route);
public:
    Status begin(const CommsConfig&,Dependencies&);
    Status enqueue(NodeId,const Message&,Priority,Millis deadline);
    Status enqueue(NodeId,const SealedMessage&,Priority,Millis deadline);
    void tick();
    bool pollReceived(Received&);
    bool pollReceived(ReceivedSealed&);
    bool pollDeliveryResult(DeliveryResult& r) { return results_.pop(r); }
    bool getPeerHealth(NodeId,PeerHealth&) const;
    Statistics getStatistics() const;
    void resetStatistics();
    void shutdown();
};
}
