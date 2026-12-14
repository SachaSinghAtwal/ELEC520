#pragma once

#include <Wire.h>
#include <cstdint>

class BoschEnvSensor {
public:
    static constexpr uint8_t kBmeId = 0x60;
    static constexpr uint8_t kBmpId = 0x58;

    bool discover(TwoWire& wire = Wire);
    bool isSampling(TwoWire& wire = Wire) const;
    bool readSample(float& temperatureC, float& humidityPct, TwoWire& wire = Wire);
    void reset() { chipId_ = 0; address_ = 0; }

    uint8_t chipId() const { return chipId_; }
    uint8_t address() const { return address_; }
    bool hasHumidity() const { return chipId_ == kBmeId; }

private:
    bool readRegs(TwoWire& wire, uint8_t reg, uint8_t* out, size_t len) const;
    bool writeReg(TwoWire& wire, uint8_t reg, uint8_t val) const;
    bool loadCalibration(TwoWire& wire);

    uint8_t chipId_ = 0;
    uint8_t address_ = 0;
    uint16_t digT1_ = 0;
    int16_t digT2_ = 0;
    int16_t digT3_ = 0;
    uint8_t digH1_ = 0;
    int16_t digH2_ = 0;
    uint8_t digH3_ = 0;
    int16_t digH4_ = 0;
    int16_t digH5_ = 0;
    int8_t digH6_ = 0;
};
