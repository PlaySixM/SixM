-- Example resource: a vehicle dealership (C013). Replace or extend it freely.
--
--   dealership <session>          models on sale with their prices
--   buy-vehicle <session> <model> buys one: charges the bank account, then registers the
--                                 vehicle to the character with a fresh plate. If the
--                                 registration is refused (restricted model, owner limit),
--                                 the money is given back.
-- Take the car out with any garage resource (gameplay.garage "car").

local cfg = msix.config

local function character(session)
  local id = msix.resources.call("gameplay.characters", "character_of", session)
  if not id then error("no-character: the session has no active character", 0) end
  return id
end

local function plate()
  local letters = "ABCDEFGHJKLMNPRSTUVWXYZ"
  local s = ""
  for _ = 1, 3 do local i = math.random(#letters); s = s .. letters:sub(i, i) end
  return s .. " " .. string.format("%04d", math.random(0, 9999))
end

msix.commands.register("dealership", "dealership <session>", function(args)
  local models = msix.vehicles.models()
  local lines = {}
  for model, price in pairs(cfg.prices or {}) do
    local m = models[model]
    if m then lines[#lines + 1] = string.format("%s %s %.2f%s", model, m.label, price / 100, m.restricted and " (restricted)" or "") end
  end
  table.sort(lines)
  return #lines == 0 and "nothing on sale" or table.concat(lines, "; ")
end)

msix.commands.register("buy-vehicle", "buy-vehicle <session> <model>", function(args)
  local model = args[2]
  local price = cfg.prices and cfg.prices[model]
  if not model or not price then error("not-found: that model is not on sale", 0) end
  local id = character(args[1])
  if not msix.vehicles.may_drive({character_id = id, model = model}) then
    error("restricted: you may not own a " .. model, 0)
  end
  msix.economy.take({character_id = id, currency = cfg.currency, kind = cfg.account_kind, amount = price, reason = "vehicle:" .. model})
  -- Retry a taken plate; any other refusal refunds the purchase.
  local ok, v
  for _ = 1, 5 do
    ok, v = pcall(msix.vehicles.register, {character_id = id, model = model, plate = plate()})
    if ok or not tostring(v):find("name%-taken") then break end
  end
  if not ok then
    msix.economy.grant({character_id = id, currency = cfg.currency, kind = cfg.account_kind, amount = price, reason = "vehicle refund:" .. model})
    error(v, 0)
  end
  return string.format("bought %s plate %s", model, v.plate)
end)
