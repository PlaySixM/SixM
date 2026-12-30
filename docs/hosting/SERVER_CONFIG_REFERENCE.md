# SixM server configuration reference

A SixM server's world lives in one **data directory** (`sixm-data` from setup). This page
describes what is in it and every setting the freeroam preset uses. Settings that are not
listed keep their defaults. The MSix server manual (`share/msix/doc/SERVER_CONFIGURATION.md`
in the MSix SDK) holds the full `server.toml` reference. The values below were checked against
SixM 0.2.31 (`server/gameplay.cpp`, `server/capabilities.cpp`) and MSix 0.5.0.

## The data directory

| Path | Contents | Edit? |
|---|---|---|
| `server.toml` | Identity, name, player limit, network, access, logging, management API | Yes. `start` rewrites name, description, `max_players`, port and address when given |
| `gameplay.toml` | Accounts, the realm, resources and grants, player commands, UI, world, vehicles | Yes, then restart |
| `operators.toml` | [Operators](OPERATORS.md): SixM accounts with a role, set in the console or by the website team | Usually through `operator set`. By hand only while stopped |
| `resources/<id>/` | Lua resources, one folder each with `resource.toml` | Yes. `resource refresh` / `resource ensure <id>` load changes without a restart |
| `vehicle-catalogue.json`, `runtime-capabilities.json`, `appearance-catalogue.larp.json` | Catalogues of real game models and capabilities the SixM client supports | No: only list real game assets the client reports |
| `PRESET`, `tls-pin.txt` | The preset name and the current TLS pin (written by setup) | No |
| `JOIN.txt` | What players enter in the launcher: address, port, TLS key (written when the server is up) | No |
| `backups/` | `state/` as it was before each automatic update, the newest three | Restore by hand while stopped |
| `state/` | `gameplay.db` (the world), `tls/` (the TLS identity), backups, run state | Never by hand. Back it up while the server is stopped |
| `logs/`, `crashes/` | Logs and crash reports | Read only |

## Command line

`start.sh` and `start.ps1` run `sixm-server` with `--data <dir> --bind <address> --port <port>`
from `server.toml`, the flags in `presets/freeroam/launch.args`, `--diagnostics-ms 60000`, and
`--console 1` unless you pass `--no-console` / `-NoConsole`. The launch flags are the official
server's:

| Flag | Meaning |
|---|---|
| `--transport tcp` | TCP transport (TLS 1.3 on top) |
| `--tls required` | Every connection uses TLS. SixM accounts need it: join tokens are bound to the server's key |
| `--require-account-status 1` | A banned or locked SixM account cannot join. The server checks each login with the account service; if it cannot reach it, `[auth] online_status_unavailable` decides (community default: admit on the verified sign-in). A token that was already used is refused without asking. One account may try 6 logins at once and one more every 10 s, one public address 64 and one more every second; past that the player is told how many seconds to wait. Logins beyond 8 checks at a time wait in line |
| `--account-recheck-s 300` | With `--require-account-status 1`: how often the server asks whether the accounts of players in the game are still in good standing. Only a suspended or deleted account ends the session (`account_ended` in the log); no answer changes nothing. 0: never |
| `--require-runtime-ready 1`, `--require-spawn-target 1` | A player joins once their game reports a ready runtime at the spawn |
| `--marina-spawns 1`, `--world-id 7001`, `--spawn-x/-y/-z/-heading` | The shared marina spawn and its world frame. These values are fixed: the server refuses other ones with marina spawns |
| `--allow-hosts larp,vodka` | The game host families the SixM launcher prepares (LarpCity 1.3.0/1.3.1, VODKA 0.7.x); each client names its exact build, e.g. `larp/1.3.1-amd` |

Other useful flags (pass them after `--` to `start.sh`, or with `-ExtraArgs` on Windows):

| Flag | Meaning |
|---|---|
| `--hz <10-120>` | Simulation rate, default 20 |
| `--snapshot-hz <10-120>` | How often nearby players (the 16 nearest) and vehicles within 150 m are sent, default the simulation rate. Everything else in view is sent at 10 Hz. `10` sends everything at 10 Hz, as before 0.2.41.1 |
| `--fast-motion-mps <10-60>` | 0.2.42: how fast a player's own movement may move them on the server, default 60. A player the game moves faster than 10 m/s (a car, bike or boat the server did not spawn, a long fall) is followed smoothly instead of crawling at 10 m/s and jumping 30-85 m every 3 s. `10` keeps the 10 m/s bound of earlier releases. A relocation (a teleport) already takes a player anywhere, so no position becomes reachable that was not before |
| `--diagnostics-ms <ms>` | Interval of `server_stats` lines, 0 to turn them off. Each is followed by a `net_stats` line: snapshot rate, messages, bytes and socket writes per second, status queries per second, the latest tick start (`tick_late_max_ms`) and the longest loop pass (`loop_max_ms`) in the interval |
| `--stop-file .sixm-stop-<32 hex>` | Stop gracefully when this file appears in the data directory (Windows `-StopFile`) |
| `--min-client-version <release>` | Refuse clients older than this SixM release with "Update required" (wins over `min_client_version` in gameplay.toml) |

## Start settings and environment variables

`start.sh` / `start.ps1` take these as options or from the environment (options win). Name,
description, player limit, port and address are saved to `server.toml` before the start;
`--configure` / `-Configure` saves them without starting.

| Option | Variable | Meaning |
|---|---|---|
| `--data` / `-Data` | `SIXM_DATA` | The data directory. Default: `sixm-data` next to the server folder |
| `--name`, `--description` | `SIXM_NAME`, `SIXM_DESCRIPTION` | `[server] name`, `description` |
| `--max-players` / `-MaxPlayers` | `SIXM_MAX_PLAYERS` | `[server] max_players` |
| `--port`, `--address` | `SIXM_PORT`, `SIXM_ADDRESS` | `[network] port`, `address` |
| `--public-address` / `-PublicAddress` | `SIXM_PUBLIC_ADDRESS` | The address the join block shows. Default: from the panel, the bind address or the route table; nothing is sent anywhere to find it |
| | `SIXM_PUBLIC_PORT` | The port the join block shows (Docker, when the published port differs) |
| `--no-update` / `-NoUpdate` | `SIXM_AUTO_UPDATE=0` | No update check before the start |
| | `SIXM_VERSION` | `latest` (default) or an exact version: the start moves to it |
| | `SIXM_DOWNLOADS` | Where updates come from. Default `none in this tree`; a mirror with the same layout works |

### Auto-update

Before each start the script reads `latest.txt` from the downloads (10 s limit). When a newer
version is there, or `SIXM_VERSION` names another one, it downloads the archive and its
`.sha256`, checks both and every file in `SHA256SUMS`, archives `state/` to `backups/`, moves the
server folder's contents to `<folder>.previous` and puts the new version in the same folder, then
runs the new start script with the same options. Any failure (no network, a checksum, a locked
file) keeps the current version and starts it, with one line saying why. A server installed from
a custom Pterodactyl `DOWNLOAD_URL` never updates itself. The Linux service updates from its
hourly timer instead (as root, only while nobody is playing), and the Docker image by its tag.

### Status

`status.sh` / `status.ps1` send the server a pinned status query and print one line
(`up: <name>, 3/16 players, version 0.2.38, TCP port 30122`, exit code 0) or `down: ...` (exit
code 1). `--port-only` / `-PortOnly` only checks that the port is open: no connection, so no line
in the server log. A status query from outside works too: `bin/sixm-client --host <address>
--port <port> --query 1 --tls-pin <pin>`.

## server.toml

### `[server]`

| Key | Freeroam preset | Meaning |
|---|---|---|
| `id` | random, 32 hex digits | Stable identity in logs and the management API. Do not change it |
| `name` | from setup | 1 to 64 characters, shown in the launcher and status queries |
| `description` | from setup | At most 240 characters in the setup scripts (the server allows 512) |
| `max_players` | 16 | 1 to 64 in the scripts. The idle server uses little CPU; test before raising it |
| `state_directory` | `state` | Do not change |
| `autostart_resources` | true | Start every resource at start |

### `[network]`

| Key | Freeroam preset | Meaning |
|---|---|---|
| `address` | `0.0.0.0` | Listen address: `0.0.0.0` for every IPv4 interface, `127.0.0.1` for this computer only |
| `port` | 30122 | TCP port players connect to |

### `[access]`

| Key | Default | Meaning |
|---|---|---|
| `allowlist` | false | Only allowlisted accounts may join (`allowlist add sixm:<id>` in the console) |
| `maintenance` | false | Only staff may join |
| `assignments` | none | `"sixm:<id>" = ["admin"]` gives an account a role |

Players are identified as `sixm:<account id>`. Bans and the allowlist are managed in the
console (`ban add`, `allowlist add`). They are kept in `state/`.

### `[logging]`, `[shutdown]`, `[monitoring]`

`level` (`info`), `directory` (`logs`), file rotation, `grace_seconds` for a stop, warnings
before a scheduled restart (`restart schedule 10m`). See the MSix manual.

### `[management_api]`

Off by default. It is an HTTP API for panels and tools: players, bans, resources, and every
console command through `POST /api/v1/commands`. It has no TLS of its own. Keep it on
`127.0.0.1`, or put it behind a TLS reverse proxy with `allow_remote = true`. Keys are stored
as SHA-256 hashes: `keys = [{ name = "panel", sha256 = "<64 hex>" }]`, and the identity
`api:panel` needs a role in `[access.assignments]`.

## gameplay.toml

### `[gameplay]`

| Key | Freeroam preset | Meaning |
|---|---|---|
| `server_id` | the `[server] id` | Identity of this world's database. Characters and money belong to it |
| `database` | `state/gameplay.db` | SQLite database |
| `resources` | `resources` | Resource folder |
| `authentication` | `sixm` | SixM accounts. `synthetic` is for development only and cannot be bound to a public address without `--allow-remote-synthetic 1` |
| `require_character_to_move` | true | Players choose or create a character before they move |
| `max_characters` | 1 | One persistent character per account |
| `duplicate_login` | `reject` | A second login of the same account is refused |
| `min_client_version` | none | The oldest SixM release that may join, e.g. `"0.2.41.1"`. Older clients, and 0.2.41 and earlier (they name no release), are refused with "Update required: ... Restart SixM to update."; the launcher shows it before starting the game. Set it only once that release is out |
| `script_time_per_call_ms` | `250` | The processor time one script call may use, in ms (50 to 1000). Waiting for the disk hardly counts (up to 1 ms per database or file call), nor does time in which other programs have the processor. A call that keeps waiting ends after 20 times this in real time (2 to 10 s; 5 s with 250): the log then says `time limit exceeded (real time: ...)`, and the disk or the machine is too slow. A plain `time limit exceeded` is a script that works too long: fix it, or raise this. Up to 0.2.46 this was real time, database writes included |
| `appearance_file` | `runtime-capabilities.json` | What the client runtime supports |

### `[auth]`

| Key | Freeroam preset | Meaning |
|---|---|---|
| `issuer` | `https://auth.example.org` | The SixM account service that signs join tokens |
| `require_online_status` | true | Check that the account is not banned or locked |
| `online_status_unavailable` | `admit` | When this machine cannot reach the account service: `admit` a login on its verified join token (signature, this server's key, expiry, one use), or `refuse` it. Absent: `admit` on community servers (0.2.43; 0.2.42 refused), `refuse` on an official realm, which cannot use `admit`. Each such login is logged as `login_unchecked`, and `sixm doctor` reports the failing check |

### `[online]`

| Key | Freeroam preset | Meaning |
|---|---|---|
| `realm` | `community` | **Community servers must use `community`.** `official` is reserved for SixM's own servers: it turns on official RP and rank, and refuses sandbox resources and any resource that could mint money |
| `ambient_enabled` | false | Experimental shared ambient traffic. Keep it off |

### `[network]` (after 0.2.48)

`upnp` (false): `true` asks the home router to open the server's port (UPNP.md). `upnp_router`: the
router's description, only when the search does not find it. The port and the address are in `server.toml`.

### `[listing]`

`region`, `mode` (`freeroam`), `tags` (`["community", "freeroam"]`), `visibility` (`private`).
These are shown in status queries. Public directory listing needs a registration, which
community servers don't have yet.

### `[limits]`

`commands_per_second` (5), `command_burst` (10) and `login_attempts` (3) per player.

### `[player_commands]`

`allowed`: the commands players may type (`/spawncar`, `/dv`, `/heal-self`, `/chat`, ...). A
command a resource registers stays unavailable to players until it is listed here. Admin
commands are never player commands. From SixM 0.2.38 players type them in the chat with a slash
(`/job-start`); a name that is also an operator command stays the operator command.

### `[grants]`

The permissions each resource gets: `"<resource id>" = ["permission", ...]`. A resource
requests permissions in its `resource.toml`. It gets only the ones requested **and** granted
here. Grants are read at start. The freeroam preset grants:

| Resource | Purpose |
|---|---|
| `gameplay.characters` | Login and the one-character flow |
| `online.freeroam` | Personal actions: heal, repair, lock |
| `vehicles.freeroam` | One personal vehicle each, from the full catalogue (F8 or `/spawncar`) |
| `online.sessions` | Public, solo and invite-only sessions |
| `online.homes` | Homes (choose an apartment) and the home spawn |
| `online.garage` | The personal vehicle: register, delivery on join and on request, blip, free replacement |
| `online.creator` | The character creator: the look (one of the game's own people) kept with each character |
| `online.social` | Name tags above other players (on or off, reach) and emotes everyone nearby sees: dance, smoke, drink |
| `online.activities`, `online.races` | On-foot activities and trials |
| `online.missions` | Co-op missions: lobby with a ready step, per-mission player caps, rewards with per-account cooldowns and daily caps (`store`) |
| `online.progression` | Inactive on a community realm (no RP or rank) |

Grant a new resource only the permissions it needs. Permissions that move money
(`economy.admin`, `economy.transfer`) let a resource create or move cash on your server.

### `[resource_config."<id>"]`

Overrides keys of a resource's own `config.toml`. Example from the preset:
`[resource_config."online.races"] vehicles_enabled = false`.

### `mode`, `[resources]`, `[client]` (SixM 0.2.38)

`mode = "<name>"` at the top of the file (or `SIXM_MODE`, or `--server-mode`) layers a server mode
under this file: `freeroam`, `online`, `roleplay` or `modes/<name>.toml`. `[resources] start` lists
the resources to start (the others stay stopped). `[resources] update_unedited = false` keeps the
resources in `sixm-data/resources` as they are when the server is updated (see
[After an update](#after-an-update)). `[client]` holds the options sent to every
player's game: name tags, keybinds, F8 menu sections, native HUD parts, world features. All three
are described in [Server modes](../developers/SERVER_MODES.md).

### `[development]`

`watch_resources = true` turns on hot reload at start (`resource watch on`): a running resource
whose files change is restarted. For development servers; an official realm refuses it.

### `[ui]`

`profile` (`online`), `resources` (the in-game interface parts: `hud`, `notifications`,
`freeroam`, `chat`) and `hud_modules`.

### `[presence]`

Whether players' Discord shows your server while they play (Discord Rich Presence). Without this
section it is on: "Playing on <server name>" and "7 of 32 players" (or "Joining"), the time since
they joined, the SixM logo and a Get SixM button. The wording is SixM's; a server can turn it off
but not write its own text on players' profiles.

```toml
[presence]
enabled = false    # players' Discord shows nothing for your server
```

Any other key, or a value that is not true or false, stops the server with the key's name. The
server name is cut at 128 bytes. Players can turn it off for themselves in the launcher (Settings >
Privacy and diagnostics > Discord status, from their next Play). It only works while Discord runs on
the player's PC.

### `[vitals]`

`runtime_respawn` (true: the game respawns the player), `respawn_health`,
`respawn_clears_armor`, and `[[vitals.spawn_points]]` (`name`, `x`, `y`, `z`, `heading`).

**Where players join.** These points are for respawns. Players join at the marina, unless a point has
`join = true` (from 0.2.46):

```toml
[[vitals.spawn_points]]
name = "spawn.city"
x = 120.0
y = -340.0
z = 12.0
heading = 90.0
join = true
```

Then they join at the first point with `join = true` that has room, or a spot up to 5 m beside it, so
put it where there is free, flat ground on both sides. A character's home still comes first. The log
says `"event":"join_spawn"` at the start.
Do not change the `--spawn-*` and `--marina-spawns` lines in `launch.args`.

### `[world]`

`start_hour`, `start_minute`, `time_scale`, `time_frozen`, `weather`, `weather_cycle`, and
`[world.density]` `traffic` / `pedestrians`.

`time_scale` is game seconds per real second (0 to 120). GTA VI's own clock runs at 12 (5000 ms per
game minute: a game day in 2 real hours); the SixM Online preset and the `online` mode use 12. 1.0 is
real time (a game day in 24 hours). The server's clock is the only clock: each game is set to it
when it is more than half a real second off.

`[world.density]` multiplies the game's own cars and pedestrians (1 = single player; the SixM Online
preset uses 1.0). Where the server runs the street (`[population]`), each game's own cars and
pedestrians are off whatever these say and `peds_per_area` / `cars_per_area` decide how full the
street is; these apply where the server shows nobody.

`[population] viewer_peds` and `viewer_cars` (0 to 32) are the most people and cars of the server's street
one player's game shows at a time, its own first. Every game draws all of them, so these two decide how
heavy the street is on a player's PC; `peds_per_area` and `cars_per_area` only decide how full the world is
kept. One owner measured 13 to 21 frames a second with 32 and 32 and 30 to 40 with 12 and 12 in the same
place. 16 and 16 is a good start for a server of your own (the `heroes` mode has it after 0.2.48); without
the lines it is 32 and 32.

`[population] keep_out = ["x y z radius", ...]` (after 0.2.48, at most 32, radius 5 to 1000 m) names places
where the server puts nobody and no car: a base, an arena, a set for a story. People and cars from outside
may still walk or drive through. It works for the server's street (`[population] enabled = true`). The places
also go to every game as the page event `world.keep_out` `{places = [{x, y, z, radius}]}`, for the vehicles
the game itself parks there (the helicopter on a hospital's roof); a game module that does not know the event
leaves them.

`[world.dynamic_weather]` (0.2.43) is the server's weather cycle, like GTA Online's: `enabled`,
`min_minutes` / `max_minutes` (real minutes one weather lasts, picked at random in between),
`transition_s` (how long every game blends to the next weather), `step` and
`types = [{name, weight, level}]`. The next weather is a weighted pick among the types whose `level`
is within `step` of the current one (0 clear, 1 some cloud, 2 grey, 3 rain, 4 storm), so the sky
clouds over before it rains. Every name must be in `[world.capabilities] weathers`; it cannot be on
together with `weather_cycle`. A player who joins gets the current weather at once. `/weather <name>`
holds a weather until `/weather auto`; a weather a resource sets is kept for one interval. The server
logs each change as `{"event":"weather_changed",...}`.

The weathers the SixM game module can show (the game's own `AM_` weather types): `highpressure`,
`highpressure_cool`, `clear`, `clear_cool`, `sunny`, `scattered_clouds`, `clouds`, `mixed`,
`mixed_heavy`, `overcast_light`, `overcast_bright`, `overcast`, `haze`, `haze_cool`, `veryhaze`,
`misty`, `patchymist`, `fog`, `veryfoggy`, `seafog`, `drizzle`, `shower`, `heavyshowera`,
`heavyshowerb`, `rain`, `heavyrain`, `convection`, `thunder`, `thunder_lightning`, `thunder_storm`,
`tropical_storm` and `hurricane`. A game drops a name outside this list and keeps its own weather.

#### Winter (0.2.46)

Six weathers bring snow: `snow_clear` (clear sky), `snow_cloudy` (grey sky), `snow_light`, `snow` and
`snow_heavy` (snow falls), and `blizzard` (snow falls, strong wind). While one of them is on, snow lies on
the ground, roofs, trees and hedges for every player. It goes away when the weather changes to another
one, and when a player leaves the server. Players need no extra files.

The names must be in `[world.capabilities] weathers`. The Online preset and mode of 0.2.46 have them; an older
`gameplay.toml` needs them added. Then `/weather snow` works. For a server where it is always winter:

```toml
[world.dynamic_weather]
enabled = true
min_minutes = 10
max_minutes = 20
transition_s = 90
step = 1
types = [{name = "snow_clear", weight = 25, level = 0}, {name = "snow_cloudy", weight = 20, level = 1},
         {name = "snow_light", weight = 20, level = 1}, {name = "snow", weight = 20, level = 2},
         {name = "snow_heavy", weight = 10, level = 3}, {name = "blizzard", weight = 5, level = 3}]
```

While it snows, the server's people wear warm clothes: pedestrians, drivers, and police and shop staff whose model has
a warm look. On the street and in the cars are SixM's winter people instead of `[population] models`. When the weather
turns, people change only 80 m or more from every player. Players keep their own clothes. It is on by itself; `[population.winter]` changes it:

```toml
[population.winter]
enabled = true
looks = ["a_m_y_aa_streetwear_casual_mixed_mid_00: 3, 7, 12"]  # your own warm looks (numbers from 0) in place of SixM's
people = ["a_m_y_aa_streetwear_casual_mixed_mid_00"]           # who is on the street; [] for your own `models`
```

Restart the server after the change. Players need SixM 0.2.46; an older version keeps its game's own weather meanwhile.

`open_places` (true in the SixM Online preset, false by default): the story decides which places of
the map are open (shops, apartments, offices with interiors), so players at different points of the
story would see a different world. With `open_places = true` every player's game opens the same 733
places while they are on your server, and closes again on leaving the ones it opened, so their
story is as it was. Four story places stay as the story has them: Leonida State Prison, Dept. Of
Corrections, Jason's House and Watson Bay Safehouse. A value other than true or false stops the
server.
`[world.capabilities]` lists what the client runtime can apply.

### `[vehicles]`

`catalogue_file` (`vehicle-catalogue.json`, real game models only), `max_per_owner`,
`max_spawned` (256), `stream_radius_m` (400), `air_stream_radius_m` (3000), `stream_hz` (4),
`track_driver_pose` and `driver_wrecks`.

### `[menu]` (SixM 0.2.43, new default in 0.2.48)

Who has the mod menu (F8) and which of its features work here ([Menu policy](../developers/MENU_POLICY.md)). Absent:
staff only; players keep F8's Online page.

| Key | Default | Meaning |
|---|---|---|
| `mode` | none: the mod menu is for `admin` and `moderator` | `"everyone"`, `"roles"` (players holding one of `roles`) or `"off"` |
| `roles` | none | Role names for `mode = "roles"`: operator roles (`owner`, `admin`, `developer`, `moderator`, `viewer`, with their inheritance) and `server.toml [[roles]]` |
| `[menu.features]` `<feature>` | with a `mode`: `true`; without: staff | `true` / `"allow"`, `false` / `"deny"`, or a list of roles. Features: `teleport`, `vehicle_spawn`, `vehicle_tools`, `god_mode`, `never_wanted`, `weapons`, `noclip`, `freecam`, `sandbox`, `visuals`, `player_list`, `spectate`, `appearance`, `pvp_protection` |

The server refuses the actions it serves for a blocked feature (vehicle spawns, repair, heal, teleport to a player,
spectate, the player list, look saves) and the typed commands behind them. A bad value stops the server with the key.

### `[economy]` (SixM 0.2.43)

| Key | Default | Meaning |
|---|---|---|
| `game_wallet` | `"off"` | `"read"`: games report their own wallet and BuckMe (`msix.players.game_wallet`); `"mirror"`: also the game's pocket cash shows the character's server cash ([Game wallet](../developers/GAME_WALLET.md)) |
| `game_wallet_cap` | `20000` | The most the mirrored pocket shows (1-1000000000 dollars; above 20000 the game module raises GTA VI's own $20,000 pocket limit, [Game wallet](../developers/GAME_WALLET.md#the-pocket-limit-0243); the Online mode sets 1000000000) |
| `game_bank` | `"off"` | `"read"` reports BuckMe without `game_wallet`. `"mirror"` is refused: BuckMe cannot be written safely |

### `[operators]`

| Key | Default | Meaning |
|---|---|---|
| `owners` | none | SixM account ids (`sxm_...`) that are always owners, whatever `operators.toml` and the website say ([Operators](OPERATORS.md)) |
| `file` | `operators.toml` | Where the operators are stored, relative to the data directory |

### `[instances]`, `[character_appearance]`

`default_instance` (`world`). `catalogue_file` and `reportable_base_models` for character
looks: the catalogue lists only appearance fields the client supports, and the server refuses
unknown ones. `client_catalogue_etag` (0.2.42.1, default: the catalogue's own) is the etag game
clients are told: they take their own and other players' looks only with an etag they were built for, so a
catalogue that only adds people keeps `"8a5a65a38008785d"`, which every client since 0.2.38 accepts. Without it
older clients log in and never spawn.

## Console commands

Type these into the server window or the panel console (`help` lists them all):

| Command | Does |
|---|---|
| `status`, `players` | Server state, connected players |
| `kick <session> [reason]`, `ban add <identity> [duration] [reason]`, `ban remove <identity>` | Moderation (`players` lists session ids) |
| `announce <text>` | Message to every player |
| `allowlist add/remove/list`, `maintenance on/off` | Access |
| `resource list` | Resources and their state |
| `resource start/stop/restart <id>` | Lifecycle. `restart` reloads the files and manifest |
| `resource refresh` | Rescan `resources/` and add new folders (stopped) |
| `resource ensure <id>` | Start, or restart when running. A new folder is found by a rescan |
| `resource info <id>` | State, version, dependencies, permissions requested, granted and missing, last error |
| `resource watch on/off/status` | Hot reload: a saved file restarts its resource ([developers](../developers/HOST_YOUR_SERVER.md)) |
| `restart schedule <delay> [reason]` | Restart with warnings to players. The whole server starts again, as if you stopped and started it, and reads `gameplay.toml` again (from 0.2.46; before, it started every installed resource, whatever the mode). A mistake in `gameplay.toml` stops it: check the file first. On Windows start the server with `start.ps1` or `start.cmd`; started directly, or with `--stop-file`, only the resources restart |
| `resource update <id>` | The server package's version of a stock resource's files, except the ones you edited |
| `restart notice <minutes, or 90s> [reason]` | Tells every player the server restarts: now, 1 minute and 10 seconds before, and at zero. It restarts nothing: you restart the server when it reaches zero (`sudo sixm restart --in 5` does both). `restart notice cancel`, `restart notice status` |
| `restart reason [text]` | What players are told when the server closes. Without it they read "The server is restarting. Reconnect in a minute." |
| `gameplay backup` | Back up the gameplay database into `state/backups` |
| `operator set <sxm_id or name> <role>` | Gives an account a role: owner, admin, developer, moderator or viewer ([Operators](OPERATORS.md)) |
| `operator remove <sxm_id or name>`, `operator list` | Takes a role away, or lists the operators with their roles and sources |
| `voice status`, `voice mute/unmute <session or name>`, `voice range <session or name> <m>` | Proximity voice (with `--voice 1`) |
| `audit [count]` | Recent administrative actions, including operators' in-game commands |

When the server stops (a restart, an update, `systemctl stop`, Ctrl+C), every connected player is told why before
the connection closes: the `restart notice` or `restart reason` text, or the default sentence. SixM 0.2.41.1 shows it
in the game and in the launcher; older clients show the same sentence on their session card.

Without a console (a service started without `--console 1`), write commands into `operator-commands.txt` in the data
directory, one per line. The server runs them within a second and deletes the file; its replies are `console` lines
in the log. Write the file elsewhere and move it in, so the server never reads half a line:

```sh
echo 'restart notice 5 update to 0.2.41.1' > /tmp/cmd && sudo install -o <server user> -m 600 /tmp/cmd <data>/operator-commands.txt
```

Operators also have [in-game commands](INGAME_COMMANDS.md) such as `/kick`, `/ban` and `/time`,
which they type in the lobby chat.

`resource refresh` and `resource ensure` are new in the 0.2.31-hosting.1 artifacts;
`resource info` and `resource watch` in SixM 0.2.38. On an official realm they refuse to add or
reload resources while the server runs, because the realm's isolation check runs at start.

The server program also has developer tools that run instead of the server:
`--new-resource`, `--test-resource` and `--check-resources` ([Create your first resource](../developers/FIRST_RESOURCE.md)).

## After an update

`sixm-data/resources` holds your own copy of the stock resources. When a new server version starts:

- a stock resource you never edited is replaced by the new version
  (`"event":"resource_updated"`). The old folders of one update go to one folder of
  `sixm-data/backups/resources`, named by the time; the newest five are kept. A stock file you
  deleted comes back;
- a stock resource with a file you edited stays as it is, and the log names the files
  (`"event":"resource_outdated"`). `resource update <id>` takes the new version of the other files
  and keeps yours; then `resource ensure <id>`. Settings are better kept in `[resource_config."<id>"]`
  in `gameplay.toml`: then the resource itself stays unedited;
- a new version that cannot run on your server yet stays out, with everything that depends on it
  (`"event":"resource_held"`). The line says what to add, for example a permission under `[grants]`.
  The server never changes `gameplay.toml` itself;
- if a resource that ran before does not start after the update, the old folders come back
  (`"event":"resource_put_back"`). It is tried again when `gameplay.toml` or the server version
  changes. If you had edited the new folder in the meantime, it is kept in
  `sixm-data/backups/resources/edited-<time>` and the log names it;
- a stock resource that is new in this version and that your mode or `start` list names is added
  (`"event":"resource_added"`), never over a folder of yours. When it needs a permission or a
  resource you do not have, it stays out, nothing else is held up, and `"event":"resource_held"`
  says what to add. One you take out later does not come back; list it in
  `[resources] "start-" = ["<id>"]` as well. An official server gets none by itself;
- a server without a `mode` runs without the new ones. Once per server version, `"event":"resources_new"`
  names those it does not have. How to add them: docs/developers/SERVER_MODES.md;
- your own resources are never touched.

`[resources] update_unedited = false` turns the first part off, and new resources are only named.
