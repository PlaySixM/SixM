-- Example resource: server-authorised sandbox actions for modded freeroam (C016/C017).
--
--   sandbox <session>        which actions this player may use here
--   heal <session>           health back to its maximum              (health_restoration)
--   armour <session>         armour to armour_value                  (armour_restoration)
--   god <session> on|off     every hit is undone by the server       (invincibility)
--   regen <session> on|off   health returns over time                (health_regeneration)
--   cash <session>           sandbox cash, capped and rate-limited   (currency_grant)
--
-- Everything is decided here, on the server: the player's account must be allowed (config access and
-- accounts), the action must be enabled (config actions), cooldowns and caps apply, and the vitals and
-- economy services apply the change. A client, or a mod on it, cannot grant itself any of this.
--
-- These are server-side rules. The game's own health, damage and death are not changed by them: the
-- Larp adapter neither reads nor writes native health, so a native hit does not reach the server and the
-- game may show different values. "god" means the server's vitals cannot be reduced for long: the
-- vitals service has no damage veto, so each hit is applied and then restored, and a hit that kills is
-- followed at once by a respawn at the character's position.

local cfg = msix.config
local enabled = {}
for _, a in ipairs(cfg.actions or {}) do enabled[a] = true end
local allowed_accounts = {}
for _, a in ipairs(cfg.accounts or {}) do allowed_accounts[a] = true end
local access = cfg.access or "nobody"
if access ~= "nobody" and access ~= "allowlist" and access ~= "everyone" then
  error("config: access must be nobody, allowlist or everyone")
end
local cooldowns = {}  -- character_id .. ":" .. action -> time (ms) it may be used again
local god, regen = {}, {}  -- character_id -> true

local function now_ms() return os.time() * 1000 end  -- whole seconds suffice for cooldowns

local function character(session)
  local id = msix.resources.call("gameplay.characters", "character_of", session)
  if not id then error("no-character: the session has no active character", 0) end
  return id
end

-- The account, from the server's session record: never from anything the client sends.
local function permitted(session, action)
  if not enabled[action] then error("not-available: " .. action .. " is not enabled on this server", 0) end
  if access == "everyone" then return end
  if access == "allowlist" then
    local s = msix.session.get({session = session})
    if s and allowed_accounts[s.account_id] then return end
  end
  error("not-permitted: you may not use " .. action .. " here", 0)
end

local function cooldown(id, action, seconds)
  local key, t = id .. ":" .. action, now_ms()
  if cooldowns[key] and t < cooldowns[key] then
    error(string.format("cooldown: %s again in %d s", action, math.ceil((cooldowns[key] - t) / 1000)), 0)
  end
  cooldowns[key] = t + (seconds or 0) * 1000
end

local function alive(id)
  local v = msix.players.vitals({character_id = id})
  if v.state ~= "alive" then error("dead: not while dead", 0) end
  return v
end

msix.commands.register("sandbox", "sandbox <session>: the sandbox actions you may use here", function(args)
  local out = {}
  for _, a in ipairs({"health_restoration", "armour_restoration", "invincibility", "health_regeneration", "currency_grant"}) do
    if pcall(permitted, args[1], a) then out[#out + 1] = a end
  end
  return #out > 0 and ("sandbox: " .. table.concat(out, ", ")) or "sandbox: none on this server"
end)

msix.commands.register("heal", "heal <session>", function(args)
  permitted(args[1], "health_restoration")
  local id = character(args[1])
  local v = alive(id)
  if v.health >= v.max_health then return "health already full" end
  cooldown(id, "heal", cfg.heal_cooldown_s)
  v = msix.players.heal({character_id = id, amount = v.max_health - v.health})
  return "health " .. v.health
end)

msix.commands.register("armour", "armour <session>", function(args)
  permitted(args[1], "armour_restoration")
  local id = character(args[1])
  local v = alive(id)
  local target = math.min(cfg.armour_value or 100, v.max_armor)
  if v.armor >= target then return "armour already " .. v.armor end
  cooldown(id, "armour", cfg.armour_cooldown_s)
  v = msix.players.set_armor({character_id = id, armor = target})
  return "armour " .. v.armor
end)

local function toggle(set, action, label)
  return function(args)
    permitted(args[1], action)
    local id = character(args[1])
    local on = args[2] == "on" or (args[2] == nil and not set[id])
    if args[2] ~= nil and args[2] ~= "on" and args[2] ~= "off" then error("invalid: " .. label .. " on|off", 0) end
    set[id] = on or nil
    return label .. (on and " on" or " off")
  end
end
msix.commands.register("god", "god <session> on|off", toggle(god, "invincibility", "god"))
msix.commands.register("regen", "regen <session> on|off", toggle(regen, "health_regeneration", "regen"))

msix.commands.register("cash", "cash <session>", function(args)
  permitted(args[1], "currency_grant")
  local id = character(args[1])
  local currency, amount, cap = cfg.currency or "USD", (cfg.cash_amount or 1000) * 100, (cfg.cash_cap or 10000) * 100
  local acc = msix.economy.balance({character_id = id, currency = currency, kind = "cash"})
  if acc.balance >= cap then error("capped: sandbox cash only tops up to " .. (cap // 100), 0) end
  cooldown(id, "cash", cfg.cash_cooldown_s)
  local grant = math.min(amount, cap - acc.balance)
  msix.economy.grant({character_id = id, currency = currency, kind = "cash", amount = grant, reason = "sandbox"})
  return "granted " .. (grant // 100) .. " " .. currency
end)

-- Invincibility: undo each hit; a lethal one is followed by a respawn where the character stands.
msix.on("gameplay.player.damaged", function(e)
  local id = e.character_id
  if not god[id] then return end
  if e.killed then
    local p = e.session and msix.world.player_pose({session = e.session})
    local where = p and {x = p.x, y = p.y, z = p.z, heading = p.heading} or nil
    local ok, err = pcall(msix.players.respawn, {character_id = id, location = where, force = true})
    if not ok then msix.log.warn("god: respawn of", id, "failed:", err) end
    return
  end
  if (e.health_lost or 0) > 0 then pcall(msix.players.heal, {character_id = id, amount = e.health_lost}) end
  if (e.armor_lost or 0) > 0 then
    pcall(msix.players.set_armor, {character_id = id, armor = (e.armor or 0) + e.armor_lost})
  end
end)

-- Regeneration: a bounded heal on a timer, only for characters that turned it on and are alive.
msix.timer.every(math.max(500, cfg.regen_interval_ms or 2000), function()
  for id in pairs(regen) do
    local ok, v = pcall(msix.players.vitals, {character_id = id})
    if ok and v.state == "alive" and v.health < v.max_health then
      pcall(msix.players.heal, {character_id = id, amount = math.min(cfg.health_per_tick or 5, v.max_health - v.health)})
    end
  end
end)

-- A character that leaves play loses its toggles (they are per visit, never stored).
local function drop(e) god[e.character_id] = nil; regen[e.character_id] = nil end
msix.on("session.character_deactivated", drop)
msix.on("session.suspended", drop)
