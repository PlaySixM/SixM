-- Run from the repository root with Lua 5.4. The actual authentication listener
-- runs against an account/session double with the gameplay name constraints.
local handlers, accounts, taken, attempts, warnings, fault = {}, {}, {}, 0, 0
msix = {
  config = {auto_create = true, auto_select = true}, resource = {id = "gameplay.characters"},
  on = function(key, f) handlers[key] = f end,
  commands = {register = function() end}, exports = {define = function() end},
  log = {warn = function() warnings = warnings + 1 end},
  session = {
    characters = function(q) return accounts[q.session] or {} end,
    select_character = function(q)
      assert(accounts[q.session][1].character_id == q.character_id)
      accounts[q.session].selected = true
    end,
    create_character = function(q)
      attempts = attempts + 1
      assert(not accounts[q.session])
      local name = q.name
      assert(#name >= 3 and #name <= 24 and name:match("%a.*%a"))
      assert(not name:find("^ ") and not name:find(" $") and not name:find("  "))
      assert(not name:find("[^%a '%-%.]"))
      if fault then error(fault) end
      if taken[name:lower()] then error("name-taken: the name is taken") end
      taken[name:lower()] = true
      accounts[q.session] = {{name = name, character_id = "own-" .. q.session}}
    end,
  }
}
dofile("server/data/resources/gameplay.characters/main.lua")
local function join(s, display)
  handlers["session.authenticated"]({session = s, display_name = display})
  return accounts[s] and accounts[s][1].name
end
assert(join("one","alex12") == "Alex")
local two = assert(join("two","alex34"),"second player left loading after a name collision")
assert(two ~= "Alex" and join("two","another") == two and accounts.two.selected)
local n = attempts
local generic = assert(join("three","2345"))
assert(assert(join("four","....")) ~= generic)
assert(join("five","  A    B  "))
assert(join("six",string.rep("a",50)))
assert(join("seven","a"))
assert(warnings == 0 and attempts == n + 6) -- two generic names, one collision
fault = "database unavailable"
n = attempts
assert(not join("error","alice") and attempts == n + 1 and warnings == 1)
fault = "name-taken: the name is taken"
n = attempts
assert(not join("busy","alice") and attempts > n + 1 and attempts <= n + 5 and warnings == 2)
msix.config.auto_create = false
n = attempts
assert(not join("manual","alice") and attempts == n)
print("character join ok")
