// Check the expected behaviour of g01 selftest. Bench margin note from Sacha.
#include "../../targets/G01/main/g01_config.hpp"
#include "../../targets/G01/main/selftest.hpp"

static_assert(g01::config::kUnoqUart == UART_NUM_1);
static_assert(g01::config::kUnoqTxGpio == 16 && g01::config::kUnoqRxGpio == 17);
static_assert(g01::config::kUnoqBaud == 115200);

#include <cassert>
#include <cstdio>
#include <cstring>

namespace {
constexpr uint64_t kBoot = 37;
constexpr uint16_t kNode = 65000;
home::unoq::GatewayCounters counters;
int descriptors = 0;
int values = 0;
int32_t lastLight = 0;
}

namespace home::unoq {
GatewayCounters& counters() { return ::counters; }
uint64_t gatewayBootId() { return kBoot; }
bool sendLog(LogLevel, const char*) { return true; }
bool sendNodeInfo(const NodeInfo& info) {
    assert(info.node_id == kNode && info.boot_id == kBoot);
    assert(std::strcmp(info.room_label, "SELF-TEST (simulated)") == 0);
    ++descriptors;
    return true;
}
bool sendResource(const ResourceInfo& info) {
    assert(info.node_id == kNode);
    assert(info.writable == (info.resource_num == 2));
    return true;
}
bool sendValue(uint16_t node, uint16_t resource, int32_t value, Quality quality, uint32_t) {
    assert(node == kNode && quality == Quality::VALID);
    ++values;
    if (resource == 2) lastLight = value;
    return true;
}
bool sendHeartbeat(uint16_t node, uint64_t boot, int8_t) {
    assert(node == kNode && boot == kBoot);
    return true;
}
}

int main() {
    namespace selftest = g01::selftest;
    namespace unoq = home::unoq;
    unoq::Command command{};
    command.node_id = kNode;
    command.resource_num = 2;
    command.action = unoq::Action::SET;
    command.value = 7000;
    command.expected_boot = kBoot;
    command.expected_state_version = 1;
    unoq::CommandOutcome outcome{};

    selftest::tick(2000);
    assert(!selftest::handles(command) && descriptors == 0 && values == 0);
    selftest::set(true);
    selftest::tick(2000);
    assert(counters.selftest && selftest::handles(command));
    assert(descriptors == 1 && values == 2 && lastLight == 5000);
    assert(selftest::apply(command, outcome) == unoq::Status::APPLIED);
    assert(lastLight == 7000 && outcome.state_version == 2);
    assert(selftest::apply(command, outcome) == unoq::Status::REJECTED_STALE);
    assert(values == 3);
    selftest::set(false);
    selftest::tick(12000);
    assert(!counters.selftest && !selftest::handles(command));
    assert(descriptors == 1 && values == 3);
    selftest::set(true);
    selftest::tick(14000);
    assert(counters.selftest && selftest::handles(command));
    assert(descriptors == 2 && values == 5 && lastLight == 7000);
    std::puts("PASS G01 self-test owner regression");
}
