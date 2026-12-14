# H01 room history store

Reads bounded room windows and button/command events after G01-verification and H01 policy checks. A fully synchronous SQLite commit records the immutable `(node, boot, sequence)` key and returns the same acknowledgement for identical retries. Conflicting bytes get no acknowledgement. The worker stores historical observations independently of the live control path.
