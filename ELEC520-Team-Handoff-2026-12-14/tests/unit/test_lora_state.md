# Radio fault regression

From the repository root run the following with Zig on PATH.

```powershell
zig c++ -std=c++17 -Wall -Wextra -Itests/stubs/radio -Ifirmware/include tests/unit/test_lora_state.cpp firmware/src/lora_link.cpp -o build-host-verified/test_lora_state.exe
& build-host-verified/test_lora_state.exe
```

The three headers under tests/stubs/radio provide a deterministic clock, the N03 pin record and an SPI register model with write-one-to-clear IRQs. They are isolated from firmware builds. Each case checks reserved pins, stale wiring, the eight-second guard, in-flight exclusion and whether another transmission is possible. Test normal completion, the three observed abnormal flags, no completion and a stuck IRQ. These tests exercise the production driver without RF. They cannot detect a loose connection or measure voltage.
