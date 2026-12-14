# Physical acceptance

## E520-004 · UNO Q and XIAO UART

1. Confirm identity and [current crossed UART wiring](../HARDWARE.md). Establish the RA-02 supply is safe or leave that module unpowered for this test. Keep N03 and WROOMs out of the run.
2. Confirm the legacy G01 target with current pins is running. If an upload is needed, obtain the initial approval and retain provisioning. Back up the installed H01 app and its deployment data before any replacement. Treat App Lab Start as an approval-gated action if it uploads the STM32 sketch.
3. Start H01 and capture the actual device UI URL and app status. Verify G01 boot/status from USB and H01 health. Record the gateway firmware string and increasing UART frame count.
4. On the live dashboard, select **Settings → Device configuration → Gateway self-test → Enable**. Confirm node 65000 and its changing telemetry in Rooms. Send a light SET and record the command ID, APPLIED result and applied value.
5. Disable self-test and confirm node 65000 emits no new telemetry for at least 10 seconds. Use the resource timestamp or raw UART frames to distinguish cached display from continued delivery. Re-enable and confirm fresh telemetry resumes. Finish with self-test disabled.
6. Record a result for each step, including UTC or local timestamps, build IDs and evidence location. [Results](TEST_RESULTS.md)

## E520-005 and E520-006

Confirm power and RF settings before transmitting. When N03 and the WROOMs become available, follow [the production acceptance matrix](../REBUILD_HANDOVER.md#acceptance-status).

For the next two-radio run, record the peer ID, received payload and CRC, matching sender sequence, receiver RSSI/SNR, measured minimum supply voltage, DIO0 falling edge and H01 UART counters across the exchange. Verify the reverse direction separately. The temporary single-packet diagnostic was removed after the bench run. The standard gateway self-test only generates simulated node data.
