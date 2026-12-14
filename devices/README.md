# ELEC520 Final Per-Device Production Firmware & Key Bundle

Each subfolder contains a completely self-contained sketch/application with its own `config.h`, least-privilege `device_keys.h`, required `.h`/`.cpp` modules, and dedicated `.ino` main file.

## Device Inventory

| Folder | Node ID | Target Hardware | Board FQBN | Sensors / Role |
|---|---:|---|---|---|
| `H01_Arduino_UNO_Q/` | 769 | Arduino UNO Q | App Lab (`AetherDashboardApp_Final.zip`) | Dashboard, SQLite History, Admission Authority (`257`–`261`) |
| `G01_Gateway/` | 1 | Seeed XIAO ESP32-C6 | `esp32:esp32:XIAO_ESP32C6` | M15 UART1 (`TX=16, RX=17`) ↔ ESP-NOW + LoRa Admission/Fallback |
| `N01_RoomA/` | 257 | ESP32-WROOM | `esp32:esp32:esp32` | Room A Light, Window Servo (inhibited until calibrated), Buttons |
| `N02_RoomB/` | 258 | ESP32-WROOM | `esp32:esp32:esp32` | Room B Light, Window Servo (inhibited until calibrated), Buttons |
| `N03_Environment/` | 259 | Seeed XIAO ESP32-C6 | `esp32:esp32:XIAO_ESP32C6` | BME280/BMP280 (`SDA=22, SCL=23`) + Soil (`A0`) + Backup Coordinator |
| `N04_WaterLight/` | 260 | Seeed XIAO ESP32-C6 | `esp32:esp32:XIAO_ESP32C6` | Dummy Water Level (`35.00–85.00%`) + Ambient Light (`320–620 lx`) |
| `N05_TempCO2/` | 261 | Seeed XIAO ESP32-C6 | `esp32:esp32:XIAO_ESP32C6` | Dummy Temperature (`20.50–23.50 °C`) + CO2 (`450–850 ppm`) |

## Updating `N01` / `N02` Real MAC Addresses

When `N01` (`257`) and `N02` (`258`) are connected and their Wi-Fi STA MACs are read:

```powershell
python devices\keys\manage_keys.py --set-mac N01=aa:bb:cc:dd:ee:ff --set-mac N02=11:22:33:44:55:66
```

This keeps all generated keys intact, updates `master_key_list.json`, regenerates every `device_keys.h` and H01's `admission_roster.json`, and rebuilds `devices/H01_Arduino_UNO_Q/AetherDashboardApp_Final.zip`.

## Compiling & Flashing (Windows `arduino-cli`)

Use a space-free `--build-path` under `$env:TEMP` on Windows:

```powershell
$cli = "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"

# XIAO ESP32-C6 targets (G01, N03, N04, N05)
& $cli compile --fqbn esp32:esp32:XIAO_ESP32C6 --warnings all --build-path "$env:TEMP\elec520_n04" devices\N04_WaterLight
& $cli upload  --fqbn esp32:esp32:XIAO_ESP32C6 -p COM7 --input-dir "$env:TEMP\elec520_n04"

# ESP32-WROOM targets (N01, N02)
& $cli compile --fqbn esp32:esp32:esp32 --warnings all --build-path "$env:TEMP\elec520_n01" devices\N01_RoomA
& $cli upload  --fqbn esp32:esp32:esp32 -p COM6 --input-dir "$env:TEMP\elec520_n01"
```

## Deploying to Arduino UNO Q (`H01`)

Import `devices/H01_Arduino_UNO_Q/AetherDashboardApp_Final.zip` in Arduino App Lab (or via `arduino-app-cli app import`). The archive already includes `keys/admission_roster.json` and `keys/bridge_key.txt`, which `python/main.py` loads automatically when `ELEC520_ADMISSION_FILE` / `ELEC520_BRIDGE_KEY_FILE` are not overridden.
