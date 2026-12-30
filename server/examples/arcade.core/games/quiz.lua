-- Drop Quiz: four fields, four answers, the wrong ones fall and whoever stands there. Everybody plays every question: nobody
-- has to watch because of the first one. Most right answers win; equal: who was quicker.
local K = require("kit")
local Q = require("data.questions")
local G = {id = "quiz", category = "brains", min = 2, max = 12, fill = 8, minutes = 3, limit_s = 200, every = 200, rank = "score", unit = "answers"}
local FIELDS = {{"coral", -1, 1}, {"amber", 1, 1}, {"lime", -1, -1}, {"cyan", 1, -1}}
local MOST = 10   -- questions
local used = {}   -- asked since the server started: none comes twice until all have been
function G.rounds() return 1 end

function G.make(n, _, r)
  local s = K.stage()
  local side = n <= 4 and 2 or n <= 8 and 3 or 4
  s.half = side * 2 + .75        -- a gap of 1.5 m between the fields: nobody stands in between, everybody can hop
  s.fields = {}
  for f, d in ipairs(FIELDS) do
    s.fields[f] = {}
    for i = 1, side do for j = 1, side do
      s.fields[f][#s.fields[f] + 1] = s:add("tile", d[2] * (.75 + (i - .5) * 4), d[3] * (.75 + (j - .5) * 4), 0, {colour = d[1]})
    end end
  end
  s:ring(n, side * 2.6 + 1, 0, math.pi / 16)
  for _, p in ipairs(s.spawns) do   -- never over a gap
    if math.abs(p.x) < 1.6 then p.x = p.x < 0 and -1.6 or 1.6 end
    if math.abs(p.y) < 1.6 then p.y = p.y < 0 and -1.6 or 1.6 end
  end
  r.data = {i = 0}
  return s
end
-- Which field somebody is on: 1 to 4, or nil.
function G.field(x, y) return x and y and (y >= 0 and (x < 0 and 1 or 2) or (x < 0 and 3 or 4)) or nil end

-- A question of this level that has not been asked lately.
local function draw(rng, level)
  for _ = 1, 2 do
    local pool = {}
    for i, q in ipairs(Q) do if q[1] == level and not used[i] then pool[#pool + 1] = i end end
    if #pool > 0 then local i = rng:pick(pool); used[i] = true; return Q[i] end
    for i, q in ipairs(Q) do if q[1] == level then used[i] = nil end end
  end
end
local ask
local function judge(r)
  local d = r.data
  r:poses()
  local right, up = 0, r:alive()
  for _, p in ipairs(up) do
    p.d.on = not p.down and G.field(p.x, p.y) == d.right
    if p.d.on then
      right = right + 1
      r:score(p, 1)
      p.d.ms = (p.d.ms or 0) + K.clamp((p.d.since or d.asked) - d.asked, 0, d.ms)   -- how soon they were there
    end
  end
  local answer = d.answers[d.right]
  if right == 0 then
    r:banner(nil, r:say("nobody"), r:say("nobody_text", {answer = answer}), {ms = 2600})
  else
    local wrong = {}
    for f = 1, 4 do if f ~= d.right then for _, id in ipairs(r.stage.fields[f]) do wrong[#wrong + 1] = id end end end
    r:drop(wrong, 0)
    r:banner(nil, r:say("right", {name = r:colour(FIELDS[d.right][1])}), answer, {colour = FIELDS[d.right][1], ms = 2600, tone = "good"})
    r:after(2300, function() r:set(wrong, "normal") end)
  end
  d.judged = true
  r:clock(nil)
  r:redraw()
  r:after(3400, function()
    if d.i >= MOST then return r:finish() end
    ask(r)
  end)
end
ask = function(r)
  local d = r.data
  d.i = d.i + 1
  local q = draw(r.rng, d.i <= 3 and 1 or d.i <= 7 and 2 or 3)
  d.question, d.answers, d.judged = q[2], {q[3], q[4], q[5], q[6]}, false
  r.rng:shuffle(d.answers)
  for i, a in ipairs(d.answers) do if a == q[3] then d.right = i end end
  -- Time to read, and to cross the whole floor.
  d.ms = math.floor(math.max(7500, 11500 - 400 * (d.i - 1)) + #d.question * 15)
  d.asked = r:now()
  for _, p in ipairs(r.players) do p.d.since = nil end
  r:goal(nil, d.question, r:say(d.i >= MOST and "last" or "look"))
  r:clock(d.ms, 4)
  r:redraw()
  r:after(d.ms, function() judge(r) end)
end
function G.start(r) ask(r) end
function G.tick(r)   -- since when somebody has been on the field they are on
  r:poses()
  for _, p in ipairs(r:where()) do
    local f = G.field(p.x, p.y)
    if f ~= p.d.f then p.d.f, p.d.since = f, r:now() end
  end
end
function G.board(r)
  local d = r.data
  if not d.answers then return nil end
  local rows = {}
  for i, a in ipairs(d.answers) do rows[i] = {name = a, colour = FIELDS[i][1], out = d.judged and i ~= d.right or nil} end
  return {title = r:say("answers"), rows = rows}
end
function G.top(r, p) return {{label = r:say("q"), value = r.data.i .. " / " .. MOST}, {label = r:say("points"), value = p.score}} end
function G.order(_, a, b)
  if a.score ~= b.score then return a.score > b.score end
  if (a.d.ms or 0) ~= (b.d.ms or 0) then return (a.d.ms or 0) < (b.d.ms or 0) end
end
-- Down with a wrong answer: back on the field that held.
function G.fell(r, p)
  local f = r.stage.fields[r.data.judged and r.data.right or r.rng:int(1, 4)]
  local at = r.stage.at[r.rng:pick(f)]
  r:back(p, {x = at.x + r.rng:float(-1, 1), y = at.y + r.rng:float(-1, 1), z = 0, heading = 0}, 200)
end
function G.best(_, p) return p.score end
return G
