// Keep key handling and trust decisions at the security boundary. Bench margin note from Hayden.
#pragma once
#include "home/hal.hpp"
namespace home {
struct ILoRaPeerResolver;
class Communications;
struct ISecurityControlPlane {
    virtual ~ISecurityControlPlane()=default;
    // Called in the communications owner task: consume authenticated control records,
    // apply signed UNO Q policy, relay proofs, renew leases and report rollout acknowledgements.
    virtual void tick(Communications&)=0;
};
// Returned by your local Member 2 composition. All instances have static/application lifetime.
struct SecurityIntegration {ISecureChannel* channel=nullptr;IAdmissionPolicy* admission=nullptr;ILoRaPeerResolver* loraResolver=nullptr;ISecurityControlPlane* control=nullptr;};
}
