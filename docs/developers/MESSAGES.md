# Texts, replies, routes and pages

How your resource reaches one player: a text with replies, a route on the GPS, an open page.

## A text with replies

`online.messages` keeps a player's texts and shows them on its page (chat `/texts`, or F8 > Online > Server Pages >
Texts). SixM Online starts it. On another server copy `examples/online.messages` into `resources/`, add it to
`[resources] start`, `texts` to `[player_commands] allowed`, and:

```toml
[grants]
"online.messages" = ["sessions.read", "store", "sixm.ui.send", "ui.methods", "ui.events", "commands.register"]
```

Your resource needs no permission and no dependency:

```lua
msix.emit("online.messages.send", {
  session = session,              -- or character_id = "...": it then waits for them if they are offline
  from = "Rico",                  -- up to 32 bytes
  text = "Need a driver tonight?",-- one line, up to 240 bytes
  choices = {"Yes", "Not today"}, -- up to 3, up to 24 bytes each; leave out for a text without replies
  id = "job-7",                   -- yours, a string or a number: comes back with the answer
  expires_s = 600,                -- after this the replies are closed
  place = {x = 10.0, y = 20.0, z = 3.0, name = "Garage"}, -- adds "Set route"
})

msix.on("online.messages.reply", function(e, info)
  if info.source ~= "online.messages" or e.resource ~= msix.resource.id then return end
  if e.id == "job-7" and e.choice == 1 then start_job(e.session) end   -- also e.label, e.character_id, e.thread, e.from
end)
```

- Every resource sees the reply event, so keep both checks: `info.source` is set by the server and cannot be faked.
- One text is answered once. The answer is stored before your resource hears it. Check what the answer is worth
  (money, a free place) when it arrives, not when you send the text.
- Texts of one sender name are one thread; `thread = "..."` groups them differently. A player keeps 10 threads of 8
  texts for 14 days. One resource can send a player 5 texts at once, then one every 3 s; the rest is dropped and logged.
- The limits, which resources may send (`senders`) and every word players see are in its `config.toml`.

## A route on the GPS

```lua
msix.ui.send({session = session, name = "online.player.waypoint", data = {x = 10.0, y = 20.0, z = 3.0, name = "Garage"}})
```

Permission `sixm.ui.send`. It sets the game's own waypoint once; the player can move or clear it. For a goal that stays
on the HUD with its own text use `online.objective` `{text, x, y, z}`; an empty text clears it.

## Places on the map

Send `online.blips` (permission `sixm.ui.send`) and the game shows your places as its own map icons:

```lua
msix.ui.send({session = session, name = "online.blips", data = {layer = "acme_jobs", blips = {
  {id = "depot", kind = "mission", as = "courier", x = -1622.4, y = 437.3, z = 3.4},
  {id = "shop", kind = "business_sale", x = -816.0, y = -242.6, z = 2.9},
}}})
```

- `layer` (up to 32 characters) is yours: sending it again replaces everything in it, `blips = {}` clears it. Use a name
  with your resource in it, so two resources never share one.
- `id` (up to 64 characters) is the place's name inside the layer. The same id with other coordinates moves the icon.
- `kind` gives the icon and the name shown when the cursor rests on it. The names are the game's own texts, so they are in
  the player's language; a text of your own is not possible.
- `as` (0.2.47) is the kind for games that know it. An older game ignores `as` and shows `kind`; it leaves out a kind it does
  not know.

| kind | Name on the map | Where it shows |
|---|---|---|
| `player` | Player | always, on the minimap's edge too |
| `home`, `vehicle` | Apartment, Personal Vehicle | always |
| `race`, `pool`, `golf` | Races, Pool, Mini Golf | always |
| `mission` | Work | always |
| `objective`, `objective_minor`, `race_finish` | the game's own | always |
| `courier`, `taxi` (0.2.47) | Courier, Taxi | always: for where to drive now |
| `home_sale`, `business_sale` (0.2.47) | For Sale | big map; minimap when near |
| `business` (0.2.47) | Investments | big map; minimap when near |
| `supplier`, `dealer`, `pawn`, `yard` (0.2.47) | Stash House, Narcotics, Pawn Shop, Scrapyard | big map; minimap when near |
| `robbery`, `mission_start`, `car_meet` (0.2.47) | Robbery, Work, Car Meet | big map; minimap when near |
| `area_red`, `area_yellow`, `area_green`, `area_blue` (after 0.2.48) | none | an area of that colour; needs `radius` |

**Areas** (after 0.2.48): `radius`, 5 to 5000 metres, draws a circle on the map around the place, with any kind. A radius outside
that is an error. An area says where something is; it does not keep anybody out.

```lua
{id = "zone", kind = "area_red", x = -1622.4, y = 437.3, z = 3.4, radius = 150}
```

A `kind` no game knows is left out on the map; the server's log names it once (`map_kind_unknown`).

Limits: one message holds 4096 bytes, about 50 places; a larger one is not sent at all (the script gets no error, the server's log
says `ui_event_dropped`), so use a second layer. A game shows 256 icons of all layers together (96 before 0.2.47); past that, robberies are left out first. Send
a layer when it changed, not on a timer. What is on the map is known to the player: leave out what they should find.

Players choose what the big map shows with O (or a press of the left stick) while it is open, or in F8 > Online > Map Shows: All,
Online only, Game only, and in F8 also Players, Money, Homes and Activities. There is nothing to do for it: the kind decides.
The switch hides; it does not add. All kinds show on the map list's Online tab, the game's own tabs show only a few of them.

## Open one of your pages

```lua
msix.ui.send({session = session, name = "online.page.open", data = {page = "acme-shop"}})
```

`page` is the `id` of a page the server sent ([CLIENT_CONTENT.md](CLIENT_CONTENT.md)). To show a page as soon as somebody
joins, send this on `session.character_activated`: since 0.2.49 the game waits up to a minute for the page and the world
(older games may drop the request while they are still loading). The player can always close it with Esc. The player can also open every
page from **F8 > Online > Server Pages**, by its `title`, with a keyboard or a controller.
A page opened in answer to a press-E prompt ([INTERACT.md](INTERACT.md)) belongs to that place: it closes by itself when the player
is more than 30 m away from where they pressed.
