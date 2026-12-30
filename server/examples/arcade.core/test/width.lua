-- How wide a text is on the screen, in heights of its letters: the HUD's font (Segoe UI Semibold), from the font's own table.
-- The rooms are those of adapters/larp/arena_hud.hpp at 16:9; a wider text is cut there with an ellipsis.
local W = {275, 304, 438, 591, 555, 840, 715, 258, 332, 332, 434, 694, 241, 402, 241, 414, 555, 402, 555, 555, 576, 555, 558, 536, 555, 558, 241, 241, 694, 694, 694, 444, 955, 671, 604, 621, 717, 518, 502, 697, 735, 292, 396, 611, 489, 924, 767, 756, 584, 756, 623, 544, 552, 703, 642, 966, 619, 577, 587, 332, 405, 332, 694, 415, 289, 522, 603, 470, 603, 531, 345, 603, 582, 261, 261, 525, 261, 886, 583, 597, 603, 603, 370, 431, 361, 583, 507, 756, 501, 508, 464, 332, 278, 332, 694}
local function room(share, size) return share * 16 / 9 / size end
local M = {room = {
  banner = room(.44, .052), banner_text = room(.44, .023), goal = room(.288, .0215), goal_text = room(.288, .0175), toast = room(.36, .0175),
  answer = room(.205 - .016 - .0104 - .005, .0165),   -- a row of the board with a sign and no note
}}
function M.of(text)
  local n = 0
  for _, c in utf8.codes(text) do n = n + (W[c - 31] or 700) end
  return n / 1000
end
-- Whether it fits; `what` is a name in M.room. A banner's title is written in capitals.
function M.fits(what, text)
  if what == "banner" then text = text:upper() end
  return M.of(text) <= M.room[what]
end
return M
