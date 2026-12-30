-- world.lua: online.robberies' only use of the shared robbery world state (0.2.43; server/robbery_world_service.hpp,
-- permission sixm.robbery_world). The server keeps every robbery place's broken cases, taken loot, open vault doors and
-- charges the same for everyone on its own (the robbing player's game reports them, every game near shows them). This
-- resource only tells it when a place is robbable again: when the place's cooldown after a robbery ends, the place is put
-- back for every player (cases whole, loot back, doors closed). Without the API (an older server, the permission missing,
-- [robbery_world] off) this does nothing; the server also puts a place back by itself after [robbery_world] reset_idle_s.

local M = {}

local function api()
  local rw = msix.robbery_world
  return type(rw) == "table" and type(rw.reset) == "function" and rw or nil
end

function M.available() return api() ~= nil end

-- Whether `session`'s game reports the robbery fixtures it changes (robberyWorldCapability): then its robbery take is
-- backed by them (main.lua "take"). false without the API (an older server) or with [robbery_world] off.
function M.client(session)
  local rw = msix.robbery_world
  if type(rw) ~= "table" or type(rw.client) ~= "function" or type(session) ~= "string" then return false end
  local ok, res = pcall(rw.client, {session = session})
  return ok and res == true
end

-- Puts the game's robbery site `site` (its hash, a number) back for everyone. Returns how many places were reset.
function M.reset(site)
  local rw = api()
  if not rw or not math.tointeger(site) or site == 0 then return 0 end
  local ok, n = pcall(rw.reset, {site = site})
  if not ok then msix.log.warn("online.robberies: robbery_world.reset failed:", n); return 0 end
  return math.tointeger(n) or 0
end

-- A robbery starts at the game's site `site`: the server keeps the place as robbed (no idle reset of its own) for `secs`,
-- the place's cooldown; after_robbery puts it back when the cooldown ends (0.2.43 final review: the server's 30 min idle
-- reset put a bank back during its 40 min cooldown). Without the API (an older server) the server's idle reset decides.
function M.hold(site, secs)
  local rw = msix.robbery_world
  if type(rw) ~= "table" or type(rw.hold) ~= "function" or not math.tointeger(site) or site == 0 then return false end
  local ok, res = pcall(rw.hold, {site = site, ms = math.floor(math.max(0, secs) * 1000)})
  if not ok then msix.log.warn("online.robberies: robbery_world.hold failed:", res); return false end
  return res == true
end

-- After a robbery at a place ends: put it back when its cooldown ends (`secs` from now), unless `busy(place_id)` (a new
-- robbery runs there by then).
function M.after_robbery(site, place_id, secs, busy)
  if not math.tointeger(site) or site == 0 then return end
  msix.timer.after(math.max(0, secs) * 1000, function()
    if busy(place_id) then return end
    local n = M.reset(site)
    if n > 0 then msix.log.info(string.format("online.robberies: place %s (site %08x) put back for everyone", place_id, site)) end
  end)
end

return M
