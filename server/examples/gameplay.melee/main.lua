-- A command is a request to attempt one swing. The resource chooses the source,
-- tests reach against authoritative positions, and owns damage and cooldown.
local recovery = {}
local function character(session)
  return msix.resources.call("gameplay.characters", "character_of", session)
end
msix.commands.register("strike", "strike <session> <visible entity>", function(args)
  if #args ~= 2 then error("usage: strike <visible entity>", 0) end
  local session, target = args[1], args[2]
  local attacker = character(session)
  local origin = msix.world.player_pose({session = session})
  if not attacker or not origin or recovery[attacker] or msix.players.vitals({character_id = attacker}).state ~= "alive" then
    error("swing unavailable", 0)
  end
  recovery[attacker] = true
  msix.timer.after(900, function() recovery[attacker] = nil end)
  local h = math.rad(origin.heading)
  for _, peer in ipairs(msix.world.visible_players({session = session}) or {}) do
    if peer.entity == target then
      local dx, dy, dz = peer.x - origin.x, peer.y - origin.y, peer.z - origin.z
      local flat = dx*dx + dy*dy
      if flat + dz*dz <= 2.25*2.25 and dx*math.sin(h) + dy*math.cos(h) >= 0.5*math.sqrt(flat) then
        local victim = character(peer.session)
        if victim and victim ~= attacker and msix.players.vitals({character_id = victim}).state == "alive" then
          msix.players.damage({character_id = victim, amount = 10, cause = "melee", source = attacker})
          return "strike landed"
        end
      end
      break
    end
  end
  return "swing missed"
end)
