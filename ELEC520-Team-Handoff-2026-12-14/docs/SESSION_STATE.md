# ELEC520 session state

For the current handoff, see [project status](PROJECT_STATUS.md) and [hardware](HARDWARE.md). The following is a historical checkpoint.

## Recovery checkpoint

- Objective is to finish the production G01–H01–room path and verify each communications milestone without flashing boards.
- Git root is `ELEC520NEW/ELEC520`, branch `ELEC520-rebuild`, HEAD and clean baseline `ce5ee498c690ae17e7e9693ba7af837f155522a5`. The previous Codex chat was idle and Git reported one worktree. No separate worker checkout was found.
- `../ELEC520-rebuild-recovery-ce5ee498.zip` contains byte-verified copies of the 48 modified and untracked source, configuration and documentation files, plus their Git status. It excludes ignored files and build products. SHA-256 `E2FA64AA092DFC54E3D9222EF9671C302C62EEABB6C2FADB7B177D33BCDB1FA5`. Recover by extracting `source/` over a fresh checkout of the recorded baseline.
- Recovery resolved two H01 regression fixture defects, duplicate roster MACs and an open SQLite handle during Windows cleanup. The first outside-sandbox Arduino build found an Mbed TLS C/C++ linkage mismatch. The header now uses the library's C linkage. A retry that shared a build directory with another PlatformIO invocation lost intermediate files. Subsequent builds use one invocation per output directory.

## Completed engineering milestones

| Milestone | Implemented | Virtual evidence |
|---|---|---|
| G01 and H01 | Independent Arduino G01 bridge and signed M15 status, telemetry, admission, policy, history and commands. Legacy ESP-IDF G01 remains at its original source. | Production H01 callbacks validate framing, authentication, boot and sequence, including replay and unsigned input. Original G01 owner host test passed. |
| Admission and ESP-NOW | Provisioned encrypted pairs, pair-authenticated LoRa admission requests, H01 challenge/proof/grant, three-strike block, persistent G01 trust and receiver membership checks. | H01 tests cover opt-out, spoofed or replayed records, multiple proof retries, three distinct attributable failures, persisted block and operator clearance. |
| Rooms and commands | N03 sends sensor values to G01 and directly to admitted WROOMs. N01/N02 report local LED and commanded window. Signed binary light commands check ownership, range, boot, version and TTL. Servo output remains inhibited. | H01 sees signed N03 values and binds production LED results to the owner. C++ tests exercise the production owner validator, deadline wrap, stale version, range, wrong destination and disabled remote window. |
| Outages | RAM history, H01 SQLite acknowledgement, direct authorised traffic, N03 backup announcement, authenticated G01 return, limited LoRa telemetry to the known G01 boot. | Production C++/Python tests cover wire encoding, ring overflow, durable commit/retry/conflict and history isolation. Separate virtual outage models cover failover, radio loss and duplicate delivery. |

Modified areas are `firmware/include`, `firmware/src`, `firmware/platformio.md`, H01 `python` and the binary LED control step in its existing dashboard, the room control component, protocol/unit tests and rebuild documents. The worktree also contains the original interrupted source and test contributions from the checkpoint. No generated firmware images or provisioning material are tracked.

## Build and regression evidence

- Arduino 3.3.8, ESP-IDF libraries 5.5.4, pioarduino 55.03.38-1. Run from the Git root with the installed Python, `PYTHONPATH=build-pio/python`, `PLATFORMIO_CORE_DIR=build-pio/arduino3`, and a space-free absolute `PLATFORMIO_BUILD_DIR`. Use `python -B -m platformio run -d firmware -j 8`. The Windows sandbox rejected the installed cross-compilers and Zig cache operations. Successful builds used the existing tools outside it. No dependency reinstall.
- Final Arduino build passed all four targets on the latest firmware source. Link-time static RAM / flash in bytes were `g01` 46,700 / 986,396, `n01` and `n02` 64,920 / 989,204 each, and `n03` 60,828 / 1,042,516. The local build log is `build-pio/recovery-verified.log`.
- `python -B -m unittest discover -s tests/protocol` passed 22 tests. `python -B tests/protocol/test_vectors.py` passed. Eight compiled C++ host suites passed. Exact host commands are in the [handover](REBUILD_HANDOVER.md) and the [history](../tests/unit/test_room_history.md) and [G01 self-test](../tests/unit/test_g01_selftest.md) notes. This host lacks `idf.py` for a full legacy G01 ESP-IDF image build.

## Outstanding and exact next task

Physical verification is outstanding for all paths. No boards were flashed in this session. NVS pin assignments, keys and LoRa enablement are per-installation inputs. G01 and room failover consume cached membership during a partition and reconcile only when authenticated G01 updates reach the affected rooms. Essential LoRa upload requires an already established G01 boot. History survives network outages while powered and reports raw gaps through its sequence stream; extended gap summaries and long-running uptime rollover remain follow-up work. Verify real UART/RF delivery, timing, power and peak free memory on the bench.

Bench preparation detected `UNO Q - Jeff` on COM3 and no USB enumeration for either XIAO. The archived G01 radio CS/RESET pins collide with the UART. No H01 runtime or ESP NVS provisioning was verified. The [bench sequence](REBUILD_HANDOVER.md#bench-sequence) records the proposed spare pins, provisioning checks and pass evidence. The next task is to connect and label both XIAOs, trace the actual wiring and confirm the private settings before the legacy UART self-test and the production LoRa/ESP-NOW run.
