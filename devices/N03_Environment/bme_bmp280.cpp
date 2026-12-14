#include "bme_bmp280.h"

#include <Arduino.h>
#include <cmath>

namespace {
constexpr uint8_t kRegChipId = 0xd0;
constexpr uint8_t kRegReset = 0xe0;
constexpr uint8_t kRegCtrlHum = 0xf2;
constexpr uint8_t kRegCtrlMeas = 0xf4;
constexpr uint8_t kRegConfig = 0xf5;
constexpr uint8_t kRegPressMsb = 0xf7;

uint16_t u16le(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

int16_t i16le(const uint8_t* p) {
    return static_cast<int16_t>(u16le(p));
}
}  // namespace

bool BoschEnvSensor::readRegs(TwoWire& wire, uint8_t reg, uint8_t* out, size_t len) const {
    wire.beginTransmission(address_);
    wire.write(reg);
    if (wire.endTransmission(false) != 0) return false;
    if (wire.requestFrom(address_, static_cast<uint8_t>(len)) != len) return false;
    for (size_t i = 0; i < len; ++i) {
        const int v = wire.read();
        if (v < 0) return false;
        out[i] = static_cast<uint8_t>(v);
    }
    return true;
}

bool BoschEnvSensor::writeReg(TwoWire& wire, uint8_t reg, uint8_t val) const {
    wire.beginTransmission(address_);
    wire.write(reg);
    wire.write(val);
    return wire.endTransmission() == 0;
}

bool BoschEnvSensor::loadCalibration(TwoWire& wire) {
    uint8_t cal[26]{};
    if (!readRegs(wire, 0x88, cal, sizeof(cal))) return false;
    digT1_ = u16le(cal + 0);
    digT2_ = i16le(cal + 2);
    digT3_ = i16le(cal + 4);
    digH1_ = cal[25];

    if (chipId_ == kBmeId) {
        uint8_t hum[7]{};
        if (!readRegs(wire, 0xe1, hum, sizeof(hum))) return false;
        digH2_ = i16le(hum + 0);
        digH3_ = hum[2];
        digH4_ = static_cast<int16_t>((static_cast<int16_t>(static_cast<int8_t>(hum[3])) << 4) |
                                      (hum[4] & 0x0f));
        digH5_ = static_cast<int16_t>((static_cast<int16_t>(static_cast<int8_t>(hum[5])) << 4) |
                                      (hum[4] >> 4));
        digH6_ = static_cast<int8_t>(hum[6]);
    }
    return digT1_ != 0;
}

bool BoschEnvSensor::discover(TwoWire& wire) {
    reset();
    for (const uint8_t addr : {uint8_t{0x76}, uint8_t{0x77}}) {
        address_ = addr;
        uint8_t id = 0;
        if (!readRegs(wire, kRegChipId, &id, 1)) continue;
        if (id != kBmeId && id != kBmpId) continue;

        chipId_ = id;
        (void)writeReg(wire, kRegReset, 0xb6);
        delay(5);
        if (!loadCalibration(wire)) {
            reset();
            continue;
        }
        if (chipId_ == kBmeId && !writeReg(wire, kRegCtrlHum, 0x01)) {
            reset();
            continue;
        }
        if (!writeReg(wire, kRegConfig, 0x90) || !writeReg(wire, kRegCtrlMeas, 0x57)) {
            reset();
            continue;
        }
        delay(5);
        if (isSampling(wire)) return true;
        reset();
    }
    return false;
}

bool BoschEnvSensor::isSampling(TwoWire& wire) const {
    if (chipId_ == 0 || address_ == 0) return false;
    uint8_t id = 0;
    uint8_t ctrl = 0;
    if (!readRegs(wire, kRegChipId, &id, 1) || id != chipId_) return false;
    if (!readRegs(wire, kRegCtrlMeas, &ctrl, 1)) return false;
    return (ctrl & 0x03) == 0x03 && (ctrl & 0xe0) != 0;
}

bool BoschEnvSensor::readSample(float& temperatureC, float& humidityPct, TwoWire& wire) {
    humidityPct = NAN;
    if (!isSampling(wire)) return false;
    const size_t burstLen = chipId_ == kBmeId ? 8 : 6;
    uint8_t raw[8]{};
    if (!readRegs(wire, kRegPressMsb, raw, burstLen)) return false;

    const int32_t adcT = (static_cast<int32_t>(raw[3]) << 12) |
                         (static_cast<int32_t>(raw[4]) << 4) |
                         (static_cast<int32_t>(raw[5]) >> 4);
    if (adcT == 0x80000) return false;

    const double var1 = (adcT / 16384.0 - digT1_ / 1024.0) * digT2_;
    const double var2 = ((adcT / 131072.0 - digT1_ / 8192.0) *
                         (adcT / 131072.0 - digT1_ / 8192.0)) * digT3_;
    const double tFine = var1 + var2;
    temperatureC = static_cast<float>(tFine / 5120.0);
    if (!std::isfinite(temperatureC) || temperatureC < -40.0f || temperatureC > 85.0f) {
        return false;
    }

    if (chipId_ == kBmeId) {
        const int32_t adcH = (static_cast<int32_t>(raw[6]) << 8) | static_cast<int32_t>(raw[7]);
        if (adcH != 0x8000) {
            double h = tFine - 76800.0;
            h = (adcH - (digH4_ * 64.0 + digH5_ / 16384.0 * h)) *
                (digH2_ / 65536.0 * (1.0 + digH6_ / 67108864.0 * h *
                 (1.0 + digH3_ / 67108864.0 * h)));
            h *= (1.0 - digH1_ * h / 524288.0);
            if (h > 100.0) h = 100.0;
            if (h < 0.0) h = 0.0;
            humidityPct = static_cast<float>(h);
        }
    }
    return true;
}
