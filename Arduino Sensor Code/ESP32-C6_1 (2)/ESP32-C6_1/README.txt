# README â ELEC520 Environment A
## ESP32-C6 Environmental Monitoring System

### 1. Project Overview

This project is part of the ELEC520 Room Automation project.

Environment A is an environmental monitoring subsystem designed to collect sensor data using an ESP32-C6 microcontroller.

The current system consists of:
- ESP32-C6 microcontroller.
- BMP280 temperature and atmospheric pressure sensor.
- Capacitive soil moisture sensor.
- Arduino IDE programming environment.
- Serial Monitor for displaying sensor readings.

The eventual intention is to make the sensor readings available to the wider room automation system through ESP-NOW communication.

---

### 2. Hardware Used

| Component | Description |
|---|---|
| Microcontroller | Seeed Studio XIAO ESP32-C6 |
| Environmental sensor | GY-BME/P280 breakout, identified electronically as BMP280 |
| Soil sensor | Capacitive soil moisture sensor |
| Programming software | Arduino IDE |
| Communication | IÂ²C |
| Wireless communication (planned) | ESP-NOW |

**Important sensor identification:**

The environmental sensor was initially believed to be a BME280. However, testing using its identification register confirmed:

- IÂ²C address: `0x76`
- Chip ID: `0x58`
- Actual sensor: BMP280

The BMP280 measures temperature and atmospheric pressure. It does not measure humidity.

Do not use the Adafruit BME280 library for this sensor.

---

### 3. Wiring Configuration

#### 3.1 BMP280 to XIAO ESP32-C6

| BMP280 pin | ESP32-C6 pin | GPIO |
|---|---|---|
| VCC | 3V3 | 3.3