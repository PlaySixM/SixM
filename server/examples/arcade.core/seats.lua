-- Who sits in a match: how many people a game takes, how many AI players fill the empty places, how good they are, what they are
-- called, and when it starts. Only rules: no calls to the server and no clock in here, main.lua hands in what is.
local S = {}
local min, max, floor = math.min, math.max, math.floor
local function clamp(v, lo, hi) return v < lo and lo or v > hi and hi or v end
local function whole(v) v = tonumber(v); return v and v == v and floor(clamp(v, -1e6, 1e6)) or nil end

S.MOST = 16        -- a stage is never built for more
S.TAG = " (AI)"    -- the end of every AI player's name

-- How many a game takes (people and AI players together) and how many a good match of it has. own: the server owner's numbers.
function S.limits(def, own)
  own = type(own) == "table" and own or {}
  local most, fill = def.max or S.MOST, whole(def.fill)
  if not fill then most, fill = min(most, 12), 8 end   -- a game that does not say how many are good
  most = clamp(whole(own.max) or most, max(2, def.min or 2), S.MOST)
  return {max = most, fill = clamp(whole(own.fill) or fill, max(2, def.min or 2), most)}
end

-- How many AI players sit down. q = {people, fill, max, even = teams of the same size, most = in one match, left = how many more the
-- server may have, others = matches that could still begin: two are kept for each, so that nobody late plays alone}
function S.ai(q)
  local n = min(q.fill, q.max) - q.people
  local most = min(q.most, max(q.left - 2 * (q.others or 0), min(q.left, 2)))
  n = min(n, most)
  if n < 0 then n = 0 end
  if q.even and (q.people + n) % 2 == 1 then
    if q.people + n < q.max and n < most then n = n + 1 elseif n > 0 and q.people + n > 2 then n = n - 1 end
  end
  return n
end

-- When it starts, on the clock of its numbers. q = {since = the first person came, changed = the last one came or went, people,
-- hurry = since when everybody is ready or every place is taken, solo, lobby, ready = how long each lasts}
S.GRACE = 5000     -- whoever comes at the last moment still sees what they are in
function S.starts(q)
  local at = max(q.since + (q.people > 1 and q.lobby or q.solo), q.changed + S.GRACE)
  at = min(at, q.since + max(q.lobby, q.solo) + 10000)
  if q.hurry then at = min(at, q.hurry + q.ready) end
  return at
end

-- How good they are, 0 to 1. level: easy, normal, hard, or auto, which goes round `middle` (S.form).
local MIDDLE = {easy = .3, normal = .5, hard = .75}
S.LEVELS = {auto = true, easy = true, normal = true, hard = true}
function S.skills(n, level, middle, rng)
  local fixed, list = MIDDLE[level], {}
  local mid = fixed or clamp(middle or .5, .2, .85)
  for i = 1, n do
    local k = n == 1 and 0 or (i - 1) / (n - 1) * 2 - 1
    list[i] = clamp(mid + k * .3 + rng:float(-.04, .04), .05, .95)
  end
  if n > 1 and not fixed then list[1], list[n] = min(list[1], .3), max(list[n], .6) end   -- one to beat, one to chase
  return rng:shuffle(list)
end
-- How it goes for a person this evening. Three times in a row far behind, or five matches without a win: easier ones; three
-- times first: better ones.
function S.form(f, place, of, points, best)
  f = f or {middle = .5, lost = 0, won = 0}
  f.dry = place == 1 and 0 or (f.dry or 0) + 1
  if place == 1 then f.won, f.lost = f.won + 1, 0
  elseif place > of / 2 and points <= best / 2 then f.lost, f.won = f.lost + 1, 0
  else f.won, f.lost = 0, 0 end
  if f.won >= 3 then f.middle, f.won = min(.85, f.middle + .12), 0
  elseif f.lost >= 3 then f.middle, f.lost, f.dry = max(.2, f.middle - .12), 0, 0
  elseif f.dry >= 5 then f.middle, f.dry = max(.2, f.middle - .08), 0 end
  return f
end

-- Made up for the Arcade. None is a word, a brand or somebody one knows.
S.NAMES = {"Zibbo", "Karvo", "Plenko", "Morvi", "Tasko", "Quinzo", "Brindo", "Felka", "Nuvri", "Sorbi", "Vankle", "Dralo", "Mixu", "Hobbin", "Jorvy", "Lumbo", "Pexi", "Ruvel", "Tibbe", "Wozzi",
           "Axlo", "Binzi", "Cavro", "Dovik", "Elzo", "Fynko", "Grubbo", "Huxo", "Ivsa", "Jimbu", "Kelpo", "Lorzi", "Muvra", "Nixel", "Ozzen", "Pivlo", "Raspo", "Skolle", "Trivu", "Umvo",
           "Velzi", "Wumpo", "Yarvo", "Zentu", "Bolvi", "Crimmo", "Dazzo", "Ebbix", "Flumo", "Gorvi", "Hilvo", "Izmo", "Jelpo", "Krumbo", "Lazvi", "Mondu", "Nabbo", "Olvex", "Prinzo", "Quarbo"}
-- n names, none of them twice, none that somebody in `people` (a list of names) has.
function S.names(n, people, rng)
  local taken, pool, out = {}, {}, {}
  for _, name in ipairs(people) do taken[tostring(name):lower()] = true end
  for _, name in ipairs(S.NAMES) do if not taken[name:lower()] then pool[#pool + 1] = name end end
  rng:shuffle(pool)
  for i = 1, min(n, #pool) do out[i] = pool[i] .. S.TAG end
  return out
end
-- A person's name does not end like an AI player's.
function S.plain(name)
  local was
  repeat was, name = name, name:gsub("%s*%(%s*[aA]%s*[iI]%s*%)%s*$", "") until name == was
  return name
end

-- Which AI player gives its place to a person: the one with the fewest points. list: the match's players; given: AI player's pid ->
-- pid of the person who gets that place. Nil: none is left.
function S.gives_way(list, given)
  local here, best = {}, nil
  for _, e in ipairs(list) do if e.here then here[e.pid] = true end end
  for _, e in ipairs(list) do
    if e.ai and e.here and not here[given[e.pid] or 0] and (not best or (e.points or 0) < (best.points or 0) or (e.points or 0) == (best.points or 0) and e.pid > best.pid) then best = e end
  end
  return best
end
return S
