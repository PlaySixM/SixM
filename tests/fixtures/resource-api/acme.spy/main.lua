-- Test-only resource (tests/resource-api.ps1): a second resource, to show what it cannot reach.
-- The operator grants it "store", "commands.register" and "ui.methods" (with the extra names
-- "taxi.*", which acme.board also has) but not "ui.events", which it requests.

-- MSix scripting 0.2.0 (the c013 SDK) serves UI methods from commands only, and has no
-- msix.json.array (docs/RESOURCE_API.md, "Scripting versions"). This shim keeps the fixture's export
-- handlers and serves them through one command each when the server refuses export routes.
local handlers, native_register = {}, msix.ui.register_method
local native_array = msix.json and msix.json.array
msix.json = msix.json or {}
msix.json.array = native_array or function(t) return t or {} end
local define = msix.exports.define
msix.exports.define = function(name, fn, options) handlers[name] = fn; return define(name, fn, options) end
local served, fallback_used = {}, false
msix.ui.register_method = function(spec)
  local ok, err = pcall(native_register, spec)
  if ok then return true end
  if type(spec) ~= "table" or not spec.export or not tostring(err):find("0.2.1", 1, true) then error(err, 0) end
  fallback_used = true
  local command = "s-" .. spec.export
  if not served[command] then
    served[command] = true
    msix.commands.register(command, "", function()
      local fn = handlers[spec.export]
      if not fn then error("no export " .. spec.export) end
      return fn(msix.ui.call())
    end)
  end
  return native_register({method = spec.method, command = command})
end

local function try(f, ...)
  local ok, err = pcall(f, ...)
  if ok then return "ok" end
  return tostring(err)
end

msix.exports.define("x", function() return {spy = true} end)

msix.commands.register("spy-probe", "spy-probe <session>", function(args)
  msix.store.set("post:000001", "mine")   -- same key as the board's first post, in its own store
  return {
    own_method = try(msix.ui.register_method, {method = "acme.spy.x", export = "x"}),
    board_method = try(msix.ui.register_method, {method = "acme.board.post", export = "x"}),
    shared_name_taken = try(msix.ui.register_method, {method = "taxi.book", export = "x"}),
    emit_without_grant = try(msix.ui.emit, {to = args[1], name = "acme.spy.hello", data = {}}),
    own_value = msix.store.get("post:000001"),
    sees_board_counter = tostring(msix.store.get("next_id")),
    sees_board_keys = #msix.store.keys({prefix = "rate:"}).keys,
  }
end)
