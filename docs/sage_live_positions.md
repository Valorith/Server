# Sage live positions

`Zone:EnableSpireLivePositions` defaults to false. Enable it only for the rulesets that should be observable from local Spire. Persist the change and reload the affected zones' rules. The rule is registered through the normal rule synchronization process.

An authorized local Spire session can call `get_live_positions` on the zone WebSocket. Each request specifies the numeric `zone`, `version`, `instance` and `since` values. Spire opens a single connection per watched instance and requests the next frame after the previous one completes.

- The handler requires the local support API's loopback identity, a loaded matching instance and its current rule. Hidden players are omitted.
- Pass zero for `since` on connect and the last successful `seq` thereafter. A missing baseline, sequence mismatch or change of zone, instance or version produces a full snapshot. A full snapshot replaces all earlier state.
- An `ok` reply contains `seq`, `full`, `rows` and `removed`. The rows string holds a compact JSON array of arrays in the order `[entity ID, kind, x, y, z, heading, name, NPC type ID, spawn2 ID]`. Kinds 0, 1 and 2 indicate players, NPCs and owned NPCs. Zero denotes an absent NPC or spawn ID. `removed` lists runtime IDs to discard.
- A `busy` reply leaves the cursor unchanged. Wait until the next sampling interval. Stop on `disabled`, a zone error or disconnection.

The handler has no update-loop hook or background task. While watched it scans the client and NPC lists at most once every 180 ms per zone process. Only changed rows are encoded. The process retains one comparison snapshot of values without entity pointers. A new viewer can request a full snapshot at the next sample. No position data is persisted.
