# Powers (after 0.2.46)

Players fly, super-jump, throw people and cars and burn them with their eyes, and everyone near them sees the same: the pose, the
path, the trail, the blow, where a body lands, where a beam goes. Off unless the server turns it on. The ready server is [`mode = "heroes"`](SERVER_MODES.md), SixM Heroes.

```toml
[powers]
enabled = true                 # without this no resource can grant powers and nothing else on this page applies
everyone = ["flight", "jump"]  # what every player has without a resource; default: nobody
flight_mps = 45                # defaults of the numbers below
jump_m = 15
look = "sky"
allow = ["flight", "jump", "strength", "heat_vision", "bolt", "ward", "cage", "gate", "storm", "banish"]  # a power not listed is off here, whatever a resource grants; default: all
glow = "2BE07A"                # the colour of bolt to banish, RRGGBB
safe_spawn_m = 60              # nobody is hit within this of the spawn and the respawn points; default 20, 0: everywhere

[[powers.safe]]                # more places without them
x = 0.0
y = 0.0
z = 0.0
radius = 50

[powers.strength]
players = true                 # what can be thrown; all three are the default
people = true
cars = true
players_cars = true            # with cars: also the cars players spawned or parked, while nobody sits in them
damage = 15                    # to a player, before armour; 0: thrown, not hurt
damage_people = 35
force = 1.0                    # how far things fly, 0.25-1.5

[powers.heat_vision]
players = true                 # what a beam can hurt; all three are the default
people = true
cars = true
damage = 12                    # to a player, for each second in the beam, 0-200
damage_people = 40

[powers.hex]                   # bolt, ward, cage, gate, storm, banish
players = true                 # whom bolt and storm can hurt and a cage can hold; all three are the default
people = true
cars = true
cage_players = false           # true: a cage holds players too
damage = 20                    # a bolt, to a player, 0-1000; its second body takes 0.7 of it, the third 0.5
damage_people = 50
damage_cars = 120
ward = 150                     # points of damage a ward takes, 10-2000
gate_m = 150                   # how far a gate goes, 20-150
```

```lua
-- permission sixm.powers
msix.powers.grant({session = s, powers = {"flight", "jump"}, look = "storm", flight_mps = 60, jump_m = 20})
msix.powers.grant({session = s, powers = {"bolt", "ward"}, glow = "2BE07A"})
msix.powers.revoke({session = s, powers = {"flight"}})   -- powers left out: all this resource gave
msix.powers.get({session = s})                            -- {powers, look, flight_mps, jump_m, glow} from everyone who gave some
msix.powers.supported({session = s})                      -- powers are on and that player's client knows them
msix.powers.supported({session = s, power = "bolt"})      -- that one: allowed here, and their client knows it
msix.powers.enabled()                                     -- [powers] enabled = true on this server
msix.on("powers.changed", function(e) end)                -- e.session, e.power, e.active: took off, landed; a ward, cage, gate, storm or banishing began, ended
msix.on("powers.hit", function(e) end)                    -- e.session hit e.entity: e.kind "car", "person" or "player" (then e.victim), e.power "strength", "heat_vision", "bolt", "storm" or "banish"
```

| Field | |
|---|---|
| `powers` | `"flight"`, `"jump"`, `"strength"`, `"heat_vision"`, `"bolt"`, `"ward"`, `"cage"`, `"gate"`, `"storm"`, `"banish"` |
| `look` | the trail: `"none"`, `"sky"`, `"ember"`, `"storm"` |
| `flight_mps` | top speed with the boost, 5-80 |
| `jump_m` | height of a super jump, 2-60 |
| `glow` | the colour of the last six, six hex digits; the newest grant's |

- `grant` replaces what your resource gave that player before. It answers `false`, without an error, when powers are off, the
  client is too old, or the player is not in the world: grant on `session.character_activated`.
- A client that knows powers but not the last six (0.2.48) gets the others of the same grant.
- Several resources may grant: the player has all of it, the higher numbers and the newest look.
- A grant ends with the character, with your resource, and on leaving. A player in the air is then brought down, not dropped.

## SixM Heroes: the page and the charges

`powers.freeroam`, the resource of `mode = "heroes"`. A player is one hero and has that hero's powers; the choice is kept with
the character.

| Hero | Powers | |
|---|---|---|
| Paragon | flight, jump, strength, heat vision | what a new player is (`hero = "paragon"`) |
| Skyward | flight, jump | 65 m/s |
| Titan | jump, strength | jumps 35 m |
| Emberline | flight, jump, heat vision | 50 m/s |
| The hexlord (last in config.toml) | flight, strength, bolt, ward, cage, gate, storm, banish | 30 m/s, a green glow |

Each has a costume for men and for women out of the game's own clothes: [Hero looks](HERO_LOOKS.md).

- **The page** (F2, or `/heroes`): hero, trail, costume, powers on and off. `/hero <hero>|<trail>|men|women|own|on|off` does the same.
- **F8 > Online > Heroes** (after 0.2.48): the same heroes as a list, with a controller too; also where the server gives players no mod menu.
- **Charges**: up to 3 marks on the map. Press E at one: 60 seconds of 1.5 times the flight speed and jump height, never above
  the server's limits. First come, first served. They appear only where players have walked on level ground, so an empty
  server has none at first.
- Heroes, numbers and charges are in its `config.toml`; override them with `[resource_config."powers.freeroam"]`.

## Keys

| | Keyboard | Controller |
|---|---|---|
| Take off, land | J, or Space twice | A twice |
| Fly | W A S D, the camera steers | left stick |
| Up, down | Space, Ctrl | right, left trigger |
| Boost | Shift | left stick press |
| Super jump | hold Space at a jump | hold A |
| Strong punch | left mouse, unarmed | not yet |
| Slam the ground; in flight: dive and slam | X | not yet |
| Lift the car or person in front | Z | not yet |
| Throw what you hold, along the camera | Z or left mouse | not yet |
| Put it down | X | not yet |
| Heat vision, while held | H | not yet |
| Stand like a hero, until you move (any power) | K | not yet |
| Power wheel (bolt to banish): point with the mouse, let go | Q, held | not yet |
| Take that power and use it at once | 1 to 6, while Q is held | not yet |
| The power before the last one | Q, tapped | not yet |
| Use the chosen power where the camera looks | R | not yet |

Nothing happens while a page, the chat, the phone or a menu has the keys, in a vehicle, in water or while knocked over.
No power starts or shows while a respawn or teleport curtain covers the screen. X and Z say in a short line why they did
nothing, where it is a rule (a cooldown, nothing in reach).
Q is the game's cover: whoever has one of the six powers has no cover. Is push to talk, the chat or the player list on Q or R,
the wheel moves to L and the use key to U; the line at the bottom of the screen names the key that counts.

## Super strength

| Move | Reach | Again after |
|---|---|---|
| Punch | 3.2 m, a car 4.5 m | 0.8 s |
| Slam | everything within 8 m, 11 m out of a dive; at most 12 bodies, the nearest first | 6 s |
| Lift and throw | 2.5 m from the nearest side; held for at most 30 s, then put down | 1.5 s |

What it throws: other players, the people and the parked and passing cars of the shared street (`[population]`; without it only
players), and the cars players spawned or parked (`players_cars`). Never: a player with PvP Protection on, in a vehicle, freshly
spawned or thrown a moment ago (4 s of rest), players without the power's client, a car with a player in it, planes and
helicopters, police, shopkeepers, animals, or a game's own unshared street.

- The player's game only asks. The server looks at who may, where both stand and how late the connection is, picks who is hit
  and how fast each body flies, and tells everyone within 150 m the same numbers. A request that does not hold does nothing:
  nobody is kicked for one.
- One game pushes each body: a player's own, and for people and cars the game that already runs it. Lifting takes the body over,
  so what is thrown is run by the thrower's game. The others draw its samples.
- A player's car that nobody sits in is run by no game. The server lends it to the thrower's (at most 4 at a time) until it lies
  still, keeps its new place, and ends the loan at once when somebody gets in. Its owner, lock and condition stay as they were.
- However a hold ends (X, the time, death, a vehicle, a revoked power), the car or person goes to a free place on the ground
  beside the holder, never onto them. The time limit exists because nobody else can use what is held; the player is told 5 s before.
  In the air it falls from behind the flyer. When the holder leaves the server, a player's car goes back to where it was taken from.
- Z takes what the camera looks at first, then what the player faces, then what it touches: at most 2.5 m from the nearest side of
  the car.
- A thrown player's movement check is raised for 6 seconds, so being thrown is never counted against them.
- Someone who joins while a car is held sees the holder with raised arms; blows from before are not replayed.

## Heat vision

Hold H, on foot or in the air. The eyes glow for a quarter of a second, then a beam goes to what the middle of the screen is on, at
most 60 m. It lasts 3 seconds and is full again after 5; the bar at the bottom shows what is left.

- Five times a second the server hits the first body on that line. A player loses health by the server's own count, a person by the
  game that runs it. A car burns after 1.5 seconds in the beam: 8 seconds of fire for everybody, no explosion, no damage to the car.
- It hurts nobody super strength may not hit (above), and nobody out of or in a safe zone: there it is only light. The first body
  stops it, also one it may not hurt.
- The player's game says where it looks and how far its own view goes before a wall. That can only shorten the beam; nothing it says
  names a victim. An aim older than 0.7 seconds hits nothing.
- The aim goes to every viewer with the body's own samples, so the beam turns with the body, also for someone who joins while it is on.
  `powers.hit` comes at most once a second for the same body.
- At most 6 beams are drawn on one screen, the nearest ones.

## Bolt, ward, cage, gate, storm, banish

One pool of 100 energy for all six; 7 come back each second.

| | What it does | Reach | Energy | Again after |
|---|---|---|---|---|
| Bolt | lightning from the hand to the first body on the line, then to two more within 8 m; throws people down, jolts cars and hurts their engine | 60 m | 14 | 0.9 s |
| Ward | a sphere for 10 s that takes every blow, bullet, bolt and fall until it has had `ward` points, then breaks; asked again: put away | self | 30 | 8 s after it ends |
| Cage | a ring of light, 7 m, 10 s: people of the street and cars inside stay inside | 40 m | 30 | 14 s |
| Gate | step out at the place aimed at | 150 m | 25 | 3 s |
| Storm | lightning out of the sky within 10 m of a place for 6 s, a stroke every 0.4 s; never its own hero | 60 m | 45 | 15 s |
| Banish | a person of the street goes through a portal and is gone for everybody; never a player, never a car | 40 m | 20 | 3 s |

- The player's game says where the player stands and what the middle of the screen is on. The server decides the rest: whether it
  may, whom it hits, how hard. A request that does not hold gets a short reason and nothing else.
- Bolt and storm hurt nobody super strength may not hit (above). The first body stops a bolt, also one it may not hurt. A
  player is thrown down by them at most every 4 seconds, but hurt each time.
- Safe zones: no bolt, cage, storm or banishing out of one or into one. Ward and gate work everywhere.
- **A cage holds no players** unless `cage_players = true`, and never one who may not be hit. It holds only what a game runs that knows cages. Whoever is out,
  dead, lifted or has a player at the wheel is let go, not pulled back. At most 24.
- A blow a ward takes costs no health, throws nobody and is still a fight for PvP Protection. A death the player's own game reports stays a death.
- A gate is not a teleport for combat: no protection and no healing at the exit. The street there is filled as soon as it opens.
- Not in a vehicle, not in an arena, and (except the ward) not with something over the head.
- How it is drawn (`adapters/larp/hex_draw.hpp`): on the overlay, so without depth. The game looks whether a wall stands before each
  thing (four looks a frame); behind a car or a lamp post the light still shows. One frame has at most 1500 pieces and 10 lights for
  all heroes together, the nearest first; in a crowd the farther ones get plainer. Nothing is drawn beyond 150 m or of another instance.
- Pictures are made on the player's PC, one set for each glow colour (four sets a session, then the nearest), in `%LOCALAPPDATA%\SixM\hud`.
- Everybody within 150 m sees them, also who comes later. All of it ends with its hero: death, another hero, another instance, leaving.
- `sixm.hex.*` notices go only to clients with the capability; the others see the player and what bodies do, nothing else, and are never hit.

## How flying moves

The numbers are in `adapters/larp/power_flight.hpp` (`PowerPilot`, `SpeedView`) and hold for a top speed of 65 m/s;
`tests/power_tests.cpp`, suite `feel`, keeps them.

- **Take-off** and **super jump** from the ground: 0.15 seconds of crouching with the feet down, then up (a take-off at 19 m/s).
  Out of a jump or a fall it flies at once.
- **Speed**: two fifths of the top speed without the boost. The boost begins with a kick (33 m/s after half a second).
- **Momentum**: letting go, it runs on for a second (12 m), out of a boost 1.8 seconds (45 m); pulling back stops it sooner.
- **Turns** are flown: a quarter turn takes half a second, at full boost about a second.
- **Hovering** drifts by about a hand's width. **Landing** slows down over the last 9 metres.
- **The body** leans when slow and lies flat only from about 45 m/s, banks by how hard a turn pulls and rears up when it brakes.
- **Walls**: a flyer is placed, not moved by the game, so SixM looks along the whole step first (middle, head, feet, both sides;
  `adapters/larp/body_sweep.hpp`) and stops or slides. Fences, bars and glass count as walls. Where the ground below is not found
  a flyer goes down slowly and only as far as about the height of the last known ground, and cannot dive. Towards a
  part of the map that is not loaded yet, 8 m/s near the ground.
- **Under the map** for half a second (no ground below and ground overhead, or far below everything): back to the last safe place,
  hovering. Log: `SixM powers: under the map, or no ground below: back at the last safe place`.
- **The camera** (only the flyer's own) moves back and widens with speed, jolts at a boost and sinks a little at a landing.

`shared/power_motion.hpp` says what a body is doing (phase and since when, speed, push, turn rate, bank, the last strength move,
what is held and how big it is) from what every game already has, so it is the same on every screen and not sent. In the game
module: `PowersHost::motion(entity)`, 0 for the local player.

`shared/hero_input.hpp` hands it to the hero movements (`shared/hero_pose.hpp`), and `PowersHost::motions()` gives the pose of every
such body to the pose engine in every frame ([Body poses](#body-poses)). What a player holds lies with its underside on the palms of that pose; a throw leaves the hands
0.27 seconds (a car) or 0.26 seconds (a person) after the key, when the arms have swung. The hero pose (`K`) is a move
like the others, told to everybody near; somebody who comes later does not see it.

## Who decides what

- **The server** decides who has which power, how fast and with which trail. It shows a player's power to others only while it is
  granted, the player is alive and on foot. A claim that does not hold is not shown and nothing else happens: a slow
  connection's report may simply be older than the server's word.
- **The movement check** stays. Its limit is raised only for a player who has a power, to that power's speed, and for 3
  seconds after it is taken. It is never lower than without powers.
- **The player's game** moves the player. The path goes out as ordinary position samples, the state (flying, since when, which
  trail) beside them, and each viewer changes the pose when it draws the sample the state came with.
- **The pose** is worked out from the path by the same function in every game (`shared/power_state.hpp`), so it is not sent.
- **A super jump** is the flight's stretched body, leaning forward on the way up, straight on the way down and on its feet just before
  the ground, on every screen. The game's own jump does not play on a body that is placed every frame. The jumper's camera goes up
  and down with the body.
- Someone who joins in the middle gets the state and its age with the player, and sees them flying, not taking off.
- Older clients never get the new field: they see the player move through the air, standing.

Limits: one trail per flyer, at most 12 on one screen. The effects are the game's own.

## Console lines

`{"event":"powers","enabled":true,...}` at the start; `power_state` when a shown state changes (`why`: `player` or `server`);
`power_not_shown` for a claim without a grant;
`power_strength` and `power_heat_vision` at the start (what can be hit, how many safe zones from the configuration),
`power_hex` for the six of the hexlord, `hex_use` for each one asked and `player_gate` for a step through a gate,
`power_beam_hit` for what a beam hits, and `power_safe_spawn` for each
spawn that is one too; `power_move` for each move asked, with `refused`
(`safe-zone`, `too-soon`, `too-far`, `nothing-there`, `taken`...) empty when it happened. In the player's log (game module): `SixM powers: ...`.

## Body poses

A hero's body is posed bone by bone by SixM (game module, build 1.0.2.1), on the player and on up to seven others near. A movement
comes from `shared/hero_pose.hpp`; `adapters/larp/hero_pose_host.inl` puts it on a body. Per frame, on the script fiber:

```cpp
const auto &p = animator.step(input, dt, heroPoses.body(key));       // key: HeroPoseHost::player, or the player's network entity
if (!heroPoses.show(key, ped, p, velocity)) heroPoses.stand(key, ped, move, actId);   // no bone poses: one of the game's clips
...
heroPoses.frame(capture);                                             // once, after the last body
```

- The ped stays upright at its heading: lean and dive are in the pose. No `SET_ENTITY_ROTATION` pitch and no `TASK_SKY_DIVE` with it.
- A body not shown any more eases out in 0.26 s; `cut(key)` ends it at once. It also ends at once on a death, a fall (ragdoll), in a
  vehicle, in a cutscene, behind the dark screen, when the character changes and, for the player's own body, in first person.
- **Two ways, one flight.** `HeroPoseHost::taken(key)` is the share the bones have on the screen. What they have, the ped is not turned
  by, and from half of it on there is no `TASK_SKY_DIVE`; the rest is today's way: clips, `SET_ENTITY_ROTATION` and the sky dive
  (`adapters/larp/body_lean.hpp`). When the bones are gone from one frame to the next, the ped is turned to the lean they had, in the
  same frame, and goes on to its own from there. The arms' clip of something held stays underneath; the punch arm's clip is played only
  where bones don't pose. The same code does the local player and the replicas. Players farther than 120 m keep the clips.
- Bones with weight 0 keep the game's animation. Bone lengths never change.
- `velocity` keeps hair and clothes calm: over 9 m/s they feel 9.
- When anything is not what it should be (other code at an address, a skeleton that is no person's, a pointer that can't be read, no
  pose routine for 1.5 s), nothing is written, the game's animation goes on, `show()` is false and the log has one line with the reason.
  One body is tried again after 2 s, then ever later up to a minute; a fault in a stage ends bone poses for the session.
- The first frames of a body log how its skeleton was read: `SixM hero: player: body read: ...`, then how often each stage ran.

Test builds (`SIXM_ANIM_TEST`): `Larp\mods\sixm-hero-test.txt`, read once a second, all lines at once: `hero pose <name>` (arm, fly, hover, punch,
t, crouch, carry, off), `hero play <move> [seconds]` (the names in `shared/hero_moves.hpp`, begun again every 3 seconds), `hero demo` (the real animator, 36 seconds on the spot), `hero clip <move>` (the
clip that stands in), `hero weight <0..1>`, `hero near <0..7>` (also on the nearest people), `hero body 0` (not on the player).

## Trying a pose without a new build

Test builds of the game module only (CMake option `SIXM_ANIM_TEST`): `Larp\mods\sixm-power-test.txt`, read once a second:
`pose flight`, `pose skydive`, `pose none`, `pose clip <dict> <clip>`, `arms 1`, `tilt <degrees>`; for a super jump `air <dict> <clip>` (a clip held instead of the stretched body), `land <dict> <clip>` (played on
landing), `camera game`, `camera jump`, `camera always` (when the camera is ours; without a line: always). `bones 0` leaves bones alone (the other `pose`, `arms`,
`tilt` and `air` lines show only then), `bones 1` poses them again, `bones cut` takes them away in one frame, once. These act once when the file changes, as the keys would: `do=takeoff`,
`do=land`, `do=jump`, `do=beam` (2.5 seconds), `do=pose`, `do=slam`, and `do=lift`, `do=hurl` and `do=punch` for the nearest body, wherever
the camera looks; `fx <effect> [scale] [seconds] [count] [radius]` shows an effect on the body or, with a count, in a ring round the
feet; `jolt <0-2>` shakes the view. `hex bolt` (ward, cage, gate, storm, banish) uses that power as R would, `hex show bolt` and so on only
draws it, without a server's word, `hex wheel` opens the wheel for four seconds, `hex crowd` draws sixteen busy heroes for 15 seconds. What the file says when the module first sees it is not done.
