# LoRa receive validation

Build with `pwsh -File tools/host_build.ps1 -Test tests/unit/test_lora_payload.cpp` with the project Zig compiler on PATH or in ZIG_EXE. The compile-time assertions exercise the production receive predicate for explicit-header packets, including missing CRC, CRC error, incomplete reception, maximum size and destination capacity. RF reception requires a separate two-radio test.

The same target tests the TX completion predicate with a clean 67 ms result, mixed flags 0xFB and 0x6A, premature completion and timeouts. These assertions do not exercise SPI or prove delivery.
