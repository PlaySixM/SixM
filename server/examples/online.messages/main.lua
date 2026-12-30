-- online.messages: texts from the server to a player, with replies that go back to the resource that sent them.
--
-- Another resource sends one (no dependency needed; nothing happens when this resource is not running):
--   msix.emit("online.messages.send", {session = s, from = "Rico", text = "Need a driver?", choices = {"Yes", "No"}, id = "job-7"})
-- and hears the answer:
--   msix.on("online.messages.reply", function(e, info)
--     if info.source ~= "online.messages" or e.resource ~= msix.resource.id then return end
--     -- e.id, e.choice (1-3), e.label, e.session, e.character_id, e.thread, e.from
--   end)
-- The sender is info.source, which the server sets, so a resource cannot take another's replies by naming itself.
--
--   online.messages.list {}                          -> {words, threads = {{key, from, last, at, unread, waiting}}}
--   online.messages.open {thread}                    -> {from, texts = {{n, text, at, choices?, answer?, open, place}}}
--   online.messages.answer {thread, n, choice}       -> the same as open
--   online.messages.route {thread, n}                -> {}
--   chat /texts                                      opens the page
--   chat /texts <1-3>                                answers the newest text that waits for one
local cfg = msix.config
local words = cfg.words or {}
local array = msix.json and msix.json.array or function(t) return t or {} end

local function whole(v, low, high, default)
  v = math.tointeger(v)
  if not v then return default end
  return math.max(low, math.min(high, v))
end
local MAX_THREADS = whole(cfg.threads, 1, 10, 10)
local MAX_TEXTS = whole(cfg.texts, 1, 8, 8)
local KEEP_S = whole(cfg.keep_days, 1, 90, 14) * 86400
local BURST, REFILL_MS = whole(cfg.burst, 1, 20, 5), whole(cfg.refill_s, 1, 60, 3) * 1000
local ENABLED = cfg.enabled ~= false
local allowed
if type(cfg.senders) == "table" and #cfg.senders > 0 then
  allowed = {}
  for _, id in ipairs(cfg.senders) do allowed[id] = true end
end
local function word(key, default) local w = words[key]; return type(w) == "string" and w ~= "" and w or default end

-- One line of plain text of at most `max` bytes, cut on a character. Quotes and backslashes would double on the wire.
local function clean(v, max)
  if type(v) ~= "string" then return nil end
  v = v:gsub("%c", " "):gsub('"', "'"):gsub("\\", "/"):gsub("~%a~", ""):gsub("^%s+", ""):gsub("%s+$", "")
  if not utf8.len(v) then return nil end
  if #v > max then
    local cut = max
    while cut > 0 and (v:byte(cut + 1) & 0xC0) == 0x80 do cut = cut - 1 end
    v = v:sub(1, cut)
  end
  return v ~= "" and v or nil
end
-- The sender's own id, which comes back with the answer: a number stays a number.
local function own_id(v)
  if type(v) == "number" then return v == v and math.abs(v) < math.huge and v or nil end
  return clean(v ~= nil and tostring(v) or nil, 64)
end

-- ---- who ------------------------------------------------------------------------------------------------------------
-- Texts belong to the character, or to the account on a server without characters.
local function owner_of(row) return row.character_id and ("c:" .. row.character_id) or ("a:" .. row.account_id) end
local function find(session, character)
  for _, row in ipairs(msix.session.list()) do
    if session and row.session == session or character and row.character_id == character then return row end
  end
end

-- ---- the inbox: one stored value per owner ----------------------------------------------------------------------------
local function load(owner) return msix.store.get("in:" .. owner) or {n = 0, threads = {}} end
local function save(owner, inbox) msix.store.set("in:" .. owner, inbox, {ttl_s = KEEP_S}) end
local function thread_of(inbox, key)
  for at, t in ipairs(inbox.threads) do if t.key == key then return t, at end end
end
local function is_open(m) return m.choices ~= nil and m.answer == nil and (not m.expires or os.time() < m.expires) end

-- ---- sending ----------------------------------------------------------------------------------------------------------
local buckets, dropped = {}, {}
local function may_send(source, owner)
  local key, now = source .. "|" .. owner, msix.time.now_ms()
  local b = buckets[key] or {left = BURST, at = now}
  buckets[key] = b
  local gained = (now - b.at) // REFILL_MS
  if gained > 0 then b.left, b.at = math.min(BURST, b.left + gained), b.at + gained * REFILL_MS end
  if b.left > 0 then b.left = b.left - 1; return true end
  if not dropped[source] or now - dropped[source] >= 60000 then
    dropped[source] = now
    msix.log.warn("texts from " .. source .. " are dropped: too many for one player at once (config: burst, refill_s)")
  end
  return false
end

local function toast(session, text)
  pcall(msix.ui.send, {session = session, name = "online.notify", data = {text = clean(text, 120)}})
end

local function choices_of(list)
  if type(list) ~= "table" then return nil end
  local out = {}
  for i = 1, 3 do
    local c = list[i]
    if type(c) == "table" then c = c.label end
    c = clean(c, 24)
    if not c then break end
    out[i] = c
  end
  return #out > 0 and out or nil
end

local function place_of(p)
  if type(p) ~= "table" then return nil end
  for _, k in ipairs({"x", "y", "z"}) do
    local v = p[k]
    if type(v) ~= "number" or v ~= v or math.abs(v) > 20000 then return nil end
  end
  return {x = p.x, y = p.y, z = p.z, name = clean(p.name, 40)}
end

local function receive(e, source)
  if not ENABLED or type(e) ~= "table" then return end
  if allowed and not allowed[source] then
    msix.log.warn("a text from " .. source .. " was refused: it is not in this resource's senders")
    return
  end
  local from, text = clean(e.from, 32), clean(e.text, 240)
  if not from or not text then
    msix.log.warn("a text from " .. source .. " was refused: from and text are needed (valid UTF-8)")
    return
  end
  -- A character that is offline gets the text at the next visit; a session has to be here.
  local row = find(e.session or nil, not e.session and e.character_id or nil)
  local owner = row and owner_of(row) or (not e.session and type(e.character_id) == "string" and #e.character_id <= 64 and "c:" .. e.character_id)
  if not owner or not may_send(source, owner) then return end

  -- Threads are per sender resource: another resource using the same name gets a thread of its own.
  local key = source .. "/" .. (clean(e.thread, 32) or from)
  local inbox = load(owner)
  local t, at = thread_of(inbox, key)
  if t then table.remove(inbox.threads, at) else t = {key = key, source = source, unread = 0, texts = {}} end
  t.from = from
  inbox.n = inbox.n + 1
  local now = os.time()
  local expires = math.tointeger(e.expires_s)
  t.texts[#t.texts + 1] = {n = inbox.n, id = own_id(e.id), text = text, at = now, choices = choices_of(e.choices),
                           place = place_of(e.place), expires = expires and expires > 0 and now + math.min(expires, KEEP_S) or nil}
  while #t.texts > MAX_TEXTS do table.remove(t.texts, 1) end
  t.unread = math.min(t.unread + 1, #t.texts)
  table.insert(inbox.threads, 1, t)
  while #inbox.threads > MAX_THREADS do table.remove(inbox.threads) end
  save(owner, inbox)

  if not row or row.state == "suspended" then return end  -- it waits in the thread
  local list = t.texts[#t.texts].choices
  if list then
    local parts = {}
    for i, label in ipairs(list) do parts[i] = i .. " " .. label end
    toast(row.session, word("how", "Answer: /texts") .. " " .. table.concat(parts, ", "))
  end
  toast(row.session, from .. ": " .. text)
  pcall(msix.ui.emit, {to = row.session, name = "online.messages.changed", data = {thread = key}})  -- they may be leaving
end
msix.on("online.messages.send", function(e, info) receive(e, info.source) end)

-- ---- reading and answering --------------------------------------------------------------------------------------------
local function view(t)
  local texts = array()
  for _, m in ipairs(t.texts) do
    texts[#texts + 1] = {n = m.n, text = m.text, at = m.at, choices = m.choices and array(m.choices) or nil, answer = m.answer,
                         open = is_open(m), place = m.place ~= nil}
  end
  return {key = t.key, from = t.from, texts = texts}
end

-- The answer to one text. Counted once: it is stored before the sender hears of it.
local function answer(row, inbox, t, m, choice)
  m.answer = choice
  t.unread = 0
  save(owner_of(row), inbox)
  msix.emit("online.messages.reply", {resource = t.source, id = m.id, thread = t.key:sub(#t.source + 2), from = t.from, choice = choice,
                                      label = m.choices[choice], session = row.session, character_id = row.character_id})
end

local function text_of(call)
  local inbox = load(owner_of(call))
  local t = thread_of(inbox, call.params.thread)
  if not t then return nil end
  for _, m in ipairs(t.texts) do if m.n == call.params.n then return inbox, t, m end end
  return inbox, t, nil
end

local methods = {}
function methods.list(call)
  local threads = array()
  if ENABLED then
    for _, t in ipairs(load(owner_of(call)).threads) do
      local waiting = false
      for _, m in ipairs(t.texts) do waiting = waiting or is_open(m) end
      local last = t.texts[#t.texts]
      threads[#threads + 1] = {key = t.key, from = t.from, last = clean(last.text, 60), at = last.at, unread = t.unread, waiting = waiting}
    end
  end
  return {threads = threads, words = {title = word("title", "Texts"), empty = ENABLED and word("empty", "No texts yet") or word("off", "Texts are off on this server"),
                                      answered = word("answered", "You"), expired = word("expired", "Too late to answer"),
                                      route = word("route", "Set route")}}
end
function methods.open(call)
  local inbox = load(owner_of(call))
  local t = thread_of(inbox, call.params.thread)
  if not t then return msix.ui.error("not_found", word("empty", "No texts yet")) end
  if t.unread > 0 then t.unread = 0; save(owner_of(call), inbox) end
  return view(t)
end
function methods.answer(call)
  local inbox, t, m = text_of(call)
  if not m then return msix.ui.error("not_found", word("empty", "No texts yet")) end
  local choice = math.tointeger(call.params.choice)
  if not is_open(m) then return msix.ui.error("closed", word("expired", "Too late to answer")) end
  if not choice or not m.choices[choice] then return msix.ui.error("invalid_params", "Choose one of the replies") end
  answer(call, inbox, t, m, choice)
  return view(t)
end
function methods.route(call)
  local _, _, m = text_of(call)
  if not m or not m.place then return msix.ui.error("not_found", word("empty", "No texts yet")) end
  msix.ui.send({session = call.session, name = "online.player.waypoint", data = m.place})
  return {}
end
for _, name in ipairs({"list", "open", "answer", "route"}) do
  local command = "online-messages-" .. name
  msix.commands.register(command, "UI method online.messages." .. name, function() return methods[name](msix.ui.call()) end)
  msix.ui.register_method({method = "online.messages." .. name, command = command})
end

-- Chat: the server puts the player's own session first.
msix.commands.register("texts", "texts [1-3]: your texts, or answer the newest one", function(args)
  local row = find(args[1])
  if not row then return "Only a player can use this" end
  if not ENABLED then return word("off", "Texts are off on this server") end
  if not args[2] then
    msix.ui.send({session = row.session, name = "online.page.open", data = {page = "messages"}})
    return
  end
  local inbox = load(owner_of(row))
  local thread, newest
  for _, t in ipairs(inbox.threads) do
    for _, m in ipairs(t.texts) do
      if is_open(m) and (not newest or m.n > newest.n) then thread, newest = t, m end
    end
  end
  if not newest then return word("none_waiting", "No text is waiting for an answer") end
  local choice = math.tointeger(tonumber(args[2]))
  if not choice or not newest.choices[choice] then return "/texts 1-" .. #newest.choices end
  answer(row, inbox, thread, newest, choice)
  msix.ui.emit({to = row.session, name = "online.messages.changed", data = {thread = thread.key}})
  return word("sent", "Sent") .. ": " .. newest.choices[choice]
end)

-- Limits are per character: forget the ones that filled up again.
msix.on("session.closed", function()
  local now = msix.time.now_ms()
  for key, b in pairs(buckets) do if now - b.at >= BURST * REFILL_MS then buckets[key] = nil end end
end)
