# History reference

`Retention` models one powered node and one stream. Sequence numbers span windows and discrete events. Independent capacities preserve space for events during telemetry overflow. `summarise` accepts fresh, time-ordered samples already assigned to one ten-second window. It stores integer sum and count to preserve the exact mean and supports empty windows. Sample deduplication happens before summarisation.

`HistoryStore` commits a batch to SQLite before returning accepted records. Matching retries are idempotent and conflicting IDs roll back the batch. Boot IDs use decimal text for the full unsigned range. Callers must authenticate traffic and acknowledgements before invoking either class. Backlog carries history only and the store has no actuator interface. This single-stream reference has no production radio or App Lab wiring, no persistent node history and no compaction.
