# AETHER Room Dashboard (Arduino App Lab)

The app is **`AetherDashboardApp_v7.zip`** in this folder.

## Install and open

1. In Arduino App Lab, select **Apps**, then **+**, then **Import or install App**, and choose the zip.
2. Open the app and click **Run**. Stop any older Aether dashboard first, because they all use port 7000.
3. Open the dashboard:
   - **Any device on the same Wi-Fi as the UNO Q:** **[http://10.119.119.12:7000](http://10.119.119.12:7000)**.
   - **The laptop connected to the UNO Q by USB, with App Lab open:** **[http://127.0.0.1:7000](http://127.0.0.1:7000)**.

   `127.0.0.1` always means "this device". Only on the App Lab laptop is it redirected over USB to the UNO Q, so other devices must use the UNO Q's network address. That address can change when the UNO Q reconnects to Wi-Fi; App Lab shows the current one when the app starts. The root [README.md](../README.md) has troubleshooting steps.

## What v7 contains

- **Web page, room registry and `/api/v1`:** run on the UNO Q's Linux processor.
- **A small byte pass-through sketch:** runs on the UNO Q's microcontroller. It links pins D0/D1, which are wired only to the microcontroller, to the gateway ESP32-C6.

## Other files

- **Source:** [AetherDashboardApp/](AetherDashboardApp/). Link details are in [AetherDashboardApp/GATEWAY_INTEGRATION.md](AetherDashboardApp/GATEWAY_INTEGRATION.md).
- **Project overview, gateway firmware and the communications/security integration guide:** the repository's root [README.md](../README.md).
- **Older versions (v1–v6) and `aether_display.c`/`.h`:** not part of the repository. They have no backend and are superseded by v7.