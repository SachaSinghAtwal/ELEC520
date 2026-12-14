# ELEC520: AETHER smart home

**AETHER** is the ELEC520 group project: a small smart home. Each room has its own ESP32 board that reads sensors (temperature, humidity, presence, gas and so on) and drives outputs (lights, windows, blinds). The boards talk to each other wirelessly with **ESP-NOW**, with **LoRa** as a fallback, using encrypted and authenticated messages. An **Arduino UNO Q** hosts the web dashboard.

## Repository map

| Folder | Owner | What it is |
|---|---|---|
| [`COMMS/`](COMMS/) | Member 1, communications | ESP-IDF communications components: `router` (`home::Communications`), `espnow`, `lora`, `serial_link` (M15), `protocol`, `common`, `security_policy`. See [COMMS/README.md](COMMS/README.md). |
| [`components/`](components/) `security`, `commands`, `journal`, `discovery` | Member 2, security and data | M05 security ("Simple8": per-device 8-bit key plus Gatekeeper KeyBank; see [docs/security/README.md](docs/security/README.md)), M12 commands, M13 journal, M14 discovery |
| [`components/unoq_link/`](components/unoq_link/) | Display | Sends verified gateway data to the UNO Q dashboard and receives dashboard commands |
| [`targets/N01/`](targets/N01/) | Member 2 | Onboarding demo board, and the reference example of a complete board build |
| [`targets/G01/`](targets/G01/) | Display, plus Members 1 and 2 | **Gateway ESP32-C6** connecting the rooms to the UNO Q dashboard |
| [`display/`](display/) | Display | **UNO Q dashboard** app for Arduino App Lab (source and importable zip) |
| [`Arduino Sensor Code/`](Arduino%20Sensor%20Code/) | Sensor boards | Arduino sensor test sketches |
| [`PINS/`](PINS/) | Member 4, hardware | Wiring sheets and the pin register for every board |
| [`docs/`](docs/), [`services/`](services/), [`tests/`](tests/), [`tools/`](tools/) | Member 2 | Security README, the CDR deck, the Python M05 reference, unit tests and the host build script |

The rest of this README covers **the dashboard and the G01 gateway**.

---

# Dashboard and gateway

## What this part is

**This part lets someone see and control the whole house from one web page:**

- **Room cards:** each room ESP appears automatically as a card named after its room, with live sensor values. When a new room ESP is added to the house, a new card appears.
- **Controls:** writable things like lights and windows get a slider. Commands go back to the right room, and the page shows whether each one was applied or rejected.
- **Command terminal:** shows system events, including security rejections, and accepts typed commands (`help`, `status`, `list`, `set …`).
- **Camera box:** shows camera streams for rooms that have a camera.

It uses two boards:

| Board | Project ID | What it does here |
|---|---|---|
| **ESP32-C6 gateway** (Seeed XIAO ESP32-C6) | G01 | The house's "front door" for radio messages. It receives the room ESPs' messages through Member 1's `home::Communications` (ESP-NOW). As the **Gatekeeper** it holds the KeyBank of approved room ESPs, and **Member 2's M05 security** checks each message. Only verified data goes on to the UNO Q over a wired serial link. It also sends dashboard commands back out to the rooms. It does nothing else. |
| **Arduino UNO Q** | A01 (and A01M) | Hosts the dashboard. It keeps the list of rooms and their latest values, provides the web API, and serves the web page. |

### Which UNO Q processor runs what

The UNO Q has two processors: a **Linux processor** (Qualcomm, 64-bit ARM, running Debian 13) and a **real-time microcontroller** (STM32U585, running Zephyr).

| Runs on | Code | Job |
|---|---|---|
| **Linux processor**, in App Lab's Docker container | `display/AetherDashboardApp/python/main.py` and `assets/index.html` | **Everything that matters:** decoding and checking gateway messages, the room registry, command validation, the `/api/v1` API and the web page |
| Real-time microcontroller | `display/AetherDashboardApp/sketch/sketch.ino` (about 70 lines) | Copies bytes between pins D0/D1 and Linux. It doesn't interpret anything. |

The microcontroller sketch exists only because the header pins **D0/D1 are physically wired to the microcontroller, not to Linux** (see [PINS/11_UNOQ_01_Wiring.pdf](PINS/11_UNOQ_01_Wiring.pdf), which keeps D0/D1 free for this bridge). The project spec calls this optional adapter **A01M**.

### How it helps the rest of the team

- **Member 1 (communications) and Member 2 (security):** you don't need to write any display, web or UNO Q code. The gateway is already built on your components: `home::Communications`, `EspNowTransport`, `home::serial` and `ClosedSecurity`. Finish **one file**, [`targets/G01/main/gateway_security.cpp`](targets/G01/main/gateway_security.cpp), and every room you verify appears on the dashboard (section 5).
- **Room boards (Z01, Z02, S01, H01 and so on):** your rooms appear on the dashboard as long as the gateway forwards their descriptor and telemetry, using the contract's kinds, units and scaled values (section 5.5).
- **Everyone:** the gateway can produce a built-in **simulated test room**, so the screen, wiring and controls can be demonstrated before the radio and security code is finished (section 8).

## Using the dashboard

1. **Get the app:** the app is the file [`display/AetherDashboardApp_v7.zip`](display/AetherDashboardApp_v7.zip). On GitHub, open it and press **Download raw file**.
2. **Install it:** in Arduino App Lab, select **Apps**, then **+**, then **Import or install App**, and choose the zip. Open the app and click **Run**. App Lab sets up both UNO Q processors automatically. Stop or delete any older Aether dashboard first, because they all use port 7000.
3. **Open the dashboard:**

   | From | Address | Requirement |
   |---|---|---|
   | **Any device** (phone, tablet, another laptop) | **[http://10.119.119.12:7000](http://10.119.119.12:7000)** | The device must be on the **same Wi-Fi as the UNO Q** (currently the project's phone hotspot) |
   | The laptop connected to the UNO Q by USB, with App Lab open | **[http://127.0.0.1:7000](http://127.0.0.1:7000)** | Works only on that laptop |

   **Why `127.0.0.1` only works on one laptop:** `127.0.0.1` always means "this device itself". On the laptop running App Lab, App Lab redirects that address over the USB cable to the UNO Q, so the dashboard appears. On any other device, `127.0.0.1` points at that device, where nothing is running, so the page doesn't load. Other devices have to use the UNO Q's own network address (`10.119.119.12`) instead.

   **If `10.119.119.12` doesn't load:**
   - **Wrong network:** check the device is on the same Wi-Fi as the UNO Q, not eduroam or mobile data. Eduroam blocks devices from connecting to each other.
   - **Address changed:** the UNO Q's address can change when it reconnects to Wi-Fi. App Lab shows the current address when the app starts; use that with `:7000` on the end.
   - **Hotspot blocks devices:** some phone hotspots stop connected devices reaching each other. On iPhone, turn on **Maximize Compatibility**. On Android, turn off any "client isolation" setting.
   - **Old page:** if you see an old page (for example one mentioning LoRa), press **Ctrl+F5**.
4. **Try it:** in the terminal at the bottom, type `help`, then `gateway selftest on` to see a simulated room.

---

**For:** Member 1 (communications), Member 2 (security) and any AI assistant helping them. The sections below are the technical integration guide.

**What's done:** everything between "a room's frame has been verified" and "it appears on the dashboard" is built and tested on real hardware (UNO Q plus a XIAO ESP32-C6). That covers the gateway's UART link, the UNO Q app, the API and the dashboard. **Your part is one file,** [`targets/G01/main/gateway_security.cpp`](targets/G01/main/gateway_security.cpp). It already creates `EspNowTransport` and `home::Communications`. You add the Simple8 Gatekeeper composition, the ESP-NOW config loading, payload decoding and command sealing, following the pattern of [`targets/N01/main/main.cpp`](targets/N01/main/main.cpp).

---

## 1. How it fits together

```
 Room ESPs ──ESP-NOW (M05-sealed)──► G01 gateway ESP32-C6 ──UART (M15 home::serial)──► UNO Q ──► Dashboard
                                      │                                                │
                                      │ home::Communications + EspNowTransport (COMMS)  │ STM32 sketch: byte pipe
                                      │ Simple8 Gatekeeper + KeyBank (M05)  ← YOU       │ Linux Python: registry + /api/v1
                                      │ gateway_security.cpp → home::unoq::send…()      │ Web page
                                      │ dashboard commands back out ◄───────────────────┘
```

| Part | Owner | Status |
|---|---|---|
| `COMMS/components/serial_link` (`home::serial`): M15 COBS/CRC32C framing | Member 1 | Used as-is for the UNO Q link |
| `COMMS/components/router`, `espnow` | Member 1 | Used as-is by `gateway_security.cpp` |
| `components/unoq_link`: UART backend plus dashboard records on top of `home::serial` | Display | Done and tested |
| **`targets/G01/main/gateway_security.cpp`** | **Members 1 and 2** | **Fail-closed (`home::ClosedSecurity`): fill in the TODOs** |
| `targets/G01/main/gateway.cpp`, `selftest.cpp`, `main.cpp`, `g01_config.hpp` | Display | Done; no edits needed |
| `display/AetherDashboardApp/` (source of the zip) | Display | Done and tested |

> **Note on the trust model:** in this team's design the gateway verifies frames itself. G01 is the radio-side Gatekeeper and runs M05, so the UNO Q only receives verified data. The dashboard's **REMOVE** and **ADD ESP-NOW NODE** buttons reach the gateway as the POLICY blocked list (`home::unoq::isNodeBlocked`), which maps directly onto `KeyBank::block()` and `allow()`. If you later move verification to the UNO Q instead (`services/security_py`), the gateway can forward sealed frames with `home::serial::wrapSealed` (envelope type `0x01`, which is reserved for that). The UNO Q side would then need a decoder for it.

---

## 2. Wiring between the gateway and the UNO Q

| Gateway ESP32-C6 (Seeed XIAO) | UNO Q | Direction |
|---|---|---|
| **D6** (GPIO16), UART1 TX | **D0** (RX) | ESP → UNO Q |
| **D7** (GPIO17), UART1 RX | **D1** (TX) | UNO Q → ESP |
| **GND** | **GND** | Common ground (required) |

- **Link settings:** 115200 baud, 8N1, 3.3 V logic on both boards.
- **Pin config:** set in [`targets/G01/main/g01_config.hpp`](targets/G01/main/g01_config.hpp), and recorded in [`targets/G01/board.json`](targets/G01/board.json). See [current hardware](docs/HARDWARE.md) for the full board and radio profile.
- **Boot messages:** UNO Q D1 also carries the STM32's Zephyr boot messages. The M15 parser rejects them: they fail COBS or CRC and are counted, and the link resyncs at the next frame.
- **USB:** each board keeps its own USB cable for power and flashing. Gateway logs appear on its USB port (`idf.py monitor`).

---

## 3. Files in this part

```
components/unoq_link/            UART backend + dashboard records (uses COMMS serial_link)
targets/G01/
  CMakeLists.txt                 includes security.cmake (COMMS + security components), like N01
  sdkconfig.defaults, board.json
  main/main.cpp                  app_main → g01::start()
  main/gateway.cpp               gateway task: UNO Q link, security service, self-test
  main/gateway_security.cpp      ★ THE FILE MEMBERS 1 AND 2 FINISH
  main/selftest.cpp              simulated test room, node 65000
  main/g01_config.hpp            NodeIds (G01 = 1, A01 = 769), UART pins, ESP-NOW channel
display/
  AetherDashboardApp/            UNO Q App Lab app source (sketch/, python/, assets/)
  AetherDashboardApp_v7.zip      the importable app
```

---

## 4. Build the legacy UART gateway (ESP-IDF v5.2.3, like N01)

From an exported **ESP-IDF v5.2.3** terminal:

```
idf.py -C targets/G01 -B build-g01 set-target esp32c6
idf.py -C targets/G01 -B build-g01 build

```

Use the [hardware test procedure](docs/testing/HARDWARE_TESTS.md) before deployment. The bench used an app-only upload to preserve its existing partitions and provisioning.

As shipped, the gateway logs *Security not composed: radio stays closed (fail-closed)*, and the dashboard `status` command shows *security module NOT ready*. The UNO Q link and the self-test room still work, so the dashboard can be demonstrated.

---

## 5. Finishing `gateway_security.cpp` (the main task)

### 5.1 The functions

```cpp
bool               g01::security::begin(home::IClock&, home::IDiagnostics&);   // compose + start Communications
void               g01::security::service(uint32_t now_ms);                    // tick + forward verified frames
home::unoq::Status g01::security::sendCommand(const home::unoq::Command&);    // seal + enqueue a dashboard control
```

The radio and router wiring is already written: `begin()` builds `EspNowTransport` and `home::Communications` (`Profile::Integrated`, `requireAuthority=true`). `service()` ticks them and drains received frames and delivery results. Fill in the four TODO helpers:

| TODO | Owner | What to do | Reference |
|---|---|---|---|
| `composeSecurity()` | Member 2 | Build G01 as the **Gatekeeper**: `KeyStore{local = G01, localKey, localMac, isGatekeeper = true, peers}`, a `KeyBank` of approved rooms, `SecuritySessionManager`, `M05SecureChannel`, `M05AdmissionPolicy`, `M05LoRaPeerResolver` and `M05SecurityControlPlane(mgr, clock, G01, &keyBank)`. Return them as `home::SecurityIntegration`. | `targets/N01/main/main.cpp`, `docs/security/README.md` |
| `loadEspNowConfig()` | Member 1 | Load the channel, PMK and room peers/LMKs from the untracked `COMMS/config/local`. Optionally replace `noLora` with `LoRaTransport`, as in N01. | `COMMS/config/*.example.hpp` |
| `handleVerified()` | Both | Fetch app frames with `control.pollAppReceived()`, then `SecuritySessionManager::open()` them. Report the authenticated node, decode the payload (M14 descriptor, telemetry, M12 result) and call `home::unoq::send…()`. Return a `Verdict`. | Sections 5.3–5.5 |
| `sendCommand()` | Both | Encode a `home::Command` (M12), seal it with `M05SecureChannel::sealApplicationFrame(node, MessageType::COMMAND, …)`, then `comms.enqueue(node, sealed, Priority::Control, deadline)`. Return `QUEUED`. | Section 5.5 |

Then add `security commands discovery lora esp_wifi` to `REQUIRES` in [`targets/G01/main/CMakeLists.txt`](targets/G01/main/CMakeLists.txt). The root [`targets/G01/CMakeLists.txt`](targets/G01/CMakeLists.txt) already includes `security.cmake`.

### 5.2 Rules

1. **Verify first, forward second:** the peer must have joined through the KeyBank (JOIN_REQ/JOIN_RESP). Then M05 `open()` (keyed CRC16 check, XOR8 decode, 64-frame replay window). Only after that, call `home::unoq::send…()`.
2. **Report only the authenticated node ID**, never one taken from a MAC address or a claim in the frame.
3. **Never** pass keys, nonces, session state or plaintext dumps to `home::unoq` or the log.
4. **Fail closed:** if keys are missing or the RNG fails, `begin()` returns false.
5. **Removed nodes:** if `home::unoq::isNodeBlocked(node)` is true (the user clicked REMOVE), return `REJECT_POLICY` and call `keyBank.block(node)`. Call `keyBank.allow(node)` again when the node is re-added.

### 5.3 Verdicts and what the dashboard shows

| Verdict | Dashboard terminal |
|---|---|
| `ACCEPT` | Data appears on the room card |
| `CONSUMED` | Nothing (handshake, ack or policy) |
| `REJECT_AUTH` / `REPLAY` / `MALFORMED` / `UNKNOWN_NODE` / `POLICY` / `NO_SESSION` / `RATE_LIMIT` | "Security check rejected a frame from node X: AUTH" (at most 4 per second) |

### 5.4 Forwarding verified data: the `home::unoq` API ([`unoq_link.hpp`](components/unoq_link/include/home/unoq_link.hpp))

| Verified message | Call |
|---|---|
| Descriptor (M14 `ParsedDescriptor`, after reassembly) | `sendNodeInfo({node, bootId, descriptorRevision, label, firmwareVersion})`, then `sendResource({...})` for each resource |
| Telemetry sample | `sendValue(node, res, value, Quality::VALID, stateVersion)`, or for a sensor fault, `sendInvalidValue(node, res, stateVersion)` |
| Heartbeat | `sendHeartbeat(node, bootId, rssi)` |
| COMMAND_RESULT (M12 `CommandResult`) | `sendCommandResult(id, Status(result.status), result.appliedValue, result.stateVersion)` |
| Text for the dashboard terminal | `sendLog(LogLevel::INFO, "…")` (no secrets) |

```cpp
// {node, res, kind, label, unit, scale, min, max, writable, provider_id}
home::unoq::sendResource({257, 1, "temperature", "Temperature", "°C", 100, -4000, 8500, false, 257});
home::unoq::sendResource({257, 2, "cover", "Window", "°", 1, 0, 90, true, 257});
```

- **Values** are contract scaled integers: temperature in centi-°C (`scale` 100), humidity in centi-%RH, brightness in basis points, booleans as 0/1.
- **Kinds:** temperature, humidity, light, cover, presence, alarm, setpoint, tilt, input, node_health.
- **Sliders:** only **light**, **cover** and **setpoint** get one, and only when `writable` is true and `min < max`.
- **Rooms:** a room appears the first time a verified record arrives from its node.
- **Boot ID and state version:** commands carry the boot ID and state version the user saw, and the UNO Q refuses stale ones. Send the current `stateVersion` with every value, and send `sendNodeInfo` again with the new `bootId` after a node reboots.
- **Refresh:** re-send node info and resources every few minutes, because the UNO Q app may have restarted.
- **Threads:** all `send…()` functions are task-safe. **Don't call them from the ESP-NOW receive callback or an ISR.**
- **Status enums:** `home::unoq::Status`, `Quality` and `Action` use the same numbers as Member 2's `home::WireStatus`, `Quality` and `Action`, so a cast converts between them.

### 5.5 Commands: the full path

```
Dashboard ─► POST /api/v1/commands ─► UNO Q checks: writable, SET allowed, value in [min,max], boot + state version current,
                                       gateway and room online, TTL ≤ 10 s  ─► 202 QUEUED
UNO Q ─M15 COMMAND─► gateway ─► sendCommand(cmd): M12 encode, M05 seal, comms.enqueue() ─► room applies (M12 CommandService)
room ─COMMAND_RESULT─► handleVerified() ─► home::unoq::sendCommandResult(id, APPLIED, value, sv)
Dashboard terminal: "Command 65f1b8f7… APPLIED → Light level = 65 %"
```

`home::unoq::Command` carries everything Member 2's 50-byte `home::Command` needs:
- `command_id[16]`, plus `resource_id()` (node × 65536 + resource).
- `action`, `value`, `expected_boot`, `expected_state_version` and `lease_ms`.
- `ttl_ms` and `received_ms`, from which you derive the owner deadline.

If no result arrives within TTL + 5 s, the dashboard shows **UNKNOWN**. It never shows APPLIED unless the room's result says APPLIED.

---

## 6. UART record reference (gateway ⇄ UNO Q)

You only need this for debugging; both sides are done.

- **Framing:** Member 1's `home::serial` (M15). Each frame is COBS-encoded and ends with `0x00`. Decoded, it is `version u8 = 1 | type u8 | length u16 | seq u32 | payload (≤ 256) | CRC32C u32`, big-endian.
- **Strings:** `str8` means a `u8` length followed by that many UTF-8 bytes.
- **Type `0x01`** is reserved for `home::serial::wrapSealed` sealed frames.

| Type | Direction | Payload (big-endian) |
|---|---|---|
| `0x20` HELLO | G01 → UNO Q | `boot u64, firmware str8` |
| `0x21` GW_STATUS (every 2 s) | G01 → UNO Q | `uptime_ms u32, boot u64, flags u8 (bit0 security ready, bit1 self-test), rx u32, accepted u32, rejected u32, consumed u32, queue_drops u32, link_errors u32, firmware str8` |
| `0x30` NODE_INFO | G01 → UNO Q | `node u16, boot u64, descriptor_rev u32, room str8, firmware str8` |
| `0x31` RESOURCE | G01 → UNO Q | `node u16, res u16, provider u16, flags u8 (bit0 writable), scale i32, min i32, max i32, kind str8, label str8, unit str8` |
| `0x32` VALUE | G01 → UNO Q | `node u16, res u16, quality u8 (0 VALID, 1 STALE, 2 INVALID, 3 UNSYNCED), has_value u8, value i32, state_version u32` |
| `0x33` HEARTBEAT | G01 → UNO Q | `node u16, boot u64, rssi i8` |
| `0x34` COMMAND_RESULT | G01 → UNO Q | `command_id[16], status u16 (contract enum), applied_value i32, state_version u32, detail str8` |
| `0x35` REJECT | G01 → UNO Q | `has_node u8, node u16, mac[6], reason str8` |
| `0x36` LOG | G01 → UNO Q | `level u8 (0 INFO, 1 WARN, 2 ERROR), text str8` |
| `0xA0` POLICY | UNO Q → G01 | `registry_rev u32, count u8, node u16 × count` (removed nodes; sent on change and every 10 s) |
| `0xA1` COMMAND | UNO Q → G01 | `command_id[16], node u16, res u16, action u16, value i32, expected_boot u64, expected_state_version u32, lease_ms u32, ttl_ms u32` |
| `0xA2` SELFTEST | UNO Q → G01 | `on u8` |

Records must have exactly the stated length; anything else is dropped and counted. The type codes in `display/AetherDashboardApp/python/main.py` and `components/unoq_link/src/unoq_link.cpp` must stay in sync.

---

## 7. UNO Q behaviour, for reference

- **API (port 7000, same origin as the page):** `GET /api/v1/health`, `/rooms`, `/resources?room_id=`, `/resources/{id}/state`, `POST /commands`, `GET /commands/{id}`, `POST /admin/nodes/{id}/approve`, `POST /admin/nodes/{id}/revoke`, `GET /gateway/log?since=`, `POST /gateway/selftest`.
- **Resource IDs:** `n<node>-r<resource>`, for example `n257-r2`. `resource_num` holds the contract uint32.
- **Room status:** online while verified data arrives at least every 30 s. Values older than 60 s show **STALE**. The gateway shows offline after 6 s without a frame.
- **REMOVE:** blocks the node on the UNO Q and in the gateway (POLICY). **ADD ESP-NOW NODE** with the same ID unblocks it or renames it. The registry survives restarts.

---

## 8. Testing

### 8.1 Without room ESPs (proves wiring, UNO Q app and dashboard)

1. Run the v7 app and open the dashboard. Type `status` in the terminal: you should see *Gateway ONLINE* and *security module NOT ready*.
2. Type `gateway selftest on`. A room **SELF-TEST (simulated)** appears, with a temperature reading and a light slider.
3. Move the slider and press **SET**. The terminal shows `QUEUED`, then `APPLIED`, and the value updates.
4. Click **REMOVE** on the room: it disappears and stays hidden. Then **ADD ESP-NOW NODE** with ID `65000` and a name: it comes back with that name.
5. Type `gateway selftest off`. The room goes offline after about 30 s. Self-test is also off after every gateway reset.

Node ID **65000** is reserved for the self-test room. Its data is generated on the gateway, never comes from the radio, and is clearly labelled.

### 8.2 Acceptance demo (project checklist)

1. A node with a wrong key is rejected: the terminal shows `…rejected a frame from …: AUTH`, and no data appears.
2. A provisioned node appears as its room, with live values.
3. A command shows `QUEUED`, then `APPLIED` (or the owner's `REJECTED_…` status).
4. Pulling the UART wires shows *Gateway ESP link lost* within about 6 s, and reconnecting recovers by itself.
5. **REMOVE** keeps a node hidden while it's still transmitting.

### 8.3 Troubleshooting

| Symptom | Check |
|---|---|
| GATEWAY OFFLINE | Wiring is D6→D0, D7←D1 and GND. Gateway flashed. Baud 115200 on both sides. Only one Aether app running. |
| `status` shows CRC errors or sequence gaps climbing | Loose jumper or missing ground |
| Security module NOT ready | `composeSecurity()` still returns `ClosedSecurity`, `KeyStore`/`KeyBank` aren't provisioned, or `Communications::begin()` failed |
| A room never appears | It hasn't joined: its NodeId, DeviceKey8 and MAC aren't in the KeyBank, or are blocked |
| Room appears but has no slider | Kind isn't light/cover/setpoint, not writable, or `min ≥ max` |
| Commands get HTTP 409 | The node isn't sending its current `stateVersion` or `bootId` |
| Commands end as UNKNOWN | No `sendCommandResult()` within TTL + 5 s |
| Gateway build fails on `espnow.cpp` | You're not on ESP-IDF **v5.2.3**; COMMS requires it |

---

## 9. Instructions for an AI assistant

> You are finishing the ELEC520 G01 gateway. Read this README, `COMMS/README.md`, `docs/security/README.md`, `targets/N01/main/main.cpp`, `targets/G01/main/gateway_security.hpp` and `gateway_security.cpp`, `components/unoq_link/include/home/unoq_link.hpp`, and the headers in `components/security/include/home/` (`comms_security_adapter.hpp`, `security.hpp`, `contract_v1_types.hpp`) plus `components/commands` and `components/discovery`. Fill in the TODOs in `targets/G01/main/gateway_security.cpp` only: `composeSecurity()` (G01 as Simple8 Gatekeeper with a KeyBank, following N01), `loadEspNowConfig()`, `handleVerified()` and `sendCommand()`, following sections 5.1–5.5. Add the security components to `REQUIRES` in `targets/G01/main/CMakeLists.txt`. Do not modify `COMMS/`, `components/unoq_link`, `gateway.cpp`, `selftest.cpp` or anything under `display/`. Do not invent new security mechanisms. Never log or forward key material. Keep the fail-closed behaviour. Verify with `idf.py -C targets/G01 -B build-g01 build` on ESP-IDF v5.2.3 (target esp32c6).
