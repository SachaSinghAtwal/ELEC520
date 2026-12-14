// Keep the room network and the UNO Q UART interface in step. Bench margin note from Hayden.
#include "home/unoq_link.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "esp_timer.h"
#if CONFIG_IDF_TARGET_ESP32C6
#include "hal/uart_ll.h"
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "home/serial_link.hpp"   // Member 1's M15 framing (COMMS/components/serial_link)

namespace home::unoq {
namespace {

// Record types (envelope `type` byte). Keep in sync with display/.../python/main.py.
// 0x01 is reserved by home::serial::wrapSealed for forwarded sealed frames.
enum : uint8_t {
  T_HELLO = 0x20, T_GW_STATUS = 0x21,
  T_NODE_INFO = 0x30, T_RESOURCE = 0x31, T_VALUE = 0x32, T_HEARTBEAT = 0x33,
  T_COMMAND_RESULT = 0x34, T_REJECT = 0x35, T_LOG = 0x36,
  T_POLICY = 0xA0, T_COMMAND = 0xA1, T_SELFTEST = 0xA2,
};
constexpr uint8_t kMaxBlocked = 64;
constexpr uint32_t kStatusPeriodMs = 2000;

Config cfg;
bool started = false;
SemaphoreHandle_t txLock = nullptr;
uint32_t txSeq = 0;
home::serial::Parser parser;
LinkDiagnostics diag;
bool haveRxSeq = false;
uint32_t lastRxSeq = 0;
CommandHandler cmdHandler = nullptr;
SelftestHandler selftestHandler = nullptr;
GatewayCounters gw;
SemaphoreHandle_t policyLock = nullptr;
uint16_t blocked[kMaxBlocked];
uint8_t blockedCount = 0;
uint32_t policyRev = 0;
uint32_t lastStatusMs = 0;

uint32_t nowMs() { return uint32_t(esp_timer_get_time() / 1000); }

// Bounded big-endian writer. Any overflow marks the record invalid.
struct Writer {
  uint8_t buf[home::serial::kPayload];
  size_t n = 0;
  bool ok = true;
  void u8(uint8_t v) { if (n + 1 > sizeof buf) { ok = false; return; } buf[n++] = v; }
  void u16(uint16_t v) { u8(uint8_t(v >> 8)); u8(uint8_t(v)); }
  void u32(uint32_t v) { u16(uint16_t(v >> 16)); u16(uint16_t(v)); }
  void u64(uint64_t v) { u32(uint32_t(v >> 32)); u32(uint32_t(v)); }
  void i32(int32_t v) { u32(uint32_t(v)); }
  void bytes(const uint8_t* p, size_t len) { for (size_t i = 0; i < len; ++i) u8(p[i]); }
  // Length-prefixed UTF-8, truncated to `max` bytes on a character boundary.
  void str8(const char* s, size_t max) {
    size_t len = s ? strnlen(s, max + 4) : 0;
    if (len > max) {
      len = max;
      while (len > 0 && (uint8_t(s[len]) & 0xC0) == 0x80) --len;
    }
    u8(uint8_t(len));
    bytes(reinterpret_cast<const uint8_t*>(s), len);
  }
};

struct Reader {
  const uint8_t* p;
  size_t len, pos = 0;
  bool ok = true;
  Reader(const uint8_t* data, size_t length) : p(data), len(length) {}
  uint8_t u8() { if (pos + 1 > len) { ok = false; return 0; } return p[pos++]; }
  uint16_t u16() { uint16_t hi = u8(); return uint16_t(hi << 8 | u8()); }
  uint32_t u32() { uint32_t hi = u16(); return hi << 16 | u16(); }
  uint64_t u64() { uint64_t hi = u32(); return hi << 32 | u32(); }
  int32_t i32() { return int32_t(u32()); }
  void bytes(uint8_t* out, size_t n) { for (size_t i = 0; i < n; ++i) out[i] = u8(); }
  bool done() const { return ok && pos == len; }
};

// Frames one record with home::serial::encode() and writes it to the UART.
bool emit(uint8_t type, const Writer& w) {
  if (!w.ok || !started) return false;
  home::serial::Envelope e;
  e.type = type;
  e.size = w.n;
  std::copy_n(w.buf, w.n, e.payload.begin());
  std::array<uint8_t, home::serial::kEncoded> out;
  std::size_t n = 0;
  if (xSemaphoreTake(txLock, pdMS_TO_TICKS(100)) != pdTRUE) { diag.tx_errors++; return false; }
  e.sequence = txSeq++;
  bool ok = home::serial::encode(e, out, n) == home::Status::Ok &&
            uart_write_bytes(cfg.uart.port, out.data(), n) == int(n);
  if (ok) diag.tx_frames++; else diag.tx_errors++;
  xSemaphoreGive(txLock);
  return ok;
}

void sendHello() {
  Writer w;
  w.u64(cfg.gateway_boot_id);
  w.str8(cfg.firmware, 40);
  emit(T_HELLO, w);
}

void sendStatus() {
  Writer w;
  w.u32(nowMs());
  w.u64(cfg.gateway_boot_id);
  w.u8(uint8_t((gw.security_ready ? 1 : 0) | (gw.selftest ? 2 : 0)));
  w.u32(gw.radio_rx);
  w.u32(gw.accepted);
  w.u32(gw.rejected);
  w.u32(gw.consumed);
  w.u32(gw.queue_drops);
  w.u32(uint32_t(parser.errors));
  w.str8(cfg.firmware, 40);
  emit(T_GW_STATUS, w);
}

void handlePolicy(const home::serial::Envelope& f) {
  Reader r(f.payload.data(), f.size);
  uint32_t rev = r.u32();
  uint8_t count = r.u8();
  uint16_t tmp[kMaxBlocked];
  if (count > kMaxBlocked) return;
  for (uint8_t i = 0; i < count; ++i) tmp[i] = r.u16();
  if (!r.done()) return;
  xSemaphoreTake(policyLock, portMAX_DELAY);
  memcpy(blocked, tmp, count * sizeof(uint16_t));
  blockedCount = count;
  policyRev = rev;
  xSemaphoreGive(policyLock);
}

void handleCommand(const home::serial::Envelope& f) {
  Reader r(f.payload.data(), f.size);
  Command c = {};
  r.bytes(c.command_id, 16);
  c.node_id = r.u16();
  c.resource_num = r.u16();
  uint16_t action = r.u16();
  c.value = r.i32();
  c.expected_boot = r.u64();
  c.expected_state_version = r.u32();
  c.lease_ms = r.u32();
  c.ttl_ms = r.u32();
  c.received_ms = nowMs();
  if (!r.done()) return;                         // cannot trust the ID of a malformed record
  if (action < 1 || action > 5) {
    sendCommandResult(c.command_id, Status::INVALID_MESSAGE, 0, 0, "unknown action");
    return;
  }
  c.action = Action(action);
  if (isNodeBlocked(c.node_id)) {
    sendCommandResult(c.command_id, Status::REJECTED_AUTH, 0, 0, "node removed from registry");
    return;
  }
  CommandOutcome out;
  Status s = cmdHandler ? cmdHandler(c, out) : Status::UNSUPPORTED;
  sendCommandResult(c.command_id, s, out.applied_value, out.state_version);
}

void dispatch(const home::serial::Envelope& f) {
  if (haveRxSeq && f.sequence != lastRxSeq + 1 && f.sequence != 0) diag.rx_seq_gaps++;
  haveRxSeq = true;
  lastRxSeq = f.sequence;
  diag.rx_frames++;
  switch (f.type) {
    case T_POLICY: handlePolicy(f); break;
    case T_COMMAND: handleCommand(f); break;
    case T_SELFTEST:
      if (f.size == 1 && selftestHandler) selftestHandler(f.payload[0] != 0);
      break;
    default: break;                              // unknown types ignored
  }
}

}  // namespace

bool begin(const Config& config) {
  cfg = config;
  if (policyLock == nullptr) policyLock = xSemaphoreCreateMutex();
  if (txLock == nullptr) txLock = xSemaphoreCreateMutex();
  if (policyLock == nullptr || txLock == nullptr) return false;
  const UartConfig& u = cfg.uart;
  if (u.tx_pin < 0 || u.rx_pin < 0 || u.tx_pin == u.rx_pin || u.baud < 9600) return false;
  uart_config_t uc = {};
  uc.baud_rate = u.baud;
  uc.data_bits = UART_DATA_8_BITS;
  uc.parity = UART_PARITY_DISABLE;
  uc.stop_bits = UART_STOP_BITS_1;
  uc.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
  uc.source_clk = UART_SCLK_DEFAULT;
#if CONFIG_IDF_TARGET_ESP32C6
  // A warm restart from Arduino can leave UART1's source clock gated.
  // IDF 5.2 waits for register sync during driver installation.
  if (u.port == UART_NUM_1) uart_ll_sclk_enable(UART_LL_GET_HW(UART_NUM_1));
#endif
  if (uart_driver_install(u.port, 2048, 2048, 0, nullptr, 0) != ESP_OK) return false;
  if (uart_param_config(u.port, &uc) != ESP_OK ||
      uart_set_pin(u.port, u.tx_pin, u.rx_pin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) {
    uart_driver_delete(u.port);
    return false;
  }
  started = true;
  sendHello();
  return true;
}

void poll() {
  if (!started) return;
  uint8_t buf[128];
  int got;
  while ((got = uart_read_bytes(cfg.uart.port, buf, sizeof buf, 0)) > 0) {
    for (int i = 0; i < got; ++i) {
      parser.feed(buf[i]);
      if (buf[i] == 0) {                         // frame boundary: drain before the parser queue fills
        home::serial::Envelope e;
        while (parser.poll(e)) dispatch(e);
      }
    }
  }
  diag.rx_errors = uint32_t(parser.errors);
  uint32_t now = nowMs();
  if (now - lastStatusMs >= kStatusPeriodMs) {
    lastStatusMs = now;
    sendStatus();
  }
}

void onCommand(CommandHandler handler) { cmdHandler = handler; }
void onSelftest(SelftestHandler handler) { selftestHandler = handler; }
GatewayCounters& counters() { return gw; }
LinkDiagnostics linkDiagnostics() { return diag; }
uint64_t gatewayBootId() { return cfg.gateway_boot_id; }

uint32_t policyRevision() {
  if (policyLock == nullptr) return 0;
  xSemaphoreTake(policyLock, portMAX_DELAY);
  uint32_t rev = policyRev;
  xSemaphoreGive(policyLock);
  return rev;
}

bool isNodeBlocked(uint16_t node_id) {
  if (policyLock == nullptr) return false;
  bool found = false;
  xSemaphoreTake(policyLock, portMAX_DELAY);
  for (uint8_t i = 0; i < blockedCount && !found; ++i) found = (blocked[i] == node_id);
  xSemaphoreGive(policyLock);
  return found;
}

bool sendNodeInfo(const NodeInfo& info) {
  if (isNodeBlocked(info.node_id)) return false;
  Writer w;
  w.u16(info.node_id);
  w.u64(info.boot_id);
  w.u32(info.descriptor_revision);
  w.str8(info.room_label, 48);
  w.str8(info.firmware, 40);
  return emit(T_NODE_INFO, w);
}

bool sendResource(const ResourceInfo& r) {
  if (isNodeBlocked(r.node_id)) return false;
  Writer w;
  w.u16(r.node_id);
  w.u16(r.resource_num);
  w.u16(r.provider_id);
  w.u8(r.writable ? 1 : 0);
  w.i32(r.scale > 0 ? r.scale : 1);
  w.i32(r.min);
  w.i32(r.max);
  w.str8(r.kind ? r.kind : "unknown", 24);
  w.str8(r.label, 48);
  w.str8(r.unit, 12);
  return emit(T_RESOURCE, w);
}

static bool sendValueRecord(uint16_t node, uint16_t res, bool hasValue, int32_t value, Quality q, uint32_t sv) {
  if (isNodeBlocked(node)) return false;
  Writer w;
  w.u16(node);
  w.u16(res);
  w.u8(uint8_t(q));
  w.u8(hasValue ? 1 : 0);
  w.i32(hasValue ? value : 0);
  w.u32(sv);
  return emit(T_VALUE, w);
}

bool sendValue(uint16_t node_id, uint16_t resource_num, int32_t value, Quality quality, uint32_t state_version) {
  return sendValueRecord(node_id, resource_num, true, value, quality, state_version);
}

bool sendInvalidValue(uint16_t node_id, uint16_t resource_num, uint32_t state_version) {
  return sendValueRecord(node_id, resource_num, false, 0, Quality::INVALID, state_version);
}

bool sendHeartbeat(uint16_t node_id, uint64_t boot_id, int8_t rssi) {
  if (isNodeBlocked(node_id)) return false;
  Writer w;
  w.u16(node_id);
  w.u64(boot_id);
  w.u8(uint8_t(rssi));
  return emit(T_HEARTBEAT, w);
}

bool sendCommandResult(const uint8_t command_id[16], Status status, int32_t applied_value,
                       uint32_t state_version, const char* detail) {
  Writer w;
  w.bytes(command_id, 16);
  w.u16(uint16_t(status));
  w.i32(applied_value);
  w.u32(state_version);
  w.str8(detail, 80);
  return emit(T_COMMAND_RESULT, w);
}

bool sendReject(int32_t node_id, const uint8_t mac[6], const char* reason) {
  static const uint8_t kNoMac[6] = {0, 0, 0, 0, 0, 0};
  bool known = node_id >= 0 && node_id <= 65535;
  Writer w;
  w.u8(known ? 1 : 0);
  w.u16(known ? uint16_t(node_id) : 0);
  w.bytes(mac ? mac : kNoMac, 6);
  w.str8(reason ? reason : "REJECTED", 24);
  return emit(T_REJECT, w);
}

bool sendLog(LogLevel level, const char* text) {
  Writer w;
  w.u8(uint8_t(level));
  w.str8(text, 160);
  return emit(T_LOG, w);
}

const char* statusName(Status s) {
  static const char* const kNames[] = {
      "OK", "QUEUED", "APPLIED", "REJECTED_AUTH", "REJECTED_STALE", "REJECTED_RANGE", "EXPIRED",
      "BUSY", "UNKNOWN", "STORAGE_FAULT", "UNSUPPORTED", "INVALID_MESSAGE", "INHIBITED"};
  uint16_t i = uint16_t(s);
  return i < sizeof kNames / sizeof kNames[0] ? kNames[i] : "UNKNOWN";
}

void commandIdToHex(const uint8_t id[16], char out[33]) {
  for (int i = 0; i < 16; ++i) snprintf(out + 2 * i, 3, "%02x", id[i]);
  out[32] = '\0';
}

}  // namespace home::unoq
