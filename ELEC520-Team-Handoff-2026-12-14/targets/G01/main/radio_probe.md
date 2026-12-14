# G01 RA-02 SPI check

Build the legacy ESP-IDF target with `-DG01_RADIO_PROBE=ON` for a one-shot startup check. Use `-DG01_RADIO_PROBE=OFF` for later normal builds in the same build directory. Preserve the installed partition layout and bootloader as described in the [hardware test procedure](../../../docs/testing/HARDWARE_TESTS.md).

The probe reads the SX127x version register 32 times over SPI2, mode 0, at 1 MHz. It reports the outcome through H01's gateway log. It sends no register writes or RF packets. The version test covers the SPI data, clock and chip select path. Reset, DIO0 and on-air performance need separate verification. [Semtech register map, page 92](https://datacapturecontrol.com/docs/datasheets/sx1276-sx1277-sx1278-sx1279-datasheet.pdf#page=92)
