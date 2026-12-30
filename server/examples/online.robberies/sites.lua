-- sites.lua: the only place online.robberies touches the shared NPC sites and the wanted level.
--
-- The shared world's "sites" (feature/shared-police) put fixed server NPCs at a location (a bank's tellers and guards)
-- that every player's game draws the same, and let Lua set their state for everyone. Every call here feature-detects
-- the API and does nothing when it is missing: a robbery still runs, the clerks just do not react. Wiring a changed
-- API is this file only (and the stubs in test.lua that stand in for it).
--
-- Sites API of feature/shared-police (server/npc_api.hpp, committed 99a2b52 on 12-17; permission "sixm.npcs"):
--   msix.npcs.list({site = name})              -> {{entity, site, model, outfit, behaviour, state, x, y, z, heading, owner}, ...}
--   msix.npcs.set_state({entity = id, state})  -> true     state: hands_up | cower | flee | dead | normal
--   msix.npcs.spawn({site, model, outfit?, x, y, z, heading, behaviour}) -> entity      msix.npcs.remove({entity}) -> true
-- A site NPC has no role, only a behaviour: "guard" is a guard, "wander:<m>" a customer, anything else ("stand",
-- "scenario:<hash>") a teller.
-- The stars: msix.combat.raise_wanted({session, level, label}) (permission "sixm.wanted", server/combat.cpp on this
-- branch): a shared level, so the player's game raises its stars and the server's police come.
-- Arrests: nothing emits one yet; ARREST_EVENTS lists the names this resource listens to (session or character_id).

local M = {}

M.ARREST_EVENTS = {"sixm.police.arrested", "sixm.wanted.arrested"}
M.RESET_STATE = "normal"

local warned = {}
local function warn_once(what, err)
  if warned[what] then return end
  warned[what] = true
  msix.log.warn("online.robberies:", what, err or "is not available on this server (sites.lua adapter)")
end

local function api(path)
  local t = msix
  for part in path:gmatch("[^%.]+") do
    if type(t) ~= "table" then return nil end
    t = t[part]
  end
  return type(t) == "function" and t or nil
end

local function call(path, args)
  local fn = api(path)
  if not fn then warn_once(path); return false, "unavailable" end
  local ok, r = pcall(fn, args)
  if not ok then warn_once(path, r); return false, r end
  return true, r
end

local function role_of(behaviour)
  behaviour = tostring(behaviour or "")
  if behaviour == "guard" then return "guard" end
  if behaviour:sub(1, 7) == "wander:" then return "customer" end
  return "teller"
end

-- Whether the server has the shared sites (the tellers can react).
function M.available() return api("npcs.list") ~= nil and api("npcs.set_state") ~= nil end
-- Whether the server can raise a wanted level from Lua.
function M.wanted_available() return api("combat.raise_wanted") ~= nil end

-- The site's NPCs as {id, role}; {} without the API, for an unknown site or while nobody is near it.
function M.npcs(site)
  if type(site) ~= "string" or site == "" then return {} end
  local ok, list = call("npcs.list", {site = site})
  if not ok or type(list) ~= "table" then return {} end
  local out = {}
  for _, n in ipairs(list) do
    if type(n) == "table" and n.entity ~= nil then out[#out + 1] = {id = n.entity, role = role_of(n.behaviour)} end
  end
  return out
end

-- Sets `state` on the site's NPCs whose role is in `roles` (a set; nil = every NPC). Returns how many took it.
function M.set_state(site, roles, state)
  local n = 0
  for _, npc in ipairs(M.npcs(site)) do
    if roles == nil or roles[npc.role] then
      local ok, r = call("npcs.set_state", {entity = npc.id, state = state})
      if ok and r ~= false then n = n + 1 end
    end
  end
  return n
end

-- Every NPC of the site back to normal (after a robbery).
function M.reset(site) return M.set_state(site, nil, M.RESET_STATE) end

-- Shared world v1: the site name of the clerk a robber's game adopted at game robbery site `hash` (server/population_world.hpp
-- lists adopted clerks as "robbery:<8 lower-case hex digits>", role teller).
function M.clerk_site(hash) return string.format("robbery:%08x", hash & 0xFFFFFFFF) end
-- Removes every NPC of the site (an adopted clerk goes back to being each game's own). Returns how many went.
function M.remove_all(site)
  local n = 0
  for _, npc in ipairs(M.npcs(site)) do
    local ok, r = call("npcs.remove", {entity = npc.id})
    if ok and r ~= false then n = n + 1 end
  end
  return n
end

-- Raises a player's wanted level (never lowers it). False when the server cannot.
function M.raise_wanted(session, level, label)
  local ok, r = call("combat.raise_wanted", {session = session, level = level, label = label})
  return ok and r ~= false
end

return M
