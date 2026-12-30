// Operators: roles and permissions (the website's), operators.toml and the in-game command engine
// against a stand-in host. No server, no network.
#include "server/operators.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace sixm::operators;

void check(bool ok, const std::string &why) {
    if (!ok) throw std::runtime_error("FAILED: " + why);
    std::cout << "  [ ok ] " << why << '\n';
}
bool has(const std::string &text, const std::string &part) { return text.find(part) != std::string::npos; }

const std::string ana = "sixm:sxm_0000000001", bo = "sixm:sxm_0000000002", cy = "sixm:sxm_0000000003", dee = "sixm:sxm_0000000004";

/// Records what the commands asked for; answers like a server would.
struct FakeHost final : Host {
    std::vector<Player> online{{"11", ana, "Ana"}, {"12", bo, "Bo"}, {"13", cy, "Cyrus"}, {"14", dee, "Cyra"}};
    std::vector<std::string> executed, records;
    std::string muted;
    float range = 0;
    int hour = -1, minute = -1;
    std::string weather;
    double density = -1;
    bool refuseNext = false;
    std::vector<Player> players() override { return online; }
    Reply execute(const Player &actor, const std::string &line) override {
        executed.push_back(actor.identity + " " + line);
        if (refuseNext) { refuseNext = false; return {false, "the player holds permissions you lack"}; }
        return {true, "done"};
    }
    Reply mute(const Player &t, bool m) override { muted = (m ? "+" : "-") + t.session; return {true, {}}; }
    Reply voiceRange(float m) override { range = m; return {true, {}}; }
    Reply setTime(int h, int m) override { hour = h; minute = m; return {true, {}}; }
    Reply setWeather(const std::string &w) override {
        if (w != "rain") return {false, "unknown weather (rain)"};
        weather = w;
        return {true, {}};
    }
    Reply setDensity(double v) override { density = v; return {true, {}}; }
    std::string serverInfo() override { return "Test server\nPlayers 4/16"; }
    void record(const Player &actor, const std::string &role, const std::string &command, const std::string &target,
                const std::string &outcome, const std::string &) override {
        records.push_back(actor.identity + " " + role + " " + command + " " + target + " " + outcome);
    }
};
}  // namespace

int main() try {
    // Roles: exactly the website dashboard's (sixm-accounts community-model.js).
    check(describe(*permissionsOf("owner")) == "view, configure, moderate, team, security", "owner: view, configure, moderate, team, security");
    check(describe(*permissionsOf("admin")) == "view, configure, moderate", "admin: view, configure, moderate");
    check(describe(*permissionsOf("developer")) == "view, configure", "developer: view, configure");
    check(describe(*permissionsOf("moderator")) == "view, moderate", "moderator: view, moderate");
    check(describe(*permissionsOf("viewer")) == "view", "viewer: view");
    check(!permissionsOf("Owner") && !permissionsOf("root") && !permissionsOf(""), "no other roles, names are exact");

    // Identities: SixM account ids; other providers only for development logins.
    check(validAccountId("sxm_0123456789") && validAccountId("sxm_abcdefghjk"), "account ids in the accounts alphabet");
    check(!validAccountId("sxm_012345678") && !validAccountId("sxm_0123456789a") && !validAccountId("sxm_ABCDEFGHJK") &&
              !validAccountId("sxm_abcdefghik"), "short, long, upper-case and i/l/o/u ids are refused");
    check(identityOf("sxm_0000000001", false) == ana && identityOf(ana, false) == ana, "sxm_... and sixm:sxm_... name the same identity");
    check(identityOf("synthetic:alice", false).empty() && identityOf("synthetic:alice", true) == "synthetic:alice",
          "development identities only where development logins are on");
    check(identityOf("console:local", true).empty() && identityOf("api:dashboard", true).empty(), "the console and API keys are never operators");
    check(shortId(ana) == "sxm_0000000001" && shortId("synthetic:alice") == "synthetic:alice", "short ids");

    // The store: sources, precedence, the file.
    const auto dir = std::filesystem::temp_directory_path() / ("sixm-operators-test-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(dir);
    {
        Store store(dir / "operators.toml");
        store.load();
        check(store.list().empty(), "a missing file is no operators");
        store.setConfigOwners({dee});
        check(store.set({ana, "owner", "local", "Ana", "console:local", 0}).changed, "console sets a local owner");
        check(store.set({bo, "moderator", "website", "Bo", "api:dashboard", 0}).changed, "the website team sets a moderator");
        auto c = store.set({ana, "viewer", "website", {}, "api:dashboard", 0});
        check(c.ok && !c.changed && store.roleOf(ana) == "owner", "a website change leaves a local operator alone");
        c = store.remove(ana, "website");
        check(c.ok && !c.changed && store.find(ana), "a website removal leaves a local operator alone");
        c = store.set({dee, "viewer", "local", {}, "console:local", 0});
        check(!c.ok && store.roleOf(dee) == "owner", "gameplay.toml owners are changed only there");
        check(!store.remove(dee).ok, "and cannot be removed at runtime");
        check(!store.set({cy, "god", "local", {}, "console:local", 0}).ok, "unknown roles are refused");
        check(store.set({bo, "admin", "website", {}, "api:dashboard", 0}).changed && store.roleOf(bo) == "admin", "the website changes its own entry");
        check(store.permissions(bo) == (view | configure | moderate) && store.permissions(cy) == 0, "permissions follow the role");
        std::string error;
        check(store.save(error), "saved");
        std::ifstream in(dir / "operators.toml");
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        check(has(text, "id = \"sxm_0000000001\"") && has(text, "source = \"website\"") && !has(text, "sxm_0000000004"),
              "the file names accounts by id and leaves config owners out");
        Store again(dir / "operators.toml");
        again.setConfigOwners({dee});
        again.load();
        check(again.list().size() == 3 && again.roleOf(ana) == "owner" && again.find(bo)->source == "website" &&
                  again.find(bo)->name == "Bo" && again.roleOf(dee) == "owner", "reloaded: roles, sources and names survive a restart");
        bool threw = false;
        try { Store bad; bad.parse("[[operator]]\nid = \"bob\"\nrole = \"owner\"\n"); } catch (const std::runtime_error &e) { threw = has(e.what(), "operator 1"); }
        check(threw, "a malformed file names the entry and stops the server");
        threw = false;
        try { Store bad; bad.parse("[[operator]]\nid = \"sxm_0000000001\"\nrole = \"owner\"\n[[operator]]\nid = \"sxm_0000000001\"\nrole = \"viewer\"\n"); }
        catch (const std::runtime_error &e) { threw = has(e.what(), "twice"); }
        check(threw, "an account listed twice is refused");
    }
    std::filesystem::remove_all(dir);

    // In-game commands.
    Store store;
    store.set({ana, "owner", "local", {}, "console:local", 0});
    store.set({bo, "moderator", "website", {}, "api:dashboard", 0});
    store.set({cy, "developer", "local", {}, "console:local", 0});
    FakeHost host;
    Commands cmd(store, host);
    const Player A{"11", ana, "Ana"}, B{"12", bo, "Bo"}, C{"13", cy, "Cyrus"}, D{"14", dee, "Cyra"};

    auto r = cmd.run(D, "/help");
    check(r.ok && has(r.text, "/help") && !has(r.text, "/kick") && has(r.text, "staff"), "/help for a player lists only /help");
    r = cmd.run(B, "/help");
    check(has(r.text, "/kick") && has(r.text, "/players") && !has(r.text, "/time"), "/help for a moderator: moderate and view commands");
    r = cmd.run(C, "/help");
    check(has(r.text, "/time") && has(r.text, "/resource restart") && !has(r.text, "/ban"), "/help for a developer: configure and view commands");
    r = cmd.run(D, "/kick Bo");
    check(!r.ok && r.text == "/kick is for server staff." && host.executed.empty(), "a player cannot kick");
    check(host.records.back() == dee + "  kick  denied", "the refusal is recorded with who tried");
    r = cmd.run(C, "/ban Bo");
    check(!r.ok && has(r.text, "moderate permission") && has(r.text, "developer"), "a developer is refused moderation with a clear message");
    r = cmd.run(B, "/time 12");
    check(!r.ok && has(r.text, "configure") && host.hour == -1, "a moderator cannot change the world");

    r = cmd.run(B, "/kick cyru being rude");
    check(r.ok && host.executed.back() == bo + " kick 13 \"being rude\"", "/kick finds a player by name prefix and runs kick as the moderator");
    check(host.records.back() == bo + " moderator kick sxm_0000000003 (Cyrus) ok", "the kick is recorded with actor, role and target");
    r = cmd.run(B, "/kick cy");
    check(!r.ok && has(r.text, "Cyrus") && has(r.text, "Cyra"), "an ambiguous name lists the matches");
    r = cmd.run(B, "/kick nobody");
    check(!r.ok && has(r.text, "no player"), "an unknown player");
    host.refuseNext = true;
    r = cmd.run(B, "/kick Ana");
    check(!r.ok && has(r.text, "permissions you lack") && host.records.back().ends_with(" failed"), "the server's refusal (someone more privileged) is passed on");
    r = cmd.run(B, "/ban Cyra 30 \"griefing\" again");
    check(r.ok && host.executed.back() == bo + " ban add " + dee + " 30m \"\\\"griefing\\\" again\"", "/ban with minutes and a quoted reason");
    r = cmd.run(B, "/ban sxm_0000000009");
    check(r.ok && host.executed.back() == bo + " ban add sixm:sxm_0000000009 \"Banned by Bo\"", "/ban by account id: an offline player, permanent");
    r = cmd.run(B, "/ban Cyra 5times");
    check(r.ok && has(host.executed.back(), "\"Reason: 5times\"") && !has(host.executed.back(), " 5m"), "a reason is not taken for minutes");
    r = cmd.run(B, "/ban Bo");
    check(!r.ok && has(r.text, "yourself"), "no banning yourself");
    r = cmd.run(B, "/ban Cyra 0");
    check(!r.ok && has(r.text, "525600"), "minutes are bounded");
    r = cmd.run(B, "/unban Cyra");
    check(r.ok && host.executed.back() == bo + " ban remove " + dee, "/unban by a name seen this session");
    r = cmd.run(B, "/unban sxm_0000000009");
    check(r.ok && host.executed.back() == bo + " ban remove sixm:sxm_0000000009", "/unban by account id");
    r = cmd.run(B, "/mute Ana");
    check(r.ok && host.muted == "+11", "/mute");
    r = cmd.run(B, "/unmute ana");
    check(r.ok && host.muted == "-11", "/unmute");
    r = cmd.run(B, "/announce Restart in ~r~5 minutes");
    check(r.ok && host.executed.back() == bo + " announce \"Restart in r5 minutes\"", "/announce, colour codes removed");
    r = cmd.run(A, "/tp Bo");
    check(!r.ok && has(r.text, "not available yet"), "/tp says it is not available yet");

    r = cmd.run(C, "/time 21:30");
    check(r.ok && host.hour == 21 && host.minute == 30, "/time 21:30");
    check(!cmd.run(C, "/time 24").ok && !cmd.run(C, "/time 7:60").ok && !cmd.run(C, "/time noon").ok, "/time bounds");
    r = cmd.run(C, "/weather RAIN");
    check(r.ok && host.weather == "rain", "/weather");
    r = cmd.run(C, "/weather snow");
    check(!r.ok && has(r.text, "unknown weather"), "an unsupported weather is refused by the world");
    r = cmd.run(C, "/density 0.25");
    check(r.ok && host.density == 0.25, "/density 0.25");
    check(!cmd.run(C, "/density 1.5").ok && !cmd.run(C, "/density x").ok && !cmd.run(C, "/density 0.5x").ok, "/density bounds");
    r = cmd.run(C, "/voicerange 40");
    check(r.ok && host.range == 40, "/voicerange 40");
    check(!cmd.run(C, "/voicerange 51").ok && !cmd.run(C, "/voicerange 0").ok, "/voicerange bounds");
    r = cmd.run(C, "/resource restart online.chat");
    check(r.ok && host.executed.back() == cy + " resource restart online.chat", "/resource restart as the developer");
    check(!cmd.run(C, "/resource restart ../x").ok, "resource ids are checked");

    r = cmd.run(B, "/players");
    check(r.ok && has(r.text, "4 players") && has(r.text, "Ana  sxm_0000000001  owner") &&
              has(r.text, "Cyra  sxm_0000000004\nCyrus  sxm_0000000003  developer"), "/players: names, account ids and roles");
    r = cmd.run(B, "/serverinfo");
    check(r.ok && has(r.text, "Test server"), "/serverinfo");
    r = cmd.run(A, "/frobnicate");
    check(!r.ok && has(r.text, "Unknown command /frobnicate"), "unknown commands");
    check(cleanText("a\tb  ~g~c\x01", 100) == "a b gc", "text cleaning");
    check(quote("say \"hi\" \\o/") == "\"say \\\"hi\\\" \\\\o/\"", "argument quoting");
    std::cout << "OPERATORS PASSED\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
