# Send your pages to players

A resource can ship its own in-game pages (a shop, a phone app, a job board) and the server sends
them to every player who joins. Players install nothing. This is the SixM counterpart of FiveM
streaming a resource's NUI files. It covers pages and the files they use, never game assets.

## Declare the pages

Put each page in a folder inside the resource and list the folders in `resource.toml`:

```toml
[resource]
id = "acme.shop"
version = "1.0.0"
scripts = ["main.lua"]
permissions = ["ui.methods", "ui.events"]

[client]
ui = ["ui/shop"]          # up to 4 page folders
```

Each folder is a UI page as described in the [UI guide](UI_RESOURCES_GUIDE.md): a `manifest.json`
and the files it uses.

```json
{
  "id": "acme-shop",
  "version": "1.0.0",
  "title": "Shop",
  "entry": "index.html",
  "permissions": ["app.call:acme.shop.*", "app.events:acme.shop.*", "ui.focus"],
  "sixm": { "kind": "panel", "hotkey": "F5" }
}
```

That's all. Start the server and it prints `{"event":"content","pages":1,"bytes":...}`.

## Scripts and methods

Two mistakes leave a page drawn on screen but dead: clicks and keys seem to go nowhere and nothing
reaches your Lua. The server still sends such a page and prints a `content_warning` line for each
(`sixm-server --check-resources` lists them as warnings); the player's client log says it too.

- **No inline code.** The page runs under the Content-Security-Policy `script-src 'self'`: a
  `<script>` without `src`, or an `onclick="..."` attribute, never runs. Put your code in a `.js`
  file in the page folder and load it with `<script src="shop.js"></script>`. Inline `<style>` is fine.
- **Declare every method in `api.json`.** The page's UI host only lets `msix.request` call methods
  listed in the page folder's `api.json`; any other call fails inside the page before it reaches the
  game. Each method's `permission` names the method itself (no `*`):

```json
{ "methods": { "acme.shop.buy": {
  "permission": "app.call:acme.shop.buy",
  "params": {
    "type": "object",
    "properties": { "item": { "type": "string" } },
    "required": ["item"],
    "additionalProperties": false
  }
} } }
```

Declare a `params` schema whenever the page sends fields. Without it, the UI host accepts
only an empty object or null and rejects other input before Lua runs. For a method that
also reads settings with `{}`, leave the update fields optional. The server still checks
permissions, ownership and values. Register the same method name with `msix.ui.register_method`.

```html
<!-- index.html -->
<script src="/_msix/msix-ui.js"></script>
<button id="buy">Buy</button>
<script src="shop.js"></script>
```

```js
// shop.js
document.getElementById('buy').addEventListener('click', async () => {
  const r = await msix.request('acme.shop.buy', { item: 'water' });
});
```

## What happens when a player joins

1. After login, the server sends a short list of its pages: id, resource, version and a digest.
2. The player's client downloads what it does not have. Files are addressed by SHA-256, so a page
   that did not change since the last visit, or that another server also sends, downloads nothing.
3. Every file is checked against its hash. A page is shown only once all its files have passed.
   One file that does not match and the page is left out, with the reason in the client's log.
4. The page runs in its own sandbox: a UI host and Windows AppContainer of its own (never SixM's
   menus or HUD), which may read only that page's folder. No network, no other files, and only the
   permissions below. The player's client checks the permissions again before showing the page.
5. The player opens it with its `sixm.hotkey` (ask for F3 or F4; F2, F5 and F6 also work; a key another interface already uses is not
   given), or sees it at once if it is a `hud`. Your server's `[ui]` profile does not hide it: the
   server sent it, so it is on.

When you restart a resource (or hot reload saves a file), players already in the server get the
new page list and download only the files that changed.

## Rules

The server checks these at start and `sixm-server --check-resources` reports them with the file
name. A resource whose pages break a rule still runs; only its pages are not sent.

| Rule | Limit |
|---|---|
| Pages per resource | 4 |
| Pages per server | 16 |
| Size of one resource's pages together | 4 MiB |
| Size of all pages on the server | 32 MiB |
| Files per page | 512 |
| File types | `.html .htm .css .js .mjs .json .map .png .jpg .jpeg .gif .webp .svg .ico .woff .woff2 .ttf .otf .mp3 .ogg .wav .webm .mp4 .txt` |
| File and folder names | letters, digits, `. _ -`; no hidden names (starting with `.`); at most 8 folders deep; no links |
| Page id (`manifest.json` `id`) | 1-40 of `a-z 0-9 -`; not one of SixM's own (`hud`, `menus`, `notifications`, `character`, `bank`, `inventory`, `online`, `freeroam`, `creator`, `launcher`, `sixm`); unique on the server |
| Permissions | only `app.call:<resource>.*`, `app.events:<resource>.*` (with your resource id) and `ui.focus` |
| `sixm.domain` | not `menus` or `hud`: a server's page never shares a sandbox with SixM's interface |

The permission rule means a server's page can call its own resource's methods and receive its
events, and nothing else. It can't move a player's money through the bank page's methods, for
example; your Lua code decides what the page may do.

## Page hotkeys

Request F2 through F6. Enabled built-in pages keep priority. For example, a page requesting F5
gets F5 if the HUD is disabled. With the HUD enabled it gets the first available key from F3,
F4, F2, F5 and F6, after explicit requests. Check the latest client log line for the actual key
when the server profile changes. If all five are occupied, the next two pages get End and Delete (0.2.49 clients; not seen in the
game yet; both close with Escape, as End and Delete edit text while a page is open). Any further page has no key: open it with a
resource action, or from **F8 > Online > Server Pages**.
F7 to F12 are never given to a page: the game ports and the SixM Menu use them (F8 menu, F10 port settings, F11 Noclip).
A page that asks for one gets a free key from F2 to F6 instead.
After 0.2.48 the server says so at start and in `--check-resources`.

Never write a fixed key in a text: ask for the one this player has.

- In Lua: `msix.interact.page_key({session = s, page = "city"})` (permission `sixm.interact`), nil when it is not known.
- In the page: call a method of your resource that returns it. The game also answers `sixm.page.key`, but the UI host passes on
  only methods it knows, and that one is not in its list yet: a page that asks gets `unknown_method`.

Omit the hotkey to open the page only through an explicit action.

On a controller, **RB + D-pad Down** opens your page with the lowest F-key. Hold RB, then press Down. It does
nothing while a page or the F8 menu is open. Every page a player can open, with or without a hotkey, is listed by its
manifest `title` in **F8 > Online > Server Pages** (RB + D-pad Left opens F8), so a server with several pages needs no
menu page of its own. A page with `kind = "hud"` is not listed.

A page that makes sense only in one place, such as the house builder at a lot, leaves itself out of that list with
`"listed": false` in the manifest's `sixm` table. Your resource still opens it with `online.page.open`. Players on SixM 0.2.46
or older see it in the list all the same.

A resource with a switch of its own can keep its pages back while it is off:

```toml
[client]
ui = ["ui/shop"]
ui_if = "enabled"   # sent only while enabled = true in config.toml (or in the server's [resource_config])
```

On compact keyboards, hold **Ctrl + Shift** during gameplay and press the number that
matches the assigned page key. Use **0** for F10, **-** for F11 and **=** for F12 on
a US layout. **1** acts as Page Up and **8** opens the default SixM menu. Close an
open page with Escape before using another shortcut. This works with existing page
manifests. Use the assigned key if SixM resolved a conflict.

## Players' side

Downloaded files are kept by hash in the client's content cache (`--content-cache <folder>`), with
each page laid out under `pages/<digest>/<id>/`. The launcher keeps it in its profile
(`%LOCALAPPDATA%\SixM\Launcher\content`). Deleting the cache is always safe: pages download again on the next
join. A page whose folder Windows does not let its UI host read is laid out anew beside it (`<digest>-new`), or in
`%TEMP%\SixM\pages`. If neither works, or the page cannot open for another reason, the player reads SIXM-UI-1003.

The client's log says what happened to each page: `server page acme-shop (acme.shop) -> page-acme-shop,
F5 opens it` when it is ready, or `server page ... refused: <reason>` (for example a page id that an
installed interface already uses, such as `dealership`, or a permission outside your resource).

## How it works (protocol)

A client that can store pages says so when it connects (`contentCapability`). After login the
server sends the `content.index` event:

```json
{"t":"event","name":"content.index","script":false,"data":{"pages":[
  {"id":"acme-shop","resource":"acme.shop","version":"1.0.0","digest":"<sha256>","files":4,"bytes":200213}]}}
```

The digest is the SHA-256 of the page's file list, `{"id":...,"version":...,"files":[[path, sha256,
size], ...]}`, which the client fetches like any file. Two records carry files:

| Record | From | Fields |
|---|---|---|
| `fetch` | client | session, request, offset, SHA-256 (64 hex digits) |
| `blob` | server | session, request, status (0 ok, 1 not found, 2 busy, 3 bad offset), total size, offset, up to 60000 bytes |

A client keeps at most 4 requests open. The server answers at most 64 requests and 16 MiB a
second per player; past that it answers "busy" and the client waits 250 ms. Past 256 requests in
a second, it closes the connection. A client or server without the capability never sees these
records, so older clients join exactly as before.

## Not yet

- Client-side Lua scripts (`[client] scripts`): refused with a message for now.
- Game assets: never sent as game files. Sounds, textures and models go through [stream content](STREAM_CONTENT.md),
  where each player's SixM builds the game files itself.


Players need a SixM release whose UI host knows `--content-root` (MSix runtime f45a712) and whose
launcher passes the content cache to the game client. Older games don't ask for the page list and
join exactly as before. Tests: `tests/client-content.py` (download) and `tests/client-ui-pages.py`
(the in-game UI takes the page and the UI host reads it from the cache).
