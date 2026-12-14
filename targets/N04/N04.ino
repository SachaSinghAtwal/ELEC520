// N04 - Seeed Studio XIAO ESP32-C6 Final Production Firmware (ID 260)
// Dummy sensors: Water Level (centi-%) and Ambient Light (lx).
// Uses genuine keys from device_keys.h (or NVS), RoomNetwork admission, and ESP-NOW/LoRa fallback.
#include <Arduino.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "config.h"
#include "device_keys.h"
#include "room_network.h"

namespace {

using namespace n04::config;

RoomNetwork network;
uint32_t lastSampleMs = 0;
uint32_t sampleCounter = 0;
int32_t waterLevelCentiPct = 6000;
int16_t ambientLightLux = 470;
char serialLine[64]{};
size_t serialLen = 0;

void formatMac(const uint8_t mac[6], char out[18]) {
    std::snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x",
                  mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void sampleDummySensors(uint32_t now) {
    // Smooth deterministic waveform: Water Level 35.00%..85.00%, Ambient Light 320..620 lx.
    const double phase = static_cast<double>(sampleCounter++) * 0.35;
    waterLevelCentiPct = static_cast<int32_t>(std::lround(6000.0 + 2500.0 * std::sin(phase)));
    ambientLightLux = static_cast<int16_t>(std::lround(470.0 + 150.0 * std::cos(phase * 0.7)));
    Serial.printf("[SENSOR] node=%u ms=%lu water_level=%.2f%% (%ld centi-pct) light=%d lx\n",
                  unsigned(kLocalNodeId), static_cast<unsigned long>(now),
                  waterLevelCentiPct / 100.0, static_cast<long>(waterLevelCentiPct),
                  int(ambientLightLux));
}

void buildEnvironmentRecord(uint8_t record[9]) {
    record[0] = 0x03;
    writeBe(record + 1, 4, static_cast<uint32_t>(waterLevelCentiPct));
    writeBe(record + 5, 2, static_cast<uint16_t>(ambientLightLux));
    writeBe(record + 7, 2, 0);
}

void transmitReading(uint32_t now, bool forceLoRa = false) {
    uint8_t record[9]{};
    buildEnvironmentRecord(record);
    const int32_t values[] = {waterLevelCentiPct, ambientLightLux, 0};
    network.history().sample(now, values, 0x03);

    const bool holdAutoLoRaForAdmission =
        !forceLoRa && !network.admitted() && network.radio().ready() &&
        !network.link().online(elec520::net::Bridge, now) &&
        !network.link().online(kPeerNodeId, now);
    const bool sentPeer = !holdAutoLoRaForAdmission && network.sendPeer(
        kPeerNodeId, elec520::net::EnvironmentReading, record, sizeof(record), forceLoRa);
    if (!forceLoRa) {
        network.send(elec520::net::Bridge, elec520::net::EnvironmentReading, record, sizeof(record));
    } else if (!sentPeer) {
        Serial.printf("[LORA][TX] skipped peer_boot=%llu cooldown_ms=%lu ready=%d\n",
                      static_cast<unsigned long long>(network.link().peerBoot(kPeerNodeId)),
                      static_cast<unsigned long>(network.radio().cooldownRemainingMs(millis())),
                      network.radio().ready());
    }
}

void logReceivedMessage(const PeerMessage& msg) {
    if (msg.kind == elec520::net::Heartbeat) return;
    if (msg.kind == elec520::net::EnvironmentReading && msg.len == 9) {
        const uint8_t valid = msg.data[0];
        const auto raw1 = static_cast<int32_t>(readBe(msg.data + 1, 4));
        const auto raw2 = static_cast<int16_t>(readBe(msg.data + 5, 2));
        const char* transport = msg.viaLoRa ? "LORA" : "ESPNOW";
        if (msg.node == 261) {
            if (msg.viaLoRa) {
                Serial.printf("[RX][%s] from=%u boot=%llu seq=%lu valid=0x%02x temp=%.2f C co2=%d ppm rssi=%d dBm snr=%.2f dB\n",
                              transport, unsigned(msg.node), static_cast<unsigned long long>(msg.boot),
                              static_cast<unsigned long>(msg.seq), unsigned(valid),
                              raw1 / 100.0, int(raw2), msg.rssiDbm, double(msg.snrDb));
            } else {
                Serial.printf("[RX][%s] from=%u boot=%llu seq=%lu valid=0x%02x temp=%.2f C co2=%d ppm\n",
                              transport, unsigned(msg.node), static_cast<unsigned long long>(msg.boot),
                              static_cast<unsigned long>(msg.seq), unsigned(valid),
                              raw1 / 100.0, int(raw2));
            }
        } else {
            Serial.printf("[RX][%s] from=%u boot=%llu seq=%lu valid=0x%02x v1=%ld v2=%d\n",
                          transport, unsigned(msg.node), static_cast<unsigned long long>(msg.boot),
                          static_cast<unsigned long>(msg.seq), unsigned(valid),
                          static_cast<long>(raw1), int(raw2));
        }
    }
}

void printStatus(uint32_t now) {
    char macStr[18];
    formatMac(network.link().localMac(), macStr);
    Serial.printf(
        "[STATUS] node=%u mac=%s boot=%llu key_gen=%08lx espnow_ready=%d espnow_paused=%d "
        "peer=%u peer_online=%d peer_boot=%llu admitted=%d allowed=%d join_key_ready=%d "
        "lora_ready=%d lora_ver=%02x lora_mode=%02x esp_tx=%lu esp_rx=%lu "
        "lora_tx=%lu lora_tx_done=%lu lora_rx=%lu auth_rej=%lu "
        "water_centi_pct=%ld light_lx=%d\n",
        unsigned(kLocalNodeId), macStr, static_cast<unsigned long long>(network.boot()),
        static_cast<unsigned long>(network.link().keyGeneration()),
        network.ready(), network.link().espNowPaused(), unsigned(kPeerNodeId),
        network.link().online(kPeerNodeId, now),
        static_cast<unsigned long long>(network.link().peerBoot(kPeerNodeId)),
        network.admitted(), network.allowed(), network.provisioned(),
        network.radio().ready(), unsigned(network.radio().version()),
        unsigned(network.radio().mode()), static_cast<unsigned long>(network.link().espTx()),
        static_cast<unsigned long>(network.link().espRx()),
        static_cast<unsigned long>(network.link().loraTxQueued()),
        static_cast<unsigned long>(network.radio().txCompleted()),
        static_cast<unsigned long>(network.link().loraRx()),
        static_cast<unsigned long>(network.link().authRejected()),
        static_cast<long>(waterLevelCentiPct), int(ambientLightLux));
}

void handleCommand(const char* cmd, uint32_t now) {
    if (std::strcmp(cmd, "status") == 0) {
        printStatus(now);
    } else if (std::strcmp(cmd, "pause_espnow") == 0) {
        network.setEspNowPaused(true);
        Serial.println("[CMD] espnow_paused=1");
    } else if (std::strcmp(cmd, "resume_espnow") == 0) {
        network.setEspNowPaused(false);
        Serial.println("[CMD] espnow_paused=0");
    } else if (std::strcmp(cmd, "pause_admission") == 0) {
        network.setAdmissionPaused(true);
        Serial.println("[CMD] admission_paused=1");
    } else if (std::strcmp(cmd, "resume_admission") == 0) {
        network.setAdmissionPaused(false);
        Serial.println("[CMD] admission_paused=0");
    } else if (std::strcmp(cmd, "lora_tx") == 0) {
        sampleDummySensors(now);
        transmitReading(now, true);
    } else if (std::strcmp(cmd, "espnow_tx") == 0) {
        sampleDummySensors(now);
        transmitReading(now, false);
    } else if (cmd[0] != '\0') {
        Serial.printf("[CMD] unknown=%s\n", cmd);
    }
}

void pollSerialCommands(uint32_t now) {
    while (Serial.available() > 0) {
        const int ch = Serial.read();
        if (ch < 0) break;
        if (ch == '\r' || ch == '\n') {
            if (serialLen > 0) {
                serialLine[serialLen] = '\0';
                handleCommand(serialLine, now);
                serialLen = 0;
            }
        } else if (serialLen + 1 < sizeof(serialLine)) {
            serialLine[serialLen++] = static_cast<char>(ch);
        }
    }
}

}  // namespace

void setup() {
    Serial.begin(115200);
    Serial.setTxTimeoutMs(0);
    delay(200);

    network.setDirectPeer(kPeerNodeId);
    network.begin(
        kLocalNodeId,
        {kLoRaDio0},
        {kLoRaSck, kLoRaMiso, kLoRaMosi, kLoRaCs, kLoRaReset}, kEnableLoRa);

    char macStr[18];
    formatMac(network.link().localMac(), macStr);
    Serial.printf("[BOOT] node=%s id=%u mac=%s boot=%llu key_gen=%08lx espnow_ready=%d key_src=%s join_src=%s lora_ready=%d lora_ver=%02x lora_mode=%02x\n",
                  kNodeName, unsigned(kLocalNodeId), macStr,
                  static_cast<unsigned long long>(network.boot()),
                  static_cast<unsigned long>(network.link().keyGeneration()),
                  network.ready(), network.link().usingNvsKeys() ? "nvs" : "header",
                  network.usingNvsJoinKey() ? "nvs" : "header",
                  network.radio().ready(), unsigned(network.radio().version()),
                  unsigned(network.radio().mode()));
}

void loop() {
    const uint32_t now = millis();
    pollSerialCommands(now);
    network.tick(now);

    PeerMessage msg;
    for (unsigned i = 0; i < 6 && network.poll(msg); ++i) {
        logReceivedMessage(msg);
    }

    if (now - lastSampleMs >= kSampleIntervalMs) {
        lastSampleMs = now;
        sampleDummySensors(now);
        if (network.ready()) transmitReading(now, false);
    }

    network.flushHistory(now);
    delay(2);
}
