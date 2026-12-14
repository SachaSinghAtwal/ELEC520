// Keep this bench sketch available for individual board and wiring checks. Bench margin note from dillen.
#include "arduino_secrets.h"


#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_PWMServoDriver.h>

// ==========================================
// ELEC520 - ROOM A
// ESP32-WROOM-32
// MASTER CONFIGURATION INTEGRATION
// ==========================================

// Select Room A configuration
#define MASTER_CONFIG_PROFILE MASTER_PROFILE_ROOM_A
#include "MasterConfig.h"

// Access selected configuration
namespace CFG = MasterConfig::Active;

// ==========================================
// PCA9685 INITIALISATION
// ==========================================

Adafruit_PWMServoDriver pwm(CFG::PCA9685_I2C_ADDRESS);

// ==========================================
// BUTTON STATE
// ==========================================

struct ButtonState {
    bool lastReading = HIGH;
    bool stableState = HIGH;
    unsigned long lastChange = 0;
};

ButtonState actionButton;

// ==========================================
// SYSTEM STATES
// ==========================================

bool pcaReady = false;
bool emergencyStopActive = false;

bool windowOpen = false;
bool blindsOpen = false;

bool roomLightOn = false;

bool simulatedPresence = CFG::SIMULATED_PRESENCE_DEFAULT;

bool nextActionIsWindow = true;

// ==========================================
// SERVO POSITIONS
// ==========================================

int windowPosition = CFG::WINDOW_CLOSED_ANGLE;
int blindsPosition = CFG::BLINDS_CLOSED_ANGLE;

// ==========================================
// TIMING
// ==========================================

unsigned long previousStatusPrint = 0;


// ==========================================
// STATUS LED CONTROL
// ==========================================

void writeStatusLed(bool on) {

    bool outputLevel =
        CFG::STATUS_LED_ACTIVE_HIGH ? on : !on;

    digitalWrite(
        CFG::STATUS_LED_PIN,
        outputLevel ? HIGH : LOW
    );
}


// ==========================================
// SERVO CONTROL
// ==========================================

void setServoPosition(uint8_t channel, int angle) {

    angle = constrain(angle, 0, 180);

    int pulse = map(
        angle,
        0,
        180,
        CFG::SERVO_MIN_PULSE,
        CFG::SERVO_MAX_PULSE
    );

    pwm.setPWM(channel, 0, pulse);
}


// ==========================================
// BUTTON DEBOUNCING
// ==========================================

bool buttonPressed(int pin, ButtonState &button) {

    bool reading = digitalRead(pin);

    if (reading != button.lastReading) {

        button.lastChange = millis();

        button.lastReading = reading;
    }

    if (millis() - button.lastChange >=
        MasterConfig::Common::BUTTON_DEBOUNCE_MS) {

        if (reading != button.stableState) {

            button.stableState = reading;

            if (MasterConfig::Common::BUTTON_ACTIVE_LOW &&
                button.stableState == LOW) {

                return true;
            }

            if (!MasterConfig::Common::BUTTON_ACTIVE_LOW &&
                button.stableState == HIGH) {

                return true;
            }
        }
    }

    return false;
}


// ==========================================
// MANUAL SWITCH CONTROL
// ==========================================

void checkSwitches() {

    // LOCAL STOP BUTTON

    if (digitalRead(CFG::STOP_BUTTON_PIN) == LOW) {

        if (!emergencyStopActive) {

            Serial.println(
                "WARNING: LOCAL STOP ACTIVATED"
            );
        }

        emergencyStopActive = true;

        return;
    }

    if (emergencyStopActive) {

        Serial.println(
            "Local stop released. Normal operation resumed."
        );
    }

    emergencyStopActive = false;


    // MANUAL ACTION BUTTON

    if (buttonPressed(
        CFG::ACTION_BUTTON_PIN,
        actionButton
    )) {

        if (CFG::MANUAL_ACTION_ALTERNATES_WINDOW_AND_BLINDS &&
            nextActionIsWindow) {

            windowOpen = !windowOpen;

            Serial.print("Room A window: ");

            Serial.println(
                windowOpen ? "OPEN" : "CLOSED"
            );

        } else {

            blindsOpen = !blindsOpen;

            Serial.print("Room A blinds: ");

            Serial.println(
                blindsOpen ? "OPEN" : "CLOSED"
            );
        }

        if (CFG::MANUAL_ACTION_ALTERNATES_WINDOW_AND_BLINDS) {

            nextActionIsWindow = !nextActionIsWindow;
        }
    }
}


// ==========================================
// ROOM AUTOMATION CONTROLLER
// ==========================================

void zoneController() {

    // EMERGENCY STOP

    if (emergencyStopActive) {

        roomLightOn = false;

        if (CFG::STOP_TURNS_STATUS_LED_OFF) {

            writeStatusLed(false);
        }

        digitalWrite(
            CFG::PCA9685_OE_PIN,
            CFG::PCA9685_OE_ACTIVE_HIGH ? HIGH : LOW
        );

        return;
    }


    // ENABLE PCA9685 OUTPUTS

    digitalWrite(
        CFG::PCA9685_OE_PIN,
        CFG::PCA9685_OE_ACTIVE_HIGH ? LOW : HIGH
    );


    // WINDOW SERVO - CHANNEL FROM MASTER CONFIG

    windowPosition = windowOpen
        ? CFG::WINDOW_OPEN_ANGLE
        : CFG::WINDOW_CLOSED_ANGLE;

    setServoPosition(
        CFG::WINDOW_SERVO_CHANNEL,
        windowPosition
    );


    // BLINDS SERVO - CHANNEL FROM MASTER CONFIG

    blindsPosition = blindsOpen
        ? CFG::BLINDS_OPEN_ANGLE
        : CFG::BLINDS_CLOSED_ANGLE;

    setServoPosition(
        CFG::BLIND_SERVO_CHANNEL,
        blindsPosition
    );


    // AUTOMATIC LIGHTING

    roomLightOn = simulatedPresence;

    // Blinds open = LED OFF

    if (CFG::BLINDS_OPEN_TURNS_STATUS_LED_OFF &&
        blindsOpen) {

        roomLightOn = false;
    }

    // LED also requires presence

    if (CFG::LED_REQUIRES_PRESENCE &&
        !simulatedPresence) {

        roomLightOn = false;
    }

    writeStatusLed(roomLightOn);
}


// ==========================================
// DISPLAY SYSTEM STATUS
// ==========================================

void displayStatus() {

    Serial.println("\n================================");
    Serial.print("DEVICE: ");
    Serial.println(MasterConfig::DEVICE_NAME);

    Serial.println("ROOM A STATUS");

    Serial.print("Window: ");
    Serial.println(windowOpen ? "OPEN" : "CLOSED");

    Serial.print("Window servo angle: ");
    Serial.println(windowPosition);

    Serial.print("Blinds: ");
    Serial.println(blindsOpen ? "OPEN" : "CLOSED");

    Serial.print("Blind servo angle: ");
    Serial.println(blindsPosition);

    Serial.print("Presence: ");
    Serial.println(
        simulatedPresence ? "DETECTED (SIMULATED)" : "NOT DETECTED"
    );

    Serial.print("Status LED: ");
    Serial.println(roomLightOn ? "ON" : "OFF");

    Serial.print("Local stop: ");
    Serial.println(
        emergencyStopActive ? "ACTIVE" : "INACTIVE"
    );

    Serial.print("PCA9685: ");
    Serial.println(
        pcaReady ? "CONNECTED" : "NOT DETECTED"
    );

    Serial.println(
        "LoRa pins configured; radio communication not implemented."
    );

    Serial.println("================================");
}


// ==========================================
// SETUP
// ==========================================

void setup() {

    Serial.begin(
        MasterConfig::Common::SERIAL_BAUD_RATE
    );

    delay(500);


    // BUTTON INPUTS

    if (MasterConfig::Common::BUTTONS_USE_INPUT_PULLUP) {

        pinMode(CFG::STOP_BUTTON_PIN, INPUT_PULLUP);
        pinMode(CFG::ACTION_BUTTON_PIN, INPUT_PULLUP);

    } else {

        pinMode(CFG::STOP_BUTTON_PIN, INPUT);
        pinMode(CFG::ACTION_BUTTON_PIN, INPUT);
    }


    // STATUS LED

    pinMode(CFG::STATUS_LED_PIN, OUTPUT);

    writeStatusLed(false);


    // PCA9685 OUTPUT ENABLE

    pinMode(CFG::PCA9685_OE_PIN, OUTPUT);

    digitalWrite(
        CFG::PCA9685_OE_PIN,
        CFG::PCA9685_OE_ACTIVE_HIGH ? HIGH : LOW
    );


    // I2C INITIALISATION

    Wire.begin(
        CFG::I2C_SDA_PIN,
        CFG::I2C_SCL_PIN
    );

    Wire.setClock(CFG::I2C_CLOCK_HZ);


    // STARTUP INFORMATION

    Serial.println("\n================================");
    Serial.println("ELEC520 ROOM AUTOMATION");
    Serial.print("Device: ");
    Serial.println(MasterConfig::DEVICE_NAME);

    Serial.print("Device ID: ");
    Serial.println(MasterConfig::DEVICE_ID);

    Serial.println("Configuration loaded from MasterConfig.h");
    Serial.println("================================");


    // PCA9685 INITIALISATION

    if (CFG::PCA9685_ENABLED) {

        pwm.begin();

        pwm.setPWMFreq(
            CFG::PCA9685_PWM_FREQUENCY_HZ
        );

        delay(10);

        Wire.beginTransmission(
            CFG::PCA9685_I2C_ADDRESS
        );

        pcaReady = (Wire.endTransmission() == 0);


        if (pcaReady) {

            Serial.println("PCA9685: Connected");


            // Initialise window servo

            setServoPosition(
                CFG::WINDOW_SERVO_CHANNEL,
                CFG::WINDOW_CLOSED_ANGLE
            );


            // Initialise blind servo

            setServoPosition(
                CFG::BLIND_SERVO_CHANNEL,
                CFG::BLINDS_CLOSED_ANGLE
            );


            // Enable PCA9685 outputs

            digitalWrite(
                CFG::PCA9685_OE_PIN,
                CFG::PCA9685_OE_ACTIVE_HIGH ? LOW : HIGH
            );

            Serial.println("Servo outputs enabled.");

        } else {

            Serial.println("ERROR: PCA9685 NOT DETECTED");

            Serial.println("Servo outputs remain disabled.");
        }
    }


    // INITIALISE STOP STATE

    emergencyStopActive =
        (digitalRead(CFG::STOP_BUTTON_PIN) == LOW);


    Serial.println("Room A initialisation complete.");

    Serial.println("Window servo: PCA9685 channel 0");

    Serial.println("Blind servo: PCA9685 channel 1");

    Serial.println("Manual stop: Enabled");

    Serial.println("Manual action: Enabled");

    Serial.println("Blinds-open LED-off function: Enabled");

    Serial.println("LoRa communication: Not yet implemented");

    Serial.println("Presence detection: Simulated");

    Serial.println("================================\n");
}


// ==========================================
// MAIN LOOP
// ==========================================

void loop() {

    // Check manual switches

    checkSwitches();


    // Run automation controller

    if (pcaReady) {

        zoneController();

    } else {

        roomLightOn = false;

        writeStatusLed(false);

        digitalWrite(
            CFG::PCA9685_OE_PIN,
            CFG::PCA9685_OE_ACTIVE_HIGH ? HIGH : LOW
        );
    }


    // Serial status update

    unsigned long currentTime = millis();

    if (currentTime - previousStatusPrint >=
        CFG::STATUS_PRINT_INTERVAL_MS) {

        previousStatusPrint = currentTime;

        displayStatus();
    }
}
