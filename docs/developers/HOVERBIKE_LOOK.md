# The Skyhook's look and sounds

How the [Skyhook](HOVERBIKE.md) looks, where its own model comes from and how it reaches the game. The bike's own model has
been seen in the game. What the tests check: the pure rules (`hover-fx-tests`, `hover-rocket-tests`), the game module builds,
and the built props are read back by OpenRAGE with our triangles, our picture and our box.

## Two looks

| | Own model | Stock |
|---|---|---|
| Shown | when the player's game has the four props `sixm_skyhook_*` | otherwise, and after anything unexpected |
| Bike | our props on the Pulsebike, which is faded out (alpha 0) | the game's Pulsebike |
| Jet | one, at the big nozzle | two, at its two exhausts |
| Fins | yes, four, they rise 24 degrees in the air | none |
| Wheels | none | the game's: it has no call that hides them |
| Light, boost flame, dust, spray, muzzle flash, flares, sounds | yes | yes |

The module looks for the props every 10 s for five minutes, so files that arrive late still count. It never writes the
bike's place, turn, speed, gravity or collision. Anything that fails is switched off for the session with one line
`SixM Skyhook look: ...` in `ViceHook.log`.

## What everybody sees

Rules in `adapters/larp/hover_fx.hpp`, game calls in `adapters/larp/hover_skin_host.inl`.

| | Nearest 8 bikes within 130 m | Others to 420 m |
|---|---|---|
| Props of the own model | 4 (shell, works, the fins of each side) | 4 |
| Particle loops | jet, boost, dust or spray (one jet more on the stock bike) | none |
| Lights | 2, one more for 0.13 s when a rocket leaves | 1, to 220 m |

- The jet is orange, paler with throttle and boost, and grows with the work: throttle, speed
  and hanging in the air.
- Dust (spray over water) at the ground under the bike, up to 7 m above it.
- Six flares fan out behind the bike, burn white for about 2.6 s and fall.
- Effects are tried by name, in the order in `hover_fx.hpp`; the first that starts is kept, and the log says which. When no
  jet starts, the bike has the flame puffs that ordinary flying bikes already have.

Sounds are synthesised in the client, no game sound and no file: turbine and boost (`flight_audio.hpp`), rockets
(`rocket_audio.hpp`), blades and flares (`hover_audio.hpp`). `hover-rocket-tests --wav out.wav` writes the last two to listen to.

## The model

All ours, made from scratch by the scripts in `tools/hoverbike`; no file, picture, name or badge from any game is in it.
A wheelless jet bike: a long nose with a hexagonal lamp, a stepped seat and a pointed tail over an open jet engine, four fins
that end in small feet. It is made round the riding pose of the Pulsebike: seat, handlebars and pegs are where the rider's
hands and feet already are. One prop a side holds the front and the rear fin and turns about a hinge along the belly
(`fin_pose` in `skyhook.py`, `finPose` in `hover_fx.hpp`: change both).

| Script | |
|---|---|
| `forge.py`, `skyhook.py` | the shapes: sections joined to bodies, turned parts, pipes, plates; four levels of detail |
| `unwrap.py`, `surface.py` | texture space; colour, wear, heat stains and shade from the shape itself, no lettering |
| `build.py <folder> [2048]` | everything into a folder (about 4 minutes) |
| `showcase.py`, `gallery.py`, `rider.py`, `shots.py`, `render.cpp` | pictures and the turntable video, with our own renderer, without a window. `maps=game` is the honest one |
| `export.py <build> <out> RRGGBB atlas\|chart` | meshes (`.sxm`) and pictures (`.png`) in the paint colour given |
| `prepare.ps1` | builds the game's files on a player's PC and leaves them for the module |

Python 3 with numpy, scipy and opencv; `render.cpp` with any C++20 compiler (`SIXM_RENDER` names the program).

**Colours:** the paint is a mask, so a colour is one `export.py` call. One set of files is one colour; a server that wants
two colours sends the two painted props twice.

## How it reaches the game

GTA VI draws only its own file formats, and nobody writes them from nothing yet. So `sixm-compile prop` puts our mesh and
picture into a copy of a small stock prop (`prop_am_camera_action_01a`), which it reads from the player's own installed
game. The result holds parts of the game: it is made on the player's PC, stays there, and is never in the repository, a
package or a download. What travels is our mesh and picture. The files are loaded by SixM's own streaming
([STREAM_CONTENT.md](STREAM_CONTENT.md)); VISE is not needed and must not run beside it.

New options of `sixm-compile prop`:

| | |
|---|---|
| `--colour WxH:<rgba>` | our picture, inside the prop, as its colour texture |
| `--plain 3` | the donor's evenly dull surface and flat normals instead of the camera's own |
| `--surface F6468C467A836102` | another one-value surface texture of the game: half gloss (roughness 108/255) |
| `--chart 3` | no picture: the donor's own colour chart and surface, one flat colour a material. What the game shows: a picture inside the model is not drawn (12-27) |
| `--fit 300` | the prop's own box in its archetype, drawn to 300 m (else the small camera's) |

What the game cannot show this way: metal and gloss by place, and parts that glow by themselves. Bare metal is therefore
painted, and light comes from the module's lights.

### On a player's PC

Nobody has to do anything. The package has our meshes and pictures in `own-models\`, with `models.txt` naming each prop and
how it is built. They are used only when the server being joined has hoverbikes on:

- A server with `[hoverbike] enabled = true` has `"hoverbike": true` in its status reply. The launcher asks for that reply
  before every join and then starts the game with `Start-VisibleGame.ps1 -OwnModels`.
- Any other start is the start of 0.2.47: a server without hoverbikes, a server before 0.2.48 (no such field), playing
  offline. Nothing is built, no list waits for the game, `SIXM_STREAM_DIR` is not set and the module's file hook does not start.
- A game that is already open is not started again. Someone who goes from another server, or from playing offline, to a server
  with hoverbikes without closing the game sees the stock look until the next start. The other way round the hook stays until the game closes.

SixM Arcade's pieces are a second list, `arena.txt`, with a switch of its own: `"arena": true` in the status reply, `-ArenaModels`
in the start. Each list is built the first time a server needs it, and each is counted for itself: one that cannot be built, or
that a game ended over, does not cost the other.

With either switch, on LarpCity, larp-amd and VODKA alike, `Start-VisibleGame.ps1` runs `sixm-client --own-models`
(`client/own_models.hpp`):

1. It builds the props from the player's own game: about 2 seconds the first time, 45 at most.
2. It keeps them in `%LOCALAPPDATA%\SixM\Launcher\stream\own\<key>`. The key covers our files, `sixm-compile`, the way they
   are built and the game's program, so a change of any of them builds anew and removes the old ones.
3. It leaves them in `stream\prelaunch`; the game module takes that folder when the game loads it.

If anything fails, the game starts as always, `sixm-start.err` has one line `SixM's own models are not in this game: <why>`, and
the bike has the stock look. If the game ends within its first minute, or while the model is first loaded or put on a bike,
three times in a row, the files of that list are left out for a day. An empty file `stream\own-models.off` leaves them out always.

A new model: put `skyhook_shell`, `skyhook_works`, `skyhook_blade_l` and `skyhook_blade_r` (`.sxm` and `.png`, from
`export.py`) into `content/own-models` and commit; the arena's come from `tools/arena/build.py`. The package script stops when one is missing, and refuses any built game file.

It works where SixM's streaming works: the game version it was measured on (1.0.2.1). On another version the module
finds no props and the stock look stays.

### Cost

| | |
|---|---|
| Sent once (own look) | 5.3 MB of meshes and 7.8 MB of pictures |
| Built on the PC | 14 MB, in memory once for all bikes (pictures 7 MB) |
| Triangles a bike | about 94,000 to 14 m, 34,000 to 34 m, 7,200 to 80 m, 3,700 beyond |

### Places on the bike

Metres from the bike's own point: right, ahead, up. Nozzle (0, -1.47, -0.267), rocket muzzles (+-0.128, 1.13, 0.238), feet
0.76 below. A rider's bike hovers with that point 0.90 above the ground. Without a rider it stands on its feet: the props are
lifted 0.29, because the hidden Pulsebike rests on its wheels lower than that.

### Not from a server

`stream.toml` cannot name the picture, surface and distance of a model, so a server cannot send a model like this one.
`tools/hoverbike/prepare.ps1` builds the files by hand for a look test; put `own-models.off` there first, or the next start
replaces them.
