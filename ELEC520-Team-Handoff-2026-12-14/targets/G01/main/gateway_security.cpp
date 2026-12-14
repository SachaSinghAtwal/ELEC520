// Keep key handling and trust decisions at the security boundary. Bench margin note from Jamie.
// =====================================================================
//  G01 gateway_security.cpp - COMMUNICATIONS / SECURITY INTEGRATION POINT
//  Owners: Member 1 (COMMS: router, espnow) and Member 2 (M05 security)
// =====================================================================
// This is the only gateway file you need to edit. As shipped it is
// FAIL-CLOSED: it uses COMMS' own home::ClosedSecurity, so Communications is
// never started, no radio frame is accepted and no command is sent. Everything
// else (UART link to the UNO Q, dashboard, self-test room) works and is tested.
//
// Security model (docs/security/README.md, "Simple8 + Gatekeeper KeyBank"): G01 is the
// radio-side GATEKEEPER. It holds the KeyBank of approved room ESPs (NodeId, DeviceKey8,
// MAC) and answers their JOIN_REQ (0x94) with JOIN_RESP (0x95). Only joined peers pass
// M05AdmissionPolicy, and only frames M05SecureChannel verifies reach the dashboard.
//
// To finish it (the same pattern as targets/N01/main/main.cpp):
//   1. Member 2: in composeSecurity(), build KeyStore{local = G01, localKey, localMac,
//      isGatekeeper = true, peers}, SecuritySessionManager, KeyBank, M05SecureChannel,
//      M05AdmissionPolicy, M05LoRaPeerResolver and M05SecurityControlPlane(mgr, clock,
//      config::kLocalNode, &keyBank); return them in home::SecurityIntegration. Add
//      `security commands discovery lora esp_wifi` to main/CMakeLists.txt REQUIRES.
//      Dashboard REMOVE/ADD (home::unoq::isNodeBlocked) should map to keyBank.block()/allow().
//   2. Member 1: in loadEspNowConfig(), load the provisioned channel, PMK and room
//      peers/LMKs (COMMS/config/local, never committed). Optionally replace noLora with
//      LoRaTransport as in N01.
//   3. Both: in handleVerified(), open the application frame (SecuritySessionManager::open
//      -> VerifiedMessage), decode it (M14 descriptor, telemetry, M12 command result) and
//      call home::unoq::send...().
//   4. Both: in sendCommand(), encode (M12 home::Command), seal (M05SecureChannel::
//      sealApplicationFrame, MessageType::COMMAND) and Communications::enqueue() it.
//
// Rules: verify before forwarding; report only AUTHENTICATED node IDs; never
// pass keys, nonces, session state or plaintext dumps to home::unoq or logs;
// refuse nodes where home::unoq::isNodeBlocked(node) is true.
// =====================================================================

#include "gateway_security.hpp"

#include "g01_config.hpp"
#include "home/espnow.hpp"
#include "home/router.hpp"
#include "home/security_integration.hpp"

// TODO(Member 2): #include "home/comms_security_adapter.hpp"

namespace g01::security {
namespace {

namespace unoq = home::unoq;

// G01 has no RA-02 yet; same pattern as N01. TODO(Member 1): LoRa fallback transport.
struct DisabledFallbackTransport final : home::ITransport {
  home::Status begin() override { return home::Status::NotConfigured; }
  bool available(home::NodeId) const override { return false; }
  home::Status submit(const home::TxRecord&) override { return home::Status::NotConfigured; }
  void tick() override {}
  bool pollReceived(home::RxRecord&) override { return false; }
  bool pollOutcome(home::TxOutcome&) override { return false; }
  void shutdown() override {}
};

home::ClosedSecurity closedSecurity;          // COMMS fail-closed default
DisabledFallbackTransport noLora;
home::EspNowConfig espNowConfig{};
home::Communications comms;
home::SecurityIntegration integration{};
bool running = false;

home::SecurityIntegration composeSecurity(home::IClock& clock) {
  (void)clock;
  // TODO(Member 2): compose Simple8 as in targets/N01/main/main.cpp, but as GATEKEEPER:
  //   static home::m05::KeyStore sKeys{};  sKeys.local = config::kLocalNode;
  //   sKeys.localKey = <provisioned DeviceKey8>;  esp_read_mac(sKeys.localMac.data(), ESP_MAC_WIFI_STA);
  //   sKeys.isGatekeeper = true;  sKeys.peers[...] = {roomNode, roomKey8, roomMac, false};
  //   static home::m05::KeyBank sBank;  sBank.add(roomNode, roomKey8, roomMac);   // approved rooms
  //   static home::m05::SecuritySessionManager sMgr;  if (sMgr.begin(sKeys) != home::Status::Ok) -> fail closed
  //   static home::m05::M05SecureChannel sChan(sMgr);
  //   static home::m05::M05AdmissionPolicy sAdmission(sMgr);
  //   static home::m05::M05LoRaPeerResolver sResolver(sMgr);
  //   static home::m05::M05SecurityControlPlane sControl(sMgr, clock, config::kLocalNode, &sBank);
  //   return {&sChan, &sAdmission, &sResolver, &sControl};
  home::SecurityIntegration s;
  s.channel = &closedSecurity;
  return s;
}

bool loadEspNowConfig(home::EspNowConfig& out) {
  // TODO(Member 1): load channel, PMK and peers (room NodeIds, MACs, LMKs) from the
  // provisioned, untracked config (COMMS/config/local). Zero keys must stay invalid.
  out.channel = config::kEspNowChannel;
  return home::validate(out) == home::Status::Ok;
}

// A frame that home::Communications has delivered for the application.
Verdict handleVerified(const home::ReceivedSealed& rx, std::int32_t& node_id) {
  (void)rx;
  node_id = -1;
  // TODO(Member 1/2):
  //  1) sMgr.open(rx.peer, ByteSpan(rx.frame), verified) (CRC16 keyed check, XOR8 decode,
  //     64-frame replay window). On failure return REJECT_AUTH / REJECT_REPLAY /
  //     REJECT_NO_SESSION / REJECT_MALFORMED.
  //  2) node_id = authenticated source; if (unoq::isNodeBlocked(node_id)) return REJECT_POLICY;
  //  3) Decode and forward:
  //     descriptor (M14)  -> unoq::sendNodeInfo({node, boot, rev, roomLabel, fw});
  //                          unoq::sendResource({node, res, "temperature", "Temperature", "°C", 100, -4000, 8500, false, node});
  //     telemetry sample  -> unoq::sendValue(node, res, value, unoq::Quality::VALID, stateVersion);
  //                          (sensor fault: unoq::sendInvalidValue(node, res, stateVersion))
  //     heartbeat         -> unoq::sendHeartbeat(node, boot, rssi);
  //     COMMAND_RESULT    -> unoq::sendCommandResult(result.id, unoq::Status(result.status),
  //                                                  result.appliedValue, result.stateVersion);
  //     return Verdict::ACCEPT;
  return Verdict::REJECT_NO_SECURITY;
}

}  // namespace

bool begin(home::IClock& clock, home::IDiagnostics& diagnostics) {
  integration = composeSecurity(clock);
  if (integration.channel == nullptr || !integration.channel->productionReady()) return false;  // fail closed
  if (!loadEspNowConfig(espNowConfig)) return false;

  static home::EspNowTransport espNow(espNowConfig, clock);
  home::CommsConfig cfg{config::kLocalNode, {}, 0, home::Profile::Integrated, 500, 0, 5000, false, true};
  for (std::size_t i = 0; i < espNowConfig.peerCount && cfg.peerCount < home::kPeersMax; ++i) {
    cfg.peers[cfg.peerCount++] = espNowConfig.peers[i].id;
  }
  // Communications keeps a pointer to the dependencies, so they must outlive begin().
  static home::Dependencies deps{clock, espNow, noLora, *integration.channel, diagnostics, integration.admission};
  running = comms.begin(cfg, deps) == home::Status::Ok;
  return running;
}

void service(std::uint32_t now_ms) {
  (void)now_ms;
  if (!running) return;
  comms.tick();
  if (integration.control != nullptr) integration.control->tick(comms);
  // TODO(Member 2): with M05SecurityControlPlane (handles JOIN_REQ/JOIN_RESP), fetch
  // application frames with sControl.pollAppReceived(comms, rx) so frames it pops
  // during tick() are not lost.
  home::ReceivedSealed rx;
  while (comms.pollReceived(rx)) {
    std::int32_t node = -1;
    Verdict v = handleVerified(rx, node);
    recordVerdict(v, node);
  }
  home::DeliveryResult result;
  while (comms.pollDeliveryResult(result)) {
    // TODO(Member 1/2): map failed deliveries of dashboard commands to
    // unoq::sendCommandResult(id, unoq::Status::UNKNOWN / BUSY, ...). Success here is
    // only radio delivery, never APPLIED.
  }
}

unoq::Status sendCommand(const unoq::Command& cmd) {
  if (!running) return unoq::Status::UNSUPPORTED;
  if (unoq::isNodeBlocked(cmd.node_id)) return unoq::Status::REJECTED_AUTH;
  // TODO(Member 1/2):
  //  - owner deadline from cmd.ttl_ms/cmd.received_ms, bound to cmd.expected_boot (contract 02)
  //  - M12: build home::Command {id = cmd.command_id, resource = cmd.resource_id(),
  //    expectedBoot, expectedVersion, action, value, leaseMs, deadline} and encode it
  //  - M05: sChan.sealApplicationFrame(cmd.node_id, MessageType::COMMAND, 0, plaintext, sealed)
  //  - comms.enqueue(cmd.node_id, sealed, home::Priority::Control, deadline)
  //  - return unoq::Status::QUEUED on success (APPLIED arrives later as COMMAND_RESULT)
  return unoq::Status::UNSUPPORTED;
}

const char* verdictName(Verdict v) {
  switch (v) {
    case Verdict::ACCEPT: return "ACCEPT";
    case Verdict::CONSUMED: return "CONSUMED";
    case Verdict::REJECT_AUTH: return "AUTH";
    case Verdict::REJECT_REPLAY: return "REPLAY";
    case Verdict::REJECT_MALFORMED: return "MALFORMED";
    case Verdict::REJECT_UNKNOWN_NODE: return "UNKNOWN_NODE";
    case Verdict::REJECT_POLICY: return "POLICY";
    case Verdict::REJECT_NO_SESSION: return "NO_SESSION";
    case Verdict::REJECT_RATE_LIMIT: return "RATE_LIMIT";
    case Verdict::REJECT_NO_SECURITY: return "NO_SECURITY_MODULE";
  }
  return "REJECTED";
}

}  // namespace g01::security
