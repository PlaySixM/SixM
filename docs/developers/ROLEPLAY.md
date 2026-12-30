# Roleplay

`mode = "roleplay"` makes a roleplay server from the gameplay services (characters, money,
inventory, shops, properties) and three small resources you can read, change or replace:
`roleplay.core`, `roleplay.chat` and `roleplay.jobs` (in `server/examples`). Races, activities and
car spawning are not part of it. SixM 0.2.38.

## What players get

| Command | Does | Resource |
|---|---|---|
| (at join) | Create your first character or choose an existing one (up to 3). Press F2 to reopen the page | `gameplay.characters` |
| `/money` | Cash and bank | `roleplay.core` |
| `/pay <player> <amount>` | A bank transfer, by character name or id (`/pay Bo Diddley 25`) | `roleplay.core` |
| `/deposit <amount>`, `/withdraw <amount>` | Between cash and bank | `roleplay.core` |
| `/id` | Your id, for others to `/pay` you | `roleplay.core` |
| `/use <item>` | Uses an item from your inventory (resources handle it) | `roleplay.core` |
| plain chat | In character, heard within 20 m: "Ada Lovelace says: ..." | `roleplay.chat` |
| `/me`, `/do` | Actions and descriptions, within 20 m | `roleplay.chat` |
| `/ooc`, `/looc` | Out of character: everyone, or within 20 m; shows the account name and staff role | `roleplay.chat` |
| `/whisper`, `/shout` | 3 m and 50 m | `roleplay.chat` |
| `/job`, `/jobs` | Your job and grade; every job, grade and salary | `roleplay.jobs` |
| `/duty` | On or off duty; salary to the bank every 10 minutes on duty | `roleplay.jobs` |
| `/hire <player> <job> [grade]`, `/promote <player> <grade>`, `/fire <player>` | For a job's bosses and server staff | `roleplay.jobs` |
| `/buy`, `/inventory`, `/wear` | The general store and your items | `gameplay.shops` |
| `/apartments`, `/apartment-buy`, ... | Properties | `gameplay.apartments` |
| `/players`, the Z list | Who is on the server | `online.chat` |

New characters start with $500.00 cash and $2,500.00 in the bank, once. The HUD shows vitals,
cash, bank and job, needs, voice and location; the bank, inventory and character pages are on.
The mode also asks every game to show name tags only to staff, within 15 m
([client options](SERVER_MODES.md#client-options-client)). The game's wanted level and police are on.
If your players are the police, put this in `gameplay.toml`:

```toml
[client.world]
wanted_level = false
police_dispatch = false
```

## Roles and permissions

- **Staff** are server operators (`operator set <account> admin`, [operators](../hosting/OPERATORS.md)):
  owner, admin, developer, moderator, viewer, with the in-game commands `/kick`, `/ban`, `/mute`,
  `/announce` and the rest. Their role shows in OOC chat and the player list.
- **Job grades** come from `roleplay.jobs`: a grade with `boss = true` manages its job. Owners and
  admins (`staff_roles`) manage every job.
- **Custom permissions** go in `server.toml` roles. For example, a "hr" role that may hire for
  every job:

  ```toml
  [[roles]]
  name = "hr"
  permissions = ["roleplay.jobs.manage"]
  ```

  Resources check them with `msix.players.allowed{session, permission}`.

## Change it

In `gameplay.toml`:

```toml
mode = "roleplay"

[resource_config."roleplay.core"]
starting_cash = 100000           # cents: 1,000.00
starting_bank = 0

[resource_config."roleplay.chat".extra_channels.radio]   # /radio for everyone
range_m = 0
format = "[Radio] {name}: {text}"
color = "green"                  # white, grey, yellow, blue, red, green, orange, pink, purple, cyan

[player_commands]
"allowed+" = ["radio"]

[resource_config."roleplay.jobs"]
pay_interval_s = 900
jobs = [
  {id = "police", label = "Police", grades = [{name = "Officer", salary = 45000}, {name = "Chief", salary = 70000, boss = true}]},
  {id = "news", label = "Weazel News", grades = [{name = "Reporter", salary = 30000, boss = true}]},
]

[[vitals.spawn_points]]
name = "spawn.city"
x = 120.0
y = -340.0
z = 12.0
heading = 90.0
join = true   # players without a home join here too, not at the marina
```

`resource_config` replaces a resource's top-level keys: `jobs = [...]` replaces every job. To keep
the roleplay mode but swap a part, remove it and add yours:

```toml
[resources]
"start-" = ["roleplay.jobs"]
"start+" = ["acme.jobs"]
```

Good to know (from 0.2.46):

- Salaries are new money: nobody pays them, so high salaries mean prices rise. After 0.2.48 `salaries_from_account = true` takes
  them from the job's own account instead ([Work for the jobs](#work-for-the-jobs-after-0248)). Grades count from 1.
- A shift survives a server restart: a player who returns within `duty_resume_s` (30 minutes) is
  still on duty. Leaving the server ends the shift.
- Characters from a server that ran another mode before get the starting money once, on top of what
  they have. `[resource_config."roleplay.core"] starting_money_with_balance = false` leaves out
  characters that already have money.
- `online.bank` can run next to `roleplay.core`. `/money` belongs to the one that starts first.

## Character selection on join

With the 0.2.45 server and client, the stock Roleplay mode opens the creator for an empty account and the picker for returning players. It uses the Online HUD and the marina spawn by default. Change where players join with a `[[vitals.spawn_points]]` that has `join = true`, as above (from 0.2.46; older servers used the points for respawns only). Existing characters stay in the database.

To use the picker on 0.2.44, keep `character` in the UI resources and set both `auto_create` and `auto_select` to `false` under `[resource_config."gameplay.characters"]`. Press F2 when joining. If you have removed the page and have no custom selector, use `true` for both instead.

## Character names

After 0.2.48 a character may have a name in the player's own alphabet: Latin with any accents, Greek, Cyrillic, Armenian,
Hebrew, Arabic, Hindi, Thai, Georgian, Korean, Chinese or Japanese. A new name has 2 to 24 letters (16 in Chinese or Japanese),
spaces, `-`, `'` and `.`, all of **one** alphabet, and nothing invisible. A name that looks like one in use is taken: `Атом` in
Cyrillic and `Atom`, `José` and `Jose`, `Ian` and `lan`. Characters that exist keep their names.

```toml
[gameplay]
character_names = "latin"   # "any" without it: this server's players read one alphabet
```

A resource that makes characters itself (`msix.session.create_character`) asks first:
`msix.characters.check_name{name}` returns `{ok, code?, message?}`, `code` being `invalid_name` or `name_taken`.

## Handling a death in your own resource

Keep the roleplay defaults for the online HUD and combat. If you remove
`gameplay.lifecycle` and set `[vitals] runtime_respawn = false`, your resource
must decide when to respawn a character. In 0.2.44, a client and server with
player states enabled can also report a death from the game, such as a fatal fall.
This requires runtime admission and an active character.

The server checks the player's own transition to dead and waits 400 ms for
combat attribution. If the character is still alive on the server, the normal
vitals service records the death with cause `game`. Listen for
`gameplay.player.died` and `gameplay.player.vitals_changed`. A fall, ragdoll,
downed pose, loading screen or repeated dead pose alone cannot trigger the report.
The source is the player's own client. Do not award another player a kill or a
reward based on this report. Set `observe_native_deaths = false` under
`[vitals]` if your resource handles deaths entirely on the server.

Use a server respawn to restore movement. With combat enabled,
`[combat] respawn_fallback_s` is the safety timeout if no resource respawns the
character. A value of 660 lets the character stay dead for about 11 minutes.

### Opt in to downed players in 0.2.44

The default `on_death = "respawn"` keeps the existing lifecycle. For a medic
resource, merge the following into the roleplay server's existing tables.
Keep runtime readiness, spawn targets and player states enabled. The server
rejects incompatible clients in downed mode.

```toml
[resources]
"start-" = ["gameplay.lifecycle"]
"start+" = ["roleplay.downed"]

[grants]
"roleplay.downed" = ["vitals.read", "vitals.manage", "timers"]

[ui]
profile = "online"

[vitals]
on_death = "downed"
runtime_respawn = false
observe_native_deaths = true

[combat]
enabled = true
respawn_fallback_s = 660
```

Copy [the example](../../server/examples/roleplay.downed) into the server's
`resources` directory. Keep a named `[[vitals.spawn_points]]` entry called
`spawn.default` or change the example to use your own name. It demonstrates
both recovery paths after eight seconds. Replace that policy with your medic
checks before opening the server. Remove any other automatic respawn script.

The character remains dead in `msix.players.vitals` during the hold. The server
blocks movement and combat, releases the seat, and sends a downed pose to nearby
players. Rejoining preserves the dead state. The server remembers the spot
while the process runs. The fallback timer runs while the character is online.
An in-place revive keeps the current activation and emits
`gameplay.player.respawned` with `revived = true`. A full respawn requests a
new placement near the chosen point, subject to spawn clearance.

```lua
msix.on("gameplay.player.downed", function(e)
  -- Save e.character_id and e.deaths for the medic's server-side decision.
  msix.log.info("Downed", e.character_id, e.cause)
end)

-- After checking the medic, distance and current death number, choose one.
local function revive(patient)
  return msix.players.revive({character_id = patient, health = 50})
end
local function hospital(patient)
  return msix.players.respawn({character_id = patient, spawn_point = "spawn.default"})
end
```

`players.revive` needs `vitals.manage`, an admitted downed patient and integer
health from 1 through `max_health`. For a credited player hit, `cause` is
`player` and `damage_cause` carries the original hit type. Treat local
`fall`, `vehicle`, `npc`, `drowning`, `fire` and unknown `game` causes as
hints. They do not establish who inflicted damage. The ordinary death and
vitals events still fire. An unsupported HUD profile fails startup when
downed mode or explicit native death observation is requested.

**[untested]** The game module requests nonlethal injuries, blocks movement
and firing during the hold, and uses the native knockout task on foot.
An instantaneous death can still reach Wasted or a story respawn. Check falls,
vehicle impacts, drowning and lethal player hits with two clients before relying
on the feature. Validate the remote pose, reconnect, revive and timeout too.

## Work for the jobs (after 0.2.48)

`roleplay.work` gives the four stock jobs something to do. It is not on by itself: copy
[roleplay.work](../../server/examples/roleplay.work) into the server's `resources` folder and add these lines. Its
permissions are in the roleplay mode already.

```toml
[resources]
"start+" = ["roleplay.work"]

[player_commands]
"allowed+" = ["handsup", "cuff", "uncuff", "arrest", "release", "fine", "bill", "paybill", "refuse", "job-account",
              "revive", "fix", "meter"]
```

| Who, on duty | Command | Does |
|---|---|---|
| Police | `/cuff <player>`, `/uncuff <player>` | Handcuffs: no weapons, no driving. They open by themselves after `max_cuff_min` (15) minutes |
| Police | `/fine <player> <amount> [reason]` | From the player's bank to the police's account, at most `max_fine` ($1,000), one a minute per player |
| Police | `/arrest <player> <minutes>`, `/release <player>` | To the cells, for up to `max_jail_min` (10) minutes of being on the server. Needs a place for the cells, below |
| Paramedics | `/revive [player]` | Helps an injured player beside them up. Needs downed players (`on_death = "downed"`, above) |
| Mechanics | `/fix` | Repairs the car beside them |
| Taxi | `/meter <player>`, then `/meter` | The meter runs while the player sits in the taxi; the second one sends the bill (`fare_base`, `fare_per_km`) |
| Paramedics, mechanics, taxi | `/bill <player> <amount> [reason]` | The player pays with `/paybill` or not (`/refuse`) |
| A job's boss | `/job-account`, `/job-account pay <player> <amount>` | The job's money: see it, pay somebody from it |
| Everybody | `/handsup` | Hands up, and down again |

The server checks job, duty, distance (`reach_m`, 4 m) and instance. No money is made: it comes from the other player or from
the job's account. Handcuffs, hands up and weapons need a game after 0.2.48 ([Weapons and control](WEAPONS_AND_CONTROL.md)).

```toml
[resource_config."roleplay.work"]
jail = {x = 100.0, y = 200.0, z = 12.0, heading = 0.0, radius_m = 20}   # your cells
release = {x = 130.0, y = 200.0, z = 12.0, heading = 90.0}              # and the way out
police = ["police", "sheriff"]                                          # job ids of roleplay.jobs; also medics, mechanics, drivers

[resource_config."roleplay.jobs"]
salaries_from_account = true    # salaries come from the job's account, not from nowhere; an empty one pays nothing
```

With downed players, run `roleplay.work` instead of `roleplay.downed`: paramedics on duty are told who is injured and see them on
the map. Without help the player goes to the hospital (`hospital`, a spawn point's name) after `bleedout_s` (300), and after
`alone_s` (10) when no paramedic is on duty. Keep `[combat] respawn_fallback_s` above `bleedout_s`.

A job's account belongs to the economy as owner `{kind = "job", id = "police"}`: other resources can pay into it with
`msix.economy.transfer{from_character, to_owner = {kind = "job", id = "police"}, ...}`.

## A radio for the jobs (after 0.2.48)

`roleplay.radio` gives every job a radio channel: on duty, a player hears colleagues wherever they are and talks to them with the
radio key (comma, F8 > Settings > Voice). It is not on by itself: copy [roleplay.radio](../../server/examples/roleplay.radio) into
the server's `resources` folder and add the line; its permissions are in the roleplay mode already. The server's voice chat must be
on (`--voice 1`). A player with a game up to 0.2.48 has no radio. **[untested]** Not yet heard in the game.

```toml
[resources]
"start+" = ["roleplay.radio"]     # with roleplay.work: ["roleplay.work", "roleplay.radio"]

[resource_config."roleplay.radio"]
silent = ["taxi"]                                  # jobs without a radio
channels = {police = "emergency", ems = "emergency"}   # jobs that share one; every other job has its own
```

Your own channels and calls: [Radio channels and calls](VOICE_CHANNELS.md).

## Build on it

| Hook | Use |
|---|---|
| Event `roleplay.item.use {session, character_id, item_id, def_id}` | `/use` raised it: handle the items you know, then `msix.resources.call("roleplay.core", "consume", character_id, item_id, 1)` |
| Event `roleplay.jobs.duty {character_id, session, job, on_duty}` | Someone went on or off duty (radios, dispatch, uniforms) |
| Event `roleplay.jobs.changed {character_id, job, grade}` | Hired, promoted or fired |
| Export `roleplay.core.find_player(query)` | `{session, character_id, name}` by name or id |
| Export `roleplay.core.money(character_id)` | `{cash, bank}` |
| Export `roleplay.core.format_money(cents)` | `"$1,234.50"` |
| Export `roleplay.jobs.job_of(character_id)` | `{job, label, grade, grade_name, boss, on_duty}` |
| Export `roleplay.jobs.on_duty(job)` | Who is on duty for a job (`nil`: every job) |

Declare the dependency (`[dependencies] "roleplay.core" = "^1.0"`) to call its exports. Each
roleplay resource has a `test.lua` with examples of driving it in tests.
