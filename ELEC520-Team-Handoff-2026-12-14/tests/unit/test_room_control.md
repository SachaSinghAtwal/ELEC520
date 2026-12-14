# Room control host test

Run `pwsh -NoProfile -File tools/host_build.ps1 -Test tests/unit/test_room_control.cpp` with Zig 0.13.0 available. Checks light and window button isolation, separate versions, invalid configuration, safe target selection, hysteresis, and stale or invalid temperature rejection. The manual lease crosses a 32-bit monotonic clock wrap. The assertions cover state transitions and leave electrical and servo validation to the bench.
