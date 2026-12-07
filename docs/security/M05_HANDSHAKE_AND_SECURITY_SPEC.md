# ELEC520 M05 Session & Security Protocol Specification (v1)

**Owner**: Member 2 (Security & Persistence)  
**Review Gate**: Member 1 must review this specification and `components/security/vectors/session_vectors.json` before enabling live remote actuation.  
**Normative Sources**: `contracts/02_TYPES_AND_WIRE.md` (guide pp. 11–12), `contracts/03_SECURITY.md` (guide p. 13), `M05 - security` (guide p. 45).

---

## 1. Threat Model & Explicit Scope / Limitations

- **Protected against**: Passive nearby radio eavesdropping (ESP-NOW and raw 433 MHz LoRa), unauthenticated or forged transmitters, ciphertext/header tampering, cross-path or same-path frame replay, out-of-order replay beyond the 64-frame sliding window, session-counter reuse across reboot, privilege escalation (descriptors claiming capabilities, unauthorised nodes acting as admin/actuators), and bridge impersonation (`G01`/`P01` forwarding traffic without holding endpoint keys).
- **Explicitly outside the tested guarantee**: Physical flash extraction on unencrypted flash/JTAG, malicious or compromised firmware on an endpoint, deliberate broadband RF jamming, and physical compromise of serial wires inside the demonstrator bench (`N11->Z01`, `N12->P01`).
- **Offline revocation limitation**: A revoked peer cannot be reached while powered off or RF-isolated; its cached grants fail closed once its bounded lease (`<= 30 s` default, `maxLeaseMs`) expires, and dashboards display the active `acl_revision` / `registry_revision`. Passing host/vector tests **never** constitutes production security certification.

---

## 2. Key Hierarchy & Cryptographic Primitives

Only maintained primitives from `mbedTLS` (ESP-IDF v5.2.3), `OpenSSL` / `Python cryptography` (A01 Linux), or `Windows CNG BCrypt` (host tests) are used: **SHA-256**, **HMAC-SHA256**, **RFC 5869 HKDF-SHA256**, **AES-256-GCM**, and hardware/OS CSPRNG.

1. **No shared fleet master key**: Each communicating endpoint pair `(A, B)` is provisioned with an independent 32-byte CSPRNG Pre-Shared Key (`PSK_AB`). Never derive keys from node IDs, passwords, MAC addresses, or sequential numbers.
2. **Non-secret Identity Fingerprint (`32 B`)**: Provisioned per endpoint alongside PSKs, representing the endpoint's public identity (`KeyFingerprint`, never containing secret PSK bytes).
3. **Link-layer vs Application keys**: ESP-NOW PMK/LMK keys (16 bytes) protect physical radio hops (`M03`); M05 PSKs and session keys protect end-to-end application traffic through untrusted or forwarding bridges (`G01`, `P01`, `R01`).
4. **Boot Counter (`BootId`, `uint64_t`)**: Supplied by M13's dual-slot persistent boot counter committed before use; `0` is rejected fail-closed. Every reboot produces a strictly higher `BootId`, forcing fresh sessions and invalidating stale commands and handshakes.

---

## 3. Secure Data Frame Wire Format (`MessageType = 1..12`)

All multi-byte integers are **unsigned big-endian** (network byte order); structs are never `memcpy`'d to the wire.

| Offset | Length | Field | Validation / Semantics |
| --- | --- | --- | --- |
| `0` | `1` | `protocol_version` | Must be `1` |
| `1` | `1` | `message_type` | Must be `1..12` (`HEARTBEAT`..`CONFIG_UPDATE`) |
| `2` | `2` | `flags` | Valid mask `0x000F` (`0x0001` ExpectsAck, `0x0002` RecoveryProbe, `0x0004` RouterAck, `0x0008` ReplayHistory); unknown bits rejected |
| `4` | `2` | `source` | Non-zero, non-`0xFFFF`, `!= destination` |
| `6` | `2` | `destination` | Must match local `NodeId` on open |
| `8` | `8` | `session_id` | Non-zero transcript-bound session ID |
| `16` | `8` | `directional_sequence` | `>= 1`, strictly monotonic per directional key, never wraps |
| `24` | `2` | `ciphertext_length` (`N`) | `N <= 148` (leaves room for optional 8 B routing wrapper inside 200 B cap) |
| `26` | `2` | `reserved` | Must be `0` |
| `28` | `N` | `ciphertext` | AES-256-GCM encrypted plaintext |
| `28+N` | `16` | `tag` | AES-256-GCM 128-bit authentication tag |

- **AEAD AAD**: Exact 28-byte header (`bytes[0..27]`).
- **AEAD Nonce (12 bytes)**: `prefix32 (4 B) || u64be(directional_sequence) (8 B)`. Separate keys and prefixes `(K_i2r, P_i2r)` and `(K_r2i, P_r2i)` prevent same-key/nonce collisions across directions.
- **Total length**: `44 + N` (`44..192` bytes). Decoder validates exact frame length (`frame.size == 44 + N`), `protocol_version`, `message_type`, `flags`, `reserved`, `source != destination != 0/0xFFFF`, `session_id != 0`, `sequence != 0`, **and** checks the 64-bit replay window (read-only) before calling AES-256-GCM decrypt. The replay window is **committed only after AES-256-GCM authentication succeeds**.

---

## 4. Three-Flight PSK-Authenticated Handshake (`0x81..0x83`)

Handshake frames are separate from `MessageType` `1..12` and are never processed by the data-frame decoder.

### 4.1 Wire Layouts

1. **`HS_INIT` (`0x81`, 72 bytes)**  
   `ver(1)=1 | type(1)=0x81 | suite(2)=0x0001 | init_id(2) | resp_id(2) | init_boot(8) | init_nonce(16) | handshake_id(4) | reserved(4)=0 | init_mac(32)`  
   `init_mac = HMAC-SHA256(PSK, "ELEC520-M05-V1-INIT" || bytes[0..39] || init_fp[32] || resp_fp[32])`

2. **`HS_RESP` (`0x82`, 88 bytes)**  
   `ver(1)=1 | type(1)=0x82 | suite(2)=0x0001 | resp_id(2) | init_id(2) | resp_boot(8) | init_nonce(16) | resp_nonce(16) | handshake_id(4) | reserved(4)=0 | resp_confirm(32)`

3. **`HS_CONFIRM` (`0x83`, 64 bytes)**  
   `ver(1)=1 | type(1)=0x83 | suite(2)=0x0001 | init_id(2) | resp_id(2) | session_id(8) | init_boot(8) | handshake_id(4) | reserved(4)=0 | init_confirm(32)`

### 4.2 Canonical Transcript & Key Schedule

Let the 146-byte canonical transcript `T` be:
```
T = "ELEC520-M05-V1-TRANSCRIPT" (25 B)
 || version (1 B = 0x01)
 || suite (2 B = 0x0001)
 || role_i (1 B = 0x01) || init_id (2 B) || init_boot (8 B)
 || role_r (1 B = 0x02) || resp_id (2 B) || resp_boot (8 B)
 || init_nonce (16 B)
 || resp_nonce (16 B)
 || init_fp (32 B)
 || resp_fp (32 B)
```
Let `transcript_hash = SHA-256(T)`. Using `salt = transcript_hash` and `IKM = PSK`, derive via `HKDF-SHA256`:

| Output | Length | HKDF `info` label |
| --- | --- | --- |
| `K_i2r` | 32 B | `"ELEC520-M05-V1-KEY-I2R"` |
| `K_r2i` | 32 B | `"ELEC520-M05-V1-KEY-R2I"` |
| `P_i2r` | 4 B | `"ELEC520-M05-V1-NONCE-I2R"` |
| `P_r2i` | 4 B | `"ELEC520-M05-V1-NONCE-R2I"` |
| `S_raw` | 8 B | `"ELEC520-M05-V1-SESSID"` (`session_id = u64be(S_raw) \|\| 1`) |
| `K_conf_r` | 32 B | `"ELEC520-M05-V1-CONF-R"` |
| `K_conf_i` | 32 B | `"ELEC520-M05-V1-CONF-I"` |

Key confirmation tags:
- `resp_confirm = HMAC-SHA256(K_conf_r, "ELEC520-M05-V1-RESP-CONFIRM" || transcript_hash)`
- `init_confirm = HMAC-SHA256(K_conf_i, "ELEC520-M05-V1-INIT-CONFIRM" || transcript_hash)`

### 4.3 Explicit Confirmation, Retransmission, Timeouts, Rate Limiting & Simultaneous Initiation

- **Explicit confirmation**: Initiator activates its session only upon verifying `resp_confirm` and emitting `HS_CONFIRM`. Responder keeps derived session material in `Pending` (`RespSent`) and refuses all application data until `HS_CONFIRM` arrives and `init_confirm` verifies in constant time.
- **Simultaneous initiation**: If node `A` is in `InitSent` waiting for `B` and receives a **verified** `HS_INIT` from `B`:
  - If `local_id < peer_id`: `A` keeps its Initiator role and ignores the incoming `HS_INIT` (`B` will yield).
  - If `local_id > peer_id`: `A` cancels its `InitSent`, enters `RespSent`, derives responder keys, and replies with `HS_RESP`.
  - Unauthenticated `HS_INIT` frames never disrupt an active or pending handshake.
- **Retransmission & expiry**: Pending flights retransmit every `retransmitMs = 1000 ms` up to `maxRetransmits = 3` and expire permanently at `handshakeTimeoutMs = 5000 ms` (zeroising pending key material). Duplicate valid `HS_INIT` / `HS_RESP` / `HS_CONFIRM` during convergence trigger bounded idempotent handling without creating a second session.
- **Rate limiting**: Enforced **before** HMAC/HKDF/RNG (`peerMinIntervalMs = 250 ms` per peer; `globalBurst = 8` per `globalWindowMs = 10000 ms` across peers).
- **Replay window & counter safety**: Each directional session tracks `rxMax` and a 64-bit bitmap `rxMask` shared across both ESP-NOW and LoRa transports. When `txSeq >= maxSequence` (`2^64 - 16`), `seal()` fails closed and invalidates the session. Any CSPRNG failure or missing key fails closed.

---

## 5. UNO Q Policy Control-Plane Frames (`0x91..0x93`)

Authenticated end-to-end between `authority` (`A01 = 769`) and `target` with:
`K_ctrl = HKDF-SHA256(salt="ELEC520-CTRL-V1", ikm=PSK_authority_target, info="ELEC520-POLICY-CTRL" || u16be(authority) || u16be(target), 32)`

- **`0x91 POLICY_KEY_CALLOUT` (96 B)**: `ver(1)=1 | 0x91 | flags(2)=0 | target(2) | authority(2) | request_id(8) | target_boot(16) | fingerprint(32) | HMAC(K_ctrl, "ELEC520-POLICY-CALLOUT-V1" || bytes[0..63])(32)`
- **`0x92 POLICY_SIGNED_UPDATE` (`42 + 38*G + 32` B, `G <= 3`)**: `ver(1)=1 | 0x92 | flags(2)=0 | authority(2) | target(2) | target_boot(16) | revision(8) | request_id(8) | quarantine(1) | grant_count(1) | [peer(2)||lease_ms(4)||fp(32)]*G | HMAC(K_ctrl, "ELEC520-POLICY-UPDATE-V1" || body)(32)`
- **`0x93 POLICY_APPLIED_ACK` (64 B)**: `ver(1)=1 | 0x93 | flags(2)=0 | target(2) | authority(2) | target_boot(16) | revision(8) | HMAC(K_ctrl, "ELEC520-POLICY-ACK-V1" || bytes[0..31])(32)`

`M05PolicyVerifier` binds `leaseAnchorMs` to the **local monotonic clock time when `request_id` was generated**, preventing a stalled forwarding node or relay from artificially extending an expired lease.

