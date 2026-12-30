# Networked vehicles

**For server developers and coding agents building dealerships, garages, rentals, police fleets and other vehicle resources.** Machine-readable companion: [vehicles-api.json](vehicles-api.json). Lua function list: [msix-capabilities-c013.json](msix-capabilities-c013.json).

## What works today

| Status | What |
|---|---|
| **Verified in game** | The 64-bit key the game uses for the model name `ganado` (`0x65A46D35B8A9CFAD`), read from a nearby vehicle during C008. Nothing else about vehicles has been seen in game in C013. |
| **Automatically tested** (server and headless clients, no game) | Vehicle records, owners, keys, locks, plates and spawn generations (C009). Vehicles replicated as world entities with stable ids, model key and spawn generation. Driver authority with control grants and hand-over between drivers. Position, elevation, pitch, roll, velocity and yaw rate. Interpolation (cubic Hermite through velocities, short dead reckoning, slewed clock). Passengers riding with the vehicle. Damage health from the driver, which can only go down. Wrecks. Temporary and character-bound spawns with cleanup when the player leaves or the vehicle stands idle. Restricted models with entitlements. Model readback checked against the catalogue. Old clients without vehicle support keep working. |
| **Stand-in only** | The mock adapter "drives" a controlled vehicle round a 15 m circle and reports falling engine health. It exercises the wire, not a game. |
| **Implemented, awaiting gameplay acceptance** | The private v0.2.18 Larp provider creates, poses, seats and retires ticket-owned vehicles. Two-game verification and actual seat handover remain open. |
| **Not supported yet** | Entry and exit animations, door states, colours, liveries and mods. |
| **Planned** | Vehicle appearance (colours, livery, extras) once a runtime publishes them. Trailers and towing. Collision authority between two driven vehicles. Ambient traffic. |

Do not present the headless tests as proof that cars appear or drive in the game.

## How it fits together

```
 Lua resource ──msix.vehicles.*──► VehicleService (MSix 0.5)        records, seats, damage, cleanup, entitlements
                                        │  spawned vehicles, drive(), report_damage()
                                        ▼
 sixm-server: GameplayCapabilities ◄──► VehicleWorld ◄──► World    one entity per spawn, control grants, interest
                │ vehicle.state (JSON)        │ Enter / Pose / LeaveScope / Destroy + vehicle tags
                ▼                             ▼
 sixm-client: UI pages                 VehicleReplicas ──► Adapter  present others' vehicles, drive your own
```

- **Identity.** A record has a `vehicle_id` (UUID). Each spawn has a `generation`. Each spawn is replicated as a world **entity**: a 64-bit id from the same counter as player markers, never reused. A respawn is a new entity. `vehicle.state` names the entity in `entity`.
- **Authority.** The session in seat 0 **controls** the vehicle if its client negotiated vehicles. It gets a **control grant**, a number only it is sent. Its client simulates the vehicle in the local game and sends samples that name the grant. The server checks them twice. First the entity, grant, sequence and timestamp. Then the vehicle service checks seat 0, the spawn generation, the instance, the speed (the model's `max_speed_mps` × 1.25 plus 1 m, measured from an anchor that moves at most every 250 ms over at most one second, so faster samples gain nothing) and the velocity (the limit × 1.25 + 5 m/s). An accepted sample moves the vehicle for everyone. A refused sample changes nothing, and the controller's next pose carries `teleport` so its game puts the vehicle back. Without a controller the vehicle stays where it was, at rest.
- **Resync and relocation (0.2.41).** The driver's client never goes quiet over refusals: it keeps sending, and a sample carries the relocation flag (intent extension tag 9, empty; older servers skip it) for a second after the local car jumped further than twice its speed explains plus 20 m (a menu teleport, a respawn, a flip), or after two seconds of corrections (every sample refused). Since 0.2.41.6 speed is never a reason to refuse (boosted cars, bikes, boats, helicopters and jets sync at any speed): every catalogue model gets the vehicle service's largest limit (1000 m/s), and a jump even that does not explain (a teleport, a burst of samples after a stall) moves the vehicle there (`VehicleService::move`, then the sample), every time, flagged or not; log event `vehicle_relocated {session, vehicle_id, jump_m, by: client|server, activity, refused}`. Viewers get the next pose after a jump (further than 20 m plus twice what the speed covers) as a teleport. What still refuses a sample: wrong controller or grant, old sequence, another seat or spawn (`not-owner`, `stale`), another instance, non-finite or out-of-bounds values. A vehicle faster than 30 m/s goes to its viewers every tick it moved (as aircraft do); a model that flies whatever its category says so with `"metadata": {"air": true}` (the P-996 LAZER) for the air streaming radius. The players riding a vehicle a viewer sees stay in that viewer's player view at any distance. A controlling driver whose client sends no sample for 15 s (60 s if none came since the grant, the car may still be loading) loses the seat: `vehicle_driver_released`. The client sends `getout` when the game no longer shows the player in the seat the server gives them (got out, car wrecked or gone locally), even without a seen seat change, and again every 3 s while the server still seats them.
- **Hand-over.** When the driver gets out, dies, changes instance or disconnects, the seat is freed and the grant ends. The next driver gets a new grant. Samples still in flight from the old driver are refused (`not-owner`, logged as `vehicle_sample_refused`).
- **Occupants.** A same-instance occupant sees its vehicle at any distance. A session switch withdraws visibility even while seat-release processing is pending. The server checks the active character's instance before pinning its avatar or accepting driver motion. A driver without vehicle support may still use the existing `track_driver_pose` policy. On loss of a control grant the client discards the previous driver's interpolation history and presents the authoritative handover pose.
- **Interest.** Others see a vehicle within `stream_radius_m` (default 400 m), and lose it beyond 1.1 times that. They must be in the same instance.
- **Aircraft.** Models in the `plane` or `helicopter` category are seen within `air_stream_radius_m` (default 3000 m, never less than `stream_radius_m`). Each tick an aircraft moved, its transform goes to viewers, rather than only with the 10 Hz snapshots: at 150 m/s, two snapshots are 15 m apart. Replicas turn through loops and rolls on the shortest 3D path once pitch or roll passes 45 degrees, so a loop over the top does not spin the heading round. The server keeps about two seconds of accepted transforms per vehicle (`VehicleWorld::sampleAt`) for checking hits against where a target was. Each aircraft model needs its own `max_speed_mps` in the catalogue, because the 90 m/s default refuses jet speeds. Since 0.2.41.6 the F8 Vehicle Spawner offers planes and helicopters like any other vehicle (decision 2026-12-16; the 0.2.37 failure on 2026-12-14 hit ground cars too and was fixed in 0.2.38's create steps; TECHNICAL_UNKNOWNS U14).
- **Damage.** The driver's client reports engine, body and tank health (0-1000) at most once a second (`vehicle-damage`). Parts only go down; only the server repairs. A `wrecked` report destroys the vehicle only when `[vehicles] driver_wrecks = true`, because a modified client could otherwise wreck any car it can drive.
- **Cleanup.** A spawn bound to a character is despawned `owner_grace_s` after that character stops playing, unless they come back. An idle spawn goes after `idle_despawn_s` without anyone in it. Temporary vehicles are deleted when they leave the world, and when the server starts.

### Spawn a temporary vehicle with its driver

A Lua resource with `vehicles.manage` can use `msix.vehicles.spawn_driven({character_id = id, model = "sedan.basic", location = spot, idle_despawn_s = 60})`. The location contains numeric `x`, `y`, `z`, `heading` and a `world` string. The result contains `vehicle_id` and the decimal string `generation`, matching `msix.vehicles.spawned()`. To replace a previous empty temporary vehicle, also pass its ID in `replace` and its current `generation`. Both must belong to the same character and resource. The server assigns seat 0 before retiring the previous vehicle and removes the new vehicle if either step fails. The resource still enforces model entitlements, quota, cooldown and safe placement before calling.

## Wire protocol (protocol 1.2, capability bit 64)

A client asks for `vehicleCapability` (64) in Hello, together with spatial (4) and gameplay (2). The server grants it only with a gameplay vehicle service. Vehicles use the existing lifecycle records with three optional TLV extensions (one-byte tag, two-byte little-endian length). A peer that does not know them skips them, and the server sends them only to clients that negotiated the capability.

| Tag | On | Bytes | Content |
|---|---|---|---|
| 5 | Enter, Pose | 24 | pitch, roll, vx, vy, vz, yaw_rate (float32 LE). Position: the record's x, y, heading and the spatial tag's z |
| 5 | Intent | 40 | x, y, z, heading, then the same six values: a driver's full sample |
| 6 | Enter | 16 | model key (u64, 0 when the model names no asset), spawn generation (u64, never 0) |
| 7 | Enter, Pose | 8 | control grant (u64, never 0), only to the session that controls the vehicle |

Rules: degrees and metres per second in the server frame (heading clockwise from +Y). |pitch|, |roll| ≤ 180, |yaw_rate| ≤ 720, speed ≤ 1000. Every value must be finite. Duplicates, wrong lengths, tags on other records, tag 6 or 7 without tag 5, and zero values where forbidden are refused (`malformed`). A driver sample is an Intent whose `entity` is the vehicle, whose `grant` is the control grant, and whose base motion is zero. Its sequence must rise and its stamp must not fall. Vehicle Enter records are not part of the join baseline: vehicles arrive once the session is active. Removal is the ordinary LeaveScope or Destroy for the entity.

## Configuration (`gameplay.toml`)

```toml
[vehicles]
catalogue_file = "vehicle-catalogue.json"  # or [vehicles.catalogue.models]
max_per_owner = 10        # temporary vehicles do not count
max_spawned = 256
stream_radius_m = 400.0
air_stream_radius_m = 3000.0
stream_hz = 4             # vehicle.state notices; entity poses follow the world snapshots
owner_grace_s = 60        # a bound spawn outlives its character by this long (0-86400)
max_entitlements = 256    # restricted-model entitlements per character
driver_wrecks = false     # accept "wrecked" in a driver's damage report (a modified client could wreck any car it drives)
track_driver_pose = false # older clients: derive the position from the driver's avatar
```

### The catalogue: models from game assets

```json
{"models": {
  "ganado.civilian": {"label": "Ganado", "category": "car", "seats": 2, "asset": "ganado",
                      "key": "0x65A46D35B8A9CFAD", "support": "experimental", "max_speed_mps": 45},
  "ganado.patrol":   {"label": "Patrol Ganado", "category": "car", "seats": 2, "asset": "ganado",
                      "support": "experimental", "restricted": true, "tags": ["police"]}}}
```

`asset` is the game's model name. The server computes its key: the low 64 bits of MurmurHash3 x64-128 with seed 0 of the lower-cased name (`msix.vehicles.model_key`). A `key` you add must match: it records what a runtime read back. `support` is `planned`, `synthetic`, `experimental` or `verified`, and the last two need an asset. Only list assets the game has. The file [server/examples/vehicle-catalogue.observed.json](../server/examples/vehicle-catalogue.observed.json) has the one key read in game so far; its seat count is a placeholder until a runtime reads it back. When a controlling client reports the model it actually shows (`vehicle-model`), the server logs `vehicle_model_readback` with `match`. That is your evidence for raising `support`.

### Seats: the catalogue's `seats` is the capacity

These rules hold on every SixM server, SixM Online or a community server with its own catalogue and resources. Test: `vehicle-seats` (`tests/vehicle-seats.ps1`).

- `seats` counts every seat, the driver's included: 4 means seat 0 (the driver) and passenger seats 1 to 3. It is required and must be an integer from 1 to 16. A model without it, or with 0 or 17, stops the server at start with `gameplay.toml [vehicles] catalogue: invalid: vehicle model '<id>': seats is an integer 1-16`.
- A model id that is not in the catalogue is never spawned (`unsupported`).
- The vehicle service enforces the count below any script. `msix.vehicles.enter{vehicle_id, generation, character_id, seat}` refuses a seat number beyond the model with `invalid: seat must be 0-<seats-1> for this model`, and a taken seat with `occupied: the seat is taken`. Two players asking for the same free seat in the same tick: one gets it, the other gets `occupied`. A resource cannot seat more players than `seats`, whatever it does.
- `vehicles.freeroam`'s `getin` picks only free seats that exist: a full car, a seat number beyond the model or a 1-seat model's passenger seat answers `not-found: no vehicle with a free seat nearby`.
- A seat is freed when its player gets out, disconnects, changes instance or dies, and can be taken again at once. Every player in stream range gets `vehicle.state` with `seats` (session ids) and `seat_entities` (player entities), one entry per seat, `false` when free.
- **Getting into another player's car (0.2.43 fix).** On foot within 6 m of another player's car, F takes the driver's seat when it is free and otherwise the nearest free passenger seat; G always a passenger seat (GTA Online's way). The game's own F went for the driver's door, which ViceHook locks while another player drives (the head shake). The client then asks the server for the seat (`getin`, which checks seats and the lock) and every screen seats the player from `vehicle.state`. A locked car's `vehicle.state` carries `access` (true for its owner and key holders); a game locks its copy only for a player without access, so the F8 lock looks the same on every screen.
- **Set `seats` to the game model's real seat count.** The server does not read the game's capacity. With too many, a `getin` (F8 menu, command, script) can seat a player the server counts but no game can show in the car (the provider never seats beyond the model's own seat count): that player is held at the car instead of riding in it. With too few, the game's other seats cannot be used. The SixM Online catalogue's counts come from the game's vehicle class (sedan, SUV, pickup, van, boat, helicopter: 4; sports, coupe, muscle, super, motorcycle, plane, utility, commercial, industrial: 2; cycle: 1; bus: 8), not from per-model readings. The host log `local_vehicle_seat` field `passengers_max` is the raw `GET_VEHICLE_MAX_NUMBER_OF_PASSENGERS`, which over-reports on this build (2-seat super cars read 5): do not copy it into a catalogue.

## Paint and parts: one look per car (0.2.43)

Every player's game makes its own copy of a SixM car, and until 0.2.42 each game picked the car's paint preset on its own: two players saw two colours. Since 0.2.43 the server keeps one **look** per spawn and every player's game puts it on ([server/vehicle_looks.hpp](../server/vehicle_looks.hpp), [shared/vehicle_look.hpp](../shared/vehicle_look.hpp)).

- **Format.** `PRESET;SLOT:ITEM,SLOT:ITEM,...`: an optional kit preset, then up to 64 mod-item slots, 8 hex digits each (`FDB508CB:00001A2B,96853611:000000FF`). Canonical form: upper case, slot order kept, a repeated slot keeps its first item, empty items and the tracker slot dropped. `online.garage` saves personal vehicles' looks in this form.
- **Where it comes from.** A record's `metadata.look` (a resource may set it; a personal vehicle's saved paint). Otherwise the first report from a game: the driver's, or with no driver whose client reports, any player's within the stream. After that only the driver changes it (Mod Shop, Kerosene paint), at most once every 2 s. A new spawn starts again from `metadata.look`. Reports never write the database.
- **Wire** (capability `vehicle-look`, 32768): the notice `vehicle.look` `{vehicle_id, generation, entity, rev, look}` on stream enter and on change only; `vehicle.state` adds `look_rev` (`"0"`: none yet). The client reports with the command `vehicle-look <entity> <generation> <look>`. Older clients get neither and cannot report; older servers never grant it.
- **In the game (0.2.43).** The game module fits the slots on the car's own handle and checks them at 0.4 s, 1 s and 4 s. A preset of another kit goes on as well when it is one of the same car (next version; `adapters/larp/model_presets.hpp`), so a script can ask for a police, taxi or ambulance version. **Known problem in 0.2.49:** on the two versions tried in the game (police and taxi `stanierg2`) the car came without its body, so do not use these versions yet. A preset of another car, or one of the three that leave a car without a body, is not applied (`look_preset_other_kit`). Log lines (`SixM vehicle look`, `look_applied`, `look_held` lines in the game log).
- **Versions to name in a look** (0.2.49; not usable yet, see the known problem above):

| Car | Version | Presets |
|---|---|---|
| `ambulance2` | Ambulance, the second version | `FA358EC9` |
| `apc` | Police APC | `C1445B20` |
| `bison1800` | Police Bison 1800 | `272B583F`, `916E4C03` |
| `blast` | Police Blast | `825481B7` |
| `brigade` | Police Brigade | `86A3B6ED` |
| `buffalo` | Police Buffalo Classic | `1FD2CC6C` |
| `buffalo6` | Police Buffalo | `845C4327`, `84F29776`, `6FCFC207` |
| `buzzard` | Police Buzzard | `FB5578D8`, `E1681937`, `A9D7B3AF`, `EDACB07B`, `5630C72C` |
| `coquette4` | Police Coquette | `5E3E0034` |
| `gauntlet4` | Police Gauntlet | `087D0BC4`, `829DF565` |
| `granger` | Police Granger | `F6263CCA` |
| `granger3600lx` | Coast Guard Granger 3600LX | `09BB8533` |
| `landstalker2` | Police Landstalker | `82D4A58C` |
| `lowline` | Police Lowline | `25A217E7`, `FEB8CA15`, `F8C7DE61`, `A8CE1EF9`, `8FAD92A8`, `AA183385` |
| `lurepredator` | Police Lurepredator (boat) | `283E04D0` |
| `minivan` | Taxi Minivan | `1E3584FF` |
| `montagne` | Police Montagne | `B6213FB3` |
| `patriot3` | Military Patriot | `17F1455E`, `72D8A125`, `97AB04DB`, `177A4C8A` |
| `riot` | Police Riot | `0948AC66`, `178648E1`, `07EC61DC` |
| `stanierg2` | Police Stanier | `8BDE041C`, `2CA274DE`, `7F8AE636`, `D75192A7` |
| `stanierg2` | Taxi Stanier | `56C55834`, `9B0D3072`, `6A501E37` |
| `tempesta` | Valiant Tempesta (Police) | `AA5C6802` |

- **Factory preset (0.2.43 car colour fix).** A car showed red on its driver's screen and silver on another player's although that copy held every slot (`look_held 11/11`): each game builds its copy from a factory preset it picks at random (the Animus has 17), and no native reads the preset back. Every copy, the first reader's own included, is now put on one preset of its kit with `_APPLY_VEHICLE_PRESET_BY_HASH`: the one the look names, else the one its paint picks (`paintSeed`, the same on every game), then the slots once it settled (1 s). The driver's later reports name it (`PRESET;...`). Log lines: `look_presets` (the copy's possible presets), `look_preset_put`, `look_applied ... preset=`, and `look_driver_read` / `look_readback` with the paint items' colours (`rgb=`), which should match on both screens.
- **Kept on (0.2.43 fix, two-client test).** A held look is checked every 5 s and put back when the game changed it (`look_drifted`); one that did not take is tried again after 10 s instead of never. Shared traffic and parked cars find their handle in the player's nearby vehicles too (parked cars had none, so their paint was never put on or reported), and stay invisible until the server's paint holds (at most 3 s, `SixM car shown`). Police cars share their first owner's paint like traffic.
- **Radio and siren (0.2.43 fix).** Two look slots that are no mod item: `5AD10001` the radio station (its JOAAT32 hash, `077E9145` = off) and `5AD10002` the siren (1 on). The driver's game reads its station with the look, so a passenger and anyone near hear the driver's station (the change reaches the others within the 2 s look rate); the server puts the siren on its police cars for every screen. Older game modules fit them as unknown items, which does nothing.
- **What the game shows.** At most 32 SixM cars, the nearest first (a car already shown keeps its place unless a new one is more than 20 m nearer); the car you drive always.

## Lua API (resources)

Grant permissions per resource in `[grants]`: `vehicles.read`, `vehicles.manage`, `vehicles.admin`. Every function takes one table and raises errors that start with a reason. The full list, with arguments and returns, is in [msix-capabilities-c013.json](msix-capabilities-c013.json). C013 adds:

| Function | Permission | What |
|---|---|---|
| `msix.vehicles.model_key{asset}` | read | `"0x…"` key of a game model name |
| `msix.vehicles.spawn_temporary{character_id \| owner, model, location, bound_to?, idle_despawn_s?, plate?, metadata?}` | manage | register and spawn a vehicle that is deleted when it leaves the world |
| `msix.vehicles.spawn{vehicle_id, location, bound_to?, idle_despawn_s?}` | manage | as before, with cleanup options |
| `msix.vehicles.drive{…, motion?}` | manage | a driver proposal with `{pitch, roll, vx, vy, vz, yaw_rate}` (clients send these over the wire; scripts rarely need it) |
| `msix.vehicles.report_damage{vehicle_id, generation, character_id, health, wrecked?}` | manage | the driver's damage readback; parts only go down; `wrecked` destroys |
| `msix.vehicles.set_health{vehicle_id, health}` | manage | the server's change, up or down (repair shops, scripted damage) |
| `msix.vehicles.grant_model{character_id, grant}` / `revoke_model` | admin | entitle a character to a restricted model id or tag |
| `msix.vehicles.model_entitlements{character_id}`, `may_drive{character_id, model}` | read | check entitlements |

A vehicle value now also has `temporary`, `health = {engine, body, tank}`, `motion` and `spawn = {bound_to, idle_despawn_s}`.

**Events** (`msix.on`): `gameplay.vehicle.damaged` `{vehicle_id, health, previous, condition, wrecked, generation?, character_id?, session?}`, `gameplay.vehicle.model_granted` / `model_revoked` `{character_id, grant}`, `gameplay.vehicle.removed` `{vehicle_id, reason?}` (`temporary` when a temporary vehicle went away), and the C009 events (`spawned`, `despawned` with reason `owner_left` or `idle`, `entered`, `left`, `destroyed`…).

**Errors:** `invalid`, `not-found`, `not-owner`, `stale`, `occupied`, `locked`, `too-fast`, `restricted` (model entitlement), `capacity`, `unavailable`, `unsupported` (model not in the catalogue), `name-taken` (plate), `no-session`.

### Example: a rental counter

```lua
-- rent <session> <model>: a temporary car bound to the renter, gone 10 minutes after it is left empty.
msix.commands.register("rent", "rent <session> <model>", function(args)
  local id = msix.resources.call("gameplay.characters", "character_of", args[1])
  local p = msix.world.player_pose({session = args[1]})
  msix.economy.take({character_id = id, currency = "USD", kind = "cash", amount = 5000, reason = "rental"})
  local ok, car = pcall(msix.vehicles.spawn_temporary, {character_id = id, model = args[2], bound_to = id, idle_despawn_s = 600,
    location = {x = p.x + 3, y = p.y, z = p.z, heading = p.heading, world = msix.instances.of({character_id = id}).instance}})
  if not ok then
    msix.economy.grant({character_id = id, currency = "USD", kind = "cash", amount = 5000, reason = "rental refund"})
    error(car, 0)
  end
  return "rented " .. car.plate
end)
```

### Example resources (copy from `server/examples/` into `resources/`)

| Resource | Commands | Shows |
|---|---|---|
| `vehicles.freeroam` | `spawncar <model>`, `dv`, `getin [seat]`, `getout`, `vehicle` | temporary bound spawns, nearest-vehicle entry, permission-controlled spawning (`allowed_models`, restricted models) |
| `vehicles.dealership` | `dealership`, `buy-vehicle <model>` | prices from config, charge then register, refund on refusal, plates |
| `vehicles.police` | `patrol on\|off` | restricted models, tag entitlements, a server-owned motor pool, locks and keys |
| `gameplay.garage` (C009) | `garage`, `car`, `park`, `lock`, `board`, `leavecar` | persistent owned vehicles |

### UI pages (TypeScript)

```ts
// A list of the vehicles streamed to this player, with their damage (types: sdk/ui/sixm-game.d.ts).
const cars = new Map<string, string>();
msix.on('vehicle.state', (v) => {
  const engine = v.health ? Math.round(v.health.engine / 10) : 100;
  cars.set(v.vehicle_id, `${v.model} ${v.plate || '-'} engine ${engine}%${v.temporary ? ' (rental)' : ''}`);
  show([...cars.values()]);
});
msix.on('vehicle.removed', (v) => { cars.delete(v.vehicle_id); show([...cars.values()]); });
```

Pages never move vehicles: movement goes through the client's control grant, and changes through server commands.

## Runtime adapter contract (for whoever binds a game)

`adapters/contract/adapter.hpp` (C++), called on the client's main thread:

| Call | When | A game binding should |
|---|---|---|
| `createVehicle({entity, modelKey, spawn}, sample) -> Handle` | a vehicle enters view, or a world reload | create an owned vehicle of that model at the sample; empty handle when it cannot. The game creates vehicles asynchronously, so a binding may return a reservation (C006 lifecycle ticket) and ignore presents until the vehicle exists |
| `presentVehicle(handle, sample)` | each frame, for vehicles someone else drives | set position and rotation; velocity is there for smoothing |
| `retireVehicle(handle)` | leave scope, destroy, shutdown | delete the owned vehicle and confirm |
| `vehicleControl(entity, handle, true/false)` | this client got or lost the grant | hand physics to the local game / take it back |
| `controlledVehicle(entity, handle, last) -> sample?` | every 50 ms while controlling | read the vehicle's transform and velocity |
| `correctVehicle(entity, handle, sample)` | the server refused a sample | put the vehicle back |
| `vehicleCondition(entity, handle) -> {engine, body, tank, wrecked, modelKey}?` | while controlling | read damage and the model actually shown; the client reports changes once a second |

The defaults do nothing, so adapters without vehicle support still join. Seats come from `vehicle.state` (`seats` lists sessions). Seating the local player and remote avatars is the binding's work.

### Larp provider dependency and evidence

The private seat trial reports a physical seat change to the server with the vehicle ID and spawn generation. During a direct seat swap it requests release of the previous seat, waits for the authoritative seat list to clear, then requests the new seat if it is free. A rejected entry requires another physical change to retry. These transitions are covered by mailbox tests. Physical driver and passenger behaviour still requires two game clients.

**Riding together (0.2.41).** A remote player the server seats in a car is held in every game that shows the car: its ped gets no on-foot moves (it used to walk to the pose the server pins to the car and stand on the roof), and once seated it is checked every 250 ms and seated again if the game took it out. A player whose game seats them where the server does not (a lost or refused entry, a driver the server freed after a quiet spell, an empty driver's seat whose driver's replica was not seated yet) asks again after 1.5 s, every 3 s: `getin` for that seat when it is free, otherwise for the first free seat, which the game then moves them to. Still unseated after 5 s (locked, full, another player's seat), the game takes them out (host log `entry_refused`). Tests: `vehicle-seat-claim`, `vehicles` (an onlooker sees the passenger's entity in the passenger seat and the seat freed after exit).

**Relocation in activities (0.2.41).** In a non-default instance (a race, a mission) a relocation is refused when it jumps more than 300 m (`vehicle_relocation_refused`); freeroam keeps any distance.

The earlier v0.2.17 ViceHook source (revision `772b4af`, `sdk/inc/main.h` and `src/spawn.cpp`) exposes a typed `spawnVehicle(modelKey, position, heading, out)` for build 1.0.2.1. It waits on the script fiber for up to 300 frames. On timeout it returns failure to the caller while the task can still complete. The resident sweeper releases the task when it settles, but does not deliver a late vehicle identity for checked cleanup. Retrying that call can therefore create another car. The resident C006/C007 split submit/poll/release operations and callback ownership checks currently cover characters.

The v0.2.18 private candidate uses ViceHook revision 273e1e4. It reserves a vehicle before submission, polls the same ticket across frames, binds the result to its SixM entity and spawn generation, and reads back the model, pose and seats. Late completion and occupied retirement go through the resident owner. The driver is seat 0 in the SixM protocol and seat −1 in the native observer. Vehicle trial profiles opt into a single observed model, Ganado. The public preset awaits an in-game demonstration of the same car on both clients, including passenger handover, tilt calibration, world changes and removal. Ambient and arbitrary imported vehicles remain outside this trial.

The client records changes as `local_vehicle_observation` with the observation epoch, interval, occupancy and 64-bit model key. A null value means unavailable. This reads the existing gameplay observation mailbox, checks its age and world interval, and sends no vehicle commands. The pair-capture host log additionally records the observed native seat and maximum passenger count when the existing callback can read both. A nearby or occupied Ganado can establish catalogue evidence, but matching a model cannot establish that the vehicle belongs to a particular network spawn.

Provider acceptance requires an owned creation ticket tied to the network entity, spawn generation and host world. Repeat creation and retirement during pending completion, stream-out, world reload and disconnect. Verify that late completion releases its owned entity exactly once. For two clients, compare the created model and seats on each actual instance, check authority transfer and stale samples, then confirm removal on both. Keep the public capability gate closed until the private implementation passes this two-client trial.

## Prompts for coding agents

- "Write a SixM resource that sells `ganado.civilian` for 25,000 from the bank account and registers it with a plate. Use only functions listed in docs/msix-capabilities-c013.json, refund if registration fails, and grant the resource vehicles.read, vehicles.admin, economy.read and economy.admin."
- "Add a `towtruck` command that despawns any empty spawned vehicle within 10 m of the player, for characters with the `tow` entitlement tag. Check `msix.vehicles.model_entitlements`."
- "Make a UI page that shows the driven vehicle's health from `vehicle.state`. Do not send commands from the page."

Never invent catalogue models. Add an asset to the catalogue only when it is a real game model name, and mark it `experimental` until a runtime reads it back.

## Troubleshooting

| Symptom | Cause |
|---|---|
| `unsupported: vehicle model 'x' is not in the catalogue` | the model id is not in `[vehicles]` catalogue (the shipped configuration lists none) |
| `restricted: model … needs an entitlement` | restricted model: `grant_model` the character (model id or tag) |
| Client log shows no `vehicle` lines | the client did not pass `--vehicles 1` with `--shared-world 1` and `--login`, or the server has no vehicle service (configure log: `msix_gameplay 0.5`) |
| `vehicle_sample_refused` with `too-fast` | the driver moved faster than `max_speed_mps` × 1.25: raise the model's limit or check the runtime's units (m/s). Since 0.2.38 the line is per vehicle: the first five of a run, then one every 5 s with `run` (count) and `run_ms` |
| `vehicle_recovered` / `vehicle_sample_recovered` | a run of refused samples ended (msix_gameplay 0.5.1): after a crash's velocity spike or a physics pop the vehicle caught up (`refused`, `after_ms`, `jump_m`). Before 0.5.1 such a car stayed refused until it stopped, and snapped back to the last accepted place on exit |
| Client log `SixM vehicle create_failed … model_not_loaded` (or `submission_refused`, `not_created`, `collision_unavailable`) | the game did not create the car the server spawned. The F8 menu says so and brings back the player's last land vehicle that worked (never an aircraft or a boat), or none. `model_requested … in_cdimage=0` means the game does not know the model key: check the catalogue's `asset` |
| Every car fails `not_created … state=0` on one game only (others create them), after a death or another fade | the resident ViceHook.dll before its fix `013d28b` held every car that existed during the fade as an old-world identity and refused every later creation while it existed. Ship the resident DLL the package pins; a loading screen still leaves that car unresolved (untouched), but no longer stops other cars |
| Client log `SixM vehicle waiting_model` / `waiting_collision` / `waiting_create` | a create step has waited 3 s; the line names the step. The player's own car is created without the collision check after 8 s, and a model that has not loaded after 20 s fails the create |
| `vehicle_sample_refused` with `not-owner` or `stale` right after a seat change or a despawn | a sample in flight from the previous driver or for the removed spawn: expected, at most a few |
| A car vanished with players inside | its bound character left `owner_grace_s` ago, or it was idle for `idle_despawn_s` (`gameplay.vehicle.despawned` reason) |
| `vehicle_model_readback` with `"match": false` | the runtime shows another model than the catalogue key: fix the catalogue's `asset` |

## Manual acceptance (one session, needs a game binding)

1. Start the server with a catalogue that lists only assets read back in game, and copy `vehicles.freeroam`.
2. Player A: `spawncar <model>`. Expected: one vehicle in A's game, A in the driver's seat, the server log shows `vehicle_model_readback` with `match: true`.
3. Player B within 50 m sees the same vehicle model move smoothly, with its pitch on slopes, without jitter or duplicates.
4. B: `getin`. B's avatar sits in the passenger seat on both screens and moves with the vehicle.
5. A: `getout`, B: `getout`, `getin 0`. B drives; A sees B driving; no rubber-banding.
6. Damage the vehicle. `vehicle` shows lower engine or body values; repeated reports never raise them.
7. A leaves the game. After `owner_grace_s` the vehicle disappears for B, B stands where the vehicle was, and no game entity is left behind (check with the runtime's entity count).
8. Repeat 2–3 after a world reload on B's side: the vehicle comes back as the same model.

Record each step's result in the assignment report as verified or failed. Until then the status table above stands.
