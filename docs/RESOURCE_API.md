# Resource API: UI methods, UI events and storage

Server-side Lua functions for community resources. Phones, businesses, jobs, custom menus, shops, garages and so on all use the same three building blocks; nothing here is specific to one kind of resource.

| Building block | Functions | Permission |
|---|---|---|
| Serve requests from your pages | `msix.ui.register_method`, `msix.ui.unregister_method`, `msix.ui.error` | `ui.methods` |
| Push events to players' pages | `msix.ui.emit` | `ui.events` |
| Keep data between restarts | `msix.store.get`, `set`, `set_many`, `delete`, `delete_many`, `incr`, `keys` | `store` |
| Send lists that may be empty | `msix.json.array` | none |
| Call external backends over HTTPS | `msix.http.request`, `result`, `poll`, `cancel`, `allowed` ([HTTP_API.md](HTTP_API.md)) | `http.request` |

- **Where it runs.** The gameplay-enabled SixM dedicated server (`SIXM_WITH_GAMEPLAY`), Windows and Linux.
- **Requirements.** Any MSix scripting 0.2. UI methods are served by a resource command on every version, and by an export from 0.2.1 (`ResourceManager::call_export`). `msix.json.array` needs 0.2.2. See "Scripting versions" below.
- **Code.** [server/resource_api.hpp](../server/resource_api.hpp) and [server/resource_api.cpp](../server/resource_api.cpp).
- **Machine-readable contract.** [resource-api.json](resource-api.json): every function with its arguments, results and errors.
- **Page side.** Folders, manifests and `msix.request` are in [UI_RESOURCES.md](UI_RESOURCES.md) (the client runtime). Size limits and paging of the built-in methods are in [UI_PAGES.md](UI_PAGES.md).

**Rules that apply everywhere**
- **Identity.** It always comes from the player's connection. A page cannot claim to be someone else.
- **Names.** A resource uses names under its own id (`acme.taxi.*`) plus what the operator grants. The server's own names (`bank.*`, `wallet.*` and the others listed under "Names") can never be used.
- **Sizes.** Every reply and event is one message of at most 4096 bytes, sent whole or refused.
- **Isolation.** Each resource's store is its own. No resource can read another's.

---

## 1. Quick start

**What the resource needs.** A taxi resource that pages can call and that tells players when their ride arrives needs:
- the permissions it requests, in its `resource.toml`;
- the operator's grants, in `gameplay.toml`.

```toml
# resources/acme.taxi/resource.toml
[resource]
id = "acme.taxi"
name = "Taxi"
version = "1.0.0"
scripts = ["main.lua"]
permissions = ["ui.methods", "ui.events", "store", "commands.register"]
```

```toml
# gameplay.toml (the server operator)
[grants]
"acme.taxi" = ["ui.methods", "ui.events", "store", "commands.register"]

# Optional: names outside "acme.taxi.*", and the UI ids this resource may address.
[resource_api.namespaces]
"acme.taxi" = ["taxi.*", "phone.notify"]
[resource_api.ui]
"acme.taxi" = ["taxi", "phone"]
```

```lua
-- resources/acme.taxi/main.lua

-- 1. A method: a handler, served by a command of this resource (works on every server).
local function book(call)
  if not call.character_id then
    return msix.ui.error("no_character", "Choose a character first")
  end
  local where = call.params.where
  if type(where) ~= "string" or #where == 0 or #where > 64 then
    return msix.ui.error("invalid_params", "Where to?")
  end
  local id = msix.store.incr("next_ride")                      -- atomic counter
  msix.store.set("ride:" .. id, {character_id = call.character_id, where = where}, {ttl_s = 3600})
  -- 2. An event for this player's "taxi" page only.
  msix.ui.emit({to = call.session, ui = "taxi", name = "taxi.booked", data = {ride = id, where = where}})
  return {ride = id}
end
msix.commands.register("acme-taxi-book", "UI method taxi.book", function() return book(msix.ui.call()) end)
msix.ui.register_method({method = "taxi.book", command = "acme-taxi-book"})
```

The command route needs `commands.register` as well (requested and granted). On a server with MSix
scripting 0.2.1 or later the handler can also be an export: `msix.exports.define("book", book)` and
`msix.ui.register_method({method = "taxi.book", export = "book"})`.

**On the page.** `await msix.request('taxi.book', { where: 'Airport' })` returns `{ ride: 1 }`. A refusal rejects with `code` and `message` (for example `no_character`). The page receives `taxi.booked` while it is open. the runtime's client delivers events addressed to a UI only to that UI's views, and queues them with a badge for phone apps that are not open.

---

## 2. Permissions and operator configuration

**Permissions.** A resource requests permissions in its `resource.toml`. The operator grants them per resource in `gameplay.toml` `[grants]`. A resource has a permission only if it both requested it and was granted it.

| Permission | Allows |
|---|---|
| `ui.methods` | `msix.ui.register_method`, `msix.ui.unregister_method` |
| `ui.events` | `msix.ui.emit` |
| `store` | `msix.store.*` |
| none | `msix.ui.error` (only builds a return value) |

**The `[resource_api]` section** (all of it optional):

```toml
[resource_api]
events_per_second = 20      # per resource and player; default 20 (above 0, at most 1000)
event_burst = 40            # default 40 (1-10000)
store_max_keys = 100000     # live keys per resource; default 100000 (1-10000000)

[resource_api.namespaces]   # extra names per resource: exact names or "prefix.*"
"acme.taxi" = ["taxi.*", "phone.notify"]

[resource_api.ui]           # UI resource ids (page folder names) a resource may address
"acme.taxi" = ["taxi", "phone"]
```

**A malformed section stops the server at startup**, with a message naming the entry. This includes granting a reserved name (`"bank.*"`).

---

## 3. Names

**Method and event names**:
- 2 to 8 segments separated by dots;
- each segment is `a-z`, `0-9`, `_` or `-`;
- at most 64 bytes.

Examples: `acme.taxi.book`, `taxi.ride_started`, `phone.notify`.

**What a resource may use**:
- **Its own names.** Anything below its resource id: resource `acme.taxi` may use `acme.taxi.book` and `acme.taxi.a.b`, but not `acme.taxi` itself or `acme.taxis.x`.
- **Names the operator grants** in `[resource_api.namespaces]`:
  - `"taxi.*"` covers `taxi.book` and `taxi.a.b`, but not `taxi`.
  - `"phone.notify"` covers exactly that name.
- **Never reserved names:** names starting with `characters.`, `wallet.`, `hud.`, `bank.`, `inventory.`, `jobs.`, `gameplay.`, `world.`, `player.`, `vehicles.`, `session.`, `resource.`, `ui.`, `msix.`, `sixm.` or `server.`. These belong to the server's own methods and events. So no resource can answer `bank.transfer` or send a fake `wallet.changed` to the HUD, even if granted.

**One rule for methods and events.** The same names apply to both. A grant covers methods and events alike.

**Two resources, one granted name.** If both may use a name, the first to register a method keeps it while it runs. The second gets `AlreadyExists`.

**UI resource ids** (for `ui =` in `msix.ui.emit`): the page's folder or manifest id, such as `phone`, `bank` or `taxi`. A resource may address:
- its own resource id;
- the ids the operator lists under `[resource_api.ui]`.

---

## 4. UI methods

### `msix.ui.register_method{method = <name>, command = <command name>}` → `true`

Serves the UI method `method` by running the resource's command `command`, registered first with
`msix.commands.register`. The command's handler reads the page's call with `msix.ui.call()` (the
`call` table below) and returns the result; its first argument is the caller's session. Outside a
page call `msix.ui.call()` raises an error, so nobody can drive the handler from the console or as a
player command.

### `msix.ui.register_method{method = <name>, export = <export name>}` → `true` (scripting 0.2.1 or later)

Serves the UI method `method` by calling the resource's export `export`, defined with `msix.exports.define`.
On MSix scripting 0.2.0 this form is refused with `export handlers need MSix scripting 0.2.1 or later`.

### Scripting versions

| MSix scripting | UI methods | Empty lists |
|---|---|---|
| 0.2.0 (the c013 SDK of SixM 0.2.37) | `command = ...` | `{}`: pages should accept `[]` and `{}` |
| 0.2.1 | `command = ...` or `export = ...` | `{}` |
| 0.2.2 or later | `command = ...` or `export = ...` | `msix.json.array()` sends `[]` |

A resource that must run everywhere uses the command form and
`local array = msix.json and msix.json.array or function(t) return t or {} end`.

**When to call it.** Usually when the resource starts. Registering again from the same resource replaces the export.

**Errors** (Lua errors; use `pcall` to handle them):

| Cause | Error |
|---|---|
| Name not valid | `invalid method name ...` |
| Reserved name | `'<name>' is reserved for the server's own methods` |
| Not the resource's name | `'<name>' is outside this resource's names ...` |
| Served by another running resource | `'<name>' is already served by <resource>` |
| `command` names no command of this resource | `'<command>' is not a command of <resource> ...` |
| `export` on scripting 0.2.0 | `export handlers need MSix scripting 0.2.1 or later ...` |
| No permission | `... requires permission 'ui.methods'` |

### `msix.ui.unregister_method(<name>)` → `true | false`

Stops serving a method this resource registered. Returns false if it did not.

### The handler: `function(call) ... return result end`

`call` is a table:

| Field | Type | Meaning |
|---|---|---|
| `method` | string | The method called. One export can serve several methods. |
| `params` | table | What the page sent: `params`, or for script-style calls the first table in `args`. Can be empty. |
| `session` | string | The caller's session id. Use it as `to` in `msix.ui.emit`. |
| `account_id` | string | The caller's account. |
| `character_id` | string or nil | The active character; nil when the player has not chosen one. |
| `name` | string | The character's name, or the account's display name without a character. |
| `display_name` | string | The account's display name. |
| `ui` | string or nil | The UI id of the page that called, as the client reported it. **Advisory only:** a modified client can send anything. Never use it to decide what a caller may do. |

**Identity comes from the connection.** An `account_id` or `character_id` inside `params` is just a parameter. Check every parameter yourself: type, length and range.

**Returning:**
- **A value or table:** the page receives it as the result. `nil` gives `null`.
- **Mark lists with `msix.json.array`.** Lua has one table type, so an empty table `{}` is sent as an empty JSON object, and a page looping with `for (const x of r.items)` would fail.
  - **Building a list:** start it as `local items = msix.json.array()` (or mark an existing table with `msix.json.array(t)`). An empty marked list is sent as `[]`. This works in replies, event data and stored values.
  - **Lists you receive stay lists.** Lists from the store, from events and from the server arrive in Lua already marked, so they are sent back as lists even when empty: `msix.store.get("x").items` returns as `[]` if it was stored as `[]`.
  - **Rules:** a marked table may hold only the sequence 1..n. `getmetatable(list)` returns `"msix.array"`, and a marked list's metatable cannot be replaced.
  - **Requires MSix scripting 0.2.2**, which this server requires anyway. On the page, `Array.isArray(x) ? x : []` still guards against an unmarked empty table.
- **`msix.ui.error(code, message)`:** the call fails with that code and message.
  - `code` is 1–64 characters of `a-z`, `0-9` and `_`.
  - `message` is cut to 200 bytes.
- **An uncaught Lua error** (`error(...)`, a bad index, the time limit): the page gets `handler_failed` with a fixed message. The error text and traceback go only to the server log, as event `resource_ui_failed`.

**What the page receives:**

| Situation | `ok` | `code` |
|---|---|---|
| The handler returned a value | true | — |
| The handler returned `msix.ui.error(code, ...)` | false | the handler's code |
| Lua error, the script time limit, or a result nested more than 32 levels | false | `handler_failed` |
| The reply would exceed 4096 bytes | false | `too_large` |
| The resource is stopped, or the export does not exist | false | `unavailable` |
| No built-in method and no resource serves the name | false | `unknown_method` |

**Order of checks.** The built-in methods come first, then registered methods, then `unknown_method`. Their names never overlap: built-in names are reserved.

**Lifetime.**
- A stopped resource's methods answer `unavailable`.
- When the resource starts again, it registers again and is served.
- Another resource can take the name only while the owner is stopped.

**Limits:**
- **Time.** The handler runs on the server's main thread with the normal script limits: by default 100 ms and 5,000,000 instructions per call.
- **Message rate.** Each player's messages are limited by `[limits] commands_per_second` and `command_burst`.
- **Text.** Strings in results and events should be UTF-8. Any other bytes are sent as U+FFFD, so a page always receives valid JSON. The store refuses them instead, so that `get` returns exactly what was `set`.
- **Reply size.** Keep replies small; page long lists yourself (`cursor` and `next_cursor`, as `acme.board.list` does in the example below).

---

## 5. UI events

### `msix.ui.emit{name = ..., data = ..., <target>, ui = ...}` → number delivered

| Field | Required | Meaning |
|---|---|---|
| `name` | yes | An event name this resource may use (section 3). |
| `data` | no | A table, nested at most 32 levels. Default `{}`. |
| `to` | one target | A session id (string or number), a list of session ids, or `"all"` (every player in the game). |
| `character_id` | one target | Instead of `to`: that character's player, if the character is playing. |
| `ui` | no | A UI id this resource may address. The server stamps it as `"resource"` in the event, and the client delivers it only to that UI's views. Without `ui`, the event goes to every open page, and each page's `app.events` permission filters it. |

**What a page receives** (one message):

```json
{"t":"event","name":"taxi.booked","data":{"ride":1,"where":"Airport"},"script":false,"resource":"taxi"}
```

**Errors:**

| Cause | Error |
|---|---|
| Wrong name, reserved name or a UI that is not granted | permission error |
| Both `to` and `character_id`, or neither | `give exactly one of to and character_id` |
| A single target that is not playing | `not_online: ...` |
| The event would exceed 4096 bytes | `too_large: ...` |
| A single target that is over the budget | `rate_limited: ...` |
| No permission | `... requires permission 'ui.events'` |

**Lists and `"all"`.**
- Players who are offline or over the budget are skipped.
- The return value says how many received the event.
- A list holds at most 1000 sessions; use `"all"` for more.

**Event budget.** Each resource has a budget per player: `events_per_second` (default 20) with bursts up to `event_burst` (default 40). One resource cannot flood a player, and one resource's spam does not use another's budget.

**Offline players.** Events are not stored for players who are not playing. Keep what they should see in the store, and send it when they come back (recipe 9.2).

---

## 6. The store

A persistent key-value store per resource, kept in the server's own SQLite database (`state/gameplay.db`).

- **Server-wide.** Not per player.
- **Per community server.** Each server has its own data.
- **Persistent.** It survives restarts.
- **Isolated.** Resource A cannot read resource B's keys: each resource's keys are separate even when the names are equal.

| Function | Returns | Meaning |
|---|---|---|
| `msix.store.get(key)` | value or nil | nil when absent or expired |
| `msix.store.set(key, value[, {ttl_s = n, if_absent = true}])` | `true`, or `false` when `if_absent` and the key exists | Writes a value. `ttl_s` (1–315,360,000 seconds) makes the key expire. `if_absent` writes only a key that does not exist (expired keys count as absent). |
| `msix.store.delete(key)` | `true` if a live key was deleted | |
| `msix.store.set_many({[key] = value, ...}[, {ttl_s = n}])` | the number of keys written | 1–100 keys in **one** transaction, all or none: if any key or value is invalid, or the keys would pass `store_max_keys`, nothing is written. `ttl_s` applies to every key. Use it whenever you write more than one key. |
| `msix.store.delete_many({key, ...})` | the number of live keys deleted | Up to 100 keys in one transaction. |
| `msix.store.incr(key[, by = 1[, {ttl_s = n}]])` | the new whole number | Atomic add; an absent key counts as 0. `ttl_s` applies only when the key is created, so a key keeps its expiry while counting (a fixed window). Fails if the key holds anything other than a whole number, or on overflow. |
| `msix.store.keys([{prefix = "", cursor = nil, limit = 100}])` | `{keys = {...}, next_cursor = string or nil}` | Live keys starting with `prefix`, in byte order, `limit` 1–1000 per call. Pass `next_cursor` as `cursor` for the next page; nil means there is no more. |

**Values:**
- strings, numbers, booleans and tables (arrays and maps, nested);
- stored as JSON, at most 64 KiB each, with strings in valid UTF-8 and at most 32 levels of nesting (the scripting limit) (anything else is refused when written, so every stored value can be read back);
- `nil` cannot be stored: use `delete`.

**Keys:**
- 1–128 bytes, any UTF-8 without control characters;
- use prefixes as folders: `"contact:" .. character_id .. ":" .. other_id`.

**Limits:**
- `store_max_keys` live keys per resource (default 100,000). A new key beyond that fails with `store_full: ...`. Replacing an existing key always works.
- Expired keys do not count, and are removed over time (with every 256th write).

**Atomicity.**
- Each call is one database transaction.
- `incr`, `set{if_absent = true}`, `set_many` and `delete_many` are atomic. Use the first two for unique ids and claims (recipe 9.1), and `set_many` for keys that must change together.
- Separate calls together are **not** atomic. Keep data that must change together in one value (a table) or one `set_many`, or make one key the source of truth.

**Performance.** Every write is a durable commit: the server opens SQLite with `synchronous=FULL`, so an acknowledged write survives a crash or power cut. This runs on the server's main thread.

| Operation | Measured cost (`resource-api-rules`) |
|---|---|
| One `set`, `incr`, `delete` (one durable commit) | about 0.9 ms on an idle desktop SSD; 11–19 ms on the same machine while a game, a recorder and builds used the disk; 2.5 ms to over 5 ms in WSL2 |
| One `set_many` of 50 keys (one commit) | about 1 ms idle; 7–15 ms under the same load |
| A read (`get`, `keys`) | no commit; far cheaper than a write |

**A commit costs whatever the disk needs to make it durable**, and that varies tenfold. Plan for the slow case:
- **Per call.** A script call has 100 ms by default, including database time. Make at most about **5 separate writes** per handler, timer or event. Put more in one `set_many` or `delete_many` (up to 100 keys, one commit), or in one table value.
- **Larger jobs.** Store one table instead of many keys, or spread the work over `msix.timer.after` calls.
- **Caching.** Never write on every tick. Cache in Lua variables and write when something changes.

---

## 7. Errors in Lua

Native functions raise Lua errors with a string message. Handle the ones you expect with `pcall`:

```lua
local ok, err = pcall(msix.ui.emit, {character_id = other, name = "acme.phone.ring", data = {from = me}, ui = "phone"})
if not ok and tostring(err):find("not_online", 1, true) then
  -- not playing: keep it for later (recipe 9.2)
end
```

Runtime conditions start with a code, so they can be told apart from programming errors (bad arguments, missing permissions):

| Code | Meaning |
|---|---|
| `not_online:` | the target is not playing |
| `rate_limited:` | over the player's event budget |
| `too_large:` | an event or value is too big |
| `store_full:` | the key limit is reached |

---

## 8. Security model

- **Identity.** Session, account and character come from the server, from the authenticated connection. `call.ui` and everything in `params` come from the client: validate them, and never authorise with them.
- **Permissions are on the server.** The client also refuses page calls that a UI's manifest does not grant (the client runtime), as defence in depth. The server's own checks do not depend on it.
- **Names protect the server's UI.** Reserved names cannot be served or emitted, and resources cannot answer or imitate each other's names unless the operator grants them.
- **Isolation.**
  - Stores are separate per resource.
  - A handler runs inside its own resource's script limits.
  - A failing handler only fails that call; its details stay in the server log.
- **Abuse limits.**
  - Player messages: `[limits] commands_per_second`.
  - Events: a budget per resource and player.
  - Sizes: one message per reply or event; 64 KiB per stored value.
  - Keys: `store_max_keys` per resource.
- **Spam rules for players** are your resource's own policy. Build them with `msix.store.incr` and `ttl_s` (recipe 9.3).

---

## 9. Recipes

### 9.1 Unique numbers (phone numbers, plates, order numbers)

```lua
-- One number per character, never reused. "number:<n>" claims a number; "of:<character>" maps back.
local function number_of(character_id)
  local mine = msix.store.get("of:" .. character_id)
  if mine then return mine end
  for _ = 1, 20 do
    local n = string.format("555-%04d", math.random(0, 9999))
    if msix.store.set("number:" .. n, character_id, {if_absent = true}) then   -- atomic claim
      msix.store.set("of:" .. character_id, n)
      return n
    end
  end
  error("no free number")
end
```

**Sequential ids.** Use `msix.store.incr("next_order")` instead.

### 9.2 Messages for players who are offline

```lua
-- Send now if they are playing, keep it otherwise; deliver when their character becomes active.
local function send_message(to_character, from_name, text)
  local id = msix.store.incr("msg_seq")
  local msg = {id = id, from = from_name, text = text}
  local ok = pcall(msix.ui.emit, {character_id = to_character, name = "acme.phone.message", data = msg, ui = "phone"})
  if not ok then
    msix.store.set(string.format("inbox:%s:%012d", to_character, id), msg, {ttl_s = 30 * 86400})
  end
end

msix.on("session.character_activated", function(e)
  local prefix = "inbox:" .. e.character_id .. ":"
  local page = msix.store.keys({prefix = prefix, limit = 20})   -- the rest at the next login, or page on with a timer
  for _, key in ipairs(page.keys) do
    msix.ui.emit({to = e.session, name = "acme.phone.message", data = msix.store.get(key), ui = "phone"})
  end
  msix.store.delete_many(page.keys)                               -- one transaction for all of them
end)
```

### 9.3 A spam limit per player

```lua
local function allow(call, what, per_minute)
  return msix.store.incr("rate:" .. what .. ":" .. call.account_id, 1, {ttl_s = 60}) <= per_minute
end
-- in a handler:
if not allow(call, "sms", 10) then return msix.ui.error("slow_down", "Too many messages; wait a minute") end
```

### 9.4 Settings per character and app

```lua
msix.exports.define("settings_get", function(call)
  return msix.store.get("settings:" .. call.character_id) or {ringtone = "default", silent = false}
end)
msix.exports.define("settings_set", function(call)
  local s = call.params
  if type(s.silent) ~= "boolean" then return msix.ui.error("invalid_params", "silent must be true or false") end
  msix.store.set("settings:" .. call.character_id, {ringtone = tostring(s.ringtone or "default"):sub(1, 32), silent = s.silent})
  return true
end)
msix.ui.register_method({method = "acme.phone.settings.get", export = "settings_get"})
msix.ui.register_method({method = "acme.phone.settings.set", export = "settings_set"})
```

### 9.5 A business telling everyone

```lua
-- A dealership announces stock to every open dealership page; each page filters by its permission.
local function set_stock(model, n)
  msix.store.set("stock:" .. model, n)
  msix.ui.emit({to = "all", name = "acme.dealer.stock", data = {model = model, stock = n}, ui = "dealership"})
end
```

### 9.6 Paging your own lists

```lua
msix.exports.define("list", function(call)
  local page = msix.store.keys({prefix = "post:", cursor = call.params.cursor, limit = 10})
  local posts = msix.json.array()          -- [] even when there are no posts
  for _, k in ipairs(page.keys) do posts[#posts + 1] = msix.store.get(k) end
  return {posts = posts, next_cursor = page.next_cursor}
end)
```

**A complete resource** using all of this is [server/examples/example.board](../server/examples/example.board). It is not started by default: copy it into `resources/` and grant it in `gameplay.toml`.

---

## 10. Tests

**`resource-api` (end to end, [tests/resource-api.ps1](../tests/resource-api.ps1)).** A real server, two test-only resources ([tests/fixtures/resource-api](../tests/fixtures/resource-api)) and three players. It covers:
- **Methods:** the caller's identity; a spoofed `account_id` in the params; `call.ui`; results.
- **Errors:** `msix.ui.error` codes; `handler_failed` without leaking the error text; the time limit; `too_large`, `unavailable` and `unknown_method`.
- **Names:** granted namespaces and exact names; reserved names (`bank.steal`, `wallet.changed`); another resource's names; a UI that is not granted; a name two resources may use; a missing `ui.events` grant.
- **Events:** to all, to one character, and not to others; `not_online`; the budget (100 events: 40 delivered, 60 refused, refilled after a second).
- **Store:** 31 checks of types, UTF-8, `if_absent`, `delete`, `incr` and overflow, `set_many` (all or none) and `delete_many`, limits, key pages and multi-byte prefixes, and expiry; filling to exactly `store_max_keys` (a refused batch writes nothing); `store_full` and recovery; isolation between resources.
- **Lists:** `msix.json.array()` arrives as `[]`, a plain `{}` stays a record, an empty list stays a list through the store, and the reference example lists an empty board as `[]`.
- **Restarts:** posts and values survive one, and the methods are served again.
- **Sizes:** every message is at most 4096 bytes.

**`resource-api-rules` ([tests/resource_api_tests.cpp](../tests/resource_api_tests.cpp)).** It covers:
- operator configuration: valid and malformed sections;
- reserved names;
- which names a resource may use;
- store expiry with an injected clock, including the fixed window of `incr`;
- the cost of single writes and of `set_many`, against the real SQLite settings (reported, not asserted).

**`scripting.host_calls_exports` and `scripting.host_export_calls_are_refused_inside_scripts`** cover `call_export` in MSix.

## 11. Results (10 December 2026)

| Build | Result |
|---|---|
| SixM, Windows Release, gameplay and CEF | 31/31 counting reruns. In the full run, `auth-e2e`, `loopback` and `resource-api-rules` failed while the machine was under heavy load (unit tests took 10–30 times their usual time); all three passed on a rerun. The last one was asserting a timing, and now only reports it. `c010-ingame-ui` passed. It failed in earlier runs, as it also does on `assignment/013-gameplay-runtime` 4429469 without this change; the client runtime traced that to its own idle stop and fixed it on `c012-phone`. |
| SixM, Windows Debug, gameplay | 26/26 |
| SixM, Linux (WSL2 Ubuntu 24.04, GCC 13, gameplay 0.3 with capabilities) | 19/19, including `resource-api-rules` and `linux-gameplay`; no warnings |
| MSix (scripting 0.2.2), Windows | Release 147/147 (scripting, server, gameplay, capability); Debug scripting 50/50 |
| MSix, Linux | scripting 50/50, server 33/33, capability passes, no warnings. Gameplay 41/41 in three runs after an earlier run failed once; that run's log was overwritten, so the failing test is not known. |

`resource-api` is a PowerShell test and runs on Windows only. On Linux, the same code is covered by `resource-api-rules` and `linux-gameplay`. Other programs were running during the runs; the store timings above come from those conditions.
