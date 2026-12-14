// Keep the room network and the UNO Q UART interface in step. Bench margin note from Sacha.
// G01 gateway runtime: Communications (ESP-NOW, M05) -> verified data -> UNO Q,
// and dashboard commands -> security -> radio. One task owns all of it.
#include "gateway.hpp"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "g01_config.hpp"
#include "gateway_security.hpp"
#include "home/unoq_link.hpp"
#include "selftest.hpp"

namespace g01 {
#ifdef G01_RADIO_PROBE
void probeRadio();
#endif
namespace {

const char* TAG = "G01";
namespace unoq = home::unoq;

std::uint32_t nowMs() { return std::uint32_t(esp_timer_get_time() / 1000); }

struct SystemClock final : home::IClock {
  home::Millis now() const override { return home::Millis(esp_timer_get_time() / 1000ULL); }
};

struct LogDiagnostics final : home::IDiagnostics {
  void report(const char* msg) override { ESP_LOGI(TAG, "%s", msg ? msg : "(null)"); }
};

// Persistent gateway boot counter. TODO: replace with M13 JournalService::activeBoot()
// (as in targets/N01) when the journal partition is added to G01.
std::uint64_t nextBootId() {
  const esp_err_t err = nvs_flash_init();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "NVS init failed (%s); keeping existing flash data", esp_err_to_name(err));
    return 0;
  }
  nvs_handle_t h;
  if (nvs_open("g01_gw", NVS_READWRITE, &h) != ESP_OK) return 0;
  std::uint64_t boot = 0;
  nvs_get_u64(h, "boot", &boot);
  ++boot;
  nvs_set_u64(h, "boot", boot);
  nvs_commit(h);
  nvs_close(h);
  return boot;
}

// Every dashboard command (already validated by the UNO Q) arrives here.
unoq::Status routeCommand(const unoq::Command& cmd, unoq::CommandOutcome& out) {
  if (selftest::handles(cmd)) return selftest::apply(cmd, out);
  if (!unoq::counters().security_ready) return unoq::Status::UNSUPPORTED;
  return security::sendCommand(cmd);
}

void logStatus() {
  const unoq::GatewayCounters& c = unoq::counters();
  unoq::LinkDiagnostics d = unoq::linkDiagnostics();
  ESP_LOGI(TAG, "security=%s selftest=%s | radio rx=%lu ok=%lu rej=%lu con=%lu | uno q tx=%lu rx=%lu err=%lu policy=%lu",
           c.security_ready ? "ready" : "NOT READY (fail-closed)", c.selftest ? "on" : "off",
           (unsigned long)c.radio_rx, (unsigned long)c.accepted, (unsigned long)c.rejected,
           (unsigned long)c.consumed, (unsigned long)d.tx_frames, (unsigned long)d.rx_frames,
           (unsigned long)d.rx_errors, (unsigned long)unoq::policyRevision());
}

void gatewayTask(void*) {
  std::uint32_t lastLog = 0;
  for (;;) {
    std::uint32_t now = nowMs();
    unoq::poll();
    if (unoq::counters().security_ready) security::service(now);
    selftest::tick(now);
    if (now - lastLog >= 10000) { lastLog = now; logStatus(); }
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

}  // namespace

namespace security {
// Counts each radio verdict; rejections go to the dashboard terminal (max 4 per second).
void recordVerdict(Verdict v, std::int32_t node_id) {
  unoq::GatewayCounters& c = unoq::counters();
  c.radio_rx++;
  if (v == Verdict::ACCEPT) { c.accepted++; return; }
  if (v == Verdict::CONSUMED) { c.consumed++; return; }
  c.rejected++;
  static std::uint32_t windowStart = 0;
  static std::uint8_t inWindow = 0;
  std::uint32_t now = nowMs();
  if (now - windowStart >= 1000) { windowStart = now; inWindow = 0; }
  if (inWindow >= 4) return;
  ++inWindow;
  unoq::sendReject(node_id, nullptr, verdictName(v));
}
}  // namespace security

void start() {
  static SystemClock sClock;
  static LogDiagnostics sDiag;
  std::uint64_t boot = nextBootId();

  unoq::Config cfg;
  cfg.uart.port = config::kUnoqUart;
  cfg.uart.tx_pin = config::kUnoqTxGpio;
  cfg.uart.rx_pin = config::kUnoqRxGpio;
  cfg.uart.baud = config::kUnoqBaud;
  cfg.firmware = config::kFirmware;
  cfg.gateway_boot_id = boot;
  if (!unoq::begin(cfg)) ESP_LOGE(TAG, "UNO Q UART init failed (check g01_config.hpp pins)");
  unoq::onCommand(routeCommand);
  unoq::onSelftest(selftest::set);
#ifdef G01_RADIO_PROBE
  probeRadio();
#endif

  unoq::counters().security_ready = security::begin(sClock, sDiag);
  if (!unoq::counters().security_ready) {
    ESP_LOGW(TAG, "Security not composed: radio stays closed (fail-closed). See gateway_security.cpp.");
    unoq::sendLog(unoq::LogLevel::WARN, "Security module not ready: all radio frames are rejected (fail-closed).");
  }
  ESP_LOGI(TAG, "%s boot %llu, UNO Q UART TX=%d RX=%d @%d", config::kFirmware, (unsigned long long)boot,
           config::kUnoqTxGpio, config::kUnoqRxGpio, config::kUnoqBaud);

  xTaskCreate(gatewayTask, "gateway", 8192, nullptr, 5, nullptr);
}

}  // namespace g01
