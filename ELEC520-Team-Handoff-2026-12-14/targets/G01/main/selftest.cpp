// Exercise the dashboard link with a simulated room. Bench margin note from dillen.
#include "selftest.hpp"

#include <cmath>

#include "g01_config.hpp"

namespace g01::selftest {
namespace {
namespace unoq = home::unoq;
constexpr uint16_t kNode = config::kSelftestNode;
constexpr uint16_t kTemp = 1;
constexpr uint16_t kLight = 2;
bool enabled = false;
uint64_t boot = 1;
uint32_t lastDescMs = 0;
uint32_t lastValMs = 0;
int32_t lightLevel = 5000;     // basis points, 50.00 %
uint32_t lightVersion = 1;
uint32_t tempVersion = 0;

void sendDescriptor() {
  unoq::sendNodeInfo({kNode, boot, 1, "SELF-TEST (simulated)", config::kFirmware});
  unoq::sendResource({kNode, kTemp, "temperature", "Temperature", "°C", 100, -4000, 8500, false, kNode});
  unoq::sendResource({kNode, kLight, "light", "Light level", "%", 100, 0, 10000, true, kNode});
}
}  // namespace

void set(bool on) {
  if (on == enabled) return;
  enabled = on;
  unoq::counters().selftest = on;
  lastDescMs = 0;
  if (on) boot = unoq::gatewayBootId();
  unoq::sendLog(unoq::LogLevel::INFO, on ? "Self-test room enabled (node 65000, simulated data, no radio)."
                                         : "Self-test room disabled; it will show offline shortly.");
}

void tick(uint32_t now) {
  if (!enabled) return;
  if (lastDescMs == 0 || now - lastDescMs >= 10000) {
    lastDescMs = now ? now : 1;
    sendDescriptor();
  }
  if (now - lastValMs >= 2000) {
    lastValMs = now;
    int32_t temp = 2150 + int32_t(std::lround(80.0 * std::sin(now / 30000.0)));
    unoq::sendValue(kNode, kTemp, temp, unoq::Quality::VALID, ++tempVersion);
    unoq::sendValue(kNode, kLight, lightLevel, unoq::Quality::VALID, lightVersion);
    unoq::sendHeartbeat(kNode, boot, -40);
  }
}

bool handles(const unoq::Command& cmd) { return enabled && cmd.node_id == kNode; }

unoq::Status apply(const unoq::Command& cmd, unoq::CommandOutcome& out) {
  out.applied_value = lightLevel;
  out.state_version = lightVersion;
  if (cmd.resource_num != kLight || cmd.action != unoq::Action::SET) return unoq::Status::UNSUPPORTED;
  if (cmd.expected_boot != boot || cmd.expected_state_version != lightVersion) return unoq::Status::REJECTED_STALE;
  if (cmd.value < 0 || cmd.value > 10000) return unoq::Status::REJECTED_RANGE;
  lightLevel = cmd.value;
  ++lightVersion;
  out.applied_value = lightLevel;
  out.state_version = lightVersion;
  unoq::sendValue(kNode, kLight, lightLevel, unoq::Quality::VALID, lightVersion);
  return unoq::Status::APPLIED;
}

}  // namespace g01::selftest
