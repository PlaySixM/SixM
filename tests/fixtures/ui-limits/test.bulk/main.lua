-- Test-only resource (tests/ui-limits.ps1), never shipped with the server data.

-- 40 items whose labels are 63 bytes (20 three-byte characters, a space and two digits: an item label
-- may be at most 64 bytes) with a category longer than the server sends (40 bytes; pages get 32).
for i = 1, 40 do
  msix.inventory.define_item({
    id = string.format("bulk_%02d", i),
    label = string.rep("€", 20) .. string.format(" %02d", i),
    metadata = {category = string.rep("c", 40), usable = true},
  })
end

local function character(session)
  local id = msix.resources.call("gameplay.characters", "character_of", session)
  if not id then error("not-found: no character for session " .. tostring(session), 0) end
  return id
end

-- One of each of the first <count> items, each in its own slot.
msix.commands.register("bulk-items", "bulk-items <session> <count>", function(args)
  local id = character(args[1])
  local n = math.tointeger(tonumber(args[2])) or 0
  local first = math.tointeger(tonumber(args[3])) or 1
  for i = first, first + n - 1 do
    msix.inventory.add({character_id = id, def_id = string.format("bulk_%02d", i), quantity = 1})
  end
  return n
end)

-- A result larger than one protocol record (4096 bytes).
msix.commands.register("bulk-big", "bulk-big <session>", function()
  return string.rep("x", 5000)
end)
