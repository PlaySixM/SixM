-- online.property's market (1.3): homes players sell each other. main.lua gives it the money and home helpers (ctx).
--
--   * a listing (store "sale:<n>"): one home its owner sells for a price of their choice, listing_days long. Buyers look
--     inside (online.homes viewing), get a route and buy it; the seller may be offline.
--   * an offer: the same sale to one player standing beside the seller (offer_radius_m), for offer_s; memory only. Made on
--     the city page, or in the street: the seller sets a price ("arm"), walks up to a player and offers it there
--     (places.lua, the press-E prompts); the buyer answers there too, twice. A player who said no is left alone by that
--     seller for a while.
--   * a sale (store "deal:<n>"): written before any money moves, and every step after it may run twice: the buyer pays
--     (request keys <sale key>:cash, :bank), the home changes hands (online.homes transfer with the sale's id), the
--     furniture goes with it (event online.home.sold {sale, from, to, home_id}: online.furniture moves the pieces once
--     per sale), the seller is paid in the bank (key deal:<n>:pay), and in a later turn, once the event has been
--     delivered, the record goes. After a stop, the sweep (at start and every SWEEP_MS) carries on where it was, whoever is
--     online. If the home cannot change hands (the seller parted with it, a stop in between and somebody inside), the
--     buyer gets everything back and the record says "refunding" first, so nothing is taken again.
--   * the seller keeps their cars (they are the character's, not the home's); online.homes moves a seller who lived there
--     to a free apartment and its door is where they start.
-- fee_percent of the price is lost (a sink). What the server pays back later (resale_percent) counts from the least of what
-- the buyer paid, what the seller had paid and the home's own price: no chain of sales makes the server pay more than it got.
-- A sale can also carry money from one player to another. So: a price is never below what the server pays for a new home
-- (min_price_percent), what is above the home's own price counts as money sent (online.city's daily limits, city_quote), and
-- a home bought from a player waits resell_wait_h before it can be sold to a player again.
return function(ctx)
  local cfg = type(ctx.cfg.market) == "table" and ctx.cfg.market or {}
  local clamp, dollars, homes_call = ctx.clamp, ctx.dollars, ctx.homes_call
  local M = {enabled = cfg.enabled ~= false}
  local FEE = clamp(cfg.fee_percent, 0, 50, 5)
  local MIN_PCT, MAX_PCT = clamp(cfg.min_price_percent, 1, 100, 60), clamp(cfg.max_price_percent, 100, 1000, 200)
  local DAYS = clamp(cfg.listing_days, 1, 365, 14)
  local RADIUS = clamp(cfg.offer_radius_m, 2, 50, 10)
  local ARM_MS, NO_MS = math.floor(clamp(cfg.sell_walk_s, 60, 3600, 600) * 1000), 300000
  local OFFER_MS = math.floor(clamp(cfg.offer_s, 15, 600, 60) * 1000)
  local RESELL_S = clamp(cfg.resell_wait_h, 0, 720, 24) * 3600
  local MAX_LISTINGS = math.floor(clamp(cfg.max_listings, 1, 2000, 300))
  local SWEEP_MS = 15000
  local OWED_MS = 300000  -- a seller who could not be paid is tried again after this, and at their next login
  local ROWS = 6
  local array = ctx.array
  local listings, deals, offers = {}, {}, {}   -- n -> listing; n -> sale; buyer character -> offer
  local armed, said_no = {}, {}                -- seller -> {home, price, name, account, expires}; "seller>buyer" -> until
  local function now() return msix.time.now_ms() end
  local function key(prefix, n) return prefix .. string.format("%.0f", n) end

  do  -- what the last run left
    for prefix, into in pairs({["sale:"] = listings, ["deal:"] = deals}) do
      local cursor
      repeat
        local page = msix.store.keys({prefix = prefix, cursor = cursor, limit = 100})
        for _, k in ipairs(page.keys or {}) do
          local v = msix.store.get(k)
          if type(v) == "table" and math.type(v.n) == "integer" then into[v.n] = v end
        end
        cursor = page.next_cursor
      until not cursor
    end
  end

  -- A sale whose home has changed hands blocks nobody: at most the seller's money is still to come.
  local function busy(id, home)
    for _, d in pairs(deals) do
      if d.state == "moved" or d.state == "owed" then  -- nothing to wait for
      elseif d.buyer == id or (d.seller == id and (home == nil or d.home == home)) then return true end
    end
    return false
  end
  M.busy = busy
  local function listing_of(seller, home)
    for _, l in pairs(listings) do if l.seller == seller and l.home == home then return l end end
  end
  M.listing_of = listing_of
  function M.unlist(seller, home)
    local l = listing_of(seller, home)
    if not l then return false end
    msix.store.delete(key("sale:", l.n))
    listings[l.n] = nil
    return l
  end
  -- The home is no longer theirs: nothing to offer in the street.
  function M.disarm(seller, home)
    if armed[seller] and armed[seller].home == home then armed[seller] = nil end
  end
  function M.put_back(l)
    msix.store.set(key("sale:", l.n), l)
    listings[l.n] = l
  end

  local function price_bounds(h)
    return math.max(1, math.floor(h.price * MIN_PCT / 100)), math.max(1, math.floor(h.price * MAX_PCT / 100))
  end
  local function price_arg(h, v)
    local n = math.tointeger(tonumber(v))
    local lo, hi = price_bounds(h)
    if not n or n < lo or n > hi then error("invalid: the price is " .. dollars(lo) .. " to " .. dollars(hi), 0) end
    return n
  end
  local function own_home(id, home)
    local h = type(home) == "string" and ctx.find(ctx.catalogue(), home)
    if not h then error("not_found: no such home", 0) end
    if h.price == 0 then error("invalid: " .. h.name .. " is free: there is nothing to sell", 0) end
    local e = ctx.holdings(id).set[h.id]
    if not e then error("not_owner: you do not own " .. h.name, 0) end
    local wait = RESELL_S - (os.time() - (tonumber(e.from_player) or 0))
    if wait > 0 then
      error("unavailable: you bought this home from a player. You can sell it to a player in " .. math.ceil(wait / 3600) .. " h", 0)
    end
    if not h.offered then error("unavailable: " .. h.name .. " is not open: nobody could move in", 0) end
    if busy(id, h.id) then error("busy: this home is being sold right now", 0) end
    return h
  end

  -- ---- a sale, step by step --------------------------------------------------------------------------------------------
  local function tell(id, text, toast)
    local s = ctx.session_of[id]
    if s then
      ctx.notify(s, text)
      if toast then ctx.toast(id, toast, true) end
      ctx.changed(id)
      return
    end
    -- Offline: told at the next login.
    local notes = msix.store.get("notes:" .. id)
    notes = type(notes) == "table" and notes or {}
    notes[#notes + 1] = text:sub(1, 120)
    while #notes > 5 do table.remove(notes, 1) end
    pcall(msix.store.set, "notes:" .. id, notes)
  end
  local function take(d, kind, amount)
    if amount <= 0 then return true end
    return pcall(msix.economy.take, {character_id = d.buyer, currency = ctx.currency, kind = kind, amount = amount * 100,
                                     reason = "home from a player:" .. d.home, request_key = d.key .. ":" .. kind})
  end
  local function forget(d, sold)
    local keys = {key("deal:", d.n)}
    if sold and d.sale then keys[2] = key("sale:", d.sale) end
    msix.store.delete_many(keys)
    if sold and d.sale then listings[d.sale] = nil end
    deals[d.n] = nil
  end
  -- Gives back what was taken (parts "cash" or "both") and ends the sale. Fails (and is tried again) until it is paid.
  local function refund(d)
    for kind, amount in pairs({cash = d.cash, bank = d.parts == "both" and d.bank or 0}) do
      if amount > 0 then
        msix.economy.grant({character_id = d.buyer, currency = ctx.currency, kind = kind, amount = amount * 100,
                            reason = "home refund:" .. d.home, request_key = d.key .. ":" .. kind .. ":refund"})
      end
    end
    forget(d, false)
    if d.late then tell(d.buyer, "The home you were buying could not change hands: your money was paid back.") end
  end
  local function refunding(d, parts)
    d.state, d.parts = "refunding", parts
    msix.store.set(key("deal:", d.n), d)
    refund(d)
  end
  -- The codes online.homes refuses a transfer with while nothing has changed; anything else is tried again.
  local REFUSED = {["not-owner"] = true, busy = true, already = true, unavailable = true, invalid = true, ["not-found"] = true}
  -- Money first, then the home. Returns true, or fails with the reason the buyer reads (nothing kept).
  local function first_half(d)
    -- On a later try, an error that is not the bank saying no may hide a payment made before the stop: try again.
    local function unsure(err)
      err = tostring(err)
      if d.late and not err:find("insufficient%-funds") and not err:find("amount%-limit") then error("pending: " .. err, 0) end
    end
    local ok, err = take(d, "cash", d.cash)
    if not ok then
      unsure(err)
      forget(d, false)
      if d.late then tell(d.buyer, "You did not buy the home: the payment did not go through.") end
      if tostring(err):find("insufficient%-funds") then error("insufficient_funds: you need " .. dollars(d.price), 0) end
      error("failed: the payment did not go through", 0)
    end
    ok, err = take(d, "bank", d.bank)
    if not ok then
      unsure(err)
      refunding(d, "cash")
      if tostring(err):find("insufficient%-funds") then error("insufficient_funds: you need " .. dollars(d.price), 0) end
      error("failed: the payment did not go through", 0)
    end
    local moved, r = pcall(homes_call, "transfer", d.seller, d.buyer, d.home, d.paid, d.key)
    if not moved then
      local code, text = tostring(r):match("^([a-z%-]+): (.*)$")
      if not REFUSED[code or ""] then error("pending: " .. tostring(r), 0) end
      refunding(d, "both")
      error(code:gsub("%-", "_") .. ": " .. text .. " (your money was paid back)", 0)
    end
    d.state = "moved"
    d.moved_to = type(r) == "table" and r.moved_to or nil
    M.disarm(d.seller, d.home)
    msix.store.set(key("deal:", d.n), d)
    return true
  end
  -- The home is the buyer's: furniture and the seller's money. The record stays until last_half, in another turn: a stop
  -- before the event reached online.furniture finds it and says it again.
  local paid, not_before = {}, {}  -- sale -> the seller has the money; sale -> when to try again
  local function second_half(d)
    if d.state == "moved" then msix.emit("online.home.sold", {sale = d.key, from = d.seller, to = d.buyer, home_id = d.home}) end
    if d.sale and listings[d.sale] then
      msix.store.delete(key("sale:", d.sale))
      listings[d.sale] = nil
    end
    local get = d.price - d.fee
    local ok, err = true, nil
    if get > 0 then
      ok, err = pcall(msix.economy.grant, {character_id = d.seller, currency = ctx.currency, kind = "bank", amount = get * 100,
                                           reason = "home sold to a player:" .. d.home, request_key = d.key .. ":pay"})
    end
    paid[d.n] = ok or nil
    if not ok then
      not_before[d.n] = now() + OWED_MS
      msix.log.warn("property: sale", d.n, "the seller", d.seller, "is still owed", dollars(get) .. ":", tostring(err))
    end
  end
  local function last_half(d)
    if not paid[d.n] then
      if d.state == "owed" then return end
      -- Everything is done but the seller's money. The event has been delivered: from here on it is not told again.
      local late = d.late
      d.state, d.told = "owed", true
      msix.store.set(key("deal:", d.n), d)
      if late then tell(d.buyer, "The home you bought is yours: " .. (ctx.find(ctx.catalogue(), d.home) or {name = d.home}).name .. ".") end
      return
    end
    local get = d.price - d.fee
    forget(d, true)
    paid[d.n], not_before[d.n] = nil, nil
    local h = ctx.find(ctx.catalogue(), d.home) or {name = d.home}
    msix.log.info("property: sale", d.n, d.home, "from", d.seller, "to", d.buyer, "for", d.price, "fee", d.fee)
    tell(d.seller, "Sold: " .. h.name .. ". " .. dollars(get) .. " is in your bank." ..
         (d.moved_to and (" You live at " .. d.moved_to .. ".") or ""))
    if d.late and not d.told then tell(d.buyer, "The home you bought is yours: " .. h.name .. ".") end
  end
  local later
  function later(d, step)
    msix.timer.after(50, function()
      if deals[d.n] ~= d then return end  -- the sweep was quicker
      local ok, err = pcall(step, d)
      if not ok then msix.log.warn("property: sale", d.n, "not finished yet:", tostring(err))
      elseif step == second_half then later(d, last_half) end
    end)
  end
  local function carry_on(d)
    d.late = true  -- the buyer is no longer looking at the page: tell them how it ended
    local ok, err = pcall(function()
      if d.state == "refunding" then return refund(d) end
      if d.state ~= "moved" and d.state ~= "owed" then first_half(d) end
      second_half(d)
      later(d, last_half)
    end)
    if not ok then msix.log.warn("property: sale", d.n, "not finished yet:", tostring(err)) end
  end
  M.sweep = function()
    local t, order = os.time(), {}
    for n in pairs(deals) do if (not_before[n] or 0) <= now() then order[#order + 1] = n end end
    table.sort(order)
    if order[1] then carry_on(deals[order[1 + (M.turn or 0) % #order]]); M.turn = (M.turn or 0) + 1 end  -- one a time: each is a few writes
    for n, l in pairs(listings) do
      if t - (tonumber(l.at) or 0) > DAYS * 86400 then
        listings[n] = nil
        pcall(msix.store.delete, key("sale:", n))
        break
      end
    end
  end
  msix.timer.after(1000, M.sweep)
  msix.timer.every(SWEEP_MS, M.sweep)

  -- Everything that must hold before any money moves; then the sale. `sale`: the listing's number or nil (an offer).
  local function sell_to(buyer, seller, seller_name, h, price, sale)
    if buyer == seller then error("invalid: that is your own home", 0) end
    local hold, n = ctx.holdings(buyer), 0
    if hold.set[h.id] then error("already: you already own " .. h.name, 0) end
    for _ in pairs(hold.set) do n = n + 1 end
    if n >= ctx.max_owned then error("too_many: you own " .. ctx.max_owned .. " homes. Sell one first", 0) end
    if busy(buyer) or busy(seller, h.id) then error("busy: a sale is being finished. Try again in a moment", 0) end
    if ctx.funds_of(buyer) < price then error("insufficient_funds: you need " .. dollars(price), 0) end
    local ok, err = pcall(homes_call, "transfer", seller, buyer, h.id, price)  -- a check only
    if not ok then
      if tostring(err):find("^busy") and ctx.session_of[seller] then
        ctx.notify(ctx.session_of[seller], "Someone wants to buy " .. h.name .. ": leave it to finish the sale.")
      end
      if tostring(err):find("^not%-owner") then M.unlist(seller, h.id) end
      error((tostring(err):gsub("^([a-z]+)%-([a-z]+):", "%1_%2:")), 0)
    end
    -- The seller is being paid for a home by the server (a stop in between): nothing of theirs is sold until that is settled.
    if ctx.pending(seller) then error("busy: the seller has a payment to finish first. Try again later", 0) end
    ctx.gate(buyer)
    local cost = tonumber((ctx.holdings(seller).set[h.id] or {}).paid) or 0
    -- The key carries the time: a store that was reset must not meet the payments of its earlier life.
    local serial = msix.store.incr("deals", 1)
    local cash = ctx.from_bank and math.min(ctx.cash_of(buyer), price) or price
    local d = {n = serial, key = key("deal:", serial) .. ":" .. os.time(), buyer = buyer, seller = seller, seller_name = seller_name, home = h.id, price = price,
               fee = math.floor(price * FEE / 100), paid = math.min(price, h.price, cost), cash = cash, bank = price - cash,
               sale = sale, state = "paying", at = os.time()}
    deals[serial] = d  -- first: a call that is cut off here leaves the sale to the sweep
    local kept, no = pcall(msix.store.set, key("deal:", serial), d)
    if not kept then deals[serial] = nil; error(no, 0) end
    local done, why = pcall(first_half, d)
    if not done then
      if not tostring(why):find("^pending: ") then error(why, 0) end
      msix.log.warn("property: sale", serial, "goes on by itself:", tostring(why))
      return "The sale is still being made. You will be told how it ends."
    end
    pcall(homes_call, "pin", buyer, h.id)  -- live there, unless they are inside another home now
    ctx.toast(buyer, {kind = "purchased", kicker = "Home purchased", title = h.name, text = ctx.furnished() and "It came with its furniture." or "It is yours from now on.", delta = -price}, true)
    ctx.changed(buyer)
    -- The rest in its own turn: a handler has 100 ms and this one has written enough.
    later(d, second_half)
    return "You bought " .. h.name .. " for " .. dollars(price) .. "."
  end

  -- ---- what players do -------------------------------------------------------------------------------------------------
  local acts = {}
  local offer_to
  local function plain_text(text) return (tostring(text):gsub("~%a~", "")) end
  local function furniture_text() return ctx.furnished() and "Furniture goes with it." or "Your furniture does not go with it." end
  -- What the buyer says yes to: the price, and what the server would pay for the home later.
  local function buy_text(seller, name, h, price)
    local e = ctx.holdings(seller).set[h.id] or {}
    return dollars(price) .. " from " .. name .. (ctx.furnished() and ", furnished" or ", without furniture") .. ". New it costs " .. dollars(h.price) ..
           ". The city buys it back for " .. dollars(math.floor(math.min(price, h.price, tonumber(e.paid) or 0) * ctx.resale / 100)) .. "."
  end
  local function sale_arg(c)
    local l = listings[math.tointeger(tonumber(c.id)) or -1]
    if not l or (function() for _, d in pairs(deals) do if d.sale == l.n then return true end end end)() then
      error("not_found: that home is no longer for sale", 0)
    end
    local h = ctx.find(ctx.catalogue(), l.home)
    if not h then error("not_found: that home is no longer for sale", 0) end
    return l, h
  end
  function acts.list(c)
    local h = own_home(c.character_id, c.id)
    local lo, hi = price_bounds(h)
    if c.amount == nil then
      return {input = {title = "Sell " .. h.name, text = "Your price. " .. string.format("%g", FEE) .. "% fee. " .. furniture_text(),
                       min = lo, max = hi, value = math.max(lo, math.min(hi, h.price))}}
    end
    local price = price_arg(h, c.amount)
    if not c.sure then
      return {ask = {title = "Sell " .. h.name, text = "For " .. dollars(price) .. ". You get " .. dollars(price - math.floor(price * FEE / 100)) ..
                     " when a player buys it, also when you are away.", amount = price, ok = "Put up for sale"}}
    end
    ctx.gate(c.character_id)
    local l = listing_of(c.character_id, h.id)
    local count = 0
    for _ in pairs(listings) do count = count + 1 end
    if not l and count >= MAX_LISTINGS then error("too_many: the market is full. Try again later", 0) end
    local n = l and l.n or msix.store.incr("sales", 1)
    l = {n = n, seller = c.character_id, name = tostring(c.name or "A player"):sub(1, 32), home = h.id, price = price, at = os.time(),
         account = type(c.account) == "string" and c.account or nil}
    msix.store.set(key("sale:", n), l)
    listings[n] = l
    return {text = h.name .. " is for sale for " .. dollars(price) .. ".", go = {sub = "mine"}}
  end
  function acts.unlist(c)
    if busy(c.character_id, c.id) then error("busy: this home is being sold right now", 0) end
    if not M.unlist(c.character_id, c.id) then error("not_found: it was not for sale", 0) end
    return {text = "Taken off the market."}
  end
  function acts.buy(c)
    local l, h = sale_arg(c)
    if not c.sure or tonumber(c.amount) ~= l.price then  -- the price the player said yes to
      return {ask = {title = "Buy " .. h.name, text = buy_text(l.seller, l.name, h, l.price),
                     amount = l.price, ok = "Buy"}}
    end
    return {text = sell_to(c.character_id, l.seller, l.name, h, l.price, l.n)}
  end
  function acts.look(c)
    local l, h = sale_arg(c)
    return {text = homes_call("viewing", c.character_id, l.seller, h.id), close = true}
  end
  function acts.gps(c)
    local _, h = sale_arg(c)
    return {text = homes_call("route", c.character_id, h.id), close = true}
  end
  -- id = "<home>|<player session>"
  function acts.offer(c)
    local home, to = tostring(c.id or ""):match("^([%w%-]+)|([%w%-_:.]+)$")
    local h = own_home(c.character_id, home)
    local other
    for id, s in pairs(ctx.session_of) do if s == to then other = id end end
    local d = other and homes_call("distance", c.character_id, other)
    if not d or d > RADIUS or other == c.character_id then error("not_found: stand next to the player you sell to", 0) end
    local lo, hi = price_bounds(h)
    if c.amount == nil then
      return {input = {title = "Offer " .. h.name, text = "To " .. ctx.name_of(to) .. ". " .. furniture_text(), min = lo, max = hi,
                       value = math.max(lo, math.min(hi, h.price))}}
    end
    local price = price_arg(h, c.amount)
    if offers[other] and offers[other].expires > now() then error("busy: that player already has an offer to answer", 0) end
    if (said_no[c.character_id .. ">" .. other] or 0) > now() then error("busy: that player just said no", 0) end
    ctx.gate(c.character_id)
    offers[other] = {seller = c.character_id, name = c.name or "A player", home = h.id, price = price, expires = now() + OFFER_MS,
                     account = type(c.account) == "string" and c.account or nil}
    ctx.notify(to, (c.name or "A player") .. " offers you " .. h.name .. " for " .. dollars(price) .. "." .. (ctx.prompted(to) and "" or " Answer: /city homes"))
    return {text = "Offer sent. They have " .. math.floor(OFFER_MS / 1000) .. " seconds.", go = {sub = "mine"}}
  end
  function offer_to(id)
    local o = offers[id]
    if o and o.expires <= now() then offers[id] = nil; return nil end
    return o
  end
  function acts.accept(c)
    local o = offer_to(c.character_id)
    if not o then error("not_found: that offer is over", 0) end
    local h = own_home(o.seller, o.home)
    if not c.sure or tonumber(c.amount) ~= o.price then
      return {ask = {title = "Buy " .. h.name, text = buy_text(o.seller, o.name, h, o.price),
                     amount = o.price, ok = "Buy"}}
    end
    if not ctx.session_of[o.seller] then offers[c.character_id] = nil; error("not_found: the seller left", 0) end
    local l = listing_of(o.seller, o.home)
    local text = sell_to(c.character_id, o.seller, o.name, h, o.price, l and l.n)
    offers[c.character_id] = nil
    return {text = text}
  end
  function acts.decline(c)
    local o = offer_to(c.character_id)
    offers[c.character_id] = nil
    if o then said_no[o.seller .. ">" .. c.character_id] = now() + NO_MS end
    if o and ctx.session_of[o.seller] then ctx.notify(ctx.session_of[o.seller], (c.name or "The player") .. " said no to your offer.") end
    return {text = "Offer declined."}
  end

  -- Selling in the street: the price first, then the seller walks up to somebody (places.lua makes the offer).
  function acts.arm(c)
    local h = own_home(c.character_id, c.id)
    local lo, hi = price_bounds(h)
    if c.amount == nil then
      return {input = {title = "Sell " .. h.name, text = "Your price. " .. string.format("%g", FEE) .. "% fee. " .. furniture_text(),
                       min = lo, max = hi, value = math.max(lo, math.min(hi, h.price))}}
    end
    armed[c.character_id] = {home = h.id, name = h.name, seller_name = c.name, price = price_arg(h, c.amount), account = c.account, expires = now() + ARM_MS}
    return {text = "Walk up to the player you sell to.", close = true}
  end
  function acts.disarm(c)
    armed[c.character_id] = nil
    return {text = "Not selling any more."}
  end
  function acts.letin(c) return {text = plain_text(homes_call("let_in", c.character_id, tostring(c.id)))} end
  function acts.see(c)
    if not ctx.find(ctx.catalogue(), c.id) then error("not_found: no such home", 0) end
    ctx.show_home(c.character_id, c.session, c.id)
    return {}
  end
  -- For places.lua. Who sells what in the street now: seller -> {home, name, price, ...}.
  function M.armed()
    local t = now()
    for id, a in pairs(armed) do if a.expires <= t then armed[id] = nil end end
    for k, till in pairs(said_no) do if till <= t then said_no[k] = nil end end
    return armed
  end
  function M.may_offer(seller, buyer) return not offer_to(buyer) and not said_no[seller .. ">" .. buyer] end
  -- buyer -> their open offer
  function M.offers()
    for id in pairs(offers) do offer_to(id) end
    return offers
  end
  -- The cheapest listing of a home that somebody else sells.
  function M.cheapest(home, buyer)
    local best
    for _, l in pairs(listings) do
      if l.home == home and l.seller ~= buyer and (not best or l.price < best.price or l.price == best.price and l.n < best.n) then best = l end
    end
    return best
  end

  function M.quote(c)
    local s
    if c.action == "buy" then s = sale_arg(c) elseif c.action == "accept" then s = offer_to(c.character_id) end
    local h = s and ctx.find(ctx.catalogue(), s.home)
    if not h then return {over = 0} end
    return {over = math.max(0, s.price - h.price), price = s.price, account = s.account or s.seller}
  end

  -- ---- what the page shows (online.city): rows of {id, title, text, right, acts = {{a, label}}} --------------------------
  local function page_of(list, page)
    local pages = math.max(1, math.ceil(#list / ROWS))
    page = math.floor(clamp(page, 1, pages, 1))
    local rows = array()
    for n = (page - 1) * ROWS + 1, math.min(#list, page * ROWS) do rows[#rows + 1] = list[n] end
    return {rows = rows, page = page, pages = pages}
  end
  local function offer_row(o, h)
    return {id = "offer", title = h.name, text = "Offer from " .. o.name, right = dollars(o.price), hot = true,
            acts = {{a = "accept", label = "Buy"}, {a = "decline", label = "No"}}}
  end
  -- What this player can do with homes right where they are (the first rows of the city page), and a word for the menu.
  function M.now(c)
    local id, cat, rows = c.character_id, ctx.catalogue(), array()
    for _, k in ipairs(homes_call("waiting", id) or {}) do
      rows[#rows + 1] = {id = k.session, title = k.name, text = "Is at your door", right = "", hot = true, acts = {{a = "letin", label = "Let in"}}}
    end
    local o = offer_to(id)
    if o then rows[#rows + 1] = offer_row(o, ctx.find(cat, o.home) or {name = o.home}) end
    local a = M.armed()[id]
    if a then rows[#rows + 1] = {id = a.home, title = "Selling " .. a.name, text = "Walk up to a player", right = dollars(a.price), acts = {{a = "disarm", label = "Stop"}}} end
    local step = (homes_call("doorsteps", ctx.near_m, id) or {})[1]
    local h = step and ctx.find(cat, step.home)
    if h then
      local owned = ctx.holdings(id).set[h.id]
      rows[#rows + 1] = {id = h.id, title = h.name, text = owned and "Your home" or h.price > 0 and h.offered and "For sale here" or "Right here",
                         right = not owned and h.price > 0 and dollars(h.price) or "", acts = {{a = "see", label = "View"}}}
      local l = not owned and h.offered and M.cheapest(h.id, id)
      if l then
        rows[#rows + 1] = {id = tostring(l.n), title = h.name, text = "From " .. l.name, right = dollars(l.price),
                           acts = {{a = "buy", label = "Buy"}, {a = "look", label = "Look inside"}}}
      end
    end
    local n = 0
    for _, l in pairs(listings) do if l.seller ~= id then n = n + 1 end end
    return {rows = rows, note = n > 0 and n .. " from players" or ""}
  end
  function M.view(c)
    local cat, hold = ctx.catalogue(), ctx.holdings(c.character_id)
    local sub = type(c.sub) == "string" and c.sub or ""
    local list = {}
    if sub == "mine" then
      for _, h in ipairs(cat) do
        local e = hold.set[h.id]
        if e then
          local l = listing_of(c.character_id, h.id)
          local back = math.floor(e.paid * ctx.resale / 100)
          list[#list + 1] = {id = h.id, title = h.name, text = l and "For sale. The city pays " .. dollars(back) or "The city pays " .. dollars(back),
                             right = l and dollars(l.price) or "", hot = l and true or nil,
                             acts = l and {{a = "list", label = "New price"}, {a = "unlist", label = "Stop sale"}, {go = "offer:" .. h.id, label = "To a player"}}
                                      or {{a = "list", label = "Put up for sale"}, {go = "offer:" .. h.id, label = "To a player"}}}
        elseif hold.free == h.id then
          list[#list + 1] = {id = h.id, title = h.name, text = "Your free home. It cannot be sold", right = "", info = true, acts = {}}
        end
      end
      local out = page_of(list, c.page)
      out.back, out.title, out.empty = true, "Your homes", "You own no home you can sell."
      return out
    end
    local home = sub:match("^offer:([%w%-]+)$")
    if home then
      for id, s in pairs(ctx.session_of) do
        local ok, d = pcall(homes_call, "distance", c.character_id, id)
        if id ~= c.character_id and ok and d and d <= RADIUS then
          list[#list + 1] = {id = home .. "|" .. s, title = ctx.name_of(s), text = math.floor(d + 0.5) .. " m away", right = "", acts = {{a = "offer", label = "Offer"}}}
        end
      end
      table.sort(list, function(a, b) return a.title < b.title end)
      if ctx.prompted(c.session) then
        table.insert(list, 1, {id = home, title = "Walk up to a player", text = "Set the price, then offer it in person", right = "", acts = {{a = "arm", label = "Set price"}}})
      end
      local out = page_of(list, c.page)
      out.back, out.title, out.empty = true, "Sell to a player", "Nobody is next to you."
      return out
    end
    local o = offer_to(c.character_id)
    if o then
      local h = ctx.find(cat, o.home) or {name = o.home, area = ""}
      list[1] = offer_row(o, h)
    end
    local n, sell = hold.count, 0
    for _ in pairs(hold.set) do sell = sell + 1 end
    list[#list + 1] = {id = "mine", title = "Your homes", text = n == 0 and "" or (sell == 0 and "None" or sell) .. " can be sold", right = tostring(n), acts = {{go = "mine", label = "Open"}}}
    local sales = {}
    for _, l in pairs(listings) do if l.seller ~= c.character_id then sales[#sales + 1] = l end end
    table.sort(sales, function(a, b) if a.price ~= b.price then return a.price < b.price end return a.n < b.n end)
    for _, l in ipairs(sales) do
      local h = ctx.find(cat, l.home)
      if h and h.offered then
        list[#list + 1] = {id = tostring(l.n), title = h.name, text = "From " .. l.name .. ", " .. h.area, right = dollars(l.price),
                           acts = {{a = "buy", label = "Buy"}, {a = "look", label = "Look inside"}, {a = "gps", label = "Route"}}}
      end
    end
    return page_of(list, c.page)
  end
  function M.act(c)
    local fn = type(c.action) == "string" and acts[c.action]
    if not fn then error("invalid: no such action", 0) end
    return fn(c)
  end

  function M.login(id, session)
    for n, d in pairs(deals) do
      if d.state == "owed" and d.seller == id then not_before[n] = nil; carry_on(d) end
    end
    local notes = msix.store.get("notes:" .. id)
    if type(notes) ~= "table" then return end
    msix.store.delete("notes:" .. id)
    for _, text in ipairs(notes) do ctx.notify(session, tostring(text)) end
  end
  function M.gone(id) offers[id], armed[id] = nil, nil end
  return M
end
