-- online.texts: the words SixM draws in the game itself, in the server's language (docs/developers/TEXTS.md). Each game
-- gets them once, when its character enters. Games before 0.2.46 ignore them. The game checks every key and length again.
local cfg = msix.config or {}
local language = type(cfg.language) == "string" and cfg.language or ""
local table_of = type(cfg.languages) == "table" and cfg.languages[language] or nil
if language ~= "" and type(table_of) ~= "table" then
  msix.log.warn("texts: there is no language '" .. language .. "' in config.toml: SixM's English words stay")
end

-- One event holds 4096 bytes; the whole table fits, but an owner's own long words may not.
local BYTES = 3600
local words, bytes, dropped = {}, 0, 0
local function add(source)
  local keys = {}
  for key, text in pairs(type(source) == "table" and source or {}) do
    if type(key) == "string" and type(text) == "string" and text ~= "" then keys[#keys + 1] = key end
  end
  table.sort(keys)
  for _, key in ipairs(keys) do
    local size = #key + #source[key] + 6 - (words[key] and #key + #words[key] + 6 or 0)
    if bytes + size <= BYTES then
      words[key], bytes = source[key], bytes + size
    else
      dropped = dropped + 1
    end
  end
end
add(table_of)
add(cfg.texts)
if dropped > 0 then msix.log.warn("texts: " .. dropped .. " words left out: all of them together may have " .. BYTES .. " bytes") end

msix.on("session.character_activated", function(e)
  if e and e.session and next(words) then pcall(msix.ui.send, {session = e.session, name = "online.texts", data = words}) end
end)
