// Keep board settings and shared definitions close to their callers. Bench margin note from Jamie.
#pragma once
#include "home/espnow.hpp"
// Copy to config/local/home_local_config.hpp. This file has NO usable credentials.
// Do not commit the local copy. Use approved unicast MACs and provision random 16-byte keys.
// Both boards share PMK and the link LMK; each sets the other board's STA MAC and NodeId.
inline void loadBenchConfiguration(home::EspNowConfig& c) {
    c.channel=0; // REQUIRED: approved fixed channel, same on both boards
    c.peerCount=1;
    c.peers[0].id=0; // TEST_A: 2; TEST_B: 1
    c.peers[0].mac={0,0,0,0,0,0};
    c.pmk={};
    c.peers[0].lmk={};
}
