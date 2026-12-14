// Keep the LoRa Comms Test reference with the project. Bench margin note from Hayden.
// ESP32 RA-02/SX1278 LoRa Gatekeeper & Individual 8-Bit Key Join Sketch (Simple8 v1).
// Requires RadioLib 7.8.1. Edit TestConfig.h per board (IS_GATEKEEPER, LOCAL_NODE_ID, LOCAL_DEVICE_KEY).
#include <Arduino.h>
#include <SPI.h>
#include <RadioLib.h>
#include <esp_mac.h>
#include <cstring>
#include "TestConfig.h"

Module radioModule(LORA_CS, RADIOLIB_NC, LORA_RESET, RADIOLIB_NC,
                   SPI, SPISettings(2000000, MSBFIRST, SPI_MODE0));
SX1278 radio(&radioModule);

namespace {
constexpr uint8_t PROTO_VER = 1;
constexpr uint8_t MSG_HEARTBEAT = 1;
constexpr uint8_t CTRL_JOIN_REQ = 0x94;
constexpr uint8_t CTRL_JOIN_RESP = 0x95;
constexpr size_t DATA_HDR = 12, DATA_CRC = 2, DATA_OVERHEAD = DATA_HDR + DATA_CRC;
constexpr size_t JOIN_REQ_LEN = 19, JOIN_RESP_LEN = 13, MAX_PLAINTEXT = 148;

struct VerifiedPeer {
  uint16_t nodeId = 0;
  uint8_t key8 = 0;
  uint8_t mac[6]{};
  uint16_t rxLastSeq = 0;
  bool verified = false;
};

VerifiedPeer peers[KEY_BANK_COUNT];
uint8_t localMac[6]{};
bool ready = false, transmitting = false, joined = IS_GATEKEEPER;
bool replyPending = false;
uint16_t replyTarget = 0, txSeq = 0;
uint8_t replyDecision = 0, replyKey8 = 0;
uint16_t replySeq = 0;
uint32_t nextSend = 0, txStarted = 0;

bool due(uint32_t now, uint32_t deadline) { return static_cast<int32_t>(now - deadline) >= 0; }

bool validPins() {
  const int pins[] = {LORA_SCK, LORA_MISO, LORA_MOSI, LORA_CS, LORA_RESET};
  for (unsigned i = 0; i < 5; ++i) {
    if (pins[i] < 0) return false;
    for (unsigned j = 0; j < i; ++j) if (pins[i] == pins[j]) return false;
  }
  return true;
}

void put16(uint8_t* p, uint16_t v) { p[0] = uint8_t(v >> 8); p[1] = uint8_t(v); }
uint16_t get16(const uint8_t* p) { return uint16_t((uint16_t(p[0]) << 8) | p[1]); }

uint16_t crc16(uint8_t key, const uint8_t* body, size_t len) {
  auto step = [](uint16_t c, uint8_t b) -> uint16_t {
    c ^= uint16_t(b) << 8;
    for (int i = 0; i < 8; ++i) c = (c & 0x8000u) ? uint16_t((c << 1) ^ 0x1021u) : uint16_t(c << 1);
    return c;
  };
  uint16_t c = step(0xFFFFu, key);
  for (size_t i = 0; i < len; ++i) c = step(c, body[i]);
  return c;
}

uint8_t keystream(uint8_t key, uint16_t seq, size_t i) {
  return uint8_t(key ^ ((seq >> 8) & 0xFFu) ^ (seq & 0xFFu) ^ (i & 0xFFu));
}

VerifiedPeer* findPeer(uint16_t nodeId) {
  for (size_t i = 0; i < KEY_BANK_COUNT; ++i) {
    if (peers[i].verified && peers[i].nodeId == nodeId) return &peers[i];
  }
  return nullptr;
}

bool verifyKeyBank(uint16_t nodeId, uint8_t key8, const uint8_t mac[6]) {
  for (size_t i = 0; i < KEY_BANK_COUNT; ++i) {
    const auto& e = KEY_BANK[i];
    if (e.allowed && e.nodeId == nodeId && e.key8 == key8 && memcmp(e.mac, mac, 6) == 0) {
      peers[i] = { nodeId, key8, {}, 0, true };
      memcpy(peers[i].mac, mac, 6);
      return true;
    }
  }
  return false;
}

size_t buildJoinReq(uint8_t* out) {
  if (++txSeq == 0) txSeq = 1;
  out[0] = PROTO_VER; out[1] = CTRL_JOIN_REQ;
  put16(out + 2, 0); put16(out + 4, LOCAL_NODE_ID); put16(out + 6, GATEKEEPER_NODE_ID);
  out[8] = LOCAL_DEVICE_KEY;
  memcpy(out + 9, localMac, 6);
  put16(out + 15, txSeq);
  put16(out + 17, crc16(LOCAL_DEVICE_KEY, out, 17));
  return JOIN_REQ_LEN;
}

size_t buildJoinResp(uint16_t dst, uint8_t key8, uint8_t decision, uint16_t seq, uint8_t* out) {
  out[0] = PROTO_VER; out[1] = CTRL_JOIN_RESP;
  put16(out + 2, 0); put16(out + 4, LOCAL_NODE_ID); put16(out + 6, dst);
  out[8] = decision;
  put16(out + 9, seq);
  put16(out + 11, crc16(key8, out, 11));
  return JOIN_RESP_LEN;
}

size_t encryptData(uint8_t key, uint16_t dst, const uint8_t* pt, size_t ptLen, uint8_t* out) {
  if (++txSeq == 0) txSeq = 1;
  out[0] = PROTO_VER; out[1] = MSG_HEARTBEAT;
  put16(out + 2, 0); put16(out + 4, LOCAL_NODE_ID); put16(out + 6, dst);
  put16(out + 8, txSeq); put16(out + 10, uint16_t(ptLen));
  for (size_t i = 0; i < ptLen; ++i) out[DATA_HDR + i] = uint8_t(pt[i] ^ keystream(key, txSeq, i));
  // Compute CRC over header || plaintext using individual 8-bit key
  uint8_t body[DATA_HDR + MAX_PLAINTEXT];
  memcpy(body, out, DATA_HDR);
  memcpy(body + DATA_HDR, pt, ptLen);
  put16(out + DATA_HDR + ptLen, crc16(key, body, DATA_HDR + ptLen));
  return DATA_OVERHEAD + ptLen;
}

bool decryptData(uint8_t key, const uint8_t* frame, size_t len, uint16_t& lastSeq,
                 uint8_t* ptOut, size_t& ptLenOut, uint16_t& seqOut) {
  if (len < DATA_OVERHEAD || len > DATA_OVERHEAD + MAX_PLAINTEXT) return false;
  if (frame[0] != PROTO_VER || frame[1] != MSG_HEARTBEAT || get16(frame + 2) != 0) return false;
  const uint16_t seq = get16(frame + 8), ptLen = get16(frame + 10);
  if (seq == 0 || seq <= lastSeq || ptLen > MAX_PLAINTEXT || DATA_OVERHEAD + ptLen != len) return false;
  for (size_t i = 0; i < ptLen; ++i) ptOut[i] = uint8_t(frame[DATA_HDR + i] ^ keystream(key, seq, i));
  uint8_t body[DATA_HDR + MAX_PLAINTEXT];
  memcpy(body, frame, DATA_HDR);
  memcpy(body + DATA_HDR, ptOut, ptLen);
  if (crc16(key, body, DATA_HDR + ptLen) != get16(frame + DATA_HDR + ptLen)) {
    memset(ptOut, 0, ptLen);
    return false;
  }
  lastSeq = seq; ptLenOut = ptLen; seqOut = seq;
  return true;
}

void receiveMode() {
  if (radio.startReceive() != RADIOLIB_ERR_NONE) {
    Serial.println("RX setup failed. Fix wiring and reset.");
    ready = false;
  }
}
}  // namespace

void setup() {
  Serial.begin(115200);
  delay(1500);
  if (LOCAL_DEVICE_KEY == 0 || esp_read_mac(localMac, ESP_MAC_WIFI_STA) != ESP_OK || !validPins()) {
    Serial.println("Check non-zero LOCAL_DEVICE_KEY and 5 distinct GPIOs in TestConfig.h.");
    return;
  }
  Serial.printf("\nLoRa %s | Node=%u | Key=0x%02X | MAC=%02X:%02X:%02X:%02X:%02X:%02X\n",
                IS_GATEKEEPER ? "GATEKEEPER" : "NODE", LOCAL_NODE_ID, LOCAL_DEVICE_KEY,
                localMac[0], localMac[1], localMac[2], localMac[3], localMac[4], localMac[5]);
  SPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, LORA_CS);
  int16_t st = radio.begin(LORA_FREQUENCY_MHZ, LORA_BANDWIDTH_KHZ, 7, 5, 0x12, 2, 8);
  if (st == RADIOLIB_ERR_NONE) st = radio.setCRC(true);
  if (st != RADIOLIB_ERR_NONE) { Serial.printf("Radio setup failed: %d\n", st); return; }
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
      radio.finishTransmit();
      transmitting = false;
      receiveMode();
    }
  } else if (flags & RADIOLIB_SX127X_CLEAR_IRQ_FLAG_RX_DONE) {
    uint8_t frame[DATA_OVERHEAD + MAX_PLAINTEXT];
    const size_t len = radio.getPacketLength();
    if (len >= 13 && len <= sizeof(frame) && radio.readData(frame, len) == RADIOLIB_ERR_NONE) {
      const uint8_t type = frame[1];
      const uint16_t src = get16(frame + 4), dst = get16(frame + 6);
      if (IS_GATEKEEPER && type == CTRL_JOIN_REQ && len == JOIN_REQ_LEN && dst == LOCAL_NODE_ID) {
        const uint8_t k8 = frame[8];
        const uint16_t seq = get16(frame + 15);
        if (k8 != 0 && crc16(k8, frame, 17) == get16(frame + 17)) {
          const bool ok = verifyKeyBank(src, k8, frame + 9);
          Serial.printf("GATEKEEPER %s node=%u key=0x%02X mac=%02X:%02X:%02X:%02X:%02X:%02X\n",
                        ok ? "ALLOW" : "BLOCKED", src, k8,
                        frame[9], frame[10], frame[11], frame[12], frame[13], frame[14]);
          replyPending = true; replyTarget = src; replyKey8 = k8;
          replyDecision = ok ? 1 : 0; replySeq = seq;
        }
      } else if (!IS_GATEKEEPER && type == CTRL_JOIN_RESP && len == JOIN_RESP_LEN &&
                 src == GATEKEEPER_NODE_ID && dst == LOCAL_NODE_ID &&
                 crc16(LOCAL_DEVICE_KEY, frame, 11) == get16(frame + 11)) {
        joined = (frame[8] == 1);
        Serial.printf("JOIN_RESP: %s\n", joined ? "ALLOWED on network" : "BLOCKED by Key Bank");
      } else if (IS_GATEKEEPER && type == MSG_HEARTBEAT && dst == LOCAL_NODE_ID) {
        VerifiedPeer* p = findPeer(src);
        uint8_t pt[MAX_PLAINTEXT + 1]; size_t ptLen = 0; uint16_t seq = 0;
        if (p && decryptData(p->key8, frame, len, p->rxLastSeq, pt, ptLen, seq)) {
          pt[ptLen] = 0;
          Serial.printf("RX node=%u (seq=%u): %s | RSSI %.1f\n", src, seq, reinterpret_cast<char*>(pt), radio.getRSSI());
        } else {
          Serial.printf("BLOCKED/INVALID data frame from node=%u\n", src);
        }
      }
    }
    receiveMode();
  }

  if (ready && !transmitting) {
    uint8_t txBuf[DATA_OVERHEAD + MAX_PLAINTEXT];
    size_t txLen = 0;
    if (IS_GATEKEEPER && replyPending) {
      txLen = buildJoinResp(replyTarget, replyKey8, replyDecision, replySeq, txBuf);
      replyPending = false;
    } else if (!IS_GATEKEEPER && due(now, nextSend)) {
      if (!joined) {
        txLen = buildJoinReq(txBuf);
        Serial.println("Sent JOIN_REQ (key + MAC) to Gatekeeper...");
      } else {
        char msg[48];
        snprintf(msg, sizeof(msg), "NODE_%u_OK", LOCAL_NODE_ID);
        txLen = encryptData(LOCAL_DEVICE_KEY, GATEKEEPER_NODE_ID, reinterpret_cast<const uint8_t*>(msg), strlen(msg), txBuf);
      }
      nextSend = now + EXCHANGE_INTERVAL_MS;
    }
    if (txLen && radio.startTransmit(txBuf, txLen) == RADIOLIB_ERR_NONE) {
      transmitting = true;
      txStarted = now;
    } else if (txLen) {
      receiveMode();
    }
  }
  delay(2);
}
