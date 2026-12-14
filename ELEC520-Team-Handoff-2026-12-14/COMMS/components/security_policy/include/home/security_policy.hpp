// Keep key handling and trust decisions at the security boundary. Bench margin note from Hayden.
#pragma once
#include "home/hal.hpp"
namespace home::security {
constexpr std::size_t kAuthorityMaxNodes=32;
using KeyFingerprint=std::array<std::uint8_t,32>;
using BootToken=std::array<std::uint8_t,16>;
struct RegistryEntry {NodeId node=0;KeyFingerprint fingerprint{};bool enabled=true;};
struct KeyCallout {
    NodeId node=0;KeyFingerprint fingerprint{};
    std::uint64_t requestId=0;BootToken nodeBoot{};Frame proof{};
};
struct IKeyProofVerifier {
    virtual ~IKeyProofVerifier()=default;
    // Validate fresh challenge, possession and identity/session binding, consuming the
    // challenge atomically so replay cannot authorize a second time.
    virtual bool verifyAndConsume(const KeyCallout&)=0;
};
// Lives on UNO Q; caller supplies its pre-written registry and real verifier.
class AuthorityRegistry {
    std::array<RegistryEntry,kAuthorityMaxNodes> entries_{};std::size_t size_=0;bool ready_=false;
public:
    Status load(const RegistryEntry*,std::size_t);
    Status authorize(const KeyCallout&,IKeyProofVerifier&)const;
    Status revoke(NodeId); // trusted local UNO Q administration; then publish signed policy
};
struct Grant {NodeId peer=0;KeyFingerprint fingerprint{};Millis leaseMs=0;};
struct PolicyUpdate {
    NodeId target=0;BootToken targetBoot{};std::uint64_t revision=0;
    Millis leaseAnchorMs=0; // trusted LOCAL challenge/request issue time supplied by verifier, never receipt time
    bool quarantine=true;std::array<Grant,kPeersMax> grants{};std::size_t grantCount=0;
};
struct IPolicyVerifier {
    virtual ~IPolicyVerifier()=default;
    // Authenticate ORIGINAL UNO Q authority, full content, target/boot and authority role.
    // Grants must bind a live fresh local request/challenge. Return its original local
    // issue time as leaseAnchorMs; never extend a delayed grant by anchoring at receipt.
    // Trusting the forwarding ESP-C6's MAC alone is insufficient.
    virtual Status verify(const Frame& signedUpdate,PolicyUpdate&)=0;
};
struct IPolicyRevisionStore {
    virtual ~IPolicyRevisionStore()=default;
    virtual bool load(std::uint64_t&)=0;
    virtual bool save(std::uint64_t)=0; // atomic durable commit
};
struct PolicyConfig {
    NodeId local=0;BootToken boot{};Millis maxLeaseMs=30000;
    std::array<NodeId,kPeersMax> controlPeers{};std::size_t controlPeerCount=0;
};
class NetworkPolicy final : public IAdmissionPolicy {
    PolicyConfig config_;IClock& clock_;IPolicyVerifier& verifier_;IPolicyRevisionStore& store_;
    PolicyUpdate current_{};std::array<Millis,kPeersMax> expires_{};
    std::uint64_t revision_=0;Millis lastTime_=0;mutable Millis observedTime_=0;mutable bool timeFault_=false;bool ready_=false;
public:
    NetworkPolicy(PolicyConfig c,IClock& t,IPolicyVerifier& v,IPolicyRevisionStore& s):config_(c),clock_(t),verifier_(v),store_(s){}
    Status begin(); // always quarantined, even after a previous revision
    Status applySignedUpdate(const Frame&);
    bool allows(NodeId,bool securityControl=false)const override;
    bool authorizedKey(NodeId,const KeyFingerprint&)const;
    bool allowsKey(NodeId p,const KeyFingerprint& k)const override{return authorizedKey(p,k);}
    void localQuarantine(); // clearing requires a newer signed update
    std::uint64_t revision()const{return revision_;}
};
// Decorates Member 2 sessions with authoritative node-to-key binding.
class PolicySecureChannel final : public ISecureChannel {
    ISecureChannel& base_;NetworkPolicy& policy_;
    bool identityAllowed(NodeId)const;
public:
    PolicySecureChannel(ISecureChannel& b,NetworkPolicy& p):base_(b),policy_(p){}
    bool productionReady()const override{return base_.productionReady();}
    bool ready(NodeId p)const override{return base_.ready(p) && identityAllowed(p);}
    Status seal(const Message& m,Frame& f)override{return ready(m.destination)?base_.seal(m,f):Status::SecurityUnavailable;}
    Status open(NodeId p,const Frame& f,Message& m)override{return ready(p)?base_.open(p,f,m):Status::SecurityUnavailable;}
    Status inspectOutbound(NodeId,const Frame&,SecureMetadata&)override;
    Status inspectInbound(NodeId,const Frame&,SecureMetadata&)override;
    bool peerKeyFingerprint(NodeId,std::array<std::uint8_t,32>&)const override;
};
class NvsPolicyRevisionStore final : public IPolicyRevisionStore {
    [[maybe_unused]] const char* namespace_;[[maybe_unused]] const char* key_;
public:
    NvsPolicyRevisionStore(const char* ns="comms_policy",const char* key="revision"):namespace_(ns),key_(key){}
    bool load(std::uint64_t&)override;bool save(std::uint64_t)override;
};
}
