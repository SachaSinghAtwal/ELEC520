# ELEC520 rebuild handover

## Baseline and ownership

The Windows 11 host reported NT 10.0.26200.0. The Git root is `C:\Users\Hayde\OneDrive\Documents\ELEC520 AI2\ELEC520NEW\ELEC520`. The starting checkout was clean on `main` at `ce5ee498c690ae17e7e9693ba7af837f155522a5`. Comparing `5aceca3` to that commit showed one change, a candidate Ra-02 wiring text file. `ELEC520-rebuild` starts at the same commit. The rebuild files are assisted-work material for student review.

Baseline G01 targets XIAO C6 with UART1 on GPIO2 and GPIO21. The G01 UART synthetic fixture, original UNO Q App Lab zip, COMMS and the historical N01 C6 target are preserved. The baseline used inactive G01 radio services and an inhibited C6 room model. The rebuild adds a separate Arduino G01 and three Arduino room targets. Reusable baseline code includes the router and transports, M15 serial framing, M12 commands, M13 journal, M14 discovery and the dashboard handlers. Simple8 remains historical test material.

## Tool and skills checks

The collection is `C:\Engineering\AgentSkills\Individual`. Its `ELEC520.md` bundle references skills by name. Codex per-skill junctions resolve under `C:\Users\Hayde\.codex\skills`. Two MIT-licensed skills were inspected at pinned commits and installed with their license files. The installed subtrees contain Markdown guidance and references. No third-party hooks ran.

| Skill | Pinned commit |
|---|---|
| [ponytail](https://github.com/DietrichGebert/ponytail) | `542ac6b59d2a178360218b27d3a4cd438fcea19e` |
| [embedded-systems](https://github.com/Jeffallan/claude-skills) | `06f89ecb6b66044e720cc2d8c082546ee1c1e038` |

The bundled Python 3.12.14 ran the virtual checks. PlatformIO Core 6.1.19 was installed from PyPI into `build-pio/python`. The probes pinned official Espressif32 6.12.0. Its Arduino package was `3.20017.241212+sha.dcc1105b` (Arduino core 2.0.17).

| Probe | Result |
|---|---|
| XIAO C6 Arduino | Failed. The board manifest lists ESP-IDF only and the run returned `Error: This board doesn't support arduino framework!`. RISC-V toolchain was `8.4.0+2021r2-patch5`. |
| WROOM Arduino | Failed. The compiler returned `CreateProcess: No such file or directory`. A direct sandboxed `cc1plus.exe --version` diagnostic reported `Illegal System DLL Relocation`. No WinLibs retry or security exclusion was used. |
| ESP-IDF baseline | Blocked on host. `idf.py` and an ESP-IDF export environment were unavailable. The targets and build definitions are preserved. |

## Reproduce the checks

From the Git root, substitute the bundled Python 3.12.14 executable if `python` resolves to a Microsoft Store alias.

```powershell
python -B tests/protocol/test_vectors.py
python -B -m unittest discover -s tests/protocol -v
pio run -d tools/arduino_probe -e xiao_c6
pio run -d tools/arduino_probe -e wroom
```

For the workspace-local PlatformIO installation, set `PYTHONPATH` to the absolute path to `build-pio/python` and `PLATFORMIO_CORE_DIR` and `PLATFORMIO_BUILD_DIR` to the absolute paths of `build-pio/core` and `build-pio/firmware`. Substitute `python -B -m platformio` for `pio`.

The ten Python unit scenarios and the separate historical vectors passed. Six C++ host suites passed with Zig 0.13.0 and Windows BCrypt. The sandboxed Zig invocation failed during compiler cache work. The verified invocation ran outside the sandbox. The commands below use the workspace-local Zig package and the same linked sources as the passing runs.

```powershell
$env:ZIG_EXE = (Resolve-Path build-host/toolchain/ziglang/zig.exe).Path
pwsh -NoProfile -File tools/host_build.ps1 -Test tests/unit/test_room_control.cpp -OutDir build-host-verified
pwsh -NoProfile -File tools/host_build.ps1 -Test tests/unit/test_m12_commands.cpp -Extra 'components/commands/src/commands.cpp,components/security/src/crypto_bcrypt.cpp' -OutDir build-host-verified
pwsh -NoProfile -File tools/host_build.ps1 -Test tests/unit/test_m13_journal.cpp -Extra 'components/journal/src/journal.cpp,COMMS/components/serial_link/src/serial_link.cpp,COMMS/components/protocol/src/protocol.cpp' -OutDir build-host-verified
pwsh -NoProfile -File tools/host_build.ps1 -Test tests/unit/test_m14_discovery.cpp -Extra 'components/discovery/src/discovery.cpp,components/security/src/crypto_bcrypt.cpp' -OutDir build-host-verified
pwsh -NoProfile -File tools/host_build.ps1 -Test tests/unit/test_crypto_backend.cpp -Extra 'components/security/src/crypto_bcrypt.cpp,components/security/src/security.cpp' -OutDir build-host-verified
pwsh -NoProfile -File tools/host_build.ps1 -Test tests/unit/test_m05_security.cpp -Extra 'components/security/src/security.cpp,components/security/src/crypto_bcrypt.cpp,components/security/src/comms_security_adapter.cpp,COMMS/components/router/src/router.cpp,COMMS/components/lora/src/lora.cpp,COMMS/components/lora/src/ra02.cpp,COMMS/components/lora/src/airtime_ledger.cpp,COMMS/components/protocol/src/protocol.cpp' -OutDir build-host-verified
```

## Pre-recovery evidence

The original compile-probe failures above refer to Espressif32 6.12.0. The replacement build pins [pioarduino 55.03.38-1](https://github.com/pioarduino/platform-espressif32/releases/tag/55.03.38-1), Arduino 3.3.8 and upstream ESP-IDF libraries 5.5.4. Both Xtensa and RISC-V GCC are 14.2.0+20260121. The RISC-V archive matched the SHA-256 in its pinned manifest. This solves the original framework selection and compiler startup errors. Esptool 5.2.0 exposed a separate image path quoting failure on the OneDrive path. Use the space-free output directory in the [room build instructions](../firmware/platformio.md).

The WROOM targets select node IDs 257 and 258 and implement local debounced buttons, light control and window targets. GPIO16 keeps PCA9685 outputs inhibited until calibrated endpoint counts are supplied. The N03 target reads real BMP280 or BME280 and raw soil values locally. N03 uses XIAO variant GPIO22/23 for I²C and GPIO0 for soil ADC. Confirm the wiring against the installed XIAO before upload. No board was flashed.

Both compile probes and all three room environments completed the normal image build with a space-free Windows output path. Reported static RAM and flash usage were 23,524 and 324,292 bytes for each WROOM image and 15,840 and 306,146 bytes for N03. These are link-time measurements. They exclude runtime memory peaks, physical power draw and radio-session code.

The [H01 authority](../display/AetherDashboardApp/python/admission.md) handles bounded binary records with fresh authenticated challenge, proof and grant. Four protocol tests exercise the authority and a fifth test carries both directions through the real App Lab M15 callback. The App Lab source enables admission only with an externally supplied roster. A separate test checks the opt-out path and the legacy self-test. The existing downloadable v7 app bundle remains the baseline. The G01 relay and ESP radio session integration are pending. The G01 ESP-IDF target and UART code retain the baseline content. The original G01 self-test owner passed a separate [C++ regression](../tests/unit/test_g01_selftest.md). The virtual suite now has 16 Python cases plus the historical vectors.

## Interrupted-session recovery and communications foundation

The [session record](SESSION_STATE.md) identifies the byte-verified local checkpoint and the latest build and test evidence. The [Arduino build and commissioning guide](../firmware/platformio.md) covers the separate production targets, H01 source deployment, private pair and authority keys, and the radio pin gate. No board was flashed or exercised in this session.

Final Arduino images built for G01, N01, N02 and N03. The verification run passed 22 Python tests, the separate legacy vectors and eight host C++ suites. The original G01 owner was rebuilt and run with host stubs. A full legacy ESP-IDF image build still requires ESP-IDF v5.2.3 on the build host.

The production path uses H01 admission, a G01 LoRa relay with independent pair authentication for incoming requests, AES-protected ESP-NOW peers with application HMAC and boot/sequence checks, and signed M15 records on G01↔H01 UART. G01 persists admissions and H01 policy. H01 counts distinct radio-authenticated failures and persists a three-strike block. Signed H01 commands can set the WROOM light to off or on, with owner-side destination, range, deadline, boot and version checks. The dashboard retains the owner's application result. Windows report commanded angle with physical servo output inhibited.

N03 sends temperature, BME280 humidity when available, and raw soil ADC to G01 and to admitted WROOM subscribers. Rooms can continue direct traffic from cached authorised membership. G01 can reclaim coordination after sending an authenticated membership snapshot. N03 can announce itself as backup using that same membership. The fallback is limited to authenticated essential uplink state to the known G01 boot. The 30-minute RAM history is retained until H01's SQLite commit acknowledgement. Separate local event rings retain button, automatic window and LED command events.

## Acceptance status

| Check | Evidence and remaining work |
|---|---|
| T01 local I/O | Virtual button isolation and override expiry passed. Verify actual WROOM wiring, PCA9685 inhibit, calibrated servo endpoints, sensor identity register 0xD0 and ADC behavior. |
| T02 real path | Production Python callbacks accept signed telemetry, reject unauthenticated or stale input, and bind a light result to the clocked command's owner and boot. Production C++ tests validate the owner checks. Demonstrate one physical N03 sample reaching both a WROOM and H01 and trace the command result to the LED. |
| T03 admission | H01 virtual tests cover challenge/proof/grant, replay, independently attributed failures, persisted block and operator clearance. Commission reciprocal pair keys and capture the two-radio admission exchange and subsequent encrypted ESP-NOW application frames. |
| T04 host loss | Model covered peer operation and known-member return with new admission closed. Exercise separately powered G01, outage caching and real peer exchange. |
| T05 bridge loss | Model covered election timing and reconciled preferred G01 return. Firmware announces N03 backup for matching cached membership. Verify direct N03-to-WROOM radio traffic, backup timing and shared power loss separately. |
| T06 primary loss | The model rejects stale/unverified records and deduplicates across paths. Firmware shares the peer sequence gate across ESP-NOW and essential LoRa uplink. Verify hardware airtime and recovery. |
| T07 reconcile | The production history components passed one-hour overflow, wire layout, SQLite duplicate/conflict and acknowledgement checks. The separate outage model stored 361 unique records with seven expected overflow losses. Verify buffer use, gap evidence and backlog drain on nodes. |

## Bench sequence (historical)

The current [hardware map](HARDWARE.md) and [physical acceptance procedure](testing/HARDWARE_TESTS.md) supersede the G01 wiring proposals and USB inventory in this checkpoint.

### G01–H01–N03 preflight, 13 December 2026

Windows enumerated `UNO Q - Jeff` in normal USB mode (`2341:0078`), with COM3 and an ADB interface. Windows exposed neither XIAO by USB during this check. COM3 identifies the UNO Q USB interface and provides no evidence about the D0/D1 wire. G01 and N03 build images exist locally. Private provisioning files were absent from the checked workspace locations and the Windows environment did not specify H01 key paths. The H01 runtime, ESP NVS and actual breadboard wiring remain unverified. No serial ports were opened and no boards were flashed. [Arduino USB identifiers](https://docs.arduino.cc/tutorials/uno-q/user-manual/)

1. **Label and trace, with bench power off.** Connect each XIAO to the PC with a known data cable in turn, record which is G01 and N03, and inventory the two Ra-02 modules and antennas. Trace G01 D2/GPIO2 TX → H01 D0 RX and G01 D3/GPIO21 RX ← H01 D1 TX with common ground, 3.3 V logic and 115200 8N1. N03 uses D4/GPIO22 SDA, D5/GPIO23 SCL and D0/GPIO0 soil analog input. Check supply and signal levels, module markings, antenna fit and ground before applying power. [Arduino UNO Q pinout](https://docs.arduino.cc/resources/pinouts/ABX00162-full-pinout.pdf) · [Seeed XIAO ESP32-C6 pin map](https://wiki.seeedstudio.com/xiao_esp32c6_getting_started/)
2. **Confirm separate Ra-02 maps.** The archived wiring uses GPIO21 for CS and GPIO2 for RESET, both occupied by G01 UART. Leave G01 UART on its existing pins. Both radios can use SCK/MISO/MOSI GPIO19/20/18. A candidate G01 CS/RESET pair is D6/GPIO16 and D7/GPIO17 if those pins are physically free. The archived D3/GPIO21 CS and D2/GPIO2 RESET remain candidates on N03 if the actual module wiring matches. This driver polls over SPI and does not need DIO0. Record the actual five-pin map for each radio in SCK/MISO/MOSI/CS/RESET order. Keep RF disabled until the pin trace and lab profile are approved. [Seeed XIAO ESP32-C6 pin map](https://wiki.seeedstudio.com/xiao_esp32c6_getting_started/)
3. **Verify provisioning privately.** G01 `p259` must name N03's station MAC and N03 `p1` must name G01's station MAC. Both records must contain the same pair key and both ESPs should use the same network PMK as verified on 14 December. Keep each pair key independent. N03 `joinKey` must match H01's roster entry `259` and its MAC. G01 `elec-bridge/host-key` must match H01's configured bridge-key file. Verify `loraPins` on both units and confirm the per-board radio enable state. Check that the deployed H01 Python source includes `main.py`, `admission.py` and `history_store.py`, and that its own process can read `ELEC520_ADMISSION_FILE` and `ELEC520_BRIDGE_KEY_FILE`. Record presence/match status only. A first-admission run requires a previously unadmitted bench identity and unblocked policy. A previously admitted unit can evidence return, not a new grant. [Build and commissioning inputs](../firmware/platformio.md)

### Verification order

| Gate | Procedure | Pass evidence |
|---|---|---|
| UART self-test | Use the original `targets/G01` firmware if already installed with a compatible running H01 app. Keep N03 off. Run `gateway selftest on` and `set n65000-r2=65` if the synthetic light is currently at a different level, then `gateway selftest off`. If the legacy image is absent, defer this gate until a later authorised flash. H01 App Lab **Run** can program the STM32 sketch. | H01 gets periodic gateway status. `SELF-TEST (simulated)` node 65000 receives changing temperature, the synthetic light reports `APPLIED` and 65%, and updates stop after `off`. Record a command ID and result. |
| LoRa admission | After the separate self-test, use verified production G01 and the current H01 app. With N03 still off, confirm H01 `/api/v1/health` shows `G01 phase3`, recent status and `security_ready`, and baseline `gateway.radio.con`. This verifies the signed UART/ESP-NOW setup and policy, while radio readiness requires the exchange itself. Power fresh N03 with the approved radio wiring and capture about 60 seconds. On a passive UART trace, decode `0x37` HELLO and PROOF and `0xA3` CHALLENGE and GRANT. Leave the eight-second transmit guard intact. | Match node 259, boot and request across all four records, and show N03 sending accepted telemetry after the grant. Obtain the rolled-up `con` delta as supporting evidence. Retries can increment the counter and the signed H01 GRANT alone does not prove radio delivery. |
| One N03 reading | Keep G01 within ESP-NOW range. Watch N03's USB `room=259` output and use a small reversible temperature change at the sensor to distinguish the sample. On G01→H01 UART, locate signed `0x38` kind 1 and record the sample's owner boot, sequence and centi-°C. Compare the `Environment` card and `GET /api/v1/resources/n259-r1/state`. To demonstrate ESP-NOW specifically, verify there was no N03 Ra-02 transmit during the chosen sample, using an RF capture or the Ra-02 SPI mode trace. | The H01 resource reports `VALID`, matches the raw value and displayed °C, and its `owner_boot_id` and `state_version` match the UART boot and sequence. The age refreshes as new samples arrive about every two seconds. Humidity is expected only for a verified BME280, and `n259-r3` remains raw soil ADC. |

Use the H01 URL shown by the running App Lab app. For the passive capture keep timestamp, direction, record type, node, boot, request or sequence, and reading or result. Save a redacted extract without HMACs or private provisioning. If UART passes but admission does not, start with each radio's physical SPI/RESET wiring and enable flag, then check pair records, H01's roster and the policy revision. If admission passes but no sample appears, compare N03 USB sensor output, G01's accepted radio count and H01's authentication/drop counters. Leave room controllers, servo actuation and failover outside this first run.
