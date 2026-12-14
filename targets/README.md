# ELEC520 Targets Inventory & Deployment Guide

All final device firmware, UNO Q dashboard app assets, and cryptographic keys are consolidated under `targets/`.

## Target Inventory

| Folder | Node ID | Hardware | Board FQBN | Contents / Role |
|---|---:|---|---|---|
| `targets/H01/` | 769 | Arduino UNO Q | App Lab (`AetherDashboardApp_Final.zip`) | Dashboard, SQLite History, Admission Authority (`257`–`261`) |
| `targets/G01/` | 1 | Seeed XIAO ESP32-C6 | `esp32:esp32:XIAO_ESP32C6` | Final `G01.ino` gateway (M15 UART1 ↔ ESP-NOW + LoRa) + legacy ESP-IDF `main/` |
| `targets/N01/` | 257 | ESP32-WROOM | `esp32:esp32:esp32` | Final `N01.ino` Room A (Light, Servo inhibited until calibrated, Buttons) + legacy `main/` |
| `targets/N02/` | 258 | ESP32-WROOM | `esp32:esp32:esp32` | Final `N02.ino` Room B (Light, Servo inhibited until calibrated, Buttons) |
| `targets/N03/` | 259 | Seeed XIAO ESP32-C6 | `esp32:esp32:XIAO_ESP32C6` | Final `N03.ino` Environment (BME280/BMP280 + Soil `A0` + Backup Coordinator) |
| `targets/N04/` | 260 | Seeed XIAO ESP32-C6 | `esp32:esp32:XIAO_ESP32C6` | Final `N04.ino` Dummy Water Level (`35.00–85.00%`) + Ambient Light (`320–620 lx`) |
| `targets/N05/` | 261 | Seeed XIAO ESP32-C6 | `esp32:esp32:XIAO_ESP32C6` | Final `N05.ino` Dummy Temperature (`20.50–23.50 °C`) + CO2 (`450–850 ppm`) |
| `targets/keys/` | — | — | Python 3 | `master_key_list.json`, `manage_keys.py`, and Arduino key exports |

## Updating `N02` (or Any Device) MAC Address

`N01`'s recorded MAC (`d4:8c:49:56:e9:0c`) is already applied; `N02` uses placeholder `02:52:00:00:01:02` until its board MAC is read. To update it without changing any keys:

```powershell
python targets\keys\manage_keys.py --set-mac N02=<mac>
```

This updates `targets/keys/master_key_list.json`, regenerates every `targets/*/device_keys.h` and `H01`'s `admission_roster.json`, and rebuilds `targets/H01/AetherDashboardApp_Final.zip`.

## Compiling & Flashing (Windows `arduino-cli`)

Use a space-free `--build-path` under `$env:TEMP` on Windows:

```powershell
$cli = "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"

# XIAO ESP32-C6 targets (G01, N03, N04, N05)
& $cli compile --fqbn esp32:esp32:XIAO_ESP32C6 --warnings all --build-path "$env:TEMP\elec520_n04" targets\N04
& $cli upload  --fqbn esp32:esp32:XIAO_ESP32C6 -p COM7 --input-dir "$env:TEMP\elec520_n04"

# ESP32-WROOM targets (N01, N02)
& $cli compile --fqbn esp32:esp32:esp32 --warnings all --build-path "$env:TEMP\elec520_n01" targets\N01
& $cli upload  --fqbn esp32:esp32:esp32 -p COM11 --input-dir "$env:TEMP\elec520_n01"
```

## Key Rotation, Automatic NVS Sync, and Node Discovery

- **Automatic NVS Key-Generation Sync (`kKeyGeneration`):** Every generated `device_keys.h` carries a 32-bit `kKeyGeneration` hash of the active key set. On boot, `PeerLink` (`N01`–`N05`, `G01`), `RoomNetwork` (`N01`–`N05`), and `G01` (`elec-bridge`) compare NVS `"keyGen"` against `kKeyGeneration` and automatically overwrite stale NVS keys, admission state, and stale policies while preserving monotonic boot counters.
- **Dual ESP-NOW + LoRa Admission:** Room nodes perform the 4-way H01 HMAC `HELLO -> CHALLENGE -> PROOF -> GRANT` admission handshake directly over encrypted ESP-NOW (`AdmissionUp`/`AdmissionDown`) whenever `G01` is online, with automatic LoRa fallback when ESP-NOW is unavailable.
- **Active Node Scanning (`H01` <-> `G01`):** `H01` sends signed `T_SCAN_REQ` (`0xA7`) frames every `5 s` while any provisioned node (`257`–`261`) is offline or unadmitted (plus on-demand via the Network page's **Scan for nodes** button). `G01` actively probes paired peers (`BootAnnounce` + `Heartbeat` + `ScanProbe`) every `3 s` until all provisioned nodes are admitted and online.

## Deploying to Arduino UNO Q (`H01`)

Import `targets/H01/AetherDashboardApp_Final.zip` in Arduino App Lab (or via `arduino-app-cli app import`). The archive already includes the rotated `keys/admission_roster.json` and `keys/bridge_key.txt`, which `python/main.py` loads automatically when `ELEC520_ADMISSION_FILE` / `ELEC520_BRIDGE_KEY_FILE` are not overridden.
