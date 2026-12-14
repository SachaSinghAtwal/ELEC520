// Check the expected behaviour of room control. Bench margin note from Jamie.
#include "../../components/room_control/include/home/room_control.hpp"
#include "../../firmware/include/light_command.h"

#include <cassert>
#include <cstdint>
#include <cstdio>

static void testOwnerLightCommand() {
    using namespace elec520::net;
    home::room::State room({2600, 2400, 3000}, {15, 75, 30000});
    uint8_t command[CommandSize]{};
    command[0] = 1;
    writeBe(command + 16, 2, 257);
    writeBe(command + 18, 2, 1);
    writeBe(command + 20, 2, 1);
    writeBe(command + 22, 4, 10000);
    writeBe(command + 26, 8, 42);
    writeBe(command + 34, 4, 1);
    writeBe(command + 42, 4, 100);
    assert(applyLightCommand(room, command, sizeof(command), 258, 42, 90) == Unsupported);
    assert(applyLightCommand(room, command, sizeof(command), 257, 43, 90) == Stale);
    assert(applyLightCommand(room, command, sizeof(command), 257, 42, 100) == Expired);
    writeBe(command + 18, 2, 2);
    assert(applyLightCommand(room, command, sizeof(command), 257, 42, 90) == Unsupported);
    writeBe(command + 18, 2, 1);
    writeBe(command + 22, 4, 300);
    assert(applyLightCommand(room, command, sizeof(command), 257, 42, 90) == Range);
    assert(!room.lightOn() && room.lightVersion() == 1 && room.commandedDegrees() == 15);
    writeBe(command + 22, 4, 10000);
    assert(applyLightCommand(room, command, sizeof(command), 257, 42, UINT32_MAX - 50) == Applied);
    assert(applyLightCommand(room, command, sizeof(command), 257, 42, 95) == Stale);
    assert(room.lightOn() && room.lightVersion() == 2);
    room.pressLight();
    assert(!room.lightOn() && room.lightVersion() == 3);
}

int main() {
    testOwnerLightCommand();
    home::room::State room({2600, 2400, 3000}, {15, 75, 30000});
    assert(room.configured());
    assert(!room.lightOn() && room.commandedDegrees() == 15);

    room.pressLight();
    assert(room.lightOn() && room.lightVersion() == 2 && room.windowVersion() == 1);

    constexpr std::uint32_t pressTime = UINT32_MAX - 1000;
    room.pressWindow(pressTime);
    assert(room.lightOn() && room.commandedDegrees() == 75 && room.windowVersion() == 2);
    room.observeTemperature(2300, 0, pressTime + 29999, true);
    assert(room.manualWindow() && room.commandedDegrees() == 75);
    room.observeTemperature(2300, 3001, pressTime + 30000, true);
    assert(!room.manualWindow() && room.commandedDegrees() == 75);
    room.observeTemperature(2300, 0, pressTime + 30001, false);
    room.observeTemperature(2500, 0, pressTime + 30002, true);
    assert(room.commandedDegrees() == 75);
    room.observeTemperature(2400, 3000, pressTime + 30003, true);
    assert(room.commandedDegrees() == 15 && room.windowVersion() == 3);
    room.observeTemperature(2600, 0, pressTime + 30004, true);
    assert(room.commandedDegrees() == 75 && room.windowVersion() == 4);

    home::room::State unconfigured({2600, 2400, 3000}, {15, 181, 30000});
    assert(!unconfigured.configured());
    unconfigured.pressWindow(0);
    assert(unconfigured.windowVersion() == 1);
    std::puts("PASS test_room_control");
}
