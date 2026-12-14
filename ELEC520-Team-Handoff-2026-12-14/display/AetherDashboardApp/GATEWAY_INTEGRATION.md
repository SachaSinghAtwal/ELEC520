# Gateway ESP32-C6 ↔ UNO Q link

The full guide, including the record reference and the communications/security integration steps, is the repository's root `README.md`. This page summarises the UNO Q side of the link.

## Wiring

| Gateway ESP32-C6 (XIAO) | UNO Q | Signal |
|---|---|---|
| D6 (GPIO16, TX) | D0 (RX) | ESP → UNO Q |
| D7 (GPIO17, RX) | D1 (TX) | UNO Q → ESP |
| GND | GND | common ground |

- **Link settings:** UART 115200 8N1, 3.3 V logic.
- **UNO Q pins:** on the UNO Q, D0/D1 are `Serial1` (USART1) on the STM32. That UART is also the Zephyr console, so a few boot messages appear on D1. The framing rejects them.

## Path through this app

1. **`sketch/sketch.ino`** (STM32) is a byte pipe. It sends UART bytes to Python as hex with `Bridge.notify("gw_rx", hex)`, and Python writes back with `Bridge.call("gw_tx", hex)`. Both use chunks of up to 60 bytes, because the Bridge RPC buffer is 256 bytes.
2. **`python/main.py`** decodes M15 frames and records, keeps the room/resource registry, and serves `/api/v1` on port 7000. That's the same origin as the page.
3. **`assets/index.html`** reads `/api/v1/health`, `/rooms` and `/gateway/log`, and posts commands to `/commands`.

## Framing (M15 serial_link)

- The framing is Member 1's `home::serial` (`COMMS/components/serial_link`). Each frame is COBS-encoded and ends with `0x00`. Decoded, it is: `version u8 = 1 | type u8 | length u16 | seq u32 | payload (≤ 256 bytes) | CRC32C u32`, all big-endian.
- The payloads are explicit big-endian records. Their type codes are `0x20`–`0x36` from the gateway and `0xA0`–`0xA2` to the gateway, listed in the root README section 6. Type `0x01` is reserved for sealed frames.
- On the ESP they're produced by `components/unoq_link`. The two sides must stay in sync.

## Behaviour

- **Rooms:** a node appears as soon as the gateway forwards verified data from it (`AUTO_ADD_VERIFIED_NODES = True`). It's named with its reported room label, or the name given with **ADD ESP-NOW NODE**.
- **REMOVE:** blocks the node both here and in the gateway, until it's registered again. The registry is saved in `data/registry.json`.
- **Timeouts:** a room shows offline after 30 s without verified data, and a value is marked STALE after 60 s. The gateway shows offline after 6 s without a frame.
- **Commands:** the API checks the resource is writable, the value is in range, the boot ID and state version are current, and the TTL is at most 10 s. A command stays `QUEUED` until the owner's result arrives. If nothing arrives by TTL + 5 s it becomes `UNKNOWN`, and it is never reported `APPLIED` without the gateway saying so.
