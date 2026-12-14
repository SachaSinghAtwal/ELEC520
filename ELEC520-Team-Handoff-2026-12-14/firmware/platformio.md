# Arduino firmware builds and provisioning

Build from the repository root with `pio run -d firmware`. `g01` builds the XIAO C6 UART/radio bridge, `n03` builds the XIAO C6 environment node and `n01` and `n02` build the WROOM rooms with distinct IDs. The platform is pioarduino 55.03.38-1 with Arduino ESP32 3.3.8. `targets/G01` remains the independent ESP-IDF self-test build. `targets/N01` is the historical C6 prototype.

On Windows, if the project path contains spaces, set a space-free output path before running PlatformIO. This release can split an absolute image path at a space during `esptool elf2image`.

```powershell
$env:PLATFORMIO_BUILD_DIR = Join-Path $env:TEMP 'elec520-rooms-55-03-38'
pio run -d firmware -j 4
```

Use a different writable temporary directory if `TEMP` contains spaces. Give each project and concurrent PlatformIO invocation its own output directory. For a single build, append `-e g01`, `-e n03`, `-e n01` or `-e n02`.

## Private commissioning values

Provision these keys through the board's NVS partition under controlled USB access. For an NVS CSV, use `hex2bin` for blobs and `u8` for `uk433ok`. Leave runtime keys such as `boot`, `admitted`, `members`, `policy` and `peer0`–`peer2` to firmware. Retain NVS across firmware updates to preserve the monotonic boot counter and trust records. Keep commissioning material outside Git and the App Lab bundle.

| Device | Namespace | Key | Value |
|---|---|---|---|
| Every ESP | `elec520` | `pmk` | Random, nonzero 16-byte ESP-NOW PMK shared by the commissioned network. Keep the pair keys distinct |
| Each configured peer link | `elec520` | `p1`, `p257`, `p258` or `p259` | Remote station MAC (6 bytes), followed by the same random nonzero 32-byte pair key at each end. Use an independent key for each pair. Omit the board's own ID. |
| Room ESPs | `elec520` | `joinKey` | Independent 32-byte H01 admission secret for that room |
| Each Ra-02 endpoint | `elec520` | `loraPins`, `uk433ok` | Five GPIO bytes in SCK/MISO/MOSI/CS/RESET order. For G01 the bytes must be `19,20,18,23,1`. For N03 use `19,18,20,21,2`. Set `uk433ok=1` only after approving the bench radio profile and verifying the board wiring and power. |
| G01 | `elec-bridge` | `host-key` | Random nonzero 32-byte H01–G01 UART HMAC key |

Commission G01 and N03 with reciprocal pair records first. Add G01–WROOM and N03–WROOM pairs for N01/N02. The three rooms use fixed IDs 257–259. Exercise first admission one room at a time so the half-duplex radio's transmit guard does not stretch several handshakes at once. A provisioned pair supplies the encrypted transport. H01 grants room membership over LoRa before G01 or another room accepts its application data.

Use the working-tree App Lab source including `python/main.py`, `python/admission.py` and `python/history_store.py`. Set `ELEC520_ADMISSION_FILE` to the room roster JSON and `ELEC520_BRIDGE_KEY_FILE` to a private file containing the G01 UART key as 64 hexadecimal characters. Wire G01 GPIO16 TX to UNO Q D0 RX and GPIO17 RX to D1 TX with common ground, 115200 8N1. Keep both physical room controls enabled locally. The existing v7 download exercises the legacy dashboard and self-test.
