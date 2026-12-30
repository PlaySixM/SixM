-- kinds.lua: what kind of place a game robbery site is (store, gas, liquor, jewelry, bank). The one place this is decided
-- (main.lua, and any resource that pays by kind, require it). Pure: no msix calls. Tested in test.lua.
--
-- The game reports no kind with a robbery site, but it names the interior the player stands in (rob-site's fourth word:
-- the low 32 bits of murmur64 of the MLO name) and its own interior names carry their type (dn20_bnk_1_gf a bank,
-- dn20_jwl_1_gf a jewellery store, ds05_lqr_1_gfa a liquor store, ds01_gas_1_gf a gas station, dn11_cnv_1_f1a a store):
-- places_table.lua, generated from the game's data. The evidence, strongest first:
--   config    site_kinds[hash] in config.toml (always wins). The site hash comes from the game, but a learned site sits
--             where the SERVER had the player when it was first reported, so naming a configured hash elsewhere only
--             reaches that place.
--   interior  the interior the game reported is a robbable one of the table, the server has the player within
--             interior_check_m of where the data puts it, and no robbable interior of another kind is nearer the server's
--             position than it (a modified game at a corner store next to a bank cannot name the bank's interior).
--   position  no interior reported (an older game module, or outside any interior): the table's robbable interiors within
--             25 m of the server's position are all of one kind, and none of another kind is within interior_check_m (the
--             data's positions were 9-35 m off in game checks of four homes, so only an unambiguous match counts).
--   default   default_kind.
-- Never evidence, log lines only (hints()): anything a client alone can choose. The site hash's family (the joaat of a
-- game bank-branch or jewellery script name: a modified game can report any hash, and a new site is learned where it
-- stands) and the payout (what the crew's games say they took: two colluding accounts could turn a corner store into a
-- bank). Older configs' infer_* keys are read for those log lines only.
local K = {}

K.EVIDENCE = {default = 0, position = 1, interior = 2, config = 3}

local function joaat(s)
  local h = 0
  for i = 1, #s do
    local c = s:byte(i)
    if c >= 65 and c <= 90 then c = c + 32 end
    h = (h + c) & 0xFFFFFFFF
    h = (h + (h << 10)) & 0xFFFFFFFF
    h = h ~ (h >> 6)
  end
  h = (h + (h << 3)) & 0xFFFFFFFF
  h = h ~ (h >> 11)
  h = (h + (h << 15)) & 0xFFFFFFFF
  return h
end
K.joaat = joaat

-- The game's robbery scripts by kind (ROBBERIES.md section 1: banklombank* x7, bankfleeca* x9, bankshorefront* x8,
-- banksinfrontera, bankdruthers; smashandgrab for jewellery). GUESSED names; hashes with and without a number.
local function families()
  local f = {}
  local function add(name, kind) f[joaat(name)] = kind end
  for _, base in ipairs({"banklombank", "bankfleeca", "bankshorefront"}) do
    add(base, "bank")
    for i = 1, 9 do add(base .. i, "bank"); add(base .. string.format("%02d", i), "bank") end
  end
  add("banksinfrontera", "bank")
  add("bankdruthers", "bank")
  add("smashandgrab", "jewelry")
  return f
end

local function hash(v)
  if type(v) == "number" then return math.tointeger(v) end
  if type(v) ~= "string" then return nil end
  local h = tonumber((v:gsub("^0[xX]", "")), 16)
  return h and math.tointeger(h) or nil
end
K.hash = hash

-- `cfg`: the resource config; `known(kind)`: whether the resource has that kind; `places`: places_table.lua's interiors
-- (name hash -> {name, kind, x, y, z}); `interior_check`: metres (config interior_check_m).
function K.new(cfg, known, places, interior_check)
  local self = {site_kinds = {}, places = places or {}, interior_check = interior_check or 60, family = families(),
                jewelry_take = 4000, bank_take = 10000, known = known}
  for k, v in pairs(type(cfg.site_kinds) == "table" and cfg.site_kinds or {}) do
    local h = hash(k)
    if h and known(v) then self.site_kinds[h] = v end
  end
  local function num(v, d, lo, hi)
    v = tonumber(v)
    if not v or v ~= v or v < lo or v > hi then return d end
    return v
  end
  self.jewelry_take = num(cfg.infer_jewelry_take, self.jewelry_take, 1, 10000000)
  self.bank_take = num(cfg.infer_bank_take, self.bank_take, 1, 10000000)
  return setmetatable(self, {__index = K})
end

local function apart(p, it) return math.sqrt((p.x - it.x) ^ 2 + (p.y - it.y) ^ 2), math.abs((p.z or 0) - (it.z or 0)) end

-- The kind of `site` for a player the server has at `p` that reported `interior` (0 / nil: none). Returns the kind's
-- name (nil: default_kind), the place's name from the data (or nil) and the evidence ("config", "interior", "position",
-- "default").
function K:kind_for(site, p, interior)
  if site and self.site_kinds[site] then return self.site_kinds[site], nil, "config" end
  local hit = interior and interior ~= 0 and self.places[interior]
  if hit and p and self.known(hit.kind) then
    local d = apart(p, hit)
    local nearer = false
    for _, it in pairs(self.places) do
      if it.kind ~= hit.kind and apart(p, it) < d then nearer = true; break end
    end
    if d <= self.interior_check and not nearer then return hit.kind, hit.name, "interior" end
  end
  if p and (interior == nil or interior == 0) then
    local kind, best, ambiguous = nil, nil, false
    for _, it in pairs(self.places) do
      local d, dz = apart(p, it)
      if d <= 25 and dz <= 30 then
        if kind and kind ~= it.kind then ambiguous = true end
        kind = kind or it.kind
        if not best or d < best.d then best = {d = d, name = it.name} end
      end
    end
    if kind and not ambiguous then  -- an interior of another kind within interior_check_m: not sure enough
      for _, it in pairs(self.places) do
        local d, dz = apart(p, it)
        if it.kind ~= kind and d <= self.interior_check and dz <= 30 then ambiguous = true; break end
      end
    end
    if kind and not ambiguous and self.known(kind) then return kind, best.name, "position" end
  end
  return nil, nil, "default"
end

-- Log-only hints (never a kind): what the site hash's family and the crew's reported take would suggest.
function K:hints(site, raw)
  local family = site and self.family[site] or nil
  local payout = nil
  if type(raw) == "number" then
    if raw >= self.bank_take then payout = "bank" elseif raw >= self.jewelry_take then payout = "jewelry" end
  end
  return family, payout
end

return K
