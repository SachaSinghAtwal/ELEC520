# N01 local I/O diagnostic

Build with the same PlatformIO environment as the room firmware.

```powershell
pio run -d tools/n01_bench
```

The diagnostic has no radio or NVS code. It holds GPIO16 high to disable PCA9685 output and checks for an I2C acknowledgement at 0x40 without writing any PCA registers. Keep the external OE pull-up fitted so the output also stays disabled during reset.

Send a question mark over serial at 115200 baud. Compare the idle readings with the output while each button is held. GPIO32 and GPIO33 are active low. The diagnostic drives GPIO13 while GPIO32 is held. This temporary bench mapping leaves the production button assignments and servo calibration untouched.
