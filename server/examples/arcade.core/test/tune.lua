-- The search for the numbers in heads.lua: two AI players with changed numbers beside two with the present ones and two experts, on the
-- same stages. What wins stays, and is changed again. One run is about a minute; the next goes on from what it prints:
--   GAME=ringout SEED=1 [START=mid=.5,near=.2] [SKILL=.9] [FOR=60] lua5.4 sdk/lua/sixm_test.lua server/examples/arcade.core test/tune.lua
-- AGAINST=mid=.5 plays START against those numbers MANY times instead, on seeds the search never sees: did it win anything?
TUNE = true
local L = dofile("test/lab.lua")
local env = os.getenv
local id, skill = env("GAME"), tonumber(env("SKILL") or .9)
local function read(text, into) for k, v in (text or ""):gmatch("(%w+)=([^,]+)") do into[k] = tonumber(v) end return into end
local function copy(t) local c = {}; for k, v in pairs(t) do c[k] = v end return c end
local function keys(t) local l = {}; for k in pairs(t) do l[#l + 1] = k end table.sort(l) return l end
local function text(t) local l = {}; for _, k in ipairs(keys(t)) do l[#l + 1] = ("%s=%.4g"):format(k, t[k]) end return table.concat(l, ",") end
-- One match: how often in its rounds one of the new is before one of the old, and before an expert, and the old before an expert.
local function play(s, new, old, seed, sum)
  local a, c = skill, skill + 1e-6
  local list, rounds = {a, c, 2, c, a, 2}, {}
  for _ = 1, seed % 6 do table.insert(list, table.remove(list, 1)) end
  L.match(s, {id = id, list = list, seed = seed, numbers = function(p) return {[id] = p.skill == a and new or old} end, round = function(r)
    local l = {}
    for i, p in ipairs(r.players) do l[i] = {skill = p.skill, place = r.place[p]} end
    rounds[#rounds + 1] = l
  end})
  local function n(x, y)
    local w, k = 0, 0
    for _, l in ipairs(rounds) do local e, q = L.ahead(l, function(o) return o.skill == x end, function(o) return o.skill == y end); w, k = w + e, k + q end
    return w / k
  end
  sum.n, sum.old, sum.new_x, sum.old_x = sum.n + 1, sum.old + n(a, c), sum.new_x + n(a, 2), sum.old_x + n(c, 2)
end
local function worth(q) return (q.old / q.n + .5 + (q.new_x - q.old_x) / q.n) / 2 end
-- Every match is a test of its own: the search waits for the next one's server.
local function match(new, old, seed, sum) play(coroutine.yield(), new, old, seed, sum) end
local function search(s)
  s:start()
  s.env.require("heads")
  local start = copy(s.env.require("ai").numbers[id])
  if env("AGAINST") then
    local new, old, sum = read(env("START"), copy(start)), read(env("AGAINST"), copy(start)), {n = 0, old = 0, new_x = 0, old_x = 0}
    for k = 1, tonumber(env("MANY") or 60) do match(new, old, 900000 + tonumber(env("FROM") or 0) + k, sum) end
    print(("CHECK %s matches %d new before old %.3f, before an expert: new %.3f old %.3f"):format(id, sum.n, sum.old / sum.n, sum.new_x / sum.n, sum.old_x / sum.n))
    return
  end
  local best, seed, till, tried = read(env("START"), copy(start)), tonumber(env("SEED") or 1) * 1000, os.clock() + tonumber(env("FOR") or 55), 0
  local rnd, only, ks = tonumber(env("SEED") or 1) * 7919 % 2147483647, env("KEYS"), {}
  local function r() rnd = rnd * 48271 % 2147483647; return (rnd - 1) / 2147483646 end
  local function gauss() return math.sqrt(-2 * math.log(r() + 1e-9)) * math.cos(2 * math.pi * r()) end
  for _, k in ipairs(keys(best)) do if not only or (":" .. only .. ":"):find(":" .. k .. ":", 1, true) then ks[#ks + 1] = k end end
  while os.clock() < till do
    local new, sum, on = copy(best), {n = 0, old = 0, new_x = 0, old_x = 0}, true
    for _ = 1, 1 + math.floor(r() * 4) do local k = ks[1 + math.floor(r() * #ks)]; new[k] = new[k] * math.exp(gauss() * .4) end
    tried = tried + 1
    for _, step in ipairs({{8, .5}, {24, .54}, {60, .55}, {100, .55}}) do   -- the bad ones go early
      while on and sum.n < step[1] do seed = seed + 1; match(new, best, seed, sum) end
      on = on and worth(sum) > step[2]
    end
    if on then best = new; print(("BETTER %.3f %s"):format(worth(sum), text(best))) end
  end
  print(("BEST tried=%d %s"):format(tried, text(best)))
end
local co = coroutine.create(search)
local function step(s)
  local ok, why = coroutine.resume(co, s)
  if not ok then error(why, 0) end
  if coroutine.status(co) ~= "dead" then test("next", step) end
end
test("search", step)
