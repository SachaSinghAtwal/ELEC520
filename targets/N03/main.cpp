// N03 - Seeed Studio XIAO ESP32-C6 Environment & Backup Coordinator Firmware (ID 259)
// Reads BME280/BMP280 (I2C) + Soil ADC (A0), tracks history, and reports via RoomNetwork.
#include <Arduino.h>
#include <Wire.h>

#include <cmath>

#include "bme_bmp280.h"
#include "config.h"
#include "device_keys.h"
#include "room_network.h"

static_assert(elec520::keys::kDeviceNodeId == 259);

namespace {

using namespace n03::config;
constexpr uint32_t kSampleMs = 2000;

BoschEnvSensor envSensor;
RoomNetwork network;
uint32_t lastSample = 0;

}  // namespace

void setup() {
    Serial.begin(115200);
    Serial.setTxTimeoutMs(0);
    Wire.begin(kSda, kScl);
    analogReadResolution(12);

    network.begin(
        kLocalNodeId,
        {kSda, kScl, kSoilPin, kLoRaDio0},
        {kLoRaSck, kLoRaMiso, kLoRaMosi, kLoRaCs, kLoRaReset}, kEnableLoRa);

    (void)envSensor.discover(Wire);
    const uint8_t* mac = network.link().localMac();
    Serial.printf("[BOOT] node=%s id=%u mac=%02x:%02x:%02x:%02x:%02x:%02x boot=%llu key_gen=%08lx sensor=0x%02x lora_ready=%d lora_ver=%02x\n",
                  kNodeName, unsigned(kLocalNodeId), mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                  static_cast<unsigned long long>(network.boot()),
                  static_cast<unsigned long>(network.link().keyGeneration()),
                  unsigned(envSensor.chipId()),
                  network.radio().ready(), unsigned(network.radio().version()));
}

void loop() {
    const uint32_t now = millis();
    network.tick(now);

    PeerMessage message;
    for (unsigned i = 0; i < 4 && network.poll(message); ++i) {}

    if (now - lastSample < kSampleMs) {
        network.flushHistory(now);
        delay(2);
        return;
    }
    lastSample = now;

    if (!envSensor.isSampling(Wire)) {
        (void)envSensor.discover(Wire);
    }

    const uint16_t soil = static_cast<uint16_t>(analogRead(kSoilPin));
    int32_t centiC = 0;
    int16_t centiHumidity = 0;
    uint8_t valid = 0;
    float temperature = NAN;
    float humidity = NAN;

    Serial.printf("room=%u sample_ms=%lu soil_raw=%u", unsigned(kLocalNodeId),
                  static_cast<unsigned long>(now), unsigned(soil));
    if (envSensor.readSample(temperature, humidity, Wire)) {
        centiC = static_cast<int32_t>(std::lround(temperature * 100.0f));
        valid |= 1;
        Serial.printf(" temperature_centi_c=%ld", static_cast<long>(centiC));
        if (envSensor.hasHumidity() && std::isfinite(humidity) &&
            humidity >= 0.0f && humidity <= 100.0f) {
            centiHumidity = static_cast<int16_t>(std::lround(humidity * 100.0f));
            valid |= 2;
            Serial.printf(" humidity_centi_pct=%d", int(centiHumidity));
        }
    } else {
        envSensor.reset();
        Serial.print(" environment=unavailable");
    }
    Serial.println();

    uint8_t record[9] = {valid};
    writeBe(record + 1, 4, static_cast<uint32_t>(centiC));
    writeBe(record + 5, 2, static_cast<uint16_t>(centiHumidity));
    writeBe(record + 7, 2, soil);

    const int32_t values[] = {centiC, centiHumidity, soil};
    network.history().sample(now, values, valid | 4);
    network.send(elec520::net::Bridge, elec520::net::EnvironmentReading, record, sizeof(record));
    network.send(257, elec520::net::EnvironmentReading, record, sizeof(record));
    network.send(258, elec520::net::EnvironmentReading, record, sizeof(record));
}
