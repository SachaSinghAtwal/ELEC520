# Final communications integration folder

Reusable ESP-IDF communications code for the ESP32-C6 and original ESP32-WROOM boards. Add this folder to the shared firmware repository. It contains no main.cpp, app entry point, test runner, dummy-key demo or firmware binaries. Headers retain their existing .hpp extension (C++ headers); the accompanying .cpp files are required implementations.

These files are compiled into your team's application firmware; they are not flashed individually. The team supplies app_main(), board setup and the actual security provider before building and flashing the combined application.

## What is included

| Folder / file | What it does |
| --- | --- |
| components/common | Shared node IDs, messages, status values and bounded containers. |
| components/hal/include | Clock, diagnostics, secure-channel and security integration interfaces. |
| components/home_hal | Registers those interfaces without replacing ESP-IDF's own HAL. |
| components/transport | Common radio transport interfaces and TX/RX outcomes. |
| components/router | Communications facade: queues, peer routing, fallback and delivery reporting. Start with include/home/router.hpp. |
| components/espnow | Encrypted ESP-NOW transport and peer setup. |
| components/lora | RA-02/SX1278 driver, ESP-IDF SPI/GPIO setup, LoRa transport and persistent airtime allowance. |
| components/security_policy | UNO Q authorization interfaces, quarantine, peer/key policy and fleet updates. Real cryptography and UNO Q service are supplied by the security teammate. |
| components/serial_link | COBS/CRC32C serial framing and bridge helpers; the actual UART backend is supplied by the application. |
| components/protocol | Existing diagnostic codec and framing helpers needed by router/serial_link. This is not the production secure wire protocol. |
| components/radiolib, cmake, third_party | RadioLib 7.8.1 core/SX1278 dependency subset, original source files and MIT licence. No download needed. |
| config/*.example.hpp | Templates for ESP-NOW peers/keys, RA-02 GPIO/modem configuration and security composition. |
| sdkconfig.defaults* | Shared defaults and target defaults. |
| comms.cmake | Registers the supplied ESP-IDF components in the team's project. |
| dependencies.lock | Dependency versions and original archive hashes. |

## Add to the team's firmware

Use ESP-IDF **v5.2.3**, CMake >=3.20 and C++17. Keep this directory named Final at the firmware project root alongside the team's main/ directory.

In the team's root CMakeLists.txt:

```cmake
cmake_minimum_required(VERSION 3.20)
include("${CMAKE_CURRENT_LIST_DIR}/Final/comms.cmake")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(team_firmware)
idf_build_set_property(CXX_COMPILE_OPTIONS "-std=gnu++17" APPEND)
```

If the project already selects custom component directories, keep those entries as well. Do not register Final/components/hal directly or add the entire Final/components directory for automatic discovery; home_hal registers the headers safely.

In the team's main/CMakeLists.txt, register its own source files and dependencies, for example:

```cmake
idf_component_register(SRCS "main.cpp" INCLUDE_DIRS "."
    REQUIRES router espnow lora serial_link security_policy home_hal)
```

The main.cpp referenced above belongs to the team's application and is deliberately not supplied here.

## Setup required on each board

1. Copy the config templates into Final/config/local/ using the destination names stated in their comments. That directory is ignored by Git. These are templates only: the application's setup code must include and call the loader functions; this folder does not automatically load them. Add the local directory to the application's private include paths if using these files.
2. Set actual local/peer NodeIds, peer station MACs, the same approved ESP-NOW channel and provisioned random PMK/LMK keys. The zero values in the template cannot be used as credentials.
3. Set RA-02 SCK, MISO, MOSI, CS and RESET GPIOs for each board. Defaults are -1 and reject startup. Use the module's 3.3 V supply, common ground and correct antenna. This driver polls IRQ registers; DIO wiring is not required. Match modem settings at both ends. The supplied 433 MHz/10 dBm/100% allowance template is for the existing contained lab setup; select the deployment's actual approved RF settings.
4. Compose long-lived clock, diagnostics, ESP-NOW transport, RA-02 radio/driver, LoRa transport and persistent airtime ledger. Initialize NVS and the transports before starting the facade. Use one airtime ledger for the transmitter.
5. Supply the real security/session provider, policy verifier, UNO Q control service and LoRa peer resolver. The security factory template returns an empty provider and is intentionally unusable until integrated. The folder does not supply a complete production security implementation.
6. Start home::Communications with Profile::Integrated, heartbeat=false and requireAuthority=true, using the configured dependencies and admission policy. Submit approved sealed frames with enqueue(), call tick() frequently from one owning task, and drain delivery results, received sealed frames and authenticated control frames. The application/security service owns frame encryption, authentication and final application acknowledgements. LoRa TX completion alone does not prove peer receipt.

## Build and flash the combined application

Run from the team's firmware project root in an exported ESP-IDF v5.2.3 terminal. Example for one ESP32-C6 (replace COM7):

```powershell
idf.py -B build-c6 -D SDKCONFIG=build-c6/sdkconfig -D 'SDKCONFIG_DEFAULTS=Final/sdkconfig.defaults;Final/sdkconfig.defaults.esp32c6' set-target esp32c6
idf.py -B build-c6 -D SDKCONFIG=build-c6/sdkconfig menuconfig
idf.py -B build-c6 -D SDKCONFIG=build-c6/sdkconfig build
idf.py -B build-c6 -D SDKCONFIG=build-c6/sdkconfig -p COM7 flash monitor
```

Keep RA-02 SX1278 LoRa -> Compile SX1278 RA-02 hardware driver enabled. For original ESP32-WROOM use target esp32, Final/sdkconfig.defaults.esp32 and a separate build directory/configuration. Keep independent configurations and provisioning for each board. Exit monitor with Ctrl+].

## Testing status

This is a source integration handoff, not a standalone flashable project. Production sources were copied from the existing workspace; dependency/header paths and file copies were checked. No ESP-IDF cross-build, physical RF delivery or real security integration has been verified here. Teammates must complete the setup above before end-to-end testing. The simple two-board dummy-key LoRa demo remains in the original repository and is not part of this final integration folder.
