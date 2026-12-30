# SixM for developers

SixM servers run **resources**: folders of Lua scripts with a manifest, the way FiveM servers run
resources. Server owners pick the resources they want and grant each one the permissions it may
use. Script authors write resources, test them offline and share them.

New to SixM? Read these three in order: [Create your first resource](FIRST_RESOURCE.md), [Host your server](HOST_YOUR_SERVER.md),
[Pages that talk to your script](UI_RESOURCES_GUIDE.md). Then take an [example](../../server/examples/README.md) that is close to your idea and change it.

**Every day**

| Page | For |
|---|---|
| [Lua API reference](API_REFERENCE.md) | Every `msix.*` function, event, console command and the test harness |
| [Examples](../../server/examples/README.md) | Every Lua resource here, by subject. [Three of them explained](EXAMPLES.md) |
| [Server modes](SERVER_MODES.md) | Freeroam, SixM Online, heroes, arcade, roleplay or your own, in one line; everything a mode decides |
| [F8 menu policy](MENU_POLICY.md) | Who may open the menu and which features work: config, per-player Lua, what the server enforces |
| [Package and share a resource](PACKAGING.md) | Versions, dependencies, permissions and checks before you publish |

**Things for your players**

| Page | For |
|---|---|
| [Roleplay](ROLEPLAY.md) | Characters, jobs and duty, money and `/pay`, `/me` `/do` `/ooc`, staff roles |
| [Homes, garages and money](PROPERTY_ONLINE.md) | Buy and sell homes, a garage of cars, staff money, in any mode |
| [House builder](BUILDER.md) | Players buy a lot and build their own house (off by default) |
| [The game's wallet](GAME_WALLET.md) | Read the game's own money, show the character's cash in the game's HUD |
| [Texts, replies, routes and pages](MESSAGES.md) | Send a player a text with replies, set a GPS route, open a page |
| [Press-E prompts](INTERACT.md) | A prompt at a person, a place or an object |
| [Weapons, handcuffs and the engine](WEAPONS_AND_CONTROL.md) | Decide a player's weapons, cuff or hold them, start their car |
| [Radio channels and calls](VOICE_CHANNELS.md) | A radio channel for a job or a group, a call between two players |
| [People who drive](NPC_DRIVERS.md) | A person at the wheel of a car: drive there, drive about, flee |
| [Animations](ANIMATIONS.md) | Play an animation for everyone nearby, and hear when it ends |
| [Arcade](ARCADE.md) and [arenas](ARENA.md) | Matches and minigames: a minigame is one Lua file |
| [Powers](POWERS.md) and [hero looks](HERO_LOOKS.md) | Flight, super jumps and strength, the same on every screen |
| [Hoverbike](HOVERBIKE.md) and [its look](HOVERBIKE_LOOK.md) | A bike that flies and fires rockets |
| [The words on screen](TEXTS.md) | The death card, HUD, race panel and chat box in your language |

**Your own content**

| Page | For |
|---|---|
| [Send your pages to players](CLIENT_CONTENT.md) | The server sends your pages to everyone who joins, checked by hash |
| [Send sounds, textures and models](STREAM_CONTENT.md) | The counterpart of a FiveM `stream/` folder |
| [Add a custom car](CUSTOM_CAR.md) | A small showroom car in about 15 minutes (developer preview) |

## The developer loop

```text
sixm-server --new-resource acme.taxi --dir resources --ui    # scaffold
sixm-server --test-resource resources/acme.taxi              # offline tests (test.lua)
sixm-server --check-resources resources                      # manifests, dependencies, syntax, grants

# in the running server's console
resource refresh
resource ensure acme.taxi
resource watch on                                            # restart on every save
resource info acme.taxi                                      # state, permissions, last error
```

None of the offline tools needs the game, an account or a database. They are part of the server
program, so every server package has them.

## What SixM gives a resource

| FiveM | SixM |
|---|---|
| `fxmanifest.lua` | `resource.toml`: id, version, scripts, config, permissions, `[dependencies]` with version ranges |
| `AddEventHandler`, `TriggerEvent` | `msix.on`, `msix.emit` (queued, bounded); server events such as `session.character_activated` |
| `exports` | `msix.exports.define`, `msix.resources.call` (between declared dependencies) |
| `RegisterCommand` | `msix.commands.register`; players run allowed commands from the chat (`/job-start`) |
| `SetTimeout`, `CreateThread` loops | `msix.timer.after`, `msix.timer.every` |
| `GetPlayers`, player identifiers | `msix.session.list`, `msix.session.get`, `msix.session.character`, `msix.players.status` |
| `IsPlayerAceAllowed` | `msix.players.allowed{session, permission}` against the server's roles |
| KVP (`SetResourceKvp`) | `msix.store.*`: a key-value store per resource, kept across restarts |
| NUI (`SendNUIMessage`, `RegisterNUICallback`) | UI pages: `msix.ui.register_method` (page to Lua), `msix.ui.emit` (Lua to page) |
| `ui_page` and `files` in `fxmanifest.lua` (streamed to players) | `[client] ui = ["ui/shop"]` in `resource.toml`: sent to players, verified by SHA-256 ([guide](CLIENT_CONTENT.md)) |
| `ensure`, `restart`, `refresh` | `resource ensure`, `resource refresh`, `resource watch on` |
| ACE permissions for resources | `permissions` in the manifest, granted by the owner in `gameplay.toml [grants]` |
| `sv_gametype`, `[gamemode]` resources, `ensure` lines | `mode = "roleplay"` ([server modes](SERVER_MODES.md)): a mode starts its resources and sets the rest; `[resources] start` |

**Not yet:** scripts that run on the player's PC. A resource runs on the server; a page is what it can put on the player's screen.
