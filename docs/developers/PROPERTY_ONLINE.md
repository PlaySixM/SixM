# Homes, garages and money (SixM Online's property system)

**SixM 0.2.44 candidate.** SixM Online's homes run as five resources covering buying and selling, doors, garages of
cars, furniture, and staff money. They are on in `mode = "online"`. Any other server can turn them on with the block
below and change them from config or Lua.

| Resource | Does |
|---|---|
| `online.homes` | Apartments and houses: doors, inside, guests, which home you start at, surveying points in game |
| `online.property` | The Homes page (`/homes`): listings, buy, sell back (60%), set as home, GPS route |
| `online.garage` | Your garage of personal vehicles: one active car delivered on join or on request, the rest kept |
| `online.furniture` | Furnish your home (H inside it) |
| `online.bank` | Staff money: `/money-give`, `/money-take`, `/money` |

## Turn it on in another mode

`mode = "online"` starts them already. For another mode, add to `gameplay.toml`:

```toml
[resources]
"start+" = ["online.homes", "online.property", "online.garage", "online.bank"]

[grants]
"online.homes" = ["world.read", "timers", "sessions.read", "characters.data", "sixm.online.spawn", "sixm.ui.send", "commands.register", "ui.methods", "instances.read", "instances.manage", "store"]
"online.garage" = ["vehicles.read", "vehicles.manage", "vehicles.admin", "world.read", "instances.read", "sessions.read", "sixm.ui.send", "commands.register", "ui.methods", "timers"]
"online.property" = ["economy.read", "economy.admin", "sessions.read", "store", "sixm.ui.send", "ui.methods", "ui.events", "commands.register", "timers"]
"online.bank" = ["economy.read", "economy.admin", "sessions.read", "sixm.players.status", "sixm.players.permissions", "store", "sixm.ui.send", "commands.register", "ui.methods"]

[player_commands]
"allowed+" = ["home", "home-move", "home-spawn", "home-route", "home-inside", "home-invite", "home-knock", "home-letin",
              "home-leave", "home-kick", "homes", "pv", "pv-register", "pv-request", "pv-release", "pv-list", "pv-select",
              "money-give", "money-take", "money"]
```

`online.bank` is for staff only. Players move their own money between cash and bank with `online.city` (the
City page on F4, the game's cash machines and `/city bank`) or, on a roleplay server, with `/deposit` and `/withdraw` of
`roleplay.core`. A server that starts neither gives money in cash: `/money-give <player> <amount> cash`.

Leave out `online.bank` if your framework has its own staff money. On an official realm, `online.progression`'s
`currency_resources` must list every resource that holds `economy.admin`.

## What players do

The default catalogue offers two free Y Hotel entrances and one paid property. Starlet Motel in Gellhorn
costs $8,500 in game and sells back for $5,100 at the default rate. Browse it in SixM Realty on the
phone or use `/homes`. Buying makes it your home if you can move in at the time of purchase.

To choose where to join, open **F8 → Online → Homes → Settings** or use **/homes → Settings**.
Choose **Marina** for the shared server spawn, **Home entrance** for your current address, or **Inside home**
when the interior is available. The server saves the choice for this character's next join.

To change your home, go outside. Open **Listings**, select a free listing and choose **Move in**.
For a home you bought, choose **My homes → Set as home**. Choosing a new address keeps the marina
preference until you select a home spawn. The two free Y Hotel listings use different doors of the same building.

| Command | Does |
|---|---|
| `/homes` | The Homes page: listings, your homes, buy, sell, set as home |
| `/home`, `/home-spawn`, `/home-inside` | Your home; start at its door or inside it |
| Drive your personal vehicle onto your home's garage point and stop | It is parked; you go inside |
| `/pv-register` | The car you drive joins your garage and becomes your personal vehicle |
| `/pv-list`, `/pv-select <n>`, `/pv-request`, `/pv-release [n]` | Your cars; swap the active one; deliver it; give one up |
| `/city` or F4 | Homes sold by players, businesses, jobs, today's goals, the bank and money to another player |
| `/courier start` | Parcels in your own car, van or bike |
| `/money` | Your cash and bank |
| `/money-give <player\|me> <amount> [cash\|bank] [reason]` | Staff only (owners, or roles with `sixm.money`). `2500`, `$2,500`, `2.5k`, `1m`; at most $10,000,000 a command |

You can also sell a home you bought to another player for your own price: **F4 → Homes → Your homes**. Its furniture goes with it.
The server keeps 5 % and your money waits in the bank if you are away. See SixM Online.

## Money

Homes, cars, races, missions and jobs all use the same account: the server economy's USD `cash` and `bank`
(`msix.economy`). A purchase takes cash first and the rest from the bank (`online.property` `payment =
"cash_then_bank"`; `"cash"` for cash only). Every change is a ledger entry with a unique request key, so a replay
after a crash never pays or charges twice.

The game's own pocket shows at most $20,000. Server money has no such limit; show it on your HUD from
`wallet.changed` ([Game wallet](GAME_WALLET.md)).

## Config

| Resource | Key | Default | |
|---|---|---|---|
| `online.property` | `payment` | `"cash_then_bank"` | or `"cash"` |
| | `resale_percent` | `60` | selling back pays this share of the price paid |
| | `max_owned` | `6` | priced homes one character may own |
| `online.garage` | `base_slots` | `2` | cars anyone may keep |
| | `slots_per_home` | `4` | more for each home owned |
| | `max_cars` | `8` | keep it below `[vehicles] max_per_owner` (10) |
| | `deliver_on_join` / `insure_on_join` | `true` / `true` | the personal vehicle comes on join; a destroyed one is replaced |
| `online.bank` | `staff_roles` | `["owner"]` | operator roles that may give and take |
| | `permission` | `"sixm.money"` | or any role holding it (`server.toml [[roles]]`) |
| | `max_amount` | `10000000` | dollars per command |
| `online.homes` | `[[homes]]` | | each home: door, inside, parking, garage, price, tier. Survey points in game with `/home survey <id> entrance\|inside\|parking\|garage` (config `surveyors`) |

## Add a home to your server

1. In `resources/online.homes/config.toml`, copy a `[[homes]]` block and set a unique `id`, name, area,
   entrance, building, interior and whole-dollar price. Use `price = 0` for free homes. For a paid listing set
   `starter = false` and keep at least one free starter home.
2. Match the `interior` to an `[[interiors]]` entry for the same building. Give a tester access through
   `surveyors`. On the test server, use `/home survey <interior-id> go` to check the room and
   `/home survey <interior-id> inside` at the intended standing point. Check that the player can leave.
   Record the entrance outside with `/home survey <home-id> entrance`. A survey is stored on that server.
   Copy verified points into the deployment config if the production server uses a different store.
3. Check `home-survey list` in the server console. A positive price alone cannot open a withdrawn home,
   a door without an exterior spawn, or an unverified room in a catalogue with measured interiors.
   Leave `try_unmeasured_interiors` off on public servers.
4. In `resources/online.property/config.toml`, add a `[[listings]]` block with `home` matching the ID,
   `type`, `image` and `blurb` to customise the card. The listing uses default artwork if omitted.
5. Reload the resources or restart the server. Check `/homes` under **Listings** and **My homes**.
   The native phone has fixed labels for the eight bundled IDs. Additional custom homes appear in
   `/homes` and require matching client content before the native phone can display them.

## Lua API

Exports (`msix.resources.call(resource, name, ...)`, declare the dependency in `resource.toml`):

| Resource | Export | Returns |
|---|---|---|
| `online.homes` | `home_of(character_id)` | The home and whether the character starts there, or `nil` |
| | `catalogue()` | Every home: id, name, price, tier, points |
| | `holdings(character_id)` | `{current, owned = {{id, paid, at, kept}}, spawn_at_home, spawn_inside, inside, guests}` |
| | `grant(character_id, home_id, paid)` | Gives a home (idempotent). Only resources in `property_resources` |
| | `revoke(character_id, home_id)` | Takes it back; refused while inside. Returns `{paid, kept, moved_to?}` |
| | `pin(character_id, home_id)` | Makes it the character's home (start point) |
| | `settings(character_id, {spawn_at_home?, spawn_inside?})` | Start at the door or inside |
| | `room_of(character_id)` | The home the character is inside now (furniture resources) |
| `online.garage` | `room(character_id)`, `homes(character_id)` | `{cars, capacity}`; the priced homes owned, `{{id, name, garage}}`. Only resources in `grant_resources` |
| | `check(character_id, {model, session?})` | Refuses what `grant` would (unknown model, full garage, not in the world) before money moves |
| | `grant(character_id, {model, look?, key, session?, home?, colour?})` | Adds a bought car to the garage (idempotent on `key`); with `session` delivered beside the player |

Events (`msix.on`):

| Event | When |
|---|---|
| `online.home.moved` | A character's home changed |
| `online.home.entered`, `online.home.left` | Someone went into or out of a home |
| `online.garage.parked` | A personal vehicle was parked in a home's garage |

UI methods for pages and the SixM Menu: `online.garage.get`, `register`, `request`, `release`, `list`, `select`;
`online.property.*` (the Homes page).

## Phone (native app)

The game's phone gets a **SixM** app with two sites. Its screens are authored per release with a fixed table of
slots, so the server answers with ids, numbers and true/false only; the client maps them to slots. `key` is the
phone's request serial (a string or number, at most 64 of `A-Z a-z 0-9 - _ . :`): the same key again returns the
first answer and never moves money twice.

**Military vehicles dealer** (`online.dealer`, started by `mode = "online"`, **off** until its `config.toml` has
`enabled = true`, or `[resource_config."online.dealer"] enabled = true`). While off every method answers
`unavailable`. Payment is cash, then the bank (`payment`); the car joins the character's `online.garage` garage
(its `grant` export, `metadata.look` = the colour's look, `metadata.colour` = the colour slot).

| Method | Params | Answer |
|---|---|---|
| `online.dealer.state` | `{}` | `{enabled, cash, bank, items = {{slot, model, price, air, garage}}, homes = {{id, garage}}, cars, capacity}` |
| `online.dealer.buy` | `{slot, colour, delivery = "now" \| "garage", home?, key}` | `{result = "bought", vehicle_id, delivery, delivered, cash, bank, price, slot, colour}` |

Errors: `insufficient_funds`, `unavailable`, `invalid`, `too_fast`, `too_many` (garage full), `no_garage`, `failed`
(the price was paid back), `no_character`. Everything is checked before money moves (an aircraft never goes to a
garage; `garage` needs one of your priced homes with a garage or parking point). Event to the buyer:
`online.dealer.bought {slot, colour, delivery}`. Release slots: items 0 APC, 1 Rhino, 2 Ridgway, 3 Lazer (air),
4 Valkyrie (air), 5 free; colours 0 Olive Drab, 1 Desert Tan, 2 Matte Black, 3 Gunmetal Grey, 4 Arctic White,
5 Navy Blue. The colours' paint looks are placeholders (empty: the game's own paint) until the paint item hashes
are read in game.

**SixM Realty** runs on the phone when `online.property` is active.

| Method | Params | Answer |
|---|---|---|
| `online.property.phone` | `{}` | `{enabled, browse, cash, bank, cash_only, homes = {{id, price, available, owned, current, for_sale, sale_price, garage_slots, interior_type}}}` in `online.homes` catalogue order |
| `online.property.buy`, `.sell` | `{id, key?}` | As the Homes page; with `key` a repeat gives the first answer |
| `online.property.route` | `{id}` | Sets a GPS route to the home's door |

`enabled` means at least one priced home is for sale. `browse` includes free starters and previously
purchased homes. The phone shows rows with `available` and only offers to buy a home with `for_sale`
that the player does not already own. When `cash_only` is true the phone displays both balances but
excludes bank funds from the purchase. The server checks availability, ownership and funds again at purchase.
`sale_price` applies `resale_percent` to the amount paid, or the listed price for an unowned home.
`garage_slots` counts the extra spaces for a priced home. Keep `phone_garage_slots` equal to
`online.garage` `slots_per_home`. `interior_type` is the home's tier.

## Not done yet

- [untested] Check each priced home's purchase, entry and resale in game before opening it to players.
  Delivery to a home requires a surveyed garage or parking point.
- Other players see a car's saved paint from 0.2.43 (`vehicle.look`, [Vehicles](../VEHICLES.md#paint-and-parts-one-look-per-car-0243)); not yet checked in game.
- An F8 menu row for staff money; the commands work from chat.
