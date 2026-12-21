# Spire Game Editor Live

[Spire’s Game Editor](https://github.com/Valorith/spire/pull/114) can observe a running instance and issue GM commands. Both rules default to **false**. Save changes on the intended ruleset, reload them in World and the affected zones, then reopen the scene.

| Zone rule | Required Spire access on the active connection | Scope |
| --- | --- | --- |
| `Zone:EnableSpireLivePositions` | **Game Editor Live Positions** read (`SAGE_LIVE_POSITIONS`) | Visible players, NPCs, pets and corpses, including on-demand inspection of player stats, possessions and NPC loot. |
| `Zone:EnableSpireLiveActions` | Also **Game Editor Live GM Actions** write (`SAGE_LIVE_GM_ACTIONS`) | Eligible target actions, inventory and loot edits, and base zone controls. Requires observation and a writable Spire installation. |

With observation disabled, the zone runs no Live entity scans, combat sampling or inventory monitoring. Spire still checks permissions and saved rules before discovery. With actions disabled, authorized viewers retain inspection. Hosted read-only mode blocks writes even for the connection owner. World totals also require **Server Zone Servers** read access and can include hidden or offline clients.

## Hosting

Upgrade World and every zone worker together, then install the matching Spire build. Mixed zone versions can disagree about resurrection awards even with Live disabled. Ordinary resurrection packets are unchanged. An explicit GM reserve offer adds one byte to the internal request forwarded by World. Game clients need no update.

The browser connects only to Spire. Keep the World console and zone WebSocket API private. Live methods require the loopback support identity, level 200 and `X-Spire-Live: 1` on the WebSocket upgrade. Browser fetch metadata (`Sec-Fetch-Site` or `Sec-Fetch-Mode`) disqualifies the connection. The header is public. Restrict loopback access to trusted processes.

- For hosted Spire, use authenticated HTTPS and pin `SPIRE_LIVE_CONNECTION_ID` to the operator-managed connection for one World. `SPIRE_LIVE_WORLD_PORT` defaults to 9000.
- On the same host, Spire connects directly to loopback. From a separate Spire host, set `SPIRE_LIVE_SOCKS5_PORT` for a private SSH dynamic forward. Isolate the listener from untrusted processes. Restrict forwarding to the World console and zone API ports on game-host loopback. All workers must be reachable there. Database access is separate. A failed tunnel has no direct fallback.
- Stream `/api/v1/eqemuserver/live-positions` without buffering or caching. Preserve `X-Spire-Live-Boot` and disable proxy retries for `live-action`, `live-inventory`, `live-zone-start` and `live-zone-control` under the same prefix. See `docs/development/sage-scene-tools.md` in Spire for deployment details.

## Zone controls

Load both rules in World and on the target base (version 0, instance 0). The local administrator’s `api get_zone_list` advertises `spire_zone_start` when World permits starts. World adds `spire_zone_control` only when all connected workers report support in their boot handshake. In a mixed pool Spire can still use the original untracked start. Only a compatible position stream can renew it.

- **Start** uses the local level-200 console command `spirezonestart <zone id> tracked` for an unlocked base. World assigns one connected, unassigned dynamic worker. Only a new tracked assignment returns a boot ID. An empty loaded zone still occupies a worker. For `no_capacity`, stop another empty dynamic base or add idle workers through the launcher.
- **Status** calls `live_zone_control` to read the boot ID, activity, occupancy and static flag. Hold, renewal and stop must match that boot. Opening a map, Edit, Play or Live never starts a zone or opens a hold.
- **Keep active** (`hold`) or a new Spire boot keeps a dynamic base simulating for 20 seconds without players. An authorized operator can renew a tracked hold through `get_live_positions` with `play` enabled and a matching `play_boot`. Check `play_active` in the reply. Without a stream acknowledgement, Spire can send `keep` without sampling actors. Neither renewal reopens an expired hold. **Release hold** ends that editor’s renewals. Expiry or disabling either zone rule restores ordinary idle policy. Quest overrides remain independent. Ordinary boots allocate no hold timer.
- **Stop** unloads only an empty dynamic base. The worker checks all clients, pending authentication and transfers. World checks the assignment, locks and population on the same connection used for admissions. The worker accepts approval for two seconds and rechecks the boot, rules and occupancy before unloading. New transfers wait for completion, release or disconnect. Stop leaves the worker available for reuse without kicking anyone.
- **Restart** requests one start only after a confirmed stop and release of the old assignment. Spire reports a partial result if it cannot confirm the replacement. It polls only the matching stop result on the original socket and World’s assignment list.

Spire asks for confirmation on Start, Keep active, Stop and Restart. Status, renewal and release need none. One editor can carry a hold between the map, Edit, Play and Live on the same base. Hiding the tab or leaving that base ends its renewals.

A reused worker checks hotzone and rule events against the current schedule at boot. A failed named ruleset load aborts that boot. The worker must reload its startup rules before it can try another zone. Install the correct zone collision maps on the game host. Without a map, fleeing NPCs skip path calculation.

## Position feed

Spire shares one WebSocket per watched instance. It calls `get_live_positions` with numeric `zone`, `version`, `instance` and `since`. Use zero for `since` on connect, then the last successful `seq`. A new source, expired baseline or cursor mismatch produces a full snapshot. A full snapshot replaces earlier state. A `busy` reply leaves the cursor unchanged. Stop on `disabled`, a zone error or disconnection.

An `ok` reply contains `seq`, `full`, `rows` and `removed`. The rows string encodes a compact JSON array. The editor discards IDs in `removed`.

- Each new entity or metadata change sends `[entity ID, kind, x, y, z, heading, name, NPC type ID, spawn2 ID, model race, gender, skin texture, size, Z offset, level, token, actions]`. Kinds 0–4 represent player, NPC, pet, NPC corpse and player corpse respectively. An absent NPC or spawn ID is zero. Model race includes illusions and model overrides. The editor subtracts the offset from server Z for foot placement.
- Spire requests `combat` on the shared feed for map and 3D highlights. The zone appends an eighteenth value of `1` to metadata for a fighting player, NPC or pet. A metadata row without the flag clears it. Movement rows retain the previous state. This display can change while an actor stands still and has no effect on the token or permissions. Corpses never report combat. Older subscribers get the original format.
- PvE uses engagement and player aggro counts. For PvP and accepted duels, the zone samples existing swings, targeted harmful casts, projectiles and damage-over-time effects between visible opponents. Enabling PvP or accepting a duel alone does not light up either player. A brief attack between samples can be missed.
- Movement alone sends `[entity ID, x, y, z, heading]`. Equipment is omitted. The feed skips hidden, offline, zoning and dead clients. It excludes untargetable NPCs and internal helpers such as trap triggers, mounts and the zone controller. Corpses are independent targets, even when they inherit the ID of an entity that just died.
- Position sampling runs only on request. The zone keeps one comparison snapshot and accepts at most one sample per 180 ms across callers. Spire targets 200 ms locally or 230 ms through a forward. Response time can slow updates.

## GM actions

`live_action`, `live_inspect` and both edit methods use the active instance feed. Send `zone`, `version`, `instance`, `id`, `kind`, `name` and `token`. Add `action` for `live_action` or `op` for edits. The zone resolves the target again and checks the current boot, visibility, sampled identity and runtime rules. An observation token conveys no authority. A replacement or pet owner change invalidates the selection. Mutations require the corresponding action bit on the sampled and current target.

| Target | `live_action` and edit mask values |
| --- | --- |
| Regular player | `move` 1, `heal` 2, `kill` 4, `kick` 16, `ban` 32, `summon` 64, `EditInventory` 1024 |
| NPC | `move` 1, `heal` 2, `kill` 4, `depop` 8, `EditLoot` 512 |
| Pet, including a swarm pet | `move` 1, `heal` 2 |
| NPC corpse | `move` 1, `remove` 256, `EditLoot` 512 |
| Saved player corpse | `move` 1, `summon` 64 with an available owner, `restore` 128 when eligible |

- `move` takes finite EQ `x`, `y` and `z` in `position`. NPC spawn records stay unchanged. Saved corpse moves persist. Moves and summons stay in the selected instance, including the base when public instances or shards exist.
- Player `summon` uses `play_feet` from the local Play model at confirmation. The zone validates the coordinates and adds the target’s current `GetZOffset()`. It has no server copy of the editor avatar. **Go To** moves only the camera.
- `kill` follows death and quest rules and may leave no corpse. `depop` starts the normal respawn timer.
- Visible staff and GM clients can be inspected but have no direct player actions. The zone rechecks character ownership, GM flag and account status in the database on player commands. A permanent `ban` checks these in the same update, accepts a nonblank reason of up to 200 bytes and kicks the player. A temporarily suspended player can only be banned.
- Looting blocks corpse changes. `remove` destroys an NPC corpse and its remaining loot. Player corpses allow neither removal nor inventory inspection. Their `summon` uses the owner’s position. Return and XP recovery require a living, visible owner in this instance, including staff. A pending resurrection or consumed claim blocks `restore`.

## Inventory and loot

Spire routes `GET live-inspect` to `live_inspect` for an on-demand snapshot with `editable` and `busy`. Inspection needs the positions rule and read grant. Spire forces `editable` off for viewers. Both edit methods use `POST live-inventory`, require both rules and grants, and return a fresh snapshot on success.

- **Player inventory** covers stats, carried coin, equipment (0–22), general slots (23–32), the visible cursor (33) and their supported bag slots, subject to the client’s `PossessionsBitmask`. Banks and queued cursor items are outside scope. Dead, zoning, hidden and offline clients are excluded. Trading, looting and Bazaar trader or buyer mode block edits.
- `live_inventory_edit` requires `EditInventory`. It supports `set_item`, `update_item`, `remove_item`, `move_item` and `set_coin`. Item operations check expected item IDs on affected slots. **Give Item** uses `set_item` with `expected_item_id` zero for an empty general slot or cursor. Only an existing unlimited non-stackable item can retain `-1` charges.
- Moves and swaps check equipment slots and bag size, exclude the cursor and forbid nested bags. A queued item or a bag on the cursor sets `cursor_locked`. Cursor bags and their contents are read-only. Live cannot place a bag on the cursor. A nonempty general bag cannot be replaced. Removing it requires `force_empty` and deletes its contents.
- Equipment must meet slot, race, class, required level and deity restrictions. Equipping an attuneable item binds it. A worn attuneable item must stay bound.
- The zone saves affected inventory slots, bag contents and evolving item changes in one database transaction before updating the player. A lost connection aborts the operation without replaying writes on a new session. If the connection drops during commit, check the saved state before retrying. Carried coin is saved separately.
- `live_loot_edit` requires `EditLoot`. It supports `add`, `update`, `remove`, `clear` and `coin` on the selected NPC or NPC corpse. Loot tables and spawn records stay unchanged. Updates and removals check index and item ID. Clearing items preserves coin. Loot is read-only for pets, NPCs resuming from suspension and corpses being looted.
- Specify 0–32,766 charges for non-stackable loot, or 1 through the supported stack size for a stack. The upper bound reserves the unlimited-charge sentinel. Edits apply to this spawn. Repopulation or restart can replace the loot.
- Only living NPCs can equip loot. An unsuccessful equip request fails the edit. Changes to worn items refresh the NPC’s equipment, bonuses and light as applicable.

## Confirmation and audit

In the target panel, **Heal** runs immediately. Other GM commands, including **Give Item**, require confirmation. In the inventory and loot windows, only deleting a nonempty bag and clearing all loot require an extra confirmation. Single removals, moves and saves apply directly.

Spire records an attempt before sending a target command, inventory or loot edit, or confirmed zone command. A failed audit insert prevents dispatch. The connection log records request details and reported status, without ban reasons or before-and-after inventory snapshots. Inspections, status checks and renewals create no Live action event. Optional webhook summaries omit target and item details.

A dropped reply can leave a completed command unconfirmed. Spire never automatically replays it. Refresh the target or zone and check the audit and service logs before deciding whether to act again.

## Corpse recovery

The following safeguards apply to gameplay even when both Live rules are off.

- Spells, hover resurrection, scripted mass resurrection and support recovery share a conditional XP claim keyed by corpse ID, owner and offered amount. The first successful claim consumes the award. A delayed offer can still move the player or apply spell effects, but cannot pay a missing or consumed award. An explicit GM reserve is separate and can be used once.
- The zone matches completions by corpse database ID. If the owner finishes looting during a pending XP offer, the empty corpse stays until the owner accepts or declines. Inspecting another player’s corpse as a GM leaves it intact.
- A save cannot reopen a claim. A former zone cannot save, expire or relocate a corpse after it moves to another zone or instance. Mass summon checks local saves, then moves and reads the destination rows in a transaction before retiring the original entities.
- If a support claim cannot be confirmed, the zone logs the error and grants no XP. Check the database and zone log before acting on an `unknown` result. An `unconfirmed` save means XP was awarded in memory. Check the character’s saved XP before attempting any manual adjustment.
