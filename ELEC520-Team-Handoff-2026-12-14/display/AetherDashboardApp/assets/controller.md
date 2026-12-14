# controller.js

Wraps the current REST API, validates local HTTP(S) addresses and manages browser preferences. Commands preserve raw scaled values, state versions, owner boot IDs, leases and TTL. A queued request waits for the owner result and reports an unknown outcome if that result does not arrive.
