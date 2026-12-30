-- Tests of online.messages: sixm-server --test-resource server/examples/online.messages

local function players(s)
  s:stub("session.list", function()
    local rows = {}
    for id, p in pairs(s.players) do
      rows[#rows + 1] = {session = id, account_id = p.account_id, character_id = p.character_id, display_name = p.name, state = "active"}
    end
    return rows
  end, "sessions.read")
  s:player({session = "s1", name = "Ada", character_id = "c1"})
  s:player({session = "s2", name = "Bo", character_id = "c2"})
end
local function text(s, extra, source)
  local e = {session = "s1", from = "Rico", text = "Need a driver?", choices = {"Yes", "No"}, id = "job-7"}
  for k, v in pairs(extra or {}) do e[k] = v end
  s:emit("online.messages.send", e, source or "acme.taxi")
end
local function ok(r) test.ok(r.ok, (r.code or "") .. ": " .. (r.message or "")); return r.result end
local function threads(s, session) return ok(s:ui("online.messages.list", {}, session or "s1")).threads end
local function open(s, key, session) return ok(s:ui("online.messages.open", {thread = key}, session or "s1")) end
local function replies(s)
  local out = {}
  for _, e in ipairs(s.emitted) do if e.name == "online.messages.reply" then out[#out + 1] = e.payload end end
  return out
end
local function toasts(s, to)
  local out = {}
  for _, m in ipairs(s:messages({kind = "ui.send", name = "online.notify", to = to})) do out[#out + 1] = m.data.text end
  return out
end

test("a text arrives: a toast with the replies, a thread that waits, only for that player", function(s)
  players(s)
  text(s)
  test.eq(toasts(s, "s1"), {"Answer: /texts 1 Yes, 2 No", "Rico: Need a driver?"})
  test.eq(#toasts(s, "s2"), 0)
  local list = threads(s)
  test.eq({#list, list[1].from, list[1].last, list[1].unread, list[1].waiting}, {1, "Rico", "Need a driver?", 1, true})
  test.eq(#threads(s, "s2"), 0)
  local t = open(s, list[1].key)
  test.eq({t.texts[1].text, t.texts[1].choices, t.texts[1].open}, {"Need a driver?", {"Yes", "No"}, true})
  test.eq(threads(s)[1].unread, 0, "reading it clears the mark")
  test.ok(not s:ui("online.messages.open", {thread = list[1].key}, "s2").ok, "another player cannot read it")
end)

test("the reply goes back once, to the resource that sent the text", function(s)
  players(s)
  text(s)
  local key = threads(s)[1].key
  local n = open(s, key).texts[1].n
  local t = ok(s:ui("online.messages.answer", {thread = key, n = n, choice = 2}, "s1"))
  test.eq({t.texts[1].answer, t.texts[1].open}, {2, false})
  test.eq(replies(s), {{resource = "acme.taxi", id = "job-7", thread = "Rico", from = "Rico", choice = 2, label = "No", session = "s1", character_id = "c1"}})
  test.eq(s:ui("online.messages.answer", {thread = key, n = n, choice = 1}, "s1").code, "closed")
  test.eq(#replies(s), 1, "a second answer is refused")
end)

test("the sender's own id comes back in the type it was sent", function(s)
  players(s)
  for i, id in ipairs({42, 1.5, "42"}) do
    text(s, {id = id, thread = "t" .. i})
    s:command("texts", {"s1", "1"})
    local got = replies(s)[i].id
    test.eq({got, math.type(got) or type(got)}, {id, math.type(id) or type(id)})
  end
end)

test("a wrong reply number or text is refused and nothing is sent", function(s)
  players(s)
  text(s)
  local key = threads(s)[1].key
  local n = open(s, key).texts[1].n
  test.eq(s:ui("online.messages.answer", {thread = key, n = n, choice = 3}, "s1").code, "invalid_params")
  test.eq(s:ui("online.messages.answer", {thread = key, n = n + 1, choice = 1}, "s1").code, "not_found")
  test.eq(s:ui("online.messages.answer", {thread = "x", n = n, choice = 1}, "s1").code, "not_found")
  test.eq(#replies(s), 0)
end)

test("chat: /texts opens the page, /texts 1 answers the newest waiting text", function(s)
  players(s)
  s:command("texts", {"s1"})
  test.eq(s:messages({kind = "ui.send", name = "online.page.open"})[1].data, {page = "messages"})
  test.eq(s:command("texts", {"s1", "1"}), "No text is waiting for an answer")
  text(s, {id = "old"})
  text(s, {from = "Dina", id = "new", choices = {"Coming"}})
  text(s, {from = "Bank", id = "info", choices = {}})
  test.eq(s:command("texts", {"s1", "2"}), "/texts 1-1")
  test.eq(s:command("texts", {"s1", "1"}), "Sent: Coming")
  test.eq(replies(s)[1].id, "new")
  test.eq(s:command("texts", {"s1", "1"}), "Sent: Yes")
  test.eq(replies(s)[2].id, "old")
end)

test("two resources with the same sender name never share a thread or a reply", function(s)
  players(s)
  text(s)
  text(s, {id = "x"}, "acme.bank")
  test.eq(#threads(s), 2)
  s:command("texts", {"s1", "1"})
  test.eq({replies(s)[1].resource, replies(s)[1].id}, {"acme.bank", "x"})
end)

test("an offline character finds the text at the next visit; an unknown session gets nothing", function(s)
  players(s)
  text(s, {session = false, character_id = "c9"})
  text(s, {session = "gone"})
  test.eq(#s:messages(), 0)
  s:player({session = "s9", name = "Cy", character_id = "c9"})
  test.eq(threads(s, "s9")[1].from, "Rico")
end)

test("too many texts are dropped and the log names the sender once", function(s)
  players(s)
  for _ = 1, 20 do text(s) end
  test.eq(#toasts(s, "s1"), 10, "burst of 5, two lines each")
  local warned = 0
  for _, l in ipairs(s.logs) do if tostring(l.text or l.message or l[2]):find("acme.taxi are dropped", 1, true) then warned = warned + 1 end end
  test.eq(warned, 1)
  s:advance(3000)
  text(s)
  test.eq(#toasts(s, "s1"), 12, "one more after 3 seconds")
end)

test("replies close after expires_s", function(s)
  players(s)
  text(s, {expires_s = 60})
  local key = threads(s)[1].key
  local n = open(s, key).texts[1].n
  local inbox = s:store_get("in:c:c1")
  test.ok(math.abs(inbox.threads[1].texts[1].expires - os.time() - 60) <= 2, "a minute from now")
  inbox.threads[1].texts[1].expires = os.time() - 1  -- the minute is over
  s:store_set("in:c:c1", inbox)
  test.eq(s:ui("online.messages.answer", {thread = key, n = n, choice = 1}, "s1").code, "closed")
  test.eq(s:command("texts", {"s1", "1"}), "No text is waiting for an answer")
  test.eq(#replies(s), 0)
end)

test("a place gives a GPS route to that player only", function(s)
  players(s)
  text(s, {place = {x = 10, y = -20.5, z = 3, name = "Garage"}})
  text(s, {from = "Dina", place = {x = 0 / 0, y = 0, z = 0}})
  local key = threads(s)[2].key
  local t = open(s, key)
  test.ok(t.texts[1].place)
  ok(s:ui("online.messages.route", {thread = key, n = t.texts[1].n}, "s1"))
  local w = s:messages({kind = "ui.send", name = "online.player.waypoint"})
  test.eq({#w, w[1].to, w[1].data}, {1, "s1", {x = 10, y = -20.5, z = 3, name = "Garage"}})
  test.ok(not open(s, threads(s)[1].key).texts[1].place, "a place that is not a number is left out")
end)

test("the longest texts still fit one reply of the server (4096 bytes)", function(s)
  players(s)
  s:config({burst = 20})
  local long = string.rep("é", 300)
  for _ = 1, 12 do text(s, {from = long, text = long, choices = {long, long, long}}) end
  local t = open(s, threads(s)[1].key)
  test.eq(#t.texts, 8)
  local bytes = 100
  for _, m in ipairs(t.texts) do
    test.ok(utf8.len(m.text), "cut on a character")
    bytes = bytes + #m.text + 90
    for _, c in ipairs(m.choices) do bytes = bytes + #c + 3 end
  end
  test.ok(bytes < 4096, bytes .. " bytes")
end)

test("enabled = false: nothing arrives; senders: only the named resources", function(s)
  players(s)
  s:config({enabled = false})
  text(s)
  test.eq(#s:messages(), 0)
  test.eq(#threads(s), 0)
end)
test("senders names who may send", function(s)
  players(s)
  s:config({senders = {"acme.bank"}})
  text(s)
  text(s, {}, "acme.bank")
  test.eq(#threads(s), 1)
end)
