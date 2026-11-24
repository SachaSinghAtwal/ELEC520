# M13 - Journal (`components/journal`)

**Owner**: Member 2  
**Targets**: All active sensing/actuating ESPs (`Z01`, `Z02`, `S01`, `H01`, `P01`, `G01`, `N01`).  
**Source**: `components/journal/include/home/journal.hpp`, `components/journal/src/journal.cpp`, `components/journal/CMakeLists.txt`.

## On-Flash Layout & Retention Arithmetic

Default layout uses **36 x 4 KiB sectors (144 KiB)** via `IJournalStorage` (`EspPartitionStorage` on ESP-IDF `journal` partition; `InMemoryFlashStorage` on host):
- **Sectors 0–1 (8 KiB)**: Dual-slot `BootCounter` (`magic="BOOT" | gen[u64] | boot_id[u64] | crc32c[u32]`), incremented and verified committed **before** returning `activeBoot()`. Fails closed (`Status::Unavailable` -> `STORAGE_FAULT`) if storage fails.
- **Sectors 2–3 (8 KiB)**: Dual-slot `DurableSettings` (`magic="SETT" | gen[u64] | config_version[u32] | flags[u32] | crc32c[u32]`), isolated from telemetry ring wrap.
- **Sectors 4–35 (128 KiB ring)**:
  - **Event reserve sub-ring (12 sectors = 48 KiB)**: `11` usable sectors x `25` max-size (162 B) slots = **275 >= 256 reserved event slots**.
  - **Telemetry sub-ring (20 sectors = 80 KiB)**: `19` usable sectors x `25` max-size (162 B) slots = **475 >= 360 telemetry records** (79 minutes at 10 s worst-case 128 B cap).
- **Entry frame (34 B overhead + `<=128 B` payload = `<=162 B`)**:
  `version(1) | kind(1) | payload_len(2) | node(2) | boot(8) | seq(4) | mono_ms(8) | payload(len) | crc32c(4) | commit_marker(4 = 0xC0FFEE5A)`.
  The commit marker is written **last** so a power cut anywhere during an entry write leaves either a missing marker or invalid CRC32C, cleanly discarded by `scan()`.

## Public Operations, Safety & Fault Handling

- **`append()` (Control-task safe)**: Copies record into a bounded 32-entry RAM queue without touching flash. Rejects `size > 128` (`Status::Invalid`, increments `rejectedOversize`) rather than truncating.
- **`service(nowMs)` (Persistence task)**: Flushes `Durability::Immediate` events immediately and batches `Durability::Ordinary` telemetry at least once every `5000 ms` (**disclosed limitation**: abrupt power loss can drop up to `5 s` of uncommitted ordinary telemetry). Evicts oldest telemetry sectors first on overflow (`telemetryEvictedUnacked` exact counter), never touching the 256-event reserve.
- **`scan()` & `nextPending()`**: Discards torn/corrupt tail entries, recovers committed records marked `isHistorical = true` for `boot < activeBoot` so live events and historical replay stay separate, and **never** replays historical actuation (REQ11).
- **`commitAck()`**: Accepts **only** `fromDatabaseCommit == true` acknowledgements (bridge/MAC receipts are rejected). Supports explicit `RecordId`s or contiguous sequence range + gap list; refuses to advance across missing intermediate records.
- **Wear estimate**: `estimatedWearHours()` computes remaining endurance from `sectorsErased` against 10,000-cycle NOR flash ratings.
- **Partition requirement**: Add `journal, data, 0x40, , 0x24000` (144 KiB = 36 x 4 KiB sectors) in target `partitions.csv`.

