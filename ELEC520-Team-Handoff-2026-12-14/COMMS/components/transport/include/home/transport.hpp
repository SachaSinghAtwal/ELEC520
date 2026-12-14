// Define how room peers exchange messages and track a live connection. Bench margin note from dillen.
#pragma once
#include "home/types.hpp"
namespace home {
struct TxRecord { NodeId peer=0; MessageId id=0; Frame frame{}; Millis deadline=0; bool securityControl=false; };
struct RxRecord { NodeId peer=0; Frame frame{}; };
struct TxOutcome { NodeId peer=0; MessageId id=0; bool success=false; bool macOutcome=true; bool transmitOnly=false; };
struct TransportCounters { std::uint64_t submitted=0, dropped=0; };
struct ITransport {
    virtual ~ITransport()=default;
    virtual Status begin()=0;
    virtual bool available(NodeId) const=0;
    virtual Status submit(const TxRecord&)=0;
    virtual void tick()=0;
    virtual bool pollReceived(RxRecord&)=0;
    virtual bool pollOutcome(TxOutcome&)=0;
    virtual void shutdown()=0;
    virtual TransportCounters counters() const { return {}; }
    // Revocation must purge queued work. Default stops a transport that cannot cancel safely.
    virtual void cancelPeer(NodeId) {shutdown();}
};
}
