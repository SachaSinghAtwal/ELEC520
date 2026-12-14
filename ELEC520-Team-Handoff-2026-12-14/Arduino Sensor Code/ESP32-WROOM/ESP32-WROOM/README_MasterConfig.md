# ELEC520 -- Master ESP Configuration (`MasterConfig.h`)

## 1. Purpose

`MasterConfig.h` is the shared compile-time configuration header for the
three ESP32 controllers used in the ELEC520 room and environment
automation system.

It centralises device identities, GPIO assignments, I²C settings, sensor
settings, servo settings, button behaviour, status LED behaviour, and
planned wireless pin assignments. Each controller sketch selects its own
profile and reads the corresponding settings from this header.

The three supported controllers are:

  -----------------------------------------------------------------------
  Controller              Board                   Main role
  ----------------------- ----------------------- -----------------------
  Environment A           Seeed Studio XIAO       Environmental and
                          ESP32-C6                soil-moisture
                                                  monitoring

  Room A                  ESP32-WROOM-32          Window, blinds and room
                                                  status control

  Room B                  ESP32-WROOM-32          Window, blinds and room
                                                  status control
  -----------------------------------------------------------------------

**This header is not a network server and does not make the ESP boards
share settings at runtime.** It is included and compiled separately into
each Arduino sketch.

## 2. How the configuration system works

The header contains three independent configuration namespaces:

``` cpp
MasterConfig::EnvironmentA::
MasterConfig::RoomA::
MasterConfig::RoomB::
```

A sketch chooses one profile before including the header. The selected
profile is then exposed through:

``` cpp
MasterConfig::Active::
```

This means the controller code can use the same configuration access
pattern for different boards, while each board receives its own settings
at compile time.

For example, a Room A sketch can use:

``` cpp
#define MASTER_CONFIG_PROFILE MASTER_PROFILE_ROOM_A
#include "MasterConfig.h"

namespace CFG = MasterConfig::Active;
```

It can then access settings as:

``` cpp
CFG::I2C_SDA_PIN
CFG::PCA9685_I2C_ADDRESS
CFG::WINDOW_SERVO_CHANNEL
```

The selected profile is fixed when the sketch is compiled.

## 3. Selecting a profile

Add exactly one profile definition before the
`#include "MasterConfig.h"` line in each `.ino` file.

### Environment A -- XIAO ESP32-C6

``` cpp
#define MASTER_CONFIG_PROFILE MASTER_PROFILE_ENVIRONMENT_A
#include "MasterConfig.h"
```

### Room A -- ESP32-WROOM-32

``` cpp
#define MASTER_CONFIG_PROFILE MASTER_PROFILE_ROOM_A
#include "MasterConfig.h"
```

### Room B -- ESP32-WROOM-32

``` cpp
#define MASTER_CONFIG_PROFILE MASTER_PROFILE_ROOM_B
#include "MasterConfig.h"
```

If no profile is defined, the header defaults to **Environment A**:

``` cpp
#define MASTER_CONFIG_PROFILE MASTER_PROFILE_ENVIRONMENT_A
```

The header also checks the selected profile. If an unsupported profile
value is used, compilation stops with an error.

**Important:** Do not define more than one profile for a sketch. Select
the profile that matches the physical controller being programmed.

## 4. Common settings

The `MasterConfig::Common` namespace contains settings shared by the
controller boards.

  -------------------------------------------------------------------------------
  Setting                                     Current value Purpose
  ---------------------------- ---------------------------- ---------------------
  `CONFIG_VERSION`                                      `2` Configuration
                                                            revision identifier

  `SERIAL_BAUD_RATE`                               `115200` Serial Monitor
                                                            communication speed

  `BUTTONS_USE_INPUT_PULLUP`                         `true` Enables internal
                                                            pull-up resistors for
                                                            button inputs

  `BUTTON_ACTIVE_LOW`                                `true` A pressed button is
                                                            read as LOW

  `BUTTON_DEBOUNCE_MS`                              `50` ms Debounce interval for
                                                            button handling
  -------------------------------------------------------------------------------

The common namespace is accessed directly, for example:

``` cpp
MasterConfig::Common::SERIAL_BAUD_RATE
MasterConfig::Common::BUTTON_DEBOUNCE_MS
```

These settings are separate from the selected profile alias, so sketches
should use `MasterConfig::Common` when accessing them.

## 5. Environment A configuration

**Board:** Seeed Studio XIAO ESP32-C6\
**Device name:** `Environment A`\
**Device ID:** `ENV_A`

Environment A is configured for environmental measurements and
soil-moisture monitoring.

### I²C bus

  Setting                  Value Purpose
  ---------------- ------------- ---------------
  `I2C_SDA_PIN`      GPIO22 (D4) I²C data
  `I2C_SCL_PIN`      GPIO23 (D5) I²C clock
  `I2C_CLOCK_HZ`       100000 Hz I²C bus speed

### BMP280 environmental sensor

  ------------------------------------------------------------------------------
  Setting                                            Value Purpose
  --------------------------- ---------------------------- ---------------------
  `BMP280_I2C_ADDRESS`                              `0x76` Sensor I²C address

  `BMP280_ENABLED`                                  `true` Enables sensor use

  `SENSOR_INTERVAL_MS`                             2000 ms Intended sensor
                                                           reading interval

  `BMP280_READ_TEMPERATURE`                         `true` Enables temperature
                                                           measurement

  `BMP280_READ_PRESSURE`                            `true` Enables pressure
                                                           measurement

  `BMP280_READ_HUMIDITY`                           `false` Disabled because
                                                           BMP280 does not
                                                           measure humidity
  ------------------------------------------------------------------------------

The BMP280 sampling options are also centralised:

  Setting                            Value Meaning
  -------------------------------- ------- -----------------------------
  `BMP280_MODE_NORMAL`                 `3` Normal operating mode
  `BMP280_TEMP_SAMPLING_X2`            `2` Temperature oversampling ×2
  `BMP280_PRESSURE_SAMPLING_X16`       `5` Pressure oversampling ×16
  `BMP280_FILTER_X16`                  `4` IIR filter ×16
  `BMP280_STANDBY_MS_500`              `4` 500 ms standby setting

These numeric values correspond to the Adafruit library enum values used
by the supplied C6 sketch. If the library or sensor setup code changes,
check that the values still map to the intended options.

### Soil-moisture sensor

The capacitive soil-moisture sensor is configured on XIAO D0 / GPIO0.

  Setting                    Value Purpose
  ----------------------- -------- ----------------------------------------
  `SOIL_SENSOR_PIN`          GPIO0 Analogue sensor input
  `SOIL_SENSOR_ENABLED`     `true` Enables soil sensor use
  `ADC_RESOLUTION_BITS`         12 ADC resolution
  `ADC_MAX_READING`           4095 Maximum 12-bit reading
  `ADC_ATTENUATION_DB`          11 ADC attenuation setting
  `SOIL_DRY_RAW`              3000 Temporary dry calibration reading
  `SOIL_WET_RAW`              1500 Temporary wet calibration reading
  `SOIL_PERCENT_DRY`             0 Percentage assigned to dry calibration
  `SOIL_PERCENT_WET`           100 Percentage assigned to wet calibration

**Calibration required:** `SOIL_DRY_RAW` and `SOIL_WET_RAW` are
temporary starting values. Measure the actual sensor output in the
intended dry and wet soil conditions and update these values. The
percentage mapping assumes the sensor reading moves from the configured
dry value towards the configured wet value; verify the direction and
calculation in the Environment A sketch.

### Diagnostics and startup

  ----------------------------------------------------------------------------------
  Setting                                                Value Purpose
  ------------------------------- ---------------------------- ---------------------
  `SERIAL_DIAGNOSTICS_ENABLED`                          `true` Enables diagnostic
                                                               output where
                                                               implemented

  `I2C_SCAN_ENABLED_AT_STARTUP`                         `true` Requests an I²C scan
                                                               at startup where
                                                               implemented

  `STARTUP_DELAY_MS`                                   1500 ms Startup delay value
                                                               for the sketch
  ----------------------------------------------------------------------------------

These are configuration values. The Environment A firmware must
explicitly use each option for it to affect operation.

### Planned ESP-NOW communication

  ------------------------------------------------------------------------------------
  Setting                                                  Value Purpose
  --------------------------------- ---------------------------- ---------------------
  `ESPNOW_ENABLED`                                       `false` ESP-NOW is currently
                                                                 disabled

  `ESPNOW_CONFIGURATION_COMPLETE`                        `false` Peer/network details
                                                                 are not yet
                                                                 configured
  ------------------------------------------------------------------------------------

ESP-NOW is planned, but it was disabled in the supplied test sketch.
Peer MAC addresses, Wi-Fi channel and message format have not been
supplied, so they are not defined in this header.

## 6. Room A configuration

**Board:** ESP32-WROOM-32\
**Device name:** `Room A`\
**Device ID:** `ROOM_A`\
**Hardware:** PCA9685 #1 and Ra-02 LoRa module

Room A controls a window servo, a blinds servo, a status LED and two
local switches.

### I²C and PCA9685

  ------------------------------------------------------------------------------------------
  Setting                                                        Value Purpose
  --------------------------------------- ---------------------------- ---------------------
  `I2C_SDA_PIN`                                                 GPIO21 I²C data

  `I2C_SCL_PIN`                                                 GPIO22 I²C clock

  `I2C_CLOCK_HZ`                                             100000 Hz I²C bus speed

  `PCA9685_I2C_ADDRESS`                                         `0x40` PWM driver I²C
                                                                       address

  `PCA9685_ENABLED`                                             `true` Enables PCA9685
                                                                       initialisation

  `PCA9685_OE_PIN`                                              GPIO16 PWM output-enable
                                                                       control

  `PCA9685_OE_ACTIVE_HIGH`                                      `true` HIGH disables outputs

  `PCA9685_OUTPUTS_DISABLED_AT_STARTUP`                         `true` Documents intended
                                                                       startup state

  `PCA9685_PWM_FREQUENCY_HZ`                                     50 Hz Servo PWM frequency
  ------------------------------------------------------------------------------------------

The sketch should configure the output-enable pin so that the PCA9685
outputs remain disabled during startup and are enabled only after
successful initialisation.

`PCA9685_OUTPUTS_DISABLED_AT_STARTUP` is a descriptive configuration
flag; the sketch must explicitly use it if it is intended to control
startup behaviour.

### Servo channels and positions

  --------------------------------------------------------------------------------------------------
  Setting                                                                Value Purpose
  ----------------------------------------------- ---------------------------- ---------------------
  `WINDOW_SERVO_CHANNEL`                                                     0 Window servo output

  `BLIND_SERVO_CHANNEL`                                                      1 Blinds servo output

  `SERVO_MIN_PULSE`                                                        102 Lower PWM mapping
                                                                               limit

  `SERVO_MAX_PULSE`                                                        492 Upper PWM mapping
                                                                               limit

  `WINDOW_CLOSED_ANGLE`                                                     0° Window closed
                                                                               position

  `WINDOW_OPEN_ANGLE`                                                      90° Window open position

  `BLINDS_CLOSED_ANGLE`                                                     0° Blinds closed
                                                                               position

  `BLINDS_OPEN_ANGLE`                                                      90° Blinds open position

  `SERVO_ANGLES_REQUIRE_MECHANICAL_CALIBRATION`                         `true` Indicates that angles
                                                                               must be checked on
                                                                               the physical
                                                                               mechanism
  --------------------------------------------------------------------------------------------------

The angles and pulse limits are initial values. Calibrate them with the
actual servos and mechanical linkages. Check for binding, over-travel
and obstruction before running the mechanism continuously.

### Local inputs and status LED

  Setting                       Value Purpose
  -------------------------- -------- ----------------------------
  `STOP_BUTTON_PIN`            GPIO32 Local emergency-stop input
  `ACTION_BUTTON_PIN`          GPIO33 Manual action input
  `STATUS_LED_PIN`             GPIO13 Room status LED
  `STATUS_LED_ACTIVE_HIGH`     `true` HIGH turns the LED on

The button wiring is intended to connect the input to GND when pressed,
using the common internal pull-up configuration. The status LED is
intended to be connected through a suitable current-limiting resistor,
with its cathode connected to GND.

### Room control behaviour

  -------------------------------------------------------------------------------------------------
  Setting                                                               Value Purpose
  ---------------------------------------------- ---------------------------- ---------------------
  `BLINDS_OPEN_TURNS_STATUS_LED_OFF`                                   `true` Turns the status LED
                                                                              off when blinds are
                                                                              open

  `LED_REQUIRES_PRESENCE`                                              `true` Requires presence for
                                                                              LED activation

  `SIMULATED_PRESENCE_DEFAULT`                                         `true` Initial simulated
                                                                              presence state

  `MANUAL_ACTION_ALTERNATES_WINDOW_AND_BLINDS`                         `true` Alternates button
                                                                              actions between
                                                                              window and blinds

  `STOP_TURNS_STATUS_LED_OFF`                                          `true` Turns LED off during
                                                                              local stop

  `STATUS_PRINT_INTERVAL_MS`                                          2000 ms Periodic serial
                                                                              status interval
  -------------------------------------------------------------------------------------------------

Presence is currently simulated. This setting does not read a physical
presence sensor. The room firmware must be updated when a real sensor is
selected and wired.

### Ra-02 LoRa pin assignments

  -----------------------------------------------------------------------------------
  Setting                                                 Value Ra-02 signal
  -------------------------------- ---------------------------- ---------------------
  `LORA_PIN_MAP_DEFINED`                                 `true` Indicates that pin
                                                                assignments are
                                                                listed

  `LORA_DRIVER_CODE_IMPLEMENTED`                        `false` Radio driver is not
                                                                integrated

  `LORA_SCK_PIN`                                         GPIO18 SPI clock

  `LORA_MISO_PIN`                                        GPIO19 SPI controller input

  `LORA_MOSI_PIN`                                        GPIO23 SPI controller output

  `LORA_NSS_PIN`                                         GPIO27 SPI chip select

  `LORA_RESET_PIN`                                       GPIO25 Radio reset

  `LORA_DIO0_PIN`                                        GPIO26 Radio
                                                                interrupt/status
  -----------------------------------------------------------------------------------

The pin map is defined, but the firmware does not currently initialise
or communicate with the Ra-02 radio.

The following radio/network parameters have deliberately not been
assigned:

-   SPI bus frequency.
-   LoRa RF frequency.
-   Spreading factor.
-   Bandwidth.
-   Coding rate.
-   Sync word.
-   Transmit power.
-   Packet format and addressing.

These must be agreed and verified against the radio hardware and
applicable regional requirements before LoRa communication is
implemented.

### Power documentation values

  ----------------------------------------------------------------------------------------------------
  Setting                                                                  Value Purpose
  ------------------------------------------------- ---------------------------- ---------------------
  `SERVO_SUPPLY_NOMINAL_VOLTS`                                             5.0 V Nominal external
                                                                                 servo supply

  `SERVO_SUPPLY_MUST_BE_EXTERNAL`                                         `true` Documents separate
                                                                                 servo power
                                                                                 requirement

  `SERVO_SUPPLY_AND_ESP32_GROUNDS_MUST_BE_COMMON`                         `true` Requires a shared
                                                                                 ground reference

  `PCA9685_LOGIC_VCC_VOLTS`                                                3.3 V Intended logic supply

  `LORA_SUPPLY_NOMINAL_VOLTS`                                              3.3 V Ra-02 supply value
                                                                                 from the wiring plan
  ----------------------------------------------------------------------------------------------------

These voltage constants are documentation/configuration values; they do
not regulate or monitor the physical supply rails. Confirm the exact
module requirements and power arrangement before connecting hardware. Do
not power servos from an ESP32 GPIO or assume the ESP32 board can supply
the servo current.

## 7. Room B configuration

**Board:** ESP32-WROOM-32\
**Device name:** `Room B`\
**Device ID:** `ROOM_B`\
**Hardware:** PCA9685 #2 and Ra-02 LoRa module

Room B has its own namespace and device identity. Its current GPIO
assignments and initial control settings mirror Room A, but the settings
are separate so that Room B can be changed independently later.

Room B currently uses:

-   I²C SDA GPIO21 and SCL GPIO22.
-   PCA9685 address `0x40`.
-   PCA9685 output-enable GPIO16.
-   Window servo on channel 0.
-   Blinds servo on channel 1.
-   Stop switch on GPIO32.
-   Action button on GPIO33.
-   Status LED on GPIO13.
-   Ra-02 SPI pins: SCK GPIO18, MISO GPIO19, MOSI GPIO23, NSS GPIO27,
    RESET GPIO25 and DIO0 GPIO26.
-   50 Hz servo PWM.
-   Initial servo positions of 0° closed and 90° open.
-   Simulated presence enabled by default.
-   Status reporting every 2000 ms.

The Room B values are configured independently under
`MasterConfig::RoomB`. Changing a Room A value does not automatically
change the corresponding Room B value.

**Hardware check:** Room A and Room B both currently specify PCA9685
address `0x40`. This is acceptable if the boards are on separate I²C
buses, as they are on separate ESP32 controllers. If both PCA9685 boards
are connected to the same I²C bus, their addresses must be configured to
avoid a conflict.

## 8. Active profile alias and device identity

At the end of the header, preprocessor selection maps the chosen profile
to the `Active` namespace.

For example, when Room A is selected:

``` cpp
namespace Active = RoomA;
```

The header also defines top-level device identity values:

``` cpp
MasterConfig::DEVICE_NAME
MasterConfig::DEVICE_ID
```

And board-type flags:

``` cpp
MasterConfig::IS_ENVIRONMENT_NODE
MasterConfig::IS_ROOM_NODE
```

These allow common code to identify the selected controller without
repeatedly checking the profile macro.

Example:

``` cpp
Serial.println(MasterConfig::DEVICE_NAME);
Serial.println(MasterConfig::DEVICE_ID);

if (MasterConfig::IS_ROOM_NODE) {
    // Room controller-specific code
}
```

## 9. How to use the header in each Arduino project

Each ESP controller is compiled and uploaded separately.

Recommended sketch folder structure:

``` text
EnvironmentA/
    EnvironmentA.ino
    MasterConfig.h

RoomA/
    RoomA.ino
    MasterConfig.h

RoomB/
    RoomB.ino
    MasterConfig.h
```

Keep the same master header in each folder so that all controllers use
the agreed configuration version. If the header is updated, copy the
updated version into all three sketch folders before compiling.

### Upload procedure

1.  Open the sketch for the board being programmed.
2.  Check that the correct `MASTER_CONFIG_PROFILE` line appears before
    the include.
3.  Confirm that the correct board is selected in Arduino IDE.
4.  Confirm the correct COM/serial port.
5.  Compile the sketch.
6.  Upload it to the relevant ESP32.
7.  Open Serial Monitor at 115200 baud, unless the common baud setting
    has been changed.
8.  Check the startup identity and hardware initialisation messages.
9.  Test the relevant inputs and outputs.

**Changing `MasterConfig.h` does not update an ESP that has already been
programmed.** Recompile and upload the relevant sketch to apply the
changes.

## 10. Important distinction: configuration versus implementation

A setting being present in `MasterConfig.h` does not guarantee that a
feature is active. The sketch must read and use the setting.

Current implementation status:

  -----------------------------------------------------------------------
  Feature                 Configuration status    Implementation status
                                                  described by this
                                                  header
  ----------------------- ----------------------- -----------------------
  Environment A BMP280    Enabled                 Intended for use by
                                                  Environment A firmware

  Environment A soil      Enabled                 Intended for use by
  sensor                                          Environment A firmware

  Environment A ESP-NOW   Disabled                Not active

  Room A PCA9685          Enabled                 Used by Room A servo
                                                  firmware

  Room B PCA9685          Enabled                 Intended for Room B
                                                  servo firmware

  Room A / Room B servos  Configured              Initial angles and
                                                  pulse limits require
                                                  calibration

  Room A / Room B local   Configured              Used by room firmware
  switches                                        

  Room A / Room B status  Configured              Used by room firmware
  LED                                             

  Room A / Room B         Enabled by default      Not a physical sensor
  simulated presence                              

  Room A / Room B LoRa    Defined                 Radio driver not
  pin map                                         implemented

  Room A / Room B LoRa    Incomplete              RF and modem parameters
  settings                                        not supplied
  -----------------------------------------------------------------------

This distinction is important when testing and documenting the project.
Avoid describing planned or configured communication as fully
operational until the corresponding driver and message-handling code
have been integrated and tested.

## 11. Troubleshooting

  -----------------------------------------------------------------------
  Problem                             Checks
  ----------------------------------- -----------------------------------
  `MasterConfig.h` cannot be found    Put the header in the sketch folder
                                      and check the
                                      spelling/capitalisation of the
                                      include.

  Invalid profile compilation error   Check that the profile macro is one
                                      of the three supported profile IDs.

  Wrong device name or ID             Check the `MASTER_CONFIG_PROFILE`
                                      line in the `.ino` file.

  Wrong GPIO behaviour                Check the selected profile and the
                                      wiring against that profile's pin
                                      map.

  Settings appear unchanged after     Recompile and upload the sketch to
  editing                             the relevant ESP32.

  BMP280 not detected                 Check Environment A I²C wiring,
                                      sensor address and power.

  Soil percentage is inaccurate       Calibrate `SOIL_DRY_RAW` and
                                      `SOIL_WET_RAW` using the actual
                                      sensor and soil conditions.

  PCA9685 not detected                Check room I²C wiring, address
                                      `0x40`, logic power and common
                                      ground.

  Servos move incorrectly             Calibrate the pulse limits, angles,
                                      servo channels and mechanical
                                      linkage.

  LoRa does not communicate           The pin map alone is not
                                      sufficient; integrate the driver
                                      and configure compatible
                                      radio/network parameters.

  ESP-NOW does not communicate        ESP-NOW is disabled and peer
                                      MAC/channel/message settings have
                                      not been configured.
  -----------------------------------------------------------------------

## 12. Maintenance and change control

To keep the three controllers consistent:

1.  Make shared changes in the common section of `MasterConfig.h`.
2.  Make board-specific changes only in the relevant namespace.
3.  Keep the profile selection in each `.ino` file.
4.  Check that every setting used by a sketch exists in the selected
    profile.
5.  Update all three sketch-folder copies when the shared header
    changes.
6.  Increment `CONFIG_VERSION` when making a meaningful configuration
    revision.
7.  Compile all three sketches after changing shared definitions.
8.  Test each board independently before integrating the complete
    system.

The separate namespaces allow each room or controller to be calibrated
and expanded without changing the other profiles unnecessarily.

## 13. Known limitations and items to verify

Before treating the configuration as final, verify the following against
the actual hardware and firmware:

-   Environment A soil sensor calibration values are temporary.
-   The BMP280 does not provide humidity readings; use a different
    sensor if humidity is required.
-   Room A and Room B servo angles and pulse limits require mechanical
    calibration.
-   The room sketches must explicitly use configuration flags intended
    to control startup behaviour.
-   Presence detection is simulated until a physical sensor is
    integrated.
-   LoRa communication is not implemented; only the SPI pin map is
    provided.
-   ESP-NOW is disabled and its peer/network configuration is
    incomplete.
-   Confirm the power supply requirements and voltage compatibility of
    every module.
-   Confirm that each board's pin assignments match its final wiring.

## 14. Summary

`MasterConfig.h` provides one organised source of compile-time
configuration for Environment A, Room A and Room B. Each Arduino sketch
selects its own profile and accesses the selected settings through
`MasterConfig::Active`.

This structure reduces duplicated pin definitions, makes hardware
changes easier to manage, and provides a consistent foundation for
integrating the three controllers. It does not provide runtime
communication or automatically update programmed devices; each
controller must still be compiled, uploaded and tested separately.
