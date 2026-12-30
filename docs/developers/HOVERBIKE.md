# msix.hoverbike: the Skyhook hoverbike

A bike that hovers over ground and water, takes off, flies, boosts, brakes in the air, and carries homing and straight
rockets and flares. Every player near sees the same flight, rockets and explosions. **Off on every server until its owner
switches it on.** Not seen in the game yet: tested with simulated games only. How it looks and sounds: [HOVERBIKE_LOOK.md](HOVERBIKE_LOOK.md).

## Switch it on

`gameplay.toml` (the server also needs a vehicle catalogue with `pulsebike`; the Online preset has one):

```toml
[hoverbike]
enabled = true          # everything below has these defaults
top_speed_mps = 60      # 15-75, with boost
max_bikes = 16          # on the server at once, 1-64
rockets = true
homing = true           # false: straight rockets only
rocket_count = 20       # 0-200
cooldown_s = 1          # between two rockets, 0.25-60
reload_s = 30           # from empty to full; 0: only msix.hoverbike.refill
lock_range_m = 300      # 0-400
flares = true
flare_count = 20
flare_cooldown_s = 5
flare_s = 4             # no rocket can lock the bike this long
damage_players = 70     # at the centre of the blast; 0: rockets hurt nobody
damage_vehicles = 450   # of an engine's 1000; 0: harmless
blast_m = 6             # 1-15
street_cars = true      # the server's street cars can be locked, hit, thrown and set on fire
street_people = true    # people on the street are hit and thrown; they are never locked
damage_people = 200     # at the centre, 0-1000; a person has 100-200
burn_s = 8              # how long what stood near the centre burns, 0-10; 0: no fire
throw_force = 1.0       # how far street cars and people fly, 0-2
safe_spawn_m = 40       # no rocket is fired or hurts this near a spawn or respawn point; 0: anywhere

[[hoverbike.safe]]      # more safe places, up to 64
x = -100.0
y = 200.0
z = 30.0
radius = 80

[grants]
"example.hoverbike" = ["sixm.hoverbike", "world.read", "instances.read", "commands.register"]
```

A wrong value stops the server's start with the reason. Who gets a bike is a resource's decision:
[example.hoverbike](../../server/examples/example.hoverbike) gives one on `/hoverbike`.

## Lua (permission `sixm.hoverbike`)

| Function | |
|---|---|
| `hoverbike.enabled()` | whether `[hoverbike] enabled` is true |
| `hoverbike.spawn{character_id, location, idle_despawn_s?, bound?, replace?, generation?}` | a hoverbike with that character on it; arguments and result as `msix.vehicles.spawn_driven`: `{vehicle_id, generation}`. Errors: `off`, `limit`, `occupied`, `stale` |
| `hoverbike.status{session}` | `{entity, rockets, flares}` of the hoverbike the player rides, or `nil` |
| `hoverbike.refill{session, rockets?, flares?}` | sets what is left (0-200; left out: full) |

Afterwards it is a vehicle like any other: `msix.vehicles.get`, `despawn`, `enter`, `leave`.

| Event | |
|---|---|
| `hoverbike.fired` | `session, entity, target` (0: straight), `rockets` left |
| `hoverbike.hit` | `session` (the shooter), `victim` (a session), `entity`, `in_vehicle`, `damage`, `direct`; for the street no `victim`, but `kind` = `"car"` or `"person"` |

A hit on a player also gives the usual `sixm.combat.hit` with `kind = "rocket"`; PvP off, PvP protection and spawn
protection count as for any weapon.

## Keys

| | Keyboard | Pad |
|---|---|---|
| Gas, reverse | W, S | RT, LT |
| Turn | A, D | left stick |
| Up, down | left Shift, left Ctrl | left stick back, forward |
| Airbrake | Space | A |
| Boost (recharges, faster near the ground) | Q | L3 |
| Down onto its cushion of air | X | D-pad right |
| Fire | left mouse button, right Ctrl | RB |
| Homing on, off | R, middle mouse button | R3 |
| Flares | G | B |

With a rider it always hovers, at rest with its feet 0.14 m above the ground; it never stands on wheels. X in the air sinks to that
height; climbing or boosting ends the sinking.

## The camera

While the bike hovers it has its own camera: about 6 m behind and a little above, further away and wider with speed and
boost. The mouse or the right stick turns it freely; 1.5 seconds after the last touch it swings back behind the bike. It
starts from the game's picture and eases back into it. It stays in front of walls, glass and the ground. The game's own
camera is used in first person, in menus and the map, and as soon as the rider leaves, falls, dies or is
arrested. It does not tremble at speed (a boost jolts it once), and a pole or wire that goes by between it and the rider
does not pull it in. If the script camera does not work, the game's stays, with one line in `ViceHook.log`.

## Who decides what

- **The rider's game** flies the bike, in fixed steps, so 30 and 144 frames a second fly alike. The others get the
  ordinary vehicle records and one byte (blades, airbrake, wall, airborne, throttle) when it changes.
- **The server** flies every rocket itself and says once what it hit; every game shows that end. It looks at the targets
  where the shooter saw them (ping, at most 450 ms back). A shot is refused only for: nothing left, too soon (0.6 s of
  slack), not on that bike, too far from it, a safe place. Nothing here kicks or reports anybody.
- **Getting away from a homing rocket.** It turns onto its target and then flies to where the target will be, circles
  included, so flying on, turning and boosting do not help. A hard brake about 0.3 to 1.5 s before it arrives, or a sharp
  turn about 0.7 to 1 s before, mostly shakes it off, best when it does not come along the bike's own line. Flares draw it
  away. A rocket that has flown past does not come back.
- A rocket can lock vehicles this server spawned and the shared world's street cars (`[population]`). People are never
  locked: a straight rocket goes off on them. Police cars, and cars the server does not know, are not locked either: the
  marker may close on one, but the rocket flies straight.
- A blast on the street is decided once, by the server: who is hit (the nearest twelve), how it flies, how hurt it is, how
  long it burns. The one game that runs a body throws it, by the same way as super strength
  ([POWERS.md](POWERS.md)), and everybody sees that flight. It works without `[powers]`. A thrown car gets no explosion of
  the game's own: only one player would see it. Players on foot are hurt, not thrown. A parked player's car is damaged,
  not thrown.
- **Wanted level.** With `[combat] witness_reports = true` (only SixM Online has it on) an explosion that somebody on the
  street can see gives `[combat.witness] explosion` stars (0-5, default 2), at most once per witness cooldown.
- The server knows no buildings. The shooter's game says when a rocket met a wall; a changed game could keep quiet about
  it and shoot through one.
- A rider who gets off or falls in the air: the bike falls in every game, and the rider's game says where it lies. If it
  cannot (a disconnect), the server takes the bike away after 12 seconds.
- Clients without `hoverbike` support see an ordinary flying bike, without rockets.

## Even steps

A bike at 60 m/s moves one metre a frame at 60 frames a second, so a step that is 5 % too long is seen as a jerk. SixM's
script runs at a different moment inside every frame; a step taken from the clock between two runs is up to a third off,
although the pictures come evenly. So the bike, its camera, its flames and the place sent to the others all use one clock
(`shared/frame_clock.hpp`): the game's own frame time while it adds up to the real time, else the real time evened over
the last 24 frames. The speed on the bar is the flight model's, not a distance divided by a time.

While a bike flies fast, `ViceHook.log` gets a line every 10 seconds: `SixM Skyhook even: 590 frames at speed, the bike's step
is off its neighbours' by 1.1 % (9 of 10 under 2.9 %), the camera's by ...; placed, time from the game`. Above about 5 % it is
seen. `hoverbike-even` tests it with steady, uneven and late frames at 30, 60 and 120 a second, for the rider and for others.

For comparing in the game: an empty file `sixm-hover-velocity.on` in the ViceHook mods folder makes the bike fly by its
velocity first.

## When something fails

The bike is frozen while it flies and placed every frame, exactly where the flight model has it. The rider's game compares
where it is with where it was put. If placing does not hold for three half-seconds in a row, the bike flies by its velocity
instead; if that does not hold either, it is an ordinary motorcycle for the rest of the session. Each change is one line in
`ViceHook.log`. Walls, landings, teleports and hanging frames do not count.

Fences, bars and glass are walls for it too. A bike under the map for half a second goes back to its last safe place, at
rest: `SixM Skyhook: under the map; back at the last safe place`.

A game function that does not work is not used again that session, with one line `SixM Skyhook: ...` in `ViceHook.log`; the
bike stays rideable. Without a hover grant from the server it is an ordinary Pulsebike.
