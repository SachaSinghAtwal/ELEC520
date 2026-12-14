# Test plan

1. Preview smoke test. Verify the loopback listener, index, CSS/JS modules and fixture API. Exercise a start/stop/start cycle.
2. Firmware and backend. Build production G01 and legacy ESP-IDF G01; run the legacy owner regression, Python protocol suite and wire vectors. Check strict C++ warnings on changed production sources.
3. H01. Inspect the App Lab inventory and running state over ADB. Compare the installed revision with the staged source. Keep the current app and data as rollback.
4. Run [physical UART acceptance](HARDWARE_TESTS.md). Capture timestamps and board evidence for both directions before claiming a pass.
5. After the other boards and RF gates are available, run [T01–T07](../REBUILD_HANDOVER.md#acceptance-status) and record each physical result.

Results go in [TEST_RESULTS.md](TEST_RESULTS.md). Record the date, build/revision, tested setup, outcome and path to any supporting artefact. Keep credentials and raw provisioning data out of the repository.
