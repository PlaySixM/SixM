-- What the tests share: a server with the fake arena, players who join, and helpers to get to a running match.
local W, B = dofile("test/world.lua"), dofile("test/bots.lua")
local R = {}
function R.new(s, o)
  o = o or {}
  local g = {s = s, skills = o.skills, ends = {}}
  local w = W.new(s, {seed = o.seed})
  R.last = g
  g.w, w.players = w, {}
  -- Without o.queue: people only, and all ready starts at once. What the queue does is in test/rooms.lua.
  local cfg = o.queue and {seed = o.seed or 1} or {seed = o.seed or 1, ready_s = 0, ai = {enabled = false}}
  for k, v in pairs(o.config or {}) do cfg[k] = v end
  if o.game then cfg.games = {o.game} end
  s:config(cfg)
  function g.join(session, b)
    s:player({session = session, name = b and b.name or "P" .. session:sub(2), character_id = "c" .. session:sub(2), account_id = "a" .. session:sub(2)})
    local bot = w.bots[session] and w.bots[session] or w:add(session, b)
    bot.offline = nil
    s:emit("session.character_activated", {session = session, character_id = "c" .. session:sub(2), account_id = "a" .. session:sub(2), name = b and b.name or "P" .. session:sub(2), resumed = b and b.resumed})
    return bot
  end
  -- The connection is gone, as the server tells it.
  function g.drop(session)
    local b = w.bots[session]
    local a = b.arena
    if a then w:exit(session); s:emit("arena.left", {arena = a, session = session, reason = "quit"}, "sixm") end
    s:emit("session.closed", {session = session, character_id = "c" .. session:sub(2)})
    s:leave(session)
    b.offline = true
  end
  function g.ask(method, params, session)
    s:advance(260)   -- the page may ask four times a second
    local r = s:ui("arcade.core." .. method, params or {}, session)
    return r.ok and r.result or r, r
  end
  function g.room(session) return g.ask("state", {}, session).room end
  function g.run(ms, think, each)
    local till = s.now_ms + ms
    while s.now_ms < till do w:tick(think); if each and each() then return true end end
    return false
  end
  return g
end
R.bots, R.world = B, W
return R
