# Room communications

Rooms start ESP-NOW with pairwise keys and retain their H01 grant state. The room–G01 pair authenticates LoRa uplink admission; per-room challenge and grant confirmation use the separate H01 join secret. G01 distributes the admitted and blocked masks over authenticated links. The room intersects application traffic with the persisted admitted mask and keeps local I/O available during outages.

G01 remains preferred while both its primary link and membership records are current. After five seconds without that path, admitted N03 can announce backup coordination to peers with the same admitted mask. The backup can coordinate the existing network only. Nodes wait for a new authenticated G01 membership record to return to G01. Direct sensor traffic continues between authorised rooms independently of either coordinator.

Each room maintains separate RAM history rings. Drain at most one oldest record per 1.5 seconds over ESP-NOW. Only an authenticated G01 relay of H01's SQLite commit acknowledgement removes it. Live updates are sent before backlog. Radio failover and restoration timing require bench measurement.
