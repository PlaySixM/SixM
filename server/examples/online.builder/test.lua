-- Tests of online.builder: sixm-server --test-resource server/examples/online.builder
-- fixtures.lua is written from tests/data/house_plans, which the page (tests/house-plans.cjs) and the game's generator are held to as well.
local P = dofile("plan.lua")
local FIXTURES = dofile("fixtures.lua")
local DOLLAR = 100

-- ---- a world: two lots side by side facing north, three players, an economy (cents) ----------------------------------------------
-- bay: corner (100, 200), 24 m wide, 20 m deep. hill: turned 90 degrees (you look east), 1 km away.
local LOTS = {
  {id = "bay", label = "Bay View", x = 100, y = 200, z = 10, heading = 0, w = 12, h = 10, price = 50000},
  {id = "hill", label = "Hill Top", x = 1100, y = 200, z = 40, heading = 90, w = 8, h = 8, price = 0},
}
local ROOMS = {bay = {x = 112, y = 198, z = 10}, away = {x = 5000, y = 0, z = 0}, hill = {x = 1098, y = 192, z = 40}}
local function world(s, opts)
  opts = opts or {}
  local w = {cash = opts.cash or {c1 = 200000 * DOLLAR, c2 = 200000 * DOLLAR, c3 = 0}, bank = opts.bank or {}, keys = {}, moves = {}, pose = {}, prompts = {}, fail = {}}
  local conf = {enabled = true, lots = opts.lots or LOTS, max_lots = 1}
  for k, v in pairs(opts.config or {}) do conf[k] = v end
  s:config(conf)
  local function purse(q) return q.kind == "bank" and w.bank or w.cash end
  s:stub("economy.balance", function(q) return {balance = purse(q)[q.character_id] or 0} end, "economy.read")
  local function move(q, sign)
    if w.fail.economy then error("unavailable: the economy is away", 0) end
    test.ok(math.type(q.amount) == "integer" and q.amount > 0, "whole cents")
    test.ok(type(q.request_key) == "string", "every move has a key")
    if w.keys[q.request_key] then return {replayed = true} end
    local p = purse(q)
    if sign < 0 and (p[q.character_id] or 0) < q.amount then error("insufficient-funds: not enough", 0) end
    p[q.character_id] = (p[q.character_id] or 0) + sign * q.amount
    w.keys[q.request_key] = true
    w.moves[#w.moves + 1] = {q.character_id, q.kind, sign * q.amount // DOLLAR}
    return {replayed = false}
  end
  s:stub("economy.take", function(q) return move(q, -1) end, "economy.admin")
  s:stub("economy.grant", function(q) return move(q, 1) end, "economy.admin")
  s:stub("world.player_pose", function(q) return w.pose[q.session] end, "world.read")
  s:stub("session.list", function()
    local out = {}
    for sess, p in pairs(s.players) do out[#out + 1] = {session = sess, character_id = p.character_id, display_name = p.display_name, state = "active"} end
    return out
  end, "sessions.read")
  s:stub("players.status", function(q) return {role = q.session == "s1" and "owner" or "player"} end, "sixm.players.status")
  s:stub("players.allowed", function(q) return q.session == "s3" and q.permission == "sixm.builder" end, "sixm.players.permissions")
  s:stub("interact.show", function(q) w.prompts[q.session .. " " .. q.id] = q.options[1].label; return true end, "sixm.interact")
  s:stub("interact.hide", function(q) w.prompts[q.session .. " " .. q.id] = nil; return true end, "sixm.interact")
  -- The store, with a disk that can be full: w.fail.store = how many set_many calls from now on go through before the rest fail.
  local function put(k, v) s.store[k] = {value = v} end
  s:stub("store.set_many", function(t)
    if w.fail.store then
      if w.fail.store <= 0 then error("store: disk full", 0) end
      w.fail.store = w.fail.store - 1
    end
    for k, v in pairs(t) do put(k, v) end
    return true
  end, "store")
  for n, name in ipairs({"Ada", "Bo", "Cy"}) do
    if n <= (opts.players or 3) then
      s:player({session = "s" .. n, name = name, character_id = "c" .. n})
      w.pose["s" .. n] = ROOMS.bay
    end
  end
  return w
end
local function ok(r) test.ok(r.ok, (r.code or "") .. ": " .. (r.message or "") .. " " .. tostring(r.error or "")); return r.result end
local function code(r) test.ok(not r.ok, "expected a refusal"); return r.code end
local function ui(s, name, params, session) s:advance(1100); return s:ui("online.builder." .. name, params or {}, session or "s1") end
local serial = 0
-- Sends a text up in parts, as the page does; returns its id.
local function upload(s, text, session, size)
  serial = serial + 1
  size = size or 2300
  local parts = math.max(1, math.ceil(#text / size))
  for n = 1, parts do ok(s:ui("online.builder.part", {id = "u" .. serial, part = n, parts = parts, text = text:sub((n - 1) * size + 1, n * size)}, session or "s1")) end
  return "u" .. serial
end
local function save(s, text, session, floor) return ui(s, "save", {id = upload(s, text, session), floor = floor or 10.2}, session) end
local function fixture(name) for _, f in ipairs(FIXTURES) do if f.name == name then return f end end error("no fixture " .. name) end
local function house(id) return fixture("preset: " .. id).text end
local ONE, TWO = house("One room"), house("Two rooms")
local function own(s, session) ok(ui(s, "buy", {}, session)); ok(ui(s, "build", {}, session)) end
local function dollars(w, id) return ((w.cash[id] or 0) + (w.bank[id] or 0)) // DOLLAR end
local function got(s, name, to)
  local out = {}
  for _, m in ipairs(s:messages({kind = "ui.send", name = "online.builder." .. name, to = to})) do out[#out + 1] = m.data end
  return out
end
-- Everything one message may hold is 4096 bytes: a careful upper count of its JSON.
local function size(v)
  if type(v) == "string" then return #v + 2 + select(2, v:gsub('["\\]', "")) end
  if type(v) ~= "table" then return #tostring(v) end
  local n = 2
  for k, x in pairs(v) do n = n + (type(k) == "string" and #k + 3 or 0) + size(x) + 1 end
  return n
end
local function pieces(text) return P.pieces((P.read(text))) end
local PIECE = 25

-- ---- the document ------------------------------------------------------------------------------------------------------------------
test("the document: the same text, rooms, pieces and problems as the page and the game", function()
  test.ok(#FIXTURES >= 27, "fixtures")
  for _, f in ipairs(FIXTURES) do
    local raw = P.decode(f.doc)
    if f.refused then test.ok(raw == nil or P.shape(raw), f.name)
    else
      test.eq(P.shape(raw), nil, f.name)
      local doc = P.clean(raw)
      test.eq(P.text(doc), f.text, f.name)
      local A, rooms = P.analyse(doc), {}
      for n, L in ipairs(A) do
        rooms[n] = {}
        for k, r in ipairs(L.rooms) do rooms[n][k] = {x = r.x, y = r.y, cells = #r.cells} end
      end
      test.eq(rooms, f.rooms, f.name)
      test.eq(P.pieces(doc, A), f.pieces, f.name)
      test.eq(P.issues(doc, f.w, f.h, A), f.issues, f.name)
      if #f.text <= P.LIMITS.bytes then
        local _, again = P.read(f.text)
        test.eq(again, f.text, f.name .. " reads back")
      end
    end
  end
end)

test("the document: hostile text is refused, quickly and without an error", function()
  local base = P.text(P.clean(P.decode(ONE)))
  local bad = {"", " ", "null", "true", "[]", "{}", "{", '{"v":1', base .. "x", base .. base, base:gsub('"v":1', '"v":2'), base:gsub('"v":1', '"v":1,"v":1'),
    base:gsub('"v":1', '"v":1e0'), base:gsub('"v":1', '"v":"1"'), (base:gsub("siding", "__index")), (base:gsub("siding", "sid\\u0069ng")),
    (base:gsub('"walls":%[%[', '"walls":[[99999999999999999999,')), (base:gsub('"walls":%[%[', '"walls":[[nan,')), (base:gsub('"walls":%[%[', '"walls":[[1,2],[')),
    (base:gsub('"walls":%[', '"walls":{"1":')), (base:gsub('"steps":true', '"steps":1')), (base:gsub('"levels":%[', '"levels":[[],')), (base:gsub('"flip":0', '"flip":2', 1)),
    ("["):rep(12000), ('{"a":'):rep(2400), ("1"):rep(12000), '"' .. ("a"):rep(12000), base .. (" "):rep(13000), "\0" .. base, "\239\187\191" .. base}
  for n, t in ipairs(bad) do
    local doc, why = P.read(t)
    test.eq(doc, nil, "text " .. n .. " " .. t:sub(1, 40))
    test.eq(type(why), "string")
  end
  for _, v in ipairs({7, true, {}}) do test.eq(P.read(v), nil) end
  test.eq(P.read(nil), nil)
  test.ok(P.read("  " .. base .. "\n"), "spaces around it are fine")
  -- Unknown fields are not kept.
  local _, text = P.read((base:gsub('"v":1', '"v":1,"money":{"a":[1]}')))
  test.eq(text, base)
  -- The biggest document that is read at all: 600 walls across the whole field.
  local walls = {}
  for n = 1, 600 do walls[n] = n % 2 == 0 and ("[-40,%d,40,%d]"):format(n % 80 - 40, n % 80 - 40) or ("[%d,-40,%d,40]"):format(n % 80 - 40, n % 80 - 40) end
  local big = P.text(P.clean(P.decode((base:gsub('"walls":%[.-%]%],', '"walls":[' .. table.concat(walls, ","):gsub("%%", "%%%%") .. "],", 1)))))
  test.ok(#big > 0)
end)

test("the document: the slowest one stays far below a call's time", function()
  local f = fixture("64 rooms and a floor on top")
  local t = os.clock()
  local doc = P.clean(P.decode(f.doc))
  P.issues(doc, f.w, f.h)
  test.ok(os.clock() - t < 0.05, "took " .. (os.clock() - t))
end)

-- ---- off, sessions, buying ------------------------------------------------------------------------------------------------------------
test("off by default: nothing is served, nothing is sent, the log says how to turn it on", function(s)
  world(s, {config = {enabled = false}})
  test.eq(test.config.enabled, false, "config.toml ships with it off")
  s:start()
  test.ok(s.logs[1].text:find("off", 1, true), s.logs[1].text)
  test.eq(code(ui(s, "session")), "unavailable")
  for _, name in ipairs({"build", "lot"}) do test.eq({s:try_command(name, {"s1"})}, {false, "unknown command " .. name}) end
  s:advance(3000)
  test.eq(#s.sent, 0)
end)

test("on: one clear line; a lot for sale is on the map and has a prompt", function(s)
  local w = world(s)
  s:start()
  test.ok(s.logs[#s.logs].text:find("^builder: ON:%s2%slots"), s.logs[#s.logs].text)
  local b = s:messages({name = "online.blips", to = "s1"})[1].data
  test.eq({b.layer, #b.blips, b.blips[1].kind, b.blips[1].x, b.blips[1].y}, {"online_builder", 2, "home_sale", 100 + 6 * test.config.cell_m, 200})
  test.eq({b.blips[2].x, b.blips[2].y}, {1100, 200 - 4 * test.config.cell_m}, "a lot turned 90 degrees: its front runs south")
  s:advance(500)
  test.eq(w.prompts, {["s1 lot:bay"] = "Lot for sale", ["s2 lot:bay"] = "Lot for sale", ["s3 lot:bay"] = "Lot for sale"})
  s:clear_messages()
  s:emit("interact.used", {session = "s1", id = "lot:bay", option = "open", resource = "online.builder"}, "acme.evil")
  test.eq(#s.sent, 0, "only the server says who pressed")
  s:emit("interact.used", {session = "s1", id = "lot:bay", option = "open", resource = "online.builder"})
  test.eq(s:messages({name = "online.page.open"})[1].data, {page = "builder"})
end)

test("buying: the price from cash, then the bank; once; one lot each", function(s)
  local w = world(s, {cash = {c1 = 30000 * DOLLAR, c2 = 10 * DOLLAR}, bank = {c1 = 25000 * DOLLAR}})
  local r = ok(ui(s, "session"))
  test.eq({r.state, r.lot.label, r.lot.w, r.lot.h, r.lot.price_text, r.can_buy, r.house, r.slots}, {"free", "Bay View", 12, 10, "$50,000", true, nil, nil})
  test.eq(code(ui(s, "buy", {}, "s2")), "insufficient_funds")
  test.eq(#w.moves, 0)
  r = ok(ui(s, "buy"))
  test.eq({r.state, r.cash, r.bank, #r.slots, r.lock, r.sale}, {"mine", 0, 5000, 6, "owner", 30000})
  test.eq(w.moves, {{"c1", "cash", -30000}, {"c1", "bank", -20000}})
  test.eq(ok(ui(s, "buy")).state, "mine", "buying again changes nothing")
  test.eq(#w.moves, 2)
  test.eq(code(ui(s, "buy", {}, "s2")), "taken")
  test.eq(ok(ui(s, "session", {}, "s2")).owner, "Ada")
  w.pose.s1 = ROOMS.hill
  test.eq(code(ui(s, "buy")), "limit")
  s:advance(500)
  test.eq(w.prompts["s1 lot:hill"], "Lot for sale")
  test.eq(s:store_get("pending:c1"), nil)
end)

test("buying: a payment = 'cash' server leaves the bank alone; a free lot costs nothing", function(s)
  local w = world(s, {cash = {c1 = 10 * DOLLAR}, bank = {c1 = 900000 * DOLLAR}, config = {payment = "cash"}})
  test.eq(code(ui(s, "buy")), "insufficient_funds")
  w.pose.s1 = ROOMS.hill
  test.eq(ok(ui(s, "buy")).state, "mine")
  test.eq(#w.moves, 0)
end)

test("you must be there: every method checks where the player stands", function(s)
  local w = world(s)
  w.pose.s1 = ROOMS.away
  for _, m in ipairs({"session", "buy", "sell", "build", "doc", "near", "begin"}) do test.eq(code(ui(s, m)), "not_here", m) end
  w.pose.s1 = nil
  test.eq(code(ui(s, "session")), "not_here", "a player without a pose")
  test.ok(s:command("build", {"s1"}):find("go to a lot", 1, true))
end)

test("two buyers at once, and a buyer cut off in the middle: the lot is sold once and paid once", function(s)
  local w = world(s)
  s:start()
  s:cut("economy.take")
  test.eq(code(ui(s, "buy")), "handler_failed")
  test.eq(dollars(w, "c1"), 150000, "the money is gone, the answer never came")
  test.eq(code(ui(s, "buy", {}, "s2")), "taken", "the lot waits for the first buyer")
  s:advance(6000)
  test.eq(ok(ui(s, "session")).state, "mine")
  test.eq({dollars(w, "c1"), dollars(w, "c2"), #w.moves}, {150000, 200000, 1})
end)

test("a cut before the money moved, or a stop: the timer or the next start finishes it", function(s)
  local w = world(s)
  s.store["pending:c1"] = {value = {kind = "buy", lot = "bay", key = "builder:c1:old", cash = 50000, bank = 0, reason = "lot:bay", name = "Ada"}}
  s.store["lot:bay"] = {value = {rev = 1, lock = "owner", friends = {}, hold = "c1"}}
  s.store["lot:hill"] = {value = {rev = 1, lock = "owner", friends = {}, hold = "c9"}}  -- held for somebody whose payment is not known
  s:start()
  test.eq(s:store_get("lot:hill").hold, nil)
  s:advance(4000)
  test.eq(ok(ui(s, "session")).state, "mine")
  test.eq(w.moves, {{"c1", "cash", -50000}})
end)

test("the bank says no after the cash was taken: the cash comes back and the lot is free", function(s)
  local w = world(s, {cash = {c1 = 30000 * DOLLAR, c2 = 60000 * DOLLAR}, bank = {c1 = 25000 * DOLLAR}})
  s:start()
  s:cut("economy.take")
  ui(s, "buy")
  w.bank.c1 = 0  -- spent elsewhere in between
  s:advance(6000)
  test.eq({w.cash.c1 // DOLLAR, w.bank.c1}, {30000, 0})
  test.eq(ok(ui(s, "buy", {}, "s2")).state, "mine")
end)

-- ---- building ------------------------------------------------------------------------------------------------------------------------------
test("build mode: only the owner; the game gets the lot, never the document; leaving ends it", function(s)
  local w = world(s)
  test.eq(code(ui(s, "build")), "not_owner")
  own(s)
  local e = got(s, "edit", "s1")[1]
  test.eq({e.lot, e.label, e.base, e.w, e.h, e.cell, e.floor, e.doc, e.limit}, {"bay", "Bay View", {x = 100, y = 200, z = 10, h = 0}, 12, 10, test.config.cell_m, nil, nil, 780})
  test.eq(code(ui(s, "build", {}, "s2")), "not_owner")
  s:clear_messages()
  ok(ui(s, "done"))
  test.eq(got(s, "edit", "s1"), {{}})
  test.eq(code(save(s, ONE)), "not_building")
  ok(ui(s, "build"))
  s:clear_messages()
  w.pose.s1 = ROOMS.away
  s:advance(500)
  test.eq(got(s, "edit", "s1"), {{}})
  test.eq(s:messages({kind = "ui.emit", name = "online.builder.closed", to = "s1"})[1].data.text, "You left your lot")
end)

test("saving: the pieces are paid once, the difference after that; smaller pays a share back", function(s)
  local w = world(s)
  own(s)
  local n1, n2, had = pieces(ONE), pieces(TWO), dollars(w, "c1")
  local id = upload(s, ONE)
  local r = ok(ui(s, "save", {id = id, floor = 10.2}))
  test.eq({r.pieces, r.charged, r.paid, r.cash + r.bank}, {n1, n1 * PIECE, n1 * PIECE, had - n1 * PIECE})
  test.eq(ok(ui(s, "save", {id = id, floor = 10.2})), r, "the same request: the same answer")
  test.eq(ok(save(s, ONE)).charged, 0, "the same house: nothing")
  test.eq(ok(save(s, ONE)).rev, r.rev, "and no new rev")
  test.eq(ok(save(s, TWO)).charged, (n2 - n1) * PIECE)
  test.eq(dollars(w, "c1"), had - n2 * PIECE)
  local back = math.floor((n2 - n1) * PIECE * test.config.refund_percent / 100)
  test.eq(ok(save(s, ONE)).charged, -back)
  test.eq(dollars(w, "c1"), had - n2 * PIECE + back)
  local empty = P.text(P.clean(P.decode((ONE:gsub('"levels":.*', '"levels":[{"walls":[],"openings":[],"closets":[],"porch":[],"stairs":[],"rooms":[]}],"outside_items":[]}')))))
  test.eq(ok(save(s, empty)).pieces, 0)
  test.eq(ok(ui(s, "session")).house, nil, "an empty drawing takes the house down")
  test.eq(s:store_get("lot:bay").house, nil)
end)

test("saving: the server checks everything itself", function(s)
  local w = world(s)
  own(s)
  local before = dollars(w, "c1")
  test.eq(code(ui(s, "save", {id = "nothing", floor = 10})), "invalid")
  test.eq(code(ui(s, "save", {})), "invalid")
  for _, f in ipairs({"x", 1 / 0, 0 / 0, 30, -5, {}}) do test.eq(code(ui(s, "save", {id = upload(s, ONE), floor = f})), "invalid", tostring(f)) end
  test.eq(code(save(s, "{}")), "invalid")
  test.eq(code(save(s, (ONE:gsub("siding", "gold")))), "invalid")
  local r = save(s, fixture("three rooms, one without a door, no way in").text)
  test.eq({r.code, r.message}, {"problems", "no_way_in 0 0 0"})
  for _, f in ipairs(FIXTURES) do
    if f.issues and #f.issues > 0 and #f.text <= P.LIMITS.bytes then test.eq(code(save(s, f.text)), "problems", f.name) end
  end
  -- Fine on its own lot, too big for this one.
  test.eq(P.issues((P.read(ONE)), 4, 4)[1].code, "outside_lot")
  test.eq(dollars(w, "c1"), before)
  test.eq(s:store_get("lot:bay").house, nil)
  test.eq(code(save(s, ONE, "s2")), "not_owner")
end)

test("uploads: parts in any order, wrong parts, too many bytes, somebody else's id", function(s)
  world(s)
  own(s)
  local a, b = ONE:sub(1, 700), ONE:sub(701)
  ok(ui(s, "part", {id = "x", part = 2, parts = 2, text = b}))
  test.eq(code(ui(s, "save", {id = "x", floor = 10})), "invalid", "one part is missing")
  ok(ui(s, "part", {id = "x", part = 1, parts = 2, text = "junk"}))
  ok(ui(s, "part", {id = "x", part = 1, parts = 2, text = a}))
  test.eq(code(ui(s, "save", {id = "x", floor = 10}, "s2")), "not_owner")
  test.eq(ok(ui(s, "save", {id = "x", floor = 10})).pieces, pieces(ONE))
  for _, p in ipairs({{}, {id = "x"}, {id = "x", part = 1, parts = 1}, {id = "x", part = 0, parts = 1, text = ""}, {id = "x", part = 2, parts = 1, text = ""},
                      {id = "x", part = 1, parts = 9, text = ""}, {id = "x", part = 1.5, parts = 2, text = ""}, {id = ("x"):rep(99), part = 1, parts = 1, text = ""},
                      {id = "a b", part = 1, parts = 1, text = ""}, {id = 5, part = 1, parts = 1, text = ""}, {id = "x", part = "1", parts = {}, text = ""}}) do
    test.eq(code(ui(s, "part", p)), "invalid")
  end
  for n = 1, 3 do ok(ui(s, "part", {id = "big", part = n, parts = 8, text = ("a"):rep(4000)})) end
  test.eq(code(ui(s, "part", {id = "big", part = 4, parts = 8, text = ("a"):rep(4000)})), "invalid")
end)

test("spam: a bucket for every method, a pause for the ones that cost something", function(s)
  world(s)
  s:advance(5000)
  local fine, refused = 0, 0
  for _ = 1, 60 do
    local r = s:ui("online.builder.session", {}, "s1")
    if r.ok then fine = fine + 1 else refused = refused + 1; test.eq(r.code, "too_fast") end
  end
  test.eq({fine, refused}, {30, 30})
  ok(s:ui("online.builder.session", {}, "s2"))
  s:advance(1000)
  ok(s:ui("online.builder.session", {}, "s1"))
  own(s, "s2")
  local id = upload(s, ONE, "s2")
  ok(ui(s, "save", {id = id, floor = 10}, "s2"))
  test.eq(code(s:ui("online.builder.save", {id = upload(s, TWO, "s2"), floor = 10}, "s2")), "too_fast")
end)

test("a full disk: nothing is lost and nothing is paid twice", function(s)
  local w = world(s)
  own(s)
  local had, cost = dollars(w, "c1"), pieces(ONE) * PIECE
  s:expect_errors()
  w.fail.store = 0  -- not even the note can be written: nothing happens
  test.eq(code(save(s, ONE)), "failed")
  test.eq(dollars(w, "c1"), had)
  w.fail.store = nil
  s:advance(6000)
  w.fail.store = 1  -- the note is written, the money moves, the house cannot be stored
  test.eq(code(save(s, ONE)), "failed")
  test.eq(dollars(w, "c1"), had - cost)
  test.eq(ok(ui(s, "session")).house, nil)
  s:advance(11000)
  test.eq(dollars(w, "c1"), had - cost, "retries do not take again")
  test.eq(code(save(s, ONE)), "busy", "still full")
  w.fail.store = nil
  s:advance(6000)
  test.eq(ok(ui(s, "session")).house.pieces, pieces(ONE))
  test.eq(dollars(w, "c1"), had - cost)
  test.eq(ok(save(s, ONE)).charged, 0)
  w.fail.economy = true
  test.eq(code(save(s, TWO)), "failed", "the economy is away")
  w.fail.economy = nil
  test.eq(dollars(w, "c1"), had - cost)
  test.eq(ok(ui(s, "session")).house.pieces, pieces(ONE))
end)

test("a save cut off after the payment: the page asks again and pays nothing more", function(s)
  local w = world(s)
  own(s)
  local had, id = dollars(w, "c1"), upload(s, ONE)
  s:cut("economy.take")
  test.eq(code(ui(s, "save", {id = id, floor = 10})), "handler_failed")
  local r = ok(ui(s, "save", {id = id, floor = 10}))
  test.eq(r.charged, 0)
  test.eq(dollars(w, "c1"), had - pieces(ONE) * PIECE)
  s:cut("economy.grant")
  test.eq(code(ui(s, "sell")), "handler_failed")
  s:advance(7000)
  test.eq(dollars(w, "c1"), 150000 - pieces(ONE) * PIECE + 30000 + math.floor(pieces(ONE) * PIECE * 0.8), "the sale is paid once")
end)

test("selling: a share of the lot and the build; the house is gone for everyone; the lot is for sale", function(s)
  local w = world(s)
  own(s)
  ok(save(s, ONE))
  s:advance(1000)
  test.eq(code(ui(s, "sell", {}, "s2")), "not_owner")
  local had = dollars(w, "c1")
  local worth = ok(ui(s, "session")).sale
  s:clear_messages()
  test.eq(ok(ui(s, "sell")).paid, worth)
  test.eq(dollars(w, "c1"), had + worth)
  test.eq(got(s, "edit", "s1"), {{}}, "build mode ends")
  test.eq(got(s, "gone", "s2"), {{lot = "bay"}})
  local sold = s.emitted[#s.emitted]
  for _, e in ipairs(s.emitted) do if e.event == "online.builder.sold" or e.name == "online.builder.sold" then sold = e end end
  test.eq({sold.payload.home, sold.payload.owner}, {"lot:bay", "c1"})
  test.eq(ok(ui(s, "session", {}, "s2")).state, "free")
  test.eq(code(ui(s, "sell")), "not_owner")
end)

-- ---- what the others see ----------------------------------------------------------------------------------------------------------------------
test("houses go to players near in parts of one message; joining late, coming near, going away, a new version", function(s)
  local w = world(s, {players = 2})
  own(s)
  ok(save(s, TWO))
  s:advance(500)
  s:clear_messages()
  s:advance(1000)
  local function whole(list)
    local text = {}
    for n, d in ipairs(list) do
      test.eq({d.part, d.parts, d.lot}, {n, #list, "bay"})
      test.ok(size({event = "online.builder.houses", data = d}) <= 3900, "part " .. n .. ": " .. size(d))
      text[n] = d.doc
    end
    return table.concat(text)
  end
  test.eq(#got(s, "houses", "s2"), 0, "everyone near had it right after the save")
  s:player({session = "s3", name = "Cy", character_id = "c3"})
  w.pose.s3 = {x = 5000, y = 0, z = 0}
  s:emit("session.character_activated", {session = "s3", character_id = "c3", name = "Cy"})
  s:advance(2000)
  test.eq(#got(s, "houses", "s3"), 0, "too far")
  w.pose.s3 = {x = 112, y = 200 - 215, z = 10}
  s:advance(500)
  local list = got(s, "houses", "s3")
  test.eq(whole(list), TWO)
  test.eq({list[1].base, list[1].w, list[1].h, list[1].floor, list[1].lock, list[1].may, list[1].open, list[2] and list[2].open}, {{x = 100, y = 200, z = 10, h = 0}, 12, 10, 10.2, "owner", false, {}, nil})
  s:clear_messages()
  s:advance(3000)
  test.eq(#got(s, "houses"), 0, "once")
  ok(save(s, ONE))
  s:advance(500)
  for _, to in ipairs({"s1", "s2", "s3"}) do test.eq(whole(got(s, "houses", to)), ONE, to) end
  s:clear_messages()
  w.pose.s3 = {x = 112, y = 200 - 250, z = 10}
  s:advance(1000)
  test.eq(#got(s, "gone"), 0, "a little room before it goes")
  w.pose.s3 = {x = 112, y = 200 - 270, z = 10}
  s:advance(500)
  test.eq(got(s, "gone", "s3"), {{lot = "bay"}})
  w.pose.s3 = ROOMS.bay
  s:clear_messages()
  s:advance(500)
  test.eq(whole(got(s, "houses", "s3")), ONE, "and back")
end)

test("the biggest house fits its messages, up and down", function(s)
  world(s, {lots = {{id = "bay", label = ("W"):rep(32), x = 100, y = 200, z = 10, heading = 0, w = 16, h = 16, price = 0}}, cash = {c1 = 10 ^ 9 // 1 * 100}})
  own(s)
  local base = P.decode(TWO)
  for x = 0, 15 do for _, y in ipairs({14, 15}) do base.outside_items[#base.outside_items + 1] = {k = "fence.picket", x = x + 0.5, y = y, rz = 0} end end
  for x = 0, 15 do for y = 0, 3 do base.outside_items[#base.outside_items + 1] = {k = "tree.palm", x = x + 0.25, y = 12.25 + y * 0.75, rz = 359} end end
  local text = P.text(P.clean(base))
  ok(save(s, text))
  s:clear_messages()
  s:emit("session.character_deactivated", {session = "s2"})
  s:emit("session.character_activated", {session = "s2", character_id = "c2", name = "Bo"})
  s:advance(500)
  local list = got(s, "houses", "s2")
  test.ok(#list >= 3, #list .. " parts of " .. #text)
  for _, d in ipairs(list) do test.ok(size({event = "online.builder.houses", data = d}) <= 3900, size(d)) end
  local r = ok(ui(s, "session")).house
  local back = {}
  for n = 1, r.parts do
    local p = ok(ui(s, "doc", {part = n}))
    test.ok(size(p) <= 3900)
    back[n] = p.text
  end
  test.eq(table.concat(back), text)
  test.eq(code(ui(s, "doc", {part = 99})), "invalid")
end)

test("a crowd: a new house goes out over a few turns, nobody is left out", function(s)
  local w = world(s)
  own(s)
  for n = 4, 60 do
    s:player({session = "s" .. n, name = "P" .. n, character_id = "c" .. n})
    w.pose["s" .. n] = ROOMS.bay
    s:emit("session.character_activated", {session = "s" .. n, character_id = "c" .. n, name = "P" .. n})
  end
  ok(save(s, ONE))
  s:clear_messages()
  s:advance(500)
  local first = 0
  for n = 1, 60 do if #got(s, "houses", "s" .. n) > 0 then first = first + 1 end end
  test.ok(first <= 16, first)
  s:advance(3000)
  for n = 1, 60 do test.ok(#got(s, "houses", "s" .. n) > 0, "s" .. n) end
end)

test("leaving, reconnecting and a restart: the house stays, build mode does not", function(s)
  local w = world(s)
  own(s)
  ok(save(s, ONE))
  s:emit("session.character_deactivated", {session = "s1"})
  s:leave("s1")
  test.eq(ok(ui(s, "session", {}, "s2")).state, "taken")
  s:player({session = "s9", name = "Ada", character_id = "c1"})
  w.pose.s9 = ROOMS.bay
  test.eq(code(ui(s, "session", {}, "s9")), "no_character", "before the character is there")
  s:emit("session.character_activated", {session = "s9", character_id = "c1", name = "Ada"})
  local r = ok(ui(s, "session", {}, "s9"))
  test.eq({r.state, r.building, r.house.pieces}, {"mine", false, pieces(ONE)})
  test.eq(code(save(s, TWO, "s9")), "not_building")
  s:clear_messages()
  s:emit("resource.stop", {id = "online.builder"})
  test.eq(got(s, "gone", "s2"), {{lot = "*"}})
end)

test("started again: lots, owners and houses come from the store, players already here are known", function(s)
  local w = world(s)
  s.store["lot:bay"] = {value = {rev = 7, owner = "c1", name = "Ada", price = 50000, lock = "open", friends = {}, house = {text = ONE, floor = 10.2, pieces = 156, paid = 3900}}}
  s.store["site:lot-3"] = {value = {id = "lot-3", label = "Made Here", x = 900, y = 900, z = 1, heading = 10, w = 5, h = 6, price = 5}}
  s.store["site:bad"] = {value = {id = "bad", w = 99}}
  s:start()
  test.ok(s.logs[#s.logs].text:find("ON:%s3%slots"))
  s:advance(500)
  test.eq(got(s, "houses", "s2")[1].rev, 7)
  test.eq(ok(ui(s, "session")).house.paid, 3900)
end)

-- ---- doors, locks, friends ----------------------------------------------------------------------------------------------------------------------
local function first_door(text, outside)
  local doc = P.read(text)
  local L = P.analyse(doc)[1]
  for _, o in ipairs(doc.levels[1].openings) do
    if P.is_door(o.k) and o.k ~= "door.way" then
      local a, b = P.room_at(L, P.side_cell(o, 0)), P.room_at(L, P.side_cell(o, 1))
      if ((a == nil) ~= (b == nil)) == outside then
        local cx, cy = P.side_cell(o, a and 0 or 1)
        local u, v = P.side_cell(o, a and 1 or 0)
        return o, {cx, cy}, {u, v}
      end
    end
  end
end
local function cell(c) return {x = 100 + (c[1] + 0.5) * test.config.cell_m, y = 200 + (c[2] + 0.5) * test.config.cell_m, z = 10.2} end

test("doors: the lock holds outside, never inside; everyone near sees them move", function(s)
  local w = world(s)
  own(s)
  ok(save(s, ONE))
  s:advance(1000)
  local o, inside, outside = first_door(ONE, true)
  local function door(session, open) return ui(s, "door", {lot = "bay", level = 0, x = o.x, y = o.y, d = o.d, open = open}, session) end
  test.eq(code(door("s1", true)), "not_here")
  w.pose.s1, w.pose.s2 = cell(outside), cell(outside)
  test.eq(code(door("s2", true)), "locked")
  s:clear_messages()
  test.eq(ok(door("s1", true)).open, true)
  local d = got(s, "door", "s3")[1]
  test.eq({d.lot, d.level, d.x, d.y, d.d, d.open, d.by}, {"bay", 0, o.x, o.y, o.d, true, false})
  test.eq(got(s, "door", "s1")[1].by, true)
  s:clear_messages()
  ok(door("s1", true))
  test.eq(#got(s, "door"), 0, "open already")
  ok(door("s2", false))
  w.pose.s2 = cell(inside)
  ok(door("s2", true))
  s:clear_messages()
  s:emit("session.character_deactivated", {session = "s3"})
  s:emit("session.character_activated", {session = "s3", character_id = "c3", name = "Cy"})
  s:advance(500)
  test.eq(got(s, "houses", "s3")[1].open, {{0, o.x, o.y, o.d}}, "somebody who joins later sees it open")
  for _, q in ipairs({{}, {lot = "nope"}, {lot = "bay", level = 5, x = 0, y = 0, d = "h", open = true}, {lot = "bay", level = 0, x = 1.5, y = 0, d = "h", open = true},
                      {lot = "bay", level = 0, x = o.x, y = o.y, d = "z", open = true}, {lot = "bay", level = 0, x = o.x, y = o.y, d = o.d, open = "yes"}, {lot = {}, open = true}}) do
    test.ok(({invalid = 1, not_found = 1})[code(ui(s, "door", q, "s2"))])
  end
  local bare = P.clean(P.decode(ONE))
  bare.levels[1].openings = {{x = o.x + 1, y = o.y, d = o.d, k = "door.front", flip = 0}}
  s:clear_messages()
  ok(save(s, P.text(bare), "s1"))
  s:advance(500)
  test.eq(got(s, "houses", "s2")[1].open, {}, "a door that is gone does not stand open")
end)

test("locks and friends: picked from who is here; the lock decides who may open", function(s)
  local w = world(s)
  own(s)
  ok(save(s, ONE))
  s:advance(1000)
  test.eq(code(ui(s, "lock", {mode = "all"})), "invalid")
  test.eq(code(ui(s, "lock", {mode = "open"}, "s2")), "not_owner")
  test.eq(ok(ui(s, "near")).players, {{session = "s2", name = "Bo"}, {session = "s3", name = "Cy"}})
  s:clear_messages()
  local r = ok(ui(s, "friend", {session = "s2"}))
  test.eq(r.friends, {{id = "c2", name = "Bo"}})
  test.eq(#ok(ui(s, "friend", {session = "s2"})).friends, 1, "once")
  test.eq(ok(ui(s, "near")).players, {{session = "s3", name = "Cy"}})
  test.eq(code(ui(s, "friend", {session = "s1"})), "invalid")
  test.eq(code(ui(s, "friend", {session = "nobody"})), "not_found")
  w.pose.s3 = ROOMS.away
  test.eq(code(ui(s, "friend", {session = "s3"})), "not_found")
  local o, _, outside = first_door(ONE, true)
  w.pose.s2 = cell(outside)
  local q = {lot = "bay", level = 0, x = o.x, y = o.y, d = o.d, open = true}
  test.eq(code(ui(s, "door", q, "s2")), "locked", "owner only")
  s:clear_messages()
  local rev = ok(ui(s, "session")).house.rev
  ok(ui(s, "lock", {mode = "friends"}))
  test.eq(got(s, "lock", "s2"), {{lot = "bay", lock = "friends", may = true}})
  test.eq(ok(ui(s, "session")).house.rev, rev, "a lock is no new house")
  ok(ui(s, "door", q, "s2"))
  test.eq(ok(ui(s, "friend", {id = "c2"})).friends, {})
  q.open = false; ok(ui(s, "door", q, "s2"))
  q.open = true; test.eq(code(ui(s, "door", q, "s2")), "locked")
  ok(ui(s, "lock", {mode = "open"}))
  ok(ui(s, "door", q, "s2"))
end)

-- ---- drawings --------------------------------------------------------------------------------------------------------------------------------------
test("six slots: unfinished work is fine, broken work is not", function(s)
  world(s)
  local half = fixture("three rooms, one without a door, no way in").text
  local r = ok(ui(s, "plan_save", {slot = 2, id = upload(s, half)}))
  test.eq({#r.slots, r.slots[1].pieces, r.slots[2].rooms}, {6, nil, 3})
  test.eq(ok(ui(s, "plan_load", {slot = 2})).text, half)
  test.eq(code(ui(s, "plan_load", {slot = 1})), "not_found")
  test.eq(code(ui(s, "plan_load", {slot = 2}, "s2")), "not_found", "mine are mine")
  for _, n in ipairs({0, 7, 1.5, "x"}) do test.eq(code(ui(s, "plan_save", {slot = n, id = "x"})), "invalid") end
  test.eq(code(ui(s, "plan_save", {slot = 1, id = upload(s, "{}")})), "invalid")
  test.eq(ok(ui(s, "plan_delete", {slot = 2})).slots[2].pieces, nil)
end)

test("share codes: export, import by anybody here, checked like any input", function(s)
  world(s)
  local c = ok(ui(s, "export", {id = upload(s, ONE)})).code
  test.ok(c:match("^[A-Z2-9][A-Z2-9][A-Z2-9][A-Z2-9]%-[A-Z2-9][A-Z2-9][A-Z2-9][A-Z2-9]$"), c)
  test.eq(ok(ui(s, "export", {id = upload(s, ONE)})).code, c, "the same drawing keeps its code")
  test.eq(ok(ui(s, "import", {code = " " .. c:lower():gsub("-", " ") .. " "}, "s2")).text, ONE)
  for _, bad in ipairs({"", "AAAA", "AAAA-AAAA", ("A"):rep(5000), "../../lot", 5}) do test.eq(code(ui(s, "import", {code = bad}, "s2")), "not_found") end
  test.eq(code(ui(s, "import", {}, "s2")), "not_found")
  s.store["share:ABCD-EFGH"] = {value = {text = '{"v":1}'}}
  test.eq(code(ui(s, "import", {code = "ABCD-EFGH"}, "s2")), "not_found", "a stored text is read like any other")
  for n = 1, 12 do ok(ui(s, "export", {id = upload(s, (ONE:gsub('"outside_items":%[%]', '"outside_items":[{"k":"bush","x":' .. n .. ',"y":0,"rz":0}]')))})) end
  test.eq(#s:store_get("shares:c1"), 10)
  test.eq(code(ui(s, "import", {code = c}, "s2")), "not_found", "the oldest code makes room")
end)

-- ---- staff -----------------------------------------------------------------------------------------------------------------------------------------
test("/lot: only staff; made in front of you; listed, priced, named, removed", function(s)
  local w = world(s, {lots = {}})
  s:start()
  local function lot(session, ...) return s:try_command("lot", {session, ...}, {name = session, console = false}) end
  test.eq({lot("s2", "here", "12", "10")}, {false, "forbidden: only the server's owner (or a role with sixm.builder) makes lots"})
  w.pose.s1 = {x = 0, y = 0, z = 5, heading = 90}
  local fine, text = lot("s1", "here", "12", "10", "Palm", "Court")
  test.ok(fine, text)
  local l = s:store_get("site:lot-1")
  test.eq({l.label, l.w, l.h, l.price, math.floor(l.x * 10 + 0.5), math.floor(l.y * 10 + 0.5)}, {"Palm Court", 12, 10, 50000, 10, 6 * test.config.cell_m * 10 // 1}, "facing east: the front left corner is to the north")
  test.ok(not lot("s1", "here", "12", "10"), "on top of another")
  w.pose.s3 = {x = 500, y = 0, z = 5, heading = 0}
  test.ok(lot("s3", "here", "4", "16"), "a role with sixm.builder")
  for _, a in ipairs({{"here", "3", "9"}, {"here", "17", "9"}, {"here", "x"}, {"here"}, {"price", "lot-1", "-4"}, {"price", "lot-1", "1.5"}, {"price", "lot-9", "4"}, {"name", "lot-1"}, {"what"}, {}}) do
    test.eq((lot("s1", table.unpack(a))), false, a[1])
  end
  test.ok(lot("s1", "price", "lot-1", "1000"))
  test.ok(lot("s1", "name", "lot-1", "Sea", "Side"))
  test.ok(s:command("lot", {"list"}):find("lot-1: Sea Side, 12 x 10, $1,000", 1, true), "the console too")
  own(s)
  ok(save(s, ONE, "s1", 5))
  local had = dollars(w, "c1")
  test.eq((lot("s1", "remove", "lot-1")), false, "somebody owns it")
  test.ok(lot("s1", "remove", "lot-1", "force"))
  test.eq(dollars(w, "c1"), had + 1000 + pieces(ONE) * PIECE, "paid back in full")
  test.eq({s:store_get("site:lot-1"), s:store_get("lot:lot-1")}, {})
  test.eq(code(ui(s, "session")), "not_here")
end)

test("/lot remove force while a save is still being paid: the new house is paid back, not the old one", function(s)
  local w = world(s, {lots = {}})
  s:start()
  w.pose.s1 = {x = 0, y = 0, z = 10, heading = 0}
  test.ok(s:try_command("lot", {"s1", "here", "12", "10"}, {name = "s1", console = false}))
  own(s)
  ok(save(s, ONE))
  local had, more = dollars(w, "c1"), (pieces(TWO) - pieces(ONE)) * PIECE
  test.ok(more > 0)
  s:expect_errors()
  w.fail.store = 1  -- the note is written and the money taken, then the disk is full
  test.eq(code(save(s, TWO)), "failed")
  test.eq(dollars(w, "c1"), had - more)
  w.fail.store = nil
  test.ok(s:try_command("lot", {"s1", "remove", "lot-1", "force"}, {name = "s1", console = false}))
  test.eq(dollars(w, "c1"), 200000, "every dollar is back")
  s:advance(12000)
  test.eq(dollars(w, "c1"), 200000, "once")
end)

-- ---- furniture ---------------------------------------------------------------------------------------------------------------------------------------
test("online.furniture hears who is at which built house", function(s)
  local w = world(s)
  own(s)
  local function rooms(id)
    local out = {}
    for _, e in ipairs(s.emitted) do if (e.event or e.name) == "online.builder.room" and e.payload.character_id == id then out[#out + 1] = e.payload.room or false end end
    return out
  end
  s:advance(1000)
  test.eq(#rooms("c1"), 0, "nothing is built")
  ok(save(s, ONE))
  s:advance(1000)
  local r = rooms("c1")
  test.eq({#r, r[1].home, r[1].owner, r[1].inside.z}, {1, "lot:bay", "c1", 10.2})
  test.eq({r[1].inside.x, r[1].inside.y}, {100 + 6 * test.config.cell_m, 200 + 5 * test.config.cell_m})
  test.eq(s:export("room_of", "c2").home, "lot:bay")
  test.eq(s:export("lots_of", "c1"), {{id = "bay", label = "Bay View", built = true, pieces = pieces(ONE)}})
  w.pose.s1 = ROOMS.away
  s:advance(500)
  test.eq(rooms("c1")[2], false)
end)
