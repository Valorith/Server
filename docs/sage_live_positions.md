# Spire Game Editor Live

[Spire’s 3D editor](https://github.com/Valorith/spire/pull/114) can watch a running zone and offer GM actions on selected targets. Both rules default to false. Persist each change on the intended ruleset, reload rules in the affected zones, and reopen the scene.

| Zone rule | Effect |
| --- | --- |
| `Zone:EnableSpireLivePositions` | Allows observation of visible players, NPCs, pets and corpses. Turning it off stops both viewing and actions. |
| `Zone:EnableSpireLiveActions` | Allows Spire to act on eligible targets while observation is enabled. Leave this off for a read-only view. |

Both methods require the zone WebSocket API’s loopback support identity, access level 200 and the `X-Spire-Live: 1` header on the WebSocket upgrade. Browser fetch metadata (`Sec-Fetch-Site` or `Sec-Fetch-Mode`) disqualifies the connection. This distinguishes the Spire backend from browser scripts. The header is public. Keep the console and zone API restricted to trusted processes. The zone checks its ID, instance, version and runtime rules on each request. Spire checks the active database, grants and saved rules before opening a feed or issuing commands.

## Hosting

Upgrade World and all zone processes together, then install the matching Spire build. Mixed zone versions can disagree about resurrection awards, even with Live disabled. Ordinary resurrection offers retain their packet format. An explicit offer of the GM reserve adds one byte to the internal request that World forwards. Game clients need no update.

Serve the editor over HTTPS. On hosted Spire, pin `SPIRE_LIVE_CONNECTION_ID` to the operator-managed database connection for this World and set `SPIRE_LIVE_WORLD_PORT` to its console port (default 9000). Grant view and GM access separately. The browser only contacts Spire.

When Spire and EQEmu share a host, Spire connects to loopback directly. When they run on separate hosts, configure `SPIRE_LIVE_SOCKS5_PORT` on Spire for a private SSH dynamic forward to the game host. Restrict the forwarding account to the World console and zone API ports on game-host loopback. Isolate the local forward from untrusted processes. All zones must be reachable on that same game host. Keep the console and WebSocket ports off public networks. See `docs/development/sage-scene-tools.md` in the matching Spire release for deployment details.

## Starting a base zone from Play

Enable both Live rules in World and on the target zone’s ruleset. Reload World and the affected zone processes after changing rules. World advertises `spire_zone_start` in `api get_zone_list` only to the local administrator when both World rules allow it. The matching Spire build checks the saved target rules and GM grant and requires a confirmation in Play.

The local level-200 console command `spirezonestart <zone id>` accepts a single numeric base zone ID. World checks locks, existing assignments and pending boots before asking a connected, idle dynamic worker to load version 0, instance 0. Provision dynamic workers through the normal launcher. World creates no new process, instance, character or client connection for this operation.

An explicitly started zone can process NPCs without clients. The Play holder renews that activity through the existing `get_live_positions` request with `play: true`. The response includes `play_active` on successful samples. A false or missing acknowledgement cannot confirm that the zone is being kept awake. This flag cannot wake a normal boot or revive an expired session.

Without a renewal for 20 seconds, or after either rule is disabled in the zone, the normal empty-zone behavior resumes. Quest overrides are independent. Other boots allocate no Play timer. The map and ordinary Live observers never renew Play.

## Position feed

Spire shares one WebSocket per watched instance. It calls `get_live_positions` with numeric `zone`, `version`, `instance` and `since`. Use zero for `since` on connect, then the last successful `seq`. A new source, expired baseline or cursor mismatch produces a full snapshot. A full snapshot replaces earlier state. A `busy` reply leaves the cursor unchanged. Stop on `disabled`, a zone error or disconnection.

An `ok` reply contains `seq`, `full`, `rows` and `removed`. The rows string encodes a compact JSON array. The editor discards IDs in `removed`.

- Each new entity or metadata change sends `[entity ID, kind, x, y, z, heading, name, NPC type ID, spawn2 ID, model race, gender, skin texture, size, Z offset, level, token, actions]`. Kinds 0–4 represent player, NPC, pet, NPC corpse and player corpse respectively. An absent NPC or spawn ID is zero. Model race includes illusions and model overrides. The editor subtracts the offset from server Z for foot placement.
- Spire can request `"combat": true` on that same subscription. The zone appends an eighteenth value of `1` to metadata for a fighting player, NPC or pet. A new metadata row without the flag clears it. Combat can change while an actor stands still and does not change the token or authorize commands. Movement rows retain the previous state. Corpses never report combat. Older subscribers get the original format.
- PvE uses engagement and player aggro counts. For PvP and accepted duels, the zone samples existing swings, targeted harmful casts, projectiles and damage-over-time effects between visible opponents. Enabling PvP or accepting a duel alone does not light up either player. A brief attack between samples can be missed.
- Movement alone sends `[entity ID, x, y, z, heading]`. Equipment is omitted. The feed skips hidden, offline, zoning and dead clients. It excludes untargetable NPCs and internal helpers such as trap triggers, mounts and the zone controller. Corpses are independent targets, even when they inherit the ID of an entity that just died.
- The handler adds no gameplay update hook, timer, background worker or position writes. When watched, one comparison snapshot serves the zone process. Client, NPC and corpse lists are visited at most once every 180 ms across callers. No scan runs without a request.

## GM actions

`live_action` accepts the same source coordinates plus `id`, `kind`, `name`, `token` and `action`. The target must still match the sampled entity and allow that action. The token identifies one observed entity in this instance. It is not an authorization credential. The zone resolves the entity again for each command and never accepts account or character IDs from the browser.

| Target | Actions and mask values |
| --- | --- |
| Regular player | `move` 1, `heal` 2, `kill` 4, `kick` 16, `ban` 32, `summon` 64, `edit_inventory` 1024 |
| NPC | `move` 1, `heal` 2, `kill` 4, `depop` 8, `edit_loot` 512 |
| Pet, including a swarm pet | `move` 1, `heal` 2 |
| NPC corpse | `move` 1, `remove` 256, `edit_loot` 512 |
| Saved player corpse | `move` 1, `summon` 64 with an available owner, `restore` 128 when eligible |

## Live loot and player inventory inspection & editing

- `live_inspect` requires `Zone:EnableSpireLivePositions` (read-only) and returns either the actual in-memory loot items and carried coin on a live NPC, pet or NPC corpse, or a live player's character stats, carried coin, equipment slots (`0..22`), general inventory slots (`23..32` per the client's `PossessionsBitmask`), cursor slot (`33`), and the contents of every equipped bag.
- `live_loot_edit` requires `Zone:EnableSpireLiveActions` and `EditLoot` (512). Supports `add`, `update`, `remove`, `clear` and `coin` on live NPCs and unlooted NPC corpses, updating equipped weapon/armor visuals (`SendWearChange`) and light when NPC loot changes.
- `live_inventory_edit` requires `Zone:EnableSpireLiveActions`, `EditInventory` (1024), `CheckLivePlayer`, and an idle client (not dead, zoning, looting, or trading). Supports `set_item`, `update_item`, `remove_item`, `move_item` (preserving bag contents and evolving item state) and `set_coin`, persisting changes to the database and resyncing the live game client immediately.

- `move` takes a finite `position` object with EQ `x`, `y` and `z` in the same instance. Moving an NPC leaves its spawn record unchanged. A saved corpse’s new location persists.
- Both player moves and summons target the selected instance explicitly, including the base zone when public instances or dynamic shards exist. Changing a pet’s owner invalidates any pending action on it.
- The Game Editor offers player `summon` only in Play. At confirmation it sends `play_feet` with the local Play model’s feet in EQ axes. The zone adds the target’s current `GetZOffset()` and uses `GMSummon` in this instance. It rejects a Teleport `position`, missing axes and out-of-range coordinates. Play runs in the browser. The zone checks permissions and coordinates but has no independent copy of that local model.
- **Give Item** uses `live_inspect` to list empty general slots and the cursor. It submits `set_item` with `expected_item_id` set to zero. The zone rejects a stale target or occupied slot before adding the item.
- For a player corpse, `summon` (Return to owner) takes no coordinates and uses the owner’s current position in the instance. **Go to player** only moves the editor camera.
- `kill` follows normal death and quest rules. A kill need not leave a corpse. `depop` starts the normal respawn timer.
- Staff and GM clients have no direct player actions. The zone rechecks current character ownership, GM flag and account status in the database on each player command. A permanent `ban` checks these in the same update that sets the ban. It requires a nonblank `reason` of at most 200 bytes and kicks the player on success. A temporary suspension can be escalated to a ban.
- Looting blocks corpse actions. `remove` destroys an NPC corpse and its remaining loot. Player corpses cannot be removed. Returning a corpse or restoring XP requires its owner online, visible and alive in this instance, including staff. The sample indexes owners during the client visit. XP restoration reuses the support API’s single claim and pending resurrection checks.
- Spire records an audit attempt before dispatch. If the connection drops before acknowledgement, check the target and audit log before trying again. Commands are never automatically replayed.

## Corpse recovery

The following safeguards apply to gameplay even when both Live rules are off.

- Spells, hover resurrection, scripted mass resurrection and support recovery share a conditional XP claim keyed by corpse ID, owner and offered amount. The first successful claim consumes the award. A delayed offer can still move the player or apply spell effects, but cannot pay a missing or consumed award. An explicit GM reserve is separate and can be used once.
- The zone matches completions by corpse database ID. If the owner finishes looting during a pending XP offer, the empty corpse stays until the owner accepts or declines. Inspecting another player’s corpse as a GM leaves it intact.
- A save cannot reopen a claim. A former zone cannot save, expire or relocate a corpse after it moves to another zone or instance. Mass summon checks local saves, then moves and reads the destination rows in a transaction before retiring the original entities.
- If a support claim cannot be confirmed, the zone logs the error and grants no XP. Check the database and zone log before acting on an `unknown` result. An `unconfirmed` save means XP was awarded in memory. Check the character’s saved XP before attempting any manual adjustment.
