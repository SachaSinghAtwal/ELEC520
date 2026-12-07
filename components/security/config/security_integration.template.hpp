#pragma once
// Copy to COMMS/config/local/home_security_integration.hpp and populate from the provisioned
// (untracked) local configuration produced by tools/provision/provision.py.
// NEVER commit real PSKs, private keys, or non-quarantined bypass stubs to Git.
//
// Example showing how Member 2's M05 + Member 1's NetworkPolicy / PolicySecureChannel compose:
#include "home/comms_security_adapter.hpp"
#include "home/crypto_adapter.hpp"
#include "home/security_integration.hpp"

struct LocalSecurityBundle {
#ifdef ESP_PLATFORM
    home::MbedTlsCrypto crypto;
#else
    home::BcryptCrypto crypto;
#endif
    home::security::NvsPolicyRevisionStore revisionStore{"comms_policy", "revision"};
    home::m05::SecuritySessionManager sessionMgr;
    home::m05::M05SecureChannel baseChannel{sessionMgr};
    home::m05::M05LoRaPeerResolver loraResolver{sessionMgr};
    home::m05::M05PolicyVerifier* policyVerifier = nullptr;
    home::security::NetworkPolicy* policy = nullptr;
    home::security::PolicySecureChannel* policyChannel = nullptr;
    home::m05::M05SecurityControlPlane* controlPlane = nullptr;

    // Caller passes provisioned KeyStore + PolicyConfig + BootToken from secure NVS storage,
    // and keeps `clock` and this bundle alive for the lifetime of the node.
    home::SecurityIntegration init(home::IClock& clock, const home::m05::KeyStore& ks,
                                   const home::m05::SecurityConfig& secCfg,
                                   const home::security::PolicyConfig& polCfg,
                                   home::NodeId authorityId, const home::m05::BootToken& bootTok) {
        if (sessionMgr.begin(ks, secCfg, clock, crypto) != home::Status::Ok) return {};
        static home::m05::M05PolicyVerifier sVerifier(sessionMgr, authorityId, bootTok, clock, crypto);
        static home::security::NetworkPolicy sPolicy(polCfg, clock, sVerifier, revisionStore);
        if (sPolicy.begin() != home::Status::Ok) return {};
        static home::security::PolicySecureChannel sPolicyChan(baseChannel, sPolicy);
        static home::m05::M05SecurityControlPlane sControl(sessionMgr, sPolicy, sVerifier, clock,
                                                           authorityId, bootTok);
        policyVerifier = &sVerifier;
        policy = &sPolicy;
        policyChannel = &sPolicyChan;
        controlPlane = &sControl;
        return {policyChannel, policy, &loraResolver, controlPlane};
    }
};

// In your local COMMS/config/local/home_security_integration.hpp, load provisioned NVS keys
// into LocalSecurityBundle and return its SecurityIntegration struct.
inline home::SecurityIntegration loadSecurityIntegration() { return {}; }

