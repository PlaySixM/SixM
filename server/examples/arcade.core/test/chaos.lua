-- Many whole matches with trouble in them: quits, deaths at the same moment, events told twice, too late or by somebody else.
local P = dofile("test/play.lua")
for _, id in ipairs(P.GAMES) do
  for _, n in ipairs(P.sizes(id)) do
    test(id .. " with " .. n, function(s) P.match(s, {id = id, n = n, seed = 900 + n, chaos = .15}) end)
  end
end
