# All guides

New here? Read [How SixM works](HOW_IT_WORKS.md) for the whole picture, or go straight to [your first resource](developers/FIRST_RESOURCE.md).

## Run a server

| Guide | What it answers |
| --- | --- |
| [Host your server](developers/HOST_YOUR_SERVER.md) | What the data folder holds, how to start scripts and give rights |
| [Run it on Linux](LINUX.md) | Build, install as a service, update |
| [Server modes](developers/SERVER_MODES.md) | Freeroam, online, heroes, arcade, roleplay: one line picks one |
| [Every setting](hosting/SERVER_CONFIG_REFERENCE.md) | `gameplay.toml` and `server.toml`, key by key |
| [Your team](hosting/OPERATORS.md) and [their commands](hosting/INGAME_COMMANDS.md) | Owners, admins, moderators, and what they type in chat |
| [Who may use the F8 menu](developers/MENU_POLICY.md) | Per server, per player |
| [Error codes](ERRORS.md) | What a `SIXM-...` code means and what to do |

## Write scripts and pages

| Guide | What it answers |
| --- | --- |
| [Start page for developers](developers/README.md) | The developer loop, and FiveM next to SixM |
| [Your first resource](developers/FIRST_RESOURCE.md) | Make, test and run one in ten minutes |
| [Examples](../server/examples/README.md) | Every Lua resource in this repository, by subject |
| [Lua API reference](developers/API_REFERENCE.md) | Every function, event and console command |
| [Pages that talk to your script](developers/UI_RESOURCES_GUIDE.md) | HTML in the game, step by step |
| [Send pages to players](developers/CLIENT_CONTENT.md) | The server hands out your pages to everyone who joins |
| [Send sounds, textures and models](developers/STREAM_CONTENT.md) | Your own content, and [a small custom car](developers/CUSTOM_CAR.md) |
| [Call your own backend](HTTP_API.md) | `msix.http` |
| [Share a resource](developers/PACKAGING.md) | Versions, dependencies, checks |

## By subject

| Subject | Guides |
| --- | --- |
| Roleplay | [Roleplay](developers/ROLEPLAY.md) |
| Money and homes | [Homes, garages and money](developers/PROPERTY_ONLINE.md), [the game's wallet](developers/GAME_WALLET.md), [house builder](developers/BUILDER.md) |
| Characters and clothes | [Character appearance](CHARACTER_APPEARANCE.md) |
| Vehicles | [Networked vehicles](VEHICLES.md), [hoverbike](developers/HOVERBIKE.md) and [its look](developers/HOVERBIKE_LOOK.md) |
| Minigames | [Arcade](developers/ARCADE.md), [arenas](developers/ARENA.md) |
| Powers | [Powers](developers/POWERS.md), [hero looks](developers/HERO_LOOKS.md) |
| Talking to players | [Texts and routes](developers/MESSAGES.md), [press-E prompts](developers/INTERACT.md), [animations](developers/ANIMATIONS.md), [the words on screen](developers/TEXTS.md) |
| Voice | [Proximity voice](VOICE.md) |

## Details for people who change SixM itself

| Guide | What it answers |
| --- | --- |
| [How SixM works](HOW_IT_WORKS.md) | The parts and where each thing lives |
| [Resource API in depth](RESOURCE_API.md) | Page methods, events and storage, with every limit |
| [Page folders and manifests](UI_RESOURCES.md), [message sizes](UI_PAGES.md) | How the game shows a page |
| [The F8 menu](SIXM_MENU.md) | How it is built and connected |
| `resource-api.json`, `gameplay-api.json`, `http-api.json`, `vehicles-api.json` | The same API as data, for tools and coding agents |

The Lua sandbox, manifests, accounts, money and inventories come from MSix and are described in its own `docs` folder.
