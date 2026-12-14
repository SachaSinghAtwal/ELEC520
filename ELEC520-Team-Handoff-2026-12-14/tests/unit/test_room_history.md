# Room history host regression

From the repository root, run the existing host build helper.

```powershell
$env:ZIG_EXE = (Resolve-Path build-host/toolchain/ziglang/zig.exe).Path
pwsh -NoProfile -File tools/host_build.ps1 -Test tests/unit/test_room_history.cpp -OutDir build-host-verified
```

This runs production history code through timed aggregation, invalid channels, duplicate acquisition, integer limits and lost, stale or reordered acknowledgements. It tests one hour of windows against 30-minute retention, separate event overflow, large skipped intervals and 32-bit millisecond clock wrap. It checks the production event and window bytes, including signed values and empty channels. It measures the on-host object size separately from firmware RAM use.
