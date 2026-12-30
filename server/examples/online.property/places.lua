-- online.property in the street: the press-E prompts at a home's front door, and a home sold from one player to another
-- face to face. Everything here has the Homes page, the city page or a command behind it for games without prompts.
--
--   * at a door (online.homes doorsteps): View, Buy (then Confirm, for a few seconds), a player's listing (Buy, Look inside),
--     Move in, Ring. Where the game shows its own "Enter" (your home, an open visit) this says nothing.
--   * a seller who set a price (market.lua "arm") stands next to somebody: Offer. The buyer gets the answer on the seller:
--     Buy, then Confirm. The sale itself, its fee, limits and checks are market.lua's.
return function(ctx)
  local market, dollars, homes_call = ctx.market, ctx.dollars, ctx.homes_call
  local DOOR_M, TALK_M = 2.5, 3
  local CONFIRM_MS, CALM_MS = 6000, 700  -- a question stays this long; the key that asked it cannot also answer it
  local function now() return msix.time.now_ms() end
  local M = {}
  local asked = {}  -- session -> {id = prompt, label, run, from, till}: the question that waits for a yes
  local shown = {}  -- session -> {prompt id -> {option -> function}}
  local prompts

  local function sentence(err)
    local text = tostring(err):match("^[a-z_%-]+: (.*)$")
    if text then return (text:gsub("^%l", string.upper)) end
    msix.log.warn("property: a prompt failed:", tostring(err))
    return "Something went wrong"
  end
  local function plain(text) return (tostring(text):gsub("~%a~", "")) end
  -- A title or label is at most 40 bytes.
  local function short(text)
    text = tostring(text)
    if #text <= 40 then return text end
    text = text:sub(1, 40)
    while #text > 0 and not utf8.len(text) do text = text:sub(1, -2) end
    return text
  end
  -- Asks for a yes only when the player can pay; else the one line that says what is missing.
  local function question(c, id, title, price, run)
    local session, have = c.session, ctx.funds_of(c.character_id)
    if have < price then return "You need " .. dollars(price) .. ". You have " .. dollars(have) end
    asked[session] = {id = id, title = title, label = "Confirm  " .. dollars(price), run = run, from = now() + CALM_MS, till = now() + CONFIRM_MS}
  end
  local function answers(session, id)
    local q = asked[session]
    return {title = q.title, options = {{id = "yes", label = q.label}}}, {
      yes = function()
        if now() < q.from then return end
        asked[session] = nil
        return q.run()
      end}
  end

  -- What a player can do at a door: the options and what each does.
  local function at_door(c, step, cat)
    local h = ctx.find(cat, step.home)
    if not h or step.own_prompt then return end
    local hold = ctx.holdings(c.character_id)
    local options, does = {}, {}
    local function add(id, label, fn) if #options < 4 then options[#options + 1] = {id = id, label = label}; does[id] = fn end end
    local mine = hold.set[h.id] or h.price == 0
    if mine and h.offered and hold.current ~= h.id then
      add("move", "Move in", function() return plain(homes_call("pin", c.character_id, h.id)) end)
    end
    add("view", "View home", function() ctx.show_home(c.character_id, c.session, h.id) end)
    if not mine and h.offered then
      add("buy", "Buy  " .. dollars(h.price), function()
        return question(c, "home:" .. h.id, h.name, h.price, function()
          ctx.buy({character_id = c.character_id, session = c.session, params = {id = h.id}})  -- its own notice says it is done
        end)
      end)
      local l = market.enabled and market.cheapest(h.id, c.character_id)
      if l then
        add("buy_used", "Buy from player  " .. dollars(l.price), function()
          return question(c, "home:" .. h.id, "From " .. l.name, l.price, function()
            return ctx.market_act(c, "buy", tostring(l.n), l.price)
          end)
        end)
        if not step.somebody then add("look", "Look inside", function() return plain(ctx.market_act(c, "look", tostring(l.n))) end) end
      end
    end
    if step.somebody then add("ring", "Ring", function() return plain(homes_call("ring", c.character_id)) end) end
    return h.name, options, does
  end

  local function look()
    if not prompts.on then return end
    local want, does = {}, {}
    local function put(c, id, q, fns)
      want[c.session] = want[c.session] or {}
      does[c.session] = does[c.session] or {}
      local a = asked[c.session]
      if a and a.id == id then
        local where = q
        q, fns = answers(c.session, id)
        q.x, q.y, q.z, q.player, q.radius = where.x, where.y, where.z, where.player, where.radius
      end
      q.title = short(q.title)
      want[c.session][id], does[c.session][id] = q, fns
    end
    local t = now()
    for s, q in pairs(asked) do if t > q.till then asked[s] = nil end end

    local cat
    for _, step in ipairs(homes_call("doorsteps", ctx.near_m) or {}) do
      cat = cat or ctx.catalogue()
      ctx.session_of[step.character_id] = step.session
      local c = ctx.caller(step.character_id, step.session)
      local title, options, fns = at_door(c, step, cat)
      if options and #options > 0 then
        put(c, "home:" .. step.home, {x = step.x, y = step.y, z = step.z, radius = DOOR_M, title = title, options = options}, fns)
      end
    end
    if market.enabled then
      for seller, a in pairs(market.armed()) do
        local s = ctx.session_of[seller]
        for n, q in ipairs(s and homes_call("players_near", seller, 8) or {}) do
          if n > 2 then break end
          if market.may_offer(seller, q.character_id) then
            local c = ctx.caller(seller, s)
            c.name = a.seller_name or c.name
            c.account = a.account or c.account
            put(c, "sell:" .. q.character_id, {player = q.session, radius = TALK_M, title = ctx.name_of(q.session),
                options = {{id = "offer", label = "Offer home  " .. dollars(a.price)}, {id = "stop", label = "Stop selling"}}},
              {offer = function() return ctx.market_act(c, "offer", a.home .. "|" .. q.session, a.price) end,
               stop = function() return ctx.market_act(c, "disarm") end})
          end
        end
      end
      for buyer, o in pairs(market.offers()) do
        local s = ctx.session_of[buyer]
        for _, q in ipairs(s and homes_call("players_near", buyer, 8) or {}) do
          if q.character_id == o.seller then
            cat = cat or ctx.catalogue()
            local h, c = ctx.find(cat, o.home) or {name = o.home}, ctx.caller(buyer, s)
            put(c, "offer:" .. o.seller, {player = q.session, radius = TALK_M + 1, title = h.name,
                options = {{id = "buy", label = "Buy  " .. dollars(o.price)}, {id = "refuse", label = "No"}}},
              {buy = function()
                 return question(c, "offer:" .. o.seller, h.name, o.price, function()
                   return ctx.market_act(c, "accept", "offer", o.price)
                 end)
               end,
               refuse = function() return ctx.market_act(c, "decline") end})
          end
        end
      end
    end
    for _, s in pairs(ctx.session_of) do
      shown[s] = does[s]
      prompts.sync(s, want[s] or {})
    end
  end
  local function refresh()
    local ok, err = pcall(look)
    if not ok then msix.log.warn("property: the prompts were not refreshed:", tostring(err)) end
  end

  prompts = require("prompt").new(function(session, id, option)
    local fn = ((shown[session] or {})[id] or {})[option]
    if not fn then return end
    local ok, text = pcall(fn)
    if not ok then text = sentence(text) end
    if type(text) == "string" and text ~= "" then ctx.notify(session, text) end
    refresh()
  end)
  prompts.on = type(msix.interact) == "table" and type(msix.interact.show) == "function"
  if prompts.on then msix.timer.every(500, refresh) end

  -- Whether a player's game shows prompts.
  function M.prompted(session)
    if not prompts.on or type(msix.interact.supported) ~= "function" then return false end
    local ok, yes = pcall(msix.interact.supported, {session = session})
    return ok and yes == true
  end
  function M.gone(session)
    asked[session], shown[session] = nil, nil
    prompts.drop(session)
  end
  return M
end
