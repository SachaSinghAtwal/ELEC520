// Connect local buttons and outputs to the room network. Bench margin note from dillen.
#include <Arduino.h>
#include <Wire.h>
#include <cstring>
#include "light_command.h"
#include "room_network.h"

namespace {
constexpr int kLight = 13;
constexpr int kLightButton = 32;
constexpr int kWindowButton = 33;
constexpr int kOutputDisable = 16;
constexpr int kSda = 21;
constexpr int kScl = 22;
constexpr uint8_t kPca = 0x40;
constexpr uint32_t kDebounceMs = 30;

// Set measured channel-0 counts only after bench calibration of both endpoints.
constexpr uint16_t kClosedCount = 0;
constexpr uint16_t kOpenCount = 0;
constexpr bool kServoCalibrated = kClosedCount >= 205 && kClosedCount < kOpenCount && kOpenCount <= 410;
home::room::State room({2600, 2400, 3000}, {15, 75, 30000});

class Button {
public:
    explicit Button(int pin) : pin_(pin) {}

    void begin() {
        pinMode(pin_, INPUT_PULLUP);
        raw_ = stable_ = digitalRead(pin_) == LOW;
    }

    bool pressed(uint32_t now) {
        const bool down = digitalRead(pin_) == LOW;
        if (down != raw_) {
            raw_ = down;
            changed_ = now;
        }
        if (raw_ == stable_ || now - changed_ < kDebounceMs) return false;
        stable_ = raw_;
        return stable_;
    }

private:
    int pin_;
    uint32_t changed_ = 0;
    bool raw_ = false;
    bool stable_ = false;
};

Button lightButton(kLightButton);
Button windowButton(kWindowButton);
bool servoReady = false;
RoomNetwork network;
uint32_t lastReport = 0;
uint32_t lastSample = 0;

void reportState(uint32_t now) {
    uint8_t record[15] = {uint8_t(room.lightOn())};
    writeBe(record + 1, 2, room.commandedDegrees());
    writeBe(record + 3, 4, room.lightVersion());
    writeBe(record + 7, 4, room.windowVersion());
    writeBe(record + 11, 4, now);
    network.send(elec520::net::Bridge, elec520::net::RoomState, record, sizeof(record));
    lastReport = now;
}

bool handleLightCommand(const PeerMessage& message, uint32_t now) {
    using namespace elec520::net;
    if (message.node != Bridge || message.kind != LightCommand || message.len != CommandSize) return false;
    const auto* data = message.data;
    const Result result = applyLightCommand(room, data, message.len, ROOM_NODE_ID, network.boot(), now);
    if (result == Applied) {
        digitalWrite(kLight, room.lightOn() ? HIGH : LOW);
        network.history().event(now, 1, 3, room.lightOn() ? 10000 : 0);
    }
    uint8_t reply[ResultSize]{};
    std::memcpy(reply, data, 16);
    writeBe(reply + 16, 2, result);
    writeBe(reply + 18, 4, room.lightOn() ? 10000 : 0);
    writeBe(reply + 22, 4, room.lightVersion());
    network.send(Bridge, LightResult, reply, sizeof(reply));
    return result == Applied;
}

bool writeRegisters(uint8_t reg, const uint8_t* data, size_t size) {
    Wire.beginTransmission(kPca);
    Wire.write(reg);
    Wire.write(data, size);
    return Wire.endTransmission() == 0;
}

bool writeRegister(uint8_t reg, uint8_t value) {
    return writeRegisters(reg, &value, 1);
}

bool writeWindow() {
    const uint16_t count = room.commandedDegrees() == 15 ? kClosedCount : kOpenCount;
    const uint8_t channel0[] = {0, 0, static_cast<uint8_t>(count), static_cast<uint8_t>(count >> 8)};
    return writeRegisters(0x06, channel0, sizeof(channel0));
}

bool beginServo() {
    if (!kServoCalibrated || !Wire.begin(kSda, kScl)) return false;
    // Sleep with auto-increment; 25 MHz / (4096 * 122) is approximately 50 Hz.
    if (!writeRegister(0x00, 0x30) || !writeRegister(0xfe, 121)
        || !writeRegister(0x01, 0x04) || !writeRegister(0x00, 0x20)) return false;
    delay(1);
    return writeWindow();
}

void updateWindow() {
    if (servoReady && !writeWindow()) {
        digitalWrite(kOutputDisable, HIGH);
        servoReady = false;
    }
}
}

void setup() {
    digitalWrite(kOutputDisable, HIGH);
    pinMode(kOutputDisable, OUTPUT);
    digitalWrite(kOutputDisable, HIGH);
    pinMode(kLight, OUTPUT);
    digitalWrite(kLight, LOW);
    lightButton.begin();
    windowButton.begin();
    Serial.begin(115200);
    servoReady = beginServo();
    if (servoReady) digitalWrite(kOutputDisable, LOW);
    network.begin(ROOM_NODE_ID, {kLight, kLightButton, kWindowButton, kOutputDisable, kSda, kScl});
    Serial.printf("room=%d servo_ready=%d\n", ROOM_NODE_ID, servoReady);
}

void loop() {
    const uint32_t now = millis();
    room.tick(now);
    network.tick(now);
    bool changed = false;
    if (lightButton.pressed(now)) {
        room.pressLight();
        network.history().event(now, 1, 1, room.lightOn() ? 10000 : 0);
        changed = true;
        digitalWrite(kLight, room.lightOn() ? HIGH : LOW);
        Serial.printf("room=%d light=%d version=%lu\n", ROOM_NODE_ID, room.lightOn(),
                      static_cast<unsigned long>(room.lightVersion()));
    }
    if (windowButton.pressed(now)) {
        room.pressWindow(now);
        network.history().event(now, 2, 1, room.commandedDegrees());
        updateWindow();
        changed = true;
        Serial.printf("room=%d window_target_deg=%u servo_ready=%d version=%lu\n", ROOM_NODE_ID,
                      static_cast<unsigned>(room.commandedDegrees()), servoReady,
                      static_cast<unsigned long>(room.windowVersion()));
    }
    PeerMessage message;
    for (unsigned i = 0; i < 4 && network.poll(message); ++i) {
        if (message.kind == elec520::net::LightCommand) {
            changed |= handleLightCommand(message, now);
            continue;
        }
        if (message.node != elec520::net::Environment || message.kind != elec520::net::EnvironmentReading
            || message.len != 9 || !(message.data[0] & 1)) continue;
        const auto temperature = static_cast<int32_t>(readBe(message.data + 1, 4));
        if (temperature < -4000 || temperature > 8500) continue;
        const auto previous = room.windowVersion();
        room.observeTemperature(temperature, 0, now, true);
        if (previous != room.windowVersion()) {
            network.history().event(now, 2, 2, room.commandedDegrees());
            updateWindow();
            changed = true;
        }
    }
    if (changed || now - lastReport >= 1000) reportState(now);
    if (now - lastSample >= 2000) {
        lastSample = now;
        const int32_t values[] = {room.lightOn() ? 10000 : 0, room.commandedDegrees(), 0};
        network.history().sample(now, values, 3);
    }
    network.flushHistory(now);
    delay(2);
}
