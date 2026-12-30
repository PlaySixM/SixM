-- The person at each place of online.business: one shared NPC, the same for every player, at the [[population.sites]] entry
-- "biz_<id>" of gameplay.toml. No such entry, or no population: nobody stands there and the place is its road spot alone.
--
-- Where they stand: config clerk = {x, y, z, heading}; else what the server console recorded (script business-spot, best at the
-- counter); else nobody does. With config prompt_at nobody of ours ever does: the game's own clerk stands there. Never learned from play: a passer-by's spot can be a roof or down the road.
return function(ctx)
  local M = {}
  local SEE_M, SHOP_M, LEVEL_M = 80, 40, 6
  local sites, sites_at = {}, nil
  local here = {}  -- business id -> {entity, x, y, z, closed_until}
  local flat = ctx.flat
  local function now() return msix.time.now_ms() end
  local function list_of(ok, v) return ok and type(v) == "table" and v or {} end
  local function has(name)
    if not msix.npcs then return false end
    if not sites_at or now() - sites_at >= 60000 then
      sites_at, sites = now(), {}
      for _, s in ipairs(list_of(pcall(msix.npcs.sites))) do sites[s.name] = true end
    end
    return sites[name] == true
  end
  local function shop_of(b) return b.shop or b.at end
  local function spot_of(b)
    if b.clerk then return b.clerk end
    if not b.looked then
      local ok, v = pcall(msix.store.get, "clerk:" .. b.id)
      if not ok then return nil end
      b.looked, b.spot = true, ctx.place(v)
      if b.spot then b.spot.heading = tonumber(v.heading) or 0 end
    end
    return b.spot
  end
  local function clear(b)
    for _, x in ipairs(list_of(pcall(msix.npcs.list, {site = "biz_" .. b.id}))) do pcall(msix.npcs.remove, {entity = x.entity}) end
    here[b.id] = nil
  end

  -- Keeps the person of a place there while this player is near it.
  local function staff(b)
    local site, t = "biz_" .. b.id, now()
    if not has(site) then here[b.id] = nil; return end
    local n = here[b.id]
    if n and n.closed_until then
      if t < n.closed_until then return end
      clear(b)
    end
    local x = list_of(pcall(msix.npcs.list, {site = site}))[1]
    if x then
      local spot = spot_of(b)
      if spot and x.state == "normal" and (flat(x, spot) > 4 or math.abs(x.z - spot.z) > 3) and t >= (b.back_at or 0) then
        b.back_at = t + 60000  -- pushed away: put back, once a minute at most
        return clear(b)
      end
      here[b.id] = {entity = x.entity, x = x.x, y = x.y, z = x.z, closed_until = x.state == "dead" and t + 300000 or nil}
      return
    end
    here[b.id] = nil
    local spot = spot_of(b)
    if not spot then return end
    local ok, err = pcall(msix.npcs.spawn, {site = site, model = b.model, x = spot.x, y = spot.y, z = spot.z, heading = spot.heading or 0, behaviour = "stand"})
    if not ok and not b.warned and not tostring(err):find("not active", 1, true) then  -- a site wakes a moment after a player comes
      b.warned = true
      msix.log.warn("business: nobody could be put at", b.id .. ":", tostring(err))
    end
  end
  function M.look(b, me)
    if b.prompt_at then return end  -- the game has its own
    if flat(me, shop_of(b)) <= SEE_M or flat(me, b.at) <= SEE_M then staff(b) end
  end
  -- The person of a place, when one stands there and can talk.
  function M.of(b)
    local n = here[b.id]
    return n and not n.closed_until and n or nil
  end
  -- script business-spot: the person stands where this player stands (at the counter); nil: nobody.
  function M.set(b, at)
    if at and (flat(at, shop_of(b)) > SHOP_M or math.abs(at.z - b.at.z) > LEVEL_M) then
      error("invalid: stand at the counter of " .. b.name .. ", not on a roof", 0)
    end
    if msix.npcs then clear(b) end
    b.looked, b.warned, b.spot = true, nil, at
    if at then msix.store.set("clerk:" .. b.id, at) else msix.store.delete("clerk:" .. b.id) end
  end
  return M
end
