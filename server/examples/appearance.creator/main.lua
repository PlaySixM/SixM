-- Example resource: a character creator and look editor (C011). Replaceable: a server can
-- disable it and build its own creator on the same msix.appearance functions.
--
--   look-new <session> <model>              starts a draft for a new character
--   look-edit <session>                     starts editing the active character
--   look-set <session> <parameter> <value>  e.g. look-set face.jaw_width 0.3, look-set hair.color 4
--   look-wear <session> <slot> <item|none> [variant]
--   look-preset <session> <preset|none>
--   look-trait <session> <trait> <value>    roleplay values (age, nationality...), never drawn
--   look-view <session> <camera> [heading]  only the views the model's runtime offers
--   look-save <session> [name...]           a draft: creates the character (name required) and
--                                           plays it; an edit: stores the new appearance
--   look-cancel <session>                   the stored appearance is shown again
--
-- The preview is shown only to the player who edits it (notice appearance.preview). Nothing is
-- stored until look-save, and the server validates everything again then.

local cfg = msix.config
local allowed = {}
for _, m in ipairs(cfg.models or {}) do allowed[m] = true end

local function preview(session)
  local p = msix.appearance.preview.get({owner = session})
  if not p then error("not-found: no look is being edited (look-new or look-edit first)", 0) end
  return p
end

local function value_of(text)
  if text == "true" then return true end
  if text == "false" then return false end
  local n = tonumber(text)
  if n == nil then return text end
  return math.tointeger(n) or n
end

msix.commands.register("look-new", "look-new <session> <model>", function(args)
  local session, model = args[1], args[2]
  if not model then error("invalid: look-new <model>", 0) end
  if next(allowed) and not allowed[model] then error("unsupported: model '" .. model .. "' is not offered on this server", 0) end
  local p = msix.appearance.preview.begin({owner = session, base = model})
  return "editing a new " .. p.appearance.model .. " (" .. p.preview_id .. ")"
end)

msix.commands.register("look-edit", "look-edit <session>", function(args)
  local id = msix.resources.call("gameplay.characters", "character_of", args[1])
  if not id then error("no-character: the session has no active character", 0) end
  local p = msix.appearance.preview.begin({owner = args[1], character_id = id})
  return "editing revision " .. p.base_revision
end)

msix.commands.register("look-set", "look-set <session> <parameter> <value>", function(args)
  local p = preview(args[1])
  if not args[2] or not args[3] then error("invalid: look-set <parameter> <value>", 0) end
  p = msix.appearance.preview.update({preview_id = p.preview_id, patch = {parameters = {[args[2]] = value_of(args[3])}}})
  return args[2] .. " = " .. tostring(p.resolved.parameters[args[2]])
end)

msix.commands.register("look-wear", "look-wear <session> <slot> <item|none> [variant]", function(args)
  local p = preview(args[1])
  local slot, item, variant = args[2], args[3], args[4]
  if not slot or not item then error("invalid: look-wear <slot> <item|none> [variant]", 0) end
  local choice = false
  if item ~= "none" then choice = variant and {item = item, variant = variant} or item end
  msix.appearance.preview.update({preview_id = p.preview_id, patch = {items = {[slot] = choice}}})
  return slot .. ": " .. item
end)

msix.commands.register("look-preset", "look-preset <session> <preset|none>", function(args)
  local p = preview(args[1])
  if not args[2] then error("invalid: look-preset <preset|none>", 0) end
  msix.appearance.preview.update({preview_id = p.preview_id, patch = {preset = args[2] ~= "none" and args[2] or false}})
  return "preset: " .. args[2]
end)

msix.commands.register("look-trait", "look-trait <session> <trait> <value>", function(args)
  local p = preview(args[1])
  if not args[2] or not args[3] then error("invalid: look-trait <trait> <value>", 0) end
  msix.appearance.preview.update({preview_id = p.preview_id, patch = {traits = {[args[2]] = value_of(table.concat(args, " ", 3))}}})
  return args[2] .. " set"
end)

msix.commands.register("look-view", "look-view <session> <camera> [heading]", function(args)
  local p = preview(args[1])
  msix.appearance.preview.view({preview_id = p.preview_id, camera = args[2], heading = args[3] and tonumber(args[3]) or nil})
  return "camera: " .. tostring(args[2])
end)

msix.commands.register("look-save", "look-save <session> [name...]", function(args)
  local session = args[1]
  local p = preview(session)
  if p.character_id == "" then
    local name = table.concat(args, " ", 2)
    if name == "" then error("invalid: look-save <name> (the new character's name)", 0) end
    -- The account may hold several characters on this server (gameplay.toml max_characters).
    local snapshot = msix.session.create_character({session = session, name = name, appearance = p.appearance})
    -- Switching characters already ended the draft (owner-left) when one was active; end it otherwise.
    pcall(msix.appearance.preview.cancel, {preview_id = p.preview_id})
    return "created " .. name .. " (" .. snapshot.character.character_id .. ")"
  end
  local rec = msix.appearance.preview.commit({preview_id = p.preview_id})
  return "saved revision " .. rec.revision
end)

msix.commands.register("look-cancel", "look-cancel <session>", function(args)
  msix.appearance.preview.cancel({preview_id = preview(args[1]).preview_id})
  return "cancelled"
end)
