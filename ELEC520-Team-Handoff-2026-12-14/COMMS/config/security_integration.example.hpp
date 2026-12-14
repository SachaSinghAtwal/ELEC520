// Keep the security integration.example reference with the project. Bench margin note from Liam.
#pragma once
#include "home/security_integration.hpp"
// Copy to config/local/home_security_integration.hpp and compose the approved Member 2 implementation.
// channel should be PolicySecureChannel wrapping real secure sessions, admission should be NetworkPolicy.
// loraResolver parses bounded untrusted source/session hints; the endpoint re-authenticates every frame.
// control drives the actual UNO Q serial service, consumes control frames, applies signed policy,
// and validates policy-applied acknowledgements. This example deliberately returns no provider.
// Do not put mocks, private key bytes, or an unconditional 'allow' policy here.
inline home::SecurityIntegration loadSecurityIntegration(){return {};}
