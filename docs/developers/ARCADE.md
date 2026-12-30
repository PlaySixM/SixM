# Arcade: matches and minigames

All thirty games have been played in the game against AI players. **[untested]** Matches with several real players.

`arcade.core` is a minigame server in one resource: quick play with a vote, picked games, private matches with a code, parties that
stay together, the Tour (five games in a row), places, points and numbers for each player. It has thirty games. It runs on
[arenas](ARENA.md), so the server needs `[arena] enabled = true` (`mode = "arcade"` sets everything). No money and no rank anywhere.

A minigame is **one Lua file** in `games/`. The core does the rest: loading, 3-2-1, who is in and who is out, watching, points,
places, the HUD, people who leave, crash, come back or come late, and a game with a mistake in it.

## Your own minigame in five steps

1. Copy `server/examples/arcade.core` into your `resources` folder.
2. Write `games/king.lua` (below) and its words in `texts.lua` under `games`: `king = {name = "King of the Tile", rule = "Stand on the plate in the middle. Most seconds win.", yours = "Seconds"}`.
3. Put `"king"` into `games` in `config.toml`.
4. `sixm-server --test-resource resources/arcade.core` checks it; a match needs two players.
5. In the game: `/arcade king`, and a second player does the same.

```lua
local K, C = require("kit"), require("common")
local G = {id = "king", category = "chase", min = 2, max = 16, minutes = 1, limit_s = 60, every = 200,
           rank = "score", clock = true, rules = {shove = true}, unit = "points"}
function G.rounds(n) return 2 end                 -- n players

function G.make(n, rng, r)                        -- the stage of a round; the same for the same rng
  local s = K.stage()
  local cells = s:grid("tile", 7, K.TILE, 0, K.SHAPES.disc)
  s.throne = s:add("tile", 0, 0, .6, {colour = "amber"})
  C.spawns_on(s, cells, n, 10)                    -- n places, evenly round the middle
  return s
end
function G.tick(r)                                -- every `every` ms
  r:poses()
  for _, p in ipairs(r:where()) do
    if p.piece == r.stage.throne then r:score(p, 1) end
  end
end
function G.fell(r, p) r:back(p, r.rng:pick(r.stage.spawns), 1500) end
function G.top(r, p) return {{label = r:say("yours"), value = p.score // 5}} end
return G
```

## The fields of a game

| Field | Means |
|---|---|
| `id`, `category`, `min`, `max`, `minutes` | For the menu. `category`: `falling brains race chase cars weapons`; the vote offers different ones |
| `fill` | How many a match has with AI players in the empty places (people and AI players together); `[limits]` in config.toml can change it |
| `even` | AI players keep the number of players even: for two teams |
| `limit_s` | A round never lasts longer. Required |
| `every` | Milliseconds between two `tick`s, at least 100; default 250 |
| `rank` | Who wins a round. `"up"` (default): the last one up; the round ends when one is left. `"score"`: most points. `"finish"`: whoever set `p.home` first, then by score |
| `rules` | For `msix.arena.rules`, during this game only: `{damage = "all", shove = true}` |
| `clock` | Show the time that is left |
| `colour_each` | Everybody gets a colour of their own (`p.colour`) |
| `colours` | Which colours, for `colour_each` and for teams |
| `car`, `strong` | Everybody sits in a car from this list of `[cars]` in config.toml |
| `armed` | `true`: call `G.armed(r, p)` before the start to hand out weapons |
| `count_plates` | With `rank = "up"`: out at the same moment, whoever stood on more plates is better |
| `own_end` | With `rank = "up"`: the game ends the round itself |
| `sum` | The match adds up `p.score` instead of points for places: for games where everybody plays every part once. |
| `fine(r, p)` | A number for each round; with equal points after the last one, whose sum is higher is better (Pickup Race: the shorter time) |
| `best_low`, `unit` | The best result is the lowest one; what it is counted in |

## The functions of a game

Only `make` is needed. `r` is the round, `p` a player in it.

| Function | When |
|---|---|
| `rounds(n)` | How many rounds with n players |
| `sides(n)` | How many teams (0: none); `p.team` is 1, 2, ... Parties stay in one team while the teams stay even |
| `make(n, rng, r)` | Returns the stage. Use only `rng` for chance |
| `start(r)`, `tick(r, t)` | At GO; then every `every` ms, `t` ms after GO |
| `step(r, p, e)` | Somebody stands on another piece: `e.piece`, `e.was` |
| `key(r, p, e)`, `shoved(r, p, e, by)`, `hit(r, p, e, by)`, `car_hit(r, p, e, by)`, `car_lost(r, p)`, `cut(r, p, e, by)` | The arena's events, only while the round runs and only for players who are in it |
| `fell(r, p)`, `died(r, p, killer, e)` | Without them the player is out. With `fell` alone a death counts as a fall, except where `rank` is `"up"` |
| `again(r, p)` | Somebody is back after a lost connection and may go on in this round. Without it `fell` is used where a round is not `"up"`; else they wait for the next round |
| `out(r, p, why)`, `left(r, p)` | Somebody is out; somebody has gone (hand on what they carried) |
| `ai(b)` | How an AI player plays this game ("AI players", below). Without it a plain one plays |
| `done(r)` | `true` ends the round. `timeout(r)`: the time is up, last chance to give points |
| `order(r, a, b)` | An order of your own: `true` when a is better, `nil` when they are equal |
| `top(r, p)`, `note(r, p, me)`, `board(r, me)`, `title(r, me)` | The HUD: up to three `{label, value}`, a word behind a name, a list of your own |
| `best(r, p)` | The number kept as this player's best |

**Equal results.** Who was out later or there first, by the server's clock; then what the game counts (points, walls, plates, hits);
then they share the place and both get its points: 1, 1, 3. Nothing is drawn by lot. Points: 10, 7, 5, 3, 2, 1. Equal points after the
last round: `fine` where the game has one, else the better last round, then a shared place.

## What a round can do

| Call | Does |
|---|---|
| `r:t()`, `r:now()` | Milliseconds since GO; the clock |
| `r:after(ms, fn)`, `r:every(ms, fn)` | Do something later. Gone with the round: never use `msix.timer` in a game |
| `r:alive()`, `r:count()`, `r:where(not_p)`, `r:poses()` | Who is in; how many; those with a known position; read the positions (`p.x p.y p.z p.speed p.heading p.piece`, at most every 150 ms) |
| `r:set(ids, state, in_ms)`, `r:paint(ids, colour, in_ms)`, `r:drop(ids, warn_ms, how)` | Pieces: a state, a colour, blink (or `"crack"`) and fall |
| `r:move(ids, motion, in_ms)`, `r:marks(list, p)`, `r:unmark(ids, p)`, `r:rules(t)` | As in ARENA.md. A mark with `session` follows that player |
| `r:score(p, n)`, `r:out(p, why)`, `r:finish()` | Points; out of the round; end it now |
| `r:put(p, at, frozen_ms)`, `r:back(p, at, ms, died, fn)` | Somewhere at once; back into the game after a fall or a death |
| `r:give(p, names, {ammo, health})` | Exactly these weapons of `[weapons]` in config.toml |
| `r:watch(p, on)` | Somebody who is out watches the others, or stops watching. The core does it for everybody who is out; a game only where it brings people back itself |
| `r:hold(p, on)`, `r:push(p, x, y, z)`, `r:pace(p, .9)`, `r:side(p)` | Hold; throw; run slower or faster; `p.team` or `p.colour` has changed |
| `r:trail(p, on, {length_m, height_m})`, `r:seat(p, at)` | A wall of light behind the car (`cut(r, p, e, by)` when somebody drives into one); a new car of the round's own model |
| `r:banner(p, title, text, {tone, colour, ms})`, `r:toast(p, text, tone)`, `r:goal(p, title, text)`, `r:clock(ms)`, `r:redraw()` | Words, `p = nil` for everybody |
| `r:say(key, {name = ...})` | The text `key` of this game, or of `core`, from `texts.lua` |

`top`, `title` and `note` are only asked for players of the round; `board(r, me)` also for who watches, so it must not count on `me`. Texts
have to fit the screen: `test/width.lua` knows how wide they are, and the tests refuse what the HUD would cut.

`r.data` is a table of your own for the round, `p.d` one for each player. `r.stage` is what `make` returned.

## Stages

`kit.lua` has the measures every stage keeps to: `K.RUN` 5 m/s, `K.JUMP` 4 m running, `K.HOP` 1.5 m standing, `K.STEP_UP` 1 m,
`K.REACT` 0.7 s. They are for somebody slower than a good player with 200 ms ping, so what a stage asks for is always possible.

- `K.stage()`: `:add(kind, x, y, z, {yaw, pitch, roll, colour, motion, gone = true})` returns the id; `:spawn(x, y, z, heading)`,
  `:ring(n, radius, z)`, `:grid(kind, side, pitch, z, shape, options)`, `:mark(kind, x, y, z, options)`. At most 600 pieces, 96 marks.
- `stage.spawns` needs one place for each player. `stage.spread = true`: more places than players, everybody far from the others.
  `stage.grid = true`: the first places are the better ones; who had one in the first round starts at the back in the second.
- `K.yard(rng, size, n)`: a yard with a wall and cover that is the same from all four sides, for shooting and chasing.
- `common.lua`: `C.cracks` (floors that break under people), `C.falls` (parts that fall by a plan), `C.one_by_one` and `C.shoving`
  (an end that is always decided), `C.touching`, `C.respawn`.

## AI players

The empty places of a match are taken by AI players: `match.lua` gives them the same round, points and places as people, `ai.lua` is their
head, the engine moves their bodies (ARENA.md, "AI players"). A game does not have to know about them: in `step`, `fell`, `shoved` and
everywhere else they are players like the others. A match goes on with one person and one AI player, and ends when the last person has gone.

| Players at most / filled up to | Games |
|---|---|
| 12 / 8 | `trapdoor callout paint quiz glass ringout beam skyline tide clash freeze minefield shuffle flagrun` |
| 10 / 6 | `hotcase crown ladder laststand outbreak` |
| 8 / 6 | `gaps tilt lastspace derby carfloor traps trails sixty swap pickup pindown` |

**A game of your own needs nothing for them.** A plain head plays it: it leaves pieces that are about to go, walks to the nearest mark that is
for it, fights when it is armed, pushes now and then, and else goes where the ground stays. When that is not enough, write `G.ai(b)`. It is
called a few times a second for each AI player that is in:

```lua
function G.ai(b)                                  -- King of the Tile: to the middle, and push who stands there
  local A = require("ai")
  if A.save(b) then return end                    -- first off what is about to fall
  if not b:every("plan", 500) then return end
  b:go(b:rand(-1, 1), b:rand(-1, 1))
  A.scuffle(b)
end
```

| Of `b` | Is |
|---|---|
| `b.p`, `b.skill`, `b.t` | Its player (`b.p.x`, `b.p.team` ...); 0 to 1; the time |
| `b.v` | What it sees: `v.list` and `v.moving` (pieces with `state`, `colour`), `v.marks`, `v.banner`, `v.shown`; `v:under(x, y, z)`, `v:around(x, y, z, reach)`, `v:way(x0, y0, x1, y1, z)`, `v:pose(piece)` |
| `b:seen(name, value)` | The value as this player knows it: a change comes after its reaction time, 0.35 to 0.9 s |
| `b:every(name, ms)`, `b:chance(p)`, `b:rand(a, b)`, `b:pick(list)` | At most once in about `ms`; its own chance |
| `b:others()`, `b:foes()`, `b:nearest(list)`, `b:hunt(list)` | The others; `hunt` chooses whom to go for, so that not everybody is after the same one |
| `b:go(x, y, {mps, bold})`, `b:stand(piece)`, `b:stop()`, `b:hop()`, `b:face(at)`, `b:shove(o)`, `b:shoot(o)`, `b:ram(o)`, `b:key()` | Orders. `go`, `shoot` and `ram` last until the next one |

Rules for a head: it uses only what a person could know, so never `r.data`, `r.stage` or what is due later. What everybody can see but no piece
or mark says goes into `stage.shown` (Pickup Race puts its road there). It makes mistakes, more of them with less skill. An order is forgotten
when somebody is put somewhere else; `ai.lua` gives it again. A mistake in a head is logged once, and the plain head goes on.

**Cars and shooting.** `wheel.lua` has the heads of the games with cars (all but Pin Down): they try out in their head where the car will be if they steer
one way now and another a moment later, with the engine's own rules for speed and bends, and take the best way. `A.fight` in `heads.lua`
weighs places a second away: whom one could hit from there against who could hit back, more carefully when hurt. It knows only whom it has
seen, and where that was. The weights are in one table for each game, `A.tune`; some were found by matches of the AI players against
each other and stayed because they also won on new seeds, the others are set by hand. To change them: `test/search.lua` looks for better ones, `test/levels.lua` measures the levels against an
expert and a naive player (`test/refs.lua`), both only written for the tests, in a world where cars drive, crash and slide as in the engine
(`test/closer.lua`).

## Rules worth keeping

- Never let a colour say something alone: use `r:colour(name)`, the word of its sign.
- Nobody should watch for more than about a minute. Bring people back, or make rounds short.
- Never punish what a slow connection does. Compare moments of the server, not of the players, and be generous.
- A mistake in a game is written into the log; after three the match ends, nobody's numbers change and the room goes on.

## Tests

```text
sixm-server --test-resource server/examples/arcade.core                          # rooms, parties, one match of every game
sixm-server --test-resource server/examples/arcade.core --test test/stages.lua   # every stage, many seeds
sixm-server --test-resource server/examples/arcade.core --test test/chaos.lua    # matches with 2 to 16 and trouble in them
lua5.4 sdk/lua/sixm_test.lua server/examples/arcade.core test/balance.lua        # the balance table, some minutes
lua5.4 sdk/lua/sixm_test.lua server/examples/arcade.core test/skill.lua          # does the better one win: Trap Master, Minefield
lua5.4 sdk/lua/sixm_test.lua server/examples/arcade.core test/cost.lua           # the dearest call of every game
sixm-server --test-resource server/examples/arcade.core --test test/ai.lua       # matches of people and AI players
sixm-server --test-resource server/examples/arcade.core --test test/comings.lua  # people come, go and crash at every moment beside them
sixm-server --test-resource server/examples/arcade.core --test test/people.lua   # several people: carriers leave, two at once, 400 ms
sixm-server --test-resource server/examples/arcade.core --test test/heads.lua    # what heads may know, whom they hunt, the plain head
sixm-server --test-resource server/examples/arcade.core --test test/smart.lua    # ten games: nothing stupid; with lua5.4 also good before bad before naive
lua5.4 sdk/lua/sixm_test.lua server/examples/arcade.core test/fair.lua           # does a good AI player beat a bad one, and a person's chances
lua5.4 sdk/lua/sixm_test.lua server/examples/arcade.core test/good_b.lua         # ten games: far ahead of a fool, nobody stands about or gives up
lua5.4 sdk/lua/sixm_test.lua server/examples/arcade.core test/levels.lua         # ten games: the levels against an expert, a naive one, each other
lua5.4 sdk/lua/sixm_test.lua server/examples/arcade.core test/spots.lua          # does a starting place win more than its share
lua5.4 sdk/lua/sixm_test.lua server/examples/arcade.core test/goodplay.lua       # AI players against experts, the levels, foolish habits
GAME=ringout SEED=1 lua5.4 sdk/lua/sixm_test.lua server/examples/arcade.core test/tune.lua   # a minute of search for a head's numbers
python tests/arcade-ai.py <sixm-server> 2                                        # AI players alone on a real server, in real time
```

`test/world.lua` stands in for `msix.arena.*` and refuses what is not in ARENA.md; `test/bots.lua` has one way of playing for each game.
Add your game to `P.GAMES` in `test/play.lua` and a function with its name to `test/bots.lua`.

## Settings

`config.toml` of the resource. The clock of a room that fills up runs from the first person on: `solo_s` (12) for one alone, `lobby_s` (20) for
more, `ready_s` (3) when everybody is ready or every place is taken by a person. `[ai]` says whether AI players take the empty places, how
many in a match and on the whole server, and how good they are; `[queue] max_matches` how many matches there are at one time, after
which people wait in a line; `[limits]` other numbers than a game's own `max` and `fill`. Then the games and their order, the seconds the
places are shown, games in a Tour, where the stages
hang in the world, weapons, cars, and `[texts]` for other words. `/arcade` opens the menu; `/arcade quick`, `/arcade tour`,
`/arcade <game>`, `/arcade join <code>` and `/arcade leave` work without it.
