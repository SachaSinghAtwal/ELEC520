// Check sensor validity before sharing readings with the rest of the house. Bench margin note from dillen.
#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_BME280.h>
#include <Adafruit_BMP280.h>
#include <cmath>
#include "room_network.h"
#include "../../targets/N03/pins.hpp"

namespace {
constexpr uint8_t kIdRegister = 0xd0;
constexpr uint8_t kBmeId = 0x60;
constexpr uint8_t kBmpId = 0x58;
constexpr uint32_t kSampleMs = 2000;
Adafruit_BME280 bme;
Adafruit_BMP280 bmp(&Wire);
uint8_t sensorId = 0;
uint8_t sensorAddress = 0;
uint32_t lastSample = 0;
RoomNetwork network;

uint8_t chipId(uint8_t address) {
    Wire.beginTransmission(address);
    Wire.write(kIdRegister);
    if (Wire.endTransmission(false) != 0 || Wire.requestFrom(address, uint8_t{1}) != 1) return 0;
    return static_cast<uint8_t>(Wire.read());
}

// The BMP280 may ACK its ID yet remain asleep after a failed control write.
bool bmpSampling(uint8_t address) {
    Wire.beginTransmission(address);
    Wire.write(0xf4);
    if (Wire.endTransmission(false) || Wire.requestFrom(address, uint8_t{1}) != 1) return false;
    const int control = Wire.read();
    return (control & 3) == 3 && (control & 0xe0) != 0;
}

uint8_t findSensor() {
    for (const uint8_t address : {0x76, 0x77}) {
        const uint8_t id = chipId(address);
        if ((id == kBmeId && bme.begin(address, &Wire)) || (id == kBmpId && bmp.begin(address, kBmpId))) {
            sensorAddress = address;
            return id;
        }
    }
    return 0;
}
}

void setup() {
    Serial.begin(115200);
    Wire.begin(n03::pins::kSda, n03::pins::kScl);
    analogReadResolution(12);
    network.begin(259, {n03::pins::kSda, n03::pins::kScl, A0, n03::pins::kLoRaDio0});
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
    if (sensorId == 0 || chipId(sensorAddress) != sensorId) sensorId = findSensor();
    if (sensorId == kBmpId && !bmpSampling(sensorAddress)) sensorId = 0;
    const auto soil = uint16_t(analogRead(A0));
    int32_t centiC = 0;
    int16_t centiHumidity = 0;
    uint8_t valid = 0;
    Serial.printf("room=259 sample_ms=%lu soil_raw=%u", static_cast<unsigned long>(now), unsigned(soil));
    if (sensorId == 0) {
        Serial.print(" environment=unavailable");
    } else {
        const float temperature = sensorId == kBmeId ? bme.readTemperature() : bmp.readTemperature();
        if (std::isfinite(temperature) && temperature >= -40.0f && temperature <= 85.0f) {
            centiC = int32_t(std::lround(temperature * 100));
            valid |= 1;
            Serial.printf(" temperature_centi_c=%ld", static_cast<long>(centiC));
        } else {
            sensorId = 0;
            Serial.print(" environment=invalid");
        }
    }
    if (sensorId == kBmeId) {
        const float humidity = bme.readHumidity();
        if (std::isfinite(humidity) && humidity >= 0 && humidity <= 100) {
            centiHumidity = int16_t(std::lround(humidity * 100));
            valid |= 2;
            Serial.printf(" humidity_centi_pct=%d", int(centiHumidity));
        }
    }
    Serial.println();
    uint8_t record[9] = {valid};
    writeBe(record + 1, 4, uint32_t(centiC));
    writeBe(record + 5, 2, uint16_t(centiHumidity));
    writeBe(record + 7, 2, soil);
    const int32_t values[] = {centiC, centiHumidity, soil};
    network.history().sample(now, values, valid | 4);
    network.send(elec520::net::Bridge, elec520::net::EnvironmentReading, record, sizeof(record));
    network.send(257, elec520::net::EnvironmentReading, record, sizeof(record));
    network.send(258, elec520::net::EnvironmentReading, record, sizeof(record));
}
