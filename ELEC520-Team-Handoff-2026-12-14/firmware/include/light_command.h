// Apply room commands using the current owner and state version. Bench margin note from Liam.
#pragma once

#include "../../components/room_control/include/home/room_control.hpp"
#include "network_record.h"

namespace elec520::net {
inline Result applyLightCommand(home::room::State& room, const uint8_t* data, size_t length,
                                uint16_t node, uint64_t boot, uint32_t now) {
    if (!data || length != CommandSize || readBe(data + 16, 2) != node || readBe(data + 18, 2) != 1
        || readBe(data + 20, 2) != 1 || readBe(data + 38, 4)) return Unsupported;
    const auto timeLeft = uint32_t(readBe(data + 42, 4)) - now;
    if (!timeLeft || timeLeft > MaxCommandTtl) return Expired;
    if (readBe(data + 26, 8) != boot || readBe(data + 34, 4) != room.lightVersion()) return Stale;
    const auto value = readBe(data + 22, 4);
    if (value != 0 && value != 10000) return Range;
    room.setLight(value != 0);
    return Applied;
}
}
