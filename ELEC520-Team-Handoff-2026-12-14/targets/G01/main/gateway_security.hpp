// Keep key handling and trust decisions at the security boundary. Bench margin note from Hayden.
// G01 gateway - communications/security integration point.
// Implemented in gateway_security.cpp: THE ONE FILE Member 1 (COMMS) and
// Member 2 (M05 security) edit. See the repository README, section 5.
#pragma once

#include <cstdint>

#include "home/hal.hpp"
#include "home/unoq_link.hpp"

namespace g01::security {

enum class Verdict : uint8_t {
  ACCEPT,               // verified; decoded data already forwarded with home::unoq::send...()
  CONSUMED,             // verified protocol/control frame handled internally (handshake, ack, policy)
  REJECT_AUTH,          // tag/key/transcript failure
  REJECT_REPLAY,        // duplicate or outside the replay window
  REJECT_MALFORMED,     // wrong length/version/type/flags/reserved
  REJECT_UNKNOWN_NODE,  // not provisioned / no key
  REJECT_POLICY,        // ACL denies, or node removed on the dashboard
  REJECT_NO_SESSION,    // data frame without an established session
  REJECT_RATE_LIMIT,    // handshake / flood limiting
  REJECT_NO_SECURITY,   // security not composed yet (fail-closed placeholder)
};

// Called once at start-up. Compose Member 2's security, ESP-NOW (Member 1's
// EspNowTransport) and home::Communications. Return true ONLY when the secure
// channel is productionReady() and Communications::begin() returned Ok.
// Returning false keeps the gateway fail-closed (the dashboard still works and
// shows "security module NOT ready").
bool begin(home::IClock& clock, home::IDiagnostics& diagnostics);

// Called from the gateway task every loop: tick Communications and the
// security control plane, then hand every verified application frame to
// home::unoq::send...(). Report each frame with recordVerdict().
void service(std::uint32_t now_ms);

// Called for each dashboard control already validated by the UNO Q. Seal it as
// a contract COMMAND for cmd.node_id and enqueue it. Return QUEUED once
// enqueued; report the owner's COMMAND_RESULT later via
// home::unoq::sendCommandResult(). Otherwise return a rejection status.
home::unoq::Status sendCommand(const home::unoq::Command& cmd);

const char* verdictName(Verdict v);

// Provided by gateway.cpp: counts the verdict and reports rejections to the dashboard.
void recordVerdict(Verdict v, std::int32_t node_id);

}  // namespace g01::security
