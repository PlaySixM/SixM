-- Somebody leaves at the worst moment: the round must see at once what is left of it.
local P = dofile("test/play.lua")
local R = P.R
local function start(s, id, n)
  local g = R.new(s, {game = id, seed = 5})
  for i = 1, n do g.join("s" .. i, {skill = .7, idle = true}) end
  for i = 1, n do s:command("arcade", {"s" .. i, id}) end
  s:advance(260)
  for i = 1, n do s:ui("arcade.core.ready", {on = true}, "s" .. i) end
  local _, m = next(s.env.require("match").matches)
  g.run(60000, nil, function() return m.phase == "play" end)
  g.run(400)
  return g, m
end
test("outbreak: the last clean player leaves, the round is over", function(s)
  local g, m = start(s, "outbreak", 5)
  local G = s.env.require("games.outbreak")
  local clean = {}
  for _, p in ipairs(m.r.players) do if p.team == 1 then clean[#clean + 1] = p end end
  for i = 1, #clean - 1 do G.infect(m.r, clean[i]) end
  local r, t = m.r, s.now_ms
  g.drop(clean[#clean].session)
  g.run(20000, nil, function() return m.r ~= r or r.over end)
  assert(m.r ~= r or r.over, "the round is still on")
  assert(s.now_ms - t < 5000, "it went on for " .. s.now_ms - t .. " ms with nobody to catch")
end)
test("outbreak: the only infected player leaves, somebody who is there is next", function(s)
  local g, m = start(s, "outbreak", 5)
  local r, sick = m.r, nil
  for _, p in ipairs(r.players) do if p.team ~= 1 then sick = p end end
  assert(sick, "somebody is infected")
  g.drop(sick.session)
  g.run(300)
  local n = 0
  for _, p in ipairs(r.players) do if p.here and p.alive and p.team ~= 1 then n = n + 1 end end
  assert(r.over or n == 1, n .. " infected players there")
end)
test("colour call: one stands, one fell, one fell and left: the one who stands wins", function(s)
  local g, m = start(s, "callout", 3)
  local r, G = m.r, s.env.require("games.callout")
  for _, x in pairs(g.w.bots) do x.idle = true end
  local a, b, c = r.players[1], r.players[2], r.players[3]
  local fell = G.fell
  G.fell = function(q, p) if p ~= a then fell(q, p) end end   -- a always finds the right plate
  G.fell(r, b); G.fell(r, c)
  g.drop(c.session)
  g.run(14000, nil, function() return r.over or r.data.again > 0 end)
  assert(r.data.again == 0, "called again although somebody stood")
  assert(r.over and r.list[1] == a, "the one who stood did not win")
end)
test("light trails: every car has one of the bright colours", function(s)
  local _, m = start(s, "trails", 16)
  for _, p in ipairs(m.r.players) do assert(p.colour, p.name .. " has no colour") end
end)
