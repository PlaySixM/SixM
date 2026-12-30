// The resource API's rules without a running game server (server/resource_api.hpp): operator
// configuration, reserved names, which names a resource may use, and the store through Lua against
// a real SQLite file. tests/resource-api.ps1 covers the rest end to end.
#include "server/resource_api.hpp"

#include <msix/data/sqlite.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>

using namespace sixm;
namespace scr = msix::script;
namespace fs = std::filesystem;
using scr::Value;

namespace {
int checks = 0;
void check(bool ok, const std::string &what) {
    if (!ok)
        throw std::runtime_error("FAILED: " + what);
    ++checks;
}

Value toml(const std::string &text) {
    auto v = scr::parse_toml(text, "test.toml");
    if (!v)
        throw std::runtime_error("test TOML: " + v.error().message());
    const Value *s = v.value().find("resource_api");
    return s ? *s : Value();
}
bool refused(const std::string &text, const std::string &needle) {
    try {
        (void)ResourceApi::parseConfig(toml(text));
    } catch (const std::runtime_error &e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

void run() {
    // Configuration.
    auto c = ResourceApi::parseConfig(toml("[resource_api]\nstore_max_keys = 7\nevents_per_second = 2.5\nevent_burst = 3\n"
                                           "[resource_api.namespaces]\n\"acme.taxi\" = [\"taxi.*\", \"phone.notify\"]\n"
                                           "[resource_api.ui]\n\"acme.taxi\" = [\"taxi\", \"phone\"]\n"));
    check(c.storeMaxKeys == 7 && c.eventsPerSecond == 2.5 && c.eventBurst == 3, "limits are read");
    check(c.namespaces["acme.taxi"].size() == 2 && c.uiTargets["acme.taxi"][1] == "phone", "namespaces and UI targets are read");
    check(ResourceApi::parseConfig(Value()).storeMaxKeys == 100000, "no section: defaults");
    check(refused("[resource_api.namespaces]\n\"a.b\" = [\"bank.*\"]\n", "reserved"), "granting a reserved prefix is refused");
    check(refused("[resource_api.namespaces]\n\"a.b\" = [\"wallet.changed\"]\n", "reserved"), "granting a reserved exact name is refused");
    check(refused("[resource_api.namespaces]\n\"a.b\" = [\"Taxi.*\"]\n", "invalid entry"), "an invalid pattern is refused");
    check(refused("[resource_api.namespaces]\n\"a.b\" = [\"*\"]\n", "invalid entry"), "a bare * is refused");
    check(refused("[resource_api.namespaces]\n\"a.b\" = \"taxi.*\"\n", "list of strings"), "a string instead of a list is refused");
    check(refused("[resource_api.ui]\n\"a.b\" = [\"\"]\n", "invalid entry"), "an empty UI id is refused");
    check(refused("[resource_api]\nstore_max_keys = 0\n", "store_max_keys"), "store_max_keys 0 is refused");
    check(refused("[resource_api]\nevents_per_second = -1\n", "events_per_second"), "a negative rate is refused");
    check(refused("[resource_api]\nevent_burst = 0\n", "event_burst"), "burst 0 is refused");

    // Reserved names: the server's own methods and events.
    for (const char *n : {"bank.summary", "wallet.changed", "inventory.list", "characters.list", "hud.snapshot", "gameplay.character.created",
                          "world.state", "player.vitals", "jobs.list", "ui.anything", "msix.x", "sixm.x"})
        check(ResourceApi::reserved(n), std::string("reserved: ") + n);
    for (const char *n : {"acme.taxi.book", "phone.notify", "taxi.book", "banking.x", "worldwide.x"})
        check(!ResourceApi::reserved(n), std::string("not reserved: ") + n);

    // Which names a resource may use, with a real manager and database.
    const fs::path dir = fs::temp_directory_path() / ("sixm-resource-api-" + std::to_string(std::random_device{}()));
    fs::create_directories(dir / "resources");
    struct Cleanup {
        fs::path d;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(d, ec);
        }
    } cleanup{dir};
    {
        auto db = msix::data::Database::open(msix::data::make_sqlite_provider({dir / "test.db"}));
        check(db.ok(), "database opens");
        scr::ManagerConfig mc;
        mc.resources_directory = dir / "resources";
        mc.grants["acme.taxi"] = {"store", "ui.methods", "ui.events", "commands.register"};
        auto rm = scr::ResourceManager::create(std::move(mc));
        check(rm.ok(), "resource manager");
        auto &manager = *rm.value();
        ResourceApi::Host host;
        host.online = [](const std::string &) { return false; };
        host.sessionOfCharacter = [](const std::string &) { return std::nullopt; };
        host.activeSessions = [] { return std::vector<std::string>{}; };
        host.deliver = [](const std::string &, std::string) {};
        std::int64_t now = 1'000'000;
        host.now = [&] { return now; };
        c.storeMaxKeys = 1000; // the store checks below write more than the 7 keys configured above
        auto api = ResourceApi::install(manager, *db.value(), c, host);
        check(api->mayUse("acme.taxi", "acme.taxi.book") && api->mayUse("acme.taxi", "acme.taxi.sub.deep"), "own names");
        check(!api->mayUse("acme.taxi", "acme.taxis.book") && !api->mayUse("acme.taxi", "acme.taxi"), "a longer id or the bare id is not its own");
        check(api->mayUse("acme.taxi", "taxi.book") && api->mayUse("acme.taxi", "taxi.a.b") && !api->mayUse("acme.taxi", "taxi"),
              "a granted prefix covers names below it, not the prefix itself");
        check(api->mayUse("acme.taxi", "phone.notify") && !api->mayUse("acme.taxi", "phone.notify.x") && !api->mayUse("acme.taxi", "phone.other"),
              "an exact grant covers that name only");
        check(!api->mayUse("acme.other", "taxi.book"), "grants are per resource");
        check(!api->mayUse("bank", "bank.x"), "a resource named after a reserved prefix still cannot use it");

        // The store through Lua, with an injected clock for expiry. The resource is driven through its
        // commands, which every MSix scripting version can call from the host (call_export needs 0.2.1).
        fs::create_directories(dir / "resources" / "acme.taxi");
        std::ofstream(dir / "resources" / "acme.taxi" / "resource.toml")
            << "[resource]\nid = \"acme.taxi\"\nname = \"t\"\nversion = \"1.0.0\"\nscripts = [\"main.lua\"]\n"
               "permissions = [\"store\", \"ui.methods\", \"commands.register\"]\n";
        std::ofstream(dir / "resources" / "acme.taxi" / "main.lua")
            << "local function opts(ttl, absent)\n"
               "  local o\n"
               "  if ttl and ttl ~= '-' then o = {ttl_s = tonumber(ttl)} end\n"
               "  if absent == 'absent' then o = o or {}; o.if_absent = true end\n"
               "  return o\n"
               "end\n"
               "msix.commands.register('t-put', '', function(a)\n"
               "  local o = opts(a[3], a[4])\n"
               "  if o then return msix.store.set(a[1], tonumber(a[2]), o) end\n"
               "  return msix.store.set(a[1], tonumber(a[2]))\n"
               "end)\n"
               "msix.commands.register('t-get', '', function(a) return msix.store.get(a[1]) end)\n"
               "msix.commands.register('t-incr', '', function(a)\n"
               "  if a[3] then return msix.store.incr(a[1], tonumber(a[2]), opts(a[3])) end\n"
               "  return msix.store.incr(a[1])\n"
               "end)\n"
               "msix.commands.register('t-single', '', function(a) return msix.store.set('s:' .. a[1], tonumber(a[1])) end)\n"
               "msix.commands.register('t-batch', '', function(a) local t = {} for i = 1, tonumber(a[1]) do t['b:' .. i] = i end return msix.store.set_many(t) end)\n"
               // A UI method served by a command (every scripting version), and the refusals around it.
               "msix.commands.register('t-ui', '', function(a)\n"
               "  local c = msix.ui.call()\n"
               "  if c.params.fail then return msix.ui.error('no_luck', 'Try again') end\n"
               "  return {session = a[1], echo = c.params.x, method = c.method, character = c.character_id}\n"
               "end)\n"
               "msix.ui.register_method({method = 'acme.taxi.echo', command = 't-ui'})\n"
               "msix.commands.register('t-outside', '', function() local ok, err = pcall(msix.ui.call) return ok and 'ok' or tostring(err) end)\n"
               "msix.commands.register('t-foreign', '', function() local ok, err = pcall(msix.ui.register_method, {method = 'acme.taxi.x', command = 'nope'}) return ok and 'ok' or tostring(err) end)\n"
               "msix.commands.register('t-export', '', function() local ok, err = pcall(msix.ui.register_method, {method = 'acme.taxi.y', export = 'put'}) return ok and 'ok' or tostring(err) end)\n";
        manager.discover();
        const auto started = manager.start("acme.taxi");
        check(started.ok(), "resource starts: " + started.message());
        auto cmd = [&](const char *name, std::vector<std::string> args) { return manager.execute_command(name, args); };
        auto put = [&](const char *k, const char *v, const char *ttl = "-", const char *absent = "-") { return cmd("t-put", {k, v, ttl, absent}); };
        auto get = [&](const char *k) { return cmd("t-get", {k}).value(); };
        check(put("a", "1", "10").ok(), "set with ttl");
        check(get("a").as_int() == 1, "readable before expiry");
        now += 10;
        check(get("a").is_nil(), "expired exactly at ttl_s");
        check(put("a", "2", "-", "absent").value().as_bool(), "an expired key counts as absent");
        auto n1 = cmd("t-incr", {"c", "1", "5"});
        now += 3;
        auto n2 = cmd("t-incr", {"c", "1", "100"});
        now += 3;
        auto n3 = cmd("t-incr", {"c"});
        check(n1.value().as_int() == 1 && n2.value().as_int() == 2 && n3.value().as_int() == 1,
              "an incr window keeps the expiry it was created with, then starts again");
        check(!put("b", "1", "0").ok(), "ttl_s 0 is refused");

        // UI methods served by a command: the page's call reaches the handler with the caller's
        // identity from the connection; msix.ui.error refuses; outside a call msix.ui.call() fails.
        const ResourceApi::Caller caller{"sess-1", "acc-1", "chr-1", "Ada", "ada"};
        auto reply = api->call("acme.taxi.echo", msix::server::Json::object({{"x", msix::server::Json("hi")}}), 7, caller, "taxi");
        check(reply && reply->find("\"echo\":\"hi\"") != std::string::npos && reply->find("\"session\":\"sess-1\"") != std::string::npos &&
                  reply->find("\"character\":\"chr-1\"") != std::string::npos && reply->find("\"method\":\"acme.taxi.echo\"") != std::string::npos,
              "a command serves a UI method: " + reply.value_or("<none>"));
        auto refusal = api->call("acme.taxi.echo", msix::server::Json::object({{"fail", msix::server::Json(true)}}), 8, caller, "");
        check(refusal && refusal->find("no_luck") != std::string::npos, "msix.ui.error from a command handler: " + refusal.value_or("<none>"));
        check(!api->call("acme.taxi.unknown", msix::server::Json::object(), 9, caller, ""), "an unregistered method is not served");
        check(cmd("t-outside", {}).value().as_string().find("only while") != std::string::npos, "msix.ui.call() outside a page call is refused");
        check(cmd("t-foreign", {}).value().as_string().find("is not a command of acme.taxi") != std::string::npos,
              "a method cannot name a command the resource did not register");
        const std::string exportRoute = cmd("t-export", {}).value().as_string();
        check(ResourceApi::exportMethods() ? exportRoute == "ok" : exportRoute.find("0.2.1") != std::string::npos,
              "export handlers: served from scripting 0.2.1, refused with the version before: " + exportRoute);

        // What writes cost with the server's SQLite settings (synchronous=FULL): single writes,
        // one per script call, against one set_many of 50. Reported, never asserted: a busy disk
        // can take over 20 ms per durable commit, which says nothing about correctness.
        auto timed = [&](const char *fn, const char *arg, std::string &outcome) {
            const auto t0 = std::chrono::steady_clock::now();
            auto r = cmd(fn, {arg});
            if (!r)
                outcome = " (" + std::string(fn) + " did not finish: " + r.error().message().substr(0, 60) + ")";
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        };
        std::string notes;
        double singles = 0;
        for (const char *i : {"1", "2", "3", "4", "5"})
            singles += timed("t-single", i, notes);
        const double batch = timed("t-batch", "50", notes);
        std::cout << "store cost: " << singles / 5 << " ms per single write (5 calls); one set_many of 50 " << batch << " ms" << notes << "\n";
        manager.stop_all();
    }
}
} // namespace

int main() {
    try {
        run();
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    std::cout << "resource-api-rules: " << checks << " checks passed\n";
    return 0;
}
