# Room history wire encoding

Encodes the existing immutable ring record into a bounded 15-byte event or a 54/76-byte window. Fields carry sequence, kind, low 32 bits of uptime milliseconds, and event details or per-channel sum, extrema, latest value, count and validity. G01 prefixes authenticated node and boot. The room history suite checks the production bytes. See [H01 decoder notes](../../display/AetherDashboardApp/python/history_store.md).
