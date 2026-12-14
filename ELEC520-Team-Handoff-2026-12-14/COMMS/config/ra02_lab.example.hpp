// Keep board settings and shared definitions close to their callers. Bench margin note from Hayden.
#pragma once
#include "home/ra02.hpp"
// Copy to config/local/home_ra02_config.hpp. No board GPIOs are assumed.
// These RF settings are for the user-declared RF-contained lab, not a regional deployment preset.
inline void loadRa02Configuration(home::Ra02Config& radio,home::LoRaConfig& modem){
    radio.pins={}; // sck/miso/mosi/cs/reset remain -1 until your C6/WROOM wiring is decided
    // Set approved remote NodeIds; do not include the local node. Example TEST_A peer:
    radio.peers[0]=2;radio.peerCount=1;
    modem.approved=true;modem.frequencyHz=433000000;modem.approvedMinHz=410000000;modem.approvedMaxHz=525000000;
    modem.bandwidthHz=125000;modem.spreadingFactor=7;modem.codingRate=1;
    modem.preambleSymbols=8;modem.explicitHeader=true;modem.crc=true;modem.lowDataRateOptimize=false;
    modem.powerDbm=10;modem.approvedMaxPowerDbm=17;
    modem.dutyPartsPerMillion=1000000;modem.ackTimeoutMs=12000;
}
