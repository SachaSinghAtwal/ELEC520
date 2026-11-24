# M14 - Discovery (`components/discovery`)

**Owner**: Member 2  
**Targets**: All endpoint nodes and `A01`/`UI01` registry adapters.  
**Source**: `components/discovery/include/home/discovery.hpp`, `components/discovery/src/discovery.cpp`, `components/discovery/CMakeLists.txt`.

## Bounded Schema, Fragment Wire Layout & Approval Gate

- **JSON limits**: `<= 2048 B` total UTF-8, `<= 16` resources, `label <= 48 B`, `description <= 96 B`, 64-bit `boot_id` encoded as decimal strings, `resourceOwner(resource_id) == node_id`, no duplicate keys/IDs.
- **Injection & privilege-escalation protection**:
  - Strict UTF-8 validation (rejects overlong encodings, UTF-16 surrogates, codepoints `> U+10FFFF`, ASCII/C1 controls).
  - Rejects markup/shell characters (`< > & \` ' \ "`) and JSON backslash escapes in strings, plus **any** field named `acl`, `role`, `permission`, `key`, `psk`, `secret`, `grant`, `admin`, `token` (descriptors cannot grant permissions).
  - **Known kinds** (`temperature`, `humidity`, `light`, `cover`, `presence`, `alarm`, `setpoint`, `tilt`, `input`, `node_health`) validate allowed `actions` and ranges against a strict per-kind schema table.
  - **Unknown kind**: accepted ONLY as read-only (`access = ReadOnly`, `actionsMask = 0`, `unknownKind = true`).
- **Fragment payload (`<= 148 B`, up to 19 fragments)**:
  `descriptor_revision[u32] (4) | total_length[u16] (2) | fragment_index[u8] (1) | fragment_count[u8] (1) | digest[32] (32) | chunk[<=108]`.
  `DESCRIPTOR_DIGEST` carries `descriptor_revision[u32] | total_length[u16] | digest[32]` (38 B) for LoRa digest-first checks.
- **Reassembly pool**: Global pool of `2` concurrent descriptors, max `1` in-flight per peer, `5000 ms` timeout on `Route::Primary` (ESP-NOW) and `30000 ms` on `Route::Fallback` (LoRa). Conflicting metadata/chunks abort the slot; verified SHA-256 + schema stores a `UnapprovedCandidate` until explicit `activateApprovedRevision()` succeeds.
- **Lifecycle**: Room/label changes keep `ResourceId`s stable; removed resources remain marked `missing = true`; newly added resources are marked `newCapability = true` and never auto-bind rules; `providerHealth()` tracks peripheral providers (`N11`, `N12`) independently of parent node reachability.

