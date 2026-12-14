// Keep this bench sketch available for individual board and wiring checks. Bench margin note from Liam.
#include "arduino_secrets.h"


#include <Arduino.h>

// ==========================================
// ELEC520 - TEAM MEMBER 3
// ROOM AUTOMATION SYSTEM
// NodeMCU ESP32-S2
//
// SOFTWARE PLACEHOLDER TEST
// NO PHYSICAL SENSORS OR ACTUATORS
// ==========================================


// ==========================================
// SIMULATED SENSOR DATA
// ==========================================

// Placeholder temperature
float temperature = 22.0;

// Placeholder humidity
float humidity = 50.0;

// Simulated presence detection
bool simulatedPresence = true;


// ==========================================
// ROOM SETTINGS
// ==========================================

// Target temperature
float targetTemperature = 22.0;

// Maximum humidity limit
float highHumidityLimit = 70.0;


// ==========================================
// SIMULATED ACTUATORS
// ==========================================

// LED brightness (0-100%)
int ledBrightness = 50;

// Simulated servo positions (0-180 degrees)
int windowPosition = 0;
int blindPosition = 0;


// ==========================================
// AUTOMATION STATES
// ==========================================

bool windowOpen = false;
bool blindsClosed = false;
bool roomLightOn = false;


// ==========================================
// TIMING SETTINGS
// ==========================================

unsigned long previousSensorRead = 0;
unsigned long previousPrint = 0;
unsigned long previousPresenceChange = 0;

const unsigned long sensorInterval = 2000;
const unsigned long printInterval = 2000;
const unsigned long presenceInterval = 10000;


// ==========================================
// SIMULATED SENSOR FUNCTION
// ==========================================

void readSensors() {

  // Generate changing placeholder temperature
  temperature += random(-5, 6) * 0.1;

  // Generate changing placeholder humidity
  humidity += random(-10, 11) * 0.1;

  // Keep values within sensible limits
  temperature = constrain(temperature, 15.0, 35.0);
  humidity = constrain(humidity, 30.0, 90.0);

  Serial.println("\n--- SIMULATED SENSOR READINGS ---");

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
// SIMULATED PRESENCE FUNCTION
// ==========================================

void updatePresence(unsigned long currentTime) {

  // Change presence every 10 seconds
  if (currentTime - previousPresenceChange >= presenceInterval) {

    previousPresenceChange = currentTime;

    // Toggle simulated presence
    simulatedPresence = !simulatedPresence;

    Serial.println("\n--- SIMULATED PRESENCE CHANGE ---");

    if (simulatedPresence) {
      Serial.println("Person detected in room");
    }
    else {
      Serial.println("Room is empty");
    }
  }
}


// ==========================================
// ZONE CONTROLLER
// ==========================================

void zoneController() {

  // Temperature control with hysteresis
  if (temperature > targetTemperature + 1.0) {

    windowOpen = true;

  }

  else if (temperature < targetTemperature - 1.0) {

    windowOpen = false;

  }


  // Humidity control
  if (humidity > highHumidityLimit) {

    windowOpen = true;

  }


  // Simulated window servo
  if (windowOpen) {

    windowPosition = 90;

  }
  else {

    windowPosition = 0;

  }


  // Simulated room lighting
  if (simulatedPresence) {

    roomLightOn = true;
    ledBrightness = 75;

  }
  else {

    roomLightOn = false;
    ledBrightness = 0;

  }


  // Simulated blind control
  if (temperature > 25.0) {

    blindPosition = 90;
    blindsClosed = true;

  }
  else {

    blindPosition = 0;
    blindsClosed = false;

  }

}


// ==========================================
// DISPLAY SYSTEM STATUS
// ==========================================

void displayStatus() {

  Serial.println("\n========== ROOM AUTOMATION ==========");


  // Environmental readings
  Serial.println("\n--- ENVIRONMENT ---");

  Serial.print("Temperature: ");
  Serial.print(temperature);
  Serial.println(" C");

  Serial.print("Humidity: ");
  Serial.print(humidity);
  Serial.println(" %");


  // Presence
  Serial.println("\n--- PRESENCE ---");

  Serial.print("Room occupancy: ");

  Serial.println(simulatedPresence ? "OCCUPIED" : "EMPTY");


  // Window
  Serial.println("\n--- WINDOW CONTROL ---");

  Serial.print("Window: ");
  Serial.println(windowOpen ? "OPEN" : "CLOSED");

  Serial.print("Window servo position: ");
  Serial.print(windowPosition);
  Serial.println(" degrees");


  // Blinds
  Serial.println("\n--- BLIND CONTROL ---");

  Serial.print("Blinds: ");
  Serial.println(blindsClosed ? "CLOSED" : "OPEN");

  Serial.print("Blind servo position: ");
  Serial.print(blindPosition);
  Serial.println(" degrees");


  // Lighting
  Serial.println("\n--- LIGHTING ---");

  Serial.print("Room light: ");
  Serial.println(roomLightOn ? "ON" : "OFF");

  Serial.print("LED brightness: ");
  Serial.print(ledBrightness);
  Serial.println("%");


  Serial.println("\n=====================================");
}


// ==========================================
// SETUP
// ==========================================

void setup() {

  Serial.begin(115200);

  // Initialise random number generator
  randomSeed(analogRead(0));

  Serial.println("\n=====================================");
  Serial.println("ELEC520 ROOM AUTOMATION SYSTEM");
  Serial.println("TEAM MEMBER 3");
  Serial.println("NodeMCU ESP32-S2");
  Serial.println("SOFTWARE PLACEHOLDER TEST");
  Serial.println("NO PHYSICAL HARDWARE CONTROL");
  Serial.println("=====================================");

}


// ==========================================
// MAIN LOOP
// ==========================================

void loop() {

  unsigned long currentTime = millis();


  // Update simulated presence
  updatePresence(currentTime);


  // Update simulated sensor readings
  if (currentTime - previousSensorRead >= sensorInterval) {

    previousSensorRead = currentTime;

    readSensors();

  }


  // Run zone controller continuously
  zoneController();


  // Display system status
  if (currentTime - previousPrint >= printInterval) {

    previousPrint = currentTime;

    displayStatus();

  }

}

