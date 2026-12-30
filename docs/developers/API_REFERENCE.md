# Lua API reference

Server resources are Lua 5.4. Each resource runs in its own sandboxed Lua instance; everything it
can reach is in the `msix` table. This page lists all of it for SixM 0.2.38. Functions marked
**0.2.38** are new in that release.

- [Values](#values) · [The resource](#the-resource) · [Logging](#logging) · [Events](#events) ·
  [Timers](#timers) · [Commands](#commands) · [Exports](#exports) · [Files and modules](#files-and-modules)
- [Permissions](#permissions) · [Players and sessions](#players-and-sessions) · [Storage](#storage) ·
  [UI pages](#ui-pages) · [Outbound HTTP](#outbound-http) · [Time](#time) · [Gameplay services](#gameplay-services)
- [Errors and limits](#errors-and-limits) · [The manifest](#the-manifest-resourcetoml) · [Testing](#testing)

## Values

Only plain data crosses between a resource and the server or another resource: `nil`, booleans,
numbers, strings, and tables of these. A table is a list (`{1, 2, 3}`) or a record with string keys
(`{name = "x"}`); a mixed table is refused. Values are always copied. Functions, cycles, more than
32 levels of nesting and values over 1 MiB are refused.

An empty table travels as an empty record (`{}` in JSON). Pages that expect a list should accept
both `[]` and `{}` for an empty one.

## The resource

| Field | |
|---|---|
| `msix.resource.id` | The id from the manifest, `"acme.taxi"` |
| `msix.resource.name`, `version`, `folder` | Display name, version (`"1.2.0"`), folder name |
| `msix.config` | The resource's `config.toml` as a table, with the server owner's `[resource_config."<id>"]` overrides applied. `{}` without a config file |

## Logging

```lua
msix.log.debug(...)  msix.log.info(...)  msix.log.warn(...)  msix.log.error(...)
print(...)           -- msix.log.info
```

Lines are tagged with the resource id and limited to 100 per second (bursts of 200).

## Events

```lua
local id = msix.on("session.character_activated", function(payload, info)
  -- info = {event = "session.character_activated", source = "host" or a resource id}
end)
msix.off(id)
msix.emit("acme.taxi.ride_started", {ride = 12})   -- to every resource listening, this one included
```

- Names: 1-64 of lower-case letters, digits, `_`, `-`, `.` and `:`, starting with a letter. Start
  yours with your resource id.
- Events are queued and delivered after the current call returns, in order. They cannot recurse.
- Names starting with `resource.`, `player.`, `server.`, `session.`, `host.` or `gameplay.` come
  only from the server; `msix.emit` refuses them, so they cannot be faked.

**Server events:**

| Event | Payload | When |
|---|---|---|
| `session.authenticated` | `session`, `account_id`, `display_name`, `characters` | A player connected (or resumed without a character) |
| `session.character_activated` | `session`, `account_id`, `character_id`, `name`, `resumed` | A character starts playing |
| `session.character_deactivated` | `session`, `character_id`, `reason` | It stops: switch, disconnect, kick, server stop |
| `session.suspended` | `session`, `character_id`, `until` | The connection dropped; the character waits for a reconnection |
| `session.closed` | `session`, `account_id`, `reason` | The session ended |
| `session.save` | `session`, `character_id` | Autosave, and before deactivation |
| `resource.started`, `resource.stopped` | `id` | Any resource started or stopped |
| `resource.stop` | `id` | Only to the stopping resource, before it unloads |
| `sixm.menu.blocked` **0.2.43** | `session`, `character_id?`, `feature`, `method`, `source` (`server` or `menu`) | A player tried an F8 menu feature the policy blocks ([Menu policy](MENU_POLICY.md)); at most once per player and feature every 2 s |

**Money, items and characters** (each payload also has `v = 1`):

| Event | Payload | When |
|---|---|---|
| `gameplay.economy.transaction` | `transaction_id`, `kind` (`transfer`, `deposit`, `withdrawal`, `grant`, `take`), `currency`, `amount`, `from?`, `to?` (each `{kind, id}`, kind `"character"` for a player) | Money moved. A shop or property sale has its own event instead |
| `gameplay.inventory.changed` | `container_id`, `owner` (`{kind, id}`), `change` (`add`, `remove`, `move_out`, `move_in`, `equip`), `def_id`, `quantity` | An item came, went, moved or was put on |
| `gameplay.shop.purchased` | `shop_id`, `character_id`, `def_id`, `quantity`, `total`, `currency`, `transaction_id` | Something was bought in a shop |
| `gameplay.property.purchased`, `.sold`, `.access_changed` | `property_id`, `character_id` and the sale's or access's own fields | A home changed hands, or who may enter it |
| `gameplay.character.created` | `character_id`, `account_id`, `name` | A new character |
| `gameplay.character.selected`, `.retired` | `character_id`, `account_id` | One was chosen, or given up |
| `gameplay.character.appearance_changed` | `character_id` | Its look changed |

There is no event before money moves, and none can stop it: check first, then call the service.

## Timers

```lua
local id = msix.timer.after(1500, function() ... end)    -- once
local id = msix.timer.every(1000, function() ... end)    -- repeating, at least 1 ms
msix.timer.cancel(id)
```

Precision is one server tick. A repeating timer never fires several times to catch up. At most
24 hours and 256 timers per resource.

## Commands

Permission `commands.register`.

```lua
msix.commands.register("acme-taxi-call", "acme-taxi-call <where>", function(args, invoker)
  -- args: the words after the name. invoker = {name = ..., console = true or false}
  return "reply text"        -- any value; an error() is reported to the caller
end)
```

- Names: 1-32 of lower-case letters, digits, `_` and `-`, unique on the server.
- The console runs them with `script <name> [args]`.
- **Player commands.** Players run a command when `gameplay.toml [player_commands] allowed` lists
  it: from the chat (`/acme-taxi-call airport`) or from a page. The server inserts the player's
  own session as `args[1]`, so the command knows who called and nobody can act for someone else.
  `no_session` lists commands that do not get it.

## Exports

```lua
-- in acme.core
msix.exports.define("format_name", function(name) return name:upper() end)
msix.exports.define("reset", function() ... end, {allow = {"acme.admin"}})  -- only these callers

-- in a resource whose manifest has [dependencies] "acme.core" = "^1.0"
local s = msix.resources.call("acme.core", "format_name", "alice")
```

Calls are synchronous and reach declared dependencies only, which keeps the graph acyclic: the
server starts dependencies first and stops dependents first. Errors in the export propagate to the
caller. At most 64 exports per resource and 8 nested calls.

## Files and modules

```lua
local names = msix.files.read("data/names.txt")   -- a file of this resource (1 MiB at most)
local util = require("lib.util")                  -- lib/util.lua of this resource, loaded once
```

Paths stay inside the resource folder.

## Permissions

A resource requests permissions in its manifest; the owner grants them in `gameplay.toml [grants]`.
It holds those requested **and** granted, plus a baseline every resource has: `log`,
`events.listen`, `events.emit`, `timers`, `exports`, `resources.call`, `files.read`. A call without
the permission raises `<function> requires permission '<permission>'`.

```lua
if msix.has_permission("store") then ... end
```

| Permission | Allows |
|---|---|
| `commands.register` | `msix.commands.register` |
| `store` | `msix.store.*` |
| `ui.methods` | `msix.ui.register_method`, `unregister_method`, `call` |
| `ui.events` | `msix.ui.emit` |
| `sixm.ui.send` | `msix.ui.send` (`online.*` events of the SixM Online interface) |
| `sixm.looks` | `msix.looks.people`, `msix.looks.expect` (the creator's saved looks, **0.2.39**) |
| `players.notify` | `msix.players.notify` |
| `http.request` | `msix.http.*`, to the URLs the owner allows in `[http]` (**0.2.40**) |
| `sixm.players.status` | `msix.players.status` |
| `sixm.players.permissions` | `msix.players.allowed` (**0.2.38**) |
| `sixm.players.perks` | `msix.players.perks` (after 0.2.48) |
| `sixm.menu.read` / `sixm.menu.manage` | `msix.menu.get_policy` / `msix.menu.set_policy`: the F8 menu's policy per player (**0.2.43**, [Menu policy](MENU_POLICY.md)) |
| `sixm.players.client` | `msix.players.set_client_options` (0.2.46) |
| `sixm.players.identity` | `msix.players.identity` (after 0.2.48) |
| `sixm.weapons` | `msix.weapons.*`: a player's weapons (after 0.2.48, [Weapons and control](WEAPONS_AND_CONTROL.md)) |
| `sixm.players.control` | `msix.players.control`, `controlled`, `engine`: hands up, handcuffs, held in place, the engine (after 0.2.48, [Weapons and control](WEAPONS_AND_CONTROL.md)) |
| `sixm.voice` | `msix.voice.*`: radio channels and calls (after 0.2.48, [Radio channels and calls](VOICE_CHANNELS.md)) |
| `sixm.players.wallet` | `msix.players.game_wallet`: the game's own wallet and BuckMe as the player's game reports them (**0.2.43**, [Game wallet](GAME_WALLET.md)) |
| `sixm.wanted` | `msix.combat.raise_wanted`: raise a player's wanted level (**0.2.43**, a robbery's stars; see also the event `sixm.wallet.rise {session, character_id, rise, outcome}`) |
| `sixm.cash.claim` | `msix.combat.claim_cash`: route a player's game-wallet rises to resources instead of NPC loot (**0.2.43**, a robbery's take) |
| `sixm.arena` | `msix.arena.*`: minigame arenas ([Arenas](ARENA.md)) |
| `world.read` | `msix.world.player_pose`, `msix.world.visible_players` |
| `sessions.read` / `sessions.manage` | `msix.session.get`, `list`, `character`, `characters` / select, create, deactivate, kick |
| `characters.*`, `economy.*`, `inventory.*`, `shops.buy`, `property.*`, `gameplay.define` | [Gameplay services](#gameplay-services) |
| `vehicles.read`, `vehicles.manage`, `vehicles.admin` | Vehicle records, spawning and catalogue ([vehicles](../VEHICLES.md)) |

## Players and sessions

A **session** is a player's connection; it has at most one active **character**. Identity always
comes from the server: never trust a session or character id sent by a page or typed as an argument.

| Function | Permission | Returns |
|---|---|---|
| `msix.session.list()` | `sessions.read` | `{{session, account_id, display_name, state, character_id, ...}}`; `state` is `authenticated`, `active` or `suspended` |
| `msix.session.get{session}` | `sessions.read` | That session, or an error |
| `msix.session.character{session}` | `sessions.read` | The active character id; errors `no-session`, `no-character` |
| `msix.characters.check_name{name}` (after 0.2.48) | `sessions.manage` | `{ok, code?, message?}`: whether a new character may have this name ([rules](ROLEPLAY.md#character-names)); the character page is held to the same |
| `msix.players.status{session}` | `sixm.players.status` | `{ping_ms?, role?, voice?}`: the player's reported ping, operator role and proximity voice (`on`, `off`, `talking`; absent without voice chat) |
| `msix.players.allowed{session, permission}` **0.2.38** | `sixm.players.permissions` | `true` when the player's server roles hold the permission (operators included, custom roles from `server.toml [[roles]]`). `false` for an unknown session |
| `msix.players.perks{session}` (after 0.2.48) | `sixm.players.perks` | `{holder?, badge?}`: what the SixM account service says this player may be given here: `holder`, since when (Unix seconds), and `badge`, `false` when the player hides it. Only the network's own servers are told; on every other server it is `{}`. From the player's join, unchanged until the next one. `nil` for an unknown session |
| `msix.players.notify{session, text}` | `players.notify` | Sends a line of text (1-1000 bytes) to the player |
| `msix.menu.get_policy(session)` **0.2.43** | `sixm.menu.read` | The F8 menu's policy for the player: `{session, enabled, mode, features = {name = bool}, roles, overridden}`, or `nil` ([Menu policy](MENU_POLICY.md)) |
| `msix.menu.set_policy(session, {enabled, roles, features} \| nil)` **0.2.43** | `sixm.menu.manage` | This resource's word on one player's menu (`nil` clears it); the game is told at once. Returns the new policy |
| `msix.players.set_client_options(session, {world = {...}, command_keys = {...}} \| nil)` (0.2.46) | `sixm.players.client` | Changes the options of [`[client.world]`](SERVER_MODES.md) for one player until they leave, for example `{world = {wanted_level = false}}` for a police officer on duty. Replaces what was set before; `nil` gives the server's own options back. Games before 0.2.46 ignore it. `command_keys` (after 0.2.48): this player's keys instead of [`[client.command_keys]`](SERVER_MODES.md), for example `{K = "cuff"}` on duty |
| `msix.players.identity{session}` (after 0.2.48) | `sixm.players.identity` | The SixM account id, `"sxm_..."`, as `operators.toml` and the console write it; on a server with other logins that identity (`"synthetic:alice"`). For lists a server owner fills in. `nil` for an unknown session |
| `msix.weapons.give{...}`, `.remove{...}`, `.set{...}`, `.release{session}`, `.list{session}` (after 0.2.48) | `sixm.weapons` | Gives and takes weapons, or decides exactly what a player has. [WEAPONS_AND_CONTROL.md](WEAPONS_AND_CONTROL.md) |
| `msix.players.control{session, pose?, freeze?, weapons?, vehicles?}`, `.controlled{session}`, `.engine{session, on}` (after 0.2.48) | `sixm.players.control` | Hands up, handcuffs, held in place; the engine of the vehicle they drive. [WEAPONS_AND_CONTROL.md](WEAPONS_AND_CONTROL.md) |
| `msix.voice.join{session, channel, same_instance?}`, `.leave{session, channel}`, `.talk_to{session, channel}`, `.call{a, b}`, `.hangup{session}`, `.status{session}` (after 0.2.48) | `sixm.voice` | Radio channels and calls between players, wherever they are; events `voice.talk_start`, `voice.talk_stop`, `voice.call_ended`. [VOICE_CHANNELS.md](VOICE_CHANNELS.md) |
| `msix.npcs.near{session, radius}` (0.2.46) | `sixm.npcs` | The shared pedestrians within `radius` (1-30 m) of a playing player, nearest first, at most 8: `{entity, model, x, y, z, distance}`. Site NPCs, officers, drivers and the dead are left out |
| `msix.npcs.street_car{session}` (0.2.46) | `sixm.npcs` | The shared street car (traffic or parked) a playing player drives right now: `{entity, key, model, parked, x, y, z, heading, speed}` (`model` the vehicle list's name, `""` when unknown), else nil. A car of the vehicle service (garage, dealer, `spawncar`) is never one; nor is a passenger's |
| `msix.npcs.take_car{session, entity}` (0.2.46) | `sixm.npcs` | Takes that car from the street for good. `true` once, for its driver only; it disappears when nobody sits in it, gets in or gets out any more (a silent player counts as inside) |
| `msix.npcs.spawn{vehicle, model, x, y, z, heading?, outfit?, instance?, order?, ...}`, `.drive{entity, order, to? \| from?, speed?, style?, arrive_m?}`, `.drivers{entity?}` (after 0.2.48) | `sixm.npcs` | A person at the wheel of a car, who drives to a place, drives about, flees or stops, the same for every player; event `npcs.driver` (`arrived`, `taken`, `wrecked`). Off without `[population] drivers`. [NPC_DRIVERS.md](NPC_DRIVERS.md) |
| `msix.interact.show{...}`, `.hide{session, id}`, `.supported{session}`, `.react{session, entity, kind}`, `.page_key{session, page}` (0.2.46) | `sixm.interact` | The press-E prompt at a person, a place or an object, what an NPC does when spoken to, and the key of a page on that PC; event `interact.used`. [INTERACT.md](INTERACT.md) |
| `msix.hoverbike.enabled()`, `.spawn{...}`, `.status{session}`, `.refill{session, rockets?, flares?}` | `sixm.hoverbike` | The Skyhook hoverbike with rockets, off unless `[hoverbike] enabled`; events `hoverbike.fired`, `hoverbike.hit`. [HOVERBIKE.md](HOVERBIKE.md) |
| `msix.arena.open{id, origin, ...}` and the rest of `msix.arena.*` | `sixm.arena` | A private world with a stage of solid pieces, players in teams, weapons, cars, marks and a match HUD: [Arenas](ARENA.md). Off unless `[arena] enabled = true` (`max_arenas`, 1-64, 24 without it; `max_ai`, AI players in all arenas together, 0-128, 48 without it); then every function but `supported` raises an error. A player who is not there any more is no error: `false`. `enter` raises `unsupported:` (their game is too old), `away:` (not in the world now), `busy:` (in another resource's arena) or `full:`. Percent values (`armour`, `health`) are 0-100, `pace` is 0.8-1.2. Events `arena.*`; `arena.left` has the reason `left`, `closed`, `quit` or `cannot` (their game could not build the stage) |
| `msix.powers.grant{session, powers, look?, flight_mps?, jump_m?, glow?}`, `.revoke{session, powers?}`, `.get{session}`, `.supported{session, power?}` (after 0.2.46; `glow`, `power?` and bolt, ward, cage, gate, storm, banish after 0.2.48) | `sixm.powers` | Superhero powers for a player, seen by everyone; event `powers.changed`. Needs `[powers] enabled = true`. [POWERS.md](POWERS.md) |
| `msix.combat.raise_wanted{session, level, label?}` **0.2.43** | `sixm.wanted` | Raises a playing player's wanted level (1-5) as a shared level labelled `label` (at most 48 bytes; the game shows "Wanted: <label>", up to 0.2.46 "Wanted: you are with <label>" and raises its stars, the server's police come). Never lowers; lost like any shared level (`sixm.wanted.changed` level 0, reason `escaped`). `true` when they have at least that level now; `false` when `[combat]` is off or they are not playing |
| `msix.combat.claim_cash{session, ms}` **0.2.43** | `sixm.cash.claim` | Claims a playing player's game-wallet rises for `ms` (0-60000; 0 releases): each is told to resources as `sixm.wallet.rise` with outcome `claimed` and never credited as NPC loot (online.robberies, a crew member inside a place being robbed). `false` when `[combat]` is off or they are not playing |
| `msix.players.game_wallet(session)` **0.2.43** | `sixm.players.wallet` | `{cash, bank, observed_ms, mode, cap, mirror}`: the game's own pocket cash and BuckMe, as the player's game last reported them (advisory), or `nil` ([Game wallet](GAME_WALLET.md)) |
| `msix.world.player_pose{session}` | `world.read` | `{x, y, z, heading, speed_mps, moving, entity, world, generation, tick}` from the server's authoritative state, or `nil` |
| `msix.world.visible_players{session}` | `world.read` | The other players in that player's area of interest |

## Storage

Permission `store`. A key-value store per resource, in the server database: it survives restarts,
and no resource can read another's. Values are any [value](#values) up to 64 KiB of JSON.

| Function | Does |
|---|---|
| `msix.store.get(key)` | The value, or `nil` |
| `msix.store.set(key, value [, {ttl_s = n, if_absent = true}])` | Writes; `false` when `if_absent` and the key exists |
| `msix.store.delete(key)` | `true` when it existed |
| `msix.store.incr(key [, by [, {ttl_s = n}]])` | Adds atomically to a whole number (default 1) and returns the new value. The expiry is set when the key is created |
| `msix.store.set_many({[key] = value, ...} [, {ttl_s}])` | Up to 100 keys in one transaction |
| `msix.store.delete_many({key, ...})` | Up to 100 keys |
| `msix.store.keys{prefix = ..., cursor = ..., limit = 1-1000}` | `{keys, next_cursor}`, in key order; `next_cursor` is `nil` on the last page |

Keys are 1-128 bytes. A resource holds at most 100,000 live keys (the owner can change it).

## UI pages

How a page and a resource work together is in [UI pages that talk to your resource](UI_RESOURCES_GUIDE.md).

| Function | Permission | Does |
|---|---|---|
| `msix.ui.register_method{method = name, command = cmd}` | `ui.methods` | A page's `msix.request(name, params)` runs this resource's command `cmd` (registered first) |
| `msix.ui.call()` | `ui.methods` | Inside that command: `{method, params, session, account_id, character_id?, name, display_name, ui?}`. Raises outside a page call |
| `msix.ui.error(code, message)` | none | Return it from the handler to refuse: the page's promise rejects with `{code, message}` |
| `msix.ui.unregister_method(name)` | `ui.methods` | Stops serving a method |
| `msix.ui.emit{name, data, to = session \| {sessions} \| "all", character_id = id, ui = id}` | `ui.events` | An event to players' pages; give `to` or `character_id`. Returns the number of players |
| `msix.ui.send{session, name = "online.*", data}` | `sixm.ui.send` | An event for the SixM Online interface (chat, HUD) |
| `msix.looks.people{models = {ids}}` | `sixm.looks` | The character creator's people: a game may report one of them (runtime-model) only as its saved look |
| `msix.looks.expect{session, model}` | `sixm.looks` | The look a session saved: a creator person's id, or `""` (the story character, no look) |

Method and event names are 2-8 dot-separated parts of `a-z 0-9 _ -`, at most 64 bytes, under your
resource id (`acme.taxi.book`); the owner can grant more names in `[resource_api.namespaces]`. The
server's own names (`bank.*`, `wallet.*`, `characters.*` and others) are reserved. A reply or an
event is at most 4096 bytes, sent whole or refused. Events are limited to 20 per second per
resource and player (bursts of 40).

Servers built with a newer scripting library also accept `export = name` instead of `command`; the
command form works on every server.

## Outbound HTTP

**0.2.40.** Permission `http.request`. Calls to the backends the server owner lists in
`gameplay.toml` `[http] allow`; everything else is refused. Full guide: [HTTP_API.md](../HTTP_API.md).

| Function | Does |
|---|---|
| `msix.http.request{url, method?, headers?, body? \| json?, timeout_ms?, max_redirects?}` | Starts a request and returns its id. Errors at once: `not_allowed:`, `busy:`, `rate_limited:`, `too_large:`, `closed:` (official realm), or the invalid option |
| `msix.http.result(id)` | `{id, ok, status, headers, body, json?, code?, error?, url, redirects, duration_ms}` once it has arrived, else `nil`; collected once |
| `msix.http.poll()` | Every response of this resource that has arrived, collected |
| `msix.http.cancel(id)` | `true` when it was pending; its response never comes |
| `msix.http.allowed(url)` | Whether the owner's list covers the URL |

The event `http.response` `{id, resource}` (source `host`) says a response arrived; only that
resource can collect it. `json` is the parsed body of a JSON response. `code` is set when no usable
response came: `blocked`, `dns`, `connect`, `tls`, `timeout`, `too_large`, `redirect_blocked`,
`protocol`, `cancelled`. HTTPS certificates are always verified; redirects stay on the list.

```lua
local pending = {}
local function http(options, callback) pending[msix.http.request(options)] = callback end
msix.on("http.response", function(e, info)
  if info.source ~= "host" or e.resource ~= msix.resource.id or not pending[e.id] then return end
  local r = msix.http.result(e.id)
  if r then local cb = pending[e.id]; pending[e.id] = nil; cb(r) end
end)
http({url = "https://api.example.com/v1/status"}, function(r) msix.log.info(r.status, r.body) end)
```

## Time

| Function | Returns |
|---|---|
| `msix.time.now_ms()` | Milliseconds since the server started (monotonic): use it to measure durations |
| `os.time()`, `os.date()`, `os.clock()` | Wall-clock time in seconds, as in Lua |

## Gameplay services

The server's gameplay services keep characters, money, items, shops and properties consistent
(a character pays only from its own accounts, sells only what it owns). Your resource decides who
may act: map the caller's session to its character with `msix.session.character`.

| Area | Functions | Permissions |
|---|---|---|
| Characters | `msix.characters.get`, `list`, `create`, `attributes`, `set_attribute`, `outfits.*`, `data.get/set` (per resource) | `characters.read`, `characters.manage`, `characters.data` |
| Economy | `msix.economy.balance`, `accounts`, `ledger`, `transfer`, `deposit`, `withdraw`, `grant`, `take` | `economy.read`, `economy.transfer`, `economy.admin` (creates or destroys money) |
| Inventory | `msix.inventory.container`, `items`, `add`, `remove`, `move`, `equip` | `inventory.read`, `inventory.manage`, `inventory.admin` |
| Shops | `msix.shops.get`, `purchase` (pay, stock and items in one transaction), `define` | `shops.buy`, `gameplay.define` |
| Property | `msix.property.get`, `purchase`, `sell`, `rent`, `grant_access`, `can_enter` | `property.read`, `property.manage` |

Every function takes one table of named fields: `msix.economy.balance{character_id = id, currency = "USD"}`.
Amounts are whole numbers in the currency's smallest unit (cents). Errors start with a code:
`insufficient-funds: ...`, `out-of-stock: ...`. The SDK's `api/gameplay.json` describes each one.

## Errors and limits

- An error in an event handler, timer, command or export is logged with the file, line and a stack
  trace, and counted. A resource with 20 errors in 10 seconds is stopped.
- Each call has a budget of 5,000,000 Lua instructions and 100 ms; loading the scripts, 50,000,000
  and 1 s. Exceeding it raises `instruction limit exceeded` or `time limit exceeded`. `pcall` does not stop that error:
  the call ends where it was. So make one payment per call, write down what is still owed before you pay it, and let a
  timer finish what was cut off. `online.activities` does this for you (`finish_all`).
- Each resource has 16 MiB of memory.
- Removed from the standard library: `io`, `debug`, `package`, `dofile`, `loadfile`, `string.dump`,
  most of `os` (kept: `time`, `clock`, `date`, `difftime`). `load` takes source text only.

## The manifest (`resource.toml`)

```toml
[resource]
id = "acme.taxi"                    # required; the folder name
version = "1.2.0"                   # required; MAJOR.MINOR.PATCH
scripts = ["main.lua", "rides.lua"] # required; run in this order
name = "Taxi"
description = "Players call a taxi."
authors = ["Acme"]
config = "config.toml"              # read as msix.config
permissions = ["commands.register", "store"]

[dependencies]                      # started first, stopped after this one
"acme.core" = "^1.0"                # >=1.0.0, <2.0.0
"gameplay.characters" = ">=2.1, <3"

[limits]                            # can only lower the server's limits
memory_mb = 8
```

| Requirement | Accepts |
|---|---|
| `^1.2` or `1.2` | `>=1.2.0, <2.0.0` (for `0.x`: the same minor) |
| `~1.2` | `>=1.2.0, <1.3.0` |
| `=1.2.3`, `>1.2`, `>=1.2`, `<2`, `<=2.1` | The comparison |
| `*` | Any version |
| `>=1.2, <1.5` | All terms |

The server refuses to start a resource whose dependencies are missing, have an unsuitable version
or form a cycle, and names the problem. More in [Package and share a resource](PACKAGING.md).

## Testing

`sixm-server --test-resource <folder>` runs the resource's `test.lua`; `lua5.4 sixm_test.lua
<folder>` does the same without a server (the file is in the SDK). Each `test(name, fn)` case gets a
fresh fake server `s` and a fresh copy of the resource. The resource's scripts run when the case
first needs them (or at `s:start()`).

**Set up the world** (before the resource starts):

| Call | Does |
|---|---|
| `s:stub(name, fn [, permission])` | Stands in for a server function, such as `s:stub("world.player_pose", function(q) return {x = 1, y = 2, z = 0} end, "world.read")` |
| `s:dependency(id, {exports = {name = fn}})` | A dependency and its exports (each declared dependency must be given) |
| `s:config{key = value}` | Overrides configuration keys |
| `s:deny(permission)` | Models a server that did not grant it |
| `s:player{session, name, character_id?, account_id?}` | A player who is online (any time) |
| `s:http(prefix, handler)` | A backend: `msix.http` requests whose URL starts with `prefix` go to `handler(request)`, which returns `{status, body, json, headers}` or `{code, error}`. Other URLs are refused (`not_allowed:`) |

**Drive it:**

| Call | Does |
|---|---|
| `s:command(name, args [, invoker])` | Runs a command, returns its reply; an error fails the test |
| `s:try_command(name, args)` | Returns `ok, reply_or_error` |
| `s:emit(event, payload [, source])` | A server event (any name, `session.*` included); `source` is the resource it comes from (`info.source`) |
| `s:advance(ms)` | Moves the clock; due timers fire in order; `msix.http` responses arrive |
| `s:http_flush()`, `s:http_requests()` | Delivers `msix.http` responses now; the requests made so far |
| `s:ui(method, params, session)` | Calls a page method as that player: `{ok = true, result}` or `{ok = false, code, message}` |
| `s:export(name, ...)` | Calls one of the resource's exports |
| `s:cut(name [, nth])` | The time limit at a chosen place: the nth call from now on of a native (`"economy.grant"`) or a dependency's export (`"online.activities.finish"`) does its work, then the script's call ends there (`pcall` does not stop it) |

**Look at the result:**

| Call | Returns |
|---|---|
| `s:messages{name = ..., to = ..., kind = ...}` | What was sent to players: `ui.emit`, `ui.send` and `notify` entries `{kind, to, name, data}` |
| `s:store_get(key)`, `s:store_set(key, value)` | The resource's store |
| `s.logs`, `s.errors`, `s.emitted` | Log lines, script errors, events the resource emitted |
| `test.config`, `test.manifest` | The resource's configuration and manifest |

**Assertions:** `test.eq(actual, expected [, message])` compares tables deeply;
`test.ok(value [, message])`; `test.fails(fn, text)` expects an error containing `text`.

**With a real server, without the game.** `sixm-client` joins as a player without one, and a line `ui {...}` in its commands is a
page call: it goes the same way as your page's and through the same checks, with that player's session.

```text
sixm-client --port 30120 --login synthetic:alice --commands-file calls.txt --duration-ms 8000

pause 2000
ui {"id":1,"method":"acme.taxi.book","params":{"to":"airport"}}
```

(`calls.txt` holds the last two lines.) The answer is printed as `{"event":"result", ...}` and everything the page would be sent
as `{"event":"notice", ...}`. `--login synthetic:<name>` needs `authentication = "synthetic"` in that server's `[gameplay]`: for
a test server on your own PC only.

A script error in an event handler, timer or page method fails the case unless it calls
`s:expect_errors()`. A `test.lua` that registers no cases runs as a plain script (stub `msix`
yourself and `dofile("main.lua")`), which is how the older examples are written.
