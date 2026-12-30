# Server modes

A **mode** says what kind of server this is: freeroam, SixM Online, roleplay, or one of your own.
It decides which resources run, which commands players have, the interface and HUD, spawn and
respawn, the world, and options every player's game receives (name tags, keybinds, F8 menu, world
features). Everything a mode decides can be changed in `gameplay.toml`, and a mode is plain TOML,
so you can write your own. SixM 0.2.38.

## Pick a mode: one line

At the top of `gameplay.toml`, before any `[section]`:

```toml
mode = "roleplay"
```

Or, without editing files:

| Where | How |
|---|---|
| Pterodactyl, Docker, systemd | The environment variable `SIXM_MODE=roleplay` |
| Command line | `sixm-server --server-mode roleplay` |

The command line wins over `SIXM_MODE`, which wins over `gameplay.toml`. At start the server prints
what it used:

```text
{"event":"mode","name":"roleplay","from":"gameplay.toml","chain":["roleplay"],"source":"built-in","description":"...","replaced_by_gameplay_toml":[]}
```

`server/presets/modes/gameplay.toml` is a complete `gameplay.toml` for a server set up by mode:
the mode line, the server's identity and examples of changes.

## Built-in modes

| Mode | Resources it starts | For |
|---|---|---|
| `freeroam` | `gameplay.characters`, `gameplay.lifecycle`, `vehicles.freeroam`, `online.freeroam`, `online.chat` | Drive and explore: one character, your own car from F8, lobby chat, the player list |
| `online` | freeroam's, plus `online.progression`, `online.activities`, `online.races`, `online.missions`, `online.sessions`, `online.homes`, `online.garage`, `online.creator`, `online.social`, `online.minigolf`, `online.pool`, `online.property`, `online.furniture`, `online.bank`, `online.street`, `online.jobs.taxi`, `online.robberies` and `online.dealer` (both off in their config), and from 0.2.46 `online.jobs.courier`, `online.business`, `online.city`, `online.underworld`, `online.messages`, `online.texts`, and from 0.2.47 `online.builder` (off in its config), and `online.perks` (off in its config) | SixM Online: activities, races, co-op missions, minigolf, pool, sessions, homes for sale, furniture, a garage of cars, taxi and courier jobs, businesses, the city page with the bank, street dealing, texts with replies, the character creator, emotes and name tags (rank and RP on an official realm only) |
| `heroes` (after 0.2.46) | freeroam's, plus `powers.freeroam` | SixM Heroes: everyone is a hero who flies, super-jumps or throws cars (F2 picks one), on a shared street (`[population]`). See [Powers](POWERS.md) |
| `arcade` | freeroam's without `vehicles.freeroam`, plus `arcade.core` | SixM Arcade: a lobby and short minigames for up to 12 players each, with AI players in the free places, on stages of their own (`[arena]`, see [Arenas](ARENA.md)). Players have no mod menu, no stars, no cars of their own, and nobody hurts anybody in the lobby. One time of day, clear weather, empty streets |
| `roleplay` | `gameplay.characters`, `gameplay.lifecycle`, `gameplay.shops`, `gameplay.apartments`, `online.chat` (player list only), `roleplay.core`, `roleplay.chat`, `roleplay.jobs` | Roleplay: characters chosen at join, jobs and duty, money and `/pay`, shops, apartments, `/me` `/do` `/ooc`. The line `mode = "roleplay"` is enough from 0.2.46. See [Roleplay](ROLEPLAY.md) |

Resources that are installed but not in the mode stay **stopped**: a server can ship every resource
and run only its mode's. `resource ensure <id>` starts one by hand. Without a mode, every installed
resource starts, as before modes existed.

## How a mode is applied

The server reads, in order, and each one wins over the one before:

1. the modes this one `extends` (the base first);
2. the mode;
3. `gameplay.toml`.

Tables merge key by key; any other value replaces the earlier one. To edit a list instead of
replacing it, add `+` or `-` to its name:

```toml
[resources]
"start+" = ["acme.taxi"]                  # run my resource too

[player_commands]
"allowed+" = ["taxi"]
"allowed-" = ["ooc"]                      # no OOC chat on my server

[grants]
"acme.taxi" = ["commands.register", "store"]
```

`heroes` (after 0.2.47): does your file still have the `allowed` list that setup wrote, or one with all of freeroam's commands? Then
the server adds `hero` and `heroes` to it and says so in the log. `"allowed-" = ["hero"]` leaves one out.

`arcade`: the line `mode = "arcade"` on top of a `gameplay.toml` SixM gave you is enough. Values in it that nobody changed do not
count against the mode; the log names them (`mode_defaults`). What you changed counts, and in a file you wrote yourself every line
does. `arcade` is added to any `allowed` list; `"allowed-" = ["arcade"]` leaves it out.

The `online` mode brings `[[population.sites]]`: the people at its shops and street places. Add yours with the same `+`;
`[[population.sites]]` without it replaces them all, and then nobody stands at those places. `freeroam` and `roleplay` have
no sites of their own; there `sites+` and `sites` mean the same (0.2.46), and people must be switched on there (`enabled = true` and a `models` list under `[population]`):

```toml
[[population."sites+"]]
name = "my_bank"
x = 100.0
y = 200.0
z = 3.0
radius_m = 80
```

A `gameplay.toml` written before modes sets almost every section, so it hides most of a mode. The
`mode` event lists every setting `gameplay.toml` replaced (`replaced_by_gameplay_toml`). Remove
those sections, or start from `server/presets/modes/gameplay.toml`. Settings the file does not have come
from the mode, also in a file like that.

Two mistakes the server points out with a `mode_warning` line at start:

- The `mode` line stands below a `[section]`: it then belongs to that section and no mode is on.
  `[listing] mode` is only the word the server list shows.
- `allowed` in `[player_commands]` replaces the mode's list and leaves its commands out. Add them, or
  write `"allowed+"` with only your own.

`[vehicles] catalogue_file`, `[character_appearance]`, the server's identity (`[gameplay] server_id`,
`database`, `authentication`), `[auth]`, `[operators]` and `[online] realm` stay in `gameplay.toml`:
they belong to the installation, not to the kind of server.

## Write your own mode

Put `modes/<name>.toml` in the data folder (next to `gameplay.toml`). It has a `[mode]` table and
any `gameplay.toml` section:

```toml
# modes/townlife.toml
[mode]
name = "townlife"                  # the file name
description = "Roleplay without jobs, with a radio channel"
extends = "roleplay"               # optional: another mode applied first

[resources]
"start-" = ["roleplay.jobs"]
"start+" = ["acme.radio"]

[player_commands]
"allowed-" = ["job", "jobs", "duty", "hire", "fire", "promote"]
"allowed+" = ["radio"]

[grants]
"acme.radio" = ["sessions.read", "sixm.ui.send", "commands.register"]

[client.nametags]
show = "none"
```

Then `mode = "townlife"`. A file named after a built-in mode replaces it. Share a mode by sharing the
file with the resources it starts.

`sixm-server --check-resources resources --mode townlife` checks that every resource the mode
starts is installed and that its grants cover what each one requests.

## What a mode controls

| What | Where | Applied by |
|---|---|---|
| Which resources run | `[resources] start` | The server |
| Permissions of each resource | `[grants]` | The server |
| Commands players may type (`/name`) | `[player_commands] allowed`, `no_session` | The server |
| Resource settings | `[resource_config."<id>"]` | The resource |
| Characters per account, duplicate logins, moving before choosing a character | `[gameplay] max_characters`, `duplicate_login`, `require_character_to_move` | The server |
| Where players respawn and join | `[[vitals.spawn_points]]` (name, x, y, z, heading); with `join = true` players without a home also join there, otherwise at the marina | The server |
| Death and respawn | `[vitals]` (`runtime_respawn`, `respawn_health`, `respawn_clears_armor`) and `[resource_config."gameplay.lifecycle"]` (`respawn_delay_ms`, `spawn_point`) | The server and `gameplay.lifecycle` |
| Starting money (roleplay) | `[resource_config."roleplay.core"] starting_cash`, `starting_bank`, `currency` | `roleplay.core` |
| Chat channels (roleplay) | `[resource_config."roleplay.chat"] channels` / `extra_channels` | `roleplay.chat` |
| Jobs and grades (roleplay) | `[resource_config."roleplay.jobs"] jobs` | `roleplay.jobs` |
| Interface pages and HUD blocks | `[ui] profile`, `resources`, `hud_modules` | The game |
| Time, traffic and pedestrian density | `[world]`, `[world.density]` (`traffic`, `pedestrians`, 0-1) | The server, then every game |
| Server listing | `[listing] mode`, `tags` | The directory |
| Name tags, keybinds, F8 menu, native HUD, world features | `[client]` (below) | Every player's game |

## Client options (`[client]`)

The server checks them at start (an unknown key or a bad value stops it with the reason) and sends
them to every player in the `ui.profile` event, with the mode's name.

```toml
[client.nametags]
show = "staff"          # "all", "none", or "staff": only operators see name tags
distance_m = 15         # 1-500
roles = true            # operators' role tag next to their name

[client.keybinds]       # key names: F1-F12, A-Z, 0-9, TAB, CAPSLOCK ...
menu = "F8"
player_list = "Z"
chat = "T"
push_to_talk = "N"

[client.menu]           # the F8 menu's sections, in this order
sections = ["players", "chat", "voice", "controls", "server_info"]   # also "vehicles"

[client.hud]            # native HUD parts to hide
hide = ["wanted", "money"]   # minimap, health, armour, wanted, weapon, money, status, online_map, area_name, vehicle_name

[client.world]          # game features to turn off (false) or keep (true)
wanted_level = false
police_dispatch = false
ambient_vehicles = true
ambient_peds = true
lock_on = true          # aim lock-on
idle_camera = true      # the camera that starts after a while without input
vehicle_keys = true     # "Clone Key" on modern cars

[client.command_keys]   # a key runs one of your player commands (without the slash), at most 16
X = "handsup"
NUM1 = "me waves"
```

`[client.command_keys]` needs a 0.2.49 client [not seen in the game]. A press counts only while the player is in the game: not in
the F8 menu, a page or the chat box. It is the same as typing the command, so `[player_commands]` and the command's own checks
decide, and the answer appears in the chat feed. Usable are A-Z without W, A, S, D, E and F, 0-9 and NUM0-NUM9. The game itself
uses many of these letters too (Q takes cover, R reloads) and still does so: choose keys it leaves alone, such as X, and tell your
players. A script gives keys to one player with `msix.players.set_client_options(session, {command_keys = {K = "cuff"}})`.

What the server enforces does not depend on these: a command not in `[player_commands]` is refused,
and the F8 menu's vehicle actions answer "unsupported" when the mode runs no vehicle resource,
whatever the menu shows.

`[client.world]` and `[client.hud]` need a 0.2.46 client or newer. Older clients ignore them. In the game:

| Option | What it does |
| --- | --- |
| `wanted_level = false` | No stars, as F8 > Never Wanted. The player cannot switch it back. |
| `police_dispatch = false` | Stars stay, but the game sends no police and makes no random cops. The server's own police still come. |
| `ambient_peds = false` | None of the game's own pedestrians. Shop staff stay, and so do the server's own people. |
| `ambient_vehicles = false` | None of the game's own traffic, parked cars and trains. The server's own cars stay. |
| `lock_on = false` | Aim does not lock on to people. [untested] |
| `idle_camera = false` | Ends the idle camera when it starts (always while a page is open). [untested] If the game keeps starting it, it is left alone. |
| `vehicle_keys = false` | No "Clone Key": street cars open without breaking a window, and every vehicle a player gets into starts without the story's Key Cloner. Cars locked by the server or by a player stay locked. Needs a 0.2.49 client. [not seen in the game] |
| `hide = ["money"]` | No cash on SixM's panel. |
| `hide = ["status"]` | None of SixM's panel at the bottom left: time, date, ping, microphone, cash and the bar with the server's name. Joining and connection problems are still said. For a server with a HUD page of its own; show the microphone there. Needs a 0.2.49 client. [not seen in the game] |
| `hide = ["online_map"]` | No Online tab in the list of the game's own map. Needs a 0.2.47 client. [not seen in the game] |
| `hide = ["minimap"]` | SixM no longer keeps the minimap up on foot. The game still shows it in a vehicle. |

The game has no known switch for `health`, `armour`, `wanted`, `weapon`, `area_name` and `vehicle_name`. The
server accepts them, the game keeps drawing them. `[client.nametags]`, `[client.keybinds]` and `[client.menu]`
are validated and sent, and have no visible effect yet.

## In tests

`[resources] start` works without a mode: a `gameplay.toml` with a start list runs only those
resources. The `server-modes` test starts a server in each built-in mode, a custom one, and with
the errors above.
