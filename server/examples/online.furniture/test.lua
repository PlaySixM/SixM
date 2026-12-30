-- Tests of online.furniture: sixm-server --test-resource server/examples/online.furniture

-- Stand-ins: online.homes (who is inside which home, and the interior's zone) and the economy (cash in cents).
local INSIDE = {x = 100, y = 200, z = 10, heading = 0}
local function services(s, opts)
  opts = opts or {}
  local w = {rooms = {}, cash = opts.cash or {c1 = 50000 * 100, c2 = 0}, keys = {}, takes = 0, grants = 0}
  s:dependency("online.homes", {version = "1.6.0", exports = {
    room_of = function(id)
      local r = w.rooms[id]
      if not r then return nil end
      return {home = r.home, name = r.name or "Key Lento House", owner = r.owner, own = r.owner == id, session = r.session,
              interior = "key-lento", inside = {x = INSIDE.x, y = INSIDE.y, z = INSIDE.z, heading = 0}, radius = 10, below = 4, above = 6}
    end,
  }})
  s:stub("economy.balance", function(q) return {balance = w.cash[q.character_id] or 0} end, "economy.read")
  local function move(q, sign)
    if q.request_key and w.keys[q.request_key] then return {transaction_id = "t", replayed = true} end
    if sign < 0 and (w.cash[q.character_id] or 0) < q.amount then error("insufficient-funds: not enough cash", 0) end
    w.cash[q.character_id] = (w.cash[q.character_id] or 0) + sign * q.amount
    if q.request_key then w.keys[q.request_key] = true end
    return {transaction_id = "t", replayed = false}
  end
  s:stub("economy.take", function(q) w.takes = w.takes + 1; return move(q, -1) end, "economy.admin")
  s:stub("economy.grant", function(q) w.grants = w.grants + 1; return move(q, 1) end, "economy.admin")
  s:stub("session.character", function(q) return ({s1 = "c1", s2 = "c2", s3 = "c3"})[q.session] end, "sessions.read")
  s:player({session = "s1", name = "Ada", character_id = "c1"})
  s:player({session = "s2", name = "Bo", character_id = "c2"})
  s:player({session = "s3", name = "Cy", character_id = "c3"})
  return w
end
local function ok(r) test.ok(r.ok, (r.code or "") .. ": " .. (r.message or "")); return r.result end
local function code(r) test.ok(not r.ok, "expected a refusal"); return r.code end
-- c1 walks into its own home (online.homes emits online.home.entered); guests are put inside c1's home.
local function inside(s, w, id, session, owner)
  w.rooms[id] = {home = "key-lento-house", owner = owner or id, session = session}
  s:emit("online.home.entered", {character_id = id, home_id = "key-lento-house", owner = owner or id})
end
local function at(dx, dy, dz) return INSIDE.x + dx, INSIDE.y + dy, INSIDE.z + dz end
local function place(s, piece, dx, dy, extra)
  local x, y, z = at(dx or 0, dy or 0, 0)
  local p = {piece = piece or "armchair", variant = 1, x = x, y = y, z = z, rz = 0}
  for k, v in pairs(extra or {}) do p[k] = v end
  s:advance(200)  -- past the change cooldown
  return s:ui("online.furniture.place", p, "s1")
end
local function layouts(s, to)
  local out = {}
  for _, m in ipairs(s:messages({kind = "ui.send", name = "online.furniture", to = to})) do out[#out + 1] = m.data end
  return out
end

test("the catalogue: 70 pieces in 8 categories, each variant a 16-digit model key", function(s)
  services(s)
  local all = ok(s:ui("online.furniture.catalogue", {}, "s1"))
  test.eq({all.page, all.total, #all.items}, {1, 70, 6})
  test.eq(all.pages, 12)
  local first = all.items[1]
  test.eq({first.id, first.label, first.category, first.price_text}, {"sofa-three", "Three-seat sofa", "seating", "Free"})
  test.eq(#first.variants, 8)
  test.ok(first.variants[1].key:match("^%x+$") and #first.variants[1].key == 16, first.variants[1].key)
  local beds = ok(s:ui("online.furniture.catalogue", {category = "beds"}, "s1"))
  for _, c in ipairs(beds.items) do test.eq(c.category, "beds") end
  test.ok(beds.total >= 6, "beds")
  local search = ok(s:ui("online.furniture.catalogue", {search = "  PET "}, "s1"))
  test.eq({search.total, search.items[1].id}, {1, "pet-bed"})
  test.eq(ok(s:ui("online.furniture.catalogue", {category = "nope", page = 99}, "s1")).page, 12, "unknown category: all; past the end: the last page")
  local seen = {}
  for page = 1, 12 do
    for _, c in ipairs(ok(s:ui("online.furniture.catalogue", {page = page}, "s1")).items) do seen[c.category] = (seen[c.category] or 0) + 1 end
  end
  for _, c in ipairs({"seating", "tables", "beds", "storage", "lighting", "decor", "art", "appliances"}) do test.ok((seen[c] or 0) >= 5, c) end
end)

test("session: only the owner, only inside the home; the counters and the categories", function(s)
  local w = services(s)
  test.eq(code(s:ui("online.furniture.session", {}, "s1")), "not_inside")
  inside(s, w, "c2", "s2", "c1")
  test.eq(code(s:ui("online.furniture.session", {}, "s2")), "not_owner", "a guest cannot furnish")
  inside(s, w, "c1", "s1")
  local r = ok(s:ui("online.furniture.session", {}, "s1"))
  test.eq({r.home.id, r.home.name, r.rev, r.count, r.max, r.prices, r.can_undo, r.can_redo}, {"key-lento-house", "Key Lento House", 0, 0, 80, false, false, false})
  test.eq(#r.categories, 9)
  test.eq({r.categories[1].id, r.categories[9].label}, {"all", "Appliances"})
  test.eq(r.cash_text, "$50,000")
end)

test("a missed layout is replayed to the owner on editor entry and retry, with a throttle", function(s)
  local w = services(s)
  inside(s, w, "c1", "s1")
  inside(s, w, "c2", "s2", "c1")
  local placed = ok(place(s, "pet-bed", 1, 0))
  s:clear_messages()
  ok(s:ui("online.furniture.session", {}, "s1"))
  ok(s:ui("online.furniture.session", {}, "s1"))
  test.eq(code(s:ui("online.furniture.session", {}, "s2")), "not_owner")
  local notices = layouts(s, "s1")
  test.eq({#notices, notices[1].rev, notices[1].edit, #notices[1].pieces}, {1, placed.rev, true, 1})
  test.eq(#layouts(s, "s2"), 0)
  s:advance(2100)
  ok(s:ui("online.furniture.session", {}, "s1"))
  test.eq(#layouts(s, "s1"), 2)
  test.eq(ok(s:ui("online.furniture.pieces", {}, "s1")).rev, placed.rev)
end)

test("place: saved relative to the inside point, sent to everyone inside; outside the zone and unknown pieces refused", function(s)
  local w = services(s)
  inside(s, w, "c1", "s1")
  inside(s, w, "c2", "s2", "c1")
  w.rooms.c3 = nil
  s:clear_messages()
  local r = ok(place(s, "pet-bed", 2.5, -1.25, {variant = 2, rz = 370}))
  test.eq({r.id, r.rev, r.count, r.can_undo, r.text}, {1, 1, 1, true, "Placed: Pet bed"})
  local saved = s:store_get("layout:c1:key-lento-house")
  test.eq({saved.rev, saved.next, #saved.pieces}, {1, 2, 1})
  local p = saved.pieces[1]
  test.eq({p.id, p.p, p.v, p.x, p.y, p.z, p.rz}, {1, "pet-bed", 2, 2.5, -1.25, 0, 10})
  local owner, guest = layouts(s, "s1"), layouts(s, "s2")
  test.eq({#owner, #guest, #layouts(s, "s3")}, {1, 1, 0})
  test.eq({owner[1].edit, guest[1].edit, owner[1].rev, owner[1].part, owner[1].parts}, {true, false, 1, 1, 1})
  test.eq({owner[1].base.x, owner[1].base.y, owner[1].base.z, owner[1].zone.radius}, {100, 200, 10, 10})
  local wire = owner[1].pieces[1]
  test.eq({wire[1], #wire[2], wire[3], wire[4], wire[5], wire[6]}, {1, 16, 2.5, -1.25, 0, 10})
  test.eq(#s:messages({kind = "ui.emit", name = "online.furniture.changed", to = "s1"}), 1, "the page's counters")
  -- Outside the interior's zone (radius 10, 0.5 m margin), too high, unknown.
  test.eq(code(place(s, "armchair", 9.8, 0)), "outside")
  local x, y = at(0, 0, 0)
  test.eq(code(s:ui("online.furniture.place", {piece = "armchair", x = x, y = y, z = INSIDE.z + 6}, "s1")), "outside")
  test.eq(code(place(s, "a-throne", 0, 0)), "not_found")
  test.eq(code(s:ui("online.furniture.place", {piece = "armchair"}, "s1")), "invalid")
  test.eq(#s:store_get("layout:c1:key-lento-house").pieces, 1)
  -- A guest cannot place.
  test.eq(code(s:ui("online.furniture.place", {piece = "armchair", x = x, y = y, z = INSIDE.z}, "s2")), "not_owner")
end)

test("the limit: max_pieces per home", function(s)
  s:config({max_pieces = 3})
  local w = services(s)
  inside(s, w, "c1", "s1")
  for n = 1, 3 do ok(place(s, "armchair", n, 0)) end
  local r = place(s, "armchair", 0, 2)
  test.eq(code(r), "limit")
  test.ok(r.message:find("3 pieces"), r.message)
  test.eq(ok(s:ui("online.furniture.session", {}, "s1")).count, 3)
end)

test("move, turn, restyle and remove; angles wrap; a piece that is gone is refused", function(s)
  local w = services(s)
  inside(s, w, "c1", "s1")
  ok(place(s, "armchair", 1, 1))
  s:advance(200)
  local x, y, z = at(-3, 4, 0.5)
  ok(s:ui("online.furniture.move", {id = 1, x = x, y = y, z = z}, "s1"))
  s:advance(200)
  ok(s:ui("online.furniture.move", {id = 1, turn = -15}, "s1"))
  s:advance(200)
  ok(s:ui("online.furniture.move", {id = 1, turn = -175}, "s1"))
  s:advance(200)
  ok(s:ui("online.furniture.restyle", {id = 1, variant = 99}, "s1"))
  local p = s:store_get("layout:c1:key-lento-house").pieces[1]
  test.eq({p.x, p.y, p.z, p.rz, p.v}, {-3, 4, 0.5, 170, 8})
  s:advance(200)
  test.eq(code(s:ui("online.furniture.move", {id = 1, x = x + 20, y = y, z = z}, "s1")), "outside")
  s:advance(200)
  local r = ok(s:ui("online.furniture.remove", {id = 1}, "s1"))
  test.eq({r.count, r.text}, {0, "Removed: Armchair"})
  s:advance(200)
  test.eq(code(s:ui("online.furniture.remove", {id = 1}, "s1")), "not_found")
  test.eq(code(s:ui("online.furniture.move", {id = "x"}, "s1")), "invalid")
end)

test("undo and redo: place, move and remove go back and forth; Done clears the stack", function(s)
  local w = services(s)
  inside(s, w, "c1", "s1")
  ok(place(s, "armchair", 1, 1))
  s:advance(200)
  local x, y, z = at(2, 2, 0)
  ok(s:ui("online.furniture.move", {id = 1, x = x, y = y, z = z}, "s1"))
  s:advance(200)
  ok(s:ui("online.furniture.remove", {id = 1}, "s1"))
  local function step(name)
    s:advance(200)
    return ok(s:ui("online.furniture." .. name, {}, "s1"))
  end
  test.eq(step("undo").count, 1, "the removed piece is back")
  test.eq(s:store_get("layout:c1:key-lento-house").pieces[1].x, 2)
  step("undo")
  test.eq(s:store_get("layout:c1:key-lento-house").pieces[1].x, 1, "moved back")
  local r = step("undo")
  test.eq({r.count, r.can_undo, r.can_redo}, {0, false, true}, "the placement undone")
  s:advance(200)
  test.eq(code(s:ui("online.furniture.undo", {}, "s1")), "invalid", "nothing left to undo")
  test.eq(step("redo").count, 1)
  test.eq(step("redo").count, 1)
  test.eq(s:store_get("layout:c1:key-lento-house").pieces[1].x, 2, "moved again")
  ok(s:ui("online.furniture.done", {}, "s1"))
  r = ok(s:ui("online.furniture.session", {}, "s1"))
  test.eq({r.can_undo, r.can_redo}, {false, false}, "Done cleared the stack")
end)

test("a new change clears Redo; the stack keeps undo_steps", function(s)
  s:config({undo_steps = 2})
  local w = services(s)
  inside(s, w, "c1", "s1")
  for n = 1, 3 do ok(place(s, "vase", n, 0)) end
  s:advance(200)
  ok(s:ui("online.furniture.undo", {}, "s1"))
  s:advance(200)
  ok(s:ui("online.furniture.undo", {}, "s1"))
  s:advance(200)
  test.eq(code(s:ui("online.furniture.undo", {}, "s1")), "invalid", "only two steps kept")
  local r = ok(place(s, "vase", 0, 3))
  test.eq({r.can_redo, r.count}, {false, 2})
end)

test("changes too fast are refused", function(s)
  local w = services(s)
  inside(s, w, "c1", "s1")
  ok(place(s, "armchair", 1, 1))
  local x, y, z = at(0, 0, 0)
  test.eq(code(s:ui("online.furniture.place", {piece = "armchair", x = x, y = y, z = z}, "s1")), "too_fast")
end)

test("the layout goes out in parts of 30; a retired piece is kept but not sent", function(s)
  local w = services(s)
  local pieces = {}
  for n = 1, 64 do pieces[n] = {id = n, p = "armchair", v = 1, x = n / 10, y = 0, z = 0, rz = 0, paid = 0} end
  pieces[65] = {id = 65, p = "a-retired-piece", v = 1, x = 0, y = 0, z = 0, rz = 0, paid = 0}
  s:store_set("layout:c1:key-lento-house", {v = 1, rev = 7, next = 66, pieces = pieces})
  inside(s, w, "c1", "s1")
  local got = layouts(s, "s1")
  test.eq(#got, 3)
  test.eq({got[1].part, got[1].parts, #got[1].pieces, #got[2].pieces, #got[3].pieces, got[3].rev}, {1, 3, 30, 30, 4, 7})
  test.eq(got[3].pieces[4][1], 64)
  test.eq(ok(s:ui("online.furniture.session", {}, "s1")).count, 65, "still in the layout")
end)

test("entering sends the layout, leaving clears it; a guest sees the owner's room", function(s)
  local w = services(s)
  s:store_set("layout:c1:key-lento-house", {v = 1, rev = 3, next = 2, pieces = {{id = 1, p = "fridge", v = 1, x = 1, y = 2, z = 0, rz = 90, paid = 0}}})
  inside(s, w, "c2", "s2", "c1")
  local g = layouts(s, "s2")
  test.eq({#g, g[1].owner, g[1].home, g[1].edit, #g[1].pieces, g[1].rev}, {1, "c1", "key-lento-house", false, 1, 3})
  w.rooms.c2 = nil
  s:clear_messages()
  s:emit("online.home.left", {character_id = "c2", home_id = "key-lento-house", owner = "c1"})
  g = layouts(s, "s2")
  test.eq({#g, g[1].home, #g[1].pieces, g[1].rev}, {1, "", 0, 0}, "cleared")
  -- A character already inside when it is activated (Start Inside, a restart of this resource).
  w.rooms.c1 = {home = "key-lento-house", owner = "c1", session = "s1"}
  s:clear_messages()
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  test.eq(#layouts(s, "s1"), 1)
  test.eq(layouts(s, "s1")[1].edit, true)
end)

test("H (begin) and /furnish open the editor page for the owner inside; refused elsewhere", function(s)
  local w = services(s)
  test.eq(code(s:ui("online.furniture.begin", {}, "s1")), "not_inside")
  test.eq(s:command("furnish", {"s1"}), "Go inside your own home to furnish it.")
  inside(s, w, "c1", "s1")
  s:clear_messages()
  test.eq(ok(s:ui("online.furniture.begin", {}, "s1")).home, "Key Lento House")
  local open = s:messages({kind = "ui.send", name = "online.page.open", to = "s1"})
  test.eq({#open, open[1].data.page}, {1, "furniture"})
  test.eq(s:command("furnish", {"s1"}), "Opening the furniture editor.")
  inside(s, w, "c2", "s2", "c1")
  test.eq(code(s:ui("online.furniture.begin", {}, "s2")), "not_owner")
end)

test("prices: a priced piece is paid from cash when placed and paid back when removed or undone", function(s)
  local w = services(s, {cash = {c1 = 1000 * 100}})
  s:config({refund_percent = 50})
  -- A catalogue of two pieces, one priced.
  s:config({pieces = {{id = "gold-chair", label = "Gold chair", category = "seating", price = 600, keys = {"00000000000000AA"}, bottoms = {0}},
                      {id = "plain-chair", label = "Plain chair", category = "seating", price = 0, keys = {"00000000000000BB"}}}})
  inside(s, w, "c1", "s1")
  local r = ok(s:ui("online.furniture.session", {}, "s1"))
  test.eq({r.prices, r.cash}, {true, 1000})
  test.eq(ok(s:ui("online.furniture.catalogue", {}, "s1")).items[1].price_text, "$600")
  r = ok(place(s, "gold-chair", 1, 0))
  test.eq({r.cash, r.text, w.takes}, {400, "Placed: Gold chair ($600)", 1})
  test.eq(code(place(s, "gold-chair", 2, 0)), "insufficient_funds")
  test.eq(s:store_get("layout:c1:key-lento-house").pieces[1].paid, 600)
  s:advance(200)
  r = ok(s:ui("online.furniture.remove", {id = 1}, "s1"))
  test.eq({r.cash, r.text}, {700, "Removed: Gold chair ($300 back)"})
  s:advance(200)
  r = ok(s:ui("online.furniture.undo", {}, "s1"))
  test.eq({r.count, r.cash}, {1, 100}, "putting it back buys it again")
  s:advance(200)
  r = ok(s:ui("online.furniture.undo", {}, "s1"))
  test.eq({r.count, r.cash}, {0, 400}, "undoing the placement pays back half")
  test.eq(w.cash.c1, 400 * 100)
  ok(place(s, "plain-chair", 1, 0))
  test.eq(w.takes, 3, "a free piece takes nothing")
end)

test("count: how many pieces a home holds", function(s)
  local w = services(s)
  inside(s, w, "c1", "s1")
  ok(place(s, "armchair", 1, 0))
  ok(place(s, "armchair", 2, 0))
  test.eq(s:export("count", "c1", "key-lento-house"), 2)
  test.eq(s:export("count", "c1", "elsewhere"), 0)
end)

test("no character: the page is told so", function(s)
  services(s)
  s:player({session = "s9", name = "Nobody"})
  test.eq(code(s:ui("online.furniture.session", {}, "s9")), "no_character")
end)

-- A plain JSON writer for sizes only (the server's encoder writes the same shapes).
local function json(v)
  local t = type(v)
  if t == "table" then
    if #v > 0 or next(v) == nil then
      local out = {}
      for _, x in ipairs(v) do out[#out + 1] = json(x) end
      return "[" .. table.concat(out, ",") .. "]"
    end
    local out = {}
    for k, x in pairs(v) do out[#out + 1] = string.format("%q", tostring(k)) .. ":" .. json(x) end
    return "{" .. table.concat(out, ",") .. "}"
  elseif t == "string" then return string.format("%q", v)
  elseif t == "number" then return (math.type(v) == "integer" or v ~= math.floor(v)) and tostring(v) or string.format("%d", v)
  end
  return tostring(v)
end

test("every catalogue page, My pieces page and layout part fits in one 4 KB record", function(s)
  local w = services(s)
  local biggest = 0
  for _, cat in ipairs({"all", "seating", "tables", "beds", "storage", "lighting", "decor", "art", "appliances"}) do
    local first = ok(s:ui("online.furniture.catalogue", {category = cat}, "s1"))
    for page = 1, first.pages do
      local r = ok(s:ui("online.furniture.catalogue", {category = cat, page = page}, "s1"))
      biggest = math.max(biggest, #json(r))
    end
  end
  test.ok(biggest + 120 < 4096, "the largest catalogue page is " .. biggest .. " bytes")
  local pieces = {}
  for n = 1, 80 do pieces[n] = {id = 1000 + n, p = "sofa-three", v = 8, x = -12.345, y = 23.456, z = -3.21, rz = -172.5, paid = 0} end
  s:store_set("layout:c1:key-lento-house", {v = 1, rev = 123456, next = 1081, pieces = pieces})
  inside(s, w, "c1", "s1")
  for _, part in ipairs(layouts(s, "s1")) do
    local size = #('{"t":"event","script":true,"name":"online.furniture","data":' .. json(part) .. "}")
    test.ok(size < 4096, "a layout part is " .. size .. " bytes")
  end
  test.ok(#json(ok(s:ui("online.furniture.pieces", {}, "s1"))) + 120 < 4096, "My pieces")
end)

local function sold(s, sale, from, to, source)
  s:start()
  s.queue[#s.queue + 1] = {name = "online.home.sold", payload = {sale = sale, from = from, to = to, home_id = "key-lento-house"}, source = source or "online.property"}
  s:_deliver()
end
test("a home sold to a player: its furniture goes with it, once, and what the buyer places after stays", function(s)
  local w = services(s)
  inside(s, w, "c1", "s1")
  ok(place(s, "armchair"))
  ok(place(s, "sofa-two", 1, 1))
  sold(s, "deal:1", "c1", "c2", "online.races")
  test.eq(#s:store_get("layout:c1:key-lento-house").pieces, 2, "only online.property may say so")
  sold(s, "deal:1", "c1", "c2")
  test.eq({#s:store_get("layout:c1:key-lento-house").pieces, #s:store_get("layout:c2:key-lento-house").pieces}, {0, 2})
  inside(s, w, "c2", "s2")
  s:advance(200)
  local x, y, z = at(2, 2, 0)
  ok(s:ui("online.furniture.place", {piece = "armchair", variant = 1, x = x, y = y, z = z, rz = 0}, "s2"))
  sold(s, "deal:1", "c1", "c2")
  test.eq(#s:store_get("layout:c2:key-lento-house").pieces, 3, "told again after a stop: nothing changes")
end)

test("online.property hears that sold homes keep their furniture, whichever of the two started first", function(s)
  services(s)
  s:start()
  local function said() local n = 0 for _, e in ipairs(s.emitted) do if e.name == "online.furniture.moves" then n = n + 1 end end return n end
  test.eq(said(), 1)
  for _, id in ipairs({"online.races", "online.property"}) do
    s.queue[#s.queue + 1] = {name = "resource.started", payload = {id = id}, source = "host"}
    s:_deliver()
  end
  test.eq(said(), 2)
end)

-- ---- 12-24: a call the server cuts off (its time limit) ----------------------------------------------------------------
local function priced(s)
  local w = services(s, {cash = {c1 = 1000 * 100, c2 = 0}})
  s:config({refund_percent = 50, pieces = {{id = "gold-chair", label = "Gold chair", category = "seating", price = 600, keys = {"00000000000000AA"}, bottoms = {0}}}})
  inside(s, w, "c1", "s1")
  return w
end
local function pieces(s, owner) return #((s:store_get("layout:" .. (owner or "c1") .. ":key-lento-house") or {pieces = {}}).pieces) end
local CUTS = {{"economy.take", 1}, {"economy.grant", 1}, {"store.incr", 1}, {"store.set_many", 1}, {"store.set_many", 2},
              {"store.set", 1}, {"store.set", 2}, {"store.delete", 1}, {"store.get", 1}, {"store.get", 2}, {"store.get", 3}}
for _, c in ipairs(CUTS) do
  local at_ = " cut off at " .. c[1] .. " " .. c[2] .. ": "
  test("a bought piece" .. at_ .. "it is there and paid, or neither", function(s)
    local w = priced(s)
    s:cut(c[1], c[2])
    pcall(place, s, "gold-chair", 1, 0)
    s.cuts = nil
    s:advance(5000)
    test.eq(w.cash.c1 / 100 + 600 * pieces(s), 1000)
    test.eq(s:store_get("pending:c1") or false, false, "nothing open")
  end)
  test("a sold piece" .. at_ .. "it is gone and paid back once, or neither", function(s)
    local w = priced(s)
    ok(place(s, "gold-chair", 1, 0))
    s:advance(5000)
    s:cut(c[1], c[2])
    pcall(s.ui, s, "online.furniture.remove", {id = 1}, "s1")
    s.cuts = nil
    s:advance(5000)
    test.eq(w.cash.c1 / 100, pieces(s) == 1 and 400 or 700)
    s:ui("online.furniture.remove", {id = 1}, "s1")
    s:advance(5000)
    test.eq({pieces(s), w.cash.c1 / 100}, {0, 700}, "asked again: paid back once")
  end)
  test("undo" .. at_ .. "a piece put back is bought once", function(s)
    local w = priced(s)
    ok(place(s, "gold-chair", 1, 0))
    s:advance(200)
    ok(s:ui("online.furniture.remove", {id = 1}, "s1"))
    s:advance(5000)
    s:cut(c[1], c[2])
    pcall(s.ui, s, "online.furniture.undo", {}, "s1")
    s.cuts = nil
    s:advance(5000)
    s:ui("online.furniture.undo", {}, "s1")
    s:advance(5000)
    local n = pieces(s)
    test.ok(n <= 1, "never two")
    test.eq(w.cash.c1 / 100, n == 1 and 100 or 400)
  end)
end
test("a refund the bank refuses is paid later, once", function(s)
  local w = priced(s)
  ok(place(s, "gold-chair", 1, 0))
  local grant = s.natives["economy.grant"].fn
  s.natives["economy.grant"].fn = function() error("unavailable: ledger", 0) end
  s:advance(200)
  ok(s:ui("online.furniture.remove", {id = 1}, "s1"))
  test.eq(w.cash.c1, 400 * 100)
  s:advance(200)
  test.eq(code(s:ui("online.furniture.undo", {}, "s1")), "failed", "nothing else moves until it is paid")
  s.natives["economy.grant"].fn = grant
  s:advance(30000)
  test.eq({w.cash.c1, pieces(s)}, {700 * 100, 0})
end)
for _, c in ipairs({{"economy.grant", 1}, {"store.set_many", 1}, {"store.get", 2}}) do
  test("a sold home whose move is cut off at " .. c[1] .. " " .. c[2] .. ": the furniture goes along, the old pieces are paid once", function(s)
    local w = priced(s)
    ok(place(s, "gold-chair", 1, 0))
    s:store_set("layout:c2:key-lento-house", {v = 1, rev = 1, next = 2, pieces = {{id = 1, p = "gold-chair", v = 1, x = 0, y = 0, z = 0, rz = 0, paid = 600}}})
    s:advance(5000)
    s:cut(c[1], c[2])
    pcall(sold, s, "deal:9", "c1", "c2")
    s:advance(6000)
    test.eq({pieces(s, "c1"), pieces(s, "c2"), w.cash.c2}, {0, 1, 300 * 100})
    test.eq(s:store_get("layout:c2:key-lento-house").sale, "deal:9")
  end)
end

-- ---- 1.2.0: a house built with online.builder ------------------------------------------------------------------------------
local LOT = {home = "lot:bay", name = "Bay View", owner = "c1", inside = {x = 500, y = 600, z = 10}, radius = 15, below = 3, above = 9}
local function at_lot(s, id, session, room, source) s:emit("online.builder.room", {character_id = id, session = session, room = room}, source or "online.builder") end
test("a built house is furnished like a home: the owner places, others near see it, leaving clears it", function(s)
  services(s)
  s:start()
  at_lot(s, "c1", "s1", LOT, "acme.evil")
  test.eq(code(s:ui("online.furniture.session", {}, "s1")), "not_inside", "only online.builder says who is at one")
  at_lot(s, "c1", "s1", LOT)
  at_lot(s, "c2", "s2", LOT)
  test.eq(ok(s:ui("online.furniture.session", {}, "s1")).home, {id = "lot:bay", name = "Bay View"})
  test.eq(code(s:ui("online.furniture.session", {}, "s2")), "not_owner")
  s:clear_messages()
  s:advance(200)
  ok(s:ui("online.furniture.place", {piece = "armchair", variant = 1, x = 503, y = 598, z = 10, rz = 0}, "s1"))
  test.eq(#layouts(s, "s2")[1].pieces, 1)
  test.eq(layouts(s, "s2")[1].base, {x = 500, y = 600, z = 10})
  s:advance(200)
  test.eq(code(s:ui("online.furniture.place", {piece = "armchair", variant = 1, x = 540, y = 600, z = 10, rz = 0}, "s1")), "outside")
  s:clear_messages()
  at_lot(s, "c2", "s2", nil)
  test.eq(#layouts(s, "s2")[1].pieces, 0)
  s:emit("resource.stopped", {id = "online.builder"})
  test.eq(code(s:ui("online.furniture.session", {}, "s1")), "not_inside")
end)
test("a lot sold back: its furniture goes and is paid back once, also when the call is cut off", function(s)
  local w = services(s)
  s:start()
  s.store["layout:c1:lot:bay"] = {value = {v = 1, rev = 3, next = 3, pieces = {{id = 1, p = "armchair", v = 1, x = 0, y = 0, z = 0, rz = 0, paid = 100}, {id = 2, p = "armchair", v = 1, x = 1, y = 0, z = 0, rz = 0, paid = 50}}}}
  local back = (math.floor(100 * test.config.refund_percent / 100) + math.floor(50 * test.config.refund_percent / 100)) * 100
  local had = w.cash.c1
  local e = {lot = "bay", home = "lot:bay", owner = "c1", sale = "builder:bay:9"}
  s:emit("online.builder.sold", e, "acme.evil")
  test.eq(#s:store_get("layout:c1:lot:bay").pieces, 2)
  s:expect_errors()
  s:cut("economy.grant")
  s:emit("online.builder.sold", e, "online.builder")
  s:advance(4000)
  test.eq({#s:store_get("layout:c1:lot:bay").pieces, w.cash.c1 - had}, {0, back})
  s:emit("online.builder.sold", e, "online.builder")
  test.eq(w.cash.c1 - had, back)
end)
