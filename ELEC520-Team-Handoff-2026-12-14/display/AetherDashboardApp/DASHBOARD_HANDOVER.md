# Aether dashboard handover

The UNO Q serves the six-page dashboard from `assets/` through the official `arduino:web_ui` Brick already declared in `app.yaml`. The existing Python app provides the REST API and communicates through the UNO Q sketch and G01 over UART. WROOMs can receive N03 sensor traffic directly over configured ESP-NOW paths. The topology distinguishes those configured paths from visibility reported to H01.

This follows the Arduino App Lab asset layout demonstrated by [Color your LEDs](https://github.com/arduino/app-bricks-examples/tree/main/inspirational/platform_unoq/color-your-leds) and the [WebUI Brick reference](https://github.com/arduino/app-bricks-py/tree/main/src/arduino/app_bricks/web_ui). The current ELEC520 Python app registers REST routes. The visible dashboard reads one combined snapshot every 2.5 seconds. Older controllers use the health and rooms routes. The browser polls command results while queued and requests logs when Network diagnostics are open. Navigation keeps the same document and refresh cycle.

## Local preview

From the repository root, start the Windows preview in the background with `./Start-Dashboard.ps1 -Open`. Use `./Start-Dashboard.ps1 -Stop` to stop it. If Python is installed outside the normal locations, pass `-Python 'C:\path\to\python.exe'`.

For a foreground preview or a custom scenario, run this from `display/AetherDashboardApp`:

```powershell
python -B preview/preview.py
```

Open [http://127.0.0.1:7080](http://127.0.0.1:7080). The loopback server labels the UI **Simulation preview** and uses isolated fixtures. Restart it to reset simulated changes. Use `--port 7081` to change the port or `--scenario stale` to open a specific fixture. See [preview.py.md](preview/preview.py.md) for scenarios and live fixture switching.

## UNO Q deployment

1. Connect to the UNO Q in Arduino App Lab and open the installed ELEC520 application. Back up the app and retain the deployment's existing configuration.
2. For an existing installation of this Python revision, replace the files in its `assets/` directory with `index.html`, `dashboard.css`, `dashboard.js`, `controller.js`, `model.js` and `pages.js` from this checkout.
3. For a fresh import, create a ZIP from the app root containing `app.yaml`, `assets/`, `python/` and `sketch/` at the top level. Include the current `python/main.py`, `python/admission.py` and `python/history_store.py`. Keep preview files, screenshots, local data and provisioning material outside the archive. In App Lab, choose **Apps → + → Import or install App** and select the ZIP. The archived `AetherDashboardApp_v7.zip` predates this redesign.
4. Stop any older dashboard instance using port 7000, then select **Run**. Open the WebUI address shown by App Lab, normally `http://<uno-q-hostname>.local:7000` or `http://<board-ip>:7000`. The default controller address is the same origin. For a previously installed browser profile with another controller address, clear it in Settings to restore same-origin operation.

See the [Arduino App Lab app guide](https://docs.arduino.cc/software/app-lab/apps/manage-apps) for supported import workflows.

On the 13 December bench, Windows used ADB over UNO Q interface `2341:0078` and App CLI 0.14.1. The staged ZIP at `build-h01/AetherDashboardApp-UART-Bench.zip` has a distinct manifest name and contains just the app manifest, six frontend assets, three Python modules and two sketch files. This kept v6 and v7 and their data installed. After approval, copy the ZIP to the board, run `arduino-app-cli app import /tmp/AetherDashboardApp-UART-Bench.zip`, then `arduino-app-cli app start user:aetherdashboardapp-uart-bench`. Verify with `arduino-app-cli app ps` and `arduino-app-cli app ports user:aetherdashboardapp-uart-bench`. Via USB, `adb -s 1937248632 forward tcp:17000 tcp:7000` exposes the board app on [localhost:17000](http://127.0.0.1:17000/). Existing production configuration stays with the existing apps. For a later replacement, export the old application and its data with `app export --include-data`, storing any private material outside tracked paths. [Arduino App CLI guide](https://docs.arduino.cc/software/app-lab/cli/cli)

## Preserved interfaces

All paths below are under `/api/v1`.

| Method and path | Usage |
|---|---|
| `GET /health`, `GET /rooms` | Controller and gateway status, device discovery, capabilities, quality and resource values |
| `GET /resources`, `GET /resources/{resource_id}/state` | Existing per-room resource and per-resource state queries remain available to clients. The dashboard reads nested resources in `/rooms`. |
| `POST /commands`, `GET /commands/{command_id}` | Existing `SET` body with owner boot ID, state version, TTL, scaled integer value and lease. Production binary lights use the advertised step and zero lease. Results drive command feedback. |
| `POST /admin/nodes/{node_id}/approve`, `POST /admin/nodes/{node_id}/revoke` | Register, rename while preserving the room ID, block with confirmation, and re-register by known ID |
| `GET /gateway/log?since=…`, `POST /gateway/selftest` | Cursor-based, filtered event display and existing self-test request |

Node authentication, UART framing, G01/room firmware and independent physical control use the existing implementation. Browser-saved controller addresses and camera feeds retain their existing storage keys.

## Available data and interface gaps

| Feature | Current presentation and backend data needed |
|---|---|
| Windows, position and local inputs | Production WROOMs report a commanded target and expose it read-only. Open-window counts require contact feedback. Measured servo position, physical input state and override activity need reported resources. |
| Environmental history | The browser displays one sample per sensor per minute for up to 24 hours in the current session. Durable outage history needs a read endpoint for H01's stored readings and timestamps. Pressure appears only if a device reports it. Soil ADC is displayed in raw counts where no calibration is supplied. |
| Automation | Shows the current WROOM source profile defaults. Live rule enablement, activity, override expiry and threshold editing need explicit telemetry or configuration endpoints. Low-light automation has no verified implementation in this app. |
| Network | Shows H01's reported primary role, G01 visibility/security readiness, known and discovered nodes, radio/UART counters, and history acknowledgement/drop counts. Per-peer radio health, live LoRa/fallback, failover events, delivery rate and dynamic coordinator identity need direct telemetry. |
| Device registry | Shows visible nodes and reported verification evidence. The backend can revoke or re-approve a known ID, but it has no blocked-list endpoint. The browser lists successful block requests made from that browser and can re-register a known ID. Hardware settings use the device configuration. |

## Verification

- **Protocol** — `python -B -m unittest discover -s tests/protocol -v` from the repository root passed all 22 tests, including 12 dashboard UART cases.
- **Browser** — Headless Chrome exercised all six pages at 1920×1080, 1366×768, 1024×768 and 390×844. Checks covered navigation without reload, overflow, sidebar and mobile menu, live readings, offline and stale devices, reconnect, missing data and empty history, long names, dynamic discovery, chart filters, diagnostic logs, command acknowledgements and rejection, cancel and confirm for blocking, and re-registration.
- **Visual** — Review the labelled fixture captures for [Overview](preview/screenshots/overview.png), [Rooms](preview/screenshots/rooms.png), [Environment](preview/screenshots/environment.png), [Automation](preview/screenshots/automation.png), [Network](preview/screenshots/network.png), [Settings](preview/screenshots/settings.png) and [mobile Overview](preview/screenshots/overview-mobile.png).
- **Hardware** — App Lab import, live board operation and physical outputs are pending bench verification.

The separate Snapshot build is staged under output/dashboard. The ZIP imports as **Aether Room Dashboard Snapshot**. During a future UNO Q comparison, stop the running bench app before starting Snapshot so both apps have exclusive access to the UART bridge in turn. To roll back, stop Snapshot and start UART Bench.
