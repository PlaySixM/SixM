-- Test-only resource (tests/resource-api.ps1): a small message board that uses every part of the
-- resource API the way a community resource would. Never shipped with the server data.

-- MSix scripting 0.2.0 (the c013 SDK) serves UI methods from commands only, and has no
-- msix.json.array (docs/RESOURCE_API.md, "Scripting versions"). This shim keeps the fixture's export
-- handlers and serves them through one command each when the server refuses export routes.
local handlers, native_register = {}, msix.ui.register_method
local native_array = msix.json and msix.json.array
msix.json = msix.json or {}
msix.json.array = native_array or function(t) return t or {} end
local define = msix.exports.define
msix.exports.define = function(name, fn, options) handlers[name] = fn; return define(name, fn, options) end
local served, fallback_used = {}, false
msix.ui.register_method = function(spec)
  local ok, err = pcall(native_register, spec)
  if ok then return true end
  if type(spec) ~= "table" or not spec.export or not tostring(err):find("0.2.1", 1, true) then error(err, 0) end
  fallback_used = true
  local command = "b-" .. spec.export
  if not served[command] then
    served[command] = true
    msix.commands.register(command, "", function()
      local fn = handlers[spec.export]
      if not fn then error("no export " .. spec.export) end
      return fn(msix.ui.call())
    end)
  end
  return native_register({method = spec.method, command = command})
end
local function capabilities() return {json_array = native_array ~= nil, export_methods = not fallback_used} end

-- ---- UI methods --------------------------------------------------------------------------------

-- acme.board.post {text}: stores a post, tells every player, returns its id.
msix.exports.define("post", function(call)
  local text = call.params.text
  if type(text) ~= "string" or #text == 0 or #text > 200 then
    return msix.ui.error("invalid_text", "A post is 1-200 characters")
  end
  -- At most 5 posts per player per minute (a counter that expires).
  if msix.store.incr("rate:" .. call.session, 1, {ttl_s = 60}) > 5 then
    return msix.ui.error("slow_down", "Wait a minute before posting again")
  end
  local id = msix.store.incr("next_id")
  local key = string.format("post:%06d", id)
  msix.store.set(key, {id = id, author = call.name, character_id = call.character_id, text = text})
  msix.ui.emit({to = "all", name = "acme.board.posted", data = {id = id, author = call.name, text = text}, ui = "board"})
  return {id = id}
end)

-- acme.board.list {cursor, limit}: posts in order, a page at a time.
msix.exports.define("list", function(call)
  local page = msix.store.keys({prefix = "post:", cursor = call.params.cursor, limit = call.params.limit or 10})
  local posts = {}
  for _, k in ipairs(page.keys) do posts[#posts + 1] = msix.store.get(k) end
  return {posts = posts, next_cursor = page.next_cursor}
end)

-- acme.board.whoami: what the server tells a handler about the caller.
msix.exports.define("whoami", function(call)
  return {session = call.session, account_id = call.account_id, character_id = call.character_id,
          name = call.name, ui = call.ui, method = call.method, params = call.params}
end)

-- acme.board.dm {character_id, text}: an event for one character's pages only.
msix.exports.define("dm", function(call)
  local ok, err = pcall(msix.ui.emit, {character_id = call.params.character_id, name = "acme.board.dm",
                                       data = {from = call.name, text = call.params.text}, ui = "board"})
  if not ok then return msix.ui.error("not_online", tostring(err)) end
  return {delivered = err}
end)

msix.exports.define("crash", function() error("internal detail that must not reach the page") end)
msix.exports.define("big", function() return {blob = string.rep("x", 5000)} end)
msix.exports.define("spin", function() while true do end end)
msix.exports.define("book", function(call) return {booked = call.params.where} end)
msix.exports.define("badtext", function() return {t = string.char(255, 254)} end)
msix.exports.define("lists", function()
  msix.store.set("t:list", {items = msix.json.array()})
  return {plain = {}, marked = msix.json.array(), stored = msix.store.get("t:list").items, filled = msix.json.array({1, 2})}
end)
msix.exports.define("caps", function() return capabilities() end)
msix.exports.define("deep", function() local d = {} local c = d for _ = 1, 70 do c.x = {} c = c.x end return d end)

for method, export in pairs({["acme.board.post"] = "post", ["acme.board.list"] = "list", ["acme.board.whoami"] = "whoami",
                             ["acme.board.dm"] = "dm", ["acme.board.crash"] = "crash", ["acme.board.big"] = "big",
                             ["acme.board.spin"] = "spin", ["acme.board.badtext"] = "badtext", ["acme.board.deep"] = "deep", ["acme.board.lists"] = "lists", ["taxi.book"] = "book", ["acme.board.gone"] = "missing_export", ["acme.board.caps"] = "caps"}) do
  msix.ui.register_method({method = method, export = export})
end

-- ---- probes for the test: what the API refuses -------------------------------------------------

local function try(f, ...)
  local ok, err = pcall(f, ...)
  if ok then return "ok" end
  return tostring(err)
end

msix.commands.register("board-probe", "board-probe <session>", function(args)
  local s = args[1]
  return {
    reserved_method = try(msix.ui.register_method, {method = "bank.steal", export = "post"}),
    foreign_method = try(msix.ui.register_method, {method = "other.thing", export = "post"}),
    bad_name = try(msix.ui.register_method, {method = "Acme.Board.X", export = "post"}),
    granted_method = try(msix.ui.register_method, {method = "taxi.cancel", export = "book"}),
    reserved_event = try(msix.ui.emit, {to = s, name = "wallet.changed", data = {cash = 999999}}),
    foreign_event = try(msix.ui.emit, {to = s, name = "other.thing", data = {}}),
    granted_exact = try(msix.ui.emit, {to = s, name = "phone.notify", data = {title = "t", body = "b"}, ui = "board"}),
    foreign_ui = try(msix.ui.emit, {to = s, name = "acme.board.x", data = {}, ui = "bank"}),
    offline = try(msix.ui.emit, {to = "999999999", name = "acme.board.x", data = {}}),
    both_targets = try(msix.ui.emit, {to = s, character_id = "x", name = "acme.board.x", data = {}}),
    too_large = try(msix.ui.emit, {to = s, name = "acme.board.x", data = {blob = string.rep("y", 5000)}}),
    bad_error_code = try(msix.ui.error, "Bad Code", "x"),
    untagged = try(msix.ui.emit, {to = s, name = "acme.board.plain", data = {n = 1}}),
    bad_utf8 = try(msix.ui.emit, {to = s, name = "acme.board.x", data = {t = string.char(255)}}),
  }
end)

-- Sends `count` events to one player as fast as possible; returns how many were delivered.
msix.commands.register("board-spam", "board-spam <session> <count>", function(args)
  local delivered, limited = 0, 0
  for i = 1, tonumber(args[2]) do
    local ok, err = pcall(msix.ui.emit, {to = args[1], name = "acme.board.spam", data = {i = i}})
    if ok then delivered = delivered + 1 elseif tostring(err):find("rate_limited") then limited = limited + 1 end
  end
  return {delivered = delivered, limited = limited}
end)

-- The store, checked from Lua; returns name -> true or a description of what went wrong.
msix.commands.register("board-store", "board-store <session> <part 1-6>", function(args)
  -- Six parts of at most four writes each: every write is a durable commit, and one call has 100 ms.
  local part = tonumber(args[2])
  local r = {}
  local function check(name, cond, detail) r[name] = cond and true or tostring(detail) end
  local st = msix.store
  local ok, err
  if part == 1 then
  check("set_table", st.set("t:table", {a = 1, b = {"x", "y"}, c = true}) == true)
  local t = st.get("t:table")
  check("get_table", t and t.a == 1 and t.b[2] == "y" and t.c == true, t)
  st.set("t:string", "héllo")
  check("utf8_string", st.get("t:string") == "héllo", st.get("t:string"))
  st.set("t:number", 2.5)
  check("number", st.get("t:number") == 2.5)
  check("missing_is_nil", st.get("t:missing") == nil)
  elseif part == 2 then
  check("if_absent_new", st.set("t:once", 1, {if_absent = true}) == true)
  check("if_absent_existing", st.set("t:once", 2, {if_absent = true}) == false)
  check("if_absent_kept", st.get("t:once") == 1, st.get("t:once"))
  check("delete_existing", st.delete("t:once") == true)
  check("delete_missing", st.delete("t:once") == false)
  elseif part == 3 then
  check("incr_new", st.incr("t:count") == 1)
  check("incr_by", st.incr("t:count", 41) == 42)
  check("incr_negative", st.incr("t:count", -2) == 40)
  ok, err = pcall(st.incr, "t:string")
  check("incr_not_number", not ok and tostring(err):find("whole number"), err)
  elseif part == 4 then
  st.set("t:max", math.maxinteger)
  ok, err = pcall(st.incr, "t:max", 1)
  check("incr_overflow", not ok and tostring(err):find("overflow"), err)
  ok, err = pcall(st.set, "t:big", string.rep("z", 70000))
  check("value_too_large", not ok and tostring(err):find("too_large"), err)
  ok, err = pcall(st.set, string.rep("k", 129), 1)
  check("key_too_long", not ok, err)
  ok, err = pcall(st.set, "bad\nkey", 1)
  check("key_control_char", not ok, err)
  ok, err = pcall(st.set, "t:nil", nil)
  check("set_nil_refused", not ok, err)
  elseif part == 5 then
  -- Keys: prefixes (also multi-byte), order, pages.
  local many = {["k;after"] = 1, ["ké:1"] = 1, ["ké:2"] = 2, ["kz"] = 1}   -- ';' sorts right after ':' and must not match "k:"
  for i = 1, 25 do many[string.format("k:%02d", i)] = i end
  st.set_many(many)
  local all, cursor, pages = {}, nil, 0
  repeat
    local page = st.keys({prefix = "k:", cursor = cursor, limit = 10})
    for _, k in ipairs(page.keys) do all[#all + 1] = k end
    cursor = page.next_cursor
    pages = pages + 1
  until cursor == nil or pages > 10
  check("keys_pages", #all == 25 and pages == 3 and all[1] == "k:01" and all[25] == "k:25", #all .. " keys in " .. pages .. " pages")
  local utf = st.keys({prefix = "ké:"})
  check("keys_utf8_prefix", #utf.keys == 2 and utf.keys[1] == "ké:1", #utf.keys)
  local none = st.keys({prefix = "nothing:"})
  check("keys_empty", #none.keys == 0 and none.next_cursor == nil)
  ok, err = pcall(st.keys, {limit = 0})
  check("keys_bad_limit", not ok, err)
  elseif part == 6 then
  ok, err = pcall(st.set, "t:bin", string.char(255, 254))
  check("invalid_utf8_refused", not ok and tostring(err):find("UTF%-8"), err)
  local deep = {} local cur = deep for _ = 1, 70 do cur.x = {} cur = cur.x end
  ok, err = pcall(st.set, "t:deep", deep)
  check("deep_table_refused", not ok, err)
  -- Batches: one transaction each.
  check("set_many", st.set_many({["m:1"] = 1, ["m:2"] = {x = true}, ["m:3"] = "three"}) == 3)
  check("set_many_read", st.get("m:2").x == true and st.get("m:3") == "three")
  ok, err = pcall(st.set_many, {["m:4"] = 4, ["bad\nkey"] = 5})
  check("set_many_all_or_none", not ok and st.get("m:4") == nil, err)
  ok, err = pcall(st.set_many, {1, 2, 3})
  check("set_many_needs_keys", not ok, err)
  check("delete_many", st.delete_many({"m:1", "m:2", "m:missing"}) == 2 and st.get("m:1") == nil and st.get("m:3") == "three")
  -- Expiry.
  st.set("t:short", "soon gone", {ttl_s = 1})
  check("ttl_readable", st.get("t:short") == "soon gone")
  end
  return r
end)

msix.commands.register("board-store-later", "board-store-later <session>", function()
  return {expired = msix.store.get("t:short") == nil, kept = msix.store.get("t:string"),
          counter = msix.store.get("t:count"), posts = #msix.store.keys({prefix = "post:"}).keys}
end)

-- Fills the store towards its key limit (gameplay.toml store_max_keys) with set_many: 50 keys in
-- one transaction, all or none. Reports the refusal and how many of a refused batch were written.
msix.commands.register("board-fill", "board-fill <session> <batch>", function(args)
  local batch = tonumber(args[2])
  local entries = {}
  for i = 1, 50 do entries["fill:" .. (batch * 50 + i)] = i end
  local ok, res = pcall(msix.store.set_many, entries)
  if ok then return {added = res} end
  local partial = 0
  for k in pairs(entries) do if msix.store.get(k) ~= nil then partial = partial + 1 end end
  return {added = 0, error = tostring(res), partial = partial}
end)

-- Then single keys, 5 per call (each write is one durable transaction).
msix.commands.register("board-top-up", "board-top-up <session> <round>", function(args)
  local n, err = 0, nil
  for i = 1, 5 do
    local ok, e = pcall(msix.store.set, "top:" .. args[2] .. ":" .. i, i)
    if not ok then err = tostring(e) break end
    n = n + 1
  end
  return {added = n, error = err}
end)

-- Live keys of this resource.
msix.commands.register("board-count", "board-count <session>", function()
  return #msix.store.keys({limit = 1000}).keys
end)

-- What a full store still allows.
msix.commands.register("board-full", "board-full <session>", function()
  local replace_ok = pcall(msix.store.set, "fill:1", "replaced")   -- an existing key is not a new one
  local del = msix.store.delete("fill:2")
  local after_delete = pcall(msix.store.set, "fill:new", 1)       -- room again after a delete
  local again = pcall(msix.store.set, "fill:another", 1)          -- and full again
  return {replace_ok = replace_ok, deleted = del, after_delete = after_delete, full_again = not again}
end)
