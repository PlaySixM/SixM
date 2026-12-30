#include "server/dev_tools.hpp"
#include "server/menu_policy.hpp"
#include "server/client_content.hpp"
#include "server/stream_content.hpp"
#include "shared/sxm.hpp"
#include "server/resource_commands.hpp"
#include "server/modes.hpp"
#include "sixm_test_lua.hpp" // generated from sdk/lua/sixm_test.lua (CMakeLists.txt)

#include <msix/scripting/scripting.hpp>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>

namespace sixm::dev {
namespace fs = std::filesystem;
namespace scr = msix::script;
using scr::Value;

namespace {

std::string readFile(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("cannot read " + path.string());
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

void writeFile(const fs::path &path, const std::string &text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    if (!out || !(out << text))
        throw std::runtime_error("cannot write " + path.string());
}

std::string replaceAll(std::string text, const std::string &from, const std::string &to) {
    for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size()))
        text.replace(at, from.size(), to);
    return text;
}

// A display name from an id: "acme.fish-market" -> "Fish Market".
std::string displayName(const std::string &id) {
    std::string last = id.substr(id.rfind('.') == std::string::npos ? 0 : id.rfind('.') + 1);
    std::string out;
    bool upper = true;
    for (char c : last) {
        if (c == '-' || c == '_') {
            out += ' ';
            upper = true;
        } else {
            out += upper && c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
            upper = false;
        }
    }
    return out;
}

// Command names are 1-32 of [a-z0-9_-]: the id with '-' for '.', or its last segment when too long.
std::string commandBase(const std::string &id) {
    std::string base = replaceAll(id, ".", "-");
    if (base.size() > 20)
        base = id.substr(id.rfind('.') + 1).substr(0, 20);
    return base;
}

std::string luaString(const std::string &s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\')
            out += '\\', out += static_cast<char>(c);
        else if (c == '\n')
            out += "\\n";
        else if (c < 0x20 || c == 0x7f) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\%03u", c);
            out += buf;
        } else
            out += static_cast<char>(c);
    }
    return out + "\"";
}

// A Value as a Lua constructor (input.lua of the test runner).
std::string luaLiteral(const Value &v) {
    switch (v.kind()) {
    case Value::Kind::Nil: return "nil";
    case Value::Kind::Bool: return v.as_bool() ? "true" : "false";
    case Value::Kind::Int: return std::to_string(v.as_int());
    case Value::Kind::Number: {
        std::ostringstream s;
        s.precision(17);
        s << v.as_number();
        std::string t = s.str();
        return t.find_first_of(".eEn") == std::string::npos ? t + ".0" : t;
    }
    case Value::Kind::String: return luaString(v.as_string());
    case Value::Kind::Array: {
        std::string out = "{";
        for (const auto &x : v.as_array())
            out += luaLiteral(x) + ",";
        return out + "}";
    }
    case Value::Kind::Map: {
        std::string out = "{";
        for (const auto &e : v.as_map())
            out += "[" + luaString(e.key) + "]=" + luaLiteral(e.value) + ",";
        return out + "}";
    }
    }
    return "nil";
}

// Every file of a resource folder (no .git or node_modules), as paths relative to it.
std::vector<fs::path> filesOf(const fs::path &dir) {
    std::vector<fs::path> files;
    for (auto it = fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied); it != fs::recursive_directory_iterator();
         ++it) {
        const auto name = it->path().filename().string();
        if (it->is_directory() && (name == ".git" || name == "node_modules")) {
            it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file())
            files.push_back(fs::relative(it->path(), dir));
        if (files.size() > 4000)
            throw std::runtime_error(dir.string() + " holds more than 4000 files");
    }
    std::sort(files.begin(), files.end());
    return files;
}

struct TempDir {
    fs::path path;
    TempDir() {
        std::random_device rd;
        path = fs::temp_directory_path() / ("sixm-dev-" + std::to_string(rd()) + std::to_string(rd()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

// ---- --new-resource -----------------------------------------------------------------------------

constexpr const char *kManifest = R"toml([resource]
id = "@ID@"
name = "@NAME@"
version = "0.1.0"
description = "@NAME@: describe what it does."
authors = ["Your name"]
scripts = ["main.lua"]
config = "config.toml"
# What this resource asks for. Requesting grants nothing: the server owner grants each permission
# in gameplay.toml, and a call without it fails with "<function> requires permission '<name>'":
#   [grants]
#   "@ID@" = [@GRANTS@]
permissions = [@GRANTS@]

# Other resources this one needs. They start first and stop after it; their exports are callable
# with msix.resources.call(id, name, ...).
# [dependencies]
# "gameplay.characters" = "^2.0"
@UI_CLIENT@)toml";

// --ui: the server sends the page to every player who joins (docs/developers/CLIENT_CONTENT.md).
constexpr const char *kUiClient = R"toml(
# The page in ui/@PAGE@: the server sends it to every player who joins (docs/developers/CLIENT_CONTENT.md).
[client]
ui = ["ui/@PAGE@"]
)toml";

constexpr const char *kConfig = R"toml(# Settings of @ID@, read as msix.config. A server owner can override any of them in
# gameplay.toml without editing the resource:
#   [resource_config."@ID@"]
#   greeting = "Welcome"
greeting = "Hello"
)toml";

constexpr const char *kMain = R"lua(-- @ID@: @NAME@
-- Created by sixm-server --new-resource. API: docs/developers/API_REFERENCE.md.
--   tests:      sixm-server --test-resource resources/@ID@
--   hot reload: resource watch on (server console), then save a file

local greeting = msix.config.greeting or "Hello"

-- A console command (`script @CMD@-hello <name>`). Commands need the commands.register permission.
-- Add "@CMD@-hello" to [player_commands] allowed in gameplay.toml to let players run it: the
-- server then passes the player's own session as the first argument.
msix.commands.register("@CMD@-hello", "@CMD@-hello <name>: greets and counts visits", function(args, invoker)
  local name = args[1]
  if name == nil or name == "" then return "Usage: @CMD@-hello <name>" end
  local visits = msix.store.incr("visits:" .. name)       -- kept across restarts (permission store)
  return string.format("%s, %s! (visit %d)", greeting, name, visits)
end)

-- Events from the server: a player's character became active.
msix.on("session.character_activated", function(e)
  msix.log.info("character " .. tostring(e.name) .. " is playing in session " .. tostring(e.session))
end)

-- An export other resources can call when they list @ID@ under [dependencies].
msix.exports.define("visits", function(name)
  return msix.store.get("visits:" .. tostring(name)) or 0
end)
@UI_LUA@)lua";

constexpr const char *kUiLua = R"lua(
-- A page method: the page calls msix.request("@ID@.hello") and gets the handler's result. The
-- handler runs as a command of this resource; msix.ui.call() is the page's call, with the player's
-- identity from the connection (session, account_id, character_id, name) and the page's params.
local function hello(call)
  local visits = msix.store.incr("page-visits:" .. call.account_id)
  -- An event for this player's open pages (they subscribe with app.events:@ID@.*).
  msix.ui.emit({to = call.session, name = "@ID@.greeted", data = {visits = visits}})
  return {text = greeting .. ", " .. tostring(call.name) .. "!", visits = visits}
end
msix.commands.register("@CMD@-ui-hello", "UI method @ID@.hello", function() return hello(msix.ui.call()) end)
msix.ui.register_method({method = "@ID@.hello", command = "@CMD@-ui-hello"})
)lua";

constexpr const char *kTest = R"lua(-- Tests of @ID@ (sixm-server --test-resource resources/@ID@). Each test gets a fresh server
-- and a fresh copy of the resource. API: docs/developers/API_REFERENCE.md, "Testing".

test("hello greets and counts visits", function(s)
  test.eq(s:command("@CMD@-hello", {"Ada"}), "Hello, Ada! (visit 1)")
  test.eq(s:command("@CMD@-hello", {"Ada"}), "Hello, Ada! (visit 2)")
  test.eq(s:store_get("visits:Ada"), 2)
end)

test("hello without a name shows the usage", function(s)
  test.eq(s:command("@CMD@-hello", {}), "Usage: @CMD@-hello <name>")
end)

test("the greeting comes from the configuration", function(s)
  s:config({greeting = "Welcome"})
  test.eq(s:command("@CMD@-hello", {"Bo"}), "Welcome, Bo! (visit 1)")
end)

test("other resources read the visits", function(s)
  s:command("@CMD@-hello", {"Ada"})
  test.eq(s:export("visits", "Ada"), 1)
end)

test("without the store permission the command fails", function(s)
  s:deny("store")
  local ok, err = s:try_command("@CMD@-hello", {"Ada"})
  test.ok(not ok)
  test.ok(err:find("requires permission 'store'", 1, true), err)
end)
@UI_TEST@)lua";

constexpr const char *kUiTest = R"lua(
test("the page method greets the caller and sends an event", function(s)
  s:player({session = "s1", name = "Ada", character_id = "c1"})
  local reply = s:ui("@ID@.hello", {}, "s1")
  test.ok(reply.ok, reply.message)
  test.eq(reply.result, {text = "Hello, Ada!", visits = 1})
  test.eq(#s:messages({name = "@ID@.greeted", to = "s1"}), 1)
end)
)lua";

constexpr const char *kReadme = R"md(# @NAME@ (`@ID@`)

A SixM server resource. Created with `sixm-server --new-resource @ID@`.

| File | What it is |
|---|---|
| `resource.toml` | The manifest: id, version, scripts, permissions, dependencies |
| `config.toml` | Settings (`msix.config`); a server owner overrides them in `gameplay.toml` |
| `main.lua` | The server script |
| `test.lua` | Offline tests: `sixm-server --test-resource resources/@ID@` |
@UI_README@
## Run it on your server

1. Put this folder in your server data's `resources/` folder (it is already there if you created it there).
2. Grant its permissions in `gameplay.toml`:
   ```toml
   [grants]
   "@ID@" = [@GRANTS@]
   ```
3. In the server console: `resource refresh`, then `resource ensure @ID@`. Grants are read at start: after
   changing them, restart the server.
4. While you work: `resource watch on` restarts the resource each time you save one of its files.
   `resource info @ID@` shows its state, permissions and last error.

Before you share it: `sixm-server --check-resources resources` checks manifests, dependencies, Lua
syntax and grants.
)md";

constexpr const char *kUiReadme = R"md(| `ui/@PAGE@/` | A page that calls `@ID@.hello` and listens to `@ID@.greeted` |
| `ui/@PAGE@/api.json` | Every method the page calls; the page can't call a method that is not listed |

`[client] ui` in `resource.toml` makes the server send the page to every player who joins
(docs/developers/CLIENT_CONTENT.md); it opens with F3. When the page calls a new method, add it to
`api.json` as well as `msix.ui.register_method` in `main.lua`.
)md";

constexpr const char *kPageManifest = R"json({
  "id": "@PAGE@",
  "version": "0.1.0",
  "title": "@NAME@",
  "entry": "index.html",
  "permissions": ["app.call:@ID@.*", "app.events:@ID@.*", "ui.focus"],
  "sixm": { "kind": "panel", "width": 420, "height": 260, "hotkey": "F3" }
}
)json";

// Every method the page calls: the UI host refuses msix.request for a method that is not listed here.
constexpr const char *kPageApi = R"json({"methods": {
  "@ID@.hello": {"permission": "app.call:@ID@.hello"}
}}
)json";

constexpr const char *kPageHtml = R"html(<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <title>@NAME@</title>
  <link rel="stylesheet" href="style.css">
  <script src="/_msix/msix-ui.js"></script>
  <script src="app.js" defer></script>
</head>
<body>
  <main>
    <h1>@NAME@</h1>
    <p id="out" aria-live="polite">Press the button to call the server.</p>
    <button id="hello" type="button">Say hello</button>
    <button id="close" type="button">Close</button>
  </main>
</body>
</html>
)html";

constexpr const char *kPageJs = R"js(// The page talks to the @ID@ resource through the UI bridge:
//   msix.request(method, params) -> the handler's result (rejects with {code, message})
//   msix.on(event, listener)     -> events the resource sends with msix.ui.emit
const out = document.getElementById('out');

document.getElementById('hello').addEventListener('click', async () => {
  try {
    const reply = await msix.request('@ID@.hello', {});
    out.textContent = `${reply.text} (visit ${reply.visits})`;
  } catch (e) {
    out.textContent = `The server refused: ${e.code || e.message}`;
  }
});

msix.on('@ID@.greeted', (data) => {
  document.title = `@NAME@ (${data.visits})`;
});

document.getElementById('close').addEventListener('click', () => msix.ui.close());
)js";

constexpr const char *kPageCss = R"css(:root { color-scheme: dark; font-family: system-ui, sans-serif; }
body { margin: 0; background: rgba(12, 14, 20, 0.92); color: #f2f4f8; }
main { padding: 20px 24px; display: grid; gap: 12px; }
h1 { margin: 0; font-size: 20px; }
button { font: inherit; padding: 8px 14px; border-radius: 6px; border: 1px solid #3b4256; background: #20263a; color: inherit; cursor: pointer; }
button:hover { background: #2b3350; }
)css";

std::string fill(std::string text, const std::map<std::string, std::string> &values) {
    for (const auto &[k, v] : values)
        text = replaceAll(std::move(text), "@" + k + "@", v);
    return text;
}

// ---- --check-resources ---------------------------------------------------------------------------

// Lua that compiles (never runs) every .lua file copied under files/ and reports syntax errors.
constexpr const char *kCheckerLua = R"lua(
local list = load(msix.files.read("list.lua"), "@list.lua", "t", {})()
local bad = 0
for _, f in ipairs(list) do
  local ok, chunk, err = pcall(function() return load(msix.files.read("files/" .. f), "@" .. f, "t", {}) end)
  if not ok then err = chunk; chunk = nil end
  if not chunk then bad = bad + 1; msix.log.error("SYNTAX " .. tostring(err)) end
end
msix.log.info("CHECKED " .. #list .. " " .. bad)
)lua";

int usage() {
    std::cout << "SixM developer tools:\n"
                 "  sixm-server --new-resource <id> [--dir <resources folder>] [--ui]\n"
                 "  sixm-server --check-resources <resources folder> [<more folders>] [--config <gameplay.toml>] [--mode <mode>]\n"
                 "  sixm-server --test-resource <resource folder> [--test <file>]\n"
                 "Guide: docs/developers/FIRST_RESOURCE.md\n";
    return 2;
}

std::map<std::string, std::string> options(int argc, char **argv, int from, const std::set<std::string> &flags) {
    std::map<std::string, std::string> o;
    for (int i = from; i < argc; ++i) {
        const std::string k = argv[i];
        if (flags.contains(k))
            o[k] = "1";
        else if (k.starts_with("--") && i + 1 < argc)
            o[k] = argv[++i];
        else
            throw std::runtime_error("unexpected argument " + k);
    }
    return o;
}

int newResource(int argc, char **argv) {
    if (argc < 3)
        return usage();
    auto o = options(argc, argv, 3, {"--ui"});
    NewResource r;
    r.id = argv[2];
    r.ui = o.contains("--ui");
    if (o.contains("--dir"))
        r.directory = o["--dir"];
    const auto files = createResource(r);
    const fs::path root = fs::path(r.directory) / r.id;
    std::cout << "Created " << root.string() << ":\n";
    for (const auto &f : files)
        std::cout << "  " << f << "\n";
    std::cout << "Next:\n"
                 "  sixm-server --test-resource "
              << root.string()
              << "\n"
                 "  grant its permissions in gameplay.toml (see its README.md), then in the server console:\n"
                 "  resource refresh\n"
                 "  resource ensure "
              << r.id << "\n";
    return 0;
}

struct Grants {
    std::map<std::string, std::vector<std::string>> byResource;
    bool found = false;
    fs::path file;
};

// The grants of gameplay.toml, with a mode's layers under it when `mode` is set (--mode); `start`
// receives the mode's [resources] start list.
Grants readGrants(const fs::path &file, const std::string &mode, std::vector<std::string> *start) {
    Grants g;
    g.file = file;
    Value cfg = Value(Value::Map{});
    if (!file.empty() && fs::exists(file)) {
        auto parsed = scr::parse_toml(readFile(file), file.string());
        if (!parsed)
            throw std::runtime_error(parsed.error().message());
        g.found = true;
        cfg = parsed.value();
    }
    if (!mode.empty()) {
        modes::Mode info;
        cfg = modes::apply(file.empty() ? fs::path(".") : file.parent_path(), mode, cfg, info);
        g.found = true;
        std::vector<std::string> storage;
        if (const auto *list = modes::startList(cfg, storage); list && start)
            *start = *list;
        (void)modes::clientOptionsJson(cfg);  // throws on a bad [client] table
    }
    if (const Value *menu = cfg.find("menu")) (void)menupolicy::parse(*menu);  // throws on a bad [menu] table
    if (const Value *grants = cfg.find("grants"); grants && grants->is_map())
        for (const auto &e : grants->as_map()) {
            auto &list = g.byResource[e.key];
            if (e.value.is_array())
                for (const auto &p : e.value.as_array())
                    if (p.is_string())
                        list.push_back(p.as_string());
        }
    return g;
}

int checkResources(int argc, char **argv) {
    if (argc < 3)
        return usage();
    // More folders may follow the first (resources that the first folder's resources depend on).
    int first = 3;
    std::vector<fs::path> extra;
    while (first < argc && !std::string_view(argv[first]).starts_with("--"))
        extra.push_back(fs::absolute(argv[first++]));
    auto o = options(argc, argv, first, {});
    const fs::path dir = fs::absolute(argv[2]);
    if (!fs::is_directory(dir)) {
        std::cout << "error: " << dir.string() << " is not a folder\n";
        return 1;
    }
    fs::path config = o.contains("--config") ? fs::path(o["--config"]) : dir.parent_path() / "gameplay.toml";
    std::vector<std::string> modeStart;
    const std::string modeName = o.contains("--mode") ? o["--mode"] : std::string{};
    const Grants grants = readGrants(config, modeName, &modeStart);
    int errors = 0, warnings = 0;
    auto error = [&](const std::string &m) {
        ++errors;
        std::cout << "error: " << m << "\n";
    };
    auto warning = [&](const std::string &m) {
        ++warnings;
        std::cout << "warning: " << m << "\n";
    };

    scr::ManagerConfig mc;
    mc.resources_directory = dir;
    mc.grants = grants.byResource;
    auto created = scr::ResourceManager::create(std::move(mc));
    if (!created) {
        std::cout << "error: " << created.error().message() << "\n";
        return 1;
    }
    auto &manager = *created.value();
    manager.discover();
    for (const auto &folder : extra) {
        if (!fs::is_directory(folder)) {
            error(folder.string() + " is not a folder");
            continue;
        }
        for (const auto &entry : fs::directory_iterator(folder))
            if (entry.is_directory() && fs::exists(entry.path() / "resource.toml"))
                (void)manager.add_resource(entry.path());  // problems are in diagnostics()
    }
    for (const auto &d : manager.diagnostics())
        error((d.directory / "resource.toml").string() + ": " + d.status.message());
    for (const auto &d : manager.validate())
        error((d.resource.empty() ? d.directory.string() : d.resource) + ": " + d.status.message());
    for (const auto &id : modeStart)
        if (!manager.resource(id))
            error("mode " + modeName + " starts " + id + ", which is not in " + dir.string() + (extra.empty() ? "" : " or the other folders"));

    // [client] pages: the same checks and limits as the server applies before it sends them to players.
    {
        sixm::content::Store pages;
        for (const auto &info : manager.resources())
            for (const auto &problem : pages.addResource(info.id, info.directory))
                error(problem.resource + ": [client] " + problem.message);
        for (const auto &page : pages.pages())
            for (const auto &w : page.warnings)
                warning(page.resource + ": [client] " + w);
    }
    // [client] stream: game content (sounds, textures, models), checked as the server checks it when [stream] is on.
    {
        sixm::stream::Store stream;
        sixm::stream::ServerConfig sc;
        sc.enabled = true;
        sc.replace = true;  // whether the server allows replacing is its gameplay.toml's choice, not the resource's
        stream.configure(sc);
        for (const auto &info : manager.resources())
            for (const auto &problem : stream.addResource(info.id, info.directory))
                error(problem.resource + ": [client] stream: " + problem.message);
        for (const auto &w : stream.warnings())
            warning("[client] stream: " + w);
    }

    // Lua syntax of every .lua file (scripts, modules, test.lua), compiled in the server's sandbox.
    TempDir temp;
    const fs::path checker = temp.path / "sixm.check-runner";
    std::string list = "return {";
    const auto infos = manager.resources();
    for (const auto &info : infos)
        for (const auto &rel : filesOf(info.directory))
            if (rel.extension() == ".lua") {
                const fs::path to = checker / "files" / info.id / rel;
                fs::create_directories(to.parent_path());
                fs::copy_file(info.directory / rel, to, fs::copy_options::overwrite_existing);
                list += luaString(info.id + "/" + rel.generic_string()) + ",";
            }
    list += "}";
    writeFile(checker / "list.lua", list);
    writeFile(checker / "main.lua", kCheckerLua);
    writeFile(checker / "resource.toml", "[resource]\nid = \"sixm.check-runner\"\nversion = \"1.0.0\"\nscripts = [\"main.lua\"]\n");
    std::vector<std::string> syntax;
    std::string checked;
    scr::ManagerConfig cc;
    cc.resources_directory = temp.path;
    cc.limits.start_instructions = 2'000'000'000;
    cc.limits.start_time = std::chrono::seconds(30);
    cc.limits.memory_bytes = 512ull * 1024 * 1024;
    cc.limits.log_lines_per_second = 1'000'000;
    cc.log = [&](scr::LogLevel, std::string_view resource, std::string_view message) {
        if (resource != "sixm.check-runner")
            return;
        const std::string m(message);
        if (m.starts_with("SYNTAX "))
            syntax.push_back(m.substr(7));
        else if (m.starts_with("CHECKED "))
            checked = m.substr(8);
    };
    auto checkManager = scr::ResourceManager::create(std::move(cc));
    if (checkManager) {
        checkManager.value()->discover();
        if (auto st = checkManager.value()->start("sixm.check-runner"); !st)
            error("the syntax check could not run: " + st.message());
        checkManager.value()->stop_all();
    }
    for (const auto &s : syntax)
        error("Lua syntax: " + s);

    // Permissions: requested against granted (with --mode, only the resources the mode starts).
    const auto &baseline = scr::baseline_permissions();
    for (const auto &info : infos) {
        if (!modeStart.empty() && std::find(modeStart.begin(), modeStart.end(), info.id) == modeStart.end())
            continue;
        std::vector<std::string> missing;
        const auto it = grants.byResource.find(info.id);
        for (const auto &p : info.permissions_requested) {
            if (std::find(baseline.begin(), baseline.end(), p) != baseline.end())
                continue;
            if (it == grants.byResource.end() || std::find(it->second.begin(), it->second.end(), p) == it->second.end())
                missing.push_back(p);
        }
        if (!missing.empty()) {
            std::string names, all;
            for (const auto &m : missing)
                names += (names.empty() ? "'" : ", '") + m + "'";
            for (const auto &p : info.permissions_requested)
                all += (all.empty() ? "\"" : ", \"") + p + "\"";
            warning(info.id + " requests " + names + " but " + (grants.found ? config.string() : std::string("gameplay.toml (not found)")) +
                    " does not grant " + (missing.size() == 1 ? "it" : "them") + ": calls that need " + (missing.size() == 1 ? "it" : "them") +
                    " fail with \"... requires permission '<name>'\". Grant with:\n  [grants]\n  \"" + info.id + "\" = [" + all + "]");
        }
    }
    std::cout << infos.size() << " resource" << (infos.size() == 1 ? "" : "s") << " checked";
    if (!checked.empty())
        std::cout << " (" << checked.substr(0, checked.find(' ')) << " Lua files)";
    std::cout << ": " << errors << " error" << (errors == 1 ? "" : "s") << ", " << warnings << " warning" << (warnings == 1 ? "" : "s") << "\n";
    return errors ? 1 : 0;
}

// ---- --test-resource -----------------------------------------------------------------------------

int testResource(int argc, char **argv) {
    if (argc < 3)
        return usage();
    auto o = options(argc, argv, 3, {});
    const fs::path dir = fs::absolute(argv[2]);
    std::vector<scr::ManifestWarning> warnings;
    auto manifest = scr::load_manifest(dir, &warnings);
    if (!manifest) {
        std::cout << "FAIL " << (dir / "resource.toml").string() << ": " << manifest.error().message() << "\n";
        return 1;
    }
    for (const auto &w : warnings)
        if (w.message != "unknown key 'client' in resource.toml (ignored)")  // [client] is SixM's: server content
            std::cout << "warning: resource.toml: " << w.message << "\n";
    const std::string testFile = o.contains("--test") ? o["--test"] : "test.lua";
    if (!fs::exists(dir / testFile)) {
        std::cout << "FAIL " << testFile << ": not found in " << dir.string()
                  << " (write tests in test.lua; sixm-server --new-resource creates an example)\n";
        return 1;
    }
    auto manifestValue = scr::parse_toml(readFile(dir / "resource.toml"), "resource.toml");
    Value config = Value(Value::Map{});
    if (!manifest.value().config_file.empty()) {
        auto parsed = scr::parse_toml(readFile(dir / manifest.value().config_file), manifest.value().config_file);
        if (!parsed) {
            std::cout << "FAIL " << manifest.value().config_file << ": " << parsed.error().message() << "\n";
            return 1;
        }
        config = parsed.value();
    }
    Value::Array baseline;
    for (const auto &p : scr::baseline_permissions())
        baseline.emplace_back(p);

    TempDir temp;
    const fs::path runner = temp.path / "sixm.test-runner";
    for (const auto &rel : filesOf(dir)) {
        const fs::path to = runner / "target" / rel;
        fs::create_directories(to.parent_path());
        fs::copy_file(dir / rel, to, fs::copy_options::overwrite_existing);
    }
    writeFile(runner / "input.lua", "return {manifest = " + luaLiteral(manifestValue.value()) + ", config = " + luaLiteral(config) +
                                        ", baseline = " + luaLiteral(Value(std::move(baseline))) + ", test = " + luaString(testFile) + "}\n");
    writeFile(runner / "main.lua", std::string(kSixmTestLua));
    writeFile(runner / "resource.toml", "[resource]\nid = \"sixm.test-runner\"\nversion = \"1.0.0\"\nscripts = [\"main.lua\"]\n");

    int passed = -1, failed = -1;
    scr::ManagerConfig mc;
    mc.resources_directory = temp.path;
    mc.limits.start_instructions = 4'000'000'000;
    mc.limits.start_time = std::chrono::seconds(60);
    mc.limits.memory_bytes = 512ull * 1024 * 1024;
    mc.limits.max_file_bytes = 8ull * 1024 * 1024;
    mc.limits.log_lines_per_second = 1'000'000;
    mc.log = [&](scr::LogLevel level, std::string_view resource, std::string_view message) {
        const std::string m(message);
        // The harness's own lines, and anything the runner reports as a problem; not its state changes.
        const bool harness = m.starts_with("PASS ") || m.starts_with("FAIL ") || m.starts_with("SUMMARY ");
        if (resource != "sixm.test-runner" || (!harness && level < scr::LogLevel::Warning)) {
            if (level >= scr::LogLevel::Warning && m.find(" -> ") == std::string::npos)
                std::cout << m << "\n";
            return;
        }
        std::cout << m << "\n";
        if (m.starts_with("SUMMARY "))
            if (std::sscanf(m.c_str(), "SUMMARY %d passed, %d failed", &passed, &failed) != 2)
                passed = failed = -1;
    };
    auto created = scr::ResourceManager::create(std::move(mc));
    if (!created) {
        std::cout << "FAIL the test runner: " << created.error().message() << "\n";
        return 1;
    }
    auto &manager = *created.value();
    manager.discover();
    if (auto st = manager.start("sixm.test-runner"); !st) {
        auto info = manager.resource("sixm.test-runner");
        std::cout << "FAIL the test runner stopped: " << (info && !info.value().last_error.empty() ? info.value().last_error : st.message()) << "\n";
        return 1;
    }
    manager.stop_all();
    if (passed < 0) {
        std::cout << "FAIL the tests did not finish\n";
        return 1;
    }
    return failed == 0 ? 0 : 1;
}

} // namespace

std::string idProblem(const std::string &id) {
    if (scr::valid_resource_id(id))
        return {};
    if (id == "host")
        return "'host' is reserved";
    return "'" + id + "' is not a resource id: 3-64 characters of lower-case letters, digits, '_' and '-', in '.'-separated parts that "
                     "each start with a letter (for example acme.fish-market)";
}

std::vector<std::string> createResource(const NewResource &r) {
    if (auto p = idProblem(r.id); !p.empty())
        throw std::runtime_error(p);
    const fs::path root = fs::path(r.directory) / r.id;
    if (fs::exists(root))
        throw std::runtime_error(root.string() + " already exists");
    const std::string page = r.id.substr(r.id.rfind('.') == std::string::npos ? 0 : r.id.rfind('.') + 1);
    std::string grants = "\"commands.register\", \"store\"";
    if (r.ui)
        grants += ", \"ui.methods\", \"ui.events\"";
    const std::map<std::string, std::string> v{{"ID", r.id},
                                               {"NAME", displayName(r.id)},
                                               {"CMD", commandBase(r.id)},
                                               {"PAGE", page},
                                               {"GRANTS", grants},
                                               {"UI_LUA", r.ui ? fill(kUiLua, {{"ID", r.id}, {"CMD", commandBase(r.id)}}) : ""},
                                               {"UI_TEST", r.ui ? fill(kUiTest, {{"ID", r.id}}) : ""},
                                               {"UI_README", r.ui ? fill(kUiReadme, {{"ID", r.id}, {"PAGE", page}}) : ""},
                                               {"UI_CLIENT", r.ui ? fill(kUiClient, {{"PAGE", page}}) : ""}};
    std::vector<std::pair<std::string, std::string>> files{
        {"resource.toml", fill(kManifest, v)}, {"config.toml", fill(kConfig, v)}, {"main.lua", fill(kMain, v)},
        {"test.lua", fill(kTest, v)},          {"README.md", fill(kReadme, v)}};
    if (r.ui) {
        files.push_back({"ui/" + page + "/manifest.json", fill(kPageManifest, v)});
        files.push_back({"ui/" + page + "/api.json", fill(kPageApi, v)});
        files.push_back({"ui/" + page + "/index.html", fill(kPageHtml, v)});
        files.push_back({"ui/" + page + "/app.js", fill(kPageJs, v)});
        files.push_back({"ui/" + page + "/style.css", fill(kPageCss, v)});
    }
    std::vector<std::string> written;
    for (const auto &[name, text] : files) {
        writeFile(root / name, text);
        written.push_back(name);
    }
    return written;
}

// --make-sxm <model.obj> <out.sxm> [--lod-distance <m>]: a Wavefront OBJ (Blender: File > Export > Wavefront, triangulated
// or not) as a SixM mesh for a resource's stream folder (docs/developers/STREAM_CONTENT.md). Checked like the server
// checks it before writing.
int makeSxm(int argc, char **argv) {
    if (argc < 4) {
        std::cout << "usage: sixm-server --make-sxm <model.obj> <out.sxm> [--lod-distance <metres>]\n";
        return 2;
    }
    float lodDistance = 150.f;
    for (int i = 4; i + 1 < argc; i += 2)
        if (std::string(argv[i]) == "--lod-distance") lodDistance = std::stof(argv[i + 1]);
    std::ifstream in(argv[2], std::ios::binary);
    if (!in) {
        std::cout << "error: " << argv[2] << " cannot be read\n";
        return 1;
    }
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    sixm::stream::Sxm mesh;
    if (const auto why = sixm::stream::sxmFromObj(text, mesh, lodDistance); !why.empty()) {
        std::cout << "error: " << argv[2] << ": " << why << "\n";
        return 1;
    }
    const auto bytes = sixm::stream::writeSxm(mesh);
    if (const auto why = sixm::stream::checkFile(sixm::stream::Kind::model, bytes); !why.empty()) {
        std::cout << "error: " << why << "\n";
        return 1;
    }
    std::ofstream out(argv[3], std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!out) {
        std::cout << "error: " << argv[3] << " cannot be written\n";
        return 1;
    }
    std::size_t vertices = 0, triangles = 0;
    for (const auto &lod : mesh.lods)
        for (const auto &p : lod.parts) vertices += p.vertices(), triangles += p.indices.size() / 3;
    std::cout << "wrote " << argv[3] << ": " << bytes.size() << " bytes, " << mesh.materials.size() << " material slots, " << vertices
              << " vertices, " << triangles << " triangles\n";
    return 0;
}

bool isTool(std::string_view a) {
    return a == "--new-resource" || a == "--check-resources" || a == "--test-resource" || a == "--make-sxm" || a == "--dev-help";
}

int run(int argc, char **argv) try {
    const std::string tool = argv[1];
    if (tool == "--new-resource")
        return newResource(argc, argv);
    if (tool == "--check-resources")
        return checkResources(argc, argv);
    if (tool == "--test-resource")
        return testResource(argc, argv);
    if (tool == "--make-sxm")
        return makeSxm(argc, argv);
    return usage();
} catch (const std::exception &e) {
    std::cout << "error: " << e.what() << "\n";
    return 1;
}

} // namespace sixm::dev
