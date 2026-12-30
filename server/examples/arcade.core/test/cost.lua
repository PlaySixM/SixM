-- The dearest single call of every game with as many players as it takes, in Lua instructions (the server's limit is 5,000,000 and 100 ms). The fake
-- arena's own work is counted with it, so the truth is lower. Needs a plain Lua: the server has no debug library.
local P = dofile("test/play.lua")
local make = P.R.new
for _, id in ipairs(P.GAMES) do
  test("cost of " .. id, function(s)
    if not debug then return end
    local most, what, slow, sum, calls = 0, "", 0, 0, 0
    P.R.new = function(srv, o)
      local old, deep = srv._invoke, 0
      srv._invoke = function(self, context, fn, ...)
        if deep > 0 then return old(self, context, fn, ...) end
        deep = deep + 1
        local n, t = 0, os.clock()
        debug.sethook(function() n = n + 1000 end, "", 1000)
        local r = table.pack(old(self, context, fn, ...))
        debug.sethook()
        deep = deep - 1
        t = os.clock() - t
        sum, calls = sum + n, calls + 1
        if n > most then most, what = n, context end
        slow = math.max(slow, t)
        return table.unpack(r, 1, r.n)
      end
      return make(srv, o)
    end
    local ok, why = pcall(P.match, s, {id = id, n = P.MAX[id] or 12, seed = 77, chaos = .02})
    P.R.new = make
    if not ok then error(why, 0) end
    collectgarbage()
    print(string.format("%-10s dearest call %7d instructions (%s), %3.0f ms, on average %5.0f; memory %4.1f MiB with the test", id, most, what, slow * 1000, sum / calls, collectgarbage("count") / 1024))
    test.ok(most < 2500000, "half of the limit")
  end)
end
