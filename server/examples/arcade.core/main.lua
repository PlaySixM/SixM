-- SixM Arcade: who plays what with whom. Quick play with a vote, a picked game, private matches with a code, parties, the Tour and
-- the numbers each player keeps. A match itself is match.lua, a minigame one file in games/. How they fit together:
-- docs/developers/ARCADE.md. The page asks through arcade.core.* methods; nothing it says is trusted. No money anywhere.
local K = require("kit")
local T = require("texts")
local M = require("match")
local S = require("seats")
local cfg = msix.config or {}
local now = msix.time.now_ms
local function tab(v) return type(v) == "table" and v or {} end
local function num(v, default, lo, hi)
  v = tonumber(v)
  if not v or v ~= v then v = default end
  return math.floor(K.clamp(v, lo, hi))
end

-- Other words from the configuration, over the ones of texts.lua.
local function over(base, new)
  for k, v in pairs(new) do
    if type(v) == "table" and type(base[k]) == "table" then over(base[k], v) elseif type(v) == "string" and type(base[k]) == "string" then base[k] = v end
  end
end
over(T, tab(cfg.texts))
M.weapons, M.cars = tab(cfg.weapons), tab(cfg.cars)

local opt = {welcome = num(cfg.welcome_s, 3, 0, 60) * 1000, solo = num(cfg.solo_s, 12, 3, 300) * 1000, lobby = num(cfg.lobby_s, 20, 3, 300) * 1000, ready = num(cfg.ready_s, 3, 0, 30) * 1000,
             results = num(cfg.results_s, 12, 3, 60) * 1000, legs = num(cfg.tour_games, 5, 2, 9), choices = num(cfg.choices, 4, 2, 6), idle = num(cfg.idle_matches, 2, 1, 20),
             back = num(cfg.back_s, 120, 5, 600) * 1000, matches = num(tab(cfg.queue).max_matches, 12, 1, 64)}
local ai = tab(cfg.ai)
ai = {on = ai.enabled ~= false, most = num(ai.most_per_match, 7, 0, S.MOST - 1), all = num(ai.most_in_all, 48, 0, 128), level = S.LEVELS[ai.level] and ai.level or "auto"}
local ORIGIN, LOOK = tab(cfg.origin), tab(cfg.look)
local rng = K.rng(cfg.seed or (os.time() % 100000) * 1000 + math.random(0, 999))

-- ---- the games ------------------------------------------------------------------------------------------------------------
local games, order, limit = {}, {}, {}   -- limit: id -> {max, fill}
for _, id in ipairs(tab(cfg.games)) do
  local ok, def = pcall(require, "games." .. tostring(id))
  if ok and type(def) == "table" and def.id == id and type(def.make) == "function" and T.games[id] and not games[id] then
    games[id], order[#order + 1], limit[id] = def, id, S.limits(def, tab(cfg.limits)[id] or tab(cfg.limits).all)
  else msix.log.error("arcade: the game '" .. tostring(id) .. "' is left out: " .. (ok and "no id, make or texts" or tostring(def))) end
end
local WIDEST, FEWEST = 2, S.MOST   -- the most people any game takes; the fewest players a good match has
for _, l in pairs(limit) do WIDEST, FEWEST = math.max(WIDEST, l.max), math.min(FEWEST, l.fill) end

-- ---- state ----------------------------------------------------------------------------------------------------------------
local players = {}   -- session -> {session, pid, name, cid, account, party, room, ...}
local by_pid = {}
local rooms = {}     -- id -> room
local lost = {}      -- character -> {room, pid, till}: who dropped out of a match and may come back; the place is theirs until then
local line = {}      -- who waits for a free match, first come first served: {id, want, players} or {id, room} (a private match)
local forms = {}     -- character -> how it goes this evening (S.form)
local next_pid, next_room, next_party, next_ai = 1, 1, 1, -1

local function refuse(code, text) error(code .. ": " .. (text or T.core["no_" .. code] or code), 0) end
local function emit(session, name, data) pcall(msix.ui.emit, {to = session, name = "arcade.core." .. name, data = data}) end
local function send(session, name, data) pcall(msix.ui.send, {session = session, name = name, data = data}) end
local function tell(p, text) send(p.session, "online.notify", {text = text}) end
local function clean_name(s)
  s = S.plain(tostring(s or ""):gsub("%c", ""))
  if s == "" then s = "Player" end
  local n = utf8.len(s)
  if not n then return (s:gsub("[\128-\255]", "?"):sub(1, 20)) end
  return n > 20 and s:sub(1, utf8.offset(s, 21) - 1) or s
end
local function count(t) local n = 0; for _ in pairs(t) do n = n + 1 end return n end
local function free_players() local n = 0; for _, p in pairs(players) do if not p.room then n = n + 1 end end return n end

-- ---- how many sit where ---------------------------------------------------------------------------------------------------
-- Places kept for those who lost the connection; not counting the ones of `coming`, who take theirs now.
local function held(room, coming)
  local n = 0
  for cid, l in pairs(lost) do
    local own = l.room ~= room or l.till <= now()
    for _, p in ipairs(coming or {}) do own = own or p.cid == cid end
    if not own then n = n + 1 end
  end
  return n
end
-- How many people a room takes now: a match and the games of a Tour that are still to come have limits of their own.
local function cap(room)
  local most = room.max
  if room.match and room.game then most = math.min(most, limit[room.game.id].max) end
  local t = room.tour
  if t and not t.final then for i = math.max(1, t.leg), t.legs do most = math.min(most, limit[t.all[i]].max) end end
  return most
end
local function takes(room, list) return #room.members > 0 and #room.members + held(room, list) + #list <= cap(room) end
local function crowd(room) return #room.members + held(room) end

local function gone_ai(room, b) local e = room.match and room.match.by[b.session]; return e and not e.here end
local function robots(room)   -- how many play in it now, nil for none
  local n = 0
  for _, b in ipairs(room.match and room.bots or {}) do if not gone_ai(room, b) then n = n + 1 end end
  return n > 0 and n or nil
end
local function ai_left()
  local n = ai.all
  for _, r in pairs(rooms) do for _, b in ipairs(r.bots or {}) do if not gone_ai(r, b) then n = n - 1 end end end
  return n
end
local ai_rest = 0   -- the server had no AI player left: not asked again before then
local function ai_here() return ai.on and ai.most > 0 and type(msix.arena) == "table" and type(msix.arena.ai_add) == "function" end
local function has_ai(room)
  return ai_here() and not (room.settings and room.settings.ai == false) and now() >= ai_rest and ai_left() > 0
end
local function ai_seats(room, l, def)
  if not has_ai(room) then return 0 end
  local running = 0
  for _, r in pairs(rooms) do if r ~= room and r.match then running = running + 1 end end
  local most = math.min(l.max, room.max)
  return S.ai({people = #room.members, fill = math.min(l.fill, most), max = most, even = def and def.even, most = ai.most, left = ai_left(), others = math.max(0, opt.matches - running - 1)})
end
local function can_play(room) return #room.members >= 2 or #room.members == 1 and has_ai(room) end
local function fits(room, id)
  local l = limit[id]
  return crowd(room) <= math.min(l.max, room.max) and (games[id].min <= #room.members or has_ai(room) and games[id].min <= l.fill)
end
-- The game a room is about to play, as far as one can say: its limits, and the game itself when it is sure.
local function ahead(room)
  if room.state == "vote" then
    local votes, top, l = {}, 0, nil
    for _, id in pairs(room.votes) do votes[id] = (votes[id] or 0) + 1; top = math.max(top, votes[id]) end
    for _, id in ipairs(room.choices) do if (votes[id] or 0) == top and (not l or limit[id].fill < l.fill) then l = limit[id] end end
    if l then return l end
  elseif room.game and not room.is_tour then return limit[room.game.id], room.game end
  return {max = WIDEST, fill = FEWEST}
end
-- The AI players who would come if it started now, by name, so that the page can show the places filling with the ones who come.
local function named(room, n)
  local people, keep = {}, {}
  for i, p in ipairs(room.members) do people[i] = p.name end
  local taken = {}
  for _, name in ipairs(people) do taken[name:lower()] = true end
  for _, name in ipairs(room.names or {}) do if not taken[name:sub(1, -#S.TAG - 1):lower()] then keep[#keep + 1] = name end end
  if #keep < n then
    for _, name in ipairs(keep) do people[#people + 1] = name:sub(1, -#S.TAG - 1) end
    for _, name in ipairs(S.names(n - #keep, people, rng)) do keep[#keep + 1] = name end
  end
  room.names = keep
  return {table.unpack(keep, 1, n)}
end

-- ---- what a page sees -----------------------------------------------------------------------------------------------------
local function game_view(def) return def and {id = def.id, name = T.games[def.id].name, rule = T.games[def.id].rule} or nil end
local function left_ms(at) return at and math.max(0, at - now()) or nil end
local ROWS = 10   -- a page message is 4096 bytes: the first ten and oneself
local function some_rows(list, me)
  local out = {}
  for i, r in ipairs(list) do
    if i <= ROWS or r.pid == me.pid then
      local c = K.copy(r)
      c.me = r.pid == me.pid or nil
      out[#out + 1] = c
    end
  end
  return out
end
local function place_in_line(e) for i, o in ipairs(line) do if o == e then return i end end end
local function line_view(e) return {place = place_in_line(e), of = #line, kind = e.want.kind, name = e.want.def and T.games[e.want.def.id].name or nil, players = #e.players} end
local function room_view(room, me)
  local v = {id = room.id, kind = room.kind, state = room.state, max = cap(room), host = room.host and room.host.pid, in_ms = left_ms(room.ends_at),
             code = room.code, players = {}, game = room.state ~= "vote" and room.state ~= "waiting" and game_view(room.state == "results" and room.played_game or room.game) or nil}
  for _, p in ipairs(room.members) do
    local e = room.match and room.match.by[p.session]
    v.players[#v.players + 1] = {pid = p.pid, name = p.name, me = p == me or nil, host = p == room.host or nil, ready = p.ready or room.votes and room.votes[p.pid] and true or nil,
                                 points = e and e.points or nil, out = e and not e.alive and room.state == "playing" or nil, watch = e and e.watching or nil, colour = e and e.colour or nil}
  end
  if room.match then
    for _, e in ipairs(room.match.list or {}) do
      if e.ai and e.here then v.players[#v.players + 1] = {pid = e.pid, name = e.name, ai = true, points = e.points, out = not e.alive and room.state == "playing" or nil, colour = e.colour} end
    end
  end
  for _, l in pairs(lost) do if l.room == room and l.till > now() then v.players[#v.players + 1] = {pid = l.pid, name = l.name, away = true} end end
  local n = #room.members
  if not room.match and room.state ~= "results" then
    if not can_play(room) then v.need = 2 - n end
    local l, def = ahead(room)
    local bots = ai_seats(room, l, def)
    v.places = math.max(crowd(room), n + bots, math.min(l.fill, room.max))
    if bots > 0 then v.ai = named(room, bots) end
    if room.ends_at and room.since then v.all_ms = room.ends_at - room.since end
    v.line = room.line and place_in_line(room.line) or nil
  end
  if room.state == "vote" then
    v.vote = {mine = room.votes[me.pid], choices = {}}
    for i, id in ipairs(room.choices) do
      local votes = 0
      for _, w in pairs(room.votes) do if w == id then votes = votes + 1 end end
      local g = game_view(games[id])
      v.vote.choices[i] = {game = id, name = g.name, rule = g.rule, votes = votes, again = id == room.last or nil}
    end
  end
  if room.kind == "private" then
    v.settings, v.can_start = K.copy(room.settings), me == room.host and can_play(room) and room.state == "lobby" and not room.line or nil
    v.settings.max, v.settings.most = room.max, room.most
    if not ai_here() then v.settings.ai, v.settings.level = nil, nil end   -- nothing to choose
  end
  if room.match then v.round, v.rounds = room.match.round, room.match.rounds end
  if room.results and room.state == "results" then v.results = some_rows(room.results, me) end
  if room.tour then
    v.tour = {leg = room.tour.leg, legs = room.tour.legs, games = room.tour.games, final = room.tour.final or nil, rows = some_rows(room.tour.rows, me)}
  end
  return v
end
local function open_view()
  local list = {}
  for _, room in pairs(rooms) do
    if room.kind ~= "private" and #room.members > 0 and crowd(room) < cap(room) then
      local g = room.game and room.state ~= "vote" and room.state ~= "waiting" and room.game or nil
      list[#list + 1] = {room = room.id, kind = room.kind, state = room.state, game = g and g.id, name = g and T.games[g.id].name, players = #room.members, max = cap(room), ai = robots(room),
                         watch = room.match and true or nil, in_ms = left_ms(room.ends_at), leg = room.tour and room.tour.leg, legs = room.tour and room.tour.legs}
    end
  end
  table.sort(list, function(a, b) if (a.watch or false) ~= (b.watch or false) then return not a.watch end return a.room < b.room end)
  for i = #list, 13, -1 do list[i] = nil end
  return list
end
local function party_view(party, me)
  if not party then return nil end
  local v = {leader = party.leader.pid, members = {}, asked = {}}
  for _, p in ipairs(party.members) do v.members[#v.members + 1] = {pid = p.pid, name = p.name, me = p == me or nil, room = p.room and p.room.id} end
  for p, till in pairs(party.asked) do if till > now() then v.asked[#v.asked + 1] = {pid = p.pid, name = p.name} end end
  table.sort(v.asked, function(a, b) return a.pid < b.pid end)
  return v
end
local function back_view(p)
  local l = lost[p.cid]
  if l and not p.room and l.till > now() then return {name = l.room.game and T.games[l.room.game.id].name or T.core.arcade, in_ms = l.till - now()} end
end
local function able(p)
  if type(msix.arena) ~= "table" then return false end
  local ok, yes = pcall(msix.arena.supported, {session = p.session})
  return ok and yes == true
end
local function state_view(p)
  p.asked_at = now()
  local v = {supported = able(p), online = count(players), pid = p.pid, name = p.name, room = p.room and room_view(p.room, p), party = party_view(p.party, p), back = back_view(p)}
  if p.line then v.line = line_view(p.line) end
  if not p.room then v.open = open_view() end
  for _, q in pairs(players) do
    local till = q.party and q.party.leader == q and q.party.asked[p]
    if till and till > now() then v.invites = v.invites or {}; v.invites[#v.invites + 1] = {from = q.pid, name = q.name, in_ms = till - now()} end
  end
  return v
end

-- Pages are told a moment later, so that ten changes at once are one message.
local dirty, dirty_open, telling, telling_open = {}, false, false, false
local function push(room)
  dirty[room] = true
  if telling then return end
  telling = true
  msix.timer.after(150, function()
    telling = false
    local list = dirty
    dirty = {}
    for r in pairs(list) do if rooms[r.id] then for _, p in ipairs(r.members) do emit(p.session, "room", {room = room_view(r, p)}) end end end
  end)
end
local function push_open()
  if telling_open then return end
  telling_open = true
  msix.timer.after(2000, function()
    telling_open = false
    local v = {open = open_view(), online = count(players)}
    for _, p in pairs(players) do if not p.room and p.asked_at and now() - p.asked_at < 600000 then emit(p.session, "open", v) end end
  end)
end
-- The places in the line have changed.
local telling_line = false
local function push_line()
  if telling_line then return end
  telling_line = true
  msix.timer.after(150, function()
    telling_line = false
    for _, e in ipairs(line) do
      if e.room then push(e.room) else for _, p in ipairs(e.players) do emit(p.session, "line", {line = line_view(e)}) end end
    end
  end)
end
local function push_party(party) for _, p in ipairs(party.members) do emit(p.session, "party", {party = party_view(party, p)}) end end

-- ---- numbers each player keeps --------------------------------------------------------------------------------------------
local function stats_key(p) return "p:" .. tostring(p.account or p.cid) end
local function stats_of(p)
  if not p.stats then
    local ok, s = pcall(msix.store.get, stats_key(p))
    p.stats = ok and type(s) == "table" and s or {}
    p.stats.games = tab(p.stats.games)
  end
  return p.stats
end
local function add(t, k, n) t[k] = (tonumber(t[k]) or 0) + n end
local function keep_stats(room, m)
  local write, people = {}, 0
  for _, e in ipairs(m.results) do if not e.ai then people = people + 1 end end
  for _, e in ipairs(m.results) do
    local p = by_pid[e.pid]
    if p and not e.ai then
      local s = stats_of(p)
      local g = tab(s.games[m.def.id])
      s.games[m.def.id] = g
      add(s, "played", 1); add(g, "p", 1)
      if people > 1 and e.place == 1 and e.here then add(s, "won", 1); add(g, "w", 1) end   -- a win against AI players alone is none
      if people > 1 and e.best and (not g.b or (m.def.best_low and e.best < g.b) or (not m.def.best_low and e.best > g.b)) then g.b = e.best end
      write[stats_key(p)] = s
    end
  end
  if room.tour and room.tour.final then
    for _, r in ipairs(room.tour.rows) do
      local p = by_pid[r.pid]
      if p then
        local s = stats_of(p)
        add(s, "tours", 1)
        if #room.tour.rows > 1 and r.place == 1 then add(s, "tours_won", 1) end
        write[stats_key(p)] = s
      end
    end
  end
  if next(write) then
    local ok, why = pcall(msix.store.set_many, write)
    if not ok then msix.log.warn("arcade: the numbers of a match were not kept:", tostring(why)) end
  end
end

-- ---- rooms: the players of a match before, during and after it ------------------------------------------------------------
local refresh, begin, next_up, close_room, serve_line, enter, start

-- Something has become free, or may have: who waits in the line is looked after a moment later, never in the middle of a change.
local looking = false
local function look_soon()
  if looking then return end
  looking = true
  msix.timer.after(50, function()
    looking = false
    serve_line()
    local list = {}   -- rooms where one waits for an AI player, or had one in view who is taken now
    for _, r in pairs(rooms) do if not r.match and r.state ~= "results" and r.could ~= can_play(r) then list[#list + 1] = r end end
    for _, r in ipairs(list) do if rooms[r.id] == r then refresh(r) end end
  end)
end
local function open_page(p) send(p.session, "online.page.open", {page = "arcade"}) end

local function set_state(room, state, ms, fn)
  room.state = state
  if room.timer then msix.timer.cancel(room.timer); room.timer = nil end
  room.ends_at = ms and now() + ms or nil
  if ms and fn then
    room.timer = msix.timer.after(ms, function()
      room.timer = nil
      if rooms[room.id] == room then fn(room) end
    end)
  end
  push(room)
  push_open()
  -- There is something to read or to choose: the page comes up by itself, also for those who walked around until now.
  if state == "vote" or state == "lobby" or state == "results" then for _, p in ipairs(room.members) do open_page(p) end end
  look_soon()
end
-- The clock of a room that fills up: from the first person on, longer with a second one, short when all are ready or it is full.
local function arm(room)
  local n, all = #room.members, true
  for _, p in ipairs(room.members) do if not p.ready and not (room.state == "vote" and room.votes[p.pid]) then all = false end end
  if all or crowd(room) >= cap(room) then room.hurry = room.hurry or now() else room.hurry = nil end
  if room.hurry and opt.ready == 0 then return begin(room) end
  local at = S.starts({since = room.since, changed = room.changed or room.since, people = n, hurry = room.hurry, solo = opt.solo, lobby = opt.lobby, ready = opt.ready})
  if room.timer and room.ends_at == at then return push(room) end
  if room.timer then msix.timer.cancel(room.timer) end
  room.ends_at = at
  room.timer = msix.timer.after(math.max(0, at - now()), function()
    room.timer = nil
    if rooms[room.id] == room then begin(room) end
  end)
  push(room)
  push_open()
end

local function letters()
  local set = "BCDFGHJKLMNPQRSTVWXZ"   -- no vowels: a code is never a word
  for _ = 1, 50 do
    local c = ""
    for _ = 1, 4 do local i = rng:int(1, #set); c = c .. set:sub(i, i) end
    local used = false
    for _, r in pairs(rooms) do if r.code == c then used = true end end
    if not used then return c end
  end
end
local function new_room(kind, o)
  local room = {id = next_room, kind = kind, state = "waiting", members = {}, max = WIDEST, votes = {}, played = {}}
  for k, v in pairs(o or {}) do room[k] = v end
  next_room = next_room + 1
  rooms[room.id] = room
  return room
end

local function free_arena(room)
  if room.arena then
    local a = room.arena
    room.arena, room.bots = nil, nil   -- the AI players go with it
    pcall(msix.arena.close, {arena = a})
    for _, p in ipairs(room.members) do p.inside = nil end
  end
end
close_room = function(room)
  if room.timer then msix.timer.cancel(room.timer); room.timer = nil end
  if room.match then M.stop(room.match); room.match = nil end
  free_arena(room)
  rooms[room.id] = nil
  for cid, l in pairs(lost) do
    if l.room == room then
      lost[cid] = nil
      for _, p in pairs(players) do if p.cid == cid then emit(p.session, "back", {back = false}) end end
    end
  end
  for _, p in ipairs(room.members) do p.room, p.ready = nil, nil; emit(p.session, "room", {room = false}) end
  room.members = {}
  if room.line then
    for i, e in ipairs(line) do if e == room.line then table.remove(line, i); break end end
    room.line = nil
    push_line()
  end
  push_open()
  look_soon()
end

-- keep: the ones that stay in the vote.
local function pick_choices(room, keep)
  local list, cats, have = {}, {}, {}
  for _, id in ipairs(keep or {}) do list[#list + 1], have[id], cats[games[id].category] = id, true, true end
  if not keep and room.last and fits(room, room.last) then list[1], have[room.last], cats[games[room.last].category] = room.last, true, true end
  local pool = {}
  for _, id in ipairs(order) do if not have[id] and (keep or id ~= room.last) and fits(room, id) then pool[#pool + 1] = id end end
  rng:shuffle(pool)
  -- First what has not been played lately and is of another kind than the others in the vote.
  local function rank(id) return (room.played[id] or 0) end
  for i, id in ipairs(pool) do pool[i] = {id = id, i = i, at = rank(id)} end
  table.sort(pool, function(a, b) if a.at ~= b.at then return a.at < b.at end return a.i < b.i end)
  for pass = 1, 2 do
    for _, e in ipairs(pool) do
      if #list < opt.choices and not e.used and (pass == 2 or not cats[games[e.id].category]) then
        e.used, cats[games[e.id].category] = true, true
        list[#list + 1] = e.id
      end
    end
  end
  return list
end
local function vote_winner(room)
  if #room.choices == 0 then return nil end
  local best, top = {}, -1
  for _, id in ipairs(room.choices) do
    local v = 0
    for _, w in pairs(room.votes) do if w == id then v = v + 1 end end
    if v > top then best, top = {id}, v elseif v == top then best[#best + 1] = id end
  end
  if top == 0 and #best > 1 and best[1] == room.last then table.remove(best, 1) end   -- nobody asked for the same again
  return rng:pick(best)
end
-- More people have come than one of the games in the vote takes: another one stands there now, and its votes are open again.
local function check_choices(room)
  local keep = {}
  for _, id in ipairs(room.choices) do if fits(room, id) then keep[#keep + 1] = id end end
  if #keep == #room.choices then return end
  room.choices = pick_choices(room, keep)
  local there = {}
  for _, id in ipairs(room.choices) do there[id] = true end
  for pid, id in pairs(room.votes) do if not there[id] then room.votes[pid] = nil end end
end
local function clear_ready(room) room.votes = {}; for _, p in ipairs(room.members) do p.ready = nil end end

-- A vote or a lobby begins, with its clock.
local function count_from_now(room, state)
  clear_ready(room)
  room.since, room.changed, room.hurry = now(), now(), nil
  if state == "vote" then room.choices = pick_choices(room) end
  set_state(room, state)
end
-- The room between matches: a vote or a lobby with a clock, or nobody to play with yet.
refresh = function(room)
  if #room.members == 0 then return close_room(room) end
  if room.match or room.state == "results" then return push(room) end
  room.could = can_play(room)
  if not room.could then
    local state = room.kind == "quick" and "waiting" or "lobby"
    room.since, room.hurry = nil, nil
    if room.state == state and not room.ends_at then return push(room) end
    free_arena(room)
    clear_ready(room)
    return set_state(room, state)
  end
  if room.kind == "private" and room.state ~= "vote" then   -- the host starts it
    if room.state == "lobby" and not room.ends_at then return push(room) end
    if line[1] then free_arena(room) end
    return set_state(room, "lobby")
  end
  local state = (room.kind == "quick" or room.kind == "private") and "vote" or "lobby"
  if room.state ~= state or not room.since then count_from_now(room, state) elseif state == "vote" then check_choices(room) end
  arm(room)
end

-- The games of a Tour: all different, two of one kind never in a row when it can be helped.
local function tour_games(room)
  local pool, list = {}, {}
  for _, id in ipairs(order) do if fits(room, id) then pool[#pool + 1] = id end end
  rng:shuffle(pool)
  while #list < opt.legs and #pool > 0 do
    local at = 1
    for i, id in ipairs(pool) do if #list == 0 or games[id].category ~= games[list[#list]].category then at = i; break end end
    list[#list + 1] = table.remove(pool, at)
  end
  return list
end

-- The AI players of the next match, new ones each time. Fewer when the server has no more of them.
local function hire(room, def)
  local n, sum = ai_seats(room, limit[def.id], def), 0
  local list = {}
  if n == 0 then return list end
  for _, p in ipairs(room.members) do sum = sum + (forms[p.cid] or {middle = .5}).middle end
  local names, skills = named(room, n), S.skills(n, room.settings and room.settings.level or ai.level, sum / #room.members, rng)
  for i = 1, math.min(n, #names) do
    local ok, r = pcall(msix.arena.ai_add, {arena = room.arena, name = names[i]})
    if not ok or type(r) ~= "table" or not r.session then
      msix.log.info("arcade: no more AI players now:", tostring(r))
      if i == 1 then ai_rest = now() + 15000; msix.timer.after(15050, look_soon) end
      break
    end
    list[i] = {session = r.session, pid = next_ai, name = names[i], skill = skills[i]}
    next_ai = next_ai - 1
  end
  return list
end
local function dismiss(room, m)
  for _, b in ipairs(room.bots or {}) do
    local e = m.by[b.session]
    if not (e and e.sent_off) then pcall(msix.arena.ai_remove, {session = b.session}) end   -- else the match has done it
  end
  room.bots, room.names, room.given = nil, nil, nil
end

local ended
begin = function(room)
  if not can_play(room) or room.match then return refresh(room) end
  local def
  if room.is_tour then
    if not room.tour or room.tour.final then
      local list = tour_games(room)
      if #list > 0 then room.tour = {leg = 0, legs = #list, all = list, games = {}, rows = {}, points = {}} end
    end
    local t = room.tour
    if t then
      t.leg = t.leg + 1
      if not fits(room, t.all[t.leg]) then for _, id in ipairs(order) do if fits(room, id) then t.all[t.leg] = id; break end end end
      def = games[t.all[t.leg]]
      t.games[t.leg] = def.id
    end
  elseif room.kind == "picked" then def = room.game
  elseif room.state == "vote" then def = games[vote_winner(room)]
  elseif games[room.settings.game] then def = games[room.settings.game]
  else room.choices, room.votes = pick_choices(room), {}; def = games[vote_winner(room)] end
  if not def then   -- the owner's limits leave no game for this many
    for _, p in ipairs(room.members) do tell(p, T.core.no_full) end
    return close_room(room)
  end
  if not room.arena then
    local ok, r = pcall(msix.arena.open, {id = "arcade-" .. room.id, origin = {x = ORIGIN.x or 0, y = ORIGIN.y or 0, z = ORIGIN.z or 400, heading = ORIGIN.heading or 0},
                                          kill_z = K.KILL, time = LOOK.time, weather = LOOK.weather, rules = {damage = "none"}})
    if not ok or type(r) ~= "table" or not r.arena then
      msix.log.error("arcade: no arena:", tostring(r))
      for _, p in ipairs(room.members) do tell(p, T.core.no_arena) end
      return close_room(room)
    end
    room.arena = r.arena
  end
  local bots = hire(room, def)
  room.bots, room.given = bots, {}
  local n = #room.members + #bots
  if n < 2 then   -- the server has no AI player left: somebody else has to come, or one gets free
    tell(room.members[1], T.core.no_ai)
    if room.tour then room.tour = nil end
    free_arena(room)
    room.state = "between"
    return refresh(room)
  end
  local rounds = def.rounds and def.rounds(n) or 1
  if room.settings and (room.settings.rounds or 0) > 0 then rounds = room.settings.rounds
  elseif room.is_tour then rounds = math.min(rounds, 2) end
  room.game, room.played_game, room.last, room.results, room.since = def, def, def.id, nil, nil
  room.serial = (room.serial or 0) + 1
  room.played[def.id] = room.serial
  clear_ready(room)
  local list = {}
  for i, p in ipairs(room.members) do list[i] = {session = p.session, pid = p.pid, name = p.name, party = p.party and p.party.id, inside = p.inside} end
  for _, b in ipairs(bots) do list[#list + 1] = {session = b.session, pid = b.pid, name = b.name, ai = true, skill = b.skill, inside = false} end
  set_state(room, "loading")
  -- Until M.start returns; if the server cuts this call off, the room is closed and nobody waits for ever.
  room.match = {by = {}, round = 0, rounds = rounds}
  msix.timer.after(3000, function() if rooms[room.id] == room and room.match and not room.match.list then room.match = nil; close_room(room) end end)
  room.match = M.start({arena = room.arena, def = def, players = list, rounds = rounds, seed = rng:next(), on_change = function(m)
    local s = m.phase == "loading" and m.round == 1 and "loading" or "playing"
    if s ~= room.state then room.state = s; push_open() end
    push(room)
    look_soon()   -- an AI player who gave way is free for others
  end, on_end = function(m) ended(room, m) end,
  on_outside = function(e) local p = players[e.session]; if p then tell(p, T.core.not_in) end end})
  push(room)
end

local function drop_member(room, p, keep)
  room.changed = now()
  for i, q in ipairs(room.members) do if q == p then table.remove(room.members, i); break end end
  room.votes[p.pid] = nil
  local m = room.match
  local e = m and m.list and m.by[p.session]
  local out = p.taken_out   -- the engine did it itself
  p.room, p.ready, p.inside, p.taken_out = nil, nil, nil, nil
  if e then M.gone(m, e, keep and "lost" or "left") end
  if room.arena and not out then pcall(msix.arena.leave, {session = p.session}) end
  if room.host == p then
    room.host = room.members[1]
    if room.host and room.kind == "private" then tell(room.host, T.core.host_now) end
  end
end
local function leave_line(p)
  local e = p.line
  if not e then return end
  p.line = nil
  for i, q in ipairs(e.players) do if q == p then table.remove(e.players, i); break end end
  if #e.players == 0 then for i, o in ipairs(line) do if o == e then table.remove(line, i); break end end end
  emit(p.session, "line", {line = false})
  push_line()
  look_soon()   -- a smaller party may fit now
end
-- Out of the room. keep: the connection was lost, the place stays for a while.
local function leave(p, keep)
  leave_line(p)
  local room = p.room
  if not room then return end
  if keep and #room.members > 1 then
    local l = {room = room, pid = p.pid, name = p.name, till = now() + opt.back}
    lost[p.cid] = l
    msix.timer.after(opt.back + 100, function() if lost[p.cid] == l then lost[p.cid] = nil; if rooms[l.room.id] then push(l.room); push_open(); look_soon() end end end)
  end
  drop_member(room, p, keep)
  if not keep then emit(p.session, "room", {room = false}) end
  refresh(room)
  push_open()
  look_soon()
end

ended = function(room, m)
  room.match = nil
  if not rooms[room.id] then return end
  for _, p in ipairs(room.members) do
    local e = m.by[p.session]
    p.inside = e and e.inside or nil
    if e and e.rounds > 0 then
      p.idle = e.moved and 0 or (p.idle or 0) + 1
    end
    if p.inside then pcall(msix.arena.spectate, {arena = room.arena, session = p.session, on = true}) end
  end
  dismiss(room, m)
  if m.was_broken then
    for _, p in ipairs(room.members) do tell(p, T.core.broken) end
    if room.is_tour and room.tour then room.tour.final = true end
    room.results = {}
  else
    room.results = {}
    for i, e in ipairs(m.results) do
      room.results[i] = {place = e.place, pid = e.pid, name = e.name, points = e.points, note = e.wins > 1 and M.fill(T.core.rounds_won, {n = e.wins}) or nil, gone = not e.here or nil, ai = e.ai or nil}
    end
    local first, with_ai = m.results[1], false
    for _, e in ipairs(m.results) do with_ai = with_ai or e.ai end
    for cid, f in pairs(forms) do if now() - f.at > 21600000 then forms[cid] = nil end end
    for _, e in ipairs(m.results) do
      local p = by_pid[e.pid]
      if with_ai and p and e.here then forms[p.cid] = S.form(forms[p.cid], e.place, #m.results, e.points, first.points); forms[p.cid].at = now() end
    end
    if room.is_tour then
      local t = room.tour
      for _, e in ipairs(m.results) do if not e.ai then   -- they are others in every game
        local r = t.points[e.pid] or {pid = e.pid, name = e.name, points = 0}
        t.points[e.pid] = r
        r.points, r.last = r.points + (e.here and M.POINTS[e.place] or 0), e.place
      end end
      t.rows = {}
      for _, r in pairs(t.points) do t.rows[#t.rows + 1] = r end
      local place = M.placed(t.rows, function(a, b)   -- equal: the better last game, then the place is shared
        if a.points ~= b.points then return a.points > b.points end
        if a.last ~= b.last then return a.last < b.last end
      end)
      for _, r in ipairs(t.rows) do r.place = place[r] end
      if t.leg >= t.legs then t.final = true end
    end
    keep_stats(room, m)
  end
  local idle = {}
  for _, p in ipairs(room.members) do if (p.idle or 0) >= opt.idle then idle[#idle + 1] = p end end
  for _, p in ipairs(idle) do
    p.idle = 0
    tell(p, T.core.idle)
    drop_member(room, p)
    emit(p.session, "room", {room = false})
  end
  if #room.members == 0 then return close_room(room) end
  if room.is_tour and room.tour.final and room.arena then
    local w, first = room.tour.rows[1], 0
    for _, r in ipairs(room.tour.rows) do if r.place == 1 then first = first + 1 end end
    if w then
      local rows = {}
      for i = 1, math.min(8, #room.tour.rows) do rows[i] = {place = room.tour.rows[i].place, name = room.tour.rows[i].name, note = M.fill(T.core.n_points, {n = room.tour.rows[i].points})} end
      pcall(msix.arena.hud, {arena = room.arena, board = {title = T.core.tour_final, rows = rows}, banner = {title = #room.tour.rows == 1 and M.fill(T.core.tour_alone, {n = w.points}) or M.fill(first == 1 and T.core.tour_won or first == 2 and T.core.tour_two or T.core.tour_many, {name = w.name, other = first == 2 and room.tour.rows[2].name or "", n = first}), text = #room.tour.rows == 1 and T.core.tour_wins or T.core.tour_done, tone = "good", ms = 8000}})
    end
  end
  set_state(room, "results", room.is_tour and room.tour.final and opt.results + 6000 or opt.results, next_up)
end
-- Two rooms for the same thing and both between two games: people first, so they become one.
local function merge(room)
  if room.kind ~= "quick" and room.kind ~= "picked" then return false end
  local to
  for _, r in pairs(rooms) do
    if r ~= room and r.kind == room.kind and not r.match and r.state ~= "results" and (r.kind == "quick" or r.game == room.game)
      and #r.members > 0 and crowd(r) + crowd(room) <= cap(r) and (not to or r.id < to.id) then to = r end
  end
  if not to then return false end
  local list = room.members
  for _, l in pairs(lost) do if l.room == room then l.room = to end end
  room.members = {}
  for _, p in ipairs(list) do p.room, p.inside, p.ready = nil, nil, nil end
  close_room(room)
  local idle = {}
  for i, p in ipairs(list) do idle[i] = p.idle end
  enter(to, list, true)
  for i, p in ipairs(list) do p.idle = idle[i]; tell(p, T.core.merged) end
  return true
end
next_up = function(room)
  room.results = nil
  room.state = "between"
  if room.is_tour and room.tour and not room.tour.final and can_play(room) then return begin(room) end
  if room.is_tour then room.tour = nil end
  room.ends_at = nil
  if not merge(room) then refresh(room) end
end

-- ---- getting into a room --------------------------------------------------------------------------------------------------
-- Who comes along: the party of its leader, those who are not in a match themselves.
local function group(p)
  local list = {p}
  if p.party and p.party.leader == p then
    for _, q in ipairs(p.party.members) do if q ~= p and not q.room and not q.line and able(q) then list[#list + 1] = q end end
  end
  return list
end
local function check(p, may_wait)
  if p.room then refuse("busy") end
  if p.line and not may_wait then refuse("busy", T.core.in_line) end
  if not able(p) then refuse("unsupported") end
end
-- Into the match that is running: back on one's own points, or for an AI player, or as one more.
local function sit(room, p)
  local m, q = room.match, {session = p.session, pid = p.pid, name = p.name, party = p.party and p.party.id, inside = false}
  local e
  for _, x in ipairs(m.list) do if x.pid == p.pid then e = x end end
  local b = not e and S.gives_way(m.list, room.given or {})
  if b then room.given[b.pid] = p.pid; return M.replace(m, b.pid, q) end
  return M.join(m, q)
end
-- quiet: they know why they come.
enter = function(room, list, quiet)
  if #room.members > 0 and not takes(room, list) then refuse("full") end
  for _, p in ipairs(list) do
    leave_line(p)
    local l = lost[p.cid]
    if l then
      lost[p.cid] = nil
      emit(p.session, "back", {back = false})
      if l.room ~= room then push(l.room); push_open(); look_soon()
      elseif l.pid ~= p.pid and not by_pid[l.pid] then   -- here before the old connection was seen as gone: the points are the old number's
        by_pid[p.pid], by_pid[l.pid], p.pid = nil, p, l.pid
        if p.party then push_party(p.party) end
      end
    end
    room.members[#room.members + 1], p.room, p.ready, p.idle = p, room, nil, 0
    room.host = room.host or p
  end
  room.changed = now()
  local filling = not room.match and room.state ~= "results"
  local was = room.state
  if room.match and room.match.list then for _, p in ipairs(list) do p.inside = sit(room, p).inside end end
  refresh(room)
  for i, p in ipairs(list) do
    if filling and room.state == was then open_page(p) end   -- a new state has opened it
    if i > 1 then
      if not quiet then tell(p, M.fill(T.core.came_along, {name = list[1].name})) end
      if p.room == room then emit(p.session, "room", {room = room_view(room, p)}) end
    end
  end
  push_open()
end
local function find_room(list, want)
  local best, score
  for _, r in pairs(rooms) do
    if r.kind ~= "private" and takes(r, list) then
      local s = want(r)
      if s and (not score or s > score or s == score and r.id < best.id) then best, score = r, s end
    end
  end
  return best
end
-- Every room holds one of the server's matches; a private one only while it plays.
local function holds(room) return room.kind ~= "private" or room.arena ~= nil or room.match ~= nil or room.state == "vote" end
local function free_match()
  local n = 0
  for _, r in pairs(rooms) do if holds(r) then n = n + 1 end end
  return n < opt.matches
end
-- What one can want: filling(room) is how good a room that fills up is for it, running(room) the same for a match one would watch first.
local QUICK = {kind = "quick", most = function() return WIDEST end,
  -- A room that is filling up, the fuller the better; else one between two games.
  filling = function(r)
    if r.is_tour or r.match then return nil end
    if r.state == "waiting" or r.state == "vote" or r.state == "lobby" then return 100 + #r.members end
    if r.kind == "quick" and r.state == "results" then return 50 + #r.members end
  end,
  running = function(r) return not r.is_tour and r.match and #r.members or nil end,
  open = function() return new_room("quick") end}
local TOUR = {kind = "tour", most = function() return WIDEST end, filling = function(r) return r.is_tour and (not r.tour or r.tour.final) and #r.members or nil end, running = function() end,
  open = function() return new_room("tour", {is_tour = true, state = "lobby"}) end}
local function picked(def)
  local max = limit[def.id].max
  return {kind = "picked", def = def, most = function() return max end, filling = function(r) return r.kind == "picked" and r.game == def and not r.match and #r.members or nil end,
          running = function(r) return r.game == def and not r.is_tour and r.match and #r.members or nil end, open = function() return new_room("picked", {game = def, max = max, state = "lobby"}) end}
end
-- A room that fills up, a new one, a running match with a place; nil: every match is taken.
local function seek(w, list)
  return find_room(list, w.filling) or free_match() and w.open() or find_room(list, w.running)
end
local function to_line(e)
  line[#line + 1] = e
  -- A private match that only sits there between two games gives its place on the server back.
  for _, r in pairs(rooms) do if r.kind == "private" and r.state == "lobby" and r.arena and not r.match then free_arena(r) end end
  push_line()
  serve_line()
end
-- First come, first served, and nobody waits because somebody before them needs more places than there are.
serve_line = function()
  local i, changed = 1, false
  while line[i] do
    local e, done = line[i], false
    if e.room then
      if free_match() then
        table.remove(line, i)
        e.room.line, done = nil, true
        start(e.room, true)
      end
    else
      local room = seek(e.want, e.players)
      if room then
        table.remove(line, i)
        for _, p in ipairs(e.players) do p.line = nil; emit(p.session, "line", {line = false}); tell(p, T.core.your_turn) end
        done = true
        enter(room, e.players, true)
      end
    end
    if done then changed = true else i = i + 1 end
  end
  if changed then push_line() end
end
local function go(p, w)
  check(p)
  local list = group(p)
  if #list > w.most() then refuse("full") end
  if line[1] then serve_line() end   -- who waits comes first
  local room = seek(w, list)
  if room then return enter(room, list) end
  local e = {want = w, players = list}
  for _, q in ipairs(list) do q.line = e end
  to_line(e)
  for _, q in ipairs(list) do if q.line == e then emit(q.session, "line", {line = line_view(e)}); open_page(q) end end
end
local function quick(p) go(p, QUICK) end
local function tour(p) go(p, TOUR) end
local function pick(p, id) check(p); go(p, picked(games[id] or refuse("not_found"))) end
-- A private match begins, or waits for its turn.
start = function(room, turn)
  if not turn and not holds(room) and (line[1] or not free_match()) then
    room.line = {room = room}
    to_line(room.line)
    return push(room)
  end
  if room.settings.game == "vote" and not room.is_tour then
    count_from_now(room, "vote")
    return arm(room)
  end
  begin(room)
end
local function settings_of(q, had)
  local s = {game = had and had.game or "vote", tour = had and had.tour or false, rounds = had and had.rounds or 0, max = had and had.max or S.MOST,
             ai = not had or had.ai, level = had and had.level or "auto"}
  if q.game ~= nil then
    if q.game ~= "vote" and q.game ~= "random" and not games[q.game] then refuse("invalid") end
    s.game = q.game
  end
  if type(q.tour) == "boolean" then s.tour = q.tour end
  if q.rounds ~= nil then s.rounds = num(q.rounds, 0, 0, 5) end
  if q.max ~= nil then s.max = num(q.max, S.MOST, 2, S.MOST) end
  if type(q.ai) == "boolean" then s.ai = q.ai end
  if q.level ~= nil then s.level = S.LEVELS[q.level] and q.level or refuse("invalid") end
  return s
end
local function most_of(s) return not s.tour and limit[s.game] and limit[s.game].max or WIDEST end   -- of the game that is set
local function apply(room, s)
  room.settings, room.most, room.is_tour = s, most_of(s), s.tour or nil
  room.max = math.min(s.max, room.most)
  room.game = not s.tour and games[s.game] or nil
  if not s.tour then room.tour = nil end
end
local function create(p, q)
  check(p)
  local s, list = settings_of(q), group(p)
  if #list > math.min(s.max, most_of(s)) then refuse("full") end
  local room = new_room("private", {code = letters(), state = "lobby"})
  apply(room, s)
  enter(room, list)
end
local function join(p, q)
  check(p, true)
  local room
  if type(q.code) == "string" then
    -- A code is four letters: nobody tries them all.
    p.tries = p.tries or {}
    while p.tries[1] and now() - p.tries[1] > 60000 do table.remove(p.tries, 1) end
    if #p.tries >= 10 then refuse("too_fast") end
    local code = q.code:upper():gsub("[^A-Z]", "")
    for _, r in pairs(rooms) do if r.code == code then room = r end end
    if not room then p.tries[#p.tries + 1] = now() end
  else
    room = rooms[math.tointeger(tonumber(q.room)) or 0]
    if room and room.kind == "private" then room = nil end
  end
  enter(room or refuse("not_found", T.core.no_match), group(p))
end
local function rejoin(p)
  check(p, true)
  local l = lost[p.cid]
  if not l or l.till <= now() or not rooms[l.room.id] then refuse("not_found", T.core.no_match) end
  enter(l.room, {p})
end

-- ---- parties --------------------------------------------------------------------------------------------------------------
local PARTY = 8
-- "who>whom" -> until when not again: a minute after an invitation, ten after a no. It outlives the party.
local no_invites = {}
local function party_leave(p)
  local party = p.party
  if not party then return end
  for i, q in ipairs(party.members) do if q == p then table.remove(party.members, i); break end end
  p.party = nil
  emit(p.session, "party", {party = false})
  if party.leader == p then
    for q in pairs(party.asked) do emit(q.session, "invite", {from = p.pid, gone = true}) end
    party.asked, party.leader = {}, party.members[1]
  end
  if #party.members < 2 and not next(party.asked) then
    for _, q in ipairs(party.members) do q.party = nil; emit(q.session, "party", {party = false}) end
  else push_party(party) end
end
local function party_invite(p, pid)
  local q = by_pid[math.tointeger(tonumber(pid)) or 0]
  if not q or q == p then refuse("not_found", T.core.no_player) end
  if p.party and p.party.leader ~= p then refuse("not_host", T.core.not_leader) end
  if q.party and q.party == p.party then refuse("not_now", T.core.in_party) end
  local party = p.party
  local pair = p.cid .. ">" .. q.cid
  if party and party.asked[q] and party.asked[q] > now() then return end
  if (no_invites[pair] or 0) > now() then refuse("too_fast", T.core.no_invite_yet) end
  for k, till in pairs(no_invites) do if till <= now() then no_invites[k] = nil end end
  if not party then
    party = {id = next_party, leader = p, members = {p}, asked = {}}
    next_party, p.party = next_party + 1, party
  end
  for a, till in pairs(party.asked) do if till <= now() then party.asked[a] = nil end end
  if #party.members + count(party.asked) >= PARTY then refuse("full") end
  no_invites[pair] = now() + 60000
  party.asked[q] = now() + 60000
  emit(q.session, "invite", {from = p.pid, name = p.name, in_ms = 60000})
  tell(q, M.fill(T.core.invited, {name = p.name}))
  push_party(party)
end
local function party_answer(p, from, yes)
  local q = by_pid[math.tointeger(tonumber(from)) or 0]
  local party = q and q.party
  local till = party and party.asked[p]
  if not till or till < now() then refuse("not_found", T.core.no_invite) end
  party.asked[p] = nil
  no_invites[q.cid .. ">" .. p.cid] = not yes and now() + 600000 or nil
  if yes then
    if p.party then party_leave(p) end
    if q.party ~= party then refuse("not_found", T.core.no_invite) end
    party.members[#party.members + 1], p.party = p, party
  end
  push_party(party)
end

-- ---- players --------------------------------------------------------------------------------------------------------------
local function came(e)
  if not e.session then return end
  local p = players[e.session]
  if p and p.cid ~= e.character_id then return end
  if not p then
    p = {session = e.session, cid = e.character_id, account = e.account_id, name = clean_name(e.name or e.display_name), pid = next_pid}
    local l = lost[e.character_id]
    if l and not by_pid[l.pid] then p.pid = l.pid else next_pid = next_pid + 1 end
    players[e.session], by_pid[p.pid] = p, p
    -- Whoever comes to an arcade came for the games: the menu is the first thing they see, once they stand in the world.
    -- The game itself takes a minute or more after the sign-in, and no page gets an answer before.
    if not e.resumed and opt.welcome > 0 then
      local function welcome()
        if players[p.session] ~= p or p.room then return end
        send(p.session, "online.page.open", {page = "arcade"})
        tell(p, T.core.welcome)
      end
      local function arrive()
        if players[p.session] ~= p then return end
        local ok, here = pcall(function() return msix.arena.here({session = p.session}) end)
        if ok and not here then return msix.timer.after(1000, arrive) end
        msix.timer.after(opt.welcome, welcome)
      end
      arrive()
    end
  end
  local b = back_view(p)
  if b then
    if e.resumed and able(p) and pcall(rejoin, p) then return end
    emit(p.session, "back", {back = b})
    tell(p, M.fill(T.core.can_go_back, {name = b.name}))
  end
  push_open()
end
local function went(session, keep)
  local p = players[session]
  if not p then return end
  leave(p, keep)
  if p.party then party_leave(p) end
  for _, q in pairs(players) do if q.party then q.party.asked[p] = nil end end
  players[session], by_pid[p.pid] = nil, nil
  -- The old connection is only now seen as gone, and its player is here already on a new one.
  for _, q in pairs(players) do if q.cid == p.cid and back_view(q) then emit(q.session, "back", {back = back_view(q)}); tell(q, M.fill(T.core.can_go_back, {name = back_view(q).name})) end end
  push_open()
end
msix.on("session.character_activated", came)
msix.on("session.character_deactivated", function(e) went(e.session, e.reason ~= "switch") end)
msix.on("session.suspended", function(e) went(e.session, true) end)
msix.on("session.closed", function(e) went(e.session, true) end)
msix.on("arena.left", function(e, info)
  if type(info) == "table" and info.source ~= "sixm" and info.source ~= "host" then return end
  local p = players[e.session or ""]
  if not p or not p.room or p.room.arena ~= e.arena then return end
  local m = p.room.match
  local there = p.inside or m and m.by[p.session] and m.by[p.session].inside
  if there then p.taken_out = true; leave(p, e.reason == "quit") end
end)
msix.on("resource.stop", function() for _, r in pairs(rooms) do free_arena(r) end end)
-- The resource was started while people are on the server.
if msix.has_permission("sessions.read") then
  local ok, list = pcall(function() return msix.session.list() end)
  for _, s in ipairs(ok and tab(list) or {}) do if s.character_id and s.state ~= "suspended" then came(s) end end
end

-- ---- the page and the command ---------------------------------------------------------------------------------------------
local CODES = {unsupported = true, not_found = true, full = true, busy = true, not_host = true, not_now = true, invalid = true, too_fast = true, need_players = true}
local function serve(name, fn, quiet)
  local command = "arcade-" .. name:gsub("_", "-")
  msix.commands.register(command, "UI method arcade.core." .. name, function()
    local call = msix.ui.call()
    local p = players[call.session]
    if not p then return msix.ui.error("not_now", T.core.no_character) end
    if not quiet then
      if p.next and now() < p.next then return msix.ui.error("too_fast", T.core.no_too_fast) end
      p.next = now() + 250
    end
    local ok, r = pcall(fn, p, tab(call.params))
    if ok then return r or state_view(p) end
    local code, text = tostring(r):match("^([a-z_]+): (.*)$")
    if code and CODES[code] then return msix.ui.error(code, text) end
    error(r, 0)
  end)
  msix.ui.register_method({method = "arcade.core." .. name, command = command})
end
local function mine(p) return p.room or refuse("not_now", T.core.no_room) end

serve("state", state_view, true)
serve("games", function(_, q)
  local PER = 8
  local page, pages, list, free = num(q.page, 1, 1, 99), math.max(1, math.ceil(#order / PER)), {}, free_players()
  for i = (page - 1) * PER + 1, math.min(page * PER, #order) do
    local d = games[order[i]]
    list[#list + 1] = {id = d.id, name = T.games[d.id].name, rule = T.games[d.id].rule, category = d.category, min = ai_here() and 1 or d.min, max = limit[d.id].max, fill = limit[d.id].fill, minutes = d.minutes,
                       teams = d.sides ~= nil and d.team_game == true, cars = d.car ~= nil, playable = ai_here() or free >= d.min}
  end
  return {page = page, pages = pages, games = list}
end, true)
serve("quick", function(p) quick(p) end)
serve("pick", function(p, q) pick(p, q.game) end)
serve("tour", function(p) tour(p) end)
serve("create", function(p, q) create(p, q) end)
serve("join", function(p, q) join(p, q) end)
serve("rejoin", function(p) rejoin(p) end)
serve("leave", function(p) leave(p) end)
serve("settings", function(p, q)
  local room = mine(p)
  if room.kind ~= "private" or room.host ~= p then refuse("not_host") end
  if room.match or room.is_tour and room.tour and not room.tour.final then refuse("not_now") end
  local s = settings_of(q, room.settings)
  if math.min(s.max, most_of(s)) < crowd(room) then refuse("full") end
  if room.state == "vote" then refuse("not_now") end
  apply(room, s)
  refresh(room)
end)
serve("start", function(p)
  local room = mine(p)
  if room.kind ~= "private" or room.host ~= p then refuse("not_host") end
  if room.state ~= "lobby" or room.line then refuse("not_now") end
  if not can_play(room) then refuse("need_players") end
  start(room)
end)
serve("ready", function(p, q)
  local room = mine(p)
  if room.state ~= "lobby" and room.state ~= "vote" and room.state ~= "waiting" then refuse("not_now") end
  p.ready = q.on ~= false or nil
  refresh(room)
end)
serve("vote", function(p, q)
  local room = mine(p)
  if room.state ~= "vote" then refuse("not_now") end
  local ok = false
  for _, id in ipairs(room.choices) do if id == q.game then ok = true end end
  if not ok then refuse("invalid") end
  room.votes[p.pid] = q.game
  refresh(room)
end)
serve("players", function(p)
  local list = {}
  for _, q in pairs(players) do if q ~= p then list[#list + 1] = {pid = q.pid, name = q.name, party = q.party and q.party == p.party or nil, busy = q.room and true or nil} end end
  table.sort(list, function(a, b) return a.name < b.name or a.name == b.name and a.pid < b.pid end)
  for i = #list, 41, -1 do list[i] = nil end
  return {players = list}
end, true)
serve("party_invite", function(p, q) party_invite(p, q.pid) end)
serve("party_answer", function(p, q) party_answer(p, q.from, q.yes == true) end)
serve("party_leave", function(p) party_leave(p) end)
serve("party_kick", function(p, q)
  if not p.party or p.party.leader ~= p then refuse("not_host", T.core.not_leader) end
  local o = by_pid[math.tointeger(tonumber(q.pid)) or 0]
  if not o or o == p then refuse("not_found", T.core.no_player) end
  if o.party == p.party then party_leave(o)
  elseif p.party.asked[o] then p.party.asked[o] = nil; emit(o.session, "invite", {from = p.pid, gone = true}); push_party(p.party) end
end)
serve("stats", function(p)
  local s, list = stats_of(p), {}
  for _, id in ipairs(order) do
    local g = tab(s.games[id])
    if (g.p or 0) > 0 then list[#list + 1] = {id = id, name = T.games[id].name, played = g.p, won = g.w or 0, best = g.b, unit = games[id].unit, low = games[id].best_low} end
  end
  return {played = s.played or 0, won = s.won or 0, tours = s.tours or 0, tours_won = s.tours_won or 0, games = list}
end, true)

msix.commands.register("arcade", "arcade <session> [quick | tour | join <code> | leave | <game>]: open the Arcade, or go straight in", function(args)
  local p = players[args[1] or ""]
  if not p then return T.core.no_character end
  local what = (args[2] or ""):lower()
  if what == "" then
    open_page(p)
    return T.core.arcade
  end
  local ok, why = pcall(function()
    if what == "quick" then quick(p) elseif what == "tour" then tour(p) elseif what == "leave" then leave(p)
    elseif what == "join" then join(p, {code = args[3] or ""}) else pick(p, what) end
  end)
  if not ok then
    local text = tostring(why):match("^[a-z_]+: (.*)$")
    if text then return text end
    error(why, 0)
  end
  return p.room and T.core.you_are_in or p.line and M.fill(T.core.line_place, {n = place_in_line(p.line)}) or T.core.you_are_out
end)
