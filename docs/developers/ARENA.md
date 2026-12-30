# Arenas

Seen in the game with one player and AI players (SixM Arcade, since 0.2.48). **[untested]** Arenas with several real players.

An arena is a private world with a stage of solid pieces, players in teams, weapons, cars, marks and a match HUD, all owned by the
server. A resource runs a minigame on it with `msix.arena.*`. Shared rules: `shared/arena.hpp`. The match system on top of it is
`arcade.core`; a minigame is one file for it.

Off unless `gameplay.toml` has `[arena] enabled = true` (`mode = "arcade"` sets it). Permission `sixm.arena`. A game that is too old
for arenas is never sent into one: `msix.arena.supported{session}`. `msix.arena.here{session}` is true once they stand
in the world: the game loads for a minute or more after the sign-in, and no page gets an answer before.

Stage frame: x right, y forward, z up, metres from `origin`; a piece's `at` is the middle of its TOP face. Headings (`origin`, `at`, marks) are
clockwise degrees as everywhere in the API, 0 along the stage's y; a piece's `yaw` and a spin's `rate` turn the other way. Times are
`msix.time.now_ms()`; give a future time so every game does it at the same moment (`in_ms` counts from now).
Changes announced together each happen at their own time (warn now, fall in 900 ms); a new one calls off waiting ones of its own sort for the
same time or later, and a motion starts from where the piece is at that moment.

## Functions

| Function | Does |
|---|---|
| `msix.arena.open{id, origin = {x,y,z,heading}, kill_z?, time?, weather?, rules?}` | Makes a stage in its own private instance; returns `{arena}`. `kill_z` (stage frame): feet below it are `arena.fell`. `rules = {damage = "none"\|"all"\|"teams"\|"npcs", fall_damage = false, shove = false, cars_burn = false}` |
| `msix.arena.close{arena}` | Everyone back where they were, everything gone |
| `msix.arena.rules{arena, ...}` | Changes rules |
| `msix.arena.build{arena, pieces = {...}, replace?}` | With `replace`, players inside are held and `arena.ready` comes again for each. Adds pieces: `{id, kind, x, y, z, yaw?, pitch?, roll?, colour?, symbol?, motion?}`. At most 600 |
| `msix.arena.set{arena, ids \| all, state?, colour?, in_ms?}` | `normal warn crack fall gone`, for many pieces at one time |
| `msix.arena.move{arena, ids, motion, in_ms?}` | `{type = "spin", rate, pivot?}`, `{type = "slide", by, period_ms}`, `{type = "move", by, period_ms}`, `{type = "tilt", by, period_ms}`, `{type = "none"}`. `tilt`'s `by` is the whole lean; no `pivot`: round its own middle |
| `msix.arena.marks{arena, marks = {...}, to?}` / `.unmark{arena, ids \| all, to?}` | `gate ring beacon arrow wall`, drawn only; `to` one session. A mark with `session` goes with that player: x, y, z count from their feet; it goes when they leave |
| `msix.arena.enter{arena, session, at, team?, colour?, frozen?}` | A player in; health full, own weapons put away. Already inside: changes team, colour and place; from another arena: moves over. `false` or an error that begins with `unsupported:`, `away:`, `busy:` or `full:` |
| `msix.arena.place{arena, session, at, frozen_ms?}` | Puts a player (with the car they drive) somewhere on the stage. A dead or spectating player is back in the game |
| `msix.arena.freeze{arena, session?, on}` | Holds players still, with the car they drive; looking around stays possible |
| `msix.arena.leave{session}` | A player out: back where they were, own weapons back |
| `msix.arena.loadout{arena, session?, weapons = {{name, ammo}}, armour?, health?}` | Exactly these weapons; `{}` none. Health counts 0 to 100; armour does nothing in this build of the game. Whose body has no room for a weapon plays with their own of that class |
| `msix.arena.car{arena, session, model, at, colour?, locked = true, strong?}` / `.uncar{arena, session?}` | A car with the player in it |
| `msix.arena.push{arena, session, by = {x,y,z}, ragdoll_ms?}` | Throws a player or their car |
| `msix.arena.pace{arena, session, factor}` | How fast a player walks and runs, 0.8 to 1.2; 1 takes it away, and so does leaving |
| `msix.arena.spectate{arena, session, on}` | Out of the game but watching: a camera on the others |
| `msix.arena.trail{arena, session, on, colour?, length_m?, height_m?}` | A wall of light behind the player's car; touching one is `arena.cut` |
| `msix.arena.hud{arena, session?, ...}` | The match HUD, below |
| `msix.arena.state{arena}` | `{players = {{session, x, y, z, speed, heading, alive, in_car, piece?}}, clock}` in the stage's frame |

## AI players

Players that live in the server and take part as a person does: they stand on the stage, walk, jump, fall, are thrown and swept away, shove,
shoot, drive, die and are placed again. People see them as they see each other, with `(AI)` behind the name; their games need nothing new.
`[arena] max_ai` says how many there may be in all arenas together (0 to 128, 48 without it).

| Function | Does |
|---|---|
| `msix.arena.ai_add{arena, name, look?}` | A new one; returns `{session = "ai:17"}`. `name`: 1 to 24 plain letters, ` (AI)` is put behind it. `look` 1 to 16 picks one of the ordinary people, else the name does. Not inside yet: `enter` brings it in. An error that begins with `limit:` when `max_ai` are there |
| `msix.arena.ai_remove{session}` | Takes it away; closing the arena or stopping the resource takes all of them |
| `msix.arena.ai_do{arena, orders = {...}}` | What they are to do until told otherwise. An order replaces the last one of that player; one for somebody who is gone is left out |

Every other function takes such a session (what is sent to a screen does nothing), every `arena.*` event comes for it, and `state` lists it with
`ai = true`.

```lua
msix.arena.ai_do{arena = a, orders = {{
  session = s,
  go = {x = 4, y = 12}, mps = 5.5,   -- walks there: round walls, over steps, across gaps of up to 3.6 m; in a car it drives there
  bold = false,                      -- true: over the edge if the way leads there; else it stops at one
  face = other,                      -- a session, or {x, y}
  hop = true, key = "action",        -- once, now
  shove = other,                     -- once, as soon as they are in reach (dropped after 1.5 s)
  shoot = other, aim = 0.5,          -- goes on; needs a weapon and a free line. aim 1 hits about 6 of 10 at 20 m, 0 about 1
  ram = other, boost = 0.5,          -- in a car
}}}
```

- Placing or entering drops the order: it was for the old spot.
- The body does the rest: people's speeds, no walking through walls or each other, carried along by moving pieces, held while frozen.
- Health and armour are its own, as large as everybody's; damage follows the arena's rules both ways, and what people may do in a second bounds it.
- It is no player of the server: not in the player count, the server list, player lists, voice or anything stored.
- Powers, hoverbike rockets and other things outside the arena's own do not touch it.

## Events (from the server, `info.source == "host"`)

`arena.ready {arena, session}` the player's game has built the stage and stands on it (or 15 s passed, `slow = true`) ·
`arena.step {arena, session, piece, was}` · `arena.fell {arena, session}` (below `kill_z`; with a `kill_z` also after about 5 s hanging still with nothing solid below, so leave it out on real ground) · `arena.died {arena, session, killer?, weapon?, cause}` ·
`arena.hit {arena, session, by, damage}` · `arena.shoved {arena, session, by}` · `arena.cut {arena, session, by}` ·
`arena.car_hit {arena, session, by, speed}` · `arena.car_lost {arena, session}` · `arena.key {arena, session, key}` (`action`, `alt`) ·
`arena.left {arena, session, reason}` (`quit`, `left`, `closed`,
`cannot`: their game could not build the stage; they are told). `arena.died.weapon` may name the player's own gun: do not count on it.

## The match HUD

One table; what is not named stays as it is, `false` takes it away:

```lua
msix.arena.hud{arena = a, session = s,
  top    = {{label = "Round", value = "2 / 3"}, {label = "Still up", value = "5 / 8"}},  -- up to 4, two each side of the clock
  clock  = {ends_ms = t, urgent_s = 10} ,       -- counts down by itself
  board  = {title = "Your colour: cyan wave", rows = {{place = 1, name = "Ana", note = "12 plates", colour = "cyan", me = true, out = false}}},
  goal   = {title = "Get away", text = "Drive to the harbour", progress = 0.4},
  banner = {title = "Cyan!", text = "Stand on the wave", colour = "cyan", ms = 2500, tone = "good"},   -- good bad info
  toast  = {text = "Ana fell", tone = "info"},
  count  = {from_ms = t, n = 3},                -- 3, 2, 1, GO at t
  keys   = {{key = "action", label = "Shove"}},
}
```

## What the engine keeps for you

- Damage needs `[combat] enabled = true`; the server's own PvP settings do not matter inside.
- Who leaves stands where they stood when they entered.
- A player falls, dies, quits, lags or crashes: the arena goes on, and they get one clear event for it. A lagging player is never punished by a
  check: a fall counts when the server has seen the feet below `kill_z` in two samples; a plate counts as stood on with `rim` to spare.
- Nobody is stranded: a closed arena, a stopped resource or a server restart puts everyone back in the world, unfrozen, with their own weapons.
- Pieces are built before anyone stands on them, and the player is held until their game has them.
