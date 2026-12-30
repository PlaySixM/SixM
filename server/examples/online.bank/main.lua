-- online.bank: staff money for SixM Online (12-17).
--
--   money-give <session> <player> <amount> [cash|bank] [reason...]   adds money to a player's cash (default) or bank
--   money-take <session> <player> <amount> [cash|bank] [reason...]   takes it away (never below zero)
--   money <session> [player]                                         cash and bank of a player (staff) or yourself
--
-- <player> is "me", a session number, a character id, or a player's name (or its start). <amount> is dollars:
-- 2500, $2,500, 2.5k, 1m. Allowed for operators in staff_roles and players whose roles hold `permission`.
-- It is the same account (msix.economy, USD cash/bank) that homes, cars, races, missions and jobs pay from and into.
-- Every change is in the economy ledger as "staff:<staff account>[: reason]" with a unique request key.
local cfg = msix.config or {}
local CURRENCY = cfg.currency or "USD"
local MAX = math.max(1, math.floor(tonumber(cfg.max_amount) or 10000000))
local staff = {}
for _, r in ipairs(cfg.staff_roles or {"owner"}) do staff[r] = true end

local function dollars(cents)
  local n = math.floor(math.abs(cents) / 100)
  local s = tostring(n):reverse():gsub("(%d%d%d)", "%1,"):reverse():gsub("^,", "")
  return (cents < 0 and "-$" or "$") .. s
end
local function notify(session, text) pcall(msix.ui.send, {session = session, name = "online.notify", data = {text = text}}) end

local function may(session)
  local ok, st = pcall(msix.players.status, {session = session})
  if ok and type(st) == "table" and staff[st.role or ""] then return true, st.role end
  local ok2, yes = pcall(msix.players.allowed, {session = session, permission = cfg.permission or "sixm.money"})
  return ok2 and yes == true, "permission"
end

-- "2500", "$2,500", "2.5k", "1m" -> whole dollars, or nil
local function parse_amount(v)
  if type(v) ~= "string" then return nil end
  local t = v:lower():gsub("[%$,_]", "")
  local num, unit = t:match("^(%d+%.?%d*)([km]?)$")
  if not num then return nil end
  local n = tonumber(num) * (unit == "k" and 1000 or unit == "m" and 1000000 or 1)
  n = math.floor(n)
  if n < 1 then return nil end
  return n
end

local function sessions()
  local ok, list = pcall(msix.session.list)
  return ok and type(list) == "table" and list or {}
end
local function find(caller, query)
  if not query or query == "" or query == "me" then
    for _, s in ipairs(sessions()) do if tostring(s.session) == tostring(caller) then return s end end
    error("no_character: choose a character first", 0)
  end
  local q = query:lower()
  local exact, starts = {}, {}
  for _, s in ipairs(sessions()) do
    if s.character_id then  -- players still choosing a character are not targets
      if tostring(s.session) == query or s.character_id == query then return s end
      local name = (s.display_name or ""):lower()
      if name == q then exact[#exact + 1] = s elseif name:sub(1, #q) == q then starts[#starts + 1] = s end
    end
  end
  if #exact == 1 then return exact[1] end
  if #exact > 1 then error("ambiguous: " .. #exact .. " players are called '" .. query .. "', use their session number", 0) end
  if #starts == 1 then return starts[1] end
  if #starts > 1 then error("ambiguous: more than one player starts with '" .. query .. "', use more of the name or their session number", 0) end
  error("not_found: no player in the world matches '" .. query .. "'", 0)
end

local function balance(id, kind)
  local ok, a = pcall(msix.economy.balance, {character_id = id, currency = CURRENCY, kind = kind})
  return ok and type(a) == "table" and (tonumber(a.balance) or 0) or 0
end

-- Unique per change: the wall-clock time and a counter, so a reset or restored store can never reuse a key the economy has kept
-- (a reused key would replay silently and move nothing).
local function next_key(staff_account, target)
  local n = (msix.store.get("seq") or 0) + 1
  msix.store.set("seq", n)
  return "staff:" .. tostring(staff_account) .. ":" .. tostring(target) .. ":" .. tostring(os.time()) .. ":" .. n
end

local function change(args, sign)
  local session = args[1]
  local ok_staff = may(session)
  if not ok_staff then error("forbidden: only the server owner (or roles with sixm.money) can change money", 0) end
  local target = find(session, args[2])
  if not target.character_id then error("no_character: that player has no character in the world", 0) end
  local amount = parse_amount(args[3])
  if not amount then error("invalid: give an amount in dollars, e.g. 25000, 2.5k or 1m", 0) end
  if amount > MAX then error("invalid: at most " .. dollars(MAX * 100) .. " in one go (the server's limit per transaction)", 0) end
  local kind = (args[4] == "bank" or args[4] == "cash") and args[4] or "cash"
  local reason_from = (args[4] == "bank" or args[4] == "cash") and 5 or 4
  local reason = table.concat(args, " ", reason_from)
  local me
  for _, s in ipairs(sessions()) do if tostring(s.session) == tostring(session) then me = s end end
  local who = me and (me.account_id or me.display_name) or tostring(session)
  local req = {character_id = target.character_id, currency = CURRENCY, kind = kind, amount = amount * 100,
               reason = "staff:" .. tostring(who) .. (reason ~= "" and (": " .. reason) or ""),
               request_key = next_key(who, target.character_id)}
  local result
  if sign > 0 then
    result = msix.economy.grant(req)
  else
    local have = balance(target.character_id, kind)
    if have <= 0 then error("insufficient_funds: they have no " .. kind .. " to take", 0) end
    req.amount = math.min(req.amount, have)
    result = msix.economy.take(req)
  end
  if type(result) == "table" and result.replayed then
    error("failed: the economy saw this change before and moved nothing; run the command again", 0)
  end
  local now = balance(target.character_id, kind)
  msix.log.info("bank:", who, sign > 0 and "gave" or "took", dollars(req.amount), kind, sign > 0 and "to" or "from",
                target.character_id, "now", dollars(now))
  if tostring(target.session) ~= tostring(session) then
    notify(target.session, (sign > 0 and "You received ~g~" or "~r~") .. dollars(req.amount) .. "~s~ " ..
           (sign > 0 and "in " or "was taken from your ") .. kind .. " from the server staff.")
  end
  return (sign > 0 and "Gave " or "Took ") .. dollars(req.amount) .. " " .. kind .. (sign > 0 and " to " or " from ") ..
         (target.display_name or target.character_id) .. ". Their " .. kind .. " is now " .. dollars(now) .. "."
end

msix.commands.register("money-give", "money-give <session> <player|me> <amount> [cash|bank] [reason]: staff only, adds money", function(args)
  return change(args, 1)
end)
msix.commands.register("money-take", "money-take <session> <player|me> <amount> [cash|bank] [reason]: staff only, takes money", function(args)
  return change(args, -1)
end)
-- Next to roleplay.core, which has a /money of its own, the bank works without this one.
local registered, why = pcall(msix.commands.register, "money", "money <session> [player]: cash and bank (another player's: staff only)", function(args)
  local session = args[1]
  local target = find(session, args[2])
  if args[2] and args[2] ~= "me" and tostring(target.session) ~= tostring(session) and not may(session) then
    error("forbidden: only staff can see another player's money", 0)
  end
  if not target.character_id then error("no_character: choose a character first", 0) end
  return (target.display_name or "You") .. ": cash " .. dollars(balance(target.character_id, "cash")) ..
         ", bank " .. dollars(balance(target.character_id, "bank"))
end)
if not registered then
  if not tostring(why):find("already registered", 1, true) then error(why, 0) end
  msix.log.warn("/money is another resource's here, so online.bank does not add it: " .. tostring(why))
end

-- Welcome money (2026-12-17): every character gets welcome_cash once per welcome_round, the first time it comes
-- into the world after the round starts: new players on their first join, existing players on their first join after
-- this update. A new round (another welcome_round) gives everyone the welcome again. The grant's request key
-- ("welcome:<round>:<character>") makes it once per character and round even after a crash or a second server.
local WELCOME = math.floor(tonumber(cfg.welcome_cash) or 0)
local ROUND = tostring(cfg.welcome_round or "")
if WELCOME > 0 and ROUND ~= "" then
  msix.on("session.character_activated", function(e)
    if not e.session or not e.character_id or e.resumed then return end
    local mark = "welcome:" .. ROUND .. ":" .. tostring(e.character_id)
    if msix.store.get(mark) then return end
    local ok, result = pcall(msix.economy.grant, {character_id = e.character_id, currency = CURRENCY, kind = "cash",
      amount = WELCOME * 100, reason = "welcome money (" .. ROUND .. ")", request_key = mark})
    if not ok then msix.log.warn("bank: welcome money for", e.character_id, "failed:", tostring(result)) return end
    msix.store.set(mark, true)
    if type(result) == "table" and result.replayed then return end
    msix.log.info("bank: welcome money", dollars(WELCOME * 100), "to", e.character_id, "round", ROUND)
    notify(e.session, "Welcome to SixM Online: ~g~" .. dollars(WELCOME * 100) .. "~s~ added to your cash.")
  end)
end
