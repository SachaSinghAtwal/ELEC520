// Two-board RA-02/SX1278 LoRa test. Requires RadioLib 7.8.1.
// Open this sketch in Arduino IDE; edit TestConfig.h for each board.
#include <Arduino.h>
#include <SPI.h>
#include <RadioLib.h>
#include <esp_mac.h>
#include <cstring>
#include "TestConfig.h"

// Explicit SPI instance preserves the custom GPIO mapping from SPI.begin().
// IRQ registers are polled, so DIO0/DIO1 do not need wiring.
Module radioModule(LORA_CS, RADIOLIB_NC, LORA_RESET, RADIOLIB_NC,
                   SPI, SPISettings(2000000, MSBFIRST, SPI_MODE0));
SX1278 radio(&radioModule);

namespace {
char identity[80];
bool ready = false;
bool transmitting = false;
bool replyPending = false;
uint32_t nextSend = 0;
uint32_t txStarted = 0;

bool due(uint32_t now, uint32_t deadline) {
  return static_cast<int32_t>(now - deadline) >= 0;
}

bool validPins() {
  const int pins[] = {LORA_SCK, LORA_MISO, LORA_MOSI, LORA_CS, LORA_RESET};
  for (unsigned i = 0; i < 5; ++i) {
    if (pins[i] < 0) return false;
    for (unsigned j = 0; j < i; ++j) if (pins[i] == pins[j]) return false;
  }
  return true;
}

void receiveMode() {
  const int16_t state = radio.startReceive();
  if (state != RADIOLIB_ERR_NONE) {
    Serial.printf("RX setup failed: %d. Fix wiring/settings and reset.\n", state);
    ready = false;
  }
}

bool peerIdentity(const uint8_t* data, size_t length) {
  constexpr size_t expected = sizeof("LORA_DEMO_V1|A|00:00:00:00:00:00|FAKE_KEY_A_1234") - 1;
  if (length != expected) return false;
  const char* prefix = BOARD_A ? "LORA_DEMO_V1|B|" : "LORA_DEMO_V1|A|";
  const char* suffix = BOARD_A ? "|FAKE_KEY_B_1234" : "|FAKE_KEY_A_1234";
  if (memcmp(data, prefix, strlen(prefix)) != 0 ||
      memcmp(data + length - strlen(suffix), suffix, strlen(suffix)) != 0) return false;
  for (size_t i = 0; i < 17; ++i) {
    const char c = static_cast<char>(data[strlen(prefix) + i]);
    if (i % 3 == 2) { if (c != ':') return false; }
    else if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return false;
  }
  return true; // Format filter only: this is NOT authentication.
}
}

void setup() {
  Serial.begin(115200);
  delay(1500); // Bounded delay; works without a Serial Monitor attached.
  Serial.printf("\nLoRa test: board %c\n", BOARD_A ? 'A' : 'B');
  if (!validPins()) {
    Serial.println("Set five distinct GPIOs in TestConfig.h, then upload again.");
    return;
  }
  uint8_t mac[6];
  if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
    Serial.println("Unable to read local station MAC.");
    return;
  }
  const char role = BOARD_A ? 'A' : 'B';
  snprintf(identity, sizeof(identity),
           "LORA_DEMO_V1|%c|%02X:%02X:%02X:%02X:%02X:%02X|FAKE_KEY_%c_1234",
           role, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], role);
  SPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, LORA_CS);
  // Frequency MHz, bandwidth kHz, SF7, CR4/5, private sync, 2 dBm, preamble 8.
  int16_t state = radio.begin(LORA_FREQUENCY_MHZ, LORA_BANDWIDTH_KHZ, 7, 5, 0x12, 2, 8);
  if (state == RADIOLIB_ERR_NONE) state = radio.setCRC(true);
  if (state != RADIOLIB_ERR_NONE) {
    Serial.printf("Radio setup failed: %d. Check module, GPIOs, power and SPI.\n", state);
    return;
  }
  Serial.printf("Local identity: %s\n", identity);
  Serial.println("Plaintext dummy keys: no encryption or authentication.");
  ready = true;
  receiveMode();
  nextSend = millis() + 1000;
}

void loop() {
  if (!ready) { delay(100); return; }
  const uint32_t now = millis();
  const uint32_t flags = radio.getIrqFlags();
  if (transmitting) {
    if ((flags & RADIOLIB_SX127X_CLEAR_IRQ_FLAG_TX_DONE) || now - txStarted >= 3000) {
      const bool completed = (flags & RADIOLIB_SX127X_CLEAR_IRQ_FLAG_TX_DONE) != 0;
      const int16_t state = radio.finishTransmit();
      Serial.printf("Local TX %s (finish=%d)\n", completed ? "completed" : "timed out", state);
      transmitting = false;
      receiveMode();
    }
  } else if (flags & RADIOLIB_SX127X_CLEAR_IRQ_FLAG_RX_DONE) {
    uint8_t packet[80];
    const size_t length = radio.getPacketLength();
    if (length > 0 && length < sizeof(packet)) {
      const int16_t state = radio.readData(packet, length);
      if (state == RADIOLIB_ERR_NONE && peerIdentity(packet, length)) {
        packet[length] = 0;
        Serial.printf("Peer identity: %s | RSSI %.1f dBm | SNR %.1f dB\n",
                      reinterpret_cast<char*>(packet), radio.getRSSI(), radio.getSNR());
        if (!BOARD_A) { replyPending = true; nextSend = now + 200; }
      } else {
        Serial.printf("Ignored packet: read status %d or unexpected format.\n", state);
      }
    } else {
      Serial.printf("Ignored packet length: %u\n", static_cast<unsigned>(length));
    }
    receiveMode(); // Also clears/discards unexpected packets.
  }
  if (ready && !transmitting && (BOARD_A || replyPending) && due(now, nextSend)) {
    const int16_t state = radio.startTransmit(reinterpret_cast<uint8_t*>(identity), strlen(identity));
    if (state == RADIOLIB_ERR_NONE) {
      transmitting = true;
      txStarted = now;
    } else {
      Serial.printf("TX start failed: %d\n", state);
      receiveMode();
    }
    replyPending = false;
    nextSend = now + EXCHANGE_INTERVAL_MS;
  }
  delay(2);
}
