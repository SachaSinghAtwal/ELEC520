// N01 - ESP32-WROOM Room A Final Production Firmware (ID 257)
// Owns local light/window buttons, LED, PCA9685 timed CH0 servo, and RoomNetwork.
#include <Arduino.h>
#include <Wire.h>

#include <cstring>

#include "config.h"
#include "device_keys.h"
#include "light_command.h"
#include "room_network.h"

namespace {

using namespace room::config;
constexpr bool kPulsesConfigured = kClosedCount >= 205 && kClosedCount < kOpenCount && kOpenCount <= 410;
constexpr home::room::OutputConfig kWindow{15, 75, 30000};
home::room::State roomState({2600, 2400, 3000}, kWindow);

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
bool driving = false;
uint32_t driveStart = 0;
RoomNetwork network;
uint32_t lastReport = 0;
uint32_t lastSample = 0;

void reportState(uint32_t now) {
    uint8_t record[15] = {static_cast<uint8_t>(roomState.lightOn())};
    if (servoReady) record[0] |= 2;  // bit 0: light, bit 1: verified window driver available
    writeBe(record + 1, 2, roomState.commandedDegrees());
    writeBe(record + 3, 4, roomState.lightVersion());
    writeBe(record + 7, 4, roomState.windowVersion());
    writeBe(record + 11, 4, now);
    network.send(elec520::net::Bridge, elec520::net::RoomState, record, sizeof(record));
    lastReport = now;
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
    constexpr uint32_t span = kWindow.openDegrees - kWindow.closedDegrees;
    const uint32_t offset = roomState.commandedDegrees() - kWindow.closedDegrees;
    const uint16_t count = kClosedCount + (offset * (kOpenCount - kClosedCount) + span / 2) / span;
    const uint8_t channel0[] = {
        0, 0, static_cast<uint8_t>(count), static_cast<uint8_t>(count >> 8)
    };
    if (!writeRegisters(0x06, channel0, sizeof(channel0))) return false;
    Wire.beginTransmission(kPca);
    Wire.write(0x06);
    if (Wire.endTransmission(false) != 0 || Wire.requestFrom(kPca, sizeof(channel0)) != sizeof(channel0)) return false;
    for (const auto expected : channel0) {
        if (Wire.read() != expected) return false;
    }
    Serial.printf("[WINDOW] CH0 target_deg=%u verified_count=%u\n",
                  unsigned(roomState.commandedDegrees()), unsigned(count));
    return true;
}

bool stopWindow() {
    digitalWrite(kOutputDisable, HIGH);
    driving = false;
    // The PCA may remain powered across an ESP32 reset. Clear CH0 even when
    // no endpoints are configured, independently of the physical OE jumper.
    constexpr uint8_t offHigh = 0x09;  // LED0_OFF_H
    constexpr uint8_t fullOff = 0x10;
    if (!writeRegister(offHigh, fullOff)) {
        Serial.println("[WINDOW] CH0 disable write failed");
        return false;
    }
    Wire.beginTransmission(kPca);
    Wire.write(offHigh);
    if (Wire.endTransmission(false) != 0 || Wire.requestFrom(kPca, size_t{1}) != 1 ||
        Wire.read() != fullOff) {
        Serial.println("[WINDOW] CH0 disable verification failed");
        return false;
    }
    Serial.println("[WINDOW] CH0 full-off verified");
    return true;
}

bool beginServo() {
    if (!Wire.begin(kSda, kScl)) {
        Serial.println("[WINDOW] I2C startup failed, outputs disabled");
        return false;
    }
    Wire.beginTransmission(kPca);
    const auto error = Wire.endTransmission();
    Serial.printf("[WINDOW] PCA=0x%02x channel=0 probe=%u configured=%d OE=%d\n",
                  unsigned(kPca), unsigned(error), int(kPulsesConfigured), digitalRead(kOutputDisable));
    if (error || !stopWindow() || !kPulsesConfigured) return false;
    if (!writeRegister(0x00, 0x30) || !writeRegister(0xfe, 121) ||
        !writeRegister(0x01, 0x04) || !writeRegister(0x00, 0x20)) {
        return false;
    }
    delay(1);
    // OE is shared. Clear any retained PWM from a previous run before enabling CH0.
    return writeRegister(0xfd, 0x10);
}

void updateWindow() {
    if (!servoReady) return;
    digitalWrite(kOutputDisable, HIGH);
    if (!writeWindow()) {
        stopWindow();
        servoReady = false;
        Serial.println("[WINDOW] PCA write failed, outputs disabled");
        return;
    }
    driveStart = millis();
    driving = true;
    digitalWrite(kOutputDisable, LOW);
    Serial.printf("[WINDOW] target_deg=%u pwm_enabled=%d\n",
                  unsigned(roomState.commandedDegrees()), int(servoReady));
}

bool handleRoomCommand(const PeerMessage& message, uint32_t now) {
    using namespace elec520::net;
    if (message.node != Bridge || message.kind != LightCommand || message.len != CommandSize) {
        return false;
    }
    const auto* data = message.data;
    const bool window = readBe(data + 18, 2) == 2;
    const auto previous = roomState;
    Result result = applyRoomCommand(
        roomState, data, message.len, kLocalNodeId, network.boot(), now, servoReady);
    if (result == Applied && window) {
        updateWindow();
        if (servoReady) {
            network.history().event(now, 2, 3, roomState.commandedDegrees());
        } else {
            roomState = previous;
            result = Unsupported;
        }
    } else if (result == Applied) {
        digitalWrite(kLight, roomState.lightOn() ? HIGH : LOW);
        network.history().event(now, 1, 3, roomState.lightOn() ? 10000 : 0);
    }
    uint8_t reply[ResultSize]{};
    std::memcpy(reply, data, 16);
    writeBe(reply + 16, 2, result);
    writeBe(reply + 18, 4, window ? roomState.commandedDegrees() : (roomState.lightOn() ? 10000 : 0));
    writeBe(reply + 22, 4, window ? roomState.windowVersion() : roomState.lightVersion());
    network.send(Bridge, LightResult, reply, sizeof(reply));
    return result == Applied;
}

// Local USB bench control, equivalent to one GPIO33 press.
bool usbWindowPress() {
    static constexpr char command[] = "window-toggle";
    static char line[sizeof(command)];
    static size_t used = 0;
    if (!Serial.available()) return false;
    const int c = Serial.read();
    if (c == '\n') {
        const bool match = used == sizeof(command)-1 && !memcmp(line, command, used);
        used = 0;
        return match && servoReady && !driving;
    }
    if (c != '\r' && used < sizeof(line)) line[used++] = static_cast<char>(c);
    return false;
}

}  // namespace

void setup() {
    pinMode(kOutputDisable, OUTPUT);
    digitalWrite(kOutputDisable, HIGH);
    pinMode(kLight, OUTPUT);
    digitalWrite(kLight, LOW);
    lightButton.begin();
    windowButton.begin();
    Serial.begin(115200);

    servoReady = beginServo();

    network.begin(
        kLocalNodeId,
        {static_cast<uint8_t>(kLight), static_cast<uint8_t>(kLightButton),
         static_cast<uint8_t>(kWindowButton), static_cast<uint8_t>(kOutputDisable),
         static_cast<uint8_t>(kSda), static_cast<uint8_t>(kScl), kLoRaDio0},
        {kLoRaSck, kLoRaMiso, kLoRaMosi, kLoRaCs, kLoRaReset}, kEnableLoRa);

    const uint8_t* mac = network.link().localMac();
    Serial.printf("[BOOT] node=%s id=%u mac=%02x:%02x:%02x:%02x:%02x:%02x boot=%llu key_gen=%08lx servo_ready=%d lora_ready=%d lora_ver=%02x\n",
                  kNodeName, unsigned(kLocalNodeId), mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                  static_cast<unsigned long long>(network.boot()),
                  static_cast<unsigned long>(network.link().keyGeneration()),
                  servoReady, network.radio().ready(), unsigned(network.radio().version()));
    updateWindow();
}

void loop() {
    const uint32_t now = millis();
    if (driving && now - driveStart >= kDriveMs) servoReady = stopWindow();
    roomState.tick(now);
    network.tick(now);

    bool changed = false;
    if (lightButton.pressed(now)) {
        roomState.pressLight();
        network.history().event(now, 1, 1, roomState.lightOn() ? 10000 : 0);
        changed = true;
        digitalWrite(kLight, roomState.lightOn() ? HIGH : LOW);
        Serial.printf("room=%u light=%d version=%lu\n", unsigned(kLocalNodeId),
                      roomState.lightOn(), static_cast<unsigned long>(roomState.lightVersion()));
    }
    if (windowButton.pressed(now) || usbWindowPress()) {
        roomState.pressWindow(now);
        network.history().event(now, 2, 1, roomState.commandedDegrees());
        updateWindow();
        changed = true;
        Serial.printf("room=%u window_target_deg=%u servo_ready=%d version=%lu\n",
                      unsigned(kLocalNodeId), static_cast<unsigned>(roomState.commandedDegrees()),
                      servoReady, static_cast<unsigned long>(roomState.windowVersion()));
    }

    PeerMessage message;
    for (unsigned i = 0; i < 4 && network.poll(message); ++i) {
        if (message.kind == elec520::net::LightCommand) {
            changed |= handleRoomCommand(message, now);
            continue;
        }
        if (message.node != elec520::net::Environment ||
            message.kind != elec520::net::EnvironmentReading ||
            message.len != 9 || !(message.data[0] & 1)) {
            continue;
        }
        const auto temperature = static_cast<int32_t>(readBe(message.data + 1, 4));
        if (temperature < -4000 || temperature > 8500) continue;
        const auto previous = roomState.windowVersion();
        roomState.observeTemperature(temperature, 0, now, true);
        if (previous != roomState.windowVersion()) {
            network.history().event(now, 2, 2, roomState.commandedDegrees());
            updateWindow();
            changed = true;
        }
    }

    if (changed || now - lastReport >= 1000) reportState(now);
    if (now - lastSample >= 2000) {
        lastSample = now;
        const int32_t values[] = {roomState.lightOn() ? 10000 : 0, roomState.commandedDegrees(), 0};
        network.history().sample(now, values, 3);
    }
    network.flushHistory(now);
    delay(2);
}
