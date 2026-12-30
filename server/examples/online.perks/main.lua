-- online.perks: a badge and a daily gift for the accounts that the SixM account service names (docs/SIXM_ONLINE.md "Perks").
--
-- msix.players.perks{session} is the join token's word: {holder = since when (Unix seconds), badge = false: hidden}. It
-- belongs to the connection, so a change counts from the player's next join.
--
-- Badge: online.chat draws it. This resource sends it who has one, as the whole list each time:
--   online.perks.badge {text, color, sessions = {session, ...}}
-- Gift: once per account and UTC day, after gift_after_hours without a break. One record per account and day
-- ("gift:<day>:<account>": character, amount, paid), written before the payment. The payment's key is
-- perks:<day>:<account>, so a second try, character, session or server start pays nothing more.
-- Command: /perks says what you have.
local cfg = msix.config or {}
if cfg.enabled ~= true then
  msix.log.info("perks: off (enabled = false in config.toml)")
  return
end
local CHAT = "online.chat"
local CURRENCY = type(cfg.currency) == "string" and cfg.currency or "USD"
local function whole(v, default, high)
  if type(v) ~= "number" or v ~= v then return default end
  return math.floor(math.max(0, math.min(high, v)))
end
local GIFT = whole(cfg.gift, 10000, 25000)
local AFTER_S = whole(cfg.gift_after_hours, 24, 24 * 365) * 3600
local BADGE = cfg.badge ~= false and type(cfg.badge_text) == "string" and cfg.badge_text:upper():match("^[A-Z0-9][A-Z0-9 ]*$") or nil
if BADGE and #BADGE > 12 then BADGE = nil end
if cfg.badge ~= false and not BADGE then msix.log.warn("perks: badge_text is 1 to 12 letters, digits or spaces: no badge") end
local LINK = type(cfg.link) == "string" and cfg.link:gsub("[%c~]", ""):sub(1, 100) or ""
local SETTLE_S = whole(cfg.gift_after_join_s, 60, 3600)
local KEEP_S, RETRY_S = 2 * 86400, 600

local function day_of(t) return os.date("!%Y%m%d", t) end
local function dollars(n)
  return "$" .. (string.format("%d", n):reverse():gsub("(%d%d%d)", "%1,"):reverse():gsub("^,", ""))
end
local function span(s)
  local minutes = math.max(1, math.ceil(s / 60))
  if minutes < 60 then return minutes .. " min" end
  return string.format("%d h %02d min", minutes // 60, minutes % 60)
end

-- ---- who is here -----------------------------------------------------------------------------------------------------
local players = {}  -- session -> {id, account, since, badge, settled = the day whose gift is done, after = not before}
local function badges()
  if not BADGE then return end
  local sessions = {}
  for session, p in pairs(players) do if p.badge then sessions[#sessions + 1] = session end end
  table.sort(sessions)
  msix.emit("online.perks.badge", {text = BADGE, color = cfg.badge_color, sessions = sessions})
end

-- ---- the daily gift --------------------------------------------------------------------------------------------------
local function pay(account, day, record)
  local ok, err = pcall(msix.economy.grant, {character_id = record.id, currency = CURRENCY, kind = "cash", amount = record.amount * 100,
                                             reason = "daily gift", request_key = "perks:" .. day .. ":" .. account})
  if not ok then return false, err end
  record.paid = true
  msix.store.set("gift:" .. day .. ":" .. account, record, {ttl_s = KEEP_S})
  for session, p in pairs(players) do
    if p.id == record.id then
      pcall(msix.ui.send, {session = session, name = "online.notify", data = {text = "Daily gift: +" .. dollars(record.amount)}})
    end
  end
  return true
end
local function gift(p)
  local t = os.time()
  local today = day_of(t)
  if p.settled == today or t < p.after then return end
  local record = msix.store.get("gift:" .. today .. ":" .. p.account)
  if type(record) ~= "table" then
    if GIFT == 0 or not p.since or t < p.since + AFTER_S then return end
    record = {id = p.id, amount = GIFT}
    msix.store.set("gift:" .. today .. ":" .. p.account, record, {ttl_s = KEEP_S})
  end
  local ok, err = record.paid, nil
  if not ok then ok, err = pay(p.account, today, record) end
  if ok then
    p.settled = today
  else  -- a full wallet, for example: the record keeps it, and it is tried again later
    if not p.warned then msix.log.warn("perks: a daily gift could not be paid yet:", tostring(err)) end
    p.warned, p.after = true, t + RETRY_S
  end
end
local function yesterday(p)  -- what a server stop or a full wallet left
  p.checked = true
  local day = day_of(os.time() - 86400)
  local record = msix.store.get("gift:" .. day .. ":" .. p.account)
  if type(record) == "table" and not record.paid then pay(p.account, day, record) end
end

-- ---- coming and going ------------------------------------------------------------------------------------------------
local function enter(session, id)
  local ok, s = pcall(msix.session.get, {session = session})
  local got, perks = pcall(msix.players.perks, {session = session})
  perks = got and type(perks) == "table" and perks or {}
  -- A lost connection comes back as a new session and the old one may never be closed: one entry per character.
  for old, p in pairs(players) do if p.id == id then players[old] = nil end end
  local since = math.tointeger(perks.holder)
  local p = {id = id, account = tostring(ok and type(s) == "table" and s.account_id or id), since = since, badge = since ~= nil and perks.badge ~= false,
             after = os.time() + SETTLE_S}  -- the game is still loading: its player would miss the message
  players[session] = p
  badges()
end
msix.on("session.character_activated", function(e)
  if type(e) == "table" and type(e.session) == "string" and type(e.character_id) == "string" then enter(e.session, e.character_id) end
end)
local function gone(e)
  if type(e) ~= "table" or not players[e.session] then return end
  local had = players[e.session].badge
  players[e.session] = nil
  if had then badges() end
end
msix.on("session.character_deactivated", gone)
msix.on("session.closed", gone)
msix.on("resource.started", function(e) if type(e) == "table" and e.id == CHAT then badges() end end)
msix.timer.every(30000, function()  -- just joined, a new UTC day, or the hours are full
  for _, p in pairs(players) do
    if not p.checked and os.time() >= p.after then yesterday(p) end
    gift(p)
  end
end)

-- ---- /perks ----------------------------------------------------------------------------------------------------------
msix.commands.register("perks", "perks <session>: your badge and daily gift", function(args)
  local p = players[args[1]]
  if not p then error("no-character: choose a character first", 0) end
  local more = LINK ~= "" and " Read about it: " .. LINK or ""
  if not p.since then
    return "You have no perks here. Some accounts get a small extra on this server; you don't need it to play." .. more
  end
  local out, t = {}, os.time()
  if BADGE then out[#out + 1] = p.badge and "Badge: " .. BADGE .. "." or "Badge: hidden." end
  if GIFT > 0 then
    local ready, midnight = p.since + AFTER_S, t - t % 86400 + 86400
    local record = msix.store.get("gift:" .. day_of(t) .. ":" .. p.account)
    local said
    if type(record) == "table" and record.paid then said = "paid today, the next one in " .. span(math.max(midnight, ready) - t)
    elseif t < ready then said = "the first one in " .. span(ready - t)
    else said = "it comes while you play" end
    out[#out + 1] = "Daily gift: " .. dollars(GIFT) .. ", " .. said .. "."
  end
  out[#out + 1] = "A change to your account counts from your next join." .. more
  return table.concat(out, " ")
end)

-- Turned on, or restarted, while people play.
local ok, list = pcall(msix.session.list)
for _, s in ipairs(ok and type(list) == "table" and list or {}) do
  if s.state == "active" and type(s.character_id) == "string" and s.character_id ~= "" then enter(s.session, s.character_id) end
end
msix.log.info("perks: on,", BADGE and "badge " .. BADGE or "no badge", "-", GIFT > 0 and "daily gift " .. dollars(GIFT) or "no gift")
