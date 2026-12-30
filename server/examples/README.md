# Lua resources

Every folder here is one **resource**: a small program the server runs. Everything in this folder is under the [MIT licence](LICENSE), so
copy what you like into your own server.

## Try one

```bash
sixm-server --test-resource server/examples/example.shop      # its tests, without a game
```

To use one on your server: copy the folder into `resources/`, copy the `[grants]` lines from its `resource.toml` into `gameplay.toml`,
restart, and type `resource ensure example.shop` in the console. [Host your server](../../docs/developers/HOST_YOUR_SERVER.md) explains each step.

## What is in a folder

| File | What it is |
| --- | --- |
| `resource.toml` | Name, version, the rights it asks for, what it depends on |
| `config.toml` | Prices, places, limits. Change these first |
| `main.lua` | The script |
| `test.lua` | Its tests, where there are some |
| `ui/` | Its pages, where it has some |

## Start with these

Small, complete, with comments. Made to be copied.

| Resource | What it does | Tests | Page |
| --- | --- | --- | --- |
| [example.jobs](example.jobs) | A delivery job: commands, timers, positions, pay | yes |  |
| [example.shop](example.shop) | A shop with a page | yes | yes |
| [example.race](example.race) | A checkpoint race with a leaderboard | yes |  |
| [example.board](example.board) | A message board: page methods, events, storage |  |  |
| [example.backend](example.backend) | Calls your own web backend with `msix.http` | yes |  |
| [example.menu_policy](example.menu_policy) | Decides per player what the F8 menu may do | yes |  |
| [example.hoverbike](example.hoverbike) | Gives a player a flying hoverbike |  |  |
| [example.stream](example.stream) | Sends players a sound, a texture and a prop |  |  |

## Roleplay

`mode = "roleplay"` starts core, chat and jobs. [Guide](../../docs/developers/ROLEPLAY.md)

| Resource | What it does | Tests | Page |
| --- | --- | --- | --- |
| [roleplay.core](roleplay.core) | Starting money, `/money`, `/pay`, `/id` | yes |  |
| [roleplay.chat](roleplay.chat) | `/me`, `/do`, `/ooc`, speech within range | yes |  |
| [roleplay.jobs](roleplay.jobs) | Jobs with grades, duty and salaries | yes |  |
| [roleplay.downed](roleplay.downed) | Injured instead of dead: revive or recover | yes |  |

## Life and vehicles

| Resource | What it does | Tests | Page |
| --- | --- | --- | --- |
| [gameplay.lifecycle](gameplay.lifecycle) | Respawns players after a delay |  |  |
| [gameplay.garage](gameplay.garage) | Take your car out, park it, lock it |  |  |
| [gameplay.melee](gameplay.melee) | One checked melee swing on a command |  |  |
| [vehicles.freeroam](vehicles.freeroam) | Spawn a temporary car, get in and out | yes |  |
| [vehicles.dealership](vehicles.dealership) | Buy a car that stays yours |  |  |
| [vehicles.police](vehicles.police) | Patrol cars for officers on duty |  |  |
| [sandbox.freeroam](sandbox.freeroam) | Health, armour, god mode and cash for the players you allow |  |  |

## Looks

[Guide](../../docs/CHARACTER_APPEARANCE.md)

| Resource | What it does | Tests | Page |
| --- | --- | --- | --- |
| [appearance.creator](appearance.creator) | Make a character with a live preview |  |  |
| [appearance.wardrobe](appearance.wardrobe) | Save and wear outfits |  |  |
| [appearance.clothing_store](appearance.clothing_store) | Buy clothes with cash |  |  |
| [appearance.barber](appearance.barber) | Hair and beard, paid with cash |  |  |
| [appearance.uniforms](appearance.uniforms) | Uniforms only some may wear |  |  |

## Minigames and powers

[Arcade](../../docs/developers/ARCADE.md), [powers](../../docs/developers/POWERS.md)

| Resource | What it does | Tests | Page |
| --- | --- | --- | --- |
| [arcade.core](arcade.core) | A minigame server: thirty short games, votes, parties, AI players | yes | yes |
| [powers.freeroam](powers.freeroam) | Pick a hero who flies, throws cars or has heat vision | yes | yes |

## SixM Online: the basics

`mode = "online"` starts these and the two groups below. They are larger and lean on each other.

| Resource | What it does | Tests | Page |
| --- | --- | --- | --- |
| [online.sessions](online.sessions) | Public, solo and invite-only worlds on one server |  |  |
| [online.progression](online.progression) | Points and rank per character |  |  |
| [online.creator](online.creator) | Choose who you are | needs lists |  |
| [online.chat](online.chat) | Lobby chat and the player list | yes |  |
| [online.social](online.social) | Name tags, players on the map, emotes | yes |  |
| [online.messages](online.messages) | Texts to a player, with replies | yes | yes |
| [online.texts](online.texts) | The words on screen in your language | yes |  |
| [online.freeroam](online.freeroam) | Heal, repair and lock your own car | yes |  |

## SixM Online: homes and money

[Guide](../../docs/developers/PROPERTY_ONLINE.md)

| Resource | What it does | Tests | Page |
| --- | --- | --- | --- |
| [online.homes](online.homes) | An apartment for everyone, with guests | yes |  |
| [online.property](online.property) | Buy and sell homes | yes | yes |
| [online.furniture](online.furniture) | Furnish your home | needs lists | yes |
| [online.builder](online.builder) | Build your own house. Off by default | yes | yes |
| [online.garage](online.garage) | One personal car, delivered to you | yes |  |
| [online.dealer](online.dealer) | Buy military vehicles on the phone. Off by default | yes |  |
| [online.bank](online.bank) | Staff give or take money | yes |  |
| [online.business](online.business) | Places that earn while you play | yes |  |
| [online.city](online.city) | One page for homes, businesses, jobs, goals and the bank | needs lists | yes |

## SixM Online: things to do

| Resource | What it does | Tests | Page |
| --- | --- | --- | --- |
| [online.activities](online.activities) | The base of races and missions: lobby, results, rewards paid once | yes |  |
| [online.races](online.races) | Races on foot and by car | yes |  |
| [online.street](online.street) | Challenge the car next to you | yes |  |
| [online.missions](online.missions) | Missions for several players | yes |  |
| [online.robberies](online.robberies) | The game's own robberies, shared. Off by default | needs lists |  |
| [online.underworld](online.underworld) | Illegal goods, dealers and stolen cars | yes | yes |
| [online.jobs.courier](online.jobs.courier) | Deliver parcels | yes |  |
| [online.jobs.taxi](online.jobs.taxi) | Drive fares | yes |  |
| [online.minigolf](online.minigolf) | Minigolf for 2-4 players | yes |  |
| [online.pool](online.pool) | 8-ball for two | yes |  |

**needs lists:** some of its tests fail here until you have filled the [game lists](../../tools/gamedata/README.md), which are empty in this repository.

Resources without a `test.lua` are tested together with the server, in [`tests/`](../../tests/README.md).

`content-source/` holds the source files of a small custom car ([guide](../../docs/developers/CUSTOM_CAR.md)).
