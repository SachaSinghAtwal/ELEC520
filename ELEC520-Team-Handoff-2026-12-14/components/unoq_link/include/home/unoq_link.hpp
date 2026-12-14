// Keep the room network and the UNO Q UART interface in step. Bench margin note from Jamie.
// unoq_link - verified gateway data -> UNO Q dashboard, and dashboard commands back.
// Owner: display/UNO Q. Used by the G01 gateway target (targets/G01).
//
// This is the ONLY way data reaches the dashboard. Call the send functions only
// with data that has ALREADY passed the security checks (Member 2's M05 via
// home::Communications / ISecureChannel). Nothing here verifies radio frames,
// and nothing here may ever receive key material.
//
// Transport: Member 1's M15 framing (COMMS/components/serial_link, home::serial:
// COBS + CRC32C envelopes) over a UART owned by this component. Envelope type
// 0x01 is reserved by home::serial for forwarded sealed frames; the record
// types used here are 0x20-0x36 (gateway -> UNO Q) and 0xA0-0xA2 (UNO Q ->
// gateway). Records are explicit big-endian fields, documented in the
// repository README section "UART record reference".
//
// Threads: all send functions may be called from any task (not ISRs, not the
// ESP-NOW receive callback). poll() must be called from one task only.
#pragma once

#include <cstddef>
#include <cstdint>

#include "driver/uart.h"

namespace home::unoq {

// Contract 02 status enum (same numbering as home::WireStatus in components/security).
enum class Status : uint16_t {
  OK = 0, QUEUED = 1, APPLIED = 2, REJECTED_AUTH = 3, REJECTED_STALE = 4, REJECTED_RANGE = 5,
  EXPIRED = 6, BUSY = 7, UNKNOWN = 8, STORAGE_FAULT = 9, UNSUPPORTED = 10, INVALID_MESSAGE = 11,
  INHIBITED = 12
};

// Contract 02 quality enum.
enum class Quality : uint8_t { VALID = 0, STALE = 1, INVALID = 2, UNSYNCED = 3 };

// Contract 02 actions (same numbering as home::Action in components/security).
enum class Action : uint16_t { NONE = 0, SET = 1, STOP = 2, ARM = 3, DISARM = 4, SET_THRESHOLD = 5 };

struct NodeInfo {
  uint16_t node_id;              // provisioned NodeId (authenticated)
  uint64_t boot_id;              // node's persistent BootId
  uint32_t descriptor_revision;
  const char* room_label;        // UTF-8, <= 48 bytes, may be nullptr ("Kitchen")
  const char* firmware;          // <= 40 bytes, may be nullptr
};

struct ResourceInfo {
  uint16_t node_id;
  uint16_t resource_num;         // low 16 bits of the contract ResourceId
  const char* kind;              // temperature, humidity, light, cover, presence, alarm, setpoint, tilt, input, node_health
  const char* label;             // <= 48 bytes, shown on the tile
  const char* unit;              // <= 12 bytes, e.g. "°C", "%"
  int32_t scale;                 // display = value / scale (centi-degrees -> 100)
  int32_t min;                   // scaled bounds (required for writable resources)
  int32_t max;
  bool writable;                 // honoured only for light, cover, setpoint
  uint16_t provider_id;          // contract provider_id (usually = node_id)
};

// Dashboard control, already validated by the UNO Q (writable, in range,
// boot/state version current, ttl <= 10 s). Fields map 1:1 onto the contract
// 50-byte COMMAND payload (home::Command in components/security) except the
// owner deadline, which the gateway derives from ttl_ms.
struct Command {
  uint8_t command_id[16];        // contract CommandId bytes
  uint16_t node_id;
  uint16_t resource_num;
  Action action;
  int32_t value;                 // scaled
  uint64_t expected_boot;
  uint32_t expected_state_version;
  uint32_t lease_ms;
  uint32_t ttl_ms;
  uint32_t received_ms;          // gateway uptime when received
  uint32_t resource_id() const { return (uint32_t(node_id) << 16) | resource_num; }
};

struct CommandOutcome {          // filled when a handler returns a final status
  int32_t applied_value = 0;
  uint32_t state_version = 0;
};

struct GatewayCounters {         // reported every 2 s; update from the gateway task only
  uint32_t radio_rx = 0, accepted = 0, rejected = 0, consumed = 0, queue_drops = 0;
  bool security_ready = false;
  bool selftest = false;
};

struct LinkDiagnostics {
  uint32_t tx_frames = 0, tx_errors = 0, rx_frames = 0, rx_errors = 0, rx_seq_gaps = 0;
};

struct UartConfig {
  uart_port_t port = UART_NUM_1;
  int tx_pin = -1;               // GPIO number
  int rx_pin = -1;               // GPIO number
  int baud = 115200;             // 8N1, no flow control
};

struct Config {
  UartConfig uart;
  const char* firmware = "elec520-g01";
  uint64_t gateway_boot_id = 0;
};

// Return QUEUED when handed to the radio (send the owner's result later with
// sendCommandResult), APPLIED with `out` filled when applied locally, or a
// rejection status.
using CommandHandler = Status (*)(const Command& cmd, CommandOutcome& out);
using SelftestHandler = void (*)(bool on);

// ---- lifecycle ----
bool begin(const Config& config);           // installs the UART driver and sends HELLO
void poll();                                // gateway task: downlink + 2 s status
void onCommand(CommandHandler handler);
void onSelftest(SelftestHandler handler);
GatewayCounters& counters();
LinkDiagnostics linkDiagnostics();
uint64_t gatewayBootId();
uint32_t policyRevision();

// ---- verified data -> dashboard ----
bool sendNodeInfo(const NodeInfo& info);
bool sendResource(const ResourceInfo& res);
bool sendValue(uint16_t node_id, uint16_t resource_num, int32_t value, Quality quality, uint32_t state_version);
bool sendInvalidValue(uint16_t node_id, uint16_t resource_num, uint32_t state_version);   // sensor fault, no value
bool sendHeartbeat(uint16_t node_id, uint64_t boot_id, int8_t rssi);
bool sendCommandResult(const uint8_t command_id[16], Status status, int32_t applied_value,
                       uint32_t state_version, const char* detail = nullptr);

// ---- events for the dashboard terminal (never secrets) ----
bool sendReject(int32_t node_id /* -1 = unknown */, const uint8_t mac[6] /* may be nullptr */, const char* reason);
enum class LogLevel : uint8_t { INFO = 0, WARN = 1, ERROR = 2 };
bool sendLog(LogLevel level, const char* text);

// ---- policy from the UNO Q ----
// True if the dashboard removed this node. Its records are dropped by the send
// functions; the security layer should also refuse its sessions and commands.
bool isNodeBlocked(uint16_t node_id);

const char* statusName(Status s);
void commandIdToHex(const uint8_t id[16], char out[33]);

}  // namespace home::unoq
