# ELEC520 Member 2 — Dependency Checklist & Contract Gaps

## 1. Dependency Checklist (Member 2 Scope)

| Dependency | Owner / Source | Location | Status | Notes |
| --- | --- | --- | --- | --- |
| M01 `common` types & bounded `Queue` | Member 1 | `COMMS/components/common/include/home/types.hpp` | Present | Reused without modification; missing Contract-v1 types added in `home/contract_v1_types.hpp` |
| M02 `protocol` endian helpers | Member 1 | `COMMS/components/protocol/include/home/protocol.hpp` | Present (diagnostic only) | Only `put16/32`, `get16/32` & diagnostic Ping/Echo exist; 64-bit/signed helpers + 50 B/46 B Command/Result codecs supplied by Member 2 pending M02 freeze |
| M28 `hal` interfaces (`IClock`, `ISecureChannel`, `IAdmissionPolicy`) | Member 1 | `COMMS/components/hal/include/home/hal.hpp`, `security_integration.hpp` | Present | Reused directly by M05/M12/M13/M14 |
| M06 `router` (`Communications`, `Profile::Integrated`) | Member 1 | `COMMS/components/router/include/home/router.hpp`, `src/router.cpp` | Present | Integrated via `M05SecureChannel` + `M05SecurityControlPlane` |
| M04 `lora` (`ILoRaPeerResolver`, `kFrameMax=200`) | Member 1 | `COMMS/components/lora/include/home/ra02.hpp` | Present | Integrated via `M05LoRaPeerResolver` |
| Policy & Rollout framework | Member 1 | `COMMS/components/security_policy/` | Present | Integrated via `M05PolicyVerifier`, `M05KeyProofVerifier`, `PolicySecureChannel` |
| M15 `serial_link` (`crc32c`, COBS) | Member 1 | `COMMS/components/serial_link/` | Present | Reused by M13 (`crc32c`) and M27 provisioning protocol |
| ESP-IDF v5.2.3 `mbedTLS` + `esp_random` + `nvs_flash` + `spi_flash` | Espressif SDK | Target build | Pinned (`v5.2.3`) | Used by `MbedTlsCrypto`, `NvsPolicyRevisionStore`, `EspPartitionStorage` (`#ifdef ESP_PLATFORM`) |
| Host C++17 toolchain (`Zig 0.13.0` / Windows CNG `bcrypt`) | Host test runner | `tools/host_build.ps1`, `crypto_bcrypt.cpp` | Verified on host | Compiles with `-std=c++17 -Wall -Wextra -fno-exceptions -fno-rtti` |
| OpenSSL / Node `node:crypto` & Python 3 `cryptography` | Host / A01 | `crypto_openssl.cpp`, `verify_vectors.mjs`, `m05_security.py` | Node verified; Python `NOT_RUN` | Node v26.13.0 OpenSSL verified; Python 3 not installed locally |

---

## 2. Contract Change Requests & Architectural Findings (For Member 1 Review)

Because `COMMS/` is Member 1-owned and untouched by this package, every discrepancy found between the v4 specification PDF and `COMMS/` is logged here rather than editing `COMMS/`:

1. **Contract Change Request CCR-01 — Contract v1 Types Missing from `COMMS/components/common/include/home/types.hpp`**
   - *Gap*: `COMMS`'s `types.hpp` defines `NodeId`, `MessageId`, `Millis`, `Status`, `Frame`, `kFrameMax=200`, `kPayloadMax=148`, but omits Contract v1's `BootId` (`uint64_t`), `ResourceId` (`uint32_t`), `StateVersion` (`uint32_t`), `CommandId` (`16 B`), `RecordId`, `MonoMs`, `ByteSpan`, `MutableByteSpan`, `MessageType` (`1..12`), `Action` (`1..5`), `WireStatus` (`0..12`), `Quality`, `TimestampQuality`, `Command`, `CommandResult`, `AuthContext`, `Durability`, and `Record`. Also note `home::Status` in `COMMS` is a C++ enum (`Ok, Empty, Invalid, ...`) different from the wire status table (`OK=0 .. INHIBITED=12`), which we keep distinct as `home::WireStatus`.
   - *Temporary location*: `components/security/include/home/contract_v1_types.hpp` (additive only; zero symbol collisions).

2. **Contract Change Request CCR-02 — `router.cpp` `inspectInbound()` ACK Consumption Rule**
   - *Observation*: In `COMMS/components/router/src/router.cpp` lines 118–130, when `inspectInbound()` returns `Status::Ok` with `acknowledgementFor != 0`, `Communications` completes the matching pending outbound message with `DeliveryEvidence::AuthenticatedAcknowledgement` AND executes `continue;`, meaning **the frame is NOT queued into `sealedReceived_` or `controlReceived_`**.
   - *Contract rule established*: `M05SecureChannel::inspectInbound()` **cryptographically authenticates** the frame first, sets `acknowledgementFor != 0` **only** on dedicated router-level authenticated ACKs (`MessageType::HEARTBEAT` with flag `kFlagRouterAck = 0x0004` and 4-byte `MessageId`), and leaves `COMMAND_RESULT`, `HISTORY_COMMIT_ACK`, handshake frames, and `POLICY_APPLIED_ACK` with `acknowledgementFor = 0` so application/control workers receive them via `pollReceived(ReceivedSealed&)`.

3. **Contract Change Request CCR-03 — `PolicyUpdate` 200-Byte Radio Frame Grant Limit**
   - *Observation*: `kFrameMax = 200`, `KeyFingerprint` = 32 B, HMAC-SHA256 = 32 B, fixed header = 42 B, and each grant = 38 B (`peer(2) + lease_ms(4) + fingerprint(32)`). At most `floor((200 - 42 - 32) / 38) = 3` grants fit in a single 200-byte radio frame (188 bytes total). `PolicyConfig` in `COMMS/security_policy.hpp` permits `kPeersMax = 6`.
   - *Impact*: Leaf nodes (`Z01`, `Z02`, `S01`, `H01`, `N01`) only need `{A01, UI01, P01}` (3 peers), so 3 grants fit in one frame. If a hub node ever requires 4–6 simultaneous grants in one signed update over radio, either `PolicyUpdate` fragmentation or per-peer grant updates will require a v2 contract update.

4. **Contract Change Request CCR-04 — Handshake Frames and `MessageId` / `router.cpp` Deduplication**
   - *Observation*: `router.cpp` enforces `kQueueSize = 8` (reserving 2 slots for `securityControl` when `requireAuthority = true`) and deduplicates by `{peer, info.id}` across the last 32 frames. Because `M05` computes `info.id` as a non-zero FNV-1a hash of the whole frame, distinct flights (`HS_INIT`, `HS_RESP`, `HS_CONFIRM`, `0x91`, `0x92`, `0x93`) receive distinct IDs, while `Communications` handles link-level retries automatically.

5. **ESP-IDF Kconfig Note — `CONFIG_MBEDTLS_HKDF_C`**
   - `crypto_hkdf.cpp` implements RFC 5869 directly over `ISecurityCrypto::hmacSha256` (`mbedtls_md_hmac(MBEDTLS_MD_SHA256)`), so builds succeed on all ESP-IDF v5.2.3 targets even if `CONFIG_MBEDTLS_HKDF_C` is unset in an external target's `sdkconfig`, while `targets/N01/sdkconfig.defaults` also enables it cleanly.

