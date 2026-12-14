// Keep this bench sketch available for individual board and wiring checks. Bench margin note from dillen.
#include "arduino_secrets.h"


#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_PWMServoDriver.h>

// ==========================================
// ELEC520 - TEAM MEMBER 3
// ROOM AUTOMATION SYSTEM
// ESP32-S2 + PCA9685
// ==========================================

// -------- GPIO PIN ASSIGNMENTS --------

// Manual buttons
#define STOP_SWITCH       32
#define ACTION_SWITCH     33

// PCA9685 output enable
#define PCA_OE            16

// Status LED
#define STATUS_LED        13

// I2C pins
#define I2C_SDA           21
#define I2C_SCL           22

// -------- PCA9685 SETTINGS --------

Adafruit_PWMServoDriver pwm = Adafruit_PWMServoDriver(0x40);

#define WINDOW_CHANNEL    0
#define BLIND_CHANNEL     1

#define SERVO_MIN         102
#define SERVO_MAX         492

// -------- LORA PIN ASSIGNMENTS --------
// Reserved for LoRa integration

#define LORA_SCK          18
#define LORA_MISO         19
#define LORA_MOSI         23
#define LORA_NSS          27
#define LORA_RESET        25
#define LORA_DIO0         26

// -------- SIMULATED SENSOR VALUES --------

float temperature = 22.0;
float humidity = 50.0;

bool simulatedPresence = true;

// -------- ROOM SETTINGS --------

float targetTemperature = 22.0;
float highHumidityLimit = 70.0;

// -------- ACTUATOR STATES --------

bool windowOpen = false;
bool blindOpen = false;
bool roomLightOn = false;

int windowPosition = 0;
int blindPosition = 0;

// The single action button alternates
// between window and blind control.

bool nextActionIsWindow = true;

// -------- BUTTON DEBOUNCING --------

struct ButtonState {
  bool lastReading = HIGH;
  bool stableState = HIGH;
  unsigned long lastChange = 0;
};

ButtonState actionButton;

const unsigned long debounceTime = 50;

// -------- TIMING --------

unsigned long previousSensorRead = 0;
unsigned long previousPrint = 0;

const unsigned long sensorInterval = 2000;
const unsigned long printInterval = 2000;

// -------- SYSTEM STATE --------

bool emergencyStopActive = false;
bool pcaReady = false;

// ==========================================
// SERVO CONTROL FUNCTION
// ==========================================

void setServoPosition(uint8_t channel, int angle) {

  angle = constrain(angle, 0, 180);

  int pulse = map(angle, 0, 180, SERVO_MIN, SERVO_MAX);

  pwm.setPWM(channel, 0, pulse);
}

// ==========================================
// BUTTON FUNCTION
// ==========================================

bool buttonPressed(int pin, ButtonState &button) {

  bool reading = digitalRead(pin);

  if (reading != button.lastReading) {
    button.lastChange = millis();
    button.lastReading = reading;
  }

  if (millis() - button.lastChange > debounceTime) {

    if (reading != button.stableState) {

      button.stableState = reading;

      // INPUT_PULLUP: LOW means pressed
      if (button.stableState == LOW) {
        return true;
      }
    }
  }

  return false;
}

// ==========================================
// SIMULATED SENSOR READINGS
// ==========================================

void readSensors() {

  temperature += random(-5, 6) * 0.1;
  humidity += random(-10, 11) * 0.1;

  temperature = constrain(temperature, 15.0, 35.0);
  humidity = constrain(humidity, 30.0, 90.0);

  Serial.println("\n--- SENSOR READINGS ---");

  Serial.print("Temperature: ");
  Serial.print(temperature);
  Serial.println(" C");

  Serial.print("Humidity: ");
  Serial.print(humidity);
  Serial.println(" %");

  Serial.print("Presence: ");
  Serial.println(simulatedPresence ? "Detected" : "Not detected");
}

// ==========================================
// SWITCH INPUTS
// ==========================================

void checkSwitches() {

  // Emergency stop has priority.
  // INPUT_PULLUP: LOW = pressed.

  if (digitalRead(STOP_SWITCH) == LOW) {

    if (!emergencyStopActive) {
      Serial.println("WARNING: LOCAL STOP ACTIVATED");
    }

    emergencyStopActive = true;
    return;
  }

  emergencyStopActive = false;

  // Manual action button
  if (buttonPressed(ACTION_SWITCH, actionButton)) {

    if (nextActionIsWindow) {

      windowOpen = !windowOpen;

      Serial.println("Manual action: Window toggled");

    } else {

      blindOpen = !blindOpen;

      Serial.println("Manual action: Blind toggled");
    }

    // Alternate between window and blind
    nextActionIsWindow = !nextActionIsWindow;
  }
}

// ==========================================
// ZONE CONTROLLER
// ==========================================

void zoneController() {

  // Emergency stop
  if (emergencyStopActive) {

    roomLightOn = false;

    digitalWrite(STATUS_LED, LOW);

    // PCA9685 OE is active HIGH.
    // HIGH disables all servo outputs.
    digitalWrite(PCA_OE, HIGH);

    return;
  }

  // Enable PCA9685 outputs
  digitalWrite(PCA_OE, LOW);

  // Simulated automatic lighting
  roomLightOn = simulatedPresence;

  // Temperature and humidity monitoring
  if (temperature > targetTemperature + 1.0 ||
      humidity > highHumidityLimit) {

    Serial.println("Environmental warning detected");
  }

  // Window servo - PCA9685 channel 0
  windowPosition = windowOpen ? 90 : 0;

  setServoPosition(WINDOW_CHANNEL, windowPosition);

  // Blind servo - PCA9685 channel 1
  blindPosition = blindOpen ? 90 : 0;

  setServoPosition(BLIND_CHANNEL, blindPosition);

  // Status LED
  digitalWrite(STATUS_LED, HIGH);
}

// ==========================================
// DISPLAY SYSTEM STATUS
// ==========================================

void displayStatus() {

  Serial.println("\n===== ROOM AUTOMATION =====");

  Serial.print("Temperature: ");
  Serial.print(temperature);
  Serial.println(" C");

  Serial.print("Humidity: ");
  Serial.print(humidity);
  Serial.println(" %");

  Serial.print("Window: ");
  Serial.println(windowOpen ? "OPEN" : "CLOSED");

  Serial.print("Window servo: ");
  Serial.println(windowPosition);

  Serial.print("Blind: ");
  Serial.println(blindOpen ? "OPEN" : "CLOSED");

  Serial.print("Blind servo: ");
  Serial.println(blindPosition);

  Serial.print("Room light state: ");
  Serial.println(roomLightOn ? "ON" : "OFF");

  Serial.print("Emergency stop: ");
  Serial.println(emergencyStopActive ? "ACTIVE" : "INACTIVE");

  Serial.println("===========================");
}

// ==========================================
// SETUP
// ==========================================

void setup() {

  Serial.begin(115200);

  // Initialise button inputs
  // Buttons connect GPIO to GND when pressed

  pinMode(STOP_SWITCH, INPUT_PULLUP);
  pinMode(ACTION_SWITCH, INPUT_PULLUP);

  // Initialise status LED
  pinMode(STATUS_LED, OUTPUT);
  digitalWrite(STATUS_LED, LOW);

  // Initialise PCA9685 output enable
  // External 10k pull-up keeps outputs disabled
  // until the system is configured.

  pinMode(PCA_OE, OUTPUT);
  digitalWrite(PCA_OE, HIGH);

  // Initialise I2C
  Wire.begin(I2C_SDA, I2C_SCL);

  // Initialise PCA9685
  pwm.begin();
  pwm.setPWMFreq(50);

  delay(10);

  // Check that the PCA9685 responds
  Wire.beginTransmission(0x40);

  if (Wire.endTransmission() == 0) {

    pcaReady = true;

    Serial.println("PCA9685: Connected");

    // Initialise both servos
    setServoPosition(WINDOW_CHANNEL, 0);
    setServoPosition(BLIND_CHANNEL, 0);

    // Enable servo outputs
    digitalWrite(PCA_OE, LOW);

  } else {

    pcaReady = false;

    Serial.println("ERROR: PCA9685 NOT DETECTED");
    Serial.println("Servo outputs remain disabled.");
  }

  randomSeed(esp_random());

  Serial.println("\n============================");
  Serial.println("ELEC520 ROOM AUTOMATION");
  Serial.println("TEAM MEMBER 3");
  Serial.println("ESP32-S2 + PCA9685");
  Serial.println("============================");

  Serial.println("GPIO32: Emergency stop");
  Serial.println("GPIO33: Manual action");
  Serial.println("GPIO13: Status LED");

  if (pcaReady) {
    Serial.println("Window servo: Channel 0");
    Serial.println("Blind servo: Channel 1");
  }
}

// ==========================================
// MAIN LOOP
// ==========================================

void loop() {

  unsigned long currentTime = millis();

  // Check emergency stop first
  checkSwitches();

  // Run zone controller
  if (pcaReady) {
    zoneController();
  }

  // Update simulated sensors
  if (currentTime - previousSensorRead >= sensorInterval) {

    previousSensorRead = currentTime;

    readSensors();
  }

  // Print system status
  if (currentTime - previousPrint >= printInterval) {

    previousPrint = currentTime;

    displayStatus();
  }
}
