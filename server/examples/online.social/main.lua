-- online.social: SixM Online's name tags and emotes. The server decides; the players' games only show its decisions.
--
--   emote <session> <id>    play an emote (config [[emotes]]) where you stand, for everyone near you
--   emote-stop <session> [serial]
--                           end your emote for everyone; with a serial only that play (the game's own cancel: a key
--                           press, a vehicle; never held back by the rate limit)
--   emotes <session>        the emotes this server offers, and the one you play
--   nametags <session>      this server's name tag setting (sent to your game again)
-- The SixM Menu (F8) > Online > Emotes & Name Tags uses the UI methods online.social.emote {emote}, online.social.stop
-- and online.social.list, served by these commands with the caller's own session.
--
-- To the games (msix.ui.send, read by the network client: client/social_link.hpp):
--   online.nametags   {enabled, distance}                  on every character activation and on "nametags"
--   online.emote      {entity, self, serial, emote, scenario, duration_ms, max_ms, enter, puff?, drunk?, prop?}
--                     to the player who emotes (self = true) and to every player within emote_radius who sees them;
--                     a player who comes near later gets it then, with what is left of it. max_ms: what is left of
--                     max_duration_s (or of the timed emote), so viewers hold it exactly as long as it runs here
--   online.emote.stop {entity, self, serial}               when it ends: stopped, run out, walked off, left
--   online.blips      {layer = "players", blips = [{id, kind = "player", x, y, z}]}
--                     every other player of the same instance on the map (config player_blips)
-- Rules: one emote per player; a request rate limit (emote_cooldown_ms, emote_burst per emote_window_s); refused while
-- the player moves (max_speed_mps) or sits in a server vehicle (vehicles.seat_of); it ends for everyone when its player
-- walks walk_off_m away, gets into a server vehicle, after duration_s (or max_duration_s), when the player's game
-- cancels it (emote-stop with its serial), or when the player leaves. A vehicle the server does not know (one the game
-- spawned) is refused by the player's own game, which then cancels the play the same way.
-- For other resources (docs/developers/ANIMATIONS.md; no dependency, nothing happens when this one is not running):
--   msix.emit("online.social.play", {session, emote, seconds?, ref?})   play an animation of this config on a player
--   msix.emit("online.social.stop", {session})                          end the one your resource started
--   msix.on("online.social.state", function(e, info) ... end)           {resource, session, emote, ref, state, why}:
--                     state "playing", "refused" or "ended"; sent only for plays a resource asked for
local cfg = msix.config or {}

local function clamp(v, lo, hi, default)
  v = tonumber(v)
  if not v then return default end
  return math.max(lo, math.min(hi, v))
end
local nametags = cfg.nametags ~= false
local nametag_distance = math.floor(clamp(cfg.nametag_distance, 5, 100, 50))
local radius = clamp(cfg.emote_radius, 5, 300, 60)
local cooldown_ms = math.floor(clamp(cfg.emote_cooldown_ms, 0, 60000, 1500))
local burst = math.floor(clamp(cfg.emote_burst, 1, 100, 6))
local window_ms = math.floor(clamp(cfg.emote_window_s, 1, 3600, 30) * 1000)
local max_speed = clamp(cfg.max_speed_mps, 0, 20, 1.0)
local walk_off = clamp(cfg.walk_off_m, 0.25, 50, 1.5)
local max_duration_ms = math.floor(clamp(cfg.max_duration_s, 5, 3600, 600) * 1000)

-- ---- the emote table ---------------------------------------------------------------------------------------------
local emotes, order = {}, {}
local function number_list(v, n, limit)
  if v == nil then return nil end
  if type(v) ~= "table" or #v ~= n then return false end
  local out = {}
  for i = 1, n do
    local x = tonumber(v[i])
    if not x or x ~= x or math.abs(x) > limit then return false end
    out[i] = x
  end
  return out
end
local function name_ok(s) return type(s) == "string" and #s >= 1 and #s <= 63 and s:match("^[%w_@%.%-]+$") ~= nil end
local function load_emote(e)
  if type(e) ~= "table" or type(e.id) ~= "string" or not e.id:match("^[a-z0-9_]+$") or #e.id > 23 then return nil, "id" end
  if emotes[e.id] then return nil, "duplicate id" end
  local scenarios = {}
  for _, h in ipairs(type(e.scenarios) == "table" and e.scenarios or {}) do
    if type(h) == "string" and #h == 8 and h:match("^%x+$") and h ~= "00000000" then scenarios[#scenarios + 1] = h:upper() end
  end
  if #scenarios == 0 then return nil, "scenarios (8 hex digits each)" end
  local def = {id = e.id, label = type(e.label) == "string" and e.label ~= "" and e.label:sub(1, 40) or e.id,
               scenarios = scenarios, next = 0, enter = e.enter == true, players = e.players ~= false,
               duration_ms = math.floor(clamp(e.duration_s, 0, 3600, 0) * 1000)}
  if e.puff ~= nil then
    local p = e.puff
    local offset = type(p) == "table" and number_list(p.offset, 3, 3)
    if type(p) ~= "table" or not name_ok(p.asset) or not name_ok(p.fx) or offset == false then return nil, "puff" end
    def.puff = {asset = p.asset, fx = p.fx, scale = clamp(p.scale, 0.01, 5, 0.05),
                every_ms = math.floor(clamp(p.every_ms, 500, 60000, 6000)),
                length_ms = math.floor(clamp(p.length_ms, 50, 5000, 600)), offset = offset or {0, 0, 0}}
  end
  if e.drunk ~= nil then
    local d = e.drunk
    if type(d) ~= "table" or (d.shake ~= nil and not name_ok(d.shake)) then return nil, "drunk" end
    def.drunk = {level = clamp(d.level, 0, 1, 0.5), ms = math.floor(clamp(d.ms, 1000, 600000, 60000))}
    if d.shake then def.drunk.shake = d.shake; def.drunk.shake_amplitude = clamp(d.shake_amplitude, 0, 5, 1) end
  end
  if e.prop ~= nil then
    local p = e.prop
    local key = type(p) == "table" and type(p.model_key) == "string" and p.model_key:upper() or ""
    local offset, rotation = type(p) == "table" and number_list(p.offset, 3, 2), type(p) == "table" and number_list(p.rotation, 3, 360)
    if #key ~= 16 or not key:match("^%x+$") or offset == false or rotation == false then return nil, "prop" end
    def.prop = {model_key = key, bone = math.floor(clamp(p.bone, -1, 65535, -1)), offset = offset or {0, 0, 0},
                rotation = rotation or {0, 0, 0}}
  end
  return def
end
for _, e in ipairs(cfg.emotes or {}) do
  local def, why = load_emote(e)
  if def then
    emotes[def.id] = def
    order[#order + 1] = def.id
  else
    msix.log.warn("social: an emote in config.toml is not valid and was left out (" .. why .. "):", tostring(type(e) == "table" and e.id))
  end
end
msix.log.info("social: name tags", nametags and ("on, " .. nametag_distance .. " m") or "off", "-", #order, "emotes")

-- ---- state ---------------------------------------------------------------------------------------------------------
local playing = {}   -- session -> {id, serial, scenario, entity, x, y, started, ends, viewers = {session = true}}
local asked = {}     -- session -> {last = ms, times = {ms...}}
local requested = {}  -- session -> ms of the last play a resource asked for
local serial = 0

local function now() return msix.time.now_ms() end
local function send(session, name, data) return pcall(msix.ui.send, {session = session, name = name, data = data}) end

local function send_nametags(session)
  send(session, "online.nametags", {enabled = nametags, distance = nametag_distance})
end

local function play_data(p, self, t)
  local def = emotes[p.id]
  local d = {entity = p.entity, self = self, serial = p.serial, emote = p.id, scenario = p.scenario,
             duration_ms = p.ends and math.max(1, p.ends - t) or 0, max_ms = math.max(1, p.hard_end - t), enter = def.enter}
  -- An emote that runs until stopped is still bounded: max_duration_s ends it on the server (and the games follow).
  if def.puff then d.puff = def.puff end
  if def.drunk and self then d.drunk = def.drunk end  -- only the player who drinks gets drunk
  if def.prop then d.prop = def.prop end
  return d
end

local function stop_data(p, self) return {entity = p.entity, self = self, serial = p.serial} end

-- The player holds a seat in a server vehicle (parked or not). False when that can't be read.
local function seated(session)
  local okc, character = pcall(msix.session.character, {session = session})
  if not okc or not character then return false end
  local oks, seat = pcall(msix.vehicles.seat_of, {character_id = character})
  return oks and seat ~= nil and seat ~= false
end

-- Players within the radius who see this player (their replication interest), by session.
local function nearby(session, x, y, z)
  local out = {}
  local ok, rows = pcall(msix.world.visible_players, {session = session})
  if not ok or type(rows) ~= "table" then return out end
  for _, r in ipairs(rows) do
    local rx, ry, rz = tonumber(r.x), tonumber(r.y), tonumber(r.z)
    if type(r.session) == "string" and r.session ~= session then
      if not rx then
        local pose = msix.world.player_pose({session = r.session})
        if pose then rx, ry, rz = pose.x, pose.y, pose.z end
      end
      if rx and (rx - x) ^ 2 + (ry - y) ^ 2 + ((rz or z) - z) ^ 2 <= radius * radius then out[r.session] = true end
    end
  end
  return out
end

-- What became of a play another resource asked for. why: one word it can act on.
local function report(p, session, state, why)
  if not p.owner then return end
  msix.emit("online.social.state", {resource = p.owner, session = session, emote = p.id, ref = p.ref, state = state, why = why})
end

local function finish(session, why)
  local p = playing[session]
  if not p then return false end
  playing[session] = nil
  report(p, session, "ended", why)
  send(session, "online.emote.stop", stop_data(p, true))
  for viewer in pairs(p.viewers) do send(viewer, "online.emote.stop", stop_data(p, false)) end
  msix.log.info("social:", session, "ended", p.id, "serial", p.serial, "(" .. why .. ")")
  return true
end

-- The request rate limit: a cooldown between two emotes and a burst limit per window. Stops count towards the burst (a
-- stop is a broadcast as well) but never wait for the cooldown: a player can always end what they started.
local function limit(session, t, stopping)
  local a = asked[session]
  if not a then a = {last = -math.huge, times = {}}; asked[session] = a end
  if not stopping and t - a.last < cooldown_ms then error("too-fast: wait a moment before the next emote", 0) end
  local kept = {}
  for _, at in ipairs(a.times) do if t - at < window_ms then kept[#kept + 1] = at end end
  if #kept >= burst then error("too-fast: too many emotes, wait a few seconds", 0) end
  kept[#kept + 1] = t
  a.times = kept
  if not stopping then a.last = t end
end

-- by: {owner, ref, seconds} when another resource asks: any animation of the table, its own length and rate limit.
local function start(session, id, by)
  if type(id) ~= "string" or id == "" then error("invalid: say which emote (emotes lists them)", 0) end
  local def = emotes[id]
  if not def or not by and not def.players then error("unknown: this server has no emote '" .. id:sub(1, 23) .. "'", 0) end
  local t = now()
  local pose = msix.world.player_pose({session = session})
  if not pose or not pose.entity then error("not-ready: join the world first", 0) end
  local speed = tonumber(pose.speed_mps) or 0
  if speed > max_speed then
    msix.log.info("social:", session, "refused", id, string.format("(moving at %.2f m/s)", speed))
    error("moving: stand still to use an emote", 0)
  end
  if seated(session) then
    msix.log.info("social:", session, "refused", id, "(in a vehicle)")
    error("vehicle: get out of the vehicle to use an emote", 0)
  end
  if not by then limit(session, t) end
  if playing[session] then finish(session, "replaced") end
  serial = serial + 1
  def.next = def.next % #def.scenarios + 1
  local wanted = by and by.ms or def.duration_ms
  local duration = wanted > 0 and math.min(wanted, max_duration_ms) or max_duration_ms
  local p = {id = id, serial = serial, scenario = def.scenarios[def.next], entity = pose.entity, x = pose.x, y = pose.y,
             started = t, ends = wanted > 0 and t + duration or nil, hard_end = t + duration, viewers = {},
             owner = by and by.owner, ref = by and by.ref}
  playing[session] = p
  report(p, session, "playing")
  send(session, "online.emote", play_data(p, true, t))
  local n = 0
  for viewer in pairs(nearby(session, pose.x, pose.y, pose.z)) do
    p.viewers[viewer] = true
    send(viewer, "online.emote", play_data(p, false, t))
    n = n + 1
  end
  msix.log.info("social:", session, "plays", id, "serial", serial, "scenario", p.scenario, "for", n, "nearby")
  return {emote = id, label = def.label, serial = serial, nearby = n}
end

-- Every second: emotes that ran out or whose player walked off end; players who came near get the emote, players who
-- went away are told it ended for them.
msix.timer.every(1000, function()
  local t = now()
  for session, p in pairs(playing) do
    local pose = msix.world.player_pose({session = session})
    if not pose then
      finish(session, "gone")
    elseif (p.ends and t >= p.ends) or t >= p.hard_end then
      finish(session, "time")
    elseif (pose.x - p.x) ^ 2 + (pose.y - p.y) ^ 2 > walk_off * walk_off then
      finish(session, "walked off")
    elseif pose.entity ~= p.entity then
      finish(session, "new body")
    elseif seated(session) then
      finish(session, "in a vehicle")
    else
      local near = nearby(session, pose.x, pose.y, pose.z)
      for viewer in pairs(near) do
        if not p.viewers[viewer] then
          p.viewers[viewer] = true
          send(viewer, "online.emote", play_data(p, false, t))
        end
      end
      for viewer in pairs(p.viewers) do
        if not near[viewer] then
          p.viewers[viewer] = nil
          send(viewer, "online.emote.stop", stop_data(p, false))
        end
      end
    end
  end
end)

-- ---- player blips ----------------------------------------------------------------------------------------------------
-- Every other player of your session on your game's map, minimap and compass (request 0.2.40): the layer
-- "players" of online.blips, kind "player" (the game's BLIP_STYLE_FRIENDLY), wherever they are in the world, not only
-- the ones your game shows. Only players in the same instance (a private session's players are not on the public map).
-- Sent when someone moved player_blip_step_m or more, came or went; a player who leaves, disconnects or changes
-- session is dropped from everyone's map at once. Without instances.read the layer is never sent (fail closed).
local player_blips = cfg.player_blips ~= false
local blip_ms = math.floor(clamp(cfg.player_blips_ms, 250, 10000, 1000))
local blip_step = clamp(cfg.player_blip_step_m, 0.5, 100, 2)
local active = {}      -- session -> true: its character is in the world
local blip_sent = {}   -- viewer session -> what its map shows (the last layer, as a signature)
local blip_parts = {}  -- viewer session -> the layers that took
local blips_warned = false

local function instance_of(session)
  local okc, character = pcall(msix.session.character, {session = session})
  if not okc or not character then return nil end
  local ok, r = pcall(msix.instances.of, {character_id = character})
  if not ok then
    if not blips_warned then
      blips_warned = true
      msix.log.warn("social: player blips off: the instance of a player cannot be read:", r)
    end
    return nil
  end
  return type(r) == "table" and r.instance or nil
end

local function publish_blips()
  if not player_blips then return end
  local where, scopes = {}, {}
  for session in pairs(active) do
    local pose = msix.world.player_pose({session = session})
    local scope = pose and instance_of(session)
    if scope then
      where[session] = {x = pose.x, y = pose.y, z = pose.z, scope = scope, entity = pose.entity}
      scopes[scope] = scopes[scope] or {}
      table.insert(scopes[scope], session)
    end
  end
  local q = function(v) return math.floor(v / blip_step + 0.5) end
  -- One message holds 4096 bytes and a larger one is dropped whole: about 40 players. The rest go into the layers
  -- "players_2", "players_3"... Players stay in id order and are counted at their widest, so moving about never puts one
  -- in another layer. Near markers use the full local pose.
  local coord = function(v) return math.floor(v * 8 + 0.5) / 8 end
  for viewer in pairs(active) do
    local me, list, keys = where[viewer], {}, {}
    if me then
      for _, other in ipairs(scopes[me.scope]) do
        if other ~= viewer then
          local p = where[other]
          -- The stable session id remains the menu's waypoint key. Nearby
          -- clients can follow this exact replica without faster broadcasts.
          list[#list + 1] = {id = "p" .. other, kind = "player", entity = p.entity,
                             x = coord(p.x), y = coord(p.y), z = coord(p.z)}
          keys[#keys + 1] = other .. "@" .. (p.entity or "") .. ":" .. q(p.x) .. "," .. q(p.y) .. "," .. q(p.z)
        end
      end
    end
    table.sort(keys)
    table.sort(list, function(a, b) return a.id < b.id end)
    local signature = table.concat(keys, ";")
    if blip_sent[viewer] ~= signature then
      blip_sent[viewer] = signature
      local parts, room = {{}}, 0
      for _, b in ipairs(list) do
        local size = 88 + #b.id + #tostring(b.entity or "")  -- the entry with three coordinates of 10 characters
        if room + size > 3900 then parts[#parts + 1], room = {}, 0 end
        room = room + size
        table.insert(parts[#parts], b)
      end
      for n = 1, math.max(#parts, blip_parts[viewer] or 1) do
        send(viewer, "online.blips", {layer = n == 1 and "players" or "players_" .. n, blips = parts[n] or {}})
      end
      blip_parts[viewer] = #parts
    end
  end
end
msix.timer.every(blip_ms, publish_blips)

local function gone(e)
  if not e or not e.session then return end
  finish(e.session, "left")
  for _, p in pairs(playing) do p.viewers[e.session] = nil end
  if active[e.session] then
    active[e.session], blip_sent[e.session], blip_parts[e.session] = nil, nil, nil
    publish_blips()  -- off everyone's map now, not at the next tick
  end
end
msix.on("session.character_deactivated", gone)
msix.on("session.suspended", gone)
msix.on("session.closed", function(e)
  gone(e)
  if e and e.session then asked[e.session], requested[e.session] = nil, nil end
end)
msix.on("session.character_activated", function(e)
  if e and e.session then
    send_nametags(e.session)
    active[e.session], blip_sent[e.session] = true, ""  -- a new game's map has no players yet
    publish_blips()
  end
end)

-- ---- commands and the SixM Menu's methods ------------------------------------------------------------------------
-- A command serves a typed command and, through msix.ui.register_method, a SixM Menu request: then its failures are
-- page errors with the reason (msix.ui.error), as online.creator does.
local function serve(fn)
  return function(args)
    local serving, call = pcall(msix.ui.call)
    local params = serving and type(call) == "table" and type(call.params) == "table" and call.params or {}
    local ok, r = pcall(fn, args, params)
    if ok then return r end
    if not serving then error(r, 0) end
    local msg = tostring(r)
    local code = msg:match("^([a-z][a-z%-]*):") or "failed"
    return msix.ui.error((code:gsub("%-", "_")), msg)
  end
end
local function list(session)
  local rows = {}
  for _, id in ipairs(order) do
    if emotes[id].players then rows[#rows + 1] = {id = id, label = emotes[id].label} end
  end
  local p = playing[session]
  return {emotes = rows, playing = p and p.id or nil, nametags = nametags, nametag_distance = nametag_distance}
end
msix.commands.register("emote", "emote <session> <id>: play an emote where you stand, for everyone near you",
  serve(function(args, params)
    local id = params.emote ~= nil and params.emote or args[2]
    return start(args[1], id)
  end))
msix.commands.register("emote-stop", "emote-stop <session> [serial]: end your emote",
  serve(function(args, params)
    local session = args[1]
    local p = playing[session]
    if not p then return {stopped = false} end
    local serial = params.serial ~= nil and params.serial or args[2]
    if serial ~= nil then
      -- The player's game ended this play by itself (a key press, a vehicle): only that play, once, never rate limited
      -- (a play can be cancelled only once, and starting one is limited).
      if tonumber(serial) ~= p.serial then return {stopped = false} end
      return {stopped = finish(session, "cancelled in game")}
    end
    limit(session, now(), true)
    return {stopped = finish(session, "stopped")}
  end))
msix.commands.register("emotes", "emotes <session>: the emotes of this server", serve(function(args) return list(args[1]) end))
msix.commands.register("nametags", "nametags <session>: this server's name tag setting", serve(function(args)
  send_nametags(args[1])
  return {enabled = nametags, distance = nametag_distance}
end))
msix.ui.register_method({method = "online.social.emote", command = "emote"})
msix.ui.register_method({method = "online.social.stop", command = "emote-stop"})
msix.ui.register_method({method = "online.social.list", command = "emotes"})

-- ---- other resources ---------------------------------------------------------------------------------------------
-- info.source is set by the server, so a resource can only end its own plays. The rules of every emote hold: standing
-- still, on foot, one at a time, ended by walking off or by the player's own key. A resource that asks too often for
-- one player is refused (each play is a broadcast to everyone near).
msix.on("online.social.play", function(e, info)
  if type(e) ~= "table" or type(e.session) ~= "string" then return end
  local ref = type(e.ref) == "string" and e.ref:sub(1, 64) or type(e.ref) == "number" and e.ref == e.ref and math.abs(e.ref) < math.huge and e.ref or nil
  local by = {owner = info.source, ref = ref, ms = tonumber(e.seconds) and math.floor(clamp(e.seconds, 1, 3600, 1) * 1000) or nil}
  local t, ok, why = now(), false, "too-fast"
  if t - (requested[e.session] or -math.huge) >= 500 then
    ok, why = pcall(start, e.session, e.emote, by)
    if ok then requested[e.session] = t end
  end
  if not ok then
    why = tostring(why):match("^([a-z][a-z%-]*):") or why == "too-fast" and why or "failed"
    report({owner = by.owner, ref = ref, id = type(e.emote) == "string" and e.emote:sub(1, 23) or ""}, e.session, "refused", why)
  end
end)
msix.on("online.social.stop", function(e, info)
  local p = type(e) == "table" and type(e.session) == "string" and playing[e.session]
  if p and p.owner == info.source then finish(e.session, "stopped") end
end)

-- For other resources: the emote a session plays ({id, serial}), or nil. Read-only.
msix.exports.define("emote_of", function(session)
  local p = type(session) == "string" and playing[session]
  return p and {id = p.id, serial = p.serial} or nil
end)
