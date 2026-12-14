# RoomNetwork interface

`begin` selects the logical node and board pins to exclude from the radio. Call `tick` and drain `poll` in the room loop. `send` enforces current cached membership, and `flushHistory` attempts one low-priority upload after live work. `coordinator` returns zero, G01 or N03 from the room's local authenticated view. See [runtime notes](../src/room_network.md).
