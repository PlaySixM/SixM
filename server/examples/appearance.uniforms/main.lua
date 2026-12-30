-- Example resource: police uniforms restricted to authorised officers (C011).
--
--   uniform <session> on    an officer's civilian clothes are saved, the uniform is put on
--   uniform <session> off   the civilian clothes come back and the entitlement is withdrawn
--
-- The uniform items carry "requires": ["police"] in the catalogue, so no other resource can put
-- them on a character without the entitlement either. Who is an officer is this server's rule
-- (here a list of names in config.toml; a real server would ask its job resource).

local cfg = msix.config
local officers = {}
for _, n in ipairs(cfg.officers or {}) do officers[n] = true end
local civilian = "civilian (before duty)"

local function character(session)
  local id = msix.resources.call("gameplay.characters", "character_of", session)
  if not id then error("no-character: the session has no active character", 0) end
  return id
end

local function on_duty(id)
  for _, tag in ipairs(msix.appearance.entitlements({character_id = id})) do
    if tag == cfg.entitlement then return true end
  end
  return false
end

msix.commands.register("uniform", "uniform <session> on|off", function(args)
  local id, mode = character(args[1]), args[2]
  if mode == "on" then
    local me = msix.characters.get({character_id = id})
    if not officers[me.name] then error("restricted: only authorised officers may wear the uniform", 0) end
    -- A second "on" would save the uniform as the civilian outfit.
    if on_duty(id) then error("invalid: already on duty", 0) end
    msix.appearance.outfits.save_current({character_id = id, name = civilian})
    msix.appearance.grant({character_id = id, tag = cfg.entitlement})
    -- Wearing an outfit document replaces every outfit slot: nothing civilian stays on top.
    local model = msix.appearance.get({character_id = id}).appearance.model
    local ok, rec = pcall(msix.appearance.outfits.wear, {character_id = id, outfit = {schema = 2, model = model, preset = cfg.preset}})
    if not ok then
      pcall(msix.appearance.revoke, {character_id = id, tag = cfg.entitlement})
      error(rec, 0)
    end
    return "on duty (revision " .. rec.revision .. ")"
  elseif mode == "off" then
    if not on_duty(id) then error("invalid: not on duty", 0) end
    local rec = msix.appearance.outfits.apply({character_id = id, name = civilian})
    msix.appearance.revoke({character_id = id, tag = cfg.entitlement})
    return "off duty (revision " .. rec.revision .. ")"
  end
  error("invalid: uniform on|off", 0)
end)
