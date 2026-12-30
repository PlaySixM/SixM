# In-game commands

Server [operators](OPERATORS.md) run commands from the lobby chat. Press **Enter** to open the
chat, type a command that starts with `/`, and press **Enter** again. Only you see the answer,
and it appears in your chat. The command is never sent to the other players.

`/help` lists the commands you may use. Everyone can use `/help`. The other commands need a
permission from the operator's role:

| Role | view | moderate | configure |
|---|---|---|---|
| owner, admin | yes | yes | yes |
| developer | yes | | yes |
| moderator | yes | yes | |
| viewer | yes | | |

`<player>` is a name or the start of one (`/kick ana`), a session number, or an account id. If
the name matches more than one player, the server lists them, so type more of the name.

## Moderate

| Command | Does |
|---|---|
| `/kick <player> [reason]` | Disconnects the player. They can join again |
| `/ban <player or sxm_id> [minutes] [reason]` | Bans the player and disconnects them. Leave out the minutes for a permanent ban (at most 525600, a year). Use the account id for someone who is offline |
| `/unban <sxm_id or name>` | Lifts a ban. Use a name only for players seen since the last restart. `/bans` shows the ids |
| `/bans` | Active bans |
| `/mute <player>`, `/unmute <player>` | Stops or restores relaying the player's proximity voice |
| `/announce <text>` | Sends a server notice to everyone. It shows in the chat as `SERVER`, and every client also gets it as a plain `[server]` notice |

## Configure

| Command | Does |
|---|---|
| `/time <hour>[:<minute>]` | Sets the world time for everyone, for example `/time 21:30` |
| `/weather <name\|auto>` | Sets the weather (every game blends to it over 10 s) and holds it against the server's weather cycle; `/weather auto` hands it back to the cycle. Only the weathers in `[world.capabilities] weathers` (the SixM Online preset lists 23, six of them [winter](SERVER_CONFIG_REFERENCE.md#winter-0246); the freeroam mode none, so the server refuses this command there) |
| `/density <0-1>` | Sets ambient traffic and pedestrians. `1` is the game's default and `0` is empty streets |
| `/voicerange <metres>` | Sets the proximity voice range for everyone (1-50) |
| `/resource restart <id>` | Restarts a resource, which reloads its files |

## View

| Command | Does |
|---|---|
| `/players` | Everyone on the server, with account ids and roles |
| `/serverinfo` | Name, players, realm, world time, weather, density and voice |

## Not available yet

`/tp`, `/bring` and `/freeze` reply that they are not available yet. The server cannot move or
hold a player's character during a session yet. These commands need a SixM client update first.

## Answers you may see

| Answer | Meaning |
|---|---|
| `/kick is for server staff.` | You have no role on this server |
| `/time needs the configure permission; your role (moderator) does not have it.` | Your role does not include that permission |
| `Could not kick Ana: ... holds permissions you lack` | The target ranks above you, for example a moderator kicking an admin |
| `"cy" matches Cyrus, Cyra: type more of the name` | More than one player matches |
| `proximity voice is off on this server` | The server runs without `--voice 1` |

## Roles in the player list and chat

Operators have a tag next to their name in the **Z** player list and in the chat: `HOST`
(owner), `ADMIN`, `DEV`, `MOD` or `STAFF` (viewer).

## What is verified

`tests/host-commands.ps1` and `tests/host-operators.py` run a real server with stand-in clients
and check the server's state: the permission checks, kicks, bans and admission, voice relay
mutes and range, the world time and density sent to every player, the chat events, role tags
and the logs. They do not launch the game. Whether the game shows a new time or density, and
how the chat page draws the tags, is a runtime and visual check that has not been done in game
yet.

## Logs

The server logs every command, allowed or refused, with who typed it. See
[What the server checks](OPERATORS.md#what-the-server-checks).
