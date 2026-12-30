-- online.property: SixM Online's homes for sale, and the Homes page that sells them (ui/homes, opened with chat /homes).
--   * Listings: every apartment of online.homes as a card (type, name, area, price, a drawing), filtered by type and
--     availability and sorted; My homes: the homes you own and the one you live in; each home's page: its description,
--     what it has (inside, garage, access), and Buy, Sell, Set as Home and Show on Map.
--   * players sell homes to each other: market.lua (listings, offers, the sale's steps); the page is online.city's.
--   * at the place: places.lua (press E at a home's door, or on the player a home is sold to).
--   * money: the price is taken from your cash (msix.economy.take, request key "property:<character>:<home>:<n>") before
--     online.homes records the home as yours; if that fails the price is paid back with the same key. A sale back to the
--     server writes down what it owes, takes the home (online.homes revoke) and pays (resale_percent of what you paid). A purchase or payout a crash
--     interrupted is finished the next time the character plays (store "pending:<character>").
--   * notices over the game (ui/homes-hud): the purchase ("Home purchased"), the sale, coming home, the garage.
--   * online.homes keeps who owns what, the doors, insides, guests and the garage entry; this resource never places
--     anyone and keeps no ownership of its own.
--
-- UI methods (served by commands, msix.ui.call() gives the caller):
--   online.property.overview {}                    -> {cash, cash_text, bank, cash_only, homes, current, types, toasts, at?}
--       at: the home whose page to show first (its door was asked about, or the player stands at it)
--   online.property.listings {page?, type?, show?, sort?} -> {items, page, pages, total}
--   online.property.mine {page?}                   -> {items, page, pages, total}
--   online.property.detail {id}                    -> one home's page
--   online.property.buy {id, key?}  .sell {id, key?}  .pin {id}  .route {id}
--       key (the phone's request serial, optional, <= 64 of [A-Za-z0-9-_.:]): the same key again gives the first answer
--       and moves no money twice. Without a key nothing changes.
--   online.property.phone {}                       -> the phone's SixM Realty site (fixed slots, no free text):
--       {enabled, browse, cash, bank, cash_only, homes = {{id, price, available, owned, current, for_sale, sale_price, garage_slots, interior_type}}}
--   online.property.settings {spawn_at_home?, spawn_inside?, toasts?} -> the settings
--   online.property.open {}                        -> the game's F8 > Online > Homes: opens this page on the caller's game
-- UI events to the player: online.property.toast {kind, kicker, title, text, delta?}, online.property.changed {cash, bank}
-- Chat: /homes opens the page (the game's client opens the server's page on online.page.open).
local cfg = msix.config
local CURRENCY = type(cfg.currency) == "string" and cfg.currency or "USD"
local function clamp(v, lo, hi, d)
  v = tonumber(v)
  if not v or v ~= v then return d end
  return math.max(lo, math.min(hi, v))
end
local RESALE = math.floor(clamp(cfg.resale_percent, 0, 100, 60))
local MAX_OWNED = math.floor(clamp(cfg.max_owned, 1, 32, 6))
local PER_PAGE = math.floor(clamp(cfg.cards_per_page, 1, 12, 6))
local COOLDOWN = math.floor(clamp(cfg.action_cooldown_ms, 0, 60000, 2000))
local GARAGE_SLOTS = math.floor(clamp(cfg.phone_garage_slots, 0, 64, 4))
local KEY_TTL = 30 * 24 * 3600  -- a phone request's answer is kept this long (seconds)
local PAGE = "homes"
local NEAR_M = 6  -- standing this near a home's front door is being at it
local market            -- market.lua, required below
local places            -- places.lua, required below
local look_at = {}      -- character -> the home its page shows first (View home at a door)
local city_here = false -- online.city (the City page) runs on this server
local furniture_moves = false  -- an online.furniture that hands a sold home's pieces to the buyer (1.1) runs here
local array = msix.json and msix.json.array or function(t) return t or {} end

-- ---- the listings: online.homes' apartments with this file's words and drawings -----------------------------------------
local words = {}
for _, l in ipairs(type(cfg.listings) == "table" and cfg.listings or {}) do
  if type(l) == "table" and type(l.home) == "string" then
    words[l.home] = {type = type(l.type) == "string" and l.type:sub(1, 32) or nil,
                     image = type(l.image) == "string" and l.image:match("^img/[%w%-_]+%.[%w]+$") and l.image or nil,
                     blurb = type(l.blurb) == "string" and l.blurb:sub(1, 280) or ""}
  end
end
-- What online.homes refused with, "code: sentence": the server wraps a failed export's error ("main.lua:55: export 'pin' of
-- online.homes failed: busy: ..." and a traceback).
local function plain(err)
  local text = tostring(err)
  text = text:match("export '[%w_]+' of [%w%.%-_]+ failed: (.*)$") or text
  return (text:gsub("\n%s*stack traceback:.*$", ""))
end
local function homes_call(name, ...)
  local r = table.pack(pcall(msix.resources.call, "online.homes", name, ...))
  if not r[1] then error(plain(r[2]), 0) end
  return table.unpack(r, 2, r.n)
end
local function catalogue()
  local list = homes_call("catalogue") or {}
  for n, h in ipairs(list) do
    local w = words[h.id] or {}
    h.order = n
    h.type = w.type or (h.tier ~= "" and h.tier or "Home")
    h.image = w.image or "img/apartment.svg"
    h.blurb = w.blurb or ""
  end
  return list
end
local function find(list, id)
  for _, h in ipairs(list) do if h.id == id then return h end end
end

local function dollars(n)
  local s = tostring(math.floor(math.abs(n)))
  local out = s:reverse():gsub("(%d%d%d)", "%1,"):reverse():gsub("^,", "")
  return (n < 0 and "-$" or "$") .. out
end
local function cash_of(id, kind)
  local ok, a = pcall(msix.economy.balance, {character_id = id, currency = CURRENCY, kind = kind or "cash"})
  return ok and type(a) == "table" and math.floor((tonumber(a.balance) or 0) / 100) or 0
end
-- payment = "cash_then_bank" (default, 12-17): the price comes out of cash first and the rest from the bank, the way a
-- GTA Online purchase does; "cash": cash only.
local FROM_BANK = (cfg.payment or "cash_then_bank") ~= "cash"
local function funds_of(id) return cash_of(id) + (FROM_BANK and cash_of(id, "bank") or 0) end

-- What a character holds (online.homes holdings) as a set: owned[id] = {paid, kept}.
local free_home = {}  -- character -> their free home, or false
local function holdings(id)
  local h = homes_call("holdings", id) or {}
  local owned = {}
  h.count = 0
  for _, e in ipairs(h.owned or {}) do owned[e.id] = e; h.count = h.count + 1 end
  h.set = owned
  -- The free home they live in, or lived in before they bought one: theirs to move back into, with nothing to sell.
  local free = h.current and not owned[h.current] and h.current or nil
  if free_home[id] == nil then free_home[id] = msix.store.get("free:" .. id) or false end
  if free and free ~= free_home[id] then free_home[id] = free; msix.store.set("free:" .. id, free) end
  h.free = free or free_home[id] or nil
  if h.free and not owned[h.free] then
    local f = find(catalogue(), h.free)
    if free or f and f.offered and f.price == 0 then h.count = h.count + 1 else h.free = nil end
  end
  return h
end
local function state_of(h, hold)
  if hold.set[h.id] then return "owned" end
  if not h.offered then return "closed" end
  if h.price == 0 then return "free" end
  return "for_sale"
end
local STATE_TEXT = {owned = "Owned", closed = "Not open yet", free = "Free", for_sale = ""}
local function card(h, hold)
  local st = state_of(h, hold)
  local current = hold.current == h.id
  return {id = h.id, name = h.name, type = h.type, area = h.area, image = h.image, price = h.price,
          price_text = st == "for_sale" and dollars(h.price) or (current and "Your home" or STATE_TEXT[st]),
          state = st, current = current}
end

-- ---- pages of cards ----------------------------------------------------------------------------------------------------
local function paged(list, page)
  local pages = math.max(1, math.ceil(#list / PER_PAGE))
  page = math.floor(clamp(page, 1, pages, 1))
  local items = array()
  for n = (page - 1) * PER_PAGE + 1, math.min(#list, page * PER_PAGE) do items[#items + 1] = list[n] end
  return {items = items, page = page, pages = pages, total = #list}
end
local SORTS = {catalogue = true, price_up = true, price_down = true}
local SHOWS = {all = true, for_sale = true, free = true, owned = true}
local function listings(call)
  local p = call.params
  local hold = holdings(call.character_id)
  local sort = SORTS[p.sort] and p.sort or "catalogue"
  local show = SHOWS[p.show] and p.show or "all"
  local kind = type(p.type) == "string" and p.type ~= "" and p.type or nil
  local list = {}
  for _, h in ipairs(catalogue()) do
    local c = card(h, hold)
    c.order = h.order
    local keep = (not kind or h.type == kind) and (show == "all" or c.state == show)
    if keep then list[#list + 1] = c end
  end
  table.sort(list, function(a, b)
    -- Homes that are not open yet go last, whatever the order.
    if (a.state == "closed") ~= (b.state == "closed") then return b.state == "closed" end
    if sort == "price_up" and a.price ~= b.price then return a.price < b.price end
    if sort == "price_down" and a.price ~= b.price then return a.price > b.price end
    return a.order < b.order
  end)
  for _, c in ipairs(list) do c.order = nil end
  return paged(list, p.page)
end
-- My homes: the homes you own (priced), with the one you live in first even when it is free.
local function mine(call)
  local hold = holdings(call.character_id)
  local list = {}
  for _, h in ipairs(catalogue()) do
    if hold.set[h.id] or hold.free == h.id then list[#list + 1] = card(h, hold) end
  end
  table.sort(list, function(a, b) if a.current ~= b.current then return a.current end return a.name < b.name end)
  return paged(list, call.params.page)
end

local function overview(call)
  local hold = holdings(call.character_id)
  local types, seen = array(), {}
  for _, h in ipairs(catalogue()) do
    if not seen[h.type] then seen[h.type] = true; types[#types + 1] = h.type end
  end
  local cash = cash_of(call.character_id)
  local pref = msix.store.get("prefs:" .. call.character_id)
  local at = look_at[call.character_id]
  look_at[call.character_id] = nil
  if not at then
    local ok, steps = pcall(homes_call, "doorsteps", NEAR_M, call.character_id)
    at = ok and type(steps) == "table" and steps[1] and steps[1].home or nil
  end
  return {at = at, cash = cash, cash_text = dollars(cash), bank = cash_of(call.character_id, "bank"), cash_only = not FROM_BANK, homes = hold.count, current = hold.current, types = types,
          toasts = not (type(pref) == "table" and pref.toasts == false)}
end

-- One home's page.
local function detail_of(id, h, hold)
  local c = card(h, hold)
  local owned = hold.set[h.id]
  local stats = array()
  local function row(label, value) stats[#stats + 1] = {label = label, value = value} end
  row("Type", h.type)
  row("Inside", h.enterable and (h.interior or "Yes") or (h.interior and "Not open yet" or "None"))
  row("Garage", h.garage and "Drive-in garage" or (h.parking and "Parking space" or "Street parking"))
  row("Access", (owned or h.price == 0) and (h.enterable and "Unlocked" or "Door only") or "Locked")
  if owned then
    row("You paid", dollars(owned.paid))
    row("Sells for", dollars(math.floor(owned.paid * RESALE / 100)))
  elseif h.price > 0 then
    row("Price", dollars(h.price))
  end
  local hint
  if c.state == "closed" then
    hint = "This home opens once its door has been checked in game."
  elseif owned or h.price == 0 then
    hint = h.enterable and (h.garage and "Go in at the front door, or drive your car up to the garage." or "Go in at the front door.") .. " Furnish it inside: /furnish."
           or "You start at its door. The inside is not open yet."
    if owned and h.price > 0 and h.offered and market.enabled and city_here then hint = hint .. " Sell it to a player: /city homes." end
  else
    hint = "The city buys it back for " .. RESALE .. "% of the price."
  end
  local inside = hold.inside == h.id
  return {id = h.id, name = h.name, type = h.type, area = h.area, image = h.image, blurb = h.blurb, price = h.price,
          price_text = c.price_text, state = c.state, current = c.current, stats = stats, hint = hint,
          actions = {buy = c.state == "for_sale", move_in = c.state == "free" and not c.current,
                     pin = c.state == "owned" and not c.current and h.offered,
                     sell = c.state == "owned" and not inside, sell_price = owned and math.floor(owned.paid * RESALE / 100) or 0,
                     route = true}}
end
local function home_param(call)
  local id = call.params.id
  if type(id) ~= "string" or #id > 64 then error("invalid: name a home", 0) end
  local h = find(catalogue(), id)
  if not h then error("not-found: no such home", 0) end
  return h
end
local function detail(call)
  local h = home_param(call)
  return detail_of(call.character_id, h, holdings(call.character_id))
end

-- ---- notices over the game (ui/homes-hud) ------------------------------------------------------------------------------
local session_of = {}  -- character -> session
local function toasts_on(id)
  local pref = msix.store.get("prefs:" .. id)
  return not (type(pref) == "table" and pref.toasts == false)
end
local function notify(session, text) pcall(msix.ui.send, {session = session, name = "online.notify", data = {text = text}}) end
local function toast(id, data, always)
  local s = session_of[id]
  if not s or (not always and not toasts_on(id)) then return end
  if data.delta then notify(s, (data.delta > 0 and "+" or "") .. dollars(data.delta) .. "  " .. data.title) end  -- with the game's other cash lines
  pcall(msix.ui.emit, {to = s, name = "online.property.toast", data = data})
end
-- The homes you can buy, and the others you own, on the whole map (0.2.47; the one you live in is online.homes' own blip).
-- A game before 0.2.47 does not know "home_sale" and leaves it out.
local map_shown = {}  -- session -> what its map shows
local function show_map(id)
  local s = session_of[id]
  if not s or cfg.map_blips == false then return end
  local ok, err = pcall(function()
    local held = homes_call("holdings", id) or {}  -- not holdings(): that writes, and this runs at every login
    local owned, list, ids = {}, array(), {}
    for _, e in ipairs(held.owned or {}) do owned[e.id] = true end
    for _, h in ipairs(homes_call("catalogue") or {}) do
      local kind = h.offered and h.price > 0 and (not owned[h.id] and "home_sale" or held.current ~= h.id and "home") or nil
      if kind and type(h.x) == "number" then
        list[#list + 1] = {id = h.id, kind = kind, x = h.x, y = h.y, z = h.z}
        ids[#ids + 1] = h.id .. "=" .. kind
      end
    end
    local shown = table.concat(ids, ",")
    if shown == (map_shown[s] or "") then return end
    map_shown[s] = shown
    pcall(msix.ui.send, {session = s, name = "online.blips", data = {layer = "homes_sale", blips = list}})
  end)
  if not ok then msix.log.warn("property: the map's homes for", id, "were not sent:", tostring(err)) end
end
local function changed(id)
  local s = session_of[id]
  show_map(id)
  if s then pcall(msix.ui.emit, {to = s, name = "online.property.changed", data = {cash = cash_of(id), bank = cash_of(id, "bank")}}) end
end

-- ---- buying and selling -------------------------------------------------------------------------------------------------
local last_action = {}
local PENDING = "pending:"
-- Characters with a pending record to look at again: a call that was cut off (its time limit) or an economy that said no. Noted
-- before the money moves; the timer below finishes it (finish_pending), as a login does.
local unfinished = {}  -- character id -> when
local function gate(id)
  if market and market.busy(id) then error("busy: a home sale is being finished. Try again in a moment", 0) end
  -- A second request must never overwrite a failed refund or payout before recovery.
  if type(msix.store.get(PENDING .. id)) == "table" then
    error("busy: a previous property payment is still being made. Try again in a moment.", 0)
  end
  local t = msix.time.now_ms()
  if last_action[id] and t - last_action[id] < COOLDOWN then error("too_fast: wait a moment", 0) end
  last_action[id] = t
end
-- Finishes a purchase: takes the price (a replay with the same key takes nothing twice), records the home and makes it
-- the character's home. On failure after the price was taken, pays it back with the key's refund.
-- The split (p.cash from cash, p.bank from the bank) is decided once when the purchase starts and kept with it, so a
-- replay after a restart takes the same amounts with the same keys. A record from before the split is all cash.
-- Refunds what a purchase took (`parts` = "cash" or "both"). The pending record is first marked refunding, so a crash
-- in between never lets recovery take the money again and grant the home: recovery only re-issues these refunds
-- (same keys, so a refund already paid is not paid twice) and forgets the purchase.
local function refund_purchase(id, p, parts)
  p.state, p.refund_parts = "refunding", parts
  msix.store.set(PENDING .. id, p)
  local from_cash, from_bank = p.cash or p.price, p.bank or 0
  local function pay_back(kind, amount, suffix)
    if amount <= 0 then return end
    local ok = pcall(msix.economy.grant, {character_id = id, currency = CURRENCY, kind = kind, amount = amount * 100,
                                          reason = "property refund:" .. p.home, request_key = p.key .. suffix})
    if not ok then error("busy: your home refund is on its way. It arrives in a moment.", 0) end
  end
  pay_back("cash", from_cash, ":refund")
  if parts == "both" then pay_back("bank", from_bank, ":bank:refund") end
  msix.store.delete(PENDING .. id)
end
local function complete_purchase(id, p)
  local from_cash = p.cash or p.price
  local from_bank = p.bank or 0
  local function refund_cash() refund_purchase(id, p, "cash") end
  local ok, err = true, nil
  if from_cash > 0 then
    ok, err = pcall(msix.economy.take, {character_id = id, currency = CURRENCY, kind = "cash", amount = from_cash * 100,
                                        reason = "property:" .. p.home, request_key = p.key})
  end
  if ok and from_bank > 0 then
    ok, err = pcall(msix.economy.take, {character_id = id, currency = CURRENCY, kind = "bank", amount = from_bank * 100,
                                        reason = "property:" .. p.home, request_key = p.key .. ":bank"})
    if not ok and from_cash > 0 then refund_cash() end
  end
  if not ok then
    pcall(msix.store.delete, PENDING .. id)
    local msg = tostring(err)
    if msg:find("insufficient%-funds") then
      error("insufficient_funds: you need " .. dollars(p.price) .. (FROM_BANK and " (cash and bank together)" or " in cash"), 0)
    end
    if msg:find("amount%-limit") then error("unavailable: this price is over the server's transaction limit", 0) end
    error(err, 0)
  end
  local granted, gerr = pcall(homes_call, "grant", id, p.home, p.price)
  if not granted then
    refund_purchase(id, p, "both")
    msix.log.warn("property: the purchase of", p.home, "by", id, "was refunded:", tostring(gerr))
    local msg = tostring(gerr)
    error((msg:match("^[a-z%-]+: .*") and msg or ("failed: " .. msg)) .. " (your money was paid back)", 0)
  end
  msix.store.delete(PENDING .. id)
  local pinned, ptext = pcall(homes_call, "pin", id, p.home)
  msix.log.info("property:", id, "bought", p.home, "for", p.price, pinned and "and lives there" or ("(not moved in: " .. tostring(ptext) .. ")"))
  return pinned
end
-- Finishes a payout after a sale (the key pays once).
-- state "selling": the debt was written before the home was given up. Still owned: the server stopped in between, nothing
-- was sold and nothing is owed. Returns whether the home was sold.
local function complete_payout(id, p)
  if p.state == "selling" and holdings(id).set[p.home] then
    msix.store.delete(PENDING .. id)
    return false
  end
  if p.refund > 0 then
    msix.economy.grant({character_id = id, currency = CURRENCY, kind = "cash", amount = p.refund * 100,
                        reason = "property sale:" .. p.home, request_key = p.key})
  end
  msix.store.delete(PENDING .. id)
  return true
end

local buy, sell
function buy(call)
  local id = call.character_id
  local h = home_param(call)
  local hold = holdings(id)
  local st = state_of(h, hold)
  if st == "owned" then error("already: you already own " .. h.name, 0) end
  if st == "closed" then error("unavailable: " .. h.name .. " is not open yet", 0) end
  if st == "free" then error("invalid: " .. h.name .. " is free: choose Move In", 0) end
  local n = 0
  for _ in pairs(hold.set) do n = n + 1 end
  if n >= MAX_OWNED then error("too_many: you own " .. MAX_OWNED .. " homes. Sell one first", 0) end
  local cash = cash_of(id)
  if funds_of(id) < h.price then
    error("insufficient_funds: you need " .. dollars(h.price) .. (FROM_BANK and (" (you have " .. dollars(funds_of(id)) ..
          " in cash and bank)") or " in cash"), 0)
  end
  gate(id)
  local serial = msix.store.incr("serial:" .. id, 1)
  local from_cash = FROM_BANK and math.min(cash, h.price) or h.price
  local p = {kind = "purchase", home = h.id, price = h.price, cash = from_cash, bank = h.price - from_cash,
             key = "property:" .. id .. ":" .. h.id .. ":" .. serial}
  unfinished[id] = msix.time.now_ms() + 3000
  msix.store.set(PENDING .. id, p)
  local pinned = complete_purchase(id, p)
  toast(id, {kind = "purchased", kicker = "Home purchased", title = h.name,
             text = pinned and "Go in at the front door." or "Set it as your home when you are outside.",
             delta = -h.price}, true)
  changed(id)
  local out = detail_of(id, h, holdings(id))
  out.text = "You bought " .. h.name .. " for " .. dollars(h.price) .. "."
  out.cash, out.bank = cash_of(id), cash_of(id, "bank")
  return out
end

function sell(call)
  local id = call.character_id
  local h = home_param(call)
  local hold = holdings(id)
  local owned = hold.set[h.id]
  if not owned then error("not_owner: you do not own " .. h.name, 0) end
  if hold.inside == h.id then error("busy: leave " .. h.name .. " first", 0) end
  gate(id)
  -- Off the market before anything else: after a stop anywhere below, nobody can buy a home the server is paying for, and
  -- an old listing never meets a home bought again.
  local listed = market.unlist(id, h.id)
  local refund = math.floor(owned.paid * RESALE / 100)
  local serial = msix.store.incr("serial:" .. id, 1)
  -- The debt first (state "selling"): a stop after the home is given up still pays it at the next login.
  local p = {kind = "payout", state = "selling", home = h.id, refund = refund, key = "property:" .. id .. ":" .. h.id .. ":" .. serial .. ":sale"}
  unfinished[id] = msix.time.now_ms() + 3000
  msix.store.set(PENDING .. id, p)
  local took, r = pcall(homes_call, "revoke", id, h.id)  -- refused (busy, not owner) before anything is paid
  if not complete_payout(id, p) then
    if listed then pcall(market.put_back, listed) end
    error(took and "failed: the home was not sold" or r, 0)
  end
  if not took then r = {} end
  market.disarm(id, h.id)
  msix.log.info("property:", id, "sold", h.id, "for", refund, r.moved_to and ("; now lives at " .. r.moved_to) or "")
  local text = refund > 0 and (dollars(refund) .. " paid to you.") or "It was free when you got it: nothing to pay back."
  if r.moved_to then text = text .. " You live at " .. r.moved_to .. " now." end
  toast(id, {kind = "sold", kicker = "Home sold", title = h.name, text = text, delta = refund > 0 and refund or nil}, true)
  changed(id)
  local out = detail_of(id, h, holdings(id))
  out.text = h.name .. " sold. " .. text
  out.cash, out.bank = cash_of(id), cash_of(id, "bank")
  return out
end

-- ---- the phone (the native SixM app's SixM Realty site) --------------------------------------------------------------------
-- Request keys: "req:<character>:<key>" keeps {method, id, result} of a buy or sell that went through; the same key
-- again returns that answer (no cooldown refusal, no second money move). A refused request keeps nothing.
local function request_key(call)
  local v = call.params.key
  if v == nil then return nil end
  if math.type and math.type(v) == "integer" then v = string.format("%d", v)
  elseif type(v) == "number" and v == math.floor(v) and v >= 0 and v < 2^53 then v = string.format("%.0f", v) end
  if type(v) ~= "string" or v == "" or #v > 64 or not v:match("^[%w%-_.:]+$") then error("invalid: the request key is not valid", 0) end
  local k = "req:" .. call.character_id .. ":" .. v
  if #k > 128 then error("invalid: the request key is too long", 0) end
  return k
end
local function keyed(method, fn)
  return function(call)
    local k = request_key(call)
    if not k then return fn(call) end
    local rec = msix.store.get(k)
    if type(rec) == "table" then
      if rec.method ~= method or rec.id ~= call.params.id then error("invalid: that request key was used for another request", 0) end
      return rec.result
    end
    local out = fn(call)
    msix.store.set(k, {method = method, id = call.params.id, result = out}, {ttl_s = KEY_TTL})
    return out
  end
end
buy, sell = keyed("buy", buy), keyed("sell", sell)

-- The phone's site: every apartment in online.homes' catalogue order. for_sale: priced and open (bought or not);
-- sale_price: what selling it pays (what you paid if you own it, else the price) x resale_percent; garage_slots: the
-- garage places owning it adds (online.garage slots_per_home, config phone_garage_slots; 0 for a free home);
-- interior_type: online.homes' tier. Keep enabled as the legacy sale gate. Free starters and previously bought
-- homes must still be browsable if the last priced interior is closed for surveying.
local function phone(call)
  local id = call.character_id
  local hold = holdings(id)
  local list, selling, browse = array(), false, false
  for _, h in ipairs(catalogue()) do
    local owned = hold.set[h.id]
    local available = h.offered == true or owned ~= nil
    local for_sale = h.offered == true and h.price > 0
    browse = browse or available
    selling = selling or for_sale
    list[#list + 1] = {id = h.id, price = h.price, available = available, owned = owned ~= nil,
                       current = hold.current == h.id, for_sale = for_sale,
                       sale_price = math.floor((owned and owned.paid or h.price) * RESALE / 100),
                       garage_slots = h.price > 0 and GARAGE_SLOTS or 0, interior_type = h.tier or ""}
  end
  return {enabled = selling, browse = browse, cash = cash_of(id), bank = cash_of(id, "bank"),
          cash_only = not FROM_BANK, homes = list}
end

local function pin(call)
  local id = call.character_id
  local h = home_param(call)
  local text = homes_call("pin", id, h.id)
  local out = detail_of(id, h, holdings(id))
  out.text = (text:gsub("~[a-z]~", ""))
  return out
end
local function route(call)
  local h = home_param(call)
  return {text = homes_call("route", call.character_id, h.id)}
end
local function settings(call)
  local id = call.character_id
  local p = call.params
  local text
  if type(p.toasts) == "boolean" then
    msix.store.set("prefs:" .. id, {toasts = p.toasts})
    text = p.toasts and "Home notices on." or "Home notices off."
  elseif type(p.spawn_at_home) == "boolean" or type(p.spawn_inside) == "boolean" then
    text = (homes_call("settings", id, {spawn_at_home = p.spawn_at_home, spawn_inside = p.spawn_inside}):gsub("~[a-z]~", ""))
  end
  local hold = holdings(id)
  local cur = hold.current and find(catalogue(), hold.current)
  return {spawn_at_home = hold.spawn_at_home == true, spawn_inside = hold.spawn_inside == true,
          inside_available = cur and cur.enterable or false, toasts = toasts_on(id), home = cur and cur.name or nil, text = text}
end

-- ---- serving the page ---------------------------------------------------------------------------------------------------
-- Each method is a command (the harness and the server serve pages through commands); a failure "code: sentence" reaches
-- the page as that code and sentence, anything else is a bug (handler_failed, logged).
local function name_of(session)
  local ok, s = pcall(msix.session.get, {session = session})
  return ok and type(s) == "table" and s.display_name or "A player"
end
local show_home
market = require("market")({cfg = cfg, currency = CURRENCY, from_bank = FROM_BANK, max_owned = MAX_OWNED, resale = RESALE, array = array, clamp = clamp,
                            dollars = dollars, homes_call = homes_call, catalogue = catalogue, find = find, holdings = holdings, cash_of = cash_of,
                            funds_of = funds_of, notify = notify, toast = toast, changed = changed, session_of = session_of, gate = gate, name_of = name_of,
                            furnished = function() return furniture_moves end,
                            pending = function(id) return type(msix.store.get(PENDING .. id)) == "table" end, near_m = NEAR_M,
                            prompted = function(session) return places.prompted(session) end,
                            show_home = function(id, session, home) return show_home(id, session, home) end})
function show_home(id, session, home)
  look_at[id] = home
  local ok, err = pcall(msix.ui.send, {session = session, name = "online.page.open", data = {page = PAGE}})
  if not ok then error("failed: " .. tostring(err), 0) end
end
-- A player at a prompt, as the city page would say it.
local function caller(id, session)
  local ok, s = pcall(msix.session.get, {session = session})
  s = ok and type(s) == "table" and s or {}
  return {character_id = id, session = session, name = tostring(s.display_name or "A player"):sub(1, 32), account = tostring(s.account_id or id)}
end
places = require("places")({market = market, funds_of = funds_of, dollars = dollars, homes_call = homes_call, catalogue = catalogue, find = find, holdings = holdings,
                            session_of = session_of, name_of = name_of, notify = notify, caller = caller, near_m = NEAR_M, show_home = show_home,
                            buy = function(call) return buy(call) end,
                            -- The yes was said at the prompt. What is above a home's own price counts as money sent: online.city keeps those limits,
                            -- so it makes that purchase (event online.property.confirmed) and tells the player.
                            market_act = function(c, action, id, amount)
                              local q = {character_id = c.character_id, session = c.session, name = c.name, account = c.account, action = action, id = id,
                                         amount = amount, sure = amount ~= nil or nil}
                              if (action == "buy" or action == "accept") and market.quote(q).over > 0 then
                                if not city_here then error("unavailable: that price is above the home's own price", 0) end
                                msix.emit("online.property.confirmed", {session = c.session, character_id = c.character_id, action = action, id = id, amount = amount})
                                return
                              end
                              return market.act(q).text or ""
                            end})
-- The city page's Homes tab (online.city): c = {character_id, session, name, sub?, page?, action?, id?, amount?, sure?}. A failure
-- is "code: sentence". online.city says who asks: it is the only resource on the list.
local CITY = {allow = type(cfg.city_resources) == "table" and cfg.city_resources or {"online.city"}}
local function city(fn)
  return function(c)
    if not market.enabled then error("unavailable: players do not sell homes on this server", 0) end
    if type(c) ~= "table" or type(c.character_id) ~= "string" or type(c.session) ~= "string" then error("invalid: no character", 0) end
    session_of[c.character_id] = c.session
    return fn(c)
  end
end
-- A refusal ("code: sentence") goes back to the caller as {refused = it}: the server would log a failed export as an error
-- and wrap its text. Anything else is a bug and stays an error.
local function answer(fn)
  return function(...)
    local ok, r = pcall(fn, ...)
    if ok then return r end
    if type(r) == "string" and r:match("^[a-z_%-]+: ") then return {refused = r} end
    error(r, 0)
  end
end
msix.on("online.city.ready", function(_, info) if type(info) == "table" and info.source == "online.city" then city_here = true end end)
-- online.furniture 1.1 says that it moves a sold home's pieces; an older one says nothing and they stay behind.
msix.on("online.furniture.moves", function(_, info) if type(info) == "table" and info.source == "online.furniture" then furniture_moves = true end end)
msix.on("resource.stopped", function(e) if type(e) == "table" and e.id == "online.furniture" then furniture_moves = false end end)
-- What a purchase (action buy or accept) moves above the home's own price, and to whom: online.city counts it as money sent.
msix.exports.define("city_quote", answer(city(function(c) return market.quote(c) end)), CITY)
msix.exports.define("city_view", answer(city(function(c) return market.view(c) end)), CITY)
msix.exports.define("city_act", answer(city(function(c) return market.act(c) end)), CITY)
msix.exports.define("city_now", answer(city(function(c) return market.now(c) end)), CITY)

local CODES = {invalid = true, ["not-found"] = true, not_found = true, unavailable = true, already = true, too_many = true,
               too_fast = true, insufficient_funds = true, not_owner = true, ["not-owner"] = true, busy = true, failed = true,
               ["no-session"] = true, ["too-fast"] = true}
local function serve(method, command, fn)
  msix.commands.register(command, "UI method " .. method, function()
    local call = msix.ui.call()
    if not call.character_id then return msix.ui.error("no_character", "Choose a character first") end
    call.params = type(call.params) == "table" and call.params or {}
    session_of[call.character_id] = call.session
    local ok, r = pcall(fn, call)
    if ok then return r end
    local msg = tostring(r)
    local code, text = msg:match("^([a-z_%-]+): (.*)$")
    if code and CODES[code] then return msix.ui.error((code:gsub("%-", "_")), text) end
    error(r, 0)
  end)
  msix.ui.register_method({method = method, command = command})
end
serve("online.property.overview", "property-overview", overview)
serve("online.property.listings", "property-listings", listings)
serve("online.property.mine", "property-mine", mine)
serve("online.property.detail", "property-detail", detail)
serve("online.property.buy", "property-buy", buy)
serve("online.property.sell", "property-sell", sell)
serve("online.property.pin", "property-pin", pin)
serve("online.property.route", "property-route", route)
serve("online.property.settings", "property-settings", settings)
serve("online.property.phone", "property-phone", phone)
-- F8 > Online > Homes (0.2.43): the game's menu asks; the server opens its page on that player's game, as /homes does.
serve("online.property.open", "property-open", function(call)
  local ok, err = pcall(msix.ui.send, {session = call.session, name = "online.page.open", data = {page = PAGE}})
  if not ok then error("failed: " .. tostring(err), 0) end
  return {text = "Opening Homes."}
end)

-- Chat /homes: the game's client opens the server's Homes page (clients before 0.2.43 ignore the event; the notice says
-- how to update).
msix.commands.register("homes", "homes <session>: open the Homes page", function(args)
  local session = args[1]
  if type(session) ~= "string" or session == "" then error("invalid: homes <session>", 0) end
  local ok, err = pcall(msix.ui.send, {session = session, name = "online.page.open", data = {page = PAGE}})
  if not ok then error("no-session: " .. tostring(err), 0) end
  return "Opening Homes."
end)

-- ---- arrivals, the garage, finishing what a crash interrupted ----------------------------------------------------------
local function finish_pending(id, session)
  unfinished[id] = msix.time.now_ms() + 10000
  local p = msix.store.get(PENDING .. id)
  if type(p) ~= "table" then unfinished[id] = nil; return end
  local ok, err = pcall(function()
    if p.kind == "purchase" and p.state == "refunding" then
      refund_purchase(id, p, p.refund_parts or "both")
      return notify(session, "A home purchase that could not finish was paid back.")
    elseif p.kind == "purchase" then
      if holdings(id).set[p.home] then return msix.store.delete(PENDING .. id) end
      complete_purchase(id, p)
      notify(session, "Your purchase of a home was finished: chat /homes.")
    elseif p.kind == "payout" then
      if complete_payout(id, p) then notify(session, "The payment for the home you sold arrived.") end
    end
  end)
  if ok then unfinished[id] = nil end
  msix.log.info("property: finished an interrupted", tostring(p.kind), "for", id, ok and "" or ("(failed: " .. tostring(err) .. ")"))
end
msix.on("session.character_activated", function(e)
  if type(e) ~= "table" or not e.character_id or not e.session then return end
  session_of[e.character_id] = e.session
  unfinished[e.character_id] = msix.time.now_ms() + 3000
  market.login(e.character_id, e.session)
  show_map(e.character_id)
  finish_pending(e.character_id, e.session)
end)
msix.timer.every(1000, function()
  local t = msix.time.now_ms()
  for id, at in pairs(unfinished) do
    if not session_of[id] then unfinished[id] = nil  -- at their next login
    elseif t >= at then return finish_pending(id, session_of[id]) end
  end
end)
local function gone(e)
  for id, s in pairs(session_of) do if s == e.session then session_of[id], last_action[id], look_at[id], free_home[id] = nil, nil, nil, nil; market.gone(id) end end
  if e.session then places.gone(e.session); map_shown[e.session] = nil end
end
msix.on("session.character_deactivated", gone)
msix.on("session.closed", gone)
msix.on("online.home.entered", function(e)
  if type(e) ~= "table" or not e.character_id or e.owner ~= e.character_id then return end
  show_map(e.character_id)  -- they may live here since a moment ago
  local h = find(catalogue(), e.home_id or "")
  if h then toast(e.character_id, {kind = "home", kicker = "Home", title = h.name, text = "/homes: your homes. /furnish: furniture"}) end
end)
msix.on("online.garage.parked", function(e)
  if type(e) ~= "table" or not e.character_id then return end
  toast(e.character_id, {kind = "garage", kicker = "Garage", title = e.home or "Your garage",
                         text = (e.label or "Your car") .. " is parked. It waits outside when you leave."})
end)
