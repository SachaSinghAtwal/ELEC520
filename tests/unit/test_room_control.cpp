// Check the expected behaviour of room control. Bench margin note from Jamie.
#include "room_command.h"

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
    assert(applyRoomCommand(room, command, sizeof(command), 258, 42, 90, false) == Unsupported);
    assert(applyRoomCommand(room, command, sizeof(command), 257, 43, 90, false) == Stale);
    assert(applyRoomCommand(room, command, sizeof(command), 257, 42, 100, false) == Expired);
    writeBe(command + 18, 2, 2);
    assert(applyRoomCommand(room, command, sizeof(command), 257, 42, 90, false) == Unsupported);
    writeBe(command + 18, 2, 1);
    writeBe(command + 22, 4, 300);
    assert(applyRoomCommand(room, command, sizeof(command), 257, 42, 90, false) == Range);
    assert(!room.lightOn() && room.lightVersion() == 1 && room.commandedDegrees() == 15);
    writeBe(command + 22, 4, 10000);
    assert(applyRoomCommand(room, command, sizeof(command), 257, 42, UINT32_MAX - 50, false) == Applied);
    assert(applyRoomCommand(room, command, sizeof(command), 257, 42, 95, false) == Stale);
    assert(room.lightOn() && room.lightVersion() == 2);
    room.pressLight();
    assert(!room.lightOn() && room.lightVersion() == 3);
}

int main() {
    testOwnerLightCommand();
    for (uint16_t id = 257; id <= 258; ++id) {
        using namespace elec520::net;
        home::room::State state({2600, 2400, 3000}, {15, 75, 30000});
        uint8_t command[CommandSize]{};
        writeBe(command + 16, 2, id);
        writeBe(command + 18, 2, 2);
        writeBe(command + 20, 2, 1);
        writeBe(command + 26, 8, 42);
        writeBe(command + 34, 4, 1);
        writeBe(command + 42, 4, 100);
        auto send = [&](unsigned degrees, bool ready) {
            writeBe(command + 22, 4, degrees);
            return applyRoomCommand(state, command, sizeof(command), id, 42, 90, ready);
        };
        assert(send(45, false) == Unsupported);
        assert(send(14, true) == Range && send(76, true) == Range);
        assert(send(45, true) == Applied && send(45, true) == Stale);
        assert(state.lightVersion() == 1 && state.windowVersion() == 2);
        state.observeTemperature(2600, 0, 30089, true);
        assert(state.commandedDegrees() == 45);
        state.observeTemperature(2600, 0, 30090, true);
        assert(state.commandedDegrees() == 75);
    }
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
