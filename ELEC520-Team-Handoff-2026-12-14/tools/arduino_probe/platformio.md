# Arduino toolchain probe

The probe uses the pinned [pioarduino 55.03.38-1 release](https://github.com/pioarduino/platform-espressif32/releases/tag/55.03.38-1) with Arduino ESP32 3.3.8. Run `pio run -d tools/arduino_probe -e xiao_c6` and `pio run -d tools/arduino_probe -e wroom` separately. The generic WROOM environment assumes a classic ESP32 dev board. Identify the exact module before selecting flash settings.

On Windows with spaces in the checkout path, set `$env:PLATFORMIO_BUILD_DIR = Join-Path $env:TEMP 'elec520-probes-55-03-38'` first, where the resulting directory has no spaces. Use a different build directory for the actual room firmware.
