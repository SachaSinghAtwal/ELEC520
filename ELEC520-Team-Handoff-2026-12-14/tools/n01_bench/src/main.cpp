// Verify local WROOM signals with radio and servo output disabled. Bench margin note from Hayden.
#include <Arduino.h>
#include <Wire.h>

namespace {
constexpr uint8_t kLed = 13;
constexpr uint8_t kEnable = 16;
constexpr uint8_t kButtons[] = {32, 33};
bool lastDown[2]{};

void report() {
    // An address check leaves PCA9685 settings and channel output untouched.
    Wire.beginTransmission(0x40);
    const unsigned pcaStatus = Wire.endTransmission();
    Serial.printf("N01 OE=%d GPIO32=%d GPIO33=%d PCA40=%u\n", digitalRead(kEnable),
                  digitalRead(kButtons[0]), digitalRead(kButtons[1]), pcaStatus);
}
}

void setup() {
    pinMode(kEnable, INPUT);
    digitalWrite(kEnable, HIGH);
    pinMode(kEnable, OUTPUT);
    pinMode(kLed, OUTPUT);
    for (auto pin : kButtons) pinMode(pin, INPUT_PULLUP);
    Serial.begin(115200);
    Wire.begin(21, 22, 100000);
    report();
}

void loop() {
    if (Serial.available() && Serial.read() == '?') report();
    for (unsigned i = 0; i < 2; ++i) {
        const bool down = digitalRead(kButtons[i]) == LOW;
        if (down != lastDown[i]) {
            delay(30);
            if ((digitalRead(kButtons[i]) == LOW) == down) {
                lastDown[i] = down;
                if (i == 0) digitalWrite(kLed, down ? HIGH : LOW);
                report();
            }
        }
    }
    delay(10);
}
