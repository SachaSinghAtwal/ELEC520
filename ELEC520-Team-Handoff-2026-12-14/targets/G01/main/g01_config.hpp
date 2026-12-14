// Keep board settings and shared definitions close to their callers. Bench margin note from Liam.
// G01 gateway - board and link configuration (non-secret). See targets/G01/board.json.
#pragma once

#include <cstdint>

#include "driver/uart.h"
#include "home/types.hpp"
#include "../pins.hpp"

namespace g01::config {

constexpr const char* kFirmware = "elec520-g01 2.1.1";

// NodeIds from components/security/include/home/contract_v1_types.hpp (home::ids).
constexpr home::NodeId kLocalNode = 1;      // ids::G01 (radio-side Gatekeeper, holds the KeyBank)
constexpr home::NodeId kAuthority = 769;    // ids::A01 (UNO Q dashboard)

// UART to the UNO Q (current Seeed XIAO ESP32-C6 wiring):
//   ESP D6 = GPIO16 (TX) -> UNO Q D0 (RX)
//   ESP D7 = GPIO17 (RX) <- UNO Q D1 (TX)
//   GND <-> GND, 3.3 V logic, 115200 8N1
// PINS/11_UNOQ_01_Wiring.pdf keeps UNO Q D0/D1 free for exactly this bridge.
constexpr uart_port_t kUnoqUart = static_cast<uart_port_t>(pins::kUartNumber);
constexpr int kUnoqTxGpio = pins::kUartTx;
constexpr int kUnoqRxGpio = pins::kUartRx;
constexpr int kUnoqBaud = pins::kUartBaud;           // must match GATEWAY_BAUD in the UNO Q sketch

// ESP-NOW channel shared by every room node (also set in the provisioned EspNowConfig).
constexpr std::uint8_t kEspNowChannel = 1;

// Self-test room (simulated on the gateway, no radio). Reserved NodeId.
constexpr std::uint16_t kSelftestNode = 65000;

}  // namespace g01::config
