-- Tests of online.texts: sixm-server --test-resource server/examples/online.texts
local function enter(s)
  s:player({session = "s1", name = "Ana", character_id = "c1"})
  s:emit("session.character_activated", {session = "s1", character_id = "c1"})
  local list = s:messages({name = "online.texts", to = "s1"})
  return list[#list] and list[#list].data
end

test("without a language nothing is sent: SixM's own words", function(s)
  test.eq(enter(s), nil)
end)

for _, language in ipairs({"it", "es", "de", "fr", "pt", "nl"}) do
  test("every word of " .. language .. " reaches the game", function(s)
    s:config({language = language})
    local data = enter(s)
    local n = 0
    for _ in pairs(data) do n = n + 1 end
    test.eq(n, 65)
    test.ok(data["death.killed"]:find("{name}", 1, true), "who killed you")
    test.ok(data["mic.hold"]:find("{key}", 1, true), "the talk key")
  end)
end

test("the owner's own words go over the language's", function(s)
  s:config({language = "it", texts = {["death.died"] = "Steso", ["mic.talking"] = ""}})
  local data = enter(s)
  test.eq({data["death.died"], data["mic.talking"]}, {"Steso", "STAI PARLANDO"})
end)

test("words that are too long together are left out, the event still goes", function(s)
  s:config({language = "fr", texts = {["death.died"] = ("x"):rep(3000), ["link.left"] = "Au revoir"}})
  local data = enter(s)
  test.eq({#data["death.died"] < 100, data["link.left"]}, {true, "Au revoir"})
end)

test("an unknown language keeps English and says so", function(s)
  s:config({language = "xx"})
  test.eq(enter(s), nil)
end)
