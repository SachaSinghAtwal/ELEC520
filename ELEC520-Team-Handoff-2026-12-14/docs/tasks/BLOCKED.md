# Blocked

| ID | Task | Priority | Hardware | Dependencies | Owner | Acceptance criteria | Verification | Evidence | Next action |
|---|---|---|---|---|---|---|---|---|---|
| E520-006 | Verify production room network and recovery | P1 | H01, G01, N01/N02, N03 | E520-004, E520-005, private provisioning | Unassigned | Pass local I/O, secure admission, direct traffic, owner acknowledgement, failover and backlog recovery | Blocked | [Rebuild acceptance matrix](../REBUILD_HANDOVER.md#acceptance-status) | Restore N02 serial access after USB port damage, read its MAC, verify a full backup and confirm RA-02 wiring before commissioning. |
| E520-007 | Capture assessed demonstration evidence | P2 | H01, G01, N01/N02, N03 | E520-004, E520-006 | Unassigned | Rehearse distributed roles, three interactions and an outage/recovery, with repeatable evidence | Blocked | [Partial evidence](../testing/TEST_RESULTS.md) | Complete the physical button, sensor and dashboard rehearsal when E520-006 passes |
| E520-016 | Measure RA-02 supply under load | P2 | G01 and voltage instrumentation | E520-005 | Unassigned | Capture voltage at module supply and ground during TX and compare with module specified range | Blocked | [Functional check only](../testing/2026-12-14-ground.log) | Arrange instrumented capture when a meter or scope is available |
