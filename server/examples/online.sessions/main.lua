-- online.sessions: who a player plays with on this dedicated server.
--   public       everyone on the server (the default)
--   solo         only you (and your own vehicles)
--   invite-only  you and the players you invite
-- These are server instances: the server shows and replicates only players, vehicles and
-- interactions of the same instance. Each player's game still renders its own world (traffic,
-- pedestrians, weather): an instance is not a separate game world, and the menu says so.
-- Everything runs on the dedicated server; no player's PC hosts anything.
local cfg = msix.config
local TTL = math.max(30, math.min(3600, tonumber(cfg.invite_ttl_s) or 300)) * 1000
local MAX_INVITES = math.max(1, math.min(64, tonumber(cfg.max_invites) or 16))

local invites = {}  -- invited character -> {[host character] = {expires = ms, host_name = text}}
local last_action = {}  -- character -> ms (one change a second)

local function now() return msix.time.now_ms() end
local function char_of(session)
  local ok, id = pcall(msix.session.character, {session = session})
  if not ok or not id then error("no-character: choose a character first", 0) end
  return id
end
local function name_of(session)
  local ok, info = pcall(msix.session.get, {session = session})
  return ok and info and info.display_name or "A player"
end
local function notify(session, text)
  pcall(msix.ui.send, {session = session, name = "online.notify", data = {text = text}})
end
local function placement(id)
  local ok, p = pcall(msix.instances.of, {character_id = id})
  return ok and p or {}
end
local function classify(inst)
  if inst:sub(1, 5) == "solo:" then return "solo", inst end
  if inst:sub(1, 7) == "invite:" then return "invite_only", inst end
  return "public", inst
end
local function mode_of(id)
  return classify(placement(id).instance or "")
end
local function throttle(id)
  local t = now()
  if last_action[id] and t - last_action[id] < 1000 then error("too-fast: wait a moment", 0) end
  last_action[id] = t
end
local function prune(id)
  local list = invites[id]
  if not list then return {} end
  local t = now()
  for host, inv in pairs(list) do
    if inv.expires <= t then
      list[host] = nil
    end
  end
  return list
end
local function session_of_character(id)
  for _, s in ipairs(msix.session.list() or {}) do
    if s.character_id == id and s.state == "active" then return s.session end
  end
  return nil
end

local function describe(session)
  local id = char_of(session)
  local mode, inst = mode_of(id)
  local out = {mode = mode, isolation = "server", players = {}, invites = {}}
  -- Who is here with you (same instance), by public name.
  for _, s in ipairs(msix.session.list() or {}) do
    if s.state == "active" and s.character_id and s.session ~= session and (placement(s.character_id).instance or "") == inst then
      out.players[#out.players + 1] = {name = s.display_name or "A player", session = s.session}
    end
  end
  for host, inv in pairs(prune(id)) do
    out.invites[#out.invites + 1] = {host = host, from = inv.host_name, expires_in_ms = inv.expires - now()}
  end
  -- Players you could invite (everyone else on the server), only for an invite-only host.
  if mode == "invite_only" and inst == "invite:" .. id then
    out.can_invite = {}
    for _, s in ipairs(msix.session.list() or {}) do
      if s.state == "active" and s.character_id and s.session ~= session and (placement(s.character_id).instance or "") ~= inst then
        out.can_invite[#out.can_invite + 1] = {name = s.display_name or "A player", session = s.session}
      end
      if out.can_invite and #out.can_invite >= 32 then break end
    end
  end
  return out
end

-- Invitations belong to a particular stay in the host's room. End that stay before
-- another party can inherit the same character-based instance name.
local function end_party(host)
  for target, list in pairs(invites) do
    list[host] = nil
    if not next(list) then invites[target] = nil end
  end
  for _, s in ipairs(msix.session.list() or {}) do
    if s.state == "active" and s.character_id and s.character_id ~= host and
       placement(s.character_id).instance == "invite:" .. host then
      msix.instances.return_to_world({character_id = s.character_id})
      notify(s.session, "Your host left. You are back in the public session.")
    end
  end
end

local function move(session, instance, text, accepted_host)
  local id = char_of(session)
  throttle(id)
  local _, previous = mode_of(id)
  if instance then msix.instances.place({character_id = id, instance = instance})
  else msix.instances.return_to_world({character_id = id}) end
  if previous == "invite:" .. id and previous ~= instance then end_party(id) end
  if accepted_host then invites[id][accepted_host] = nil end
  notify(session, text)
  return describe(session)
end

msix.commands.register("online-session", "online-session <session>: your session (public, solo or invite-only)", function(args)
  if args[2] == "summary" then
    local id = char_of(args[1])
    local inst = msix.instances.of({character_id = id}).instance
    local count = 0
    for _, s in ipairs(msix.session.list()) do
      if s.state == "active" and s.character_id and msix.instances.of({character_id = s.character_id}).instance == inst then
        count = count + 1
      end
    end
    return {mode = classify(inst), players = count}
  end
  return describe(args[1])
end)
msix.commands.register("session-public", "session-public <session>: play with everyone on this server", function(args)
  return move(args[1], nil, "Public session: everyone on this server")
end)
msix.commands.register("session-solo", "session-solo <session>: play on your own on this server", function(args)
  return move(args[1], "solo:" .. char_of(args[1]), "Solo session: other players are hidden")
end)
msix.commands.register("session-invite-only", "session-invite-only <session>: play with the players you invite", function(args)
  return move(args[1], "invite:" .. char_of(args[1]), "Invite-only session started")
end)
msix.commands.register("session-invite", "session-invite <session> <player session>", function(args)
  local host = char_of(args[1])
  local mode, inst = mode_of(host)
  if inst ~= "invite:" .. host then error("not-host: start an invite-only session first", 0) end
  local target_session = args[2]
  local target = char_of(target_session)
  if target == host then error("invalid: you cannot invite yourself", 0) end
  throttle(host)
  if inst == placement(target).instance then error("already: player is in this session", 0) end
  local count = 0
  for recipient in pairs(invites) do
    local current = prune(recipient)
    if current[host] and recipient ~= target then count = count + 1 end
    if not next(current) then invites[recipient] = nil end
  end
  if count >= MAX_INVITES then error("too-many: too many open invitations", 0) end
  invites[target] = invites[target] or {}
  local host_name = name_of(args[1])
  invites[target][host] = {expires = now() + TTL, host_name = host_name}
  notify(target_session, "~b~" .. host_name .. "~s~ invited you to their session")
  notify(args[1], "Invitation sent to ~b~" .. name_of(target_session) .. "~s~")
  return describe(args[1])
end)
msix.commands.register("session-accept", "session-accept <session> [host character]: the newest invitation when none is named", function(args)
  local id = char_of(args[1])
  local host = args[2]
  if not host or host == "" then
    local newest
    local pending = prune(id)
    for h, i in pairs(pending) do if not newest or i.expires > pending[newest].expires then newest = h end end
    host = newest
  end
  if not host then error("not-found: no invitation", 0) end
  local inv = prune(id)[host]
  if not inv then error("not-found: that invitation expired", 0) end
  local _, host_inst = mode_of(host)
  local hs = session_of_character(host)
  if not hs or host_inst ~= "invite:" .. host then
    invites[id][host] = nil
    error("not-found: that session has ended", 0)
  end
  local out = move(args[1], host_inst, "Joined " .. inv.host_name .. "'s session", host)
  if hs then notify(hs, "~b~" .. name_of(args[1]) .. "~s~ joined your session") end
  return out
end)

local function departed(p)
  if p.character_id then
    invites[p.character_id], last_action[p.character_id] = nil, nil
    end_party(p.character_id)
  end
end

msix.on("session.character_deactivated", departed)
msix.on("session.suspended", departed)
