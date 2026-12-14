# G01 self-test owner regression

```powershell
zig c++ -std=c++17 -Wall -Wextra -Werror -Itests/stubs -Icomponents/unoq_link/include -ICOMMS/components/common/include tests/unit/test_g01_selftest.cpp targets/G01/main/selftest.cpp -o build-host-verified/test_g01_selftest.exe
build-host-verified/test_g01_selftest.exe
```

Compiles the original G01 self-test owner with observable UNO Q link stubs. It checks startup status, UART1 pin selection, enable, disable and resume, the two resources, the writable light command and stale-version rejection. The production dashboard tests cover the corresponding M15 parser and API separately.
