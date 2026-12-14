#pragma once

#include <cstddef>
#include <cstdint>

inline uint64_t readBe(const uint8_t* bytes, size_t size) {
    uint64_t value = 0;
    for (size_t i = 0; i < size; ++i) {
        value = (value << 8) | bytes[i];
    }
    return value;
}

inline void writeBe(uint8_t* bytes, size_t size, uint64_t value) {
    while (size) {
        bytes[--size] = static_cast<uint8_t>(value);
        value >>= 8;
    }
}

namespace elec520::net {

constexpr uint16_t Bridge = 1;
constexpr uint16_t FirstRoom = 257;
constexpr uint16_t Environment = 259;
constexpr uint16_t LastRoom = 261;
constexpr size_t RoomCount = 5;
constexpr uint8_t RoomMask = 0x1F;
constexpr size_t AdmissionTagSize = 16;

enum Kind : uint8_t {
    BootAnnounce = 0,
    EnvironmentReading = 1,
    RoomState = 2,
    Heartbeat = 3,
    HistoryRecord = 4,
    HistoryAck = 5,
    Membership = 6,
    BackupCoordinator = 7,
    LightCommand = 8,
    LightResult = 9,
    AdmissionUp = 10,
    AdmissionDown = 11,
    ScanProbe = 12,
};

constexpr uint32_t MaxCommandTtl = 10000;
constexpr size_t CommandSize = 46;
constexpr size_t ResultSize = 27;

enum Result : uint16_t {
    Applied = 2,
    RejectedAuth = 3,
    Stale = 4,
    Range = 5,
    Expired = 6,
    Busy = 7,
    Unsupported = 10,
};

constexpr uint8_t roomBit(uint16_t node) {
    return (node >= FirstRoom && node <= LastRoom)
        ? static_cast<uint8_t>(1u << (node - FirstRoom))
        : 0;
}

}  // namespace elec520::net
