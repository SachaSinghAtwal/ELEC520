# M27 - Provisioning & N01 Onboarding Target

**Owner**: Member 2  
**Sources**: `tools/provision/registry_schema.json`, `tools/provision/config_validate.py`, `tools/provision/provision.py`, `tools/provision/examples/fleet_manifest.example.json`, `targets/N01/`.

## Public Operations (`tools/provision/provision.py`)

- `validate(manifest)` -> delegates to `config_validate.validate_registry()`, rejecting duplicate/reserved node IDs (`0`, `65535`), duplicate/zero fingerprints, missing PSK edges for ACLs, bridge/relay actuator ownership, and inline secret keys in checked-in config.
- `provision(manifest, targets=None)` -> generates fresh OS CSPRNG (`secrets.token_bytes`) 32-byte pairwise PSKs and 16-byte ESP-NOW PMK/LMK material, stores per-node secrets ONLY under untracked `secrets_local/` (`0700`/`0600`), computes canonical `config_hash` (SHA-256), and emits COBS + CRC32C (`0x82F63B78`) physical serial provisioning packets (`type=0xA1`).
- `prepare_revision(new_manifest, required_peers)` / `record_peer_ack(peer_id, rev)` / `activate(rev)` -> staged rollout gate requiring explicit `POLICY_APPLIED_ACK` from all required peers before activating a new revision (`activate()` fails closed and lists missing peers).
- `revoke(manifest, revoked_node)` -> sets `revoked=true`, `approved=false`, strips all ACLs involving `revoked_node`, and increments `registry_revision`.

## N01 (`targets/N01`) Safety Baseline

- `targets/N01/board.json` sets `verified: false`, `hardware_enable: false`, and leaves all physical pins `null` (candidate v5 GPIOs are recorded only under `candidate_v5_reference_only_unverified`).
- `targets/N01/node.json` sets `node_id: 6`, `approved: false`, `hardware_enable: false`.
- `targets/N01/partitions.csv` allocates a 144 KiB (`0x24000`, 36 x 4 KiB sectors) `journal` data partition alongside `nvs`, `phy_init`, and `factory`.
- `targets/N01/main/main.cpp` is a thin composition root (`<= 200` non-comment lines) that boots M13 persistent `BootId`, starts M05 + `NetworkPolicy` quarantined (untrusted until approved), registers `demo.light` (`393217`), `demo.button` (`393218`), and `health` (`393219`) in M14, wires M12 + `COMMS`, and refuses remote hardware actuation while unverified/quarantined.

## Unverified Candidate Wiring Netlist & Power Budget Estimate (Hardware Disabled Until Bench Verification)

> [!CAUTION]
> All N01 GPIO assignments below are **unverified candidate v5 references** kept disabled (`verified: false`, `hardware_enable: false`, `pins: null`) until physical bench inspection with Member 4.

| Net / Signal | Candidate ESP32-C6 Super Mini Pin | Physical Interface / Load | Estimated Peak Current (@ 3.3 V) |
| --- | --- | --- | --- |
| `VBUS / 5V` & `GND` | USB-C / 5V -> onboard 3.3 V LDO | Host USB / regulated 5 V rail + common ground | ~300–450 mA Wi-Fi/ESP-NOW TX bursts |
| `status_led` | Unverified candidate `GPIO8` (`null` in `board.json`) | On-board LED + series resistor (polarity depends on exact PCB) | <= 10 mA |
| `user_led` | Unverified candidate `GPIO2` (`null` in `board.json`) | External LED via >= 330 ohm resistor to GND | <= 10 mA |
| `button` | Unverified candidate `GPIO0` (`null` in `board.json`) | Momentary push button to GND (`INPUT_PULLUP`; avoid holding low during reset/boot strap) | < 1 mA |
| `optional_lora` | Unverified candidate SPI/ctrl (`null` in `board.json`) | Not fitted by default; if equipped, verify shared SPI/CS/DIO0/RST pins against Member 4 worksheet | +120 mA TX if equipped |

