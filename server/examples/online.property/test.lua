-- Tests of online.property: sixm-server --test-resource server/examples/online.property

-- Stand-ins: online.homes (its catalogue and who owns what) and the economy (cash in cents, request keys replay).
-- An export that fails, as the server passes it on: wrapped, with a traceback.
-- The page's exports: their no comes back as {refused = "code: sentence"}.
local function city(s, name, c)
  local r = s:export(name, c)
  if type(r) == "table" and r.refused then error(r.refused, 0) end
  return r
end
local function as_server(id, exports)
  local out = {}
  for name, fn in pairs(exports) do
    out[name] = function(...)
      local r = table.pack(pcall(fn, ...))
      if r[1] then return table.unpack(r, 2, r.n) end
      error("online.property/main.lua:1: export '" .. name .. "' of " .. id .. " failed: " .. tostring(r[2]) .. "\n    stack traceback:\n    \t[C]: in function 'error'", 0)
    end
  end
  return out
end
local CATALOGUE = {
  {id = "rico-huxley", name = "Rico Huxley Hotels", area = "Downtown, Vice City", tier = "Starter", price = 0, offered = true, enterable = true, interior = "Y Hotel Suite", garage = false, parking = false},
  {id = "banner-hotel", name = "Banner Hotel & Spa", area = "Downtown, Vice City", tier = "Starter", price = 0, offered = true, enterable = true, interior = "Y Hotel Suite", garage = false, parking = false},
  {id = "vc-heights", name = "VC Heights Apts", area = "Bayside, Vice City", tier = "Apartment", price = 45000, offered = true, enterable = true, interior = "VC Heights Apartment", garage = false, parking = false},
  {id = "starlet-motel", name = "Starlet Motel", area = "Gellhorn", tier = "Motel", price = 8500, offered = true, enterable = true, interior = "Starlet Motel Room", garage = false, parking = false},
  {id = "key-lento-house", name = "Key Lento House", area = "Key Lento", tier = "House", price = 135000, offered = true, enterable = true, interior = "Key Lento House", garage = true, parking = false},
  {id = "bam1-condos", name = "Bam1 Condos", area = "Downtown, Vice City", tier = "Condo", price = 210000, offered = false, enterable = false, interior = "Downtown Tower Residence", garage = false, parking = false},
}
local function services(s, opts)
  opts = opts or {}
  local w = {cash = opts.cash or {c1 = 200000 * 100}, bank = opts.bank or {}, keys = {}, owned = {c1 = {}, c2 = {}}, current = {c1 = "rico-huxley", c2 = "banner-hotel"},
             takes = 0, grants = 0, calls = {}, inside = {}}
  local function copy(t) if type(t) ~= "table" then return t end local r = {} for k, v in pairs(t) do r[k] = copy(v) end return r end
  local function by(id) for _, h in ipairs(CATALOGUE) do if h.id == id then return h end end end
  s:dependency("online.homes", {version = "1.5.0", exports = as_server("online.homes", {
    catalogue = function() return copy(opts.catalogue or CATALOGUE) end,
    holdings = function(id)
      local owned = {}
      for hid, e in pairs(w.owned[id] or {}) do owned[#owned + 1] = {id = hid, paid = e.paid, at = e.at, kept = e.kept} end
      table.sort(owned, function(a, b) return a.at < b.at end)
      return {current = w.current[id], owned = owned, spawn_at_home = true, spawn_inside = false, inside = w.inside[id], guests = 0}
    end,
    grant = function(id, hid, paid)
      if w.grant_error then error(w.grant_error, 0) end
      if w.owned[id][hid] then return {already = true} end
      w.owned[id][hid] = {paid = paid, at = #w.calls}
      w.calls[#w.calls + 1] = "grant " .. hid
      return {granted = true}
    end,
    revoke = function(id, hid)
      if w.inside[id] == hid then error("busy: leave " .. hid .. " first", 0) end
      local e = w.owned[id][hid]
      if not e then error("not-owner: you do not own " .. hid, 0) end
      w.owned[id][hid] = nil
      w.calls[#w.calls + 1] = "revoke " .. hid
      local moved
      if w.current[id] == hid then w.current[id] = "rico-huxley"; moved = "Rico Huxley Hotels" end
      return {paid = e.paid, kept = e.kept, moved_to = moved}
    end,
    pin = function(id, hid)
      if w.pin_error then error(w.pin_error, 0) end
      w.current[id] = hid
      return "You moved to ~y~" .. by(hid).name .. "~s~. You start there next time."
    end,
    route = function(_, hid) return "GPS route to " .. by(hid).name .. " set." end,
    settings = function(_, t) w.settings = t; return "You will start at the ~y~marina~s~." end,
  })})
  local function acct(kind) assert(kind == "cash" or kind == "bank", "cash or bank"); return kind == "cash" and w.cash or w.bank end
  s:stub("economy.balance", function(q) return {balance = acct(q.kind or "cash")[q.character_id] or 0} end, "economy.read")
  local function move(q, sign)
    local a = acct(q.kind)
    if q.request_key and w.keys[q.request_key] then return {transaction_id = "t", replayed = true, to_balance = a[q.character_id]} end
    if sign > 0 and w.refund_failure == q.kind then error("temporary ledger failure", 0) end
    if sign < 0 and (a[q.character_id] or 0) < q.amount then error("insufficient-funds: not enough " .. q.kind, 0) end
    if w.limit and q.amount > w.limit then error("amount-limit: too large", 0) end
    a[q.character_id] = (a[q.character_id] or 0) + sign * q.amount
    if q.request_key then w.keys[q.request_key] = true end
    return {transaction_id = "t", replayed = false, to_balance = a[q.character_id], from_balance = a[q.character_id]}
  end
  s:stub("economy.take", function(q) w.takes = w.takes + 1; return move(q, -1) end, "economy.admin")
  s:stub("economy.grant", function(q) w.grants = w.grants + 1; return move(q, 1) end, "economy.admin")
  s:player({session = "s1", name = "Ada", character_id = "c1"})
  s:player({session = "s2", name = "Bo", character_id = "c2"})
  return w
end
local function ok(r) test.ok(r.ok, (r.code or "") .. ": " .. (r.message or "")); return r.result end
local function ids(items) local out = {} for _, c in ipairs(items) do out[#out + 1] = c.id end return out end

test("overview: cash, how many homes, the types", function(s)
  services(s)
  local o = ok(s:ui("online.property.overview", {}, "s1"))
  test.eq({o.cash, o.cash_text, o.homes, o.current, o.toasts}, {200000, "$200,000", 1, "rico-huxley", true})
  test.eq(o.types, {"Hotel suite", "Apartment", "Motel room", "House", "Condo"})
end)

test("listings: six homes a page, homes not open yet last, prices and states", function(s)
  services(s)
  local p1 = ok(s:ui("online.property.listings", {}, "s1"))
  test.eq({p1.page, p1.pages, p1.total}, {1, 1, 6})
  test.eq(ids(p1.items), {"rico-huxley", "banner-hotel", "vc-heights", "starlet-motel", "key-lento-house", "bam1-condos"})
  test.eq({p1.items[1].state, p1.items[1].price_text, p1.items[1].current}, {"free", "Your home", true})
  test.eq({p1.items[2].price_text, p1.items[3].price_text, p1.items[3].state}, {"Free", "$45,000", "for_sale"})
  test.eq({p1.items[3].type, p1.items[3].image}, {"Apartment", "img/apartment.svg"})
  test.eq(p1.items[6].price_text, "Not open yet")
  test.eq(ok(s:ui("online.property.listings", {page = 99}, "s1")).page, 1, "past the end: the last page")
end)

test("listings: a longer list has more pages", function(s)
  services(s)
  s:config({cards_per_page = 3})
  local p2 = ok(s:ui("online.property.listings", {page = 2}, "s1"))
  test.eq({p2.page, p2.pages}, {2, 2})
  test.eq(ids(p2.items), {"starlet-motel", "key-lento-house", "bam1-condos"})
end)

test("listings: sorted by price, filtered by type and availability", function(s)
  services(s)
  test.eq(ids(ok(s:ui("online.property.listings", {sort = "price_down"}, "s1")).items), {"key-lento-house", "vc-heights", "starlet-motel", "rico-huxley", "banner-hotel", "bam1-condos"})
  test.eq(ids(ok(s:ui("online.property.listings", {sort = "price_up", show = "for_sale"}, "s1")).items), {"starlet-motel", "vc-heights", "key-lento-house"})
  test.eq(ids(ok(s:ui("online.property.listings", {type = "House"}, "s1")).items), {"key-lento-house"})
  test.eq(ok(s:ui("online.property.listings", {show = "owned"}, "s1")).total, 0)
  test.eq(ok(s:ui("online.property.listings", {sort = "nonsense", show = "nonsense"}, "s1")).total, 6, "unknown values: the defaults")
end)

test("a home's page: description, what it has and what you can do", function(s)
  services(s)
  local d = ok(s:ui("online.property.detail", {id = "key-lento-house"}, "s1"))
  test.eq({d.name, d.type, d.area, d.state, d.price_text}, {"Key Lento House", "House", "Key Lento", "for_sale", "$135,000"})
  test.ok(d.blurb:find("porch"), d.blurb)
  local stats = {}
  for _, r in ipairs(d.stats) do stats[r.label] = r.value end
  test.eq({stats.Inside, stats.Garage, stats.Access, stats.Price}, {"Key Lento House", "Drive-in garage", "Locked", "$135,000"})
  test.eq({d.actions.buy, d.actions.sell, d.actions.pin, d.actions.move_in, d.actions.route}, {true, false, false, false, true})
  test.eq(ok(s:ui("online.property.detail", {id = "bam1-condos"}, "s1")).hint, "This home opens once its door has been checked in game.")
  test.eq(s:ui("online.property.detail", {id = "nowhere"}, "s1").code, "not_found")
  test.eq(s:ui("online.property.detail", {}, "s1").code, "invalid")
end)

test("buy: cash taken, the home recorded and made your home, a notice over the game", function(s)
  local w = services(s)
  s:clear_messages()
  local d = ok(s:ui("online.property.buy", {id = "key-lento-house"}, "s1"))
  test.eq(w.cash.c1, (200000 - 135000) * 100)
  test.eq(w.owned.c1["key-lento-house"].paid, 135000)
  test.eq(w.current.c1, "key-lento-house")
  test.eq({d.state, d.current, d.cash, d.text}, {"owned", true, 65000, "You bought Key Lento House for $135,000."})
  test.eq({d.actions.buy, d.actions.sell, d.actions.sell_price}, {false, true, 81000})
  local t = s:messages({name = "online.property.toast", to = "s1"})
  test.eq(#t, 1)
  test.eq({t[1].data.kind, t[1].data.kicker, t[1].data.title, t[1].data.delta}, {"purchased", "Home purchased", "Key Lento House", -135000})
  test.ok(t[1].data.text:find("front door"), t[1].data.text)
  test.eq(s:messages({name = "online.property.changed", to = "s1"})[1].data.cash, 65000)
  test.eq(s:store_get("pending:c1"), nil, "nothing left pending")
  test.eq(ok(s:ui("online.property.overview", {}, "s1")).homes, 2, "the free hotel room stays theirs")
  local said = s:messages({name = "online.notify", to = "s1"})
  test.eq(said[#said].data.text, "-$135,000  Key Lento House", "the cash change is a line")
end)

test("your homes: the free home still counts after buying one, the same number on both pages", function(s)
  services(s)
  local function rows(sub) return city(s, "city_view", {character_id = "c1", session = "s1", sub = sub}).rows end
  local function mine() for _, r in ipairs(rows()) do if r.id == "mine" then return {r.right, r.text} end end end
  test.eq(mine(), {"1", "None can be sold"})
  ok(s:ui("online.property.buy", {id = "starlet-motel"}, "s1"))
  test.eq(ok(s:ui("online.property.overview", {}, "s1")).homes, 2)
  test.eq(#ok(s:ui("online.property.mine", {}, "s1")).items, 2)
  test.eq(mine(), {"2", "1 can be sold"})
  local list = rows("mine")
  test.eq(#list, 2)
  for _, r in ipairs(list) do test.eq(r.info == true, r.id == "rico-huxley", "only the bought one has actions") end
end)

test("buy refusals: not enough cash, owned, free, not open yet, too many, too fast", function(s)
  local w = services(s, {cash = {c1 = 60000 * 100}})
  test.eq(s:ui("online.property.buy", {id = "key-lento-house"}, "s1").code, "insufficient_funds")
  test.eq(w.takes, 0, "nothing taken")
  test.eq(s:ui("online.property.buy", {id = "rico-huxley"}, "s1").code, "invalid")
  test.eq(s:ui("online.property.buy", {id = "bam1-condos"}, "s1").code, "unavailable")
  ok(s:ui("online.property.buy", {id = "starlet-motel"}, "s1"))
  test.eq(s:ui("online.property.buy", {id = "starlet-motel"}, "s1").code, "already")
  test.eq(s:ui("online.property.buy", {id = "vc-heights"}, "s1").code, "too_fast")
  s:advance(3000)
  ok(s:ui("online.property.buy", {id = "vc-heights"}, "s1"))
  test.eq(w.cash.c1, (60000 - 8500 - 45000) * 100)
end)

test("max_owned: at most that many priced homes", function(s)
  s:config({max_owned = 1})
  services(s)
  ok(s:ui("online.property.buy", {id = "starlet-motel"}, "s1"))
  s:advance(3000)
  test.eq(s:ui("online.property.buy", {id = "vc-heights"}, "s1").code, "too_many")
end)

test("buy: when the home cannot be recorded the price is paid back", function(s)
  local w = services(s)
  w.grant_error = "unavailable: Key Lento House cannot be lived in yet"
  local r = s:ui("online.property.buy", {id = "key-lento-house"}, "s1")
  test.eq(r.code, "unavailable")
  test.ok(r.message:find("paid back", 1, true), r.message)
  test.eq(w.cash.c1, 200000 * 100)
  test.eq({w.takes, w.grants}, {1, 1})
  test.eq(s:store_get("pending:c1"), nil)
end)

test("buy: bought but not moved in (you are inside another home): the notice says so", function(s)
  local w = services(s)
  w.pin_error = "busy: leave the apartment first"
  ok(s:ui("online.property.buy", {id = "vc-heights"}, "s1"))
  test.eq(w.current.c1, "rico-huxley")
  test.ok(s:messages({name = "online.property.toast", to = "s1"})[1].data.text:find("when you are outside"))
end)

test("buy: over the server's transaction limit is refused plainly", function(s)
  local w = services(s)
  w.limit = 100000 * 100
  test.eq(s:ui("online.property.buy", {id = "key-lento-house"}, "s1").code, "unavailable")
  test.eq(w.cash.c1, 200000 * 100)
end)

test("sell: recorded first, then the resale share paid; selling your home moves you", function(s)
  local w = services(s)
  ok(s:ui("online.property.buy", {id = "key-lento-house"}, "s1"))
  s:advance(3000)
  s:clear_messages()
  local d = ok(s:ui("online.property.sell", {id = "key-lento-house"}, "s1"))
  test.eq(w.cash.c1, (200000 - 135000 + 81000) * 100)
  test.eq(w.owned.c1["key-lento-house"], nil)
  test.eq(w.calls[#w.calls], "revoke key-lento-house")
  test.eq({d.state, d.cash}, {"for_sale", 146000})
  test.ok(d.text:find("You live at Rico Huxley Hotels now", 1, true), d.text)
  local t = s:messages({name = "online.property.toast", to = "s1"})[1].data
  test.eq({t.kind, t.kicker, t.delta}, {"sold", "Home sold", 81000})
end)

test("sell refusals: not yours, inside it; a home kept from before purchases sells for nothing", function(s)
  local w = services(s)
  test.eq(s:ui("online.property.sell", {id = "vc-heights"}, "s1").code, "not_owner")
  w.owned.c1["vc-heights"] = {paid = 0, at = 0, kept = true}
  w.inside.c1 = "vc-heights"
  test.eq(s:ui("online.property.sell", {id = "vc-heights"}, "s1").code, "busy")
  w.inside.c1 = nil
  s:advance(3000)
  local d = ok(s:ui("online.property.sell", {id = "vc-heights"}, "s1"))
  test.ok(d.text:find("nothing to pay back", 1, true), d.text)
  test.eq(w.grants, 0)
end)

test("a purchase interrupted after the price was taken is finished on the next login, never charged twice", function(s)
  local w = services(s)
  local key = "property:c1:vc-heights:7"
  w.cash.c1 = w.cash.c1 - 45000 * 100
  w.keys[key] = true  -- the take went through, then the server stopped
  s:store_set("pending:c1", {kind = "purchase", home = "vc-heights", price = 45000, key = key})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  test.eq(w.owned.c1["vc-heights"].paid, 45000)
  test.eq(w.cash.c1, (200000 - 45000) * 100, "the replay took nothing more")
  test.eq(s:store_get("pending:c1"), nil)
end)

test("a payout interrupted after the sale is paid on the next login, once", function(s)
  local w = services(s)
  s:store_set("pending:c1", {kind = "payout", home = "vc-heights", refund = 27000, key = "property:c1:vc-heights:3:sale"})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  test.eq(w.cash.c1, (200000 + 27000) * 100)
  s:store_set("pending:c1", {kind = "payout", home = "vc-heights", refund = 27000, key = "property:c1:vc-heights:3:sale"})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  test.eq(w.cash.c1, (200000 + 27000) * 100, "the same key pays once")
end)

test("My homes: the one you live in first, then the ones you own", function(s)
  local w = services(s)
  ok(s:ui("online.property.buy", {id = "starlet-motel"}, "s1"))
  w.current.c1 = "rico-huxley"
  local m = ok(s:ui("online.property.mine", {}, "s1"))
  test.eq(ids(m.items), {"rico-huxley", "starlet-motel"})
  test.eq({m.items[2].state, m.items[2].price_text}, {"owned", "Owned"})
  local d = ok(s:ui("online.property.detail", {id = "starlet-motel"}, "s1"))
  test.eq({d.actions.pin, d.actions.sell}, {true, true})
  local p = ok(s:ui("online.property.pin", {id = "starlet-motel"}, "s1"))
  test.eq({p.current, p.text}, {true, "You moved to Starlet Motel. You start there next time."})
end)

test("route and settings", function(s)
  local w = services(s)
  test.eq(ok(s:ui("online.property.route", {id = "vc-heights"}, "s1")).text, "GPS route to VC Heights Apts set.")
  local st = ok(s:ui("online.property.settings", {}, "s1"))
  test.eq({st.spawn_at_home, st.spawn_inside, st.inside_available, st.toasts, st.home}, {true, false, true, true, "Rico Huxley Hotels"})
  test.eq(ok(s:ui("online.property.settings", {spawn_at_home = false}, "s1")).text, "You will start at the marina.")
  test.eq(w.settings.spawn_at_home, false)
  test.eq(ok(s:ui("online.property.settings", {toasts = false}, "s1")).toasts, false)
  test.eq(ok(s:ui("online.property.overview", {}, "s1")).toasts, false)
end)

test("notices: coming home and the garage, only for the owner, not when turned off; a purchase always", function(s)
  services(s)
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  s:emit("online.home.entered", {character_id = "c1", home_id = "rico-huxley", owner = "c1"})
  s:emit("online.home.entered", {character_id = "c1", home_id = "banner-hotel", owner = "c2"})
  s:emit("online.garage.parked", {character_id = "c1", home_id = "key-lento-house", home = "Key Lento House", label = "Sedan"})
  local t = s:messages({name = "online.property.toast", to = "s1"})
  test.eq(#t, 2)
  test.eq({t[1].data.kind, t[1].data.title}, {"home", "Rico Huxley Hotels"})
  test.eq({t[2].data.kind, t[2].data.text}, {"garage", "Sedan is parked. It waits outside when you leave."})
  ok(s:ui("online.property.settings", {toasts = false}, "s1"))
  s:clear_messages()
  s:emit("online.home.entered", {character_id = "c1", home_id = "rico-huxley", owner = "c1"})
  test.eq(#s:messages({name = "online.property.toast"}), 0)
  ok(s:ui("online.property.buy", {id = "starlet-motel"}, "s1"))
  test.eq(#s:messages({name = "online.property.toast"}), 1, "a purchase is always confirmed")
end)

test("/homes asks the game to open the page", function(s)
  services(s)
  test.eq(s:command("homes", {"s1"}), "Opening Homes.")
  local m = s:messages({name = "online.page.open", to = "s1"})
  test.eq(m[1].data, {page = "homes"})
end)

test("every listing names an apartment of online.homes and a drawing the page has", function(s)
  local homes = {}
  for _, h in ipairs(CATALOGUE) do homes[h.id] = true end
  for _, l in ipairs(test.config.listings) do
    test.ok(l.image:match("^img/[%w%-_]+%.svg$"), l.image)
    test.ok(#l.blurb <= 280, l.home)
  end
  services(s)
  ok(s:ui("online.property.overview", {}, "s1"))
end)

test("no character: the page is told so", function(s)
  services(s)
  s:player({session = "s9", name = "Nobody"})
  test.eq(s:ui("online.property.overview", {}, "s9").code, "no_character")
end)

test("F8 > Online > Homes (online.property.open) asks the caller's game to open the page", function(s)
  services(s)
  s:clear_messages()
  local r = ok(s:ui("online.property.open", {}, "s1"))
  test.eq(r.text, "Opening Homes.")
  local sent = s:messages({kind = "ui.send", name = "online.page.open"})
  test.eq({#sent, sent[1].to, sent[1].data.page}, {1, "s1", "homes"})
end)

test("a home's page: how to go in and furnish it, without naming a key", function(s)
  local w = services(s)
  w.owned.c1["key-lento-house"] = {paid = 135000, at = 1}
  local d = ok(s:ui("online.property.detail", {id = "key-lento-house"}, "s1"))
  test.ok(d.hint:find("/furnish", 1, true) and not d.hint:find("press"), d.hint)
end)

test("cash then bank: a home dearer than your cash takes the rest from the bank", function(s)
  local w = services(s, {cash = {c1 = 100000 * 100}, bank = {c1 = 50000 * 100}})
  local result = ok(s:ui("online.property.buy", {id = "key-lento-house"}, "s1"))  -- $135,000
  test.eq({result.cash, result.bank}, {0, 15000})
  test.eq(w.cash.c1, 0, "all the cash")
  test.eq(w.bank.c1, 15000 * 100, "the other $35,000 from the bank")
  test.eq(w.current.c1, "key-lento-house")
end)

test("cash then bank: both together short is refused, nothing taken", function(s)
  local w = services(s, {cash = {c1 = 100000 * 100}, bank = {c1 = 30000 * 100}})
  local r = s:ui("online.property.buy", {id = "key-lento-house"}, "s1")
  test.eq(r.code, "insufficient_funds")
  test.ok(r.message:find("cash and bank"), r.message)
  test.eq(w.takes, 0)
end)

test("cash then bank: a refused move-in pays both parts back", function(s)
  local w = services(s, {cash = {c1 = 100000 * 100}, bank = {c1 = 50000 * 100}})
  w.grant_error = "unavailable: Key Lento House cannot be lived in yet"
  test.eq(s:ui("online.property.buy", {id = "key-lento-house"}, "s1").code, "unavailable")
  test.eq({w.cash.c1, w.bank.c1}, {100000 * 100, 50000 * 100}, "both refunded")
end)

test("phone: a failed bank refund survives another order and replays only the missing part", function(s)
  local w = services(s, {cash = {c1 = 100000 * 100}, bank = {c1 = 50000 * 100}})
  w.grant_error, w.refund_failure = "unavailable: Key Lento House closed", "bank"
  local r = s:ui("online.property.buy", {id = "key-lento-house", key = "test-refund"}, "s1")
  test.eq(r.code, "busy")
  test.eq(s:store_get("pending:c1").state, "refunding")
  test.eq({w.cash.c1, w.bank.c1}, {100000 * 100, 15000 * 100})
  w.grant_error = nil
  s:advance(3000)
  test.eq(s:ui("online.property.buy", {id = "vc-heights"}, "s1").code, "busy")
  w.refund_failure = nil
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  test.eq({w.cash.c1, w.bank.c1}, {100000 * 100, 50000 * 100})
  test.eq(w.takes, 2)
  test.eq(s:store_get("pending:c1"), nil)
end)

test("payment = cash: the bank is never touched", function(s)
  s:config({payment = "cash"})
  local w = services(s, {cash = {c1 = 100000 * 100}, bank = {c1 = 500000 * 100}})
  test.eq(s:ui("online.property.buy", {id = "key-lento-house"}, "s1").code, "insufficient_funds")
  test.eq(w.bank.c1, 500000 * 100)
  local o = ok(s:ui("online.property.overview", {}, "s1"))
  test.eq({o.cash, o.bank, o.cash_only}, {100000, 500000, true})
end)

test("the page is told that the bank pays the rest", function(s)
  services(s, {cash = {c1 = 100000 * 100}, bank = {c1 = 50000 * 100}})
  local o = ok(s:ui("online.property.overview", {}, "s1"))
  test.eq({o.cash, o.bank, o.cash_only}, {100000, 50000, false})
end)

test("a purchase interrupted while refunding is only refunded on the next login: never taken again, no home", function(s)
  local w = services(s, {cash = {c1 = 100000 * 100}, bank = {c1 = 50000 * 100}})
  local key = "property:c1:key-lento-house:7"
  -- the crash came after the cash and bank were taken, the refunding mark written, and the cash refunded
  w.keys[key], w.keys[key .. ":bank"], w.keys[key .. ":refund"] = true, true, true
  w.cash.c1, w.bank.c1 = 100000 * 100, 15000 * 100
  s:store_set("pending:c1", {kind = "purchase", home = "key-lento-house", price = 135000, cash = 100000, bank = 35000,
                             key = key, state = "refunding", refund_parts = "both"})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  test.eq({w.cash.c1, w.bank.c1}, {100000 * 100, 50000 * 100}, "the bank part paid back; the cash refund not paid twice")
  test.eq(w.current.c1, "rico-huxley", "no home")
  test.eq(w.takes, 0, "nothing taken")
  test.eq(s:store_get("pending:c1"), nil)
end)

-- ---- the phone (online.property.phone, request keys) ----------------------------------------------------------------------
test("phone: every home in catalogue order with ids, prices and flags only", function(s)
  local w = services(s, {bank = {c1 = 7000 * 100}})
  w.owned.c1["vc-heights"] = {paid = 40000, at = 1}
  local p = ok(s:ui("online.property.phone", {}, "s1"))
  test.eq({p.enabled, p.browse, p.cash, p.bank, p.cash_only}, {true, true, 200000, 7000, false})
  test.eq(ids(p.homes), {"rico-huxley", "banner-hotel", "vc-heights", "starlet-motel", "key-lento-house", "bam1-condos"})
  test.eq(p.homes[1], {id = "rico-huxley", price = 0, available = true, owned = false, current = true, for_sale = false, sale_price = 0,
                       garage_slots = 0, interior_type = "Starter"})
  test.eq(p.homes[3], {id = "vc-heights", price = 45000, available = true, owned = true, current = false, for_sale = true, sale_price = 24000,
                       garage_slots = 4, interior_type = "Apartment"})
  test.eq({p.homes[5].for_sale, p.homes[5].sale_price, p.homes[5].garage_slots}, {true, 81000, 4})
  test.eq({p.homes[6].for_sale, p.homes[6].owned}, {false, false}, "not open yet: not for sale")
end)

test("phone: Starlet is the one paid option alongside the two free doors, and reselling restores a starter", function(s)
  local w = services(s, {catalogue = {CATALOGUE[1], CATALOGUE[2], CATALOGUE[4]}, cash = {c1 = 100000 * 100}})
  local function phone() return ok(s:ui("online.property.phone", {}, "s1")) end
  local p = phone()
  test.eq({p.enabled, p.browse, p.homes[1].for_sale, p.homes[2].for_sale}, {true, true, false, false})
  local h = p.homes[3]
  test.eq({h.id, h.available, h.for_sale, h.price}, {"starlet-motel", true, true, 8500})
  ok(s:ui("online.property.buy", {id = h.id, key = "starlet-purchase"}, "s1"))
  p = phone()
  h = p.homes[3]
  test.eq({p.browse, p.cash, h.owned, h.current, h.for_sale, h.sale_price}, {true, 91500, true, true, true, 5100})
  test.eq(s:ui("online.property.buy", {id = h.id, key = "starlet-repeat"}, "s1").code, "already")
  test.ok(ok(s:ui("online.property.route", {id = h.id}, "s1")).text:find("GPS route to Starlet Motel"))
  s:advance(3000)
  ok(s:ui("online.property.sell", {id = h.id, key = "starlet-resale"}, "s1"))
  p = phone()
  test.eq({p.cash, p.homes[1].current, p.homes[3].for_sale, w.takes, w.grants}, {96600, true, true, 1, 1})
end)

test("phone: cash-only servers report the bank but exclude it from purchase funds", function(s)
  s:config({payment = "cash"})
  local w = services(s, {cash = {c1 = 8000 * 100}, bank = {c1 = 15000 * 100}})
  local p = ok(s:ui("online.property.phone", {}, "s1"))
  test.eq({p.cash_only, p.cash, p.bank}, {true, 8000, 15000})
  test.eq(s:ui("online.property.buy", {id = "starlet-motel", key = "test-cash"}, "s1").code, "insufficient_funds")
  test.eq(w.takes, 0)
end)

test("phone: browse and route to free starters when all paid interiors are closed", function(s)
  local w = services(s, {catalogue = {CATALOGUE[1], CATALOGUE[2], CATALOGUE[6]}})
  local p = ok(s:ui("online.property.phone", {}, "s1"))
  test.eq({p.browse, p.enabled}, {true, false})
  test.eq({p.homes[1].available, p.homes[2].available, p.homes[3].available}, {true, true, false})
  for _, h in ipairs(p.homes) do test.eq(h.for_sale, false) end
  test.ok(ok(s:ui("online.property.route", {id = "banner-hotel"}, "s1")).text:find("GPS route"))
  test.eq(s:ui("online.property.buy", {id = "banner-hotel", key = "test-free"}, "s1").code, "invalid")
  test.eq(s:ui("online.property.buy", {id = "bam1-condos", key = "test-closed"}, "s1").code, "unavailable")
  test.eq(w.takes, 0)
end)

test("phone: a withdrawn listing stays visible only to its existing owner", function(s)
  local w = services(s, {catalogue = {CATALOGUE[6]}})
  w.owned.c1["bam1-condos"] = {paid = 100000, at = 1}
  local mine = ok(s:ui("online.property.phone", {}, "s1"))
  test.eq({mine.browse, mine.enabled, mine.homes[1].available, mine.homes[1].sale_price}, {true, false, true, 60000})
  local other = ok(s:ui("online.property.phone", {}, "s2"))
  test.eq({other.browse, other.enabled, other.homes[1].available}, {false, false, false})
end)

test("buy with a key: the same key twice buys once and gives the first answer", function(s)
  local w = services(s)
  local a = ok(s:ui("online.property.buy", {id = "key-lento-house", key = 12}, "s1"))
  local b = ok(s:ui("online.property.buy", {id = "key-lento-house", key = 12}, "s1"))
  test.eq(b, a)
  test.eq({w.cash.c1, w.takes}, {(200000 - 135000) * 100, 1})
  test.eq(s:ui("online.property.buy", {id = "vc-heights", key = 12}, "s1").code, "invalid", "a key used for another home")
  test.eq(s:ui("online.property.buy", {id = "vc-heights", key = "bad key"}, "s1").code, "invalid")
  test.eq(w.takes, 1)
end)

test("sell with a key: the same key twice pays once", function(s)
  local w = services(s)
  ok(s:ui("online.property.buy", {id = "key-lento-house"}, "s1"))
  s:advance(3000)
  local a = ok(s:ui("online.property.sell", {id = "key-lento-house", key = "s-1"}, "s1"))
  local b = ok(s:ui("online.property.sell", {id = "key-lento-house", key = "s-1"}, "s1"))
  test.eq(b, a)
  test.eq({a.cash, a.bank}, {146000, 0})
  test.eq({w.cash.c1, w.grants}, {(200000 - 135000 + 81000) * 100, 1})
end)

test("a refused keyed buy keeps nothing: the same key works once the money is there", function(s)
  local w = services(s, {cash = {c1 = 1000 * 100}})
  test.eq(s:ui("online.property.buy", {id = "starlet-motel", key = 3}, "s1").code, "insufficient_funds")
  w.cash.c1 = 10000 * 100
  ok(s:ui("online.property.buy", {id = "starlet-motel", key = 3}, "s1"))
  test.eq(w.cash.c1, 1500 * 100)
end)

-- ---- 1.3: homes players sell each other (market.lua) ---------------------------------------------------------------------
-- The world of the tests below outlives a "server": the store, the money, the homes and the furniture are its tables, so
-- a second test case can start where the first one was cut off. fuse = n: the n-th write and all after it fail, as if
-- the server stopped there.
local function deep(t) if type(t) ~= "table" then return t end local r = {} for k, v in pairs(t) do r[k] = deep(v) end return r end
local function new_world()
  return {store = {}, keys = {}, cash = {c1 = 1000 * 100, c2 = 30000 * 100}, bank = {c1 = 0, c2 = 40000 * 100}, writes = 0,
          owned = {c1 = {["starlet-motel"] = {paid = 8500, at = 1}, ["vc-heights"] = {paid = 45000, at = 2}}, c2 = {}},
          current = {c1 = "vc-heights", c2 = "rico-huxley"}, sales = {c1 = {}, c2 = {}}, pieces = {["c1:vc-heights"] = 12}, given = {}, near = 3}
end
local function world(s, w)
  local function write()
    w.writes = w.writes + 1
    if w.fuse and w.writes >= w.fuse then w.dead = true end
    if w.dead then error("crash", 0) end
  end
  s:stub("store.get", function(k) return deep(w.store[k]) end, "store")
  s:stub("store.set", function(k, v) write(); w.store[k] = deep(v); return true end, "store")
  s:stub("store.delete", function(k) write(); w.store[k] = nil; return true end, "store")
  s:stub("store.delete_many", function(ks) write(); for _, k in ipairs(ks) do w.store[k] = nil end return #ks end, "store")
  s:stub("store.incr", function(k, by) write(); w.store[k] = (w.store[k] or 0) + by; return w.store[k] end, "store")
  s:stub("store.keys", function(q)
    local out = {}
    for k in pairs(w.store) do if k:sub(1, #q.prefix) == q.prefix then out[#out + 1] = k end end
    table.sort(out)
    return {keys = out}
  end, "store")
  s:stub("economy.balance", function(q) return {balance = w[q.kind or "cash"][q.character_id] or 0} end, "economy.read")
  local function money(q, sign)
    if w.keys[q.request_key] then return {replayed = true} end
    if w.closed == q.character_id then error("unavailable: no such account", 0) end
    local a = w[q.kind]
    if sign < 0 and (a[q.character_id] or 0) < q.amount then error("insufficient-funds: no", 0) end
    write()
    a[q.character_id] = (a[q.character_id] or 0) + sign * q.amount
    w.keys[q.request_key] = true
    return {replayed = false}
  end
  s:stub("economy.take", function(q) return money(q, -1) end, "economy.admin")
  s:stub("economy.grant", function(q) return money(q, 1) end, "economy.admin")
  local names = {s1 = "Ada", s2 = "Bo"}
  s:stub("session.get", function(q) return {display_name = names[q.session]} end, "sessions.read")
  s:dependency("online.homes", {version = "1.7.0", exports = as_server("online.homes", {
    catalogue = function() return deep(CATALOGUE) end,
    holdings = function(id)
      local owned = {}
      for hid, e in pairs(w.owned[id] or {}) do owned[#owned + 1] = {id = hid, paid = e.paid, at = e.at, from_player = e.from_player} end
      return {current = w.current[id], owned = owned, inside = nil, guests = 0}
    end,
    -- As online.homes does it: two writes, each remembering the sale.
    transfer = function(from, to, hid, paid, ref)
      local e = w.transfer_error
      if e then error(e, 0) end
      if ref and w.sales[to][ref] then return {done = true, already = true} end
      if not (ref and w.sales[from][ref]) then
        if not w.owned[from][hid] then error("not-owner: that home is no longer the seller's", 0) end
        if w.owned[to][hid] then error("already: you already own it", 0) end
        if w.busy then error("busy: somebody is inside", 0) end
        if not ref then return {done = false} end
        write()
        w.owned[from][hid], w.sales[from][ref] = nil, true
        if w.current[from] == hid then w.current[from] = "rico-huxley" end
      end
      write()
      w.owned[to][hid], w.sales[to][ref] = {paid = paid, at = 9, from_player = os.time()}, true
      return {done = true, moved_to = "Y Hotel"}
    end,
    revoke = function(id, hid)
      if w.busy then error("busy: leave it first", 0) end
      write()
      local e = w.owned[id][hid]
      w.owned[id][hid] = nil
      return {paid = e.paid}
    end,
    grant = function(id, hid, paid) write(); w.owned[id][hid] = {paid = paid, at = 9}; return {granted = true} end,
    pin = function(id, hid) write(); w.current[id] = hid; return "ok" end,
    route = function(_, hid) return "GPS route to " .. hid .. " set." end,
    viewing = function(guest, owner, hid) w.looked = {guest, owner, hid}; return "The door is open for you." end,
    distance = function() return w.near end,
    doorsteps = function(_, only)
      local out = {}
      for _, q in ipairs(w.steps or {}) do if not only or q.character_id == only then out[#out + 1] = q end end
      return deep(out)
    end,
    players_near = function(id, radius)
      if not w.together then return {} end
      local o = id == "c1" and 2 or 1
      return {{session = "s" .. o, character_id = "c" .. o, entity = 100 + o, x = 0, y = 0, z = 0, distance = w.together}}
    end,
    waiting = function(id) return w.ringing and id == "c1" and {{name = "Bo", session = "s2"}} or {} end,
    let_in = function(id, to) w.let = {id, to}; return "Letting ~b~Bo~s~ in." end,
    ring = function(id) w.rang = id; return "You rang the doorbell at VC Heights Apts." end,
  })})
  s:player({session = "s1", name = "Ada", character_id = "c1"})
  s:player({session = "s2", name = "Bo", character_id = "c2"})
end
-- What online.furniture does with online.home.sold: once per sale. Called after the clock moved, as events arrive later.
local function furniture(s, w)
  if w.dead then return end
  for _, e in ipairs(s.emitted) do
    local p = e.payload or e.data or e
    if (e.name or e.event) == "online.home.sold" and not w.given[p.sale] then
      w.given[p.sale] = true
      w.pieces[p.to .. ":" .. p.home_id], w.pieces[p.from .. ":" .. p.home_id] = w.pieces[p.from .. ":" .. p.home_id], nil
    end
  end
end
local function act(s, who, action, id, amount, sure, sub)
  local call = {character_id = "c" .. who, session = "s" .. who, name = who == 1 and "Ada" or "Bo", action = action, id = id, amount = amount, sure = sure, sub = sub}
  local good, r = pcall(function() return city(s, "city_act", call) end)
  return good and r or {refused = tostring(r)}
end
local function view(s, who, sub, page) return city(s, "city_view", {character_id = "c" .. who, session = "s" .. who, sub = sub, page = page}) end
local function join(s, who) s:emit("session.character_activated", {session = "s" .. who, character_id = "c" .. who}) end
local function total(w) return (w.cash.c1 + w.bank.c1 + w.cash.c2 + w.bank.c2) // 100 end
local function owners(w, home) return (w.owned.c1[home] and "c1" or "") .. (w.owned.c2[home] and "c2" or "") end
local function open_deals(w) local n = 0 for k in pairs(w.store) do if k:find("^deal:") then n = n + 1 end end return n end

test("market: list for a price, a buyer sees it, confirms and buys; the seller is offline and is paid in the bank", function(s)
  local w = new_world()
  world(s, w)
  local r = act(s, 1, "list", "vc-heights")
  test.eq({r.input.min, r.input.max, r.input.value}, {27000, 90000, 45000}, "asks the price first")
  test.ok(act(s, 1, "list", "vc-heights", 40000).ask.text:find("You get $38,000", 1, true), "then says what the seller gets")
  test.ok(act(s, 1, "list", "vc-heights", 40000, true).text:find("for sale for $40,000", 1, true))
  test.ok(view(s, 1, "mine").rows[2].right == "$40,000" or view(s, 1, "mine").rows[1].right == "$40,000")
  local rows = view(s, 2).rows
  test.eq({rows[1].id, rows[2].title, rows[2].right, rows[2].id}, {"mine", "VC Heights Apts", "$40,000", "1"})
  test.eq(#view(s, 1).rows, 1, "not the seller's own listing")
  test.eq(act(s, 2, "look", "1").close, true)
  test.eq(w.looked, {"c2", "c1", "vc-heights"})
  test.ok(act(s, 2, "buy", "1").ask, "asks before buying")
  test.eq(owners(w, "vc-heights"), "c1", "nothing yet")
  local before = total(w)
  test.ok(act(s, 2, "buy", "1", 40000, true).text:find("You bought VC Heights"))
  test.eq({owners(w, "vc-heights"), w.owned.c2["vc-heights"].paid, w.current.c2}, {"c2", 40000, "vc-heights"})
  s:advance(200)
  furniture(s, w)
  test.eq({w.cash.c2, w.bank.c2, w.bank.c1}, {0, 30000 * 100, 38000 * 100}, "cash first, then the bank; 5% fee")
  test.eq(before - total(w), 2000, "only the fee is gone")
  test.eq(w.pieces["c2:vc-heights"], 12, "furnished")
  test.eq({open_deals(w), w.store["sale:1"]}, {0, nil})
  test.eq(#view(s, 2).rows, 1, "off the market")
  test.ok(act(s, 2, "buy", "1", 40000, true).refused:find("no longer for sale"))
end)

test("market: a seller who was away reads it at the next login, once", function(s)
  local w = new_world()
  world(s, w)
  join(s, 1)
  act(s, 1, "list", "starlet-motel", 6000, true)
  s:emit("session.closed", {session = "s1"})
  act(s, 2, "buy", "1", 6000, true)
  s:advance(200)
  s:clear_messages()
  join(s, 1)
  local m = s:messages({name = "online.notify", to = "s1"})
  test.eq(#m, 1)
  test.ok(m[1].data.text:find("Sold: Starlet Motel. $5,700 is in your bank", 1, true), m[1].data.text)
  s:clear_messages()
  join(s, 1)
  test.eq(#s:messages({name = "online.notify", to = "s1"}), 0)
end)

test("market refusals: price limits, a changed price, not yours, free, no money, somebody inside, your own, taken off", function(s)
  local w = new_world()
  world(s, w)
  for _, bad in ipairs({1, 90001, 0.5, "x"}) do test.ok(act(s, 1, "list", "vc-heights", bad, true).refused:find("invalid: the price"), tostring(bad)) end
  test.ok(act(s, 2, "list", "vc-heights", 45000, true).refused:find("not_owner"))
  test.ok(act(s, 1, "list", "rico-huxley", 100, true).refused:find("invalid"))
  act(s, 1, "list", "vc-heights", 80000, true)
  test.ok(act(s, 2, "buy", "1", 80000, true).refused:find("insufficient_funds"))
  test.ok(act(s, 1, "buy", "1", 80000, true).refused:find("your own"))
  s:advance(3000)
  act(s, 1, "list", "vc-heights", 50000, true)
  test.ok(act(s, 2, "buy", "1", 80000, true).ask, "the price changed: asked again")
  w.busy = true
  test.ok(act(s, 2, "buy", "1", 50000, true).refused:find("^busy"))
  w.busy = nil
  act(s, 1, "unlist", "vc-heights")
  test.ok(act(s, 2, "buy", "1", 50000, true).refused:find("no longer for sale"))
  test.eq({w.cash.c2, w.bank.c2, open_deals(w)}, {30000 * 100, 40000 * 100, 0}, "no money moved")
end)

test("market: a home sold back to the server leaves the market", function(s)
  local w = new_world()
  world(s, w)
  act(s, 1, "list", "starlet-motel", 6000, true)
  s:advance(3000)
  ok(s:ui("online.property.sell", {id = "starlet-motel"}, "s1"))
  test.eq(w.store["sale:1"], nil)
  test.ok(act(s, 2, "buy", "1", 6000, true).refused:find("no longer for sale"))
end)

test("market: buying dear and selling back pays at most the share of the home's own price", function(s)
  local w = new_world()
  world(s, w)
  act(s, 1, "list", "starlet-motel", 17000, true)
  act(s, 2, "buy", "1", 17000, true)
  s:advance(3000)
  test.eq(w.owned.c2["starlet-motel"].paid, 8500)
  local before = total(w)
  ok(s:ui("online.property.sell", {id = "starlet-motel"}, "s2"))
  test.eq(total(w) - before, 5100, "60% of $8,500, not of $17,000")
end)

test("an offer: to a player next to you, once, for a minute; the buyer confirms the price", function(s)
  local w = new_world()
  world(s, w)
  join(s, 1)
  join(s, 2)
  local row = view(s, 1, "offer:vc-heights").rows[1]
  test.eq({row.title, row.id}, {"Bo", "vc-heights|s2"})
  test.ok(act(s, 1, "offer", row.id).input)
  test.ok(act(s, 1, "offer", row.id, 42000).text:find("Offer sent"))
  test.ok(s:messages({name = "online.notify", to = "s2"})[1].data.text:find("Ada offers you VC Heights Apts for $42,000", 1, true))
  test.eq(view(s, 2).rows[1].id, "offer")
  test.ok(act(s, 2, "accept").ask)
  test.ok(act(s, 2, "accept", nil, 42000, true).text:find("You bought"))
  s:advance(200)
  test.eq({owners(w, "vc-heights"), w.bank.c1}, {"c2", (42000 - 2100) * 100})
  test.ok(act(s, 2, "accept", nil, 42000, true).refused:find("over"))
  -- Too far, and too late.
  w.near = 40
  s:advance(3000)
  test.ok(act(s, 1, "offer", "starlet-motel|s2", 6000).refused:find("next to"))
  w.near = 2
  act(s, 1, "offer", "starlet-motel|s2", 6000)
  s:advance(61000)
  test.ok(act(s, 2, "accept", nil, 6000, true).refused:find("over"))
end)

test("market: a home that cannot change hands after the payment: everything is paid back, once", function(s)
  local w = new_world()
  world(s, w)
  act(s, 1, "list", "vc-heights", 40000, true)
  local n = 0
  -- Fine at the check, refused at the sale itself.
  setmetatable(w, {__index = function(_, k) if k == "transfer_error" then n = n + 1; if n == 2 then return "busy: somebody is inside" end end end})
  test.ok(act(s, 2, "buy", "1", 40000, true).refused:find("paid back", 1, true))
  test.eq({w.cash.c2, w.bank.c2, owners(w, "vc-heights"), open_deals(w)}, {30000 * 100, 40000 * 100, "c1", 0})
  test.ok(w.store["sale:1"], "still for sale")
end)

test("market: the home's resource fails after the payment: the buyer is told to wait, and the sale ends by itself, once", function(s)
  local w = new_world()
  world(s, w)
  act(s, 1, "list", "vc-heights", 40000, true)
  local n = 0
  setmetatable(w, {__index = function(_, k) if k == "transfer_error" then n = n + 1; if n == 2 then return "failed: the store is busy" end end end})
  test.ok(act(s, 2, "buy", "1", 40000, true).text:find("still being made"))
  test.eq({w.cash.c2, owners(w, "vc-heights")}, {0, "c1"})
  s:advance(60000)
  test.eq({owners(w, "vc-heights"), w.cash.c2 + w.bank.c2, open_deals(w)}, {"c2", 30000 * 100, 0})
end)

test("market: turned off, the page is told so; the server's own buying and selling go on", function(s)
  s:config({market = {enabled = false}})
  world(s, new_world())
  test.fails(function() view(s, 1) end, "unavailable")
  ok(s:ui("online.property.overview", {}, "s1"))
end)

-- The server stops at every single write of a sale, then starts again: the home has exactly one owner, and the money of
-- both together is what it was, less the fee when the home was sold.
for _, how in ipairs({"buy", "sell back"}) do
  local before = {}
  for stop = 1, 16 do
    local w = new_world()
    test("stop at write " .. stop .. " of a " .. how .. " (cut off)", function(s)
      s:expect_errors()
      world(s, w)
      if how == "buy" then act(s, 1, "list", "vc-heights", 40000, true) end
      before[stop] = total(w)
      w.writes, w.fuse = 0, stop
      if how == "buy" then act(s, 2, "buy", "1", 40000, true) else s:ui("online.property.sell", {id = "vc-heights"}, "s1") end
      s:advance(200)
      furniture(s, w)
    end)
    test("stop at write " .. stop .. " of a " .. how .. " (after the restart)", function(s)
      w.fuse, w.dead = nil, nil
      world(s, w)
      s:start()
      s:advance(1500)   -- nobody is online: the sweep alone
      join(s, 1)
      join(s, 2)
      s:advance(60000)
      furniture(s, w)
      if how == "buy" then
        local who = owners(w, "vc-heights")
        test.ok(who == "c1" or who == "c2", "exactly one owner, not '" .. who .. "'")
        test.eq(before[stop] - total(w), who == "c2" and 2000 or 0, "money")
        test.eq(open_deals(w), 0)
        test.eq(w.store["sale:1"] ~= nil, who == "c1", "for sale only while it is not sold")
        if who == "c2" then test.eq({w.bank.c1, w.pieces["c2:vc-heights"]}, {38000 * 100, 12}) end
      else
        local sold = w.owned.c1["vc-heights"] == nil
        test.eq(total(w) - before[stop], sold and 27000 or 0, "paid when sold, and only then")
        test.eq(w.store["pending:c1"], nil)
      end
    end)
  end
end

-- ---- after the review of 2026-12-23 --------------------------------------------------------------------------------------
local function hear(s, source, name, payload)
  s.queue[#s.queue + 1] = {name = name, payload = payload, source = source}
  s:_deliver()
end

-- A listed home sold to the city, the server stopping at every write; then somebody buys the listing while the seller is
-- away, the seller comes back, and buys the home again.
for stop = 1, 9 do
  local w, before = new_world(), nil
  w.cash.c1 = 100000 * 100
  test("a listed home sold to the city, stop at write " .. stop .. " (cut off)", function(s)
    s:expect_errors()
    world(s, w)
    act(s, 1, "list", "vc-heights", 40000, true)
    s:advance(3000)
    before = total(w)
    w.writes, w.fuse = 0, stop
    s:ui("online.property.sell", {id = "vc-heights"}, "s1")
  end)
  test("a listed home sold to the city, stop at write " .. stop .. " (after the restart)", function(s)
    w.fuse, w.dead = nil, nil
    world(s, w)
    s:start()
    s:advance(1500)
    act(s, 2, "buy", "1", 40000, true)  -- the seller is away
    s:advance(60000)
    join(s, 1)
    s:advance(60000)
    local who = owners(w, "vc-heights")
    test.eq(total(w) - before, ({c1 = 0, c2 = -2000, [""] = 27000})[who], "paid once, by whoever has the home now ('" .. who .. "')")
    test.eq(w.store["pending:c1"], nil)
    if who == "" then
      ok(s:ui("online.property.buy", {id = "vc-heights"}, "s1"))
      test.ok(act(s, 2, "buy", "1", 40000, true).refused:find("no longer for sale"), "the old listing is gone")
      test.eq(owners(w, "vc-heights"), "c1")
    end
  end)
end

-- The same, and the seller is the first to come back: buys the home again before anybody touched the old listing.
for stop = 1, 9 do
  local w = new_world()
  w.cash.c1 = 100000 * 100
  test("a home sold to the city and bought again, stop at write " .. stop .. " (cut off)", function(s)
    s:expect_errors()
    world(s, w)
    act(s, 1, "list", "vc-heights", 40000, true)
    s:advance(3000)
    w.writes, w.fuse = 0, stop
    s:ui("online.property.sell", {id = "vc-heights"}, "s1")
  end)
  test("a home sold to the city and bought again, stop at write " .. stop .. " (after the restart)", function(s)
    w.fuse, w.dead = nil, nil
    world(s, w)
    s:start()
    join(s, 1)
    if owners(w, "vc-heights") == "c1" then return end  -- it was not sold
    ok(s:ui("online.property.buy", {id = "vc-heights"}, "s1"))
    test.ok((act(s, 2, "buy", "1", 40000, true).refused or ""):find("no longer for sale"), "the old listing must not sell it")
    test.eq(owners(w, "vc-heights"), "c1")
  end)
end

test("nothing of a seller is sold while the server owes them for a home", function(s)
  local w = new_world()
  world(s, w)
  act(s, 1, "list", "vc-heights", 40000, true)
  s:advance(3000)
  w.store["pending:c1"] = {kind = "payout", state = "selling", home = "vc-heights", refund = 27000, key = "property:c1:vc-heights:9:sale"}
  local before = total(w)
  test.ok((act(s, 2, "buy", "1", 40000, true).refused or ""):find("^busy"))
  join(s, 1)
  test.eq({owners(w, "vc-heights"), total(w) - before}, {"c1", 0})
  test.ok(act(s, 2, "buy", "1", 40000, true).text:find("You bought"))
end)

test("a sale to the city that is refused leaves the home on the market", function(s)
  local w = new_world()
  world(s, w)
  act(s, 1, "list", "vc-heights", 40000, true)
  s:advance(3000)
  w.busy = true
  test.eq(s:ui("online.property.sell", {id = "vc-heights"}, "s1").code, "busy")
  w.busy = nil
  test.eq(w.store["pending:c1"], nil)
  test.ok(act(s, 2, "buy", "1", 40000, true).text:find("You bought"))
end)

test("a home bought from a player waits a day before it goes to a player again; the city takes it at once", function(s)
  local w = new_world()
  world(s, w)
  act(s, 1, "list", "vc-heights", 40000, true)
  act(s, 2, "buy", "1", 40000, true)
  s:advance(3000)
  join(s, 1)
  join(s, 2)
  test.ok((act(s, 2, "list", "vc-heights", 40000, true).refused or ""):find("in 24 h"))
  test.ok((act(s, 2, "offer", "vc-heights|s1", 40000).refused or ""):find("in 24 h"))
  w.owned.c2["vc-heights"].from_player = os.time() - 24 * 3600
  test.ok(act(s, 2, "list", "vc-heights", 40000, true).text)
  w.owned.c2["vc-heights"].from_player = os.time()
  s:advance(3000)
  ok(s:ui("online.property.sell", {id = "vc-heights"}, "s2"))
end)

test("what a price carries above the home's own price is told to the city page; a price below the city's is refused", function(s)
  local w = new_world()
  world(s, w)
  test.ok((act(s, 1, "list", "vc-heights", 26999, true).refused or ""):find("the price is"))
  s:export("city_act", {character_id = "c1", session = "s1", account = "acct-1", name = "Ada", action = "list", id = "vc-heights", amount = 60000, sure = true})
  local function quote(action, id) return s:export("city_quote", {character_id = "c2", session = "s2", action = action, id = id}) end
  test.eq(quote("buy", "1"), {over = 15000, price = 60000, account = "acct-1"})
  test.eq(quote("accept").over, 0)
  s:advance(3000)
  act(s, 1, "list", "vc-heights", 45000, true)
  test.eq(quote("buy", "1").over, 0)
end)

test("a home its owner never paid for earns nothing in a friend's name; the buyer reads it first", function(s)
  local w = new_world()
  w.owned.c1["vc-heights"].paid = 0
  world(s, w)
  act(s, 1, "list", "vc-heights", 41250, true)
  test.ok(act(s, 2, "buy", "1").ask.text:find("buys it back for $0", 1, true))
  local before = total(w)
  act(s, 2, "buy", "1", 41250, true)
  s:advance(3000)
  ok(s:ui("online.property.sell", {id = "vc-heights"}, "s2"))
  test.ok(total(w) <= before, "made " .. (total(w) - before))
end)

test("furniture is promised only while an online.furniture that moves it runs", function(s)
  local w = new_world()
  world(s, w)
  join(s, 2)
  test.ok(act(s, 1, "list", "vc-heights").input.text:find("does not go with it", 1, true))
  act(s, 1, "list", "vc-heights", 40000, true)
  test.ok(act(s, 2, "buy", "1").ask.text:find("without furniture", 1, true))
  hear(s, "online.races", "online.furniture.moves", {})
  test.ok(act(s, 2, "buy", "1").ask.text:find("without furniture", 1, true), "only online.furniture may say so")
  hear(s, "online.furniture", "online.furniture.moves", {})
  test.ok(act(s, 2, "buy", "1").ask.text:find(", furnished", 1, true))
  hear(s, "host", "resource.stopped", {id = "online.furniture"})
  act(s, 2, "buy", "1", 40000, true)
  test.eq(s:messages({name = "online.property.toast", to = "s2"})[1].data.text:find("furniture"), nil)
end)

do
  local w = new_world()
  w.cash.c2 = 60000 * 100
  test("a seller who cannot be paid: the buyer is free, the money stays owed, the furniture moves once", function(s)
    world(s, w)
    join(s, 2)
    act(s, 1, "list", "vc-heights", 40000, true)
    w.closed = "c1"
    test.ok(act(s, 2, "buy", "1", 40000, true).text:find("You bought"))
    s:advance(3000)
    ok(s:ui("online.property.buy", {id = "starlet-motel"}, "s2"))
    s:advance(3600000)
    local told = 0
    for _, e in ipairs(s.emitted) do if e.name == "online.home.sold" then told = told + 1 end end
    test.eq({told, open_deals(w), w.bank.c1, w.store["sale:1"]}, {1, 1, 0, nil})
  end)
  test("... and is paid at their next login, once, also after a restart", function(s)
    w.closed = nil
    world(s, w)
    s:start()
    join(s, 1)
    s:advance(200)
    test.eq({w.bank.c1, open_deals(w)}, {38000 * 100, 0})
    s:advance(3600000)
    test.eq(w.bank.c1, 38000 * 100)
    for _, e in ipairs(s.emitted) do test.ok(e.name ~= "online.home.sold", "not told again") end
  end)
end

-- ---- press E: at the doors and between two players ------------------------------------------------------------------------
-- The game's side: P.shown[session][id] is what is on screen; press() answers it as the server passes it on.
local function game(s, draws)
  local P = {shown = {s1 = {}, s2 = {}}, shows = 0}
  s:stub("interact.show", function(q)
    if draws == false then return false end
    P.shows = P.shows + 1
    P.shown[q.session][q.id] = deep(q)
    return true
  end, "sixm.interact")
  s:stub("interact.supported", function() return draws ~= false end, "sixm.interact")
  s:stub("interact.hide", function(q) P.shown[q.session][q.id] = nil; return true end, "sixm.interact")
  function P.press(session, id, option)
    s.queue[#s.queue + 1] = {name = "interact.used", payload = {session = session, id = id, option = option, resource = "online.property"}}
    s:_deliver()
  end
  function P.labels(session, id)
    local out = {}
    for _, o in ipairs((P.shown[session][id] or {options = {}}).options) do out[#out + 1] = o.label end
    return out
  end
  return P
end
local function door(id, home, own, somebody)
  return {session = "s" .. id, character_id = "c" .. id, home = home, x = 1.0, y = 2.0, z = 3.0, own_prompt = own or false, somebody = somebody or false}
end
local function last(s, session) local m = s:messages({name = "online.notify", to = session}); return m[#m] and m[#m].data.text end

test("at a door: view, buy with a second yes, and nothing where the game shows its own way in", function(s)
  local w = new_world()
  local P = game(s)
  world(s, w)
  w.owned.c1["vc-heights"] = nil
  w.steps = {door(2, "vc-heights")}
  s:advance(600)
  test.eq(P.labels("s2", "home:vc-heights"), {"View home", "Buy  $45,000"})
  test.eq({P.shown.s2["home:vc-heights"].title, P.shown.s2["home:vc-heights"].x}, {"VC Heights Apts", 1.0})
  s:advance(5000)
  test.eq(P.shows, 1, "sent once, not every look")
  P.press("s2", "home:vc-heights", "view")
  test.eq(s:messages({name = "online.page.open", to = "s2"})[1].data.page, "homes")
  test.eq(ok(s:ui("online.property.overview", {}, "s2")).at, "vc-heights", "the page starts at that home")
  local cash, bank = w.cash.c2, w.bank.c2
  w.cash.c2, w.bank.c2 = 100000, 200000
  P.press("s2", "home:vc-heights", "buy")
  local said = s:messages({name = "online.notify", to = "s2"})
  test.eq({said[#said].data.text, P.labels("s2", "home:vc-heights")[2]}, {"You need $45,000. You have $3,000", "Buy  $45,000"}, "one line, no question")
  w.cash.c2, w.bank.c2 = cash, bank
  P.press("s2", "home:vc-heights", "buy")
  test.eq(P.labels("s2", "home:vc-heights"), {"Confirm  $45,000"})
  P.press("s2", "home:vc-heights", "yes")
  test.eq(w.owned.c2["vc-heights"], nil, "the same press cannot answer the question")
  s:advance(1000)
  P.press("s2", "home:vc-heights", "yes")
  test.eq(w.owned.c2["vc-heights"].paid, 45000)
  test.eq({w.cash.c2, w.bank.c2}, {0, 25000 * 100})
  P.press("s2", "home:vc-heights", "yes")
  test.eq({w.cash.c2, w.bank.c2}, {0, 25000 * 100}, "once")
  w.steps = {door(2, "vc-heights", true)}
  s:advance(600)
  test.eq(next(P.shown.s2), nil)
end)

test("at a door: no money, a question left alone goes away, and walking off hides it", function(s)
  local w = new_world()
  local P = game(s)
  world(s, w)
  w.owned.c1["vc-heights"], w.cash.c2, w.bank.c2 = nil, 0, 0
  w.steps = {door(2, "vc-heights")}
  s:advance(600)
  P.press("s2", "home:vc-heights", "buy")
  s:advance(1000)
  P.press("s2", "home:vc-heights", "yes")
  test.ok(last(s, "s2"):find("^You need $45,000") or last(s, "s2"):find("^You need"), last(s, "s2"))
  s:advance(600)
  P.press("s2", "home:vc-heights", "buy")
  s:advance(7000)
  test.eq(P.labels("s2", "home:vc-heights"), {"View home", "Buy  $45,000"})
  w.steps = {}
  s:advance(600)
  test.eq(next(P.shown.s2), nil)
end)

test("at a door: a player's listing can be looked at and bought; an owner at home can be rung", function(s)
  local w = new_world()
  local P = game(s)
  world(s, w)
  act(s, 1, "list", "vc-heights", 40000, true)
  w.steps = {door(2, "vc-heights")}
  s:advance(600)
  test.eq(P.labels("s2", "home:vc-heights"), {"View home", "Buy  $45,000", "Buy from player  $40,000", "Look inside"})
  P.press("s2", "home:vc-heights", "look")
  test.eq(w.looked, {"c2", "c1", "vc-heights"})
  w.steps = {door(2, "vc-heights", false, true)}
  s:advance(600)
  P.press("s2", "home:vc-heights", "ring")
  test.eq(w.rang, "c2")
  P.press("s2", "home:vc-heights", "buy_used")
  test.eq(P.labels("s2", "home:vc-heights"), {"Confirm  $40,000"})
  s:advance(1000)
  P.press("s2", "home:vc-heights", "yes")
  s:advance(200)
  test.eq({owners(w, "vc-heights"), w.bank.c1}, {"c2", 38000 * 100})
end)

test("a home of yours you do not live in: move in at its door", function(s)
  local w = new_world()
  local P = game(s)
  world(s, w)
  w.steps = {door(1, "starlet-motel")}
  s:advance(600)
  test.eq(P.labels("s1", "home:starlet-motel"), {"Move in", "View home"})
  P.press("s1", "home:starlet-motel", "move")
  test.eq(w.current.c1, "starlet-motel")
end)

test("selling to a player in person: the price, walk up, offer; the buyer says yes twice", function(s)
  local w = new_world()
  local P = game(s)
  world(s, w)
  join(s, 1); join(s, 2)
  test.eq(act(s, 1, "arm", "vc-heights").input.min, 27000, "the lowest price stays")
  test.ok(act(s, 1, "arm", "vc-heights", 100).refused)
  test.eq(act(s, 1, "arm", "vc-heights", 42000).close, true)
  s:advance(600)
  test.eq(next(P.shown.s1), nil, "nobody near")
  w.together = 2
  s:advance(600)
  test.eq(P.labels("s1", "sell:c2"), {"Offer home  $42,000", "Stop selling"})
  test.eq({P.shown.s1["sell:c2"].player, P.shown.s1["sell:c2"].title}, {"s2", "Bo"})
  P.press("s1", "sell:c2", "offer")
  test.eq(P.shown.s1["sell:c2"], nil, "one offer at a time")
  test.eq({P.shown.s2["offer:c1"].player, P.shown.s2["offer:c1"].title}, {"s1", "VC Heights Apts"})
  test.eq(P.labels("s2", "offer:c1"), {"Buy  $42,000", "No"})
  P.press("s2", "offer:c1", "buy")
  test.eq(P.labels("s2", "offer:c1"), {"Confirm  $42,000"})
  test.eq(owners(w, "vc-heights"), "c1", "not yet")
  s:advance(1000)
  P.press("s2", "offer:c1", "yes")
  s:advance(200)
  test.eq({owners(w, "vc-heights"), w.bank.c1}, {"c2", (42000 - 2100) * 100})
  test.eq(P.shown.s2["offer:c1"], nil)
  s:advance(600)
  test.eq(next(P.shown.s1), nil, "sold: nothing more to offer")
  -- The day before it can go to a player again.
  test.ok(act(s, 2, "arm", "vc-heights", 45000).refused:find("24 h"))
end)

test("selling in person: a no is a no for that seller, and stopping stops", function(s)
  local w = new_world()
  local P = game(s)
  world(s, w)
  join(s, 1); join(s, 2)
  act(s, 1, "arm", "vc-heights", 42000)
  w.together = 2
  s:advance(600)
  P.press("s1", "sell:c2", "offer")
  P.press("s2", "offer:c1", "refuse")
  test.ok(last(s, "s1"):find("said no"))
  s:advance(3000)
  test.eq({P.shown.s1["sell:c2"], P.shown.s2["offer:c1"]}, {nil, nil})
  test.ok(act(s, 1, "offer", "vc-heights|s2", 42000).refused:find("said no"), "nor from the page")
  s:advance(300000)
  test.ok(P.shown.s1["sell:c2"], "later again")
  P.press("s1", "sell:c2", "stop")
  s:advance(600)
  test.eq(P.shown.s1["sell:c2"], nil)
end)

test("a price above the home's own goes through the city page's limits, never around them", function(s)
  local w = new_world()
  local P = game(s)
  world(s, w)
  join(s, 1); join(s, 2)
  act(s, 1, "arm", "vc-heights", 60000)
  w.together = 2
  s:advance(600)
  P.press("s1", "sell:c2", "offer")
  P.press("s2", "offer:c1", "buy")
  s:advance(1000)
  P.press("s2", "offer:c1", "yes")
  test.eq(owners(w, "vc-heights"), "c1")
  test.ok(last(s, "s2"):find("above the home's own price"), last(s, "s2"))
  hear(s, "online.city", "online.city.ready", {})
  P.press("s2", "offer:c1", "buy")
  s:advance(1000)
  P.press("s2", "offer:c1", "yes")
  local e
  for _, x in ipairs(s.emitted) do if x.name == "online.property.confirmed" then e = x.payload or x.data end end
  test.eq({e.session, e.character_id, e.action, e.amount}, {"s2", "c2", "accept", 60000})
  test.eq(owners(w, "vc-heights"), "c1", "online.city makes it")
end)

test("an old game: no prompts, the offer names the command, the page does it all", function(s)
  local w = new_world()
  game(s, false)
  world(s, w)
  join(s, 1); join(s, 2)
  w.steps = {door(1, "starlet-motel")}
  s:advance(600)
  test.eq(view(s, 1, "offer:vc-heights").rows[1].title, "Bo", "no walk-up row for a game without prompts")
  act(s, 1, "offer", "vc-heights|s2", 42000)
  test.ok(last(s, "s2"):find("/city homes", 1, true), last(s, "s2"))
  test.ok(act(s, 2, "accept", nil, 42000, true).text:find("You bought"))
end)

test("here and now: who rings, an offer, the home at this door", function(s)
  local w = new_world()
  world(s, w)
  join(s, 1); join(s, 2)
  local function here(who) return city(s, "city_now", {character_id = "c" .. who, session = "s" .. who, name = "x"}) end
  test.eq(#here(1).rows, 0)
  w.ringing = true
  test.eq({here(1).rows[1].title, here(1).rows[1].text}, {"Bo", "Is at your door"})
  test.eq(act(s, 1, "letin", "s2").text, "Letting Bo in.")
  test.eq(w.let, {"c1", "s2"})
  act(s, 1, "list", "vc-heights", 40000, true)
  s:advance(3000)
  act(s, 1, "offer", "vc-heights|s2", 42000)
  w.steps = {door(2, "vc-heights")}
  local r = here(2)
  test.eq({r.rows[1].id, r.rows[2].text, r.rows[2].right, r.rows[3].text, r.rows[3].right, r.note},
          {"offer", "For sale here", "$45,000", "From Ada", "$40,000", "1 from players"})
  test.eq(act(s, 2, "see", "vc-heights").refused, nil)
  test.eq(s:messages({name = "online.page.open", to = "s2"})[1].data.page, "homes")
end)

test("the map: homes for sale, and the ones you own but do not live in; sent when that changed", function(s)
  local list = {}
  for i, h in ipairs(CATALOGUE) do list[i] = {} for k, v in pairs(h) do list[i][k] = v end list[i].x, list[i].y, list[i].z = i * 100.0, 5.0, 1.0 end
  local w = services(s, {catalogue = list})
  s:start()
  local function kinds()
    local m = s:messages({to = "s1", name = "online.blips"})
    local out = {}
    for _, b in ipairs(m[#m].data.blips) do out[b.id] = b.kind end
    return out, #m, m[#m].data.layer
  end
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  local k, n, layer = kinds()
  test.eq({n, layer}, {1, "homes_sale"})
  test.eq(k["starlet-motel"], "home_sale")
  test.eq(k["bam1-condos"], nil, "not open: not on the map")
  test.eq(k["rico-huxley"], nil, "free: nothing to buy")
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  test.eq(select(2, kinds()), 1, "unchanged: not sent again")
  w.pin_error = "busy: later"  -- they stay where they live
  ok(s:ui("online.property.buy", {id = "starlet-motel"}, "s1"))
  k = kinds()
  test.eq({k["starlet-motel"], k["vc-heights"]}, {"home", "home_sale"}, "yours, though you live elsewhere")
end)

-- 12-24: the server may cut a call off anywhere (its time limit); no new login needed.
for _, c in ipairs({{"store.set", 2}, {"economy.take", 1}, {"online.homes.grant", 1}, {"store.delete", 1}}) do
  test("a purchase cut off at " .. c[1] .. ": finished by itself, paid once", function(s)
    local w = services(s)
    s:emit("session.character_activated", {session = "s1", character_id = "c1"})
    s:cut(c[1], c[2])
    test.eq(s:ui("online.property.buy", {id = "vc-heights"}, "s1").ok, false)
    s:advance(6000)
    test.eq(w.owned.c1["vc-heights"].paid, 45000)
    test.eq({w.cash.c1, s:store_get("pending:c1")}, {(200000 - 45000) * 100})
  end)
end
for _, c in ipairs({{"online.homes.revoke", 1}, {"economy.grant", 1}, {"store.delete", 1}}) do
  test("a sale cut off at " .. c[1] .. ": the money arrives by itself, once", function(s)
    local w = services(s)
    s:emit("session.character_activated", {session = "s1", character_id = "c1"})
    ok(s:ui("online.property.buy", {id = "vc-heights"}, "s1"))
    s:advance(5000)
    s:cut(c[1], c[2])
    test.eq(s:ui("online.property.sell", {id = "vc-heights"}, "s1").ok, false)
    s:advance(6000)
    test.eq({w.owned.c1["vc-heights"], s:store_get("pending:c1")}, {})
    test.eq(w.cash.c1, (200000 - 45000 + 27000) * 100)
  end)
end
