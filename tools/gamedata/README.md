# The game lists

SixM needs some lists of what the game contains: its people, outfits, clothes, vehicles, props and places. They belong to the
game, so this source tree has them **empty**. Everything builds and starts without them; the parts that need a list show nothing
or stay off. You fill most of them from your own copy of the game with one command.

**Never publish filled lists.** `python tools/gamedata/fill.py --check` fails while any list is filled: run it before you commit.
`python tools/gamedata/fill.py --empty` makes them empty again.

## Fill them

You need:

- your own installed GTA VI (tested with game build 1.0.2.1). The folder is only read.
- `openrage-cli` from [OpenRAGE](https://github.com/ragetools/openrage) (MIT), built with `cargo build --release -p openrage-cli`.
  It opens the game's archives with what it finds in your own game program, and keeps a file of names in your user profile.
- a checkout of [Kerosene](https://github.com/ACDevkit/Kerosene) (MIT; tested with commit `fa6cc9a`) for the readable names.
- optional: `data/props.txt` of IMZ Map Editor (MIT) for the cash machines.
- Python 3.10 or newer.

```
python tools/gamedata/fill.py --game "C:/Games/GTA VI" --openrage path/to/openrage-cli --kerosene path/to/Kerosene
```

It takes about a minute. Build SixM again afterwards: the client, the game module and the menu carry the lists. The launcher has
its own three lists: add `--launcher <launcher tree>/examples/ui/launcher/launcher_ui/creator`.

The own checks (`sixm-server --test-resource`) of `online.city`, `online.creator`, `online.furniture` and `online.robberies` were
written for our lists: with empty or other lists some of them fail, and that is expected.

`--save <folder>` keeps the lists outside the source tree, `--from <folder>` puts them back.

**Players need the same lists as the server.** A game client takes only the appearance catalogue it was built with (its
number is `SIXM_CREATOR_APPEARANCE_ETAG`). Client and server built from the same filled tree fit; a client with other lists
joins, but players see the standard person instead of the chosen one.

## What each list is for

| List | Filled by the command | Empty means |
|---|---|---|
| `tools/creator/people.txt`, `outfits.txt` | yes, from the game | the character creator offers nobody |
| `tools/creator/pieces.txt` | yes, from Kerosene | no single clothes or tattoos |
| `tools/creator/picked.txt` | no: write the people you want offered first | the creator starts with the list as it comes |
| `tools/creator/winter.txt`, `winter_people.txt` | no | people keep summer clothes in snow |
| `server/presets/online/vehicle-catalogue.json` | yes, from Kerosene; check seats and speeds | the server spawns no vehicles |
| `server/examples/online.city/config.toml` `[atm]` | with `--props` | cash machines do not open the bank |
| `server/examples/online.furniture/config.toml` `[[pieces]]` | no: write your own entries, the file says how | the furniture shelf is empty |
| `server/examples/online.robberies/places_table.lua` | no | a place's kind comes from the game's report and your config |
| `adapters/larp/open_places_table.hpp` | no | inside places open as the game itself decides |
| `adapters/larp/incomplete_presets.hpp` | no | a street car may rarely miss parts |
| `adapters/larp/model_presets.hpp` | no | a look can only name a factory preset of the kit the car already has |
| `shared/house_kit_models.inc` | no: 55 rows, one for each name in `house_kit.hpp` `enum Row` | the house builder shows no house |
| `shared/robbery_models.inc` | no; the server's `[[robbery_world.fixtures]]` does the same | robbery props are not shared between players |

The files next to these (`adapters/larp/creator_*.inc`, `adapters/menu/vehicle_catalogue.inc`, `server/winter_*.inc`,
`server/data/appearance-catalogue.larp.json`, `server/examples/online.creator/config.toml`) are written from them. Do not edit those.
