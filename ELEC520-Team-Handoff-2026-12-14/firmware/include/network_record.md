# Room network record definitions

Defines fixed node IDs, record kinds and big-endian field helpers shared by the Arduino bridge and rooms. Membership masks index nodes 257–259. The 46-byte light command follows the M15 layout with the last field converted to an owner uptime deadline in milliseconds. Deadline arithmetic is unsigned and bounded to 10 seconds.
