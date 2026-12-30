-- Example resource: a barber shop (C011). Charges the character's cash for each change.
--
--   haircut <session> <item>                 a hairstyle (catalogue items of the hair slot)
--   hair-color <session> <colour> [highlight]  palette indexes (see msix.appearance.model)
--   beard <session> <item|none>              models without a beard slot are refused (unsupported)

local cfg = msix.config
local scale = cfg.price_scale or 100

local function character(session)
  local id = msix.resources.call("gameplay.characters", "character_of", session)
  if not id then error("no-character: the session has no active character", 0) end
  return id
end

-- Takes the price (nothing for a free change), applies the patch, refunds if the patch is
-- refused. No request key: a refused and refunded change must not make a later one free.
local function paid_change(id, units, what, patch)
  local before = msix.appearance.get({character_id = id})
  local price = units * scale
  if price > 0 then
    msix.economy.take({character_id = id, currency = cfg.currency, kind = cfg.account_kind, amount = price, reason = "barber:" .. what})
  end
  local ok, rec = pcall(msix.appearance.update, {character_id = id, expected_revision = before.revision, patch = patch})
  if not ok then
    if price > 0 then
      msix.economy.grant({character_id = id, currency = cfg.currency, kind = cfg.account_kind, amount = price, reason = "barber refund:" .. what})
    end
    error(rec, 0)
  end
  return string.format("%s done for %d.%02d (revision %d)", what, price // 100, price % 100, rec.revision)
end

msix.commands.register("haircut", "haircut <session> <item>", function(args)
  local id, item_id = character(args[1]), args[2]
  if not item_id then error("invalid: haircut <item>", 0) end
  local item = msix.appearance.item({item_id = item_id})
  if item.slot ~= cfg.haircut_slot then error("invalid: " .. item_id .. " is not a hairstyle", 0) end
  return paid_change(id, item.price or 0, "haircut " .. item_id, {items = {[cfg.haircut_slot] = item_id}})
end)

msix.commands.register("hair-color", "hair-color <session> <colour> [highlight]", function(args)
  local id = character(args[1])
  local colour, highlight = math.tointeger(tonumber(args[2] or "")), math.tointeger(tonumber(args[3] or ""))
  if colour == nil then error("invalid: hair-color <colour index> [highlight index]", 0) end
  local params = {[cfg.hair_color_parameter] = colour}
  if highlight ~= nil then params[cfg.highlight_parameter] = highlight end
  return paid_change(id, cfg.color_price or 0, "hair colour", {parameters = params})
end)

msix.commands.register("beard", "beard <session> <item|none>", function(args)
  local id, item_id = character(args[1]), args[2]
  if not item_id then error("invalid: beard <item|none>", 0) end
  if item_id == "none" then return paid_change(id, 0, "shave", {items = {[cfg.beard_slot] = false}}) end
  local item = msix.appearance.item({item_id = item_id})
  return paid_change(id, item.price or 0, "beard " .. item_id, {items = {[cfg.beard_slot] = item_id}})
end)
