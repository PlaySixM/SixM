-- Example resource: a clothing store (C011). Replaceable: prices, stock and rules are this
-- resource's own; the catalogue only says what the runtime can show.
--
--   clothes <session> <slot>                 what fits the character in that slot, with prices
--   buy-clothes <session> <item> [variant]   pays from the character's cash, then puts it on
--
-- The catalogue decides availability (model, slot, entitlements: items with "requires" show
-- allowed = false). This store adds a server-specific rule: tags in banned_tags are never sold.

local cfg = msix.config
local scale = cfg.price_scale or 100
local sold = {}
for _, s in ipairs(cfg.slots or {}) do sold[s] = true end
local banned = {}
for _, t in ipairs(cfg.banned_tags or {}) do banned[t] = true end

local function character(session)
  local id = msix.resources.call("gameplay.characters", "character_of", session)
  if not id then error("no-character: the session has no active character", 0) end
  return id
end

local function for_sale(item)
  if not sold[item.slot] or item.price == nil then return false end
  for _, t in ipairs(item.tags) do
    if banned[t] then return false end
  end
  return true
end

local function money(units) return string.format("%d.%02d", units // 100, units % 100) end

msix.commands.register("clothes", "clothes <session> <slot>", function(args)
  local id, slot = character(args[1]), args[2]
  if not slot or not sold[slot] then error("invalid: clothes <slot> (this store sells " .. table.concat(cfg.slots, ", ") .. ")", 0) end
  local model = msix.appearance.get({character_id = id}).appearance.model
  local lines, offset = {}, 0
  repeat
    local page = msix.appearance.items({model = model, slot = slot, character_id = id, offset = offset, limit = 100})
    for _, item in ipairs(page.items) do
      if for_sale(item) and item.allowed then
        local variants = #item.variants > 0 and (" [" .. table.concat(item.variants, "/") .. "]") or ""
        lines[#lines + 1] = item.id .. " " .. money(item.price * scale) .. variants
      end
    end
    offset = offset + #page.items
  until offset >= page.total
  return #lines == 0 and "nothing for you in " .. slot or table.concat(lines, "; ")
end)

msix.commands.register("buy-clothes", "buy-clothes <session> <item> [variant]", function(args)
  local session, item_id, variant = args[1], args[2], args[3]
  if not item_id then error("invalid: buy-clothes <item> [variant]", 0) end
  local id = character(session)
  local item = msix.appearance.item({item_id = item_id})
  if not for_sale(item) then error("unavailable: this store does not sell " .. item_id, 0) end
  if not msix.appearance.may_wear({character_id = id, item_id = item_id}) then
    error("restricted: " .. item_id .. " is not for you", 0)
  end
  local before = msix.appearance.get({character_id = id})
  local price = item.price * scale
  local choice = variant and {item = item_id, variant = variant} or item_id
  -- A slot that takes several items (jewellery) keeps what is already worn there.
  local max_items = 1
  for _, s in ipairs(msix.appearance.model({model = before.appearance.model}).slots) do
    if s.id == item.slot then max_items = s.max_items end
  end
  local slot_value = choice
  if max_items > 1 then
    slot_value = {}
    for _, w in ipairs((before.resolved.items or {})[item.slot] or {}) do
      if w.item == item_id then error("invalid: already wearing " .. item_id, 0) end
      slot_value[#slot_value + 1] = w
    end
    slot_value[#slot_value + 1] = choice
  end
  -- Pay first; if the item cannot be put on (another model, a clash, a full slot, a change
  -- meanwhile), refund. No request key: a refused and refunded purchase must not make a later
  -- one free.
  if price > 0 then
    msix.economy.take({character_id = id, currency = cfg.currency, kind = cfg.account_kind, amount = price, reason = "clothing:" .. item_id})
  end
  local ok, rec = pcall(msix.appearance.update, {character_id = id, expected_revision = before.revision,
                                                 patch = {items = {[item.slot] = slot_value}}})
  if not ok then
    if price > 0 then
      msix.economy.grant({character_id = id, currency = cfg.currency, kind = cfg.account_kind, amount = price, reason = "clothing refund:" .. item_id})
    end
    error(rec, 0)
  end
  return "bought " .. item_id .. " for " .. money(price) .. " (revision " .. rec.revision .. ")"
end)
