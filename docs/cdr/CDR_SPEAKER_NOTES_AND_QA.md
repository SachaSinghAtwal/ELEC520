# ELEC520 Week 8 Critical Design Review (CDR) — 5-Minute Script, Cue Sheet & Q&A

**Hard Time Cap**: **5:00 max** (Assessment Brief p. 5: *"Presentations must be 5 minutes at most"*, followed by Q&A).  
**Target Run Time**: **4:50** (10-second buffer before cutoff).  
**Team Allocation**: 5 Members — update `[Name]` placeholders on Slide 1 and in speaker handoffs before presenting.

---

## Presenter Hand-Off Schedule (Suggested Multi-Speaker Flow)

| Time | Slide | Speaker | Focus | Target Elapsed |
| --- | --- | --- | --- | --- |
| `0:00–0:20` | **Slide 1 — Title & System Snapshot** | `[Member 1 / Lead]` | Project scope, 5+ families, 4 interaction modes, team roster | `0:20` |
| `0:20–0:50` | **Slide 2 — Motivation & Design Pillars** | `[Member 1]` | Why distributed vs centralized + `REQ01`–`REQ15` pillars | `0:30` |
| `0:50–1:25` | **Slide 3 — System Architecture & Data Paths** | `[Member 1]` | Primary, independent S3 backup, radios, Nanos, LAN media isolation | `0:35` |
| `1:25–2:05` | **Slide 4 — Team Roles, Ownership & Repo Status** | `[Member 5 / All]` | 5-member responsibility split, cross-review rules, live repo artifacts | `0:40` |
| `2:05–2:40` | **Slide 5 — Comms & Hardware Fleet (M1 & M4)** | `[Member 1 -> Member 4]` | Dual-radio `COMMS/` stack + 13-board electrical/pin-freeze discipline | `0:35` |
| `2:40–3:20` | **Slide 6 — Security, Commands & Persistence (M2)** | `[Member 2]` | M05 3-flight handshake & AES-GCM, M12 dedupe/cache, M13 128 KiB ring, M14/M27/N01 | `0:40` |
| `3:20–3:55` | **Slide 7 — Autonomous Zones, Backup & Modes (M3 & M5)** | `[Member 3 -> Member 5]` | Room A/B priority & dwell FSM + A01/UI01 `/api/v1` failover + 4 interaction modes | `0:35` |
| `3:55–4:15` | **Slide 8 — Fault Tolerance & Graceful Degradation** | `[Member 3]` | Proof under `UNO Q off`, `G01 off`, radio loss, sensor loss, and power cut | `0:20` |
| `4:15–4:35` | **Slide 9 — CDR Verification Scorecard** | `[Member 2]` | Honest split: 5,924+ C++ / 145 Node host checks PASS vs `NOT_RUN` lab hardware | `0:20` |
| `4:35–4:50` | **Slide 10 — Open Gates, Risks & Weeks 9–12 Plan** | `[Member 5 / Lead]` | Pin/S3/Ofcom blockers + G0–G6 sprint to Week 12 showcase & 16-page report | `0:15` |

*(If a single presenter or fewer members present in Week 8, keep exact slide timestamps and verbally announce each Member's owned work package.)*

---

## Word-for-Word Timed Script

### Slide 1 — Title & System Snapshot (`0:00–0:20`)
> Good morning. For ELEC520, our five-person team is building a distributed, fault-tolerant smart home across five distinct controller architectures — ESP32-C6, ESP32-WROOM-32, ESP32-S3, Arduino UNO Q, and Arduino Nanos, with Jetson Orin Nano staged optionally. By Week 8, our interfaces, communications stack, security layer, hardware pin freeze registers, and room automation prototype are architecture-complete and backed by host verification.

### Slide 2 — Motivation & Design Philosophy (`0:20–0:50`)
> A single centralized hub creates a single point of failure and bottlenecks real-time room I/O. Instead, we partition compute across microcontrollers matched to each job — sub-100 millisecond local room control on WROOM-32, low-power radios on ESP32-C6, and high-level UI/database persistence on the 4 GB UNO Q. Four engineering rules govern every module: autonomous rooms that never wait on Wi-Fi or servers, dual-path radio and API failover, zero-trust end-to-end encryption, and strict fail-closed hardware gates until every pin is bench-verified.

### Slide 3 — Layered System Architecture (`0:50–1:25`)
> At the top, phones, physical panel controls, IR/keypad inputs, and optional voice all feed identical REST `/api/v1` semantics. Primary control flows from a phone to the UNO Q (`A01`), over serial (`M15`) to the C6 gateway `G01`, then via encrypted ESP-NOW or 433 MHz LoRa fallback to Room A (`Z01`), Room B (`Z02`), intrusion (`S01`), or gas (`H01`). Crucially, if `A01` or `G01` fails, clients automatically fail over to the ESP32-S3 (`UI01`) wired to `P01`, which owns its own independent supply and radio path. Camera video stays strictly on Wi-Fi LAN — never over LoRa.

### Slide 4 — Team Roles, Ownership & Current Repo Status (`1:25–2:05`)
> Every shared module has a single owner and a three-way review gate: Member 1 checks interfaces, Member 2 checks auth and persistence, and Member 4 checks electrical wiring.
> - **Member 1** owns common types (`M01`), protocol codecs (`M02`), ESP-NOW (`M03`), LoRa (`M04`), the `Communications` router (`M06`), serial link (`M15`), HAL (`M28`), and `G01`/`R01` — the `COMMS/` C++ IDF package is already delivered in the repository.
> - **Member 2** owns security (`M05`), command idempotency (`M12`), flash journal (`M13`), capability discovery (`M14`), provisioning (`M27`), and onboarding target `N01` — all six modules are implemented and host-tested today.
> - **Member 3** owns LED (`M07`), servos (`M08`), environment (`M09`), zone logic (`M11`), time rules (`M19`), and `Z01`/`Z02`, with working Arduino sensor/servo code already committed.
> - **Member 4** owns electrical/pin freeze, inputs (`M10`), alarm (`M16`), presence (`M17`), gas (`M18`), Nanos (`N11`/`N12`), `S01`/`H01`/`P01`, plus `UI01`/`CAM02` capture — with candidate pin registers and 11 board PDFs in `PINS/`.
> - **Member 5** owns UNO Q admin service (`M21`), web client (`M23`), USB OV camera (`M29`), voice (`M25`), Android (`M26`), and the evidence index across `A01`.

### Slide 5 — Communications & Hardware Fleet: Members 1 & 4 (`2:05–2:40`)
> In `COMMS/`, Member 1 enforces a strict 200-byte radio frame cap (148-byte application payload), bounded 8-entry queues, and per-peer link probes. Three missed ESP-NOW probes trigger failover to `RadioLib 7.8.1` SX1278 LoRa under a persistent airtime ledger. Crucially, MAC delivery callbacks never report application `APPLIED`.
> On hardware, Member 4 coordinates five MCU families safely: unidirectional or bidirectional level shifters between 5 V Classic Nanos and 3.3 V ESP inputs, dedicated fused 5 V servo rails isolated from ESP 3.3 V regulators, and mandatory `CANDIDATE - NOT WIRED` / `hardware_enable = false` locks until scope/continuity checks finish.

### Slide 6 — Security, Commands & Persistence: Member 2 Deep Dive (`2:40–3:20`)
> Member 2 eliminates trusted relays: bridges `G01`, `P01`, and optional `R01` forward ciphertext opaquely without holding endpoint keys.
> - **M05**: 32-byte pairwise CSPRNG pre-shared keys drive a 3-flight handshake (`0x81..0x83`) with a 146-byte canonical transcript hash, RFC 5869 HKDF directional keys and prefixes, AES-256-GCM over a 28-byte AAD header, and a 64-frame replay window committed strictly post-AEAD — plus UNO Q policy updates (`0x91..0x93`) enforcing a `30 s` quarantine/lease.
> - **M12**: Decodes 50 B commands and 46 B results, validates ACLs *before* checking the 64-entry / 60-second dedupe cache, and checks SHA-256 payload digests so cross-backend retries from `A01` and `UI01` never double-actuate.
> - **M13, M14 & M27**: A 128 KiB NOR-flash ring separates 12 reserved event sectors (>=256 events) from 20 telemetry sectors (>=360 records) using CRC32C plus trailing commit marker `0xC0FFEE5A`, releasing records only on database commit ACKs; M14 bounds UTF-8 JSON to `2048 B` and forces unknown kinds read-only; and `N01` starts quarantined with unverified pins `null`.

### Slide 7 — Autonomous Zones, Backup API & 4 Interaction Modes: Members 3 & 5 (`3:20–3:55`)
> Member 3 enforces strict actuator priority on `Z01` and `Z02`: hardware/software Stop beats a 10-minute local manual lease, which beats authenticated remote leases, which beats comfort rules (>26 C or >65% RH for 10 s to open; <24 C and <60% RH for 30 s to close). Stale sensors inhibit automatic motion immediately, and we are migrating the Arduino prototype into IDF `M07`–`M11`/`M19`.
> Member 5 and Member 4 pair UNO Q (`M21`) with `UI01` (`M22`): clients poll `/health` every 3 s and switch after 3 failures within a 12 s p95 target, keeping `UI01` camera capture disabled by default so two HTTPS clients are never starved. Together this delivers four complementary interaction modes: phone web dashboard, P01 physical panel, N12 IR/keypad, and optional Jetson voice.

### Slide 8 — Fault Tolerance & Graceful Degradation (`3:55–4:15`)
> Our architecture guarantees single faults stay localized. If UNO Q or G01 goes offline, paired phones shift to UI01/P01 while rooms keep autonomous control and buffer history to flash. If ESP-NOW drops, LoRa carries bounded commands. If both radios or sensors fail, local physical stops and calibrated limits continue running without replays on reboot.

### Slide 9 — CDR Verification Evidence: Executed vs NOT_RUN (`4:15–4:35`)
> Because this is Week 8 CDR, we report software verification honestly versus pending lab hardware tests. On host using Node OpenSSL and Zig C++17 (`-fno-exceptions -fno-rtti`), we pass 29 cross-language golden vectors, 116 static/contract checks, 250 M05-with-COMMS integration checks, 164 M12 command checks, 5,456 M13 flash torn-write checks, 54 M14 discovery checks, and a zero-warning N01 build. Physical bench runs — ESP-IDF target flashing, Python `pytest`, servo oscilloscope timing (`A15`), rail droop (`A16`), RF range, and 8-hour soak (`A23`) — remain explicitly `NOT_RUN` for Weeks 9–11.

### Slide 10 — Open Gates, Risks & Weeks 9–12 Plan (`4:35–4:50`)
> Three risks dominate Weeks 9–11: `UI01` S3 pin conflicts between camera, PSRAM, and UART plus `P01`'s dual-UART budget; migrating `Z01`/`Z02` off Arduino into IDF while keeping secrets out of Git; and measuring real UK Ofcom IR-2030 LoRa airtime alongside servo rail droop. Next week we execute Gates `G0`–`G2` (verified pins and single-room bench), then `G3`–`G6` (dual-radio RF failover, flash power-cuts, `A01`/`UI01` failover, and 8-hour soak) ahead of the 15 December Showcase. Thank you — we welcome your questions.

---

## Anticipated CDR Q&A Crib Sheet

| Question | Crisp Answer & Owner |
| --- | --- |
| *"Why ESP-IDF C++17 instead of keeping Arduino on everything?"* | (`M1`/`M2`) Deterministic task separation (`Communications`, security, flash journal on separate tasks without blocking local 20 ms loops), deterministic `-fno-exceptions -fno-rtti` static memory budgets, native ESP-NOW LR/encryption APIs, and reproducible SDK pinning at `v5.2.3`. (`Arduino Sensor Code/` is our Week 7–8 prototyping baseline for Member 3 logic validation.) |
| *"Why does M05 use pairwise PSKs instead of a single AES key or TLS everywhere?"* | (`M2`) Single master key compromise breaks every room and lets bridges (`G01`/`P01`) forge commands. Full TLS/ECC on every hop exceeds ESP-NOW/LoRa 200 B frames. Pairwise 32 B PSKs + 3-flight explicit confirmation + HKDF directional nonces fit inside <=192 B frames and isolate every endpoint pair. Threat limits (no PFS without X25519; offline lease expiry <=30 s) are explicitly disclosed. |
| *"What happens if UNO Q and UI01 both receive the same user command retry?"* | (`M2`/`M5`) Both carry the same 16-byte random `CommandId` and deterministic payload fields (`expected_boot`, `expected_version`). M12 hashes the 50 B payload with SHA-256 and caches the result for 64 entries / >=60 s: identical retries return the saved `APPLIED` result (`applyCalls == 1`), conflicting payloads return `INVALID_MESSAGE`, and stale `StateVersion` returns `REJECTED_STALE`. |
| *"How do you know `UI01` S3 + `P01` won't fail due to pin exhaustion?"* | (`M4`/`M1`) Marked explicitly as an active `HOLD`/risk gate on Slide 10 and Addendum S-13: if exact S3 PCB camera/PSRAM reserves leave no clean 3.3 V UART pair for `UI01 <-> P01`, or `P01` lacks two hardware UARTs alongside LoRa SPI, architecture rules require dropping Nano `N12` TX or selecting a verified board alternative rather than sharing TX lines or guessing GPIOs. |
| *"What is actually tested right now vs mocked?"* | (`M2`/`M1`) Logic, wire codecs, OpenSSL/CNG cryptography, `router.cpp` + `M05` dual-radio failover loopback, and 73-phase flash power-cut simulation (`InMemoryFlashStorage`) ran and passed (`5,924` C++ + `145` Node assertions). ESP-IDF flashing, RF airtime, servo rail scope captures, and A01/UI01 HTTP integration remain `NOT_RUN` and scheduled in Weeks 9–11. |

