# Send your own sounds, textures and models

A resource can send players its own sounds, textures and models: SixM's counterpart of a FiveM resource's `stream/`
folder. What travels is never a game file. Sounds are Ogg Opus and play in SixM's own audio; textures are PNG and
models are SixM meshes (`.sxm`), and each player's SixM builds the game files from them on the player's PC, from the
player's own game. The game never reads a byte your server wrote, and nothing reaches a player who did not agree to it.

Development preview for 0.2.44. The compiler and local transport can be tested independently.
In-game audio, rendering, collision and unloading still need verification. New drivable vehicles are unsupported.
Start with [the original showroom example](CUSTOM_CAR.md).

## Turn it on

In `gameplay.toml`:

```toml
[stream]
enabled = true      # default false: nothing is offered and players are not asked
max_mib = 512       # all stream files of the server together, at most 2048
rate_mib_s = 64     # stream bytes a second to all players together
replace = false     # true: resources may replace the game's own textures and models (off until tested in game)
# stock_keys = "stock-keys.bin"   # optional: sorted 64-bit keys of the game's names, so a new name cannot take one
```

Grant `sixm.sound` to a resource that plays sounds:

```toml
[grants]
"acme.shop" = ["sixm.sound"]
```

## The stream folder

```toml
# resource.toml
[resource]
id = "acme.shop"
version = "1.0.0"
scripts = ["main.lua"]
permissions = ["sixm.sound"]

[client]
stream = "stream"
```

```
acme.shop/stream/
  stream.toml
  sounds/horn.opus
  signs/open.png
  signs/closed.png
  models/stand.sxm
```

Every `.opus` (or `.ogg` holding Opus) file in the folder is a sound, named by its path without the extension
(`sounds/horn`). Textures and models are listed in `stream.toml`:

```toml
[sounds]
required = false                 # include in the launcher's required-only download

[[texture]]
dictionary = "acme_shop_signs"   # a new texture dictionary; starts with the resource's prefix (acme_shop_)
files = ["signs/open.png", "signs/closed.png"]   # textures "open" and "closed"
required = false

[[model]]
name = "acme_shop_stand"         # a new model name; starts with the resource's prefix
file = "models/stand.sxm"
donor = "prop_am_camera_action_01a"   # the game model SixM builds it on (see Donors)
required = true
```

A PNG or `.sxm` not listed is not sent (the server warns). `.txt` and `.md` notes are ignored. Anything else is
refused with the reason, and so are game files (`.ztd .zdr .zft .ytd ...`), programs and scripts: send the source.

### Names

New names (`add`, the default) are `<prefix>_<name>`: the prefix is the resource id with every character outside
`a-z 0-9` as `_` (`acme.shop` -> `acme_shop_`), 3-63 characters of `a-z 0-9 _` in all, starting with a letter. A name
another resource sends, or one the game already has (with `stock_keys`), is refused.

With `[stream] replace = true` an entry may say `mode = "replace"`: a `[[texture]]` with the stock dictionary's name,
or a `[[model]]` whose `name` and `donor` are the stock model. SixM's own interface and the player characters cannot be
replaced. A replaced texture keeps the stock one's size, format and mip count (your picture is scaled to it); the
dictionary's other textures stay the game's. Only stock dictionaries SixM knows can be replaced (none yet: GTA VI
draws world props from texture packs, not dictionaries; supported dictionaries will be listed here). A replaced
model is built from the donor the same way as a new one (the `donor` table below).

### Rules

| What | Limit |
|---|---|
| Sound | Ogg Opus, mono or stereo, at most 8 MiB and 5 minutes |
| Texture | PNG (not interlaced), at most 16 MiB and 4096 pixels a side; SixM scales it to powers of two (at most 2048) |
| Model | `.sxm`, at most 8 MiB, 8 levels of detail, 64 parts each, 65,535 vertices a part, 524,288 in all, within 1 km |
| Files | 512 per resource, 2,048 per server |
| Resource total | 128 MiB |
| Server total | `max_mib` (512 MiB default) |

`sixm-server --check-resources <folder>` runs the same checks and names the file and the rule it breaks.

## Making the files

- **Sounds:** `ffmpeg -i horn.wav -c:a libopus -b:a 96k horn.opus`.
- **Textures:** any PNG. Each texture is named after its file (`open.png` -> `open`), so file names are `a-z 0-9 _`.
- **Models:** export a Wavefront OBJ (Blender: File > Export > Wavefront; metres, +Z up, +Y the front, the origin where
  the model stands), then `sixm-server --make-sxm stand.obj stand.sxm`. Each OBJ material (`usemtl`) becomes a material
  slot; slot 0 is drawn with the donor's first shader, slot 1 with its second, and so on.

## Sounds in Lua

```lua
local id = msix.sound.play{name = "sounds/horn", to = "all"}          -- an interface sound for everyone
msix.sound.play{name = "sounds/horn", to = "near", at = {x = 10, y = 20, z = 3}, range = 40, volume = 0.8}
msix.sound.play{name = "sounds/radio", to = session, loop = true}
msix.sound.move{id = id, at = {x = 12, y = 20, z = 3}}
msix.sound.stop{id = id}
```

`to` is a session, a list of sessions, `"all"`, or `"near"` (players within `range` + 25 m of `at`). With `at` the
sound fades with distance up to `range` (1-200 m, default 30) and pans with the listener's heading; without it it plays
as is. At most 10 starts every 5 s per resource; each player hears at most 8 at once, at the volume they chose, or none
if they turned server sounds off. A resource plays only its own sounds; its sounds stop when it stops.

## Textures and models in the game

A new dictionary `acme_shop_signs` is requested and drawn by its name's 64-bit key, its textures by the 32-bit hash
of their names. A new model `acme_shop_stand` is requested, checked and created by its key like any model. The SixM
game module gives SixM's files to the game's streamer when the player joins (or when the game starts, for content the
launcher prepared before it). Both sides use `%LOCALAPPDATA%\SixM\Launcher\stream` of the launcher; the game itself runs with
another `LOCALAPPDATA`, so `Start-VisibleGame.ps1` names the folder to it in `SIXM_STREAM_DIR`. It does so only for a server
with hoverbikes or arenas (`-OwnModels`, `-ArenaModels`). In a game the launcher started for any other server the module looks in its own profile
folder and finds nothing, as in 0.2.47: textures and models a server sends do not reach that game yet. SixM's own models
([HOVERBIKE_LOOK.md](HOVERBIKE_LOOK.md)) come the same way and stay listed whatever a server offers; names that start with
`sixm_` are theirs.

### Donors

A model is built on a stock model of the player's game (its shaders, textures, skeleton and collision stay the
donor's; only the mesh, its bounds and its distances change). SixM supports these donors:

| Donor | What it is | Shaders (material slots) |
|---|---|---|
| `prop_am_camera_action_01a` | a small action camera (the donor VISE uses) | 4 |

Collision stays the donor's (a small box for the camera) until SixM writes collision of its own.

## Players' side

Before joining, review the size and file types. Choose the full download, the required subset if available,
or go back. If everything is optional you can join without downloading. A remembered choice applies only to the
same offer. Changed downloads require a new approval. A failed asset is logged and skipped. Resources should
keep a stock fallback available. The launcher currently accepts additions only.

Downloaded files are checked against their SHA-256, then again with the server's checks, and kept by hash in the
launcher's content cache (shared with server pages). Built game files are kept in `content\built` by what they were
built from. Compiled files are checked again before reuse. Clear the cache with SixM closed.
The game can keep registrations across disconnects. Restart the game before changing servers with custom models.
Keep native streaming on private test installations until in-process unloading is verified.

## How it works (protocol)

A client that may download stream content asks for `streamCapability` (and `streamSoundCapability` for sounds); the
server grants them only with `[stream] enabled`. After login it sends:

```json
{"t":"event","name":"content.stream","script":false,"data":{"digest":"<sha256>","files":5,"bytes":56436,
 "required_bytes":15872,"sounds":3,"textures":1,"models":1}}
```

The digest is the SHA-256 of the manifest, fetched like any file with the `fetch`/`blob` records:

```
sixm.stream.v1
<kind> <mode> <resource> <target> <name> <donor> <path> <sha256> <size> <required>
```

one line per file, sorted by resource then path, every field `a-z A-Z 0-9 . _ - /` (`-` for empty). Sounds play on
`stream.sound` notices (`op` play, move or stop). The status reply lists the offer as `"stream"` for launchers.
A client or server without the capabilities never sees any of it.
