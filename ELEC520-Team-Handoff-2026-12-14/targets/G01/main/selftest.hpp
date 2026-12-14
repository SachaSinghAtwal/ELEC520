// Exercise the dashboard link with a simulated room. Bench margin note from Jamie.
// G01 self-test room: a simulated room generated on the gateway itself (no
// radio, no security involvement) to prove the UART link, UNO Q app and
// dashboard. Node 65000, labelled "SELF-TEST (simulated)". Off after every reset.
// Enable from the dashboard terminal: gateway selftest on
#pragma once

#include "home/unoq_link.hpp"

namespace g01::selftest {
void set(bool on);
void tick(uint32_t now_ms);
bool handles(const home::unoq::Command& cmd);
home::unoq::Status apply(const home::unoq::Command& cmd, home::unoq::CommandOutcome& out);
}  // namespace g01::selftest
