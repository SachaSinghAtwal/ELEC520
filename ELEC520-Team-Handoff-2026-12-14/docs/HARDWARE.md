# Current hardware

Windows enumeration on 14 December 2026 used connected PnP device and interface IDs. COM numbers may change on reconnect.

| Label | Device | Windows evidence |
|---|---|---|
| H01 | Arduino UNO Q, hostname `Jeff` | `2341:0078`, MI_01 USB serial COM3, MI_00 ADB, USB serial `1937248632` |
| G01 | Seeed Studio XIAO ESP32-C6 | `303A:1001`, MI_00 USB serial COM4, MI_02 USB JTAG/serial debug, USB serial `B4:3A:45:8A:93:CC`. The ESP VID/PID identifies the chip's USB function. The supplied board label identifies the XIAO. |
| Two wireless receivers | USB HID composite devices | Two present parent instances of `3434:D030`, ending in `5&11829d00&0&4` and `5&11829d00&0&8`. Their HID interfaces have no COM assignment. |
| N03 | XIAO ESP32-C6 | COM5, USB 303A:1001, serial 98:A3:16:8F:CA:88 |
| N01 | ESP32-WROOM | COM11, MAC D4:8C:49:56:E9:0C. Room 257 on G01 COM10 and H01 COM9 at 17:51 UTC. LoRa and servo PWM disabled. |
| N02 | ESP32-WROOM | Operator reports a broken USB port and an RA-02 fitted. MAC and wiring unverified. |

## G01 to H01 UART

G01 D6/GPIO16 TX → UNO Q D0 RX. G01 D7/GPIO17 RX ← UNO Q D1 TX. Shared ground and 3.3 V logic, 115200 8N1. G01 uses UART1 and H01 uses STM32 `Serial1`. G01 USB debug/programming uses USB Serial/JTAG. This map supersedes archived assignments.

## G01 RA-02

| Signal | XIAO pin |
|---|---|
| RST | D1 / GPIO1 |
| NSS | D5 / GPIO23 |
| MOSI | D10 / GPIO18 |
| SCK | D8 / GPIO19 |
| DIO0 | D0 / GPIO0 |
| MISO | D9 / GPIO20 |

Signal assignments are user-confirmed. The SPI driver polls, so DIO0 is recorded and unused by the driver. On 13 December the operator confirmed RA-02 VCC and GND connect to UNO Q 3.3 V and GND. The XIAO shares ground and its regulator output is isolated. The SPI check passed. Before RF use, check supply stability under the intended load, antenna and permitted operating settings. [XIAO pin map](https://wiki.seeedstudio.com/xiao_esp32c6_getting_started/) · [UNO Q manual](https://docs.arduino.cc/tutorials/uno-q/user-manual)

On 13 December the operator confirmed a fitted 433 MHz antenna rated at most 5 dBi and lab approval for 433.92 MHz, 125 kHz bandwidth, SF7, CR 4/5, nominal +2 dBm conducted and at least eight seconds between packets. At this gain the nominal upper estimate is +7 dBm EIRP before cable loss. Actual radiated power and the rail voltage during TX require instrumentation. [Ofcom IR2030/1/10](https://www.ofcom.org.uk/siteassets/resources/documents/spectrum/interface-requirements/ir-2030.pdf?v=415472#page=17)

## N03 wiring, 14 December

N03 supplies its RA-02 from its 3.3 V and ground pins. The operator confirmed the antenna. Reported RST D2/GPIO2, NSS D3/GPIO21, SCK D8/GPIO19, MOSI D9/GPIO20, MISO D10/GPIO18 and DIO0 D1/GPIO1. SPI uses explicit pin arguments. N03 NVS order SCK/MISO/MOSI/NSS/RST is 19,18,20,21,2. The GY-BM E/P280 uses SDA D4/GPIO22 and SCL D5/GPIO23. No soil probe has been reported.

## 14 December follow-up

The operator corrected a loose connection and confirmed a new direct ground jumper between G01 and the UNO Q ground serving the RA-02. Previously they shared ground through USB only. Retain separate 3.3 V outputs. The BMP280 at 0x76 now returns changing samples. G01 and N03 passed six alternating LoRa packets and one authenticated fallback packet with the revised driver. This test did not measure voltage or RF output.

## WROOM-01 arrival

Windows detected the connected CP2102 adapter as USB VID 10C4, PID EA60. Device Manager initially reported Code 28 and exposed no COM port. The operator reports a separate servo supply. The WROOM-01 diagram calls for PCA9685 VCC on 3.3 V, V+ on the external 5 V rail and a shared ground. Physical continuity remains to be checked.

The guide and firmware agree on PCA9685 SDA GPIO21, SCL GPIO22, OE GPIO16, buttons GPIO32/33 and LED GPIO13. The guide labels GPIO32 Stop and GPIO33 Action. The firmware uses them for light and window actions. The guide shows CH0 and CH1, while production controls CH0 only and keeps PWM disabled with the uncalibrated defaults. Confirm intended behaviour before enabling outputs.

The signed CP2102 driver installed and Windows assigned COM6 to USB 10C4:EA60 serial 0001. A verified private 4 MiB backup preceded the diagnostic app0-only write. The N01 diagnostic saw PCA9685 address 0x40 and GPIO16 OE high. Bench startup uses no radio and performs only an I²C address check.
