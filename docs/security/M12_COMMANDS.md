# M12 - Commands (`components/commands`)

**Owner**: Member 2  
**Targets**: Actuator owners (`Z01`, `Z02`, `S01`, `H01`, `N01`) and API client-side adapters (`A01`, `UI01`).  
**Source**: `components/commands/include/home/commands.hpp`, `components/commands/src/commands.cpp`, `components/commands/CMakeLists.txt`.

## Wire Codecs (Contract v1)

- `encodeCommand` / `decodeCommand`: **exact 50 bytes**, unsigned big-endian except `value` (`int32_t` two's complement):
  `command_id[16] | resource_id[u32] | expected_boot[u64] | expected_version[u32] | action[u16: 1..5] | value[i32] | lease_ms[u32] | expires_at_owner_mono_ms[u64]`.
- `encodeCommandResult` / `decodeCommandResult`: **exact 46 bytes**:
  `command_id[16] | resource_id[u32] | boot[u64] | state_version[u32] | status[u16: 0..12] | applied_value[i32] | observed_owner_mono[u64]`.
- Decoders reject wrong lengths, zero `command_id`, zero `resource_id`, unknown `Action`, and unknown `WireStatus`.

## Public Operations, Semantics & Threading

- **Caller thread**: Single owning actuator/runtime task (never an ISR or Wi-Fi callback). `submit()` never actuates directly; actuation occurs only inside `executePending()` on the owner task.
- **Buffer lifetime**: All inputs (`Command`, `AuthContext`) are copied by value; no caller stack buffer is retained.
- **Deduplication & result cache**:
  - 64 fixed slots (`kResultCacheCapacity = 64`), minimum retention `60,000 ms`, maximum command TTL `10,000 ms`, maximum remote lease `600,000 ms`.
  - Computes SHA-256 over the canonical 50-byte serialized `Command`. Identical `command_id` + identical digest returns the cached result without re-applying across both radio paths (`ESP-NOW` / `LoRa`) and both backends (`A01` / `UI01`). Identical `command_id` + different semantic payload returns `WireStatus::INVALID_MESSAGE`.
  - **Reserve-before-accept**: `submit()` reserves a cache slot before pushing to the 8-entry pending queue; if 64 recent (`< 60 s`) results occupy the cache, returns `WireStatus::BUSY`.
- **Priority & staleness enforcement**:
  - Unauthenticated or ACL-denied -> `REJECTED_AUTH` (before touching cache).
  - Boot mismatch -> `REJECTED_STALE` (reboots invalidate all pending/retried commands).
  - Deadline expired (`expiresAtOwnerMonoMs <= now`) -> `EXPIRED`; TTL `> 10 s` or lease `> 10 min` -> `REJECTED_RANGE`.
  - Local stop / fault inhibit or active local manual lease -> `INHIBITED` (local manual lease outranks remote callers).
  - Owner task (`executePending`) rechecks deadline, boot, state version, and inhibit atomically immediately before `IResourceController::applyAtomic()` increments `StateVersion`.

