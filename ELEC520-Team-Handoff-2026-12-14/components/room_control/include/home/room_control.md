# Shared room state

The header stores local light and commanded window state independently of networking and actuator drivers. It expects one owner task, debounced button presses and temperature samples whose identity and permissions have already been checked by the caller. Temperature values are centi-°C, time is monotonically increasing milliseconds modulo 2³² and window endpoints are commanded degrees. A fresh valid sample may update the window after the manual override expires. Expiry alone holds the current setpoint. Version counters track changes to either output independently.

The driver must require `configured()` and board-specific calibrated limits before enabling a servo. The class performs no physical writes and has no remote command entrypoint. Connect the existing M12 owner service only after the production authorization path is available. The model's example window angles are test values.
