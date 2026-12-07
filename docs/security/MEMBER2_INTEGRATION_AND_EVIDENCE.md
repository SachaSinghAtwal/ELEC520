# ELEC520 Member 2 — Integration Guide, Verification Evidence, Report & Viva Notes

**Work Package**: Member 2 (Security & Persistence: M05, M12, M13, M14, M27, Target N01)  
**Toolchain / SDK Contract**: ESP-IDF v5.2.3 (`gnu++17` / `c++17`, `-fno-exceptions -fno-rtti`, no heap STL on MCU hot paths)  
**Untouched Peer Packages**: `COMMS/` (Member 1), `PINS/` (Member 4), `Arduino Sensor Code/` (Members 3/4) — zero files modified.

---

## 1. Consumer Integration Guide (`COMMS/` + Node `main.cpp`)

### 1.1 CMake Build Wiring
Every ESP-IDF target integrating Member 2 modules includes [`security.cmake`](../../security.cmake) **before** `include($ENV{IDF_PATH}/tools/cmake/project.cmake)` (see [`targets/N01/CMakeLists.txt`](../../targets/N01/CMakeLists.txt)):

```cmake
cmake_minimum_required(VERSION 3.20)
include("${CMAKE_CURRENT_LIST_DIR}/../../security.cmake")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(<target_name>)
idf_build_set_property(CXX_COMPILE_OPTIONS "-std=gnu++17" APPEND)
```

`security.cmake` includes `COMMS/comms.cmake` and appends `components/security`, `components/commands`, `components/journal`, and `components/discovery` to `COMPONENT_DIRS`.

### 1.2 Partition Table Requirement (M13 `journal` Partition)
`home::journal::EspPartitionStorage("journal")` expects a raw non-encrypted/encrypted flash data partition sized cleanly for 4 KiB NOR-flash sectors (see [`targets/N01/partitions.csv`](../../targets/N01/partitions.csv)):
- Default layout (`JournalConfig`): 2 `BootCounter` sectors + 2 `DurableSettings` sectors + 32 ring sectors (`128 KiB`, partitioned internally into 12 event sectors + 20 telemetry sectors) = **36 sectors = `144 KiB` (`0x24000`)**.
- Ensure `bootSectorA/B` and `settingsSectorA/B` sit strictly below `ringStartSector`.

### 1.3 Security & Router Composition (`LocalSecurityBundle` / `main.cpp`)
1. Copy [`components/security/config/security_integration.template.hpp`](../../components/security/config/security_integration.template.hpp) to untracked `COMMS/config/local/home_security_integration.hpp` (ignored by [`.gitignore`](../../.gitignore)) and load provisioned PSKs/fingerprints from NVS — **never commit secrets or bypass stubs**.
2. Bring up **M13 (`JournalService`) first** on the persistence/storage owner to obtain the monotonic `BootId` (`sJournal.activeBoot()`) before initializing `SecuritySessionManager` or `CommandService`. Fail closed (`0` is rejected everywhere) if persistent boot increment fails.
3. Instantiate M05 + Member 1 adapters (`LocalSecurityBundle`):
   - `SecuritySessionManager` (`sessionMgr`) with `MbedTlsCrypto` (`#ifdef ESP_PLATFORM`) or `BcryptCrypto` (Windows host tests) / `OpenSslCrypto` (POSIX host/gateway builds with `HOME_SECURITY_USE_OPENSSL`).
   - `M05SecureChannel` (`ISecureChannel`), `M05LoRaPeerResolver` (`ILoRaPeerResolver`), `M05PolicyVerifier` (`IPolicyVerifier`), `NetworkPolicy` (`IAdmissionPolicy`, starting quarantined), `PolicySecureChannel`, and `M05SecurityControlPlane` (`ISecurityControlPlane`).
4. Wire into Member 1's `home::Communications`:
   - Configure `CommsConfig` with `Profile::Integrated`, `heartbeat = false` (Contract CCR-02), and `requireAuthority = true` on non-hub nodes unless explicitly configured otherwise.
   - Pass `{clock, primaryTransport, fallbackTransport, policyChannel, diag, &policy}` via `Dependencies`.
5. **Owner-Task Tick & Queue-Drain Discipline** (see [`targets/N01/main/main.cpp`](../../targets/N01/main/main.cpp)):
   - Call `comms.tick()` -> `controlPlane.tick(comms)`.
   - **Always drain `comms.pollDeliveryResult(dr)`** on every tick! `COMMS/components/router/src/router.cpp` bounds `pending + results` to `kQueueSize = 8` (and reserves 2 slots for control frames at `count >= 6` when `requireAuthority = true`); leaving delivery results undrained will return `Status::Full` on subsequent `enqueue()` calls.
   - Use `controlPlane.pollAppReceived(comms, rx)` rather than bypassing `controlPlane` so any application frames popped during `controlPlane.tick()` are preserved in `deferredApp_` (`kQueueSize` capacity) instead of discarded.
   - Drive `cmdSvc.executePending(now)`, `disc.tick(now)`, and `journal.service(now)` on their owning tasks without blocking local actuator safety on radio availability.

*(For Member 1 protocol alignment notes — CCR-01 through CCR-04 — see [`DEPENDENCY_CHECKLIST_AND_CONTRACT_GAPS.md`](DEPENDENCY_CHECKLIST_AND_CONTRACT_GAPS.md).)*

---

## 2. Build & Verification Commands

### 2.1 Node.js OpenSSL Cross-Language Vector & Static Contract Checks
```powershell
node tests/protocol/verify_vectors.mjs
node tests/protocol/verify_all_contracts.mjs
```

### 2.2 Host C++17 Unit Tests & N01 Compile Check (Windows + Zig 0.13.0 + CNG `bcrypt.lib`)
Set `$env:ZIG_EXE` if `zig` is not on `PATH` (`tools/host_build.ps1` compiles with `-std=c++17 -Wall -Wextra -fno-exceptions -fno-rtti -DHOME_SECURITY_USE_BCRYPT`):

```powershell
powershell -NoProfile -File tools\host_build.ps1 -Test tests\unit\test_crypto_backend.cpp -Extra components\security\src\crypto_hkdf.cpp,components\security\src\crypto_bcrypt.cpp
powershell -NoProfile -File tools\host_build.ps1 -Test tests\unit\test_m05_security.cpp -Extra components\security\src\security.cpp,components\security\src\comms_security_adapter.cpp,components\security\src\crypto_hkdf.cpp,components\security\src\crypto_bcrypt.cpp,COMMS\components\router\src\router.cpp,COMMS\components\security_policy\src\security_policy.cpp,COMMS\components\security_policy\src\security_rollout.cpp,COMMS\components\protocol\src\protocol.cpp
powershell -NoProfile -File tools\host_build.ps1 -Test tests\unit\test_m12_commands.cpp -Extra components\commands\src\commands.cpp,components\security\src\crypto_hkdf.cpp,components\security\src\crypto_bcrypt.cpp
powershell -NoProfile -File tools\host_build.ps1 -Test tests\unit\test_m13_journal.cpp -Extra components\journal\src\journal.cpp,COMMS\components\serial_link\src\serial_link.cpp,COMMS\components\protocol\src\protocol.cpp
powershell -NoProfile -File tools\host_build.ps1 -Test tests\unit\test_m14_discovery.cpp -Extra components\discovery\src\discovery.cpp,components\security\src\crypto_hkdf.cpp,components\security\src\crypto_bcrypt.cpp
```

### 2.3 Target ESP-IDF v5.2.3 & Python 3 Commands (Not Available in Current Host Environment)
```bash
# ESP-IDF v5.2.3 target firmware build for N01 onboarding demo
idf.py -C targets/N01 set-target esp32c6
idf.py -C targets/N01 build

# Python 3 vector cross-checks and M27 provisioning CLI
pytest -q tests/protocol/test_vectors.py
python3 tools/provision/provision.py validate --manifest tools/provision/examples/fleet_manifest.example.json --board targets/N01/board.json --node targets/N01/node.json
python3 tools/provision/provision.py provision --manifest tools/provision/examples/fleet_manifest.example.json --out-dir secrets_local
```

---

## 3. Acceptance Evidence Ledger (A05–A11)

> [!IMPORTANT]
> Only checks executed cleanly in the local environment after the final code edits are marked **EXECUTED (PASS)**. Target cross-builds, Python `pytest`, and physical RF/hardware bench runs are explicitly recorded as **NOT_RUN** pending lab toolchain & hardware bring-up.

| Acceptance ID | Module(s) | Scope Covered | Host / Static Verification | Exact Command & Observed Result | Target / Hardware Bench Status |
| --- | --- | --- | --- | --- | --- |
| **A05 / A06** | **M05 (`components/security/`, `COMMS/` adapters)** | RFC 5869 HKDF-SHA256, AES-256-GCM, 3-flight handshake with explicit key confirmation, golden byte-exact vectors (handshake, cmd/result, `0x91..0x93`), wrong-PSK rejection, 64-frame replay & post-auth commit, tampering, reboot/stale boot, simultaneous initiation tie-break, RNG fail-closed, counter exhaustion, rate limiting, timeout/retransmit, ACL tuple/revision updates, end-to-end `Communications` + `NetworkPolicy` + ESP-NOW->LoRa failover + quarantine revocation | **EXECUTED (PASS)** | `node tests/protocol/verify_vectors.mjs` -> `PASS 29 vector checks (Node v26.13.0 OpenSSL)`; `test_crypto_backend.cpp` -> `crypto backend: PASS`; `test_m05_security.cpp` -> `PASS 250 checks (test_m05_security)` | **NOT_RUN**: ESP-IDF v5.2.3 `MbedTlsCrypto` build, `pytest` `m05_security.py`, and over-the-air ESP-NOW/LoRa packet-sniffer bench capture |
| **A07** | **M12 (`components/commands/`)** | 50 B `Command` / 46 B `CommandResult` big-endian Contract v1 codecs, auth-before-cache gating, ACL/boot/stale-version/deadline/`maxLeaseMs` validation, local manual lease inhibit, SHA-256 semantic payload deduplication across backends (`A01`/`UI01`), reserve-before-accept concurrency, 64-entry / >=60 s retention cache, atomic owner-task execution | **EXECUTED (PASS)** | `test_m12_commands.cpp` -> `PASS 164 checks (test_m12_commands)` | **NOT_RUN**: On-device actuator ISR/owner-task timing & power-loss latency check |
| **A08** | **M13 (`components/journal/`)** | Monotonic dual-slot `BootCounter`, isolated dual-slot `DurableSettings`, 128 KiB NOR-flash append-only ring (12 event + 20 telemetry sectors = >=256 events / >=360 telemetry retained cleanly across wrap), <=5 s ordinary flush vs immediate event commit, CRC32C + `0xC0FFEE5A` commit-marker torn-write/torn-erase recovery, no actuation replay on boot, DB-commit-only `commitAck()`, wear/erase tracking | **EXECUTED (PASS)** via `InMemoryFlashStorage` fault injection | `test_m13_journal.cpp` -> `PASS 5456 checks (test_m13_journal)` | **NOT_RUN**: Real ESP32 SPI flash `EspPartitionStorage` power-cut & endurance cycle test |
| **A09** | **M14 (`components/discovery/`)** | Strict non-allocating UTF-8 JSON parser/validator (`<=2048 B`, `<=16` resources, `label<=48 B`, `description<=96 B`), rejection of control/script chars & forbidden policy/secret fields, <=19 fragments with global pool=2, 5 s primary / 30 s fallback reassembly timeouts, conflict/digest abort, explicit registry SHA-256 approval gate, missing/new capability flags, unknown kind forced read-only with 0 actions, independent `providerHealth()` | **EXECUTED (PASS)** | `test_m14_discovery.cpp` -> `PASS 54 checks (test_m14_discovery)` | **NOT_RUN**: Live multi-node fragmented descriptor exchange over ESP-NOW / LoRa with A01 registry UI |
| **A10 / A11** | **M27 (`tools/provision/`) & N01 (`targets/N01/`)** | Schema + static pin/ACL conflict validation, `hardware_enable=false` / `verified=false` / `null` unverified pins, `partitions.csv` (`0x24000` `journal`), N01 thin composition root `<=200` non-comment lines with all 3 resources (`393217..393219`), no exceptions/RTTI/heap STL in firmware, unmodified peer folders, N01 host C++17 compile check | **EXECUTED (PASS)** static & N01 host object compile | `node tests/protocol/verify_all_contracts.mjs` -> `PASS 116 contract/static checks (verify_all_contracts.mjs)`; N01 host `zig c++ -c` object check -> `exit 0` (0 errors, 0 warnings) | **NOT_RUN**: `pytest -q tests/protocol/test_vectors.py` & `provision.py` runtime execution (Python 3 absent), `idf.py build`, physical N01 ESP32-C6 Super Mini flash & serial provisioning bench test |

---

## 4. Coursework Report (30%) & Lab / Viva Guide (40%)

### 4.1 Suggested Mapping into the 16-Page Formal Report
- **System Security Architecture & Trust Boundaries**: Pairwise PSK model vs link-layer PMK/LMK; isolation of bridges (`G01`/`P01`/`R01`); UNO Q (`A01`) authority separation from Member 1's `Communications` router via `ISecureChannel`, `IAdmissionPolicy`, `ILoRaPeerResolver`, and `ISecurityControlPlane`.
- **M05 Cryptographic Design & Protocol State Machine**: 3-flight explicit-confirmation handshake (`0x81..0x83`), 146-byte transcript hash as HKDF salt, directional key/prefix separation `(K_i2r, P_i2r)` / `(K_r2i, P_r2i)`, AAD binding over the 28-byte header, 64-frame replay window committed strictly post-AEAD, and UNO Q policy control frames (`0x91..0x93`).
- **Command Integrity & Persistence (M12 + M13)**: End-to-end replay immunity (M05 transport sequence + M12 `CommandId` semantic deduplication + monotonic `BootId`), local-lease safety inhibit, and dual-partition NOR-flash ring preventing telemetry floods from evicting reserved safety events.
- **Discovery Quarantine & Provisioning Safety (M14 + M27 + N01)**: Capability JSON as data-not-policy (`actions_mask = 0` on unknown kinds, explicit SHA-256 operator approval), and fail-closed N01 board configuration gating GPIO actuation until physical pin verification.
- **Verification & Honest Limitations**: Cite the exact executed host C++17 (`5,924` combined assertion checks across M05/M12/M13/M14 plus `test_crypto_backend` and `145` Node/OpenSSL vector & static checks across all suites) alongside the explicit **NOT_RUN** hardware/Python scope.

### 4.2 Core Viva / Q&A Defense Points
1. *Why pairwise PSKs instead of a single fleet AES key?* Compromise of one field node or bridge never decrypts other pairs or impersonates authority frames to other nodes.
2. *What does v1 NOT protect against (threat-model honesty)?* Symmetric PSK v1 provides mutual authentication and session secrecy, **not** public-key Perfect Forward Secrecy (`X25519` omitted by Contract v1); physical JTAG/unencrypted-flash dumps, compromised endpoint firmware, broadband RF jamming, and wired bench serial buses (`N11->Z01`, `N12->P01`) are outside RF scope; offline revoked nodes fail closed when their bounded policy lease expires (`<= 30 s` default, `<= 600 s` ceiling).
3. *How can an authority node (`A01`) approve a local `NetworkPolicy` update (`A01 -> A01`) without allowing spoofed self-frames over RF?* `SecuritySessionManager::controlKey(local, local, ...)` derives a local-only self-authority key from `HKDF-SHA256("ELEC520-CTRL-SELF-V1", xor_of_peer_psks, ...)`, while `parseUntrustedSourceHint()` rejects `src == dst` and `inspect(..., expectedPeer)` guarantees `expectedPeer != keys_.local`, so an inbound RF packet can never invoke the self key.
4. *Why did `M05SecurityControlPlane` add `deferredApp_` + `pollDeliveryResult()` guidance?* Because `router.cpp` multiplexes `controlReceived_` and `sealedReceived_` into `pollReceived()`, and caps total queued outbound + completed delivery items at `kQueueSize = 8` (`requireAuthority` reserves 2 control slots at `count >= 6`).
5. *How does M13 guarantee 256 events survive arbitrary telemetry floods and power cuts?* The 128 KiB ring partitions 12 sectors (48 KiB -> `11 * 25 = 275 >= 256` max-size slots across reclaim margin) exclusively to events and 20 sectors (80 KiB -> `19 * 25 = 475 >= 360`) to telemetry; entries append a trailing CRC32C and `0xC0FFEE5A` commit marker written last so power cuts never resurrect corrupt records, and `scan()` never replays historical actuations.

---

## 5. ELEC520 AI Declaration (`Assisted Work`)

Per the ELEC520 coursework declaration categories, AI assistance for Member 2 deliverables falls under **Assisted Work**:

| Category | Role in This Work Package | Human Student Responsibility & Sign-Off |
| --- | --- | --- |
| **A2** | Structuring & drafting module specifications (`M05`..`M27`) and integration guide | Verify consistency with group interface agreements, report word/page limits, and Member 1/3/4 contracts |
| **A6** | C++17 MCU-safe (`-fno-exceptions -fno-rtti`, fixed-buffer) and Python reference implementation drafting | Code inspection, ESP-IDF `idf.py` compilation on local lab SDK, secret provisioning on local device flash |
| **A7** | Generation of Node/OpenSSL golden vectors (`session_vectors.json`), C++ host test suites, and contract verifiers | Execute `pytest` in Python environment and design physical bench/oscilloscope/RF validation scenarios |
| **A8** | Resolving host compiler diagnostics (`-Wall -Wextra`) and router/control-plane queue-drain interactions | Diagnose live hardware UART logs, brownout resets, and on-air ESP-NOW/LoRa link failures |
| **A9** | Schema consistency checking (`registry_schema.json`), byte-offset audits, and CCR logging against `COMMS/` | Authoritative hardware pin verification (`verified: true` in `board.json`), physical wiring safety check, and live viva demonstration |

