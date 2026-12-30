-- Better numbers for A.tune of one game, by playing: a copy with two or three numbers changed plays against the numbers so far, half of the
-- room each. Only who is ahead over many matches, and is so again in other matches, takes their place. Every third match has a middling
-- pair in it, so that nothing is won that only works among the best. Not a test: ID=derby N=200 SEED=1 [START=edge=6,out=.1] [KEYS=edge,out]
-- The last line is what to start the next one from. What comes out is judged by test/levels.lua, on other seeds.
local L = dofile("test/level.lua")
local env = type(os) == "table" and os.getenv or function() end
local id, n, seed = env("ID"), tonumber(env("N") or 0), tonumber(env("SEED") or 1)
if not id then return end
local FIRST, AGAIN = 10, 20   -- matches to look at one, and to make sure
-- What makes the weaker ones weaker and keeps them from all going for one is not for sale: less of it always wins.
local FAIR = {noise = true, sleepy = true, unsure = true, mob = true, others = true}
local rng = seed * 7919 % 2147483647
local function float() rng = rng * 48271 % 2147483647; return rng / 2147483647 end
local best, keys, try, sum, sq, played, tried, taken = nil, {}, nil, 0, 0, 0, 0, 0
local function text(t) local l = {}; for _, k in ipairs(keys) do l[#l + 1] = ("%s=%.4g"):format(k, t[k]) end return table.concat(l, ",") end
local function another()
  try, sum, sq, played, tried = {}, 0, 0, 0, tried + 1
  for k, v in pairs(best) do try[k] = v end
  for _ = 1, 1 + math.floor(float() * 3) do
    local k = keys[1 + math.floor(float() * #keys)]
    try[k] = try[k] * math.exp((float() + float() + float() - 1.5) * 1.1)
  end
end
local function begin(A)   -- the numbers as they are, or where the last search ended
  best = {}
  for k, v in pairs(A.tune[id]) do best[k] = v end
  for k, v in (env("START") or ""):gmatch("([%w_]+)=([-%d.e]+)") do best[k] = tonumber(v) end
  local only = env("KEYS")
  for k in pairs(best) do if not FAIR[k] and (not only or ("," .. only .. ","):find("," .. k .. ",", 1, true)) then keys[#keys + 1] = k end end
  table.sort(keys)
  another()
end
for i = 1, n do test(id .. " " .. i, function(s)
  local list = L.duel(id, {skill = .9}, {skill = .9}, i)
  if i % 3 == 0 then for _, q in ipairs(list) do q.skill = .55 end end
  local v = L.ahead(L.match(s, {id = id, seed = seed * 100000 + i, rounds = 1, players = list, ready = function(A)
    if not best then begin(A) end
    for _, q in ipairs(list) do q.tune = q.kind == "x" and try or best end
  end}).m, L.x, L.y)
  sum, sq, played = sum + v, sq + v * v, played + 1
  local mean = sum / played
  local off = math.sqrt(math.max(.0025, sq / played - mean * mean) / played)
  if played == FIRST and mean < .5 + .5 * off or played > FIRST and mean < .5 then another()
  elseif played == FIRST + AGAIN then
    if mean > .5 + 1.3 * off then
      best, taken = try, taken + 1
      print(("+ %.3f+-%.3f %s"):format(mean, off, text(best)))
    end
    another()
  end
  if i == n then print(("%s: %d tried, %d taken"):format(id, tried, taken)); print("BEST " .. text(best)) end
end) end
