# ELEC520 architecture and code guide

This guide gives the team the source references, engineering decisions and evidence needed to write the report in your own words. It describes the software in the 14 December 2026 handoff. See NODE_CODE_AND_CHANGES.md for the node-to-file index and testing/TEST_RESULTS.md for the underlying results.

## 1 System architecture

N01 and N02 are ESP32-WROOM room controllers. N03 is the XIAO ESP32-C6 environment node. G01 is the XIAO gateway that bridges the room network to the UNO Q over UART. H01 runs the dashboard API and presents the room views. Normal room traffic uses encrypted ESP-NOW. LoRa handles admission and can carry selected environment or room-state records to the bridge when the direct path is down.

This split gives the WROOMs ownership of physical outputs and lets their buttons work locally when the dashboard is unavailable. The UNO Q owns the operator interface, admission decisions and durable history. The gateway translates and authenticates the traffic between them. In the report, draw these roles separately and label which device owns each action.

## 2 Room controllers and actuators

firmware/platformio.ini builds the same firmware/src/wroom.cpp for N01 and N02, assigning IDs 257 and 258. The code debounces each button, drives the light output and reports state and state versions. The shared room-control component holds local rules and override timing so the logic can be tested against a simulated clock. The command helper checks the room's identity, boot, expected state version and deadline before applying a remote light command. A result from the owning room gives H01 evidence of the outcome.

The PCA9685 separates servo PWM timing and servo power from the WROOM. GPIO16 holds output enable high until the driver configures successfully and measured travel endpoints are supplied. The current production defaults keep servo outputs inhibited. Current firmware writes channel 0. The wiring drawing also shows channel 1, so the team must agree the required channels and calibrate the installed mechanism before driving it.

The guide labels GPIO32 Stop and GPIO33 Action, while the current production code treats them as light and window actions. Resolve that against the demonstration requirements. The separate tools/n01_bench image reads both inputs, pulses the test LED only while GPIO32 is held, and probes I²C address 0x40 without writing PWM registers or starting the radio. N01 answered at 0x40 with output enable high. A physical press and LED check are still due.

## 3 Environment sensing

firmware/src/environment.cpp and targets/N03/pins.hpp define the N03 input path. The firmware identifies a supported Bosch sensor at 0x76 or 0x77, preserves a validity flag for each reported field and keeps a separate soil ADC input. The installed BMP280 provides temperature and pressure. The bench firmware exercised both readings, while the current production environment wire record carries temperature, optional humidity and soil. BMP280 does not supply humidity, and the soil channel requires its own probe.

The BMP280 can still answer its ID register when it has failed to enter measuring mode. The firmware checks the control register and rejects invalid temperature values before creating a record. A loose connection first produced stale raw data and implausible values. After repair the bench test recorded changing values. Use that finding to explain why identification and data validation are separate checks.

## 4 Communications and admission

firmware/src/peer_link.cpp sets up the provisioned ESP-NOW peers and derives a link key from each pair key. Application frames carry source, destination, sender and receiver boot identifiers, sequence and an authentication tag. The receiver checks these fields and compares the tag before accepting content. The sequence check suppresses duplicates across the direct and fallback paths. This is important when a packet is retried during a change of transport.

firmware/src/room_network.cpp manages membership and coordinator status. A new room proves possession of its commissioning key by answering a fresh challenge. G01 relays the exchange and H01's admission.py verifies it against the private roster and blocked policy. Production state lives in NVS and the UNO Q datastore. The two-radio bench used temporary keys and simulated boot counters. Full admission, storage across reboot, and recovery with both WROOMs still need physical tests.

firmware/src/lora_link.cpp configures the SX127x radio, honours the approved transmit guard, validates the receive header and CRC, and checks TX completion. The driver resets and disables the link if the radio reports impossible completion timing, inconsistent flags or a failed transition back to receive. Before adding a direct ground connection, G01 produced invalid SPI readings during TX. Following the wiring repair and driver changes, six alternating packets and one authenticated fallback packet passed. Because both changes were made before the successful run, the result does not isolate their effects. Rail voltage under load remains unmeasured.

## 5 Gateway and UART

firmware/src/bridge.cpp is the production bridge. It connects room packets, LoRa admission and fallback, and the UNO Q UART records. G01 validates the message and attaches the relevant room identity and state before sending it to H01. The shared COMMS serial_link component supplies M15 framing. The Python handler decodes COBS, checks CRC32C and validates message fields. CRC detects corruption, while an authentication tag covers integrity and identity for the production records that require it.

targets/G01 is the ESP-IDF legacy UART bench target. components/unoq_link contains its UART adapter. This separate image helped test the board-to-board wiring and dashboard with synthetic node 65000 before the full network was ready. After an Arduino-to-ESP-IDF switch, UART startup triggered a watchdog. Enabling the C6 UART1 source clock before driver startup restored repeatable boots. The legacy image verified the 73% dashboard command and telemetry pause and resume. Production security stays unverified on that legacy bench path.

## 6 Dashboard and history

display/AetherDashboardApp/sketch/sketch.ino passes UART data through the UNO Q Bridge to python/main.py. The Python API maintains the accepted room state and exposes the resources to the browser. python/admission.py handles membership, and python/history_store.py validates and persists history batches. Shared room_history code collects samples and summaries, which the room retains until the owner acknowledges a stored batch. This keeps a temporary transport outage from immediately losing the record.

The browser code is divided into the request layer in assets/controller.js, live state and history in model.js, view builders in pages.js and orchestration in dashboard.js. The Snapshot app fetches room readings and gateway health together under one server lock. The browser polls while visible and falls back to the older endpoints when a controller lacks Snapshot. A protocol test advanced an authenticated reading from 23.42 to 24.50 °C and verified that replay and a wrong-purpose signature left the accepted state intact. JavaScript tests exercised the model and fallback. The separate Snapshot app still needs a visual check on H01.

## 7 Repository layout and tests

COMMS holds shared protocol, routing and transport code, plus its pinned vendor library. components holds the reusable command, security, discovery, journal, room control, room history and legacy UART code. firmware contains the current production applications. targets holds the legacy ESP-IDF projects and board pin definitions. tools holds bench helpers. Historical Arduino sketches and candidate pin diagrams are useful references. Select the build target from NODE_CODE_AND_CHANGES.md before using them.

tests/protocol covers frame validation, replay, admission, history and simulated room operation. tests/unit covers native state logic, crypto wrappers, journal and radio fault cases. Use the test ledger to cite exact coverage and results. The verified set includes 23 Python tests, 11 host executables and builds of G01, N01, N02 and N03. N01's diagnostic was flashed and its idle checks passed. Compilation establishes that the source builds, while physical delivery, correct operator behaviour and safety limits require separate evidence.

## 8 Using this guide for the report

Start with the project requirement, then explain the node that owns the behaviour. Use one trace of a sensor reading from N03 through the gateway to H01, and one trace of a command from the dashboard to the room and back. For each design choice, describe the constraint, the implementation and what the result shows. Cite the relevant source file, test and measured value. Add your team's own diagrams, observations and assessment wording.

The most useful remaining evidence is N01 and N02 local I/O, production admission and reboot recovery, an assessed outage rehearsal, the newly staged dashboard running on H01, and the RA-02 rail measured during transmission. Record the operator, board identity, firmware build and timestamp for each new test. The task registers are the source of truth for progress.
