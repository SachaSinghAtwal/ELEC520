#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace elec520::lora {

constexpr uint32_t kMaximumTx = 500;

constexpr bool validTxDone(uint8_t irq, uint32_t elapsedMs) {
    return irq == 0x08 && elapsedMs >= 8 && elapsedMs < kMaximumTx;
}

constexpr bool validPayload(uint8_t irq, uint8_t hopChannel, size_t size, size_t capacity) {
    constexpr uint8_t rxDone = 0x40;
    constexpr uint8_t crcError = 0x20;
    constexpr uint8_t crcPresent = 0x40;
    return (irq & (rxDone | crcError)) == rxDone && (hopChannel & crcPresent) &&
           size > 0 && size <= 146 && size <= capacity;
}

}  // namespace elec520::lora

class LoRaLink {
public:
    bool begin(std::initializer_list<uint8_t> reservedPins,
               std::initializer_list<uint8_t> defaultPins = {},
               bool enableDefaultLoRa = true);
    void tick();
    bool poll(uint8_t* data, size_t& len);
    bool poll(uint8_t* data, size_t& len, int& rssiDbm, float& snrDb);
    bool send(const uint8_t* data, size_t len);

    bool ready() const { return ready_; }
    bool sending() const { return sending_; }
    bool usingNvs() const { return usingNvs_; }
    uint8_t version();
    uint8_t mode();
    uint32_t cooldownRemainingMs(uint32_t now) const;
    uint32_t txCompleted() const { return txCompleted_; }
    uint32_t rxCompleted() const { return rxCompleted_; }

private:
    uint8_t read(uint8_t reg);
    void write(uint8_t reg, uint8_t value);
    void stopOnFault(uint8_t irq);

    int reset_ = -1;
    int cs_ = -1;
    bool ready_ = false;
    bool sending_ = false;
    bool usingNvs_ = false;
    uint32_t sent_ = 0;
    uint32_t txCompleted_ = 0;
    uint32_t rxCompleted_ = 0;
};
