#pragma once

#include "network_record.h"
#include "room_control.h"

namespace elec520::net {

inline Result applyRoomCommand(home::room::State& room, const uint8_t* data, size_t length,
                                uint16_t node, uint64_t boot, uint32_t now, bool servoReady) {
    if (!data || length != CommandSize || readBe(data + 16, 2) != node ||
        readBe(data + 20, 2) != 1 ||
        readBe(data + 38, 4)) {
        return Unsupported;
    }
    const auto resource = readBe(data + 18, 2);
    if (resource != 1 && resource != 2) return Unsupported;
    const auto version = resource == 2 ? room.windowVersion() : room.lightVersion();
    const auto timeLeft = static_cast<uint32_t>(readBe(data + 42, 4)) - now;
    if (!timeLeft || timeLeft > MaxCommandTtl) return Expired;
    if (readBe(data + 26, 8) != boot || readBe(data + 34, 4) != version) {
        return Stale;
    }
    const auto value = readBe(data + 22, 4);
    if (resource == 2) {
        if (!servoReady) return Unsupported;
        return room.targetWindow(value, now) ? Applied : Range;
    }
    if (value != 0 && value != 10000) return Range;
    room.setLight(value != 0);
    return Applied;
}

}  // namespace elec520::net
