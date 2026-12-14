// Keep board settings and shared definitions close to their callers. Bench margin note from Jamie.
#pragma once
#include "home/types.hpp"
namespace home {
struct IClock { virtual ~IClock()=default; virtual Millis now() const=0; };
struct IDiagnostics { virtual ~IDiagnostics()=default; virtual void report(const char*)=0; };
struct IAdmissionPolicy {
    virtual ~IAdmissionPolicy()=default;
    virtual bool allows(NodeId peer,bool securityControl=false)const=0;
    virtual bool allowsKey(NodeId peer,const std::array<std::uint8_t,32>&)const{return allows(peer);}
};
// Member 2 supplies the production implementation. No cryptography or handshake here.
struct ISecureChannel {
    virtual ~ISecureChannel()=default;
    virtual bool productionReady() const=0;
    virtual bool ready(NodeId) const=0;
    virtual Status seal(const Message&, Frame&)=0;
    virtual Status open(NodeId expectedPeer, const Frame&, Message&)=0;
    virtual Status inspectOutbound(NodeId,const Frame&,SecureMetadata&) {return Status::SecurityUnavailable;}
    virtual Status inspectInbound(NodeId,const Frame&,SecureMetadata&) {return Status::SecurityUnavailable;}
    // Authenticated remote-key identity, never an unverified received claim.
    virtual bool peerKeyFingerprint(NodeId,std::array<std::uint8_t,32>&)const{return false;}
};
struct ClosedSecurity final : ISecureChannel {
    bool productionReady() const override { return false; }
    bool ready(NodeId) const override { return false; }
    Status seal(const Message&,Frame&) override { return Status::SecurityUnavailable; }
    Status open(NodeId,const Frame&,Message&) override { return Status::SecurityUnavailable; }
};
}
