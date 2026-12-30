# House builder

**SixM 0.2.47 candidate. Off by default. Not yet seen in the game: test it on your own server before you announce it.**

Players buy a lot and build their own house on it: rooms, walls, a porch, stairs and a second floor, doors, windows, colours and
a garden. The server checks every house, charges for it, keeps it and shows it to everyone near.

## Turn it on

The resource is `online.builder`. `mode = "online"` starts it already, switched off. In
`resources/online.builder/config.toml`:

```toml
enabled = true
```

The server's log then says `builder: ON: 0 lots, $25 a piece, 780 pieces a house`. While it is off it says
`builder: off (enabled = false in its config.toml)`, players get no page of it, and `/build` and `/lot` do not exist.

In another mode, add to `gameplay.toml`:

```toml
[resources]
"start+" = ["online.builder"]

[grants]
"online.builder" = ["economy.read", "economy.admin", "sessions.read", "world.read", "store", "sixm.ui.send", "ui.methods", "ui.events", "commands.register", "timers", "sixm.interact", "sixm.players.status", "sixm.players.permissions"]

[player_commands]
"allowed+" = ["build", "lot"]
```

On an official realm, `online.progression`'s `currency_resources` must list `online.builder`, because it takes and pays back money.

## Make lots

Go to a flat piece of ground, stand in the middle of the lot's front and look at the lot, away from the street. Then:

```text
/lot here 8 8 Bay View
```

This makes a lot 8 cells wide and 8 cells deep. A cell is 3 x 3 metres, so it is 24 x 24 metres. 4 to 16 cells are allowed, 6 to 8 are
a good size. Two lots cannot touch.

| Command | Does |
|---|---|
| `/lot here <w> <h> [label]` | Makes a lot in front of you. It costs `new_lot_price` |
| `/lot list` | Every lot: size, price, place and owner, to copy into `config.toml` |
| `/lot price <id> <dollars>` | Changes the price. 0 makes it free |
| `/lot name <id> <label>` | Changes the name, 32 characters at most |
| `/lot remove <id>` | Takes a lot away. With `force` also one that is owned: the owner gets everything back |

The server's owner may use `/lot`, and any player whose role holds the permission `sixm.builder`. From the console the commands work
without the slash, except `here`, which needs a player to stand somewhere.

Lots made with `/lot` are kept in the server's store. You can also write lots in `config.toml`; then only the file changes them:

```toml
[[lots]]
id = "bay-view"
label = "Bay View"
x = 0.0         # the front left corner, seen from the street
y = 0.0
z = 0.0
heading = 0.0   # where you look when you face the lot
w = 8
h = 8
price = 50000
```

Do not change the place, heading or size of a lot somebody has built on.

## What players do

| Where | What |
|---|---|
| Map | Lots for sale and your own lot |
| E at the lot, or `/build` | The menu: buy, build, doors, friends, sell |
| Build | Six steps: Plan, Walls, Doors and windows, Colours, Details, Outside. Ctrl+Z and Ctrl+Y undo and redo, T is the blueprint, F the roof, R turns |
| Save house | The server checks the house and takes the money |
| Doors open for | Only you, you and friends, or everyone. It counts for outside doors, from outside: nobody is locked in |
| Your plans | Six drawings for any lot. They cost nothing |
| Get code | A code for a drawing. Everyone on this server can load it, for 180 days |

One player builds on a lot at a time. Build mode ends when the owner walks further away than `leave_m`. What was not saved is lost.

A house can be saved when every room has a door, there is a way in, a second floor stands on the first and has stairs, and nothing is
outside the lot. The page says what is missing.

With `online.furniture` running, H furnishes the built house like any other home. Selling the lot pays the furniture back too.

## Money and limits

| Setting | Default | Meaning |
|---|---|---|
| `piece_price` | 25 | Dollars for each piece. Saving charges only the difference to the last save |
| `refund_percent` | 80 | What comes back for pieces taken away, and for the house when the lot is sold |
| `sell_percent` | 60 | What comes back for the lot |
| `payment` | `cash_then_bank` | Or `cash`: cash only |
| `currency` | `USD` | The currency of the server's economy |
| `max_lots` | 1 | Lots for one character |
| `plan_slots` | 6 | Kept drawings for one character, 1 to 6 |
| `max_friends` | 8 | Friends for one lot |
| `default_lock` | `owner` | Who opens the doors of a new house |
| `new_lot_price` | 50000 | The price of a lot made with `/lot here` |
| `send_m` | 220 | Houses are shown to players this near |
| `leave_m` | 80 | Build mode ends this far from the lot |
| `floor_range_m` | 8 | How far a house's floor may be above or below the lot's own height |
| `blips` | true | Lots on the map |

Fixed: 780 pieces and 12 KB for one house, two floors, 120 things in the garden. A two-room house has about 240 pieces and costs about
$6,000. `cell_m` belongs to the game's wall pieces; leave it at 3.0.

A payment is made once, even when the player's connection drops in the middle or the server restarts. When the disk is full, nothing is
charged and nothing changes.

## For scripts

Events, sent by `online.builder` (check `info.source`):

```lua
msix.on("online.builder.room", function(e, info)   -- a player comes to a built house, or leaves it (room is nil)
  if info.source ~= "online.builder" then return end
  -- e.character_id, e.session, e.room = {home = "lot:bay-view", name, owner, inside = {x, y, z}, radius, below, above}
end)
msix.on("online.builder.sold", function(e, info)   -- a lot was sold or removed, its house is gone
  -- e.lot, e.home, e.owner, e.sale (one name for each sale: use it to act only once)
end)
```

Exports, for a resource whose manifest has `[dependencies] "online.builder" = "^1.0"`:

```lua
msix.resources.call("online.builder", "room_of", character_id)   -- the built house a character is at, as above, or nil
msix.resources.call("online.builder", "lots_of", character_id)   -- {{id, label, built, pieces}}
```

A house is one JSON document. `plan.lua` (server) and `ui/builder/plan.js` (page) read, check and count it the same way;
`tests/house-plans.cjs` and `tests/data/house_plans` hold both to it. `node tests/builder_page/serve.cjs` opens the page in an ordinary
browser with a stand-in for the game.

## Known gaps

- The first kit has flat roofs only, and no shutters. Several colours of a drawing look the same in the game; the page shows one card for each look.
- The page is not in F8, Online, Server Pages: E at a lot or `/build` opens it. Players on SixM 0.2.46 or older do see it there while
  the builder is on.
- `tests/builder-e2e.cjs` runs the page's code against a real server with two clients. The camera, the cursor and the drawing need the game.
