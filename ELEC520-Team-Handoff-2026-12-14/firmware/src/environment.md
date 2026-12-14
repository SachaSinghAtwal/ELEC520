# N03 local sensor acquisition

N03 uses D4/GPIO22 for SDA and D5/GPIO23 for SCL. D1 is reserved for radio DIO0. The bench BMP280 at 0x76 has no humidity channel. A0 requires a separate soil probe. Sample raw 12-bit soil ADC every two seconds and identify the environment sensor by register 0xD0 at address 0x76 or 0x77. The BME280 emits humidity in centi-%RH and both devices emit centi-°C. Readings that are nonfinite or out of bounds are omitted. Serial output is for local bring-up.

Each acquisition emits a validity mask and values to the authorised bridge and WROOM subscribers, and contributes once to rolling history. N03 is the sole backup coordinator for this topology.

On 14 December the BMP280 returned a valid ID with ctrl_meas at zero and reset data in the temperature and pressure registers. The library still returned a plausible 24.57 °C. Require normal mode and temperature oversampling before accepting a BMP280 sample. Retry discovery at the next sampling interval if this check fails.
