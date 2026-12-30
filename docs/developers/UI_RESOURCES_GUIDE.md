# UI pages that talk to your resource

A page is HTML, CSS and JavaScript that SixM shows in the game: a shop, a phone app, a job board, a
menu. Your Lua resource is its server: the page calls **methods** the resource serves, and the
resource sends **events** to the page. This guide builds one with the
[example shop](../../server/examples/example.shop) (`example.shop` and its page `ui/shop`).

```text
 page (in the game)                          server resource (Lua)
 msix.request('example.shop.buy', {...})  -> command example-shop-buy, msix.ui.call()
                                          <- the handler's return value, or msix.ui.error(code, message)
 msix.on('example.shop.purchased', fn)    <- msix.ui.emit{to = session, name = 'example.shop.purchased', data}
```

Rules that never change:
- **Identity comes from the connection.** The resource learns who calls from `msix.ui.call()`
  (`session`, `account_id`, `character_id`, `name`). A page cannot claim to be someone else.
- **Params are untrusted.** Check every field the page sends, as the example does.
- **Every message fits 4096 bytes**, sent whole or refused. Page long lists.

## 1. The page

A page is a folder with a `manifest.json` and an entry HTML file:

```json
{
  "id": "shop",
  "version": "1.0.0",
  "title": "Corner shop",
  "entry": "index.html",
  "permissions": ["app.call:example.shop.*", "app.events:example.shop.*", "ui.focus"],
  "sixm": { "kind": "panel", "width": 460, "height": 420, "hotkey": "F5" }
}
```

- `app.call:example.shop.*` lets the page call the resource's methods, and only those.
- `app.events:example.shop.*` lets it receive the resource's events.
- `sixm.kind`: `panel` (a box that takes the mouse and keyboard while open), `fullscreen`, or
  `hud` (always on screen, never takes input). `hotkey` opens and closes it (F2-F6; the built-in
  interfaces take some keys). See [page key assignment](CLIENT_CONTENT.md#page-hotkeys).

A `panel` is a centred box of fixed size, 980 x 620 without `width` and `height`, so it covers half of a 1080p screen and
little of a 4K one. For a page players use while they stand in the world, use `fullscreen` and draw a small panel in it that
is the same on every screen: size everything in `rem` with `html { font-size: 1.85vh }`, about `24rem` wide, at the left or
right edge, as tall as its content, and leave the bottom left third free for the minimap and the money. The rest of the page
stays transparent. `online.underworld` and `online.city` are made this way.

The HTML loads the UI bridge from the host and its own files. Inline scripts are not allowed:

```html
<script src="/_msix/msix-ui.js"></script>
<script src="shop.js" defer></script>
```

`sixm-server --new-resource <id> --ui` writes a working page to start from.

## 2. Calling the resource

```js
try {
  const r = await msix.request('example.shop.buy', { item: 'water', quantity: 1 });
  showBalance(r.balance);
} catch (e) {
  // e.code: the resource's msix.ui.error code (insufficient_funds, daily_limit, ...), or one of the
  // server's: unknown_method, unavailable, handler_failed, too_large
  showError(e.code);
}
```

## 3. Serving methods in Lua

A method is served by a command of your resource. The command reads the page's call with
`msix.ui.call()`:

```lua
local function buy(call)
  if not call.character_id then return msix.ui.error("no_character", "Choose a character first") end
  local item, quantity = call.params.item, math.tointeger(call.params.quantity or 1)
  if type(item) ~= "string" or not labels[item] then return msix.ui.error("invalid_params", "Unknown item") end
  -- ... charge, give the item ...
  return {total = result.total, balance = result.balance}
end

local function serve(method, command, handler)
  msix.commands.register(command, "UI method " .. method, function() return handler(msix.ui.call()) end)
  msix.ui.register_method({method = method, command = command})
end
serve("example.shop.buy", "example-shop-buy", buy)
```

`call` holds `method`, `params` (the page's table), `session`, `account_id`, `character_id` (when a
character is playing), `name`, `display_name` and `ui` (the page's id). Outside a page call
`msix.ui.call()` raises an error, so nobody can drive the handler from the console or as a player
command. An error in the handler reaches the page as `handler_failed`; the details go to the
server log only.

The resource needs `ui.methods` and `commands.register`, requested and granted.

## 4. Sending events

```lua
msix.ui.emit({to = call.session, name = "example.shop.purchased", data = {item = item, total = result.total}})
msix.ui.emit({to = "all", name = "example.shop.restocked", data = {}})
msix.ui.emit({character_id = id, name = "example.shop.delivery", data = {}})   -- that character's player
```

The page subscribes with `msix.on('example.shop.purchased', (data) => ...)`. Events go to the
player's open pages that have the `app.events` permission for them. `ui = "<page id>"` addresses one
page; the owner allows the page ids a resource may address in `[resource_api.ui]`. Permission
`ui.events`; at most 20 events per second per player (bursts of 40).

## 5. Test the resource side offline

The test harness calls methods as a page would:

```lua
test("buying charges, answers and tells the buyer's page", function(s)
  services(s, {c1 = 1000})                         -- stubs for the shop and economy services
  local r = s:ui("example.shop.buy", {item = "water", quantity = 2}, "s1")
  test.ok(r.ok, r.message)
  test.eq(r.result, {total = 240, balance = 760})
  test.eq(#s:messages({name = "example.shop.purchased", to = "s1"}), 1)
end)

test("refusals reach the page as codes", function(s)
  services(s, {c1 = 100})
  test.eq(s:ui("example.shop.buy", {item = "water"}, "s1").code, "insufficient_funds")
end)
```

## 6. Try it in the game

1. List the page folder in the resource's `resource.toml` under `[client]` with `ui = ["ui/shop"]`.
2. Put the resource in the server's `resources/` folder, grant it and run `resource ensure example.shop`.
3. Join the server. Check the client log for the assigned key, then press it to open the shop.

See [client content](CLIENT_CONTENT.md) for page delivery, permission limits and troubleshooting.

## Methods and events the server already serves

Pages can also call the server's own methods (bank, inventory, characters, chat, player list) with
the matching `app.call` permission. The SDK's `api/ui.json` lists them with their permissions.
