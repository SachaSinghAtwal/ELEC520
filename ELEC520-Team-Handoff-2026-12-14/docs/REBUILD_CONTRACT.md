# ELEC520 rebuild integration contract

Student review is pending. This document freezes the baseline interfaces and identifies the decisions that must land before production radio or output integration.

| Device | Proposed wire node | Runtime and responsibility |
|---|---:|---|
| G01 | 1 | XIAO C6 bridge and preferred coordinator |
| H01 | 769 | UNO Q STM32 UART/RPC adapter and Linux dashboard, admission and history |
| N01 | 257 | ESP32-WROOM local controls and Room A owner |
| N02 | 258 | ESP32-WROOM local controls and Room B owner |
| N03 | 259 | XIAO C6 environment owner and sole initial backup |

The historical N01 C6 target remains a distinct build. Node 65000 remains the simulated G01 room. The host uses global resource IDs `node * 65536 + resource` and web IDs `n<node>-r<resource>`. Use owner-relative resource 1 for light and 2 for commanded window in the WROOM profiles. Use 1 for centi-°C, 2 for centi-%RH (BME280 only) and 3 for raw soil ADC on N03. Use scale 100 for light basis points, temperature and humidity, scale 1 for commanded degrees and raw ADC. Board profiles must carry actual bounds and calibration before output enable.

- Keep COMMS versioned envelopes within 200 bytes and 148 bytes of payload at the existing router boundary. Six peers and six encrypted slots are configured ceilings to verify on firmware. Use stable node, boot and sequence identities for telemetry, events and history. Preserve a command's 16-byte ID across transports. A command is applied at its owner only after permission, expected boot/state version, value bounds and TTL checks. Link acknowledgements indicate delivery only. Return the owner's application result to the dashboard.
- Keep existing M15 over [crossed GPIO16→D0 and GPIO17←D1](HARDWARE.md#g01-to-h01-uart), 115200 8N1 and shared ground. Record fields and statuses are defined in the repository README. Preserve dashboard API and UART self-test. Treat the existing policy record as a dashboard block-list update. It does not authenticate new membership or provision keys.
- Sample environment every 2 s, publish live status every 1 s and send button events immediately. Preserve sample age and quality across repeats. Use one-second authenticated heartbeats, suspect at 3 s, offline at 5 s and target backup takeover within 10 s. Only authenticated G01 may automatically reclaim coordination. Admission is exclusive to H01 and closes during host loss. Reject stale authority and policy revisions before they affect cached permissions.
- Start history with separate bounded event and ten-second sample window queues. Use sums and valid counts for the mean and carry extrema and latest with sample time/quality. An authenticated storage acknowledgement is required for deletion. Live traffic takes precedence and only current commands reach actuators.
- The current Simple8 credential, XOR and keyed CRC are historical. The H01 admission service now implements a bounded HMAC-SHA256 challenge, proof and grant with per-device credentials and MAC, boot and request binding. Its [wire format](../display/AetherDashboardApp/python/admission.md) is ready for a room client and relay. Production readiness also requires secure peer provisioning, receiver-side authorization, distinct attributable strike handling, persistent revocation and negative tests before enabling remote outputs. The production radio security envelope, authentication of wired policy updates and provisioning lifecycle remain open.

The lead owns this contract and the shared configuration until work is assigned by file. Candidate GPIO and servo ranges require actual board checks before driver enable. Keep local buttons independent of the radio and document manual override duration and expiry behavior in the eventual room profile.

The room state reference uses 24 °C close, 26 °C open, a 30-second window override and a 3-second maximum sample age in its tests. At expiry it holds position until the next eligible sample. These are review values. The room owner must apply a calibrated output profile on each installed servo.

## Recovered production interfaces

The [Arduino commissioning guide](../firmware/platformio.md) defines the provisioned trust material. [G01](../firmware/src/bridge.md) uses signed M15 extensions for production records and preserves the original self-test interface separately. The Arduino radio session uses a provisioned ESP-NOW pair and an application HMAC bound to monotonic boot and sequence. H01 alone admits an identity; G01 distributes signed membership over ESP-NOW and N03 can coordinate only the existing cached membership. The production WROOM accepts a binary light SET of 0 or 10000 with no remote lease. The receiver checks the translated owner deadline, boot and state version before applying it. Window targets remain read-only at H01.

The [history wire format](../firmware/include/history_wire.md) encodes separate window and event records. SQLite ACKs identify a node, boot and sequence. The LoRa essential fallback is room-to-G01 live status with the same authenticated peer header and replay cursor as ESP-NOW. The [session record](SESSION_STATE.md) tracks validation and bench limitations.
