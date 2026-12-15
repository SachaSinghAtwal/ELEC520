# Device guide

| Build | Hardware | Source | Function |
|---|---|---|---|
| G01 · 1 | XIAO ESP32-C6 | [G01](G01/) | Admission relay, policy, radio and signed UART |
| N01 · 257 and N02 · 258 | ESP32-WROOM | [wroom](wroom/) | Light, buttons and a positional servo on PCA9685 channel 0 |
| N03 · 259 | XIAO ESP32-C6 | [N03](N03/) | BME280/BMP280, soil ADC and backup coordinator |
| N04 · 260 | XIAO ESP32-C6 | [demo](demo/) | Simulated water level and illuminance |
| N05 · 261 | XIAO ESP32-C6 | [demo](demo/) | Simulated temperature and CO₂ |
| H01 | Arduino UNO Q | [AetherDashboardApp](H01/AetherDashboardApp/) | Dashboard, SQLite history, registry and admission authority |

[common](common/) provides the ESP-NOW and LoRa links and record definitions. [room](room/) adds admission, telemetry and history for all five rooms. The environment in [platformio.ini](../platformio.ini) selects the board and its generated header. N01 and N02 share a pinout. N04 and N05 select different signal profiles by device ID.

## Provisioning

The [key manager](keys/manage_keys.py) reads one private master. Regenerate after changing hardware configuration or dashboard files.

- N02 still has a **placeholder MAC** in the saved roster. Read its actual station MAC before deployment. Run `python targets/keys/manage_keys.py --set-mac N02=XX:XX:XX:XX:XX:XX` with the real address.
- A MAC change updates the key-generation fingerprint. Rebuild the set and coordinate updates across the network. H01 needs the new roster, and peers need the new address.
- `--rotate-all` explicitly replaces every network credential and preserves the configured MACs. Back up the private master first and schedule a full coordinated rollout.
- The UNO Q app reads its bundled roster and bridge key by default. `ELEC520_ADMISSION_FILE` and `ELEC520_BRIDGE_KEY_FILE` can override those paths. Keep runtime data and keys outside source control.

## Hardware checks

1. Match the board and port to the intended image before uploading. G01 uses D6 TX to UNO Q D0 RX and D7 RX to UNO Q D1 TX with a shared ground at 115200 baud. See [G01 configuration](G01/config.h) and [wiring references](../PINS/).
2. Import the generated H01 ZIP in Arduino App Lab and check the dashboard on port 7000. Verify the gateway and room identities on the Network page. Packet flow displays frames observed by H01. Direct peer traffic and frames rejected below the radio callback may be invisible.
3. A blocked join appears as an unverified claim. Approving a retry still requires a provisioned identity and a valid proof. A policy ban requires separate registration.
4. For the WROOM demonstration, use an unloaded positional servo on CH0. The dashboard accepts 15°–75° while the driver reports ready. The 800 ms PWM cutoff and 30 s manual override apply independently. Acknowledgements confirm the commanded target and driver write. There is no shaft-position feedback. Calibrate the endpoints before fitting a linkage.

## Data path

G01 sends COBS-framed M15 records with CRC32C through the UNO Q microcontroller to [Python](H01/AetherDashboardApp/python/main.py). The gateway and dashboard authenticate production records with a bridge HMAC. A command includes the expected owner boot ID, state version and expiry. The room validates those fields before applying a change.

History retries use the original node, boot and sequence identity. H01 commits up to 16 already queued records per transaction and acknowledges each matching record after the commit. The packet feed keeps at most 512 metadata entries and limits the initial view to the latest 80 within 30 seconds.
