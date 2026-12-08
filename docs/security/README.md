# ELEC520 Security (Simple8 Per-Device + Gatekeeper KeyBank)

Each room ESP32 has a unique 8-bit key (`DeviceKey8`, `0x01..0xFF`) and its 6-byte Wi-Fi STA MAC (`MacAddr`). Unverified ESP32s are blocked from the ESP-NOW and 433 MHz LoRa network until approved against the Arduino / Gatekeeper `KeyBank`.

## Flow

1. **Gatekeeper KeyBank**: Gatekeeper holds `(node_id, device_key8, mac, allowed)` for authorized ESP32s (`components/security` `KeyBank`, `COMMS/Arduino/LoRa_Comms_Test/TestConfig.h`, `services/security_py/m05_security.py`).
2. **Join (`0x94 JOIN_REQ` / `0x95 JOIN_RESP`)**:
   - `JOIN_REQ` (19 B): `ver(1)=1 | 0x94 | flags(2)=0 | src(2) | gatekeeper(2) | key8(1) | mac(6) | seq(2) | crc16(2)`
   - `JOIN_RESP` (13 B): `ver(1)=1 | 0x95 | flags(2)=0 | gatekeeper(2) | src(2) | decision(1: 1=ALLOW, 0=BLOCK) | seq(2) | crc16(2)`
   - Unknown nodes, wrong keys, wrong MACs, or blocked entries receive `BLOCK` and fail `M05AdmissionPolicy`.
3. **Data Frames (`MessageType = 1..12`, `14 + N` B)**:
   - `ver(1)=1 | type(1) | flags(2) | src(2) | dst(2) | seq(2) | len(2) | xor8(payload) | crc16(2)`
   - Verified with per-device 8-bit XOR stream, `CRC-16/CCITT-FALSE` (`poly=0x1021`, `init=0xFFFF` seeded with `device_key8`), and a 64-frame replay window over both ESP-NOW and LoRa (`M05SecureChannel` + `M05LoRaPeerResolver`).

## Verify

```powershell
# C++17 host unit tests + COMMS integration (Windows + Zig + bcrypt)
powershell -NoProfile -File tools\host_build.ps1 -Test tests\unit\test_m05_security.cpp -Extra components\security\src\security.cpp,components\security\src\comms_security_adapter.cpp,COMMS\components\router\src\router.cpp,COMMS\components\lora\src\lora.cpp,COMMS\components\lora\src\ra02.cpp,COMMS\components\lora\src\airtime_ledger.cpp,COMMS\components\protocol\src\protocol.cpp

# Python reference check
python tests\protocol\test_vectors.py

# ESP-IDF v5.2.3 ESP32-C6 build (targets/N01)
idf.py -C targets/N01 build
```
