-- Example resource: a wardrobe (C011). Outfits are stored per character by the server.
--
--   outfits <session>                the character's saved outfits
--   outfit-save <session> <name>     saves what the character wears (outfit slots only: hair,
--                                    tattoos and the body stay as they are)
--   outfit-wear <session> <name>     puts a saved outfit on (restricted items are checked again)
--   outfit-delete <session> <name>

local function character(session)
  local id = msix.resources.call("gameplay.characters", "character_of", session)
  if not id then error("no-character: the session has no active character", 0) end
  return id
end

local function name_of(args)
  local name = table.concat(args, " ", 2)
  if name == "" then error("invalid: an outfit name is required", 0) end
  return name
end

msix.commands.register("outfits", "outfits <session>", function(args)
  local names = {}
  for _, o in ipairs(msix.characters.outfits.list({character_id = character(args[1])})) do names[#names + 1] = o.name end
  return #names == 0 and "no saved outfits" or table.concat(names, ", ")
end)

msix.commands.register("outfit-save", "outfit-save <session> <name>", function(args)
  local name = name_of(args)
  msix.appearance.outfits.save_current({character_id = character(args[1]), name = name})
  return "saved " .. name
end)

msix.commands.register("outfit-wear", "outfit-wear <session> <name>", function(args)
  local name = name_of(args)
  local rec = msix.appearance.outfits.apply({character_id = character(args[1]), name = name})
  return "wearing " .. name .. " (revision " .. rec.revision .. ")"
end)

msix.commands.register("outfit-delete", "outfit-delete <session> <name>", function(args)
  local name = name_of(args)
  msix.characters.outfits.delete({character_id = character(args[1]), name = name})
  return "deleted " .. name
end)
