-- SixM Online city page (online.city 1.1): the City page and what belongs to nobody else: the bank and the day's goals.
-- It opens on "here": first what the player can do where they are (each resource's city_now), then one row per section.
-- Press E at one of the game's cash machines opens the bank (prompt.lua; the game finds the machine, config [atm]).
--
-- Methods (page id "city"):
--   online.city.view {tab, sub?, page?}               -> {rows, page, pages, back?, empty, cash, bank}
--   online.city.act {tab, action, id?, amount?, sure?} -> {text?, ask?, input?, go?, close?}
-- tab: here, homes (online.property city_view / city_act), business (online.business), jobs, goals, bank. A row is {id, title, text,
-- right, hot?, info?, acts = {{a | go | open, label, tab?, id?}}}: `a` is an action (of `tab`, else the shown one; on `id`, else the row), `go` a sub-page, `open`
-- another tab; info: only to read. `ask` wants a yes: the page repeats the action with
-- sure = true and the same amount. An empty Lua table is {} in JSON: the page reads that as an empty list. `input` wants a number from min to max.
-- Command: /city [homes | business | jobs | goals | bank] opens the page.
-- Events taken: online.city.open {session, tab} (online.business: Manage), online.property.confirmed {session, character_id,
-- action, id, amount}: a purchase confirmed at a prompt whose price counts as money sent.
--
-- Money sent (bank to bank): confirmed on the server (the amount and the player asked about, for CONFIRM_MS, used once), then
-- one economy.transfer: both sides or neither. Limits per account and day are reserved before it and given back if it is
-- refused. A home bought above its own price counts the difference (online.property city_quote).
--
-- Goals: counted from events other resources send after they paid (online.activities, online.jobs.courier). One record per
-- account and day ("goals:<day>:<account>"): counts, and what is owed, written before it is paid. The payment's key is
-- daily:<day>:<account>:<goal>, so a second try, character or session pays nothing more.
local cfg = msix.config
local function setting(v, default, lo, hi)
  if type(v) ~= "number" or v ~= v then return default end
  return math.max(lo or v, math.min(hi or v, v))
end
local function section(name) return type(cfg[name]) == "table" and cfg[name] or {} end
local ENABLED = cfg.enabled ~= false
local CURRENCY = cfg.currency or "USD"
local PAGE = "city"
local HOMES_PAGE = type(cfg.homes_page) == "string" and cfg.homes_page or "homes"
local STREET_PAGE = type(cfg.street_page) == "string" and cfg.street_page or ""
local ROWS = 6
local CONFIRM_MS = 60000
local send_cfg, goal_cfg = section("send"), section("goals")
local SEND = {on = send_cfg.enabled ~= false, min = math.floor(setting(send_cfg.min, 1, 1)), max = math.floor(setting(send_cfg.max, 50000, 1, 1000000)),
              sent = math.floor(setting(send_cfg.sent_daily, 100000, 0)), received = math.floor(setting(send_cfg.received_daily, 200000, 0)),
              rank = setting(send_cfg.new_player_rank, 5, 0), new = math.floor(setting(send_cfg.new_player_daily, 5000, 0))}
local REWARD, ALL_REWARD = math.floor(setting(goal_cfg.reward, 750, 0, 25000)), math.floor(setting(goal_cfg.all_reward, 1500, 0, 25000))
local TWO_DAYS = 2 * 86400

local function now() return msix.time.now_ms() end
local function day() return os.date("!%Y%m%d") end
local function dollars(n)
  local s = "$" .. (string.format("%d", math.floor(math.abs(n))):reverse():gsub("(%d%d%d)", "%1,"):reverse():gsub("^,", ""))
  return n < 0 and "-" .. s or s
end
local function send(session, name, data)
  local ok, err = pcall(msix.ui.send, {session = session, name = name, data = data})
  if not ok then msix.log.warn("ui.send", name, "failed:", err) end
end
local function notify(session, text) send(session, "online.notify", {text = text:sub(1, 120)}) end

-- ---- who is here ---------------------------------------------------------------------------------------------------------
local players = {}  -- session -> {id, account, name, ask = the transfer waiting for a yes}
local function enter(session, id)
  local ok, s = pcall(msix.session.get, {session = session})
  s = ok and type(s) == "table" and s or {}
  -- A lost connection comes back as a new session and the old one is never closed: one entry per character.
  for old, p in pairs(players) do if p.id == id then players[old] = nil end end
  players[session] = {id = id, account = tostring(s.account_id or id), name = tostring(s.display_name or "A player"):sub(1, 32)}
  return players[session]
end
local function session_of(id) for s, p in pairs(players) do if p.id == id then return s, p end end end

-- ---- the day's goals -------------------------------------------------------------------------------------------------------
local lines = {}
for _, line in ipairs(goal_cfg.enabled ~= false and type(goal_cfg.lines) == "table" and goal_cfg.lines or {}) do
  local out = {}
  for _, g in ipairs(type(line) == "table" and line or {}) do
    if type(g) == "table" and type(g.count) == "string" and type(g.title) == "string" then
      out[#out + 1] = {count = g.count, need = math.floor(setting(g.need, 1, 1, 1000)), title = g.title:sub(1, 48)}
    end
  end
  if #out > 0 then lines[#lines + 1] = out end
end
-- The same for everyone: one from each line, by the number of the day.
local function goals_today()
  local n, out = os.time() // 86400, {}
  for k, line in ipairs(lines) do out[k] = line[(n + k) % #line + 1] end
  return out
end
local function record_of(account, d)
  local v = msix.store.get("goals:" .. (d or day()) .. ":" .. account)
  if type(v) ~= "table" then return {n = {}, owed = {}, paid = {}} end
  for _, k in ipairs({"n", "owed", "paid"}) do if type(v[k]) ~= "table" then v[k] = {} end end
  return v
end
-- Pays what a record owes (goal -> character). What the economy did not take stays owed.
local function pay_owed(account, d, rec)
  local key = "goals:" .. d .. ":" .. account
  local paid = {}
  for goal, id in pairs(rec.owed) do
    local amount = goal == "all" and ALL_REWARD or REWARD
    local ok, err = true, nil
    if amount > 0 then
      ok, err = pcall(msix.economy.grant, {character_id = id, currency = CURRENCY, kind = "cash", amount = amount * 100,
                                           reason = "daily goal", request_key = "daily:" .. d .. ":" .. account .. ":" .. goal})
    end
    if ok then paid[#paid + 1] = {goal, id, amount} else msix.log.warn("city: a daily goal is still owed:", tostring(err)) end
  end
  if #paid == 0 then return end
  for _, p in ipairs(paid) do
    rec.owed[p[1]] = nil
    rec.paid[p[1]] = true
    local s = session_of(p[2])
    if s then notify(s, (p[1] == "all" and "All of today's goals done: +" or "Daily goal done: +") .. dollars(p[3])) end
  end
  msix.store.set(key, rec, {ttl_s = TWO_DAYS})
end
local function count(id, what, by)
  local _, p = session_of(id)
  if not p or not ENABLED or #lines == 0 then return end
  local list, d = goals_today(), day()
  local wanted = false
  for _, g in ipairs(list) do if g.count == what then wanted = true end end
  if not wanted then return end
  local rec = record_of(p.account, d)
  local open = false
  for k, g in ipairs(list) do
    if g.count == what and not rec.paid["g" .. k] and not rec.owed["g" .. k] then open = true end
  end
  if not open then return end
  rec.n[what] = (tonumber(rec.n[what]) or 0) + (by or 1)
  local done = 0
  for k, g in ipairs(list) do
    local goal = "g" .. k
    if rec.paid[goal] or rec.owed[goal] then done = done + 1
    elseif (tonumber(rec.n[g.count]) or 0) >= g.need then rec.owed[goal] = p.id; done = done + 1 end
  end
  if done == #list and not rec.paid.all and not rec.owed.all then rec.owed.all = p.id end
  msix.store.set("goals:" .. d .. ":" .. p.account, rec, {ttl_s = TWO_DAYS})
  pay_owed(p.account, d, rec)
end
msix.on("online.activity.ended", function(e, info)
  if type(info) ~= "table" or info.source ~= "online.activities" or type(e) ~= "table" or e.reason ~= "finished" then return end
  local what = e.type == "taxi" and "fares" or (type(e.type) == "string" and e.type:sub(1, 7) == "mission" and "missions") or nil
  if not what then return end
  for _, r in ipairs(type(e.results) == "table" and e.results or {}) do
    if type(r) == "table" and r.status == "finished" and (tonumber(r.cash) or 0) > 0 and type(r.character_id) == "string" then  -- paid: it was really done
      count(r.character_id, what) end
  end
end)
msix.on("online.courier.parcel", function(e, info)
  if type(e) == "table" and info.source == "online.jobs.courier" then count(e.character_id, "parcels") end
end)
msix.on("online.courier.run", function(e, info)
  if type(e) ~= "table" or info.source ~= "online.jobs.courier" then return end
  count(e.character_id, "runs")
  if e.on_time then count(e.character_id, "clean_runs") end
end)

msix.on("session.character_activated", function(e)
  if type(e) ~= "table" or type(e.session) ~= "string" or type(e.character_id) ~= "string" then return end
  local p = enter(e.session, e.character_id)
  -- What a stop left owed, today's and yesterday's.
  for _, d in ipairs({day(), os.date("!%Y%m%d", os.time() - 86400)}) do
    local rec = record_of(p.account, d)
    if next(rec.owed) then pcall(pay_owed, p.account, d, rec) end
  end
end)
local function gone(e) if type(e) == "table" and e.session then players[e.session] = nil end end
msix.on("session.character_deactivated", gone)
msix.on("session.closed", gone)

-- ---- pages of rows ---------------------------------------------------------------------------------------------------------
local function page_of(list, page)
  local pages = math.max(1, math.ceil(#list / ROWS))
  page = math.floor(setting(page, 1, 1, pages))
  local rows = {}
  for n = (page - 1) * ROWS + 1, math.min(#list, page * ROWS) do rows[#rows + 1] = list[n] end
  return {rows = rows, page = page, pages = pages}
end
local function whole(v) return math.tointeger(tonumber(v)) end
local function balance(id, kind)
  local ok, a = pcall(msix.economy.balance, {character_id = id, currency = CURRENCY, kind = kind})
  if not ok or type(a) ~= "table" then return 0, nil end
  return math.floor((tonumber(a.balance) or 0) / 100), a.account_id
end
-- Another resource's answer; {refused = "code: sentence"} is its no.
local function ask(resource, name, ...)
  local r = msix.resources.call(resource, name, ...)
  if type(r) == "table" and type(r.refused) == "string" then error(r.refused, 0) end
  return r
end
local tabs = {}
local open_page  -- (session, tab): below

-- ---- homes and businesses: their own resources answer -----------------------------------------------------------------------
local function passed_on(resource)
  return {view = function(c) return ask(resource, "city_view", c) end,
          act = function(c) return ask(resource, "city_act", c) end}
end
tabs.homes, tabs.business = passed_on("online.property"), passed_on("online.business")
do
  local view, act = tabs.homes.view, tabs.homes.act
  function tabs.homes.view(c)
    local r = view(c)
    if HOMES_PAGE ~= "" and (c.sub or "") == "" and (r.page or 1) == 1 then
      table.insert(r.rows, 1, {id = "new", title = "New homes", text = "", right = "", acts = {{a = "new", label = "Open"}}})
    end
    return r
  end
  function tabs.homes.act(c)
    if c.action ~= "new" then return act(c) end
    send(c.session, "online.page.open", {page = HOMES_PAGE})
    return {}
  end
end

-- ---- jobs --------------------------------------------------------------------------------------------------------------------
-- online.underworld (the street jobs, optional: no dependency) runs here: it says so when this resource starts, and the
-- server tells when it starts or stops later. It learns the same about this page.
local STREET = "online.underworld"
local street_here = false
msix.on("online.underworld.here", function(_, info) if type(info) == "table" and info.source == STREET then street_here = true end end)
msix.on("resource.started", function(e)
  if type(e) == "table" and e.id == STREET then
    street_here = true
    if ENABLED then msix.emit("online.city.here", {}) end
  end
end)
msix.on("resource.stopped", function(e) if type(e) == "table" and e.id == STREET then street_here = false end end)
local rob_here = false  -- online.robberies runs here and is on: it says so at its start and at ours
msix.on("online.robberies.here", function(_, info) if type(info) == "table" and info.source == "online.robberies" then rob_here = true end end)
msix.on("resource.stopped", function(e) if type(e) == "table" and e.id == "online.robberies" then rob_here = false end end)
local jobs = {}
for _, j in ipairs(type(cfg.jobs) == "table" and cfg.jobs or {}) do
  local at = type(j.at) == "table" and type(j.at.x) == "number" and type(j.at.y) == "number" and type(j.at.z) == "number" and j.at or nil
  jobs[#jobs + 1] = {title = tostring(j.title or "Job"):sub(1, 40), text = tostring(j.text or ""):sub(1, 80), pay = tostring(j.pay or ""):sub(1, 24), at = at}
end
local DUTY = {courier = "online.jobs.courier", taxi = "online.jobs.taxi"}
tabs.jobs = {act = function(c)
  if c.action == "start" or c.action == "stop" then
    local job = DUTY[c.id] or error("invalid: no such job", 0)
    local r = ask(job, "duty", c.session, c.action == "start")
    return {text = type(r) == "string" and r or (c.action == "start" and "On duty. Fares come to you." or "Off duty."), close = c.action == "start"}
  end
  if c.action == "gps" then
    local j = jobs[whole(c.id) or 0]
    if not j or not j.at then error("invalid: no such place", 0) end
    send(c.session, "online.objective", {text = "Go to " .. j.title, x = j.at.x, y = j.at.y, z = j.at.z})
    return {text = "GPS route to " .. j.title .. " set.", close = true}
  end
  if c.action == "street" and STREET_PAGE ~= "" then
    send(c.session, "online.page.open", {page = STREET_PAGE})
    return {}
  end
  error("invalid: no such action", 0)
end}
function tabs.jobs.view(c)
  local list = {}
  local function duty_row(id, title, text, pay)
    local ok, s = pcall(msix.resources.call, DUTY[id], "status", c.session)
    if not ok or type(s) ~= "table" or s.enabled == false then return end
    list[#list + 1] = {id = id, title = title, text = s.duty and (s.parcel and "Parcel " .. (s.parcel + 1) .. " of " .. s.parcels or "On duty") or text,
                       right = pay, hot = s.duty or nil, acts = {s.duty and {a = "stop", label = "Stop"} or {a = "start", label = "Start"}}}
  end
  duty_row("courier", "Courier", "Deliver parcels. Any car or bike", "$75 to $240")
  duty_row("taxi", "Taxi", "Drive people. Any car", "$90 to $300")
  for n, j in ipairs(jobs) do
    list[#list + 1] = {id = tostring(n), title = j.title, text = j.text, right = j.pay, acts = j.at and {{a = "gps", label = "Route"}} or {}}
  end
  -- The game's own robberies, shared (online.robberies, optional): nothing to start here, only that they pay.
  if rob_here then
    list[#list + 1] = {id = "rob", title = "Robberies", text = "Rob a shop, a jeweller or a bank. Get away", right = "$1,000 to $250,000", info = true, acts = {}}
  end
  if STREET_PAGE ~= "" and street_here then
    list[#list + 1] = {id = "street", title = "Street work", text = "Pays more. The police know", right = "", acts = {{a = "street", label = "Open"}}}
  end
  return page_of(list, c.page)
end

-- ---- goals -------------------------------------------------------------------------------------------------------------------
tabs.goals = {act = function() error("invalid: no such action", 0) end}
function tabs.goals.view(c)
  local rows = {}
  if #lines > 0 then
    local rec, left = record_of(c.account), 86400 - os.time() % 86400
    local all = true
    for k, g in ipairs(goals_today()) do
      local done = rec.paid["g" .. k] or rec.owed["g" .. k]
      all = all and done
      rows[#rows + 1] = {id = "g" .. k, title = g.title, text = done and "Paid" or math.min(g.need, tonumber(rec.n[g.count]) or 0) .. " of " .. g.need,
                         right = done and "Done" or dollars(REWARD), hot = done and true or nil, info = true, acts = {}}
    end
    rows[#rows + 1] = {id = "all", title = "All three", text = string.format("New goals in %d h %02d min", left // 3600, left % 3600 // 60),
                       right = all and "Done" or dollars(ALL_REWARD), hot = all and true or nil, info = true, acts = {}}
  end
  return {rows = rows, page = 1, pages = 1, empty = "No goals today."}
end

-- ---- bank --------------------------------------------------------------------------------------------------------------------
local serial = 0
local function key_for(c, what)  -- never used twice, also after a restart
  serial = serial + 1
  return string.format("city:%s:%s:%d:%d:%d", what, c.character_id, os.time(), now(), serial)
end
local function day_used(what, account) return tonumber(msix.store.get(what .. ":" .. day() .. ":" .. account)) or 0 end
local function sends_a_day(c)
  local ok, p = pcall(msix.resources.call, "online.progression", "profile", c.character_id)
  if ok and type(p) == "table" and p.progression and (tonumber(p.rank) or 0) < SEND.rank then return math.min(SEND.sent, SEND.new), true end
  return SEND.sent, false
end
local function amount_arg(c, lo, hi)
  local n = whole(c.amount)
  if not n or n < lo then error("invalid: at least " .. dollars(lo), 0) end
  if n > hi then error("invalid: at most " .. dollars(hi), 0) end
  return n
end
local function economy_said(err)
  err = tostring(err)
  if err:find("insufficient%-funds") then error("insufficient_funds: you do not have that much", 0) end
  if err:find("limit") then error("invalid: that is more than an account can hold or move", 0) end
  msix.log.warn("city: the economy refused:", err)
  error("failed: the bank could not do that. Check your balance before you try again", 0)
end
-- Runs fn with n counted as sent and received today: reserved first, given back when it fails (or says it did nothing).
local function counted(from, to, n, fn)
  local sent, got = "sent:" .. day() .. ":" .. from, "got:" .. day() .. ":" .. to
  msix.store.incr(sent, n, {ttl_s = TWO_DAYS})
  local ok, r = pcall(msix.store.incr, got, n, {ttl_s = TWO_DAYS})
  local reserved, done = ok, false
  if ok then ok, r = pcall(fn) end
  done = ok and not (type(r) == "table" and r.ask)
  if not done then
    pcall(msix.store.incr, sent, -n, {ttl_s = TWO_DAYS})
    if reserved then pcall(msix.store.incr, got, -n, {ttl_s = TWO_DAYS}) end
  end
  return ok, r
end
-- A home bought for more than its own price: what is above it is money given to the seller, inside the same limits.
do
  local act = tabs.homes.act
  function tabs.homes.act(c)
    if c.action ~= "buy" and c.action ~= "accept" then return act(c) end
    local q = ask("online.property", "city_quote", c)
    local over = type(q) == "table" and math.floor(tonumber(q.over) or 0) or 0
    if over <= 0 then return act(c) end
    local a_day, new = sends_a_day(c)
    local left = math.max(0, a_day - day_used("sent", c.account))
    if over > left then
      error("unavailable: that is " .. dollars(over) .. " above the home's own price. You can give " .. dollars(left) .. " more today" ..
            (new and ". More from rank " .. SEND.rank or ""), 0)
    end
    if day_used("got", tostring(q.account)) + over > SEND.received then error("unavailable: the seller cannot receive that much today", 0) end
    if not c.sure then return act(c) end
    local ok, r = counted(c.account, tostring(q.account), over, function() return act(c) end)
    if not ok then error(r, 0) end
    return r
  end
end
local bank = {}
local function move(c, from, call, words)
  local have = balance(c.character_id, from)
  if have < 1 then error("insufficient_funds: there is nothing in your " .. from, 0) end
  if c.amount == nil then
    return {input = {title = words[1], text = words[2] .. dollars(have) .. ".", min = 1, max = have, value = have}}
  end
  local n = amount_arg(c, 1, have)
  local ok, err = pcall(call, {character_id = c.character_id, currency = CURRENCY, amount = n * 100, request_key = key_for(c, from)})
  if not ok then economy_said(err) end
  return {text = dollars(n) .. words[3]}
end
function bank.deposit(c) return move(c, "cash", msix.economy.deposit, {"Deposit", "You carry ", " is in the bank."}) end
function bank.withdraw(c) return move(c, "bank", msix.economy.withdraw, {"Withdraw", "In the bank: ", " in your pocket."}) end
function bank.send(c)
  if not SEND.on then error("unavailable: players cannot send money on this server", 0) end
  local me, to = players[c.session], players[tostring(c.id)]
  if not to or to.id == c.character_id then error("not_found: that player left", 0) end
  local a_day, new = sends_a_day(c)
  local left = a_day - day_used("sent", c.account)
  if left < SEND.min then
    error("unavailable: you sent " .. dollars(a_day) .. " today" .. (new and ". More from rank " .. SEND.rank or ". More tomorrow"), 0)
  end
  local have = balance(c.character_id, "bank")
  if have < SEND.min then error("insufficient_funds: money is sent from the bank. Deposit first", 0) end
  local most = math.min(SEND.max, left, have)
  if c.amount == nil then
    return {input = {title = "Send to " .. to.name, text = "From your bank, at most " .. dollars(most) .. ".", min = SEND.min, max = most,
                     value = math.min(1000, most)}}
  end
  local n = amount_arg(c, SEND.min, most)
  -- One yes sends once: the question is remembered here, not on the page.
  local asked = me.ask
  me.ask = nil
  if not (c.sure == true and asked and asked.to == to.id and asked.n == n and now() - asked.t < CONFIRM_MS) then
    me.ask = {to = to.id, n = n, t = now()}
    return {ask = {title = "Send " .. dollars(n), text = "To " .. to.name .. ". You cannot take it back.", amount = n, ok = "Send"}}
  end
  if day_used("got", to.account) + n > SEND.received then error("unavailable: " .. to.name .. " cannot receive that much today", 0) end
  local ok, err = counted(c.account, to.account, n, function()
    msix.economy.transfer({from_character = c.character_id, from_kind = "bank", to_character = to.id, to_kind = "bank", currency = CURRENCY,
                           amount = n * 100, reason = "sent to a player", request_key = key_for(c, "send")})
  end)
  if not ok then economy_said(err) end
  msix.log.info("city: sent", n, "from", c.character_id, "to", to.id)
  notify(c.id, me.name .. " sent you " .. dollars(n) .. ". It is in your bank.")
  return {text = dollars(n) .. " sent to " .. to.name .. ".", go = {sub = ""}}
end
-- The ledger's words for players. A reason is ours ("home sold to a player:<id>") or another resource's.
local function line_of(l)
  local reason = tostring(l.reason or l.kind or ""):gsub("^staff:.*", "server staff"):gsub(":.*", ""):gsub("[%c<>]", "")
  if reason == "" then reason = "payment" end
  return (reason:sub(1, 40):gsub("^%l", string.upper))
end
tabs.bank = {act = function(c)
  local fn = type(c.action) == "string" and bank[c.action] or error("invalid: no such action", 0)
  return fn(c)
end}
function tabs.bank.view(c)
  if c.sub == "send" then
    local list = {}
    for s, p in pairs(players) do
      if p.id ~= c.character_id then list[#list + 1] = {id = s, title = p.name, text = "", right = "", acts = {{a = "send", label = "Send"}}} end
    end
    table.sort(list, function(a, b) if a.title ~= b.title then return a.title < b.title end return a.id < b.id end)
    local out = page_of(list, c.page)
    out.back, out.title, out.empty = true, "Send money", "Nobody else is here."
    return out
  end
  if c.sub == "log" then
    local list = {}
    for _, kind in ipairs({"bank", "cash"}) do
      local _, account = balance(c.character_id, kind)
      local ok, got = false, nil
      if type(account) == "string" and account ~= "" then ok, got = pcall(msix.economy.ledger, {account_id = account, limit = 15}) end
      for _, l in ipairs(ok and type(got) == "table" and got or {}) do
        list[#list + 1] = {t = tonumber(l.time) or 0, n = #list, title = line_of(l), text = kind == "bank" and "Bank" or "Cash",
                           right = ((tonumber(l.delta) or 0) > 0 and "+" or "") .. dollars((tonumber(l.delta) or 0) / 100), hot = (tonumber(l.delta) or 0) > 0 or nil}
      end
    end
    table.sort(list, function(a, b) if a.t ~= b.t then return a.t > b.t end return a.n < b.n end)
    for n, l in ipairs(list) do l.id, l.acts, l.info, l.t, l.n = "l" .. n, {}, true, nil, nil end
    local out = page_of(list, c.page)
    out.back, out.title, out.empty = true, "Payments", "No payments yet."
    return out
  end
  local rows = {}
  rows[1] = {id = "cash", title = "Cash", text = "", right = dollars(balance(c.character_id, "cash")), acts = {{a = "deposit", label = "Deposit"}}}
  rows[2] = {id = "bank", title = "Bank", text = "", right = dollars(balance(c.character_id, "bank")), acts = {{a = "withdraw", label = "Withdraw"}}}
  if SEND.on then
    rows[3] = {id = "send", title = "Send money", text = dollars(math.max(0, (sends_a_day(c)) - day_used("sent", c.account))) .. " left today", right = "",
               acts = {{go = "send", label = "To a player"}}}
  end
  rows[#rows + 1] = {id = "log", title = "Payments", text = "", right = "", acts = {{go = "log", label = "Open"}}}
  return {rows = rows, page = 1, pages = 1, empty = ""}
end

-- ---- here: what the player can do where they are, then the sections --------------------------------------------------------------
local HERE_ROWS = 4
tabs.here = {act = function() error("invalid: no such action", 0) end}
function tabs.here.view(c)
  local rows, notes = {}, {}
  local function now_of(tab, resource)
    local ok, r = pcall(ask, resource, "city_now", {character_id = c.character_id, session = c.session, name = c.name, account = c.account})
    if not ok then
      if not tostring(r):match("^[a-z_%-]+: ") then msix.log.warn("city:", resource, "did not say what is here:", tostring(r)) end
      return
    end
    if type(r) ~= "table" then return end
    notes[tab] = r.note
    for _, row in ipairs(type(r.rows) == "table" and r.rows or {}) do
      if #rows < HERE_ROWS then
        for _, a in ipairs(row.acts or {}) do a.tab, a.id = tab, row.id end
        row.id = tab .. ":" .. row.id
        rows[#rows + 1] = row
      end
    end
  end
  now_of("homes", "online.property")
  now_of("business", "online.business")
  now_of("jobs", "online.jobs.courier")
  local okt, taxi = pcall(msix.resources.call, DUTY.taxi, "status", c.session)
  if okt and type(taxi) == "table" and taxi.duty and #rows < HERE_ROWS then
    rows[#rows + 1] = {id = "jobs:taxi", title = "Taxi", text = "On duty", right = "", hot = true, acts = {{a = "stop", label = "Stop", tab = "jobs", id = "taxi"}}}
  end
  local here = #rows
  local function section_row(tab, title, note) rows[#rows + 1] = {id = tab, title = title, text = "", right = note or "", acts = {{open = tab, label = "Open"}}} end
  section_row("homes", "Homes", notes.homes)
  section_row("business", "Businesses", notes.business)
  section_row("jobs", "Jobs")
  if #lines > 0 then
    local rec, done = record_of(c.account), 0
    for k in ipairs(goals_today()) do if rec.paid["g" .. k] or rec.owed["g" .. k] then done = done + 1 end end
    section_row("goals", "Today", done .. " of " .. #lines .. " done")
  end
  section_row("bank", "Bank", dollars(balance(c.character_id, "bank")))
  return {rows = rows, page = 1, pages = 1, here = here, empty = ""}
end

-- ---- serving the page ----------------------------------------------------------------------------------------------------------
local CODES = {invalid = true, not_found = true, unavailable = true, already = true, too_many = true, too_fast = true, insufficient_funds = true,
               not_owner = true, busy = true, failed = true, no_session = true, not_permitted = true}
local function serve(method, command, fn)
  msix.commands.register(command, "UI method " .. method, function()
    local call = msix.ui.call()
    if not call.character_id then return msix.ui.error("no_character", "Choose a character first") end
    if not ENABLED then return msix.ui.error("unavailable", "Not on this server") end
    local p = players[call.session]
    if not p or p.id ~= call.character_id then p = enter(call.session, call.character_id) end
    local q = type(call.params) == "table" and call.params or {}
    local tab = tabs[type(q.tab) == "string" and q.tab or "here"]
    if not tab then return msix.ui.error("invalid", "No such page") end
    local c = {session = call.session, character_id = call.character_id, account = p.account, name = p.name, sub = type(q.sub) == "string" and q.sub or nil,
               page = tonumber(q.page), action = q.action, id = q.id, amount = q.amount, sure = q.sure == true}
    local ok, r = pcall(fn, tab, c)
    if ok then return r end
    local code, text = tostring(r):match("^([a-z_%-]+): (.*)$")
    code = code and code:gsub("%-", "_")
    if code and CODES[code] then return msix.ui.error(code, (text:gsub("^%l", string.upper))) end
    error(r, 0)
  end)
  msix.ui.register_method({method = method, command = command})
end
serve("online.city.view", "city-view", function(tab, c)
  local r = tab.view(c)
  r.cash, r.bank = balance(c.character_id, "cash"), balance(c.character_id, "bank")
  return r
end)
serve("online.city.act", "city-act", function(tab, c) return tab.act(c) end)

local wanted = {}  -- session -> the tab /city named, for the page's next first view
function open_page(session, tab)
  wanted[session] = tab
  local ok, err = pcall(msix.ui.send, {session = session, name = "online.page.open", data = {page = PAGE}})
  if not ok then error("no-session: " .. tostring(err), 0) end
end
msix.commands.register("city", "city <session> [homes | business | jobs | goals | bank]: open the city page", function(args)
  local session, tab = args[1], args[2]
  if type(session) ~= "string" or session == "" then error("invalid: city <session>", 0) end
  if not ENABLED then error("unavailable: there is no city page on this server", 0) end
  if tab and (tab == "here" or not tabs[tab]) then error("invalid: homes, business, jobs, goals or bank", 0) end
  open_page(session, tab)
  return "Opening City."
end)
msix.on("online.city.open", function(e, info)
  if type(e) ~= "table" or type(info) ~= "table" or info.source ~= "online.business" or not ENABLED or not tabs[e.tab] then return end
  pcall(open_page, tostring(e.session), e.tab)
end)
msix.on("online.property.confirmed", function(e, info)
  if type(e) ~= "table" or type(info) ~= "table" or info.source ~= "online.property" or not ENABLED then return end
  local p = players[e.session]
  if not p or p.id ~= e.character_id then return end
  local ok, r = pcall(tabs.homes.act, {session = e.session, character_id = p.id, account = p.account, name = p.name, action = e.action, id = e.id,
                                       amount = e.amount, sure = true})
  local text = ok and type(r) == "table" and (r.text or r.ask and "The price changed") or tostring(r):match("^[a-z_%-]+: (.*)$")
  if not text then msix.log.warn("city: a confirmed purchase failed:", tostring(r)) end
  notify(e.session, (text or "Something went wrong"):gsub("^%l", string.upper))
end)

-- ---- cash machines -----------------------------------------------------------------------------------------------------------
-- The game looks for the nearest machine by its model: the server cannot check it, and need not (the page and /city bank
-- open the same bank anywhere).
local ATM = type(section("atm").models) == "table" and section("atm").models or {}
if ENABLED and #ATM > 0 then
  local prompts = require("prompt").new(function(session, _, option)
    if option == "bank" then pcall(open_page, session, "bank") end
  end)
  local function offer(session)
    local want = {}
    for n = 1, math.min(#ATM, 40), 8 do  -- a prompt takes 8 models
      want["city:atm" .. n] = {models = {table.unpack(ATM, n, math.min(#ATM, n + 7))}, radius = 1.5, title = "Cash machine", options = {{id = "bank", label = "Bank"}}}
    end
    if players[session] then prompts.sync(session, want) end
  end
  msix.timer.every(5000, function() for session in pairs(players) do offer(session) end end)
  msix.on("session.closed", function(e) if type(e) == "table" and e.session then prompts.drop(e.session) end end)
  msix.on("session.character_deactivated", function(e) if type(e) == "table" and e.session then prompts.drop(e.session) end end)
end
serve("online.city.start", "city-start", function(_, c)
  local tab = wanted[c.session]
  wanted[c.session] = nil
  return {tab = tab}
end)
msix.emit("online.city.ready", {})  -- online.property names this page only when it is here
msix.log.info("city page:", #lines, "goals a day,", #jobs, "jobs listed")
