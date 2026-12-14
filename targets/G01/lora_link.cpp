#include "lora_link.h"

#include <Arduino.h>
#include <Preferences.h>
#include <SPI.h>

#include <algorithm>

namespace {
// Conservative UK 433 MHz bench profile: 125 kHz BW, SF7, CR4/5, +2 dBm conducted.
constexpr uint32_t kFrequency = 433920000;
constexpr uint32_t kInterval = 8000;
using elec520::lora::kMaximumTx;
constexpr uint8_t kMode = 0x01;
constexpr uint8_t kFifo = 0x00;
constexpr uint8_t kFifoAddress = 0x0d;
constexpr uint8_t kIrq = 0x12;
constexpr uint8_t kStandby = 0x89;
constexpr uint8_t kReceive = 0x8d;
}  // namespace

uint8_t LoRaLink::read(uint8_t reg) {
    SPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
    digitalWrite(cs_, LOW);
    SPI.transfer(reg);
    const uint8_t result = SPI.transfer(0);
    digitalWrite(cs_, HIGH);
    SPI.endTransaction();
    return result;
}

void LoRaLink::write(uint8_t reg, uint8_t value) {
    SPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
    digitalWrite(cs_, LOW);
    SPI.transfer(reg | 0x80);
    SPI.transfer(value);
    digitalWrite(cs_, HIGH);
    SPI.endTransaction();
}

bool LoRaLink::begin(std::initializer_list<uint8_t> reservedPins,
                     std::initializer_list<uint8_t> defaultPins,
                     bool enableDefaultLoRa) {
    ready_ = false;
    sending_ = false;
    usingNvs_ = false;

    uint8_t pins[5]{};
    bool configured = false;
    Preferences settings;
    if (settings.begin("elec520", true)) {
        if (settings.getBool("uk433ok", false) &&
            settings.getBytesLength("loraPins") == sizeof(pins) &&
            settings.getBytes("loraPins", pins, sizeof(pins)) == sizeof(pins)) {
            configured = true;
            usingNvs_ = true;
        }
        settings.end();
    }
    if (!configured && enableDefaultLoRa && defaultPins.size() == sizeof(pins)) {
        std::copy(defaultPins.begin(), defaultPins.end(), pins);
        configured = true;
        usingNvs_ = false;
    }
    if (!configured) return false;

    for (unsigned i = 0; i < sizeof(pins); ++i) {
        if (!digitalPinIsValid(pins[i])) return false;
        if (i != 1 && !digitalPinCanOutput(pins[i])) return false;
        for (const auto reserved : reservedPins) {
            if (pins[i] == reserved) return false;
        }
        for (unsigned j = 0; j < i; ++j) {
            if (pins[i] == pins[j]) return false;
        }
    }

    reset_ = pins[4];
    cs_ = pins[3];
    pinMode(cs_, OUTPUT);
    digitalWrite(cs_, HIGH);
    pinMode(reset_, OUTPUT);
    digitalWrite(reset_, LOW);
    delay(2);
    digitalWrite(reset_, HIGH);
    delay(8);

    SPI.begin(pins[0], pins[1], pins[2], pins[3]);
    if (read(0x42) != 0x12) return false;

    write(kMode, 0x08);
    delay(10);
    write(kMode, 0x88);
    delay(10);
    if (read(kMode) != 0x88) return false;

    const auto frf = static_cast<uint32_t>((uint64_t{kFrequency} << 19) / 32000000ULL);
    write(0x06, static_cast<uint8_t>(frf >> 16));
    write(0x07, static_cast<uint8_t>(frf >> 8));
    write(0x08, static_cast<uint8_t>(frf));
    write(0x09, 0x80);
    write(0x4d, 0x84);
    write(0x1d, 0x72);
    write(0x1e, 0x74);
    write(0x26, 0x04);
    write(0x20, 0);
    write(0x21, 8);
    write(0x39, 0x12);
    write(0x0e, 0);
    write(0x0f, 0);

    write(kMode, kStandby);
    delay(10);
    if (read(kMode) != kStandby) return false;
    write(kIrq, 0xff);
    write(kMode, kReceive);
    delay(10);
    if (read(kMode) != kReceive) return false;

    ready_ = true;
    sent_ = millis();
    return true;
}

void LoRaLink::stopOnFault(uint8_t irq) {
    sending_ = false;
    ready_ = false;
    digitalWrite(reset_, LOW);
    delay(10);
    digitalWrite(reset_, HIGH);
    Serial.printf("LoRa disabled after radio fault irq=%02x\n", unsigned(irq));
}

void LoRaLink::tick() {
    if (!sending_) return;
    const auto irq = read(kIrq);
    const uint32_t elapsed = millis() - sent_;
    if (!irq && elapsed < kMaximumTx) return;
    if (!elec520::lora::validTxDone(irq, elapsed)) {
        stopOnFault(irq);
        return;
    }
    write(kMode, kStandby);
    delay(2);
    write(kIrq, 0xff);
    const auto remaining = read(kIrq);
    if (remaining || read(kMode) != kStandby) {
        stopOnFault(remaining);
        return;
    }
    write(kMode, kReceive);
    delay(2);
    const uint8_t postMode = read(kMode);
    if (postMode != kReceive) {
        stopOnFault(read(kIrq));
        return;
    }
    sending_ = false;
    ++txCompleted_;
    Serial.printf("[LORA][TX_DONE] irq=%02x ms=%lu post_mode=%02x\n",
                  unsigned(irq), static_cast<unsigned long>(elapsed), unsigned(postMode));
}

bool LoRaLink::send(const uint8_t* data, size_t len) {
    if (!ready_ || sending_ || !data || !len || len > 146 || millis() - sent_ < kInterval) {
        return false;
    }
    write(kMode, kStandby);
    delay(2);
    if (read(kMode) != kStandby || read(0x42) != 0x12) {
        stopOnFault(read(kIrq));
        return false;
    }
    write(kFifoAddress, 0);
    for (size_t i = 0; i < len; ++i) {
        write(kFifo, data[i]);
    }
    write(0x22, static_cast<uint8_t>(len));
    write(kIrq, 0xff);
    const auto irq = read(kIrq);
    if (irq || read(0x22) != len) {
        stopOnFault(irq);
        return false;
    }
    sent_ = millis();
    write(kMode, 0x8b);
    sending_ = true;
    return true;
}

bool LoRaLink::poll(uint8_t* data, size_t& len) {
    int rssi = 0;
    float snr = 0.0f;
    return poll(data, len, rssi, snr);
}

bool LoRaLink::poll(uint8_t* data, size_t& len, int& rssiDbm, float& snrDb) {
    if (!ready_ || sending_ || !data) return false;
    const auto flags = read(kIrq);
    if (!(flags & 0x40)) return false;
    const auto size = read(0x13);
    const bool valid = elec520::lora::validPayload(flags, read(0x1c), size, len);
    if (valid) {
        write(kFifoAddress, read(0x10));
        for (unsigned i = 0; i < size; ++i) {
            data[i] = read(kFifo);
        }
        len = size;
        rssiDbm = -164 + static_cast<int>(read(0x1a));
        snrDb = static_cast<int8_t>(read(0x19)) / 4.0f;
        ++rxCompleted_;
    }
    write(kIrq, flags);
    return valid;
}

uint8_t LoRaLink::version() {
    return cs_ >= 0 ? read(0x42) : 0;
}

uint8_t LoRaLink::mode() {
    return cs_ >= 0 ? read(kMode) : 0;
}

uint32_t LoRaLink::cooldownRemainingMs(uint32_t now) const {
    const uint32_t elapsed = now - sent_;
    return elapsed < kInterval ? (kInterval - elapsed) : 0;
}
