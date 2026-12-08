# AETHER Room Dashboard v7 (Arduino App Lab app for the UNO Q)

This one app runs the whole UNO Q side of the system:

| Part | Runs on | Job |
|---|---|---|
| `sketch/sketch.ino` | UNO Q microcontroller (STM32) | Passes text between the gateway ESP32-C6 (D0/D1 UART) and Linux |
| `python/main.py` | UNO Q Linux | Room registry and the `/api/v1` API; checks every command |
| `assets/index.html` | Browser (served on port 7000) | Rooms, camera feeds and the command terminal |

## Install

1. In Arduino App Lab, select **Apps**, then **+**, then **Import or install App**, and choose `AetherDashboardApp_v7.zip`.
2. Open the app and click **Run**. App Lab compiles and flashes the sketch and starts Python.
3. Open **http://10.119.119.12:7000** from any device on the same Wi-Fi as the UNO Q (the address can change when it reconnects; App Lab shows the current one). On the laptop running App Lab, **http://127.0.0.1:7000** also works, but only there, because App Lab redirects that address over USB. No API address needs to be entered.
4. If an older Aether dashboard is running, stop it first, because only one app can use port 7000.

## Using it

- **Rooms:** gateway-verified ESP nodes appear on their own, named with the room label they report. **ADD ESP-NOW NODE** pre-registers or renames a node by its numeric ID. **REMOVE** hides and blocks a node until it's added again.
- **Terminal:**
  - `help` lists the commands.
  - `status` shows the gateway, security module and link counters.
  - `list` shows resource IDs.
  - `set n257-r2=40` sets a writable resource.
  - `gateway selftest on` / `off` turns the simulated test room on or off.
- **Commands:** sliders and `set` show each command as QUEUED, then its final result (APPLIED, REJECTED_…, or UNKNOWN on timeout).
- **Cameras:** **ADD FEED** takes a browser-playable stream URL (MJPEG, MP4 or HLS). Feeds are stored in the browser.

## Gateway link

See [GATEWAY_INTEGRATION.md](GATEWAY_INTEGRATION.md) for wiring, framing and behaviour. The full guide for the communications/security owners is the repository's root `README.md`. The gateway firmware is in `targets/G01` and `components/`.
