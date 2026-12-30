-- Reference resource: server content (docs/developers/STREAM_CONTENT.md).
--   horn <session>   plays the horn for the players near that player (40 m), or for that player alone
-- The texture dictionary example_stream_signs and the model example_stream_crate reach every player who agreed to
-- download them; scripts on the game side request them by name like any dictionary or model.

msix.commands.register("horn", "horn <session>", function(args)
  local session = args[1]
  if not session then return "usage: horn <session>" end
  local pose = msix.world.player_pose({session = session})
  if pose then
    local id = msix.sound.play({name = "sounds/horn", to = "near", at = {x = pose.x, y = pose.y, z = pose.z}, range = 40})
    return "horn " .. tostring(id)
  end
  return "horn " .. tostring(msix.sound.play({name = "sounds/horn", to = session}))
end)
