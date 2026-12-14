// Keep this bench sketch available for individual board and wiring checks. Bench margin note from Hayden.
#include "arduino_secrets.h"


#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_BMP280.h>

// ==========================================
// ELEC520 - ENVIRONMENT A
// SEEED STUDIO XIAO ESP32-C6
// BMP280 + CAPACITIVE SOIL SENSOR
// ==========================================


// ==========================================
// PIN CONFIGURATION
// ==========================================

#define SDA_PIN 22          // D4 - SDA
#define SCL_PIN 23          // D5 - SCL

#define SOIL_PIN 0          // D0 - GPIO0 / ADC


// ==========================================
// SENSOR CONFIGURATION
// ==========================================

#define BMP280_ADDRESS 0x76
#define SENSOR_INTERVAL 2000

Adafruit_BMP280 bmp;

bool bmpAvailable = false;

unsigned long previousMillis = 0;


// ==========================================
// SOIL SENSOR CALIBRATION
// ==========================================

// Temporary calibration values.
// Replace after measuring dry and wet soil.

#define SOIL_DRY 3000
#define SOIL_WET 1500


// ==========================================
// INITIALISE BMP280
// ==========================================

void initialiseBMP280() {

  Serial.println();
  Serial.println("Initialising BMP280...");

  // Use default Wire interface.
  // I2C address is 0x76.

  if (bmp.begin(BMP280_ADDRESS)) {

    bmpAvailable = true;

    Serial.println("BMP280 successfully detected!");

    // Configure sensor sampling

    bmp.setSampling(
      Adafruit_BMP280::MODE_NORMAL,
      Adafruit_BMP280::SAMPLING_X2,
      Adafruit_BMP280::SAMPLING_X16,
      Adafruit_BMP280::FILTER_X16,
      Adafruit_BMP280::STANDBY_MS_500
    );

  }

  else {

    bmpAvailable = false;

    Serial.println("ERROR: BMP280 not detected!");

    Serial.println("Check I2C connections.");

  }

}


// ==========================================
// READ BMP280
// ==========================================

void readBMP280() {

  Serial.println();
  Serial.println("----- BMP280 READINGS -----");

  if (!bmpAvailable) {

    Serial.println("BMP280 unavailable.");

    return;

  }

  float temperature = bmp.readTemperature();

  float pressure = bmp.readPressure() / 100.0F;

  Serial.print("Temperature: ");

  Serial.print(temperature, 2);

  Serial.println(" C");


  Serial.print("Atmospheric Pressure: ");

  Serial.print(pressure, 2);

  Serial.println(" hPa");

}


// ==========================================
// READ SOIL MOISTURE SENSOR
// ==========================================

void readSoilSensor() {

  Serial.println();

  Serial.println("----- SOIL SENSOR READINGS -----");

  int soilRaw = analogRead(SOIL_PIN);

  // Convert raw reading into estimated percentage

  int soilPercentage = map(
    soilRaw,
    SOIL_DRY,
    SOIL_WET,
    0,
    100
  );

  soilPercentage = constrain(soilPercentage, 0, 100);

  Serial.print("Raw ADC Reading: ");

  Serial.print(soilRaw);

  Serial.println(" / 4095");


  Serial.print("Estimated Soil Moisture: ");

  Serial.print(soilPercentage);

  Serial.println(" %");

}


// ==========================================
// I2C DEVICE SCANNER
// ==========================================

void scanI2C() {

  Serial.println();

  Serial.println("----- I2C SCAN -----");

  int devicesFound = 0;

  for (int address = 1; address < 127; address++) {

    Wire.beginTransmission(address);

    if (Wire.endTransmission() == 0) {

      Serial.print("I2C device found at 0x");

      Serial.println(address, HEX);

      devicesFound++;

    }

  }

  Serial.print("Total I2C devices: ");

  Serial.println(devicesFound);

}


// ==========================================
// SETUP
// ==========================================

void setup() {

  Serial.begin(115200);

  delay(1500);

  Serial.println();

  Serial.println("====================================");

  Serial.println("       ESP32-C6 ENVIRONMENT A");

  Serial.println("====================================");


  // Initialise I2C

  Wire.begin(SDA_PIN, SCL_PIN);

  Wire.setClock(100000);

  Serial.println("I2C initialised.");

  Serial.println("SDA: D4 / GPIO22");

  Serial.println("SCL: D5 / GPIO23");


  // Initialise soil sensor ADC

  analogReadResolution(12);

  analogSetPinAttenuation(SOIL_PIN, ADC_11db);

  pinMode(SOIL_PIN, INPUT);

  Serial.println("Soil sensor ADC initialised.");


  // Scan I2C devices

  scanI2C();


  // Initialise BMP280

  initialiseBMP280();


  Serial.println();

  Serial.println("====================================");

  Serial.println("       INITIALISATION COMPLETE");

  Serial.println("====================================");

  Serial.println("ESP-NOW disabled (testing mode).");

}


// ==========================================
// MAIN LOOP
// ==========================================

void loop() {

  unsigned long currentMillis = millis();

  if (currentMillis - previousMillis >= SENSOR_INTERVAL) {

    previousMillis = currentMillis;

    Serial.println();

    Serial.println("====================================");


    // Read environmental sensor

    readBMP280();


    // Read soil moisture sensor

    readSoilSensor();


    Serial.println("====================================");

  }

}
