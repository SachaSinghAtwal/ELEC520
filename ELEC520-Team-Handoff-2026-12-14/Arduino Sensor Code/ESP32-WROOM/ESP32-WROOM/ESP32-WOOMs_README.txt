ELEC520 -- Room A Automation (ESP32-WROOM-32)
1. Project overview
This firmware runs the Room A automation controller for the ELEC520
room automation project. It is designed for an ESP32-WROOM-32 and
obtains its hardware pins, device details, timing values, servo
settings, and feature options from the shared MasterConfig.h
configuration file.

The sketch controls:
- A window servo.
- A blinds servo.
- A room status/light LED.
- A local emergency-stop switch.
- A manual action button.
- A PCA9685 PWM servo driver over IÂ²C.
Presence detection is currently simulated in software. LoRa pin
assignments may be defined in the master configuration, but LoRa
communication is not implemented in this sketch.
2. Files required
Keep the following files in the same Arduino sketch folder:
  File                                Purpose
  RoomA.ino (or the chosen .ino   Main Room A firmware
filename)                           
MasterConfig.h                    Shared configuration definitions
and Room A profile
The sketch selects the Room A profile with:
#define MASTER_CONFIG_PROFILE MASTER_PROFILE_ROOM_A
#include "MasterConfig.h"
It then accesses the selected settings through:
namespace CFG = MasterConfig::Active;
Important: MasterConfig.h is required. The sketch will not compile
without it. Ensure it defines every setting referenced by this firmware,
including the Room A profile, common button settings, IÂ²C settings,
PCA9685 settings, servo channels and angles, LED behaviour, and
status-print interval.
3. Hardware and connections
The expected hardware is:
- ESP32-WROOM-32 development board.
- PCA9685 16-channel PWM servo driver.
- Two servo motors (window and blinds).
- Local stop switch.
- Manual action button.
- Status LED and any required current-limiting resistor.
- Suitable regulated power supply for the ESP32, PCA9685 and servos.
IÂ²C connections
The ESP32 communicates with the PCA9685 over IÂ²C. The SDA pin, SCL pin,
bus clock and PCA9685 address are read from MasterConfig.h.

  ESP32 / configuration signal                     PCA9685
  Configured SDA pin                               SDA
Configured SCL pin                               SCL
3.3 V logic supply, as supported by the module   VCC
Common ground                                    GND

Check the PCA9685 module's documentation before connecting its logic
supply and servo supply. The PCA9685 logic supply (VCC) and servo power
supply (often labelled V+) are separate connections on many boards.
Servo outputs
The firmware uses these PCA9685 channels:

  Function       Configuration setting    Startup position
  Window servo   WINDOW_SERVO_CHANNEL   WINDOW_CLOSED_ANGLE
Blinds servo   BLIND_SERVO_CHANNEL    BLINDS_CLOSED_ANGLE

The sketch's startup messages currently describe the window as channel 0
and the blinds as channel 1. Confirm that the values in MasterConfig.h
match those channels if you retain those messages.
Switches and LED
The GPIO assignments and electrical behaviour are defined in
MasterConfig.h:
- STOP_BUTTON_PIN
- ACTION_BUTTON_PIN
- STATUS_LED_PIN
- PCA9685_OE_PIN
When BUTTONS_USE_INPUT_PULLUP is enabled, the button inputs use the
ESP32's internal pull-up resistors. The firmware's stop-switch check
treats a LOW reading as an active stop, so the stop switch is expected
to pull its input LOW when pressed.

The action button's active state and debounce interval are controlled by
the common configuration settings.
4. Arduino IDE requirements
Install/select an ESP32 board package that supports the ESP32-WROOM-32
board being used.

Required Arduino library:
- Adafruit PWM Servo Driver Library (Adafruit_PWMServoDriver)
The following headers are provided by the Arduino ESP32 core:
- Arduino.h
- Wire.h
In Arduino IDE:
1. Open the Room A sketch.
2. Make sure MasterConfig.h is in the sketch folder or an accessible
   include location.
3. Install the Adafruit PWM Servo Driver Library through Library
   Manager if it is not already installed.
4. Select the appropriate ESP32-WROOM-32 board.
5. Select the correct serial/COM port.
6. Compile and upload the sketch.
Open Serial Monitor at the baud rate defined by
MasterConfig::Common::SERIAL_BAUD_RATE.
5. How the firmware operates
Startup
During setup(), the firmware:
1. Starts serial communication.
2. Configures the stop and action button pins.
3. Configures the status LED and PCA9685 output-enable pin.
4. Starts the IÂ²C bus using the configured SDA and SCL pins.
5. Prints the device name and ID from MasterConfig.h.
6. Starts the PCA9685 if it is enabled in the configuration.
7. Checks whether the PCA9685 responds at its configured IÂ²C address.
8. If detected, sets both servos to their configured closed positions
   and enables the outputs.
9. Reads the initial stop-switch state.
If the PCA9685 is not detected, pcaReady remains false, servo outputs
stay disabled, and the status LED is forced off by the main loop.
Main loop
The loop() function repeatedly:
1. Checks the manual switches.
2. Runs the room automation controller if the PCA9685 is ready.
3. Forces the LED off and disables PCA9685 outputs if the driver is
   unavailable.
4. Prints a status report at the configured interval.
The controller uses millis() for periodic status reporting, so it does
not need a blocking delay for each status update.
6. Controls and expected behaviour
Local emergency stop
The local stop switch is checked continuously.

When the stop input reads LOW:
- emergencyStopActive is set to true.
- The room light/status LED state is set off.
- The PCA9685 outputs are disabled using the configured output-enable
  polarity.
- The controller returns without updating the servo positions.
When the stop switch is released, normal operation resumes.

Safety note: This is a software control feature, not a certified
safety system. It does not disconnect the servo power supply or
guarantee that a mechanism will stop safely under every fault condition.
Use suitable hardware isolation and mechanical safeguards where
required.
Manual action button
Each valid button press changes one room feature.

If MANUAL_ACTION_ALTERNATES_WINDOW_AND_BLINDS is enabled:
1. The first press toggles the window between open and closed.
2. The next press toggles the blinds.
3. Subsequent presses alternate between the two.
If alternating is disabled, each press toggles the blinds in the current
implementation.

The button is debounced using MasterConfig::Common::BUTTON_DEBOUNCE_MS
and the configured active-low/active-high setting.
Window and blinds
The window and blinds are represented by software state variables:
- windowOpen
- blindsOpen
The controller converts these states into the configured open or closed
servo angles and sends the corresponding PWM command to the configured
PCA9685 channel.

Servo angles are constrained to the range 0--180 degrees before being
converted to PCA9685 pulse values using SERVO_MIN_PULSE and
SERVO_MAX_PULSE.

The actual mechanical open/closed positions must be calibrated for the
installed servos and linkage. Do not assume that 0 and 180 degrees are
mechanically safe for every servo arrangement.
Automatic lighting and simulated presence
The current presence state is initialised from:

SIMULATED_PRESENCE_DEFAULT

The LED is normally controlled by the simulated presence state.
Additional configuration rules can modify this:
- If BLINDS_OPEN_TURNS_STATUS_LED_OFF is enabled and the blinds are
  open, the LED is turned off.
- If LED_REQUIRES_PRESENCE is enabled and simulated presence is
  false, the LED is turned off.
There is no physical presence sensor reading in this sketch. A real
sensor must be integrated before this behaviour can be considered
automatic presence detection.
7. Configuration settings
The following configuration values are referenced by the sketch. Their
actual values should be maintained in MasterConfig.h, rather than
hard-coded into this .ino file.
  Configuration setting                          Purpose
  MASTER_CONFIG_PROFILE                        Selects the Room A profile

  DEVICE_NAME                                  Device name printed to Serial
Monitor

  DEVICE_ID                                    Device identifier printed to Serial
Monitor

  I2C_SDA_PIN, I2C_SCL_PIN                   IÂ²C GPIO assignments

  I2C_CLOCK_HZ                                 IÂ²C bus clock

  PCA9685_ENABLED                              Enables/disables PCA9685
initialisation

  PCA9685_I2C_ADDRESS                          PCA9685 IÂ²C address

  PCA9685_PWM_FREQUENCY_HZ                     PCA9685 PWM frequency

  PCA9685_OE_PIN                               PCA9685 output-enable GPIO

  PCA9685_OE_ACTIVE_HIGH                       Output-enable signal polarity

  WINDOW_SERVO_CHANNEL                         PCA9685 channel for the window
servo

  BLIND_SERVO_CHANNEL                          PCA9685 channel for the blinds
servo

  WINDOW_OPEN_ANGLE, WINDOW_CLOSED_ANGLE     Window servo positions

  BLINDS_OPEN_ANGLE, BLINDS_CLOSED_ANGLE     Blinds servo positions

  SERVO_MIN_PULSE, SERVO_MAX_PULSE           Servo pulse mapping limits

  STOP_BUTTON_PIN                              Emergency-stop input GPIO

  ACTION_BUTTON_PIN                            Manual action input GPIO

  STATUS_LED_PIN                               Status LED output GPIO

  STATUS_LED_ACTIVE_HIGH                       LED output polarity

  STOP_TURNS_STATUS_LED_OFF                    Turns the LED off during stop

  BLINDS_OPEN_TURNS_STATUS_LED_OFF             Turns the LED off when blinds are
open

  LED_REQUIRES_PRESENCE                        Requires simulated presence for LED
activation

  SIMULATED_PRESENCE_DEFAULT                   Initial simulated presence state

  MANUAL_ACTION_ALTERNATES_WINDOW_AND_BLINDS   Selects alternating button
behaviour

  STATUS_PRINT_INTERVAL_MS                     Serial status reporting interval

  BUTTON_DEBOUNCE_MS                           Button debounce interval

  BUTTON_ACTIVE_LOW                            Common button active-state polarity

  BUTTONS_USE_INPUT_PULLUP                     Enables internal pull-ups
SERIAL_BAUD_RATE                             Serial communication baud rate
8. Serial Monitor output
At startup, the sketch reports the device name and ID, configuration
loading, and PCA9685 detection result.

During operation, a periodic status report includes:
- Device name.
- Window state and servo angle.
- Blinds state and servo angle.
- Simulated presence state.
- Status LED state.
- Local stop state.
- PCA9685 connection state.
- A reminder that LoRa communication is not implemented.
The manual action button also prints the updated window or blinds state.
The stop switch prints a warning when activated and a message when
released.
9. Troubleshooting
  Problem                             Checks
  Compilation fails because           Put the correct master
MasterConfig.h is missing         configuration header in the sketch
folder and check the include name.

  Undefined configuration identifiers Confirm that the Room A profile and
all referenced settings are defined
in MasterConfig.h.

  Adafruit_PWMServoDriver.h not     Install the Adafruit PWM Servo
found                               Driver Library.

  PCA9685 is not detected             Check SDA, SCL, GND, module logic
power, configured IÂ²C address, and
wiring.

  Servos do not move                  Confirm PCA9685_ENABLED, channel
assignments, output-enable
polarity, servo power, common
ground, and servo pulse limits.

  Servo moves in the wrong direction  Adjust the configured open/closed
or binds mechanically               angles and check the linkage before
operating under load.

  Buttons behave inconsistently       Check wiring, pull-up
configuration, active-state
polarity, and debounce interval.

  LED behaves unexpectedly            Check LED polarity and the
presence/blinds/stop configuration
options.
No Serial Monitor output            Check the selected COM port and use
the configured serial baud rate.
10. Current implementation limitations
The following functions are not yet implemented as physical or networked
features:
- Presence detection: simulated using a configuration default; no
  sensor is read.
- LoRa communication: pins may be configured elsewhere, but this
  sketch does not initialise or transmit/receive using a LoRa radio.
- Remote control: no remote commands are received in this sketch.
- Persistent state: window and blinds states are held in RAM and
  reset when the ESP32 restarts.
- Feedback sensing: the sketch does not verify the physical
  position of either servo.
The emergency stop is local to this ESP32 and is implemented in
software. It should not be treated as a replacement for a hardware
safety disconnect.
11. Development notes
The main design principle is to keep hardware and room-specific values
in MasterConfig.h. This allows the firmware to be adapted to another
room or ESP32 device by selecting a different configuration profile,
rather than editing the controller logic.

When adding hardware or changing behaviour:
1. Update the relevant configuration values in MasterConfig.h.
2. Keep the .ino code using the configuration namespace where
   possible.
3. Check that the startup messages still match the configured hardware.
4. Test each output individually before enabling the full automation
   sequence.
5. Record any pin, channel, polarity, or calibration changes in the
   project documentation.