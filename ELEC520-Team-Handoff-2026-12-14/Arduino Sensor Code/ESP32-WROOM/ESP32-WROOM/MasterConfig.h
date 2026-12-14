// Keep board settings and shared definitions close to their callers. Bench margin note from Jamie.
#pragma once

/*
  ELEC520 - MASTER ESP CONFIGURATION
  ==================================
  One shared header for all three controller boards:
    1. Environment A - Seeed Studio XIAO ESP32-C6
    2. Room A        - ESP32-WROOM-32 + PCA9685 #1 + Ra-02
    3. Room B        - ESP32-WROOM-32 + PCA9685 #2 + Ra-02

  HOW TO SELECT A BOARD:
    Put ONE of these lines before #include "MasterConfig.h" in the .ino:

      #define MASTER_CONFIG_PROFILE MASTER_PROFILE_ENVIRONMENT_A
      #define MASTER_CONFIG_PROFILE MASTER_PROFILE_ROOM_A
      #define MASTER_CONFIG_PROFILE MASTER_PROFILE_ROOM_B

    Then include:
      #include "MasterConfig.h"

  The complete settings for all boards are available under:
    MasterConfig::EnvironmentA::...
    MasterConfig::RoomA::...
    MasterConfig::RoomB::...

  The selected board's settings are also available through:
    MasterConfig::Active::...

  IMPORTANT:
    This is a compile-time configuration header, not a network server.
    Copy the same MasterConfig.h into each Arduino sketch folder. Each ESP
    is compiled and uploaded separately. Changing this file does not update
    already-programmed ESPs until their sketches are recompiled/uploaded.

  SOURCE / LIMITATIONS:
    - Environment A pin and sensor settings are from the supplied
      ESP32-C6_1.ino and README.
    - Room A and Room B pin assignments are from the two supplied wiring
      tables and the room automation code in the conversation.
    - LoRa radio frequency and modem settings were not supplied, so they
      are intentionally not invented here.
    - ESP-NOW is planned for Environment A but was disabled in the supplied
      test sketch. No peer MAC addresses or Wi-Fi channel were supplied.
    - Servo angles/pulse limits are the initial values in the room sketch;
      verify mechanical travel before attaching the linkages.
*/

// --------------------------------------------------------------------------
// PROFILE IDS
// --------------------------------------------------------------------------
#define MASTER_PROFILE_ENVIRONMENT_A  1
#define MASTER_PROFILE_ROOM_A         2
#define MASTER_PROFILE_ROOM_B         3

#ifndef MASTER_CONFIG_PROFILE
  // Default profile. Change this per board/sketch as described above.
  #define MASTER_CONFIG_PROFILE MASTER_PROFILE_ENVIRONMENT_A
#endif

#if (MASTER_CONFIG_PROFILE != MASTER_PROFILE_ENVIRONMENT_A) && \
    (MASTER_CONFIG_PROFILE != MASTER_PROFILE_ROOM_A) && \
    (MASTER_CONFIG_PROFILE != MASTER_PROFILE_ROOM_B)
  #error "Invalid MASTER_CONFIG_PROFILE. Select Environment A, Room A or Room B."
#endif

namespace MasterConfig {

  // ========================================================================
  // COMMON SETTINGS
  // ========================================================================
  namespace Common {
    constexpr unsigned int CONFIG_VERSION = 2;
    constexpr unsigned long SERIAL_BAUD_RATE = 115200;
    constexpr bool BUTTONS_USE_INPUT_PULLUP = true;
    constexpr bool BUTTON_ACTIVE_LOW = true;
    constexpr unsigned long BUTTON_DEBOUNCE_MS = 50;
  }

  // ========================================================================
  // ENVIRONMENT A - SEEED STUDIO XIAO ESP32-C6
  // ========================================================================
  namespace EnvironmentA {
    constexpr char DEVICE_NAME[] = "Environment A";
    constexpr char DEVICE_ID[] = "ENV_A";
    constexpr char MCU_NAME[] = "Seeed Studio XIAO ESP32-C6";

    // I2C bus - XIAO D4 / D5
    constexpr int I2C_SDA_PIN = 22;              // D4 / GPIO22
    constexpr int I2C_SCL_PIN = 23;              // D5 / GPIO23
    constexpr unsigned long I2C_CLOCK_HZ = 100000;

    // BMP280 environmental sensor
    constexpr unsigned char BMP280_I2C_ADDRESS = 0x76;
    constexpr unsigned long SENSOR_INTERVAL_MS = 2000;
    constexpr bool BMP280_ENABLED = true;
    constexpr bool BMP280_READ_TEMPERATURE = true;
    constexpr bool BMP280_READ_PRESSURE = true;
    constexpr bool BMP280_READ_HUMIDITY = false; // BMP280 has no humidity measurement

    // BMP280 sampling configuration from supplied C6 sketch
    constexpr int BMP280_MODE_NORMAL = 3;        // Adafruit MODE_NORMAL enum value (0b11)
    constexpr int BMP280_TEMP_SAMPLING_X2 = 2;   // Adafruit SAMPLING_X2 enum value
    constexpr int BMP280_PRESSURE_SAMPLING_X16 = 5; // Adafruit SAMPLING_X16 enum value
    constexpr int BMP280_FILTER_X16 = 4;         // Adafruit FILTER_X16 enum value
    constexpr int BMP280_STANDBY_MS_500 = 4;     // Adafruit STANDBY_MS_500 enum value

    // Capacitive soil moisture sensor - XIAO D0 / GPIO0 / ADC
    constexpr int SOIL_SENSOR_PIN = 0;
    constexpr bool SOIL_SENSOR_ENABLED = true;
    constexpr int ADC_RESOLUTION_BITS = 12;
    constexpr int ADC_MAX_READING = 4095;
    constexpr int ADC_ATTENUATION_DB = 11;       // ADC_11db in supplied sketch
    constexpr int SOIL_DRY_RAW = 3000;           // Temporary: calibrate with dry soil
    constexpr int SOIL_WET_RAW = 1500;           // Temporary: calibrate with wet soil
    constexpr int SOIL_PERCENT_DRY = 0;
    constexpr int SOIL_PERCENT_WET = 100;

    // Serial / diagnostics
    constexpr bool SERIAL_DIAGNOSTICS_ENABLED = true;
    constexpr bool I2C_SCAN_ENABLED_AT_STARTUP = true;
    constexpr unsigned long STARTUP_DELAY_MS = 1500;

    // Wireless communication - planned, not active in supplied sketch
    constexpr bool ESPNOW_ENABLED = false;
    constexpr bool ESPNOW_CONFIGURATION_COMPLETE = false;
    // Peer MAC address, Wi-Fi channel and message format are intentionally
    // undefined until provided and agreed by the project.
  }

  // ========================================================================
  // ROOM A - ESP32-WROOM-32 + PCA9685 #1 + RA-02
  // ========================================================================
  namespace RoomA {
    constexpr char DEVICE_NAME[] = "Room A";
    constexpr char DEVICE_ID[] = "ROOM_A";
    constexpr char MCU_NAME[] = "ESP32-WROOM-32";

    // I2C bus / PCA9685
    constexpr int I2C_SDA_PIN = 21;
    constexpr int I2C_SCL_PIN = 22;
    constexpr unsigned long I2C_CLOCK_HZ = 100000;
    constexpr unsigned char PCA9685_I2C_ADDRESS = 0x40;
    constexpr bool PCA9685_ENABLED = true;
    constexpr int PCA9685_OE_PIN = 16;
    constexpr bool PCA9685_OE_ACTIVE_HIGH = true; // HIGH disables PWM outputs
    constexpr bool PCA9685_OUTPUTS_DISABLED_AT_STARTUP = true;
    constexpr unsigned int PCA9685_PWM_FREQUENCY_HZ = 50;

    // PCA9685 servo outputs
    constexpr unsigned char WINDOW_SERVO_CHANNEL = 0; // Room A SG90 servo #1
    constexpr unsigned char BLIND_SERVO_CHANNEL = 1;  // Room A SG90 servo #2
    constexpr int SERVO_MIN_PULSE = 102;              // Initial sketch value
    constexpr int SERVO_MAX_PULSE = 492;              // Initial sketch value
    constexpr int WINDOW_CLOSED_ANGLE = 0;
    constexpr int WINDOW_OPEN_ANGLE = 90;
    constexpr int BLINDS_CLOSED_ANGLE = 0;
    constexpr int BLINDS_OPEN_ANGLE = 90;
    constexpr bool SERVO_ANGLES_REQUIRE_MECHANICAL_CALIBRATION = true;

    // Local digital inputs - buttons connect to GND when pressed
    constexpr int STOP_BUTTON_PIN = 32;
    constexpr int ACTION_BUTTON_PIN = 33;

    // Digital output - status LED through resistor, cathode to GND
    constexpr int STATUS_LED_PIN = 13;
    constexpr bool STATUS_LED_ACTIVE_HIGH = true;

    // Room control behaviour
    constexpr bool BLINDS_OPEN_TURNS_STATUS_LED_OFF = true;
    constexpr bool LED_REQUIRES_PRESENCE = true;
    constexpr bool SIMULATED_PRESENCE_DEFAULT = true; // Replace with actual presence input when provided
    constexpr bool MANUAL_ACTION_ALTERNATES_WINDOW_AND_BLINDS = true;
    constexpr bool STOP_TURNS_STATUS_LED_OFF = true;
    constexpr unsigned long STATUS_PRINT_INTERVAL_MS = 2000;

    // Ra-02 LoRa SPI pin map
    constexpr bool LORA_PIN_MAP_DEFINED = true;
    constexpr bool LORA_DRIVER_CODE_IMPLEMENTED = false; // Radio code not yet integrated
    constexpr int LORA_SCK_PIN = 18;
    constexpr int LORA_MISO_PIN = 19;
    constexpr int LORA_MOSI_PIN = 23;
    constexpr int LORA_NSS_PIN = 27;
    constexpr int LORA_RESET_PIN = 25;
    constexpr int LORA_DIO0_PIN = 26;
    // SPI bus frequency is to be selected when the LoRa driver is integrated.
    // LoRa RF frequency, spreading factor, bandwidth, coding rate, sync word,
    // transmit power and packet format are not specified by the wiring table.
    // Set these only after confirming the regional module and network plan.

    // External power notes (documentation constants, not GPIO pins)
    constexpr float SERVO_SUPPLY_NOMINAL_VOLTS = 5.0f;
    constexpr bool SERVO_SUPPLY_MUST_BE_EXTERNAL = true;
    constexpr bool SERVO_SUPPLY_AND_ESP32_GROUNDS_MUST_BE_COMMON = true;
    constexpr float PCA9685_LOGIC_VCC_VOLTS = 3.3f;
    constexpr float LORA_SUPPLY_NOMINAL_VOLTS = 3.3f; // As specified by wiring table
  }

  // ========================================================================
  // ROOM B - ESP32-WROOM-32 + PCA9685 #2 + RA-02
  // Same GPIO map as Room A, but independent settings and identity.
  // ========================================================================
  namespace RoomB {
    constexpr char DEVICE_NAME[] = "Room B";
    constexpr char DEVICE_ID[] = "ROOM_B";
    constexpr char MCU_NAME[] = "ESP32-WROOM-32";

    // I2C bus / PCA9685 #2
    constexpr int I2C_SDA_PIN = 21;
    constexpr int I2C_SCL_PIN = 22;
    constexpr unsigned long I2C_CLOCK_HZ = 100000;
    constexpr unsigned char PCA9685_I2C_ADDRESS = 0x40;
    constexpr bool PCA9685_ENABLED = true;
    constexpr int PCA9685_OE_PIN = 16;
    constexpr bool PCA9685_OE_ACTIVE_HIGH = true;
    constexpr bool PCA9685_OUTPUTS_DISABLED_AT_STARTUP = true;
    constexpr unsigned int PCA9685_PWM_FREQUENCY_HZ = 50;

    // PCA9685 servo outputs
    constexpr unsigned char WINDOW_SERVO_CHANNEL = 0; // Room B SG90 servo #3
    constexpr unsigned char BLIND_SERVO_CHANNEL = 1;  // Room B SG90 servo #4
    constexpr int SERVO_MIN_PULSE = 102;
    constexpr int SERVO_MAX_PULSE = 492;
    constexpr int WINDOW_CLOSED_ANGLE = 0;
    constexpr int WINDOW_OPEN_ANGLE = 90;
    constexpr int BLINDS_CLOSED_ANGLE = 0;
    constexpr int BLINDS_OPEN_ANGLE = 90;
    constexpr bool SERVO_ANGLES_REQUIRE_MECHANICAL_CALIBRATION = true;

    // Local digital inputs
    constexpr int STOP_BUTTON_PIN = 32;
    constexpr int ACTION_BUTTON_PIN = 33;

    // Digital output
    constexpr int STATUS_LED_PIN = 13;
    constexpr bool STATUS_LED_ACTIVE_HIGH = true;

    // Room control behaviour
    constexpr bool BLINDS_OPEN_TURNS_STATUS_LED_OFF = true;
    constexpr bool LED_REQUIRES_PRESENCE = true;
    constexpr bool SIMULATED_PRESENCE_DEFAULT = true; // Replace with actual presence input when provided
    constexpr bool MANUAL_ACTION_ALTERNATES_WINDOW_AND_BLINDS = true;
    constexpr bool STOP_TURNS_STATUS_LED_OFF = true;
    constexpr unsigned long STATUS_PRINT_INTERVAL_MS = 2000;

    // Ra-02 LoRa SPI pin map
    constexpr bool LORA_PIN_MAP_DEFINED = true;
    constexpr bool LORA_DRIVER_CODE_IMPLEMENTED = false; // Radio code not yet integrated
    constexpr int LORA_SCK_PIN = 18;
    constexpr int LORA_MISO_PIN = 19;
    constexpr int LORA_MOSI_PIN = 23;
    constexpr int LORA_NSS_PIN = 27;
    constexpr int LORA_RESET_PIN = 25;
    constexpr int LORA_DIO0_PIN = 26;
    // SPI bus frequency and RF/modem settings are intentionally unset until the system plan is known.

    // External power notes
    constexpr float SERVO_SUPPLY_NOMINAL_VOLTS = 5.0f;
    constexpr bool SERVO_SUPPLY_MUST_BE_EXTERNAL = true;
    constexpr bool SERVO_SUPPLY_AND_ESP32_GROUNDS_MUST_BE_COMMON = true;
    constexpr float PCA9685_LOGIC_VCC_VOLTS = 3.3f;
    constexpr float LORA_SUPPLY_NOMINAL_VOLTS = 3.3f;
  }

  // ========================================================================
  // ACTIVE PROFILE ALIAS
  // Use MasterConfig::Active::SETTING in sketches.
  // ========================================================================
  #if MASTER_CONFIG_PROFILE == MASTER_PROFILE_ENVIRONMENT_A
    namespace Active = EnvironmentA;
    constexpr char DEVICE_NAME[] = "Environment A";
    constexpr char DEVICE_ID[] = "ENV_A";
    constexpr bool IS_ENVIRONMENT_NODE = true;
    constexpr bool IS_ROOM_NODE = false;
  #elif MASTER_CONFIG_PROFILE == MASTER_PROFILE_ROOM_A
    namespace Active = RoomA;
    constexpr char DEVICE_NAME[] = "Room A";
    constexpr char DEVICE_ID[] = "ROOM_A";
    constexpr bool IS_ENVIRONMENT_NODE = false;
    constexpr bool IS_ROOM_NODE = true;
  #elif MASTER_CONFIG_PROFILE == MASTER_PROFILE_ROOM_B
    namespace Active = RoomB;
    constexpr char DEVICE_NAME[] = "Room B";
    constexpr char DEVICE_ID[] = "ROOM_B";
    constexpr bool IS_ENVIRONMENT_NODE = false;
    constexpr bool IS_ROOM_NODE = true;
  #endif

} // namespace MasterConfig
