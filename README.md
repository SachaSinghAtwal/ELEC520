# Aether · ELEC520 V2

Aether connects five ESP32 rooms to a XIAO ESP32-C6 gateway and an Arduino UNO Q dashboard. V2 builds all six ESP32 images from one [PlatformIO project](platformio.ini). The [simulator](tools/scale_sim.py) serves the same dashboard as H01.

## Run locally without hardware

Use Python 3.11 or newer. The simulator uses the standard library, a temporary database and disposable credentials.

```sh
python tools/scale_sim.py --live --nodes 200 --port 7080
```

Open the [dashboard](http://127.0.0.1:7080/) or the [network simulator](http://127.0.0.1:7080/sim). The simulation models N01, N02, N03 and a larger virtual fleet. N04 and N05 have their own demonstration firmware on physical boards. The simulated radio medium cannot validate RF range, wiring or mechanical travel.

## Build for hardware

1. Install PlatformIO Core. For the existing installation, restore the private master file to `secrets_local/master_key_list.json` from a trusted backup. This workspace already has a copy. Keep a separate backup outside Git.
2. Run the following in the repository root. The script checks the device roster, generates per-board headers and packages H01. The build does not flash anything.

```sh
python targets/keys/manage_keys.py
pio run
```

Use `pio run -e N01` to build one board. Find the ESP32 images under `.pio/build/<ID>/` and the Arduino App Lab import under `build/AetherDashboardApp_Final.zip`. For Arduino IDE or CLI, add `--arduino` to the Python command and extract the relevant `build/<ID>.zip`. Edit the source in [targets](targets/), then regenerate exports.

**Keep all generated files private.** Firmware, headers, sketches and the App Lab ZIP contain credentials. The earlier history contains previously tracked keys. Plan a coordinated rotation before relying on those keys for access control. V2 does not rotate or reflash the installed network.

For a separate, brand-new network only, use `python targets/keys/manage_keys.py --init` once. This creates unrelated keys. Review the board addresses before flashing. See the [device guide](targets/README.md) for configuration and deployment.

## Verify

Run from the root with Python 3.11+, Node.js 22.12+ and a C++17 compiler.

```sh
python -m unittest discover -s tests/protocol
node tests/protocol/packet_flow.mjs
python tools/scale_sim.py --self-test
```

The simulation checks the admission handshake, room commands, dashboard assets, history recovery and gateway failover. Run `python tools/scale_sim.py --bench` for CSV and HTML results under `build/scale_sim/`.

For the two native tests use the following PowerShell loop. Substitute `zig c++` for `c++` when using Zig.

```powershell
New-Item -ItemType Directory -Force build | Out-Null
foreach ($name in 'test_room_control','test_room_history') {
    c++ -std=c++17 -Itargets/common -Itargets/room -Itargets/wroom "tests/unit/$name.cpp" -o "build/$name.exe"
    if ($LASTEXITCODE) { throw "Build failed for $name" }
    & ".\build\$name.exe"
    if ($LASTEXITCODE) { throw "Test failed for $name" }
}
```

## Project history

[Wiring references](PINS/), the [design review](docs/cdr/) and the [project report](docs/report/) remain available. The design review describes the earlier prototype.

The [pre-V2 tag](https://github.com/SachaSinghAtwal/ELEC520/tree/pre-V2) preserves commit `221a7fe`, including the dated handoff, legacy ESP-IDF and Simple8 prototypes, earlier dashboard versions and original per-board sketches. To inspect that state alongside V2, run `git worktree add --detach ../ELEC520-pre-V2 pre-V2`. Treat that checkout as private.
