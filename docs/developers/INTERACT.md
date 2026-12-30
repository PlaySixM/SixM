# msix.interact: the press-E prompt (0.2.46)

Permission `sixm.interact`. A resource shows a player a prompt at a person, a place or an
object; the game draws the nearest one the player faces and the server tells the resource when its key is pressed.

```lua
local ok = msix.interact.show({session = s, id = "uw:lockup", entity = npc, radius = 2.2,
                               title = "Supplier", options = {{id = "buy", label = "Buy  $450"}, {id = "talk", label = "Talk"}}})
msix.interact.hide({session = s, id = "uw:lockup"})      -- true when it was shown; id left out: all of yours for s
msix.interact.supported({session = s})                    -- true: that player's client draws prompts
msix.on("interact.used", function(e, info)
  if info.source ~= "host" then return end                -- only the server says who pressed
  if e.resource ~= msix.resource.id then return end       -- every resource hears it
  -- e.session, e.id, e.option, e.resource
end)
msix.interact.react({session = s, entity = npc, kind = "greet"})   -- greet nod refuse handover bye
```

## show
Returns `true`; `false` (no error) when that player's client is too old or the player is not in the world. Then use your
fallback (command, page, notice). Wrong arguments are an error, as everywhere.

| Field | |
|---|---|
| `id` | 1-64 of `a-z A-Z 0-9 _ . : -`; yours alone (another resource may use the same) |
| `options` | 1-4 of `{id, label, key?}`; label at most 40 bytes. Keys in order: **E, G, B, M**; pad: D-pad right, left, up, down |
| `key` of an option | `"E"`, `"G"`, `"B"` or `"M"`: always this key, whichever other options are there. No two the same; options without one take the free keys in order |
| `title` | optional, at most 40 bytes |
| target | exactly one of: `entity` = a shared NPC (`npcs.near`, `npcs.list`), `player` = another player's session, `x, y, z`, or `models` (below) |
| `radius` | 0.5-60 m, default 2.2 (at most 10 for `entity`, `player` and `models`) |
| `height` | how far above or below still counts, 0.5-20 m, default 2.5 |
| `vehicle` | `false` (default): on foot only. `true`: on foot and in a vehicle, driver and passengers. `"only"`: only in one |

- The same `id` again replaces title, options, target and radius in place, without a flicker. An unchanged one is not sent.
- At most 16 prompts per player over all resources (error `limit`).
- Several near you: the client shows **one**, the nearest you face. Leaving it needs a clear winner, so it does not jump.
- Options that come and go: give every option its `key`, or the others move and a player who learned "G" presses something else.
- Nothing shows and no key counts while a page, the F8 menu, chat, phone or pause menu is open, while aiming, dead, down, in the creator,
  on a dark screen (a fade, a teleport) or before the player is placed.
- At a person: none while they fight, shoot, flee, fall, are down, getting up, dead or away from their post, nor while the player
  fights, aims or shoots; back after 3 calm seconds. Whom the player hurt on foot deals with that player again after a minute.
  Nothing to do for you: the game module does it, `show` stays as it is.
- A door, pool table or furniture prompt of the game module wins over yours when both meet.
- Gone by themselves: the player leaves or changes character, the NPC or the other player is gone, your resource stops.

### models (cash machines and the like)
`models = {"prop_am_atm_fleeca_01a", ...}`, at most 8: the client looks for the nearest such object. The server has no
position to check, so `e.unchecked = true`: fit for opening a bank, never for giving something. Not seen in the game yet.

## interact.used
Sent by the server only, after it checked: the prompt is still shown to that player, the option exists, the player is within
the radius (3 m of slack on foot, 12 m in a vehicle), the NPC or player is still there, at most 5 presses a second. A press that fails is
dropped without a message. `e.resource` says whose prompt it was. Check your own rules (money, stock) again as always.

`info.source` is `"host"` for the real one. A resource's own `msix.emit("interact.used")` has that resource's id: ignore those.

## react
Everyone within 40 m sees it; works for shared pedestrians and site NPCs. Returns `false` when there is no such NPC.

| kind | What happens |
|---|---|
| `greet` | stops, turns to the player, nods, a greeting |
| `nod` | stops, turns, nods; no line |
| `refuse` | turns, an annoyed line |
| `handover` | the player reaches out with the right arm, the person turns and does the same a moment later, "thanks" |
| `bye` | a goodbye, then goes on walking |

Who a person faces needs nothing from you. Once somebody pressed a key at their prompt or you called `react`, they turn to that player on
every press, when the player comes back to the prompt, and when the player walks round them (more than 60 degrees off, at most every 2 s), also while
a page is open over the prompt. With several players: the one who pressed last, as long as they stand there. `bye` ends it.

The person stands while that player is at the prompt and 8 s longer, then walks on. The arms are never waited for: none on somebody
in a vehicle, aiming, swimming, down or busy. They are seen by that player, and the person's only when that player's game runs the person;
other players see the turn and hear the line. No parcel is carried. No cash sound: its name is not known. Speech is the game's own voice line where the game accepts it, else silent.

## The key of a page
`msix.interact.page_key({session = s, page = "city"})` is the key that opens that page on this player's PC (`"F4"`), nil when
the page has none or the client is older. The client reports it a second or two after the page arrived.

## Older clients and servers
A client before this version is never asked: `show` answers `false`. A server before it has no `msix.interact`, so a resource
that must run there checks `msix.interact` first. In tests (`--test-resource`) stub it: `s:stub("interact.show", fn, "sixm.interact")`.

## How it works
`server/interact.hpp` keeps the prompts and checks each press; `interactCapability` (`protocol/codec.hpp`) says a client draws them;
`client/interact_link.hpp` hands them to the game module; `adapters/larp/interact_host.inl` picks, draws and reports.
`ViceHook.log` says `SixM interact: key pressed at prompt ...` and `SixM interact: react ...`; the server's log says
`interact_not_taken` with the reason when a press did not count.
