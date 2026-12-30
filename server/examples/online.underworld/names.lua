-- Car names a player can read. The vehicle list's labels are the game's file names ("montagnepu"); only names that are more
-- than one word, or a word with a number, need a line here. Anything else gets a capital letter and a space before a
-- number. A label that already differs from the file name ("Excavator") is kept.
local NAMES = {
  baller2 = "Baller", baller8 = "Baller ST-D", bfinjection4 = "BF Injection", bison1800 = "Bison 1800", bison3800 = "Bison 3800",
  bison4 = "Bison 900", bobcatxl = "Bobcat XL", buffalo6 = "Buffalo Sedan", caracara4x4 = "Caracara 4x4", cavalcade3 = "Cavalcade XL",
  chavosxs = "Chavos XS", cometretro = "Comet Retro", coquette4 = "Coquette D10", declasse500 = "Declasse 500", dominatorbuggy = "Dominator Buggy",
  dominatorclassic = "Dominator Classic", fr36 = "FR36", gauntlet4 = "Gauntlet Hellfire", gauntlet5 = "Gauntlet Classic",
  golfcarthotrod = "Golf Cart Hot Rod", granger3600lx = "Granger 3600LX", gresleyxt = "Gresley XT", italirsx = "Itali RSX",
  landstalker2 = "Landstalker XL", mambagt = "Mamba GT", meritlx = "Merit LX", montagnepu = "Montagne Pickup", montagnexl = "Montagne XL",
  penumbraff = "Penumbra FF", pmp700 = "PMP 700", reblagts = "Rebla GTS", reclaimerclassic = "Reclaimer Classic", riataclassic = "Riata Classic",
  sandking_4dr = "Sandking 4-Door", sandkingxt = "Sandking XT", schafter3 = "Schafter V12", schafters = "Schafter S",
  sentinelclassic2 = "Sentinel Classic", slamvan = "Slamvan", stanierg2 = "Stanier G2", tailgater2 = "Tailgater S", vstr = "V-STR",
  willard = "Willard", windsor2 = "Windsor Drop", wymankitcar = "Wyman Kit Car", xls = "XLS", yosemite1500 = "Yosemite 1500",
  yougaxl = "Youga XL", youga2 = "Youga Classic", astron = "Astron", elegy = "Elegy", vigero3 = "Vigero ZX", zion2 = "Zion Cabrio",
}
local CLASSES = {compact = "compact", sedan = "sedan", van = "van", pickup = "pickup", coupe = "coupe", suv = "SUV", muscle = "muscle car",
                 sports = "sports car", super = "supercar"}
local M = {}
function M.car(model, label)
  if NAMES[model] then return NAMES[model] end
  local text = tostring(label or model)
  text = text:gsub("_", " "):gsub("^(%a+)(%d+)$", "%1 %2"):gsub("%f[%a]%l", string.upper)
  return text:sub(1, 24)
end
function M.class(class) return "Any " .. (CLASSES[class] or (class:gsub("-", " "))) end
return M
