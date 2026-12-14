// Keep the room network and the UNO Q UART interface in step. Bench margin note from Sacha.
// AETHER - UNO Q microcontroller (STM32U585) sketch
//
// A transparent byte pipe between the gateway ESP32-C6 and the Linux side:
//   ESP32-C6 D6/GPIO16 (TX) --> UNO Q D0 (RX) --> this sketch --> Bridge.notify("gw_rx", hex) --> python/main.py
//   python/main.py --> Bridge.call("gw_tx", hex) --> this sketch --> UNO Q D1 (TX) --> ESP32-C6 D7/GPIO17 (RX)
//   Common GND between the boards. 115200 8N1.
//
// The UART carries M15 serial_link frames (COBS + CRC32C, binary). The Bridge
// carries text, so bytes are passed as hex (2 characters per byte). This
// sketch never parses or trusts the data; Python checks framing and CRC.
// The Bridge RPC buffer is 256 bytes, so chunks are kept small.

#include <Arduino_RouterBridge.h>

static const unsigned long GATEWAY_BAUD = 115200;   // must match the gateway (g01_config.hpp)
static const size_t CHUNK_BYTES = 60;               // 120 hex characters per notify
static const unsigned long IDLE_FLUSH_MS = 5;

static uint8_t chunk[CHUNK_BYTES];
static size_t chunkLen = 0;
static unsigned long lastByteMs = 0;

static const char HEX_DIGITS[] = "0123456789abcdef";

static void flushChunk() {
  if (chunkLen == 0) return;
  char hex[CHUNK_BYTES * 2 + 1];
  for (size_t i = 0; i < chunkLen; ++i) {
    hex[2 * i] = HEX_DIGITS[chunk[i] >> 4];
    hex[2 * i + 1] = HEX_DIGITS[chunk[i] & 0x0F];
  }
  hex[chunkLen * 2] = '\0';
  Bridge.notify("gw_rx", String(hex));
  chunkLen = 0;
}

static int hexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Called by Python with hex text. Registered with provide_safe, so it runs
// inside loop() and never overlaps the UART reading below.
void gw_tx(String hex) {
  size_t n = hex.length();
  for (size_t i = 0; i + 1 < n; i += 2) {
    int hi = hexValue(hex[i]);
    int lo = hexValue(hex[i + 1]);
    if (hi < 0 || lo < 0) return;
    Serial1.write((uint8_t)((hi << 4) | lo));
  }
}

void setup() {
  Serial1.begin(GATEWAY_BAUD);   // Serial1 = USART1 = D0 (RX) / D1 (TX)
  Bridge.begin();
  Bridge.provide_safe("gw_tx", gw_tx);
}

void loop() {
  while (Serial1.available() > 0) {
    int c = Serial1.read();
    if (c < 0) break;
    lastByteMs = millis();
    chunk[chunkLen++] = (uint8_t)c;
    // Flush at a frame delimiter (0x00) so frames reach Python promptly.
    if (c == 0 || chunkLen >= CHUNK_BYTES) flushChunk();
  }
  if (chunkLen > 0 && millis() - lastByteMs >= IDLE_FLUSH_MS) flushChunk();
}
