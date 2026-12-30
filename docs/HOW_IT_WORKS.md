# How SixM works

The server decides, the client carries messages, and a small part in the game shows the result.

```text
 a player's PC                                                        a server, Windows or Linux
 +--------------------------------------------------------+           +--------------------------------+
 |  the game                          sixm-client         |           |  sixm-server                   |
 |  +--------------------------+      +----------------+  |  TLS      |  +--------------------------+  |
 |  | sixm-larp-callback.asi   |<---->| session,       |<-------------->| world, rules, money      |  |
 |  | draws players and cars,  | shared| replicas,     |  |           |  +--------------------------+  |
 |  | reads your own movement  | memory| voice, pages  |  |           |  | Lua resources (msix.*)   |  |
 |  | SixMMenu.asi (F8)        |      +----------------+  |           |  +--------------------------+  |
 |  +--------------------------+                          |           |  | SQLite database          |  |
 |        started by the launcher                         |           |  +--------------------------+  |
 +--------------------------------------------------------+           +--------------------------------+
```

## The parts

| Part | Runs | Does | Source |
| --- | --- | --- | --- |
| Server | Your PC, a VPS, Docker | Holds the world. Checks every claim a client makes, runs the Lua resources, saves | `server/`, with MSix |
| Client | Beside the game | Signs in, talks to the server, plays voices, shows the HTML pages over the game | `client/` |
| Game module | In the game, through [ViceHook](../third_party/vicehook/README.md) | Shows other players, vehicles and objects. Reports where you are | `adapters/larp/` |
| F8 menu | In the game | [The menu](SIXM_MENU.md), made from Kerosene | `adapters/menu/` and `third_party/kerosene/` |
| Server list | Anywhere | Servers register, launchers read | `directory/` |
| Launcher | Windows | Finds the game, signs in, starts everything | its own source tree |
| Account service | Our own servers | Signs the token a player joins with. Not in this repository; [`server/auth.hpp`](../server/auth.hpp) says what the server checks | |

## What happens when somebody joins

1. The launcher gets a short-lived, signed token from the account service and starts the game and the client.
2. The client opens a TLS connection and says hello with the token. The server checks the signature and the version.
3. The server starts a session, loads the character and tells the resources (`session.character_activated`).
4. Many times a second the client sends the player's position. The server checks it and sends it to players nearby.
5. The game module moves the other players' people and cars to what the server said.
6. A Lua resource never talks to a client directly. It calls `msix.*`, and the server sends what follows from it.

On your own PC, development sign-in takes the place of steps 1 and 2: anybody may claim any name, so the server allows it on local
addresses only.

## Which file do I open?

| To change | Open |
| --- | --- |
| A game mode or a job | Its folder in [`server/examples/`](../server/examples/README.md). Often `config.toml` is enough |
| What a mode starts | `server/modes/<name>.toml` |
| A Lua function | `server/resource_api.cpp`, `server/capabilities.cpp`, `server/arena_service.cpp`. Money, characters and vehicles: MSix `src/gameplay` |
| A message between client and server | `protocol/codec.hpp` and `codec.cpp`, then its test |
| Joining and tokens | `server/auth.cpp`, `client/session.hpp` |
| Wanted level, damage, fights | `server/combat_rules.hpp` (the rules), `server/combat.cpp` (the server around them) |
| People and traffic of the city | `server/population.hpp`, `server/traffic.hpp`; in the game `adapters/larp/npc_host.inl`, `traffic_host.inl` |
| How other players move on screen | `client/replicas.cpp`, `adapters/larp/vicehook_callback.cpp` |
| Vehicles | `server/vehicle_world.cpp`, `client/vehicle_replicas.cpp`, `adapters/larp/vehicle_host.inl` |
| Minigame arenas | `shared/arena.hpp`, `server/arena.hpp`, `adapters/larp/arena_host.inl` |
| Voice | `server/voice_relay.cpp`, `client/voice/` |
| HTML pages in the game | `client/ui_overlay.cpp`, `adapters/ui/game_ui.cpp` |
| The F8 menu | `adapters/menu/sixm_menu.cpp` |

## How the files are named

| Name | Meaning |
| --- | --- |
| `*_rules.hpp` and most of `shared/` | Pure logic: no clock, no network, no game. The easiest place to start, and easy to test |
| `*_host.inl` | The half that calls the game. Runs on the game's script thread |
| `*_records.hpp` | What client and game module write to each other through shared memory |
| `*_mailbox.hpp`, `*_link.hpp` | The client's half of such a pair |

## Three rules the code follows

- **The server decides.** What a client sends is a claim. Its size, rate and sense are checked before it is used.
- **A slow player is never punished.** A check may correct a value or ignore a message, not kick anybody for lag.
- **New things are off** until a server owner turns them on, when they change how a server plays.

[CONTRIBUTING](../CONTRIBUTING.md) has the rest.
