#include "server/modes.hpp"
#include <msix/scripting/manifest.hpp>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

using namespace sixm::modes;

static const Value &get(const Value &map, std::string_view key) {
    auto field = map.find(key);
    if (!field) throw std::runtime_error(std::string("missing ") + std::string(key));
    return *field;
}

static bool contains(const Value &map, const char *key, const char *name) {
    const auto &list = get(map, key).as_array();
    return std::any_of(list.begin(), list.end(), [name](const Value &v) { return v.is_string() && v.as_string() == name; });
}

static void check(bool result, const char *what) {
    if (!result) throw std::runtime_error(what);
    std::cout << "ok " << what << '\n';
}

static Value parse(const std::string &text) {
    auto cfg = msix::script::parse_toml(text);
    if (!cfg) throw std::runtime_error(cfg.error().message());
    return std::move(cfg).value();
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    std::ifstream in(argv[1]);
    std::ostringstream data;
    data << in.rdbuf();
    auto stock = data.str();
    auto realm = stock.find("realm = \"official\"");
    if (realm == std::string::npos) return 3;
    stock.replace(realm, std::string("realm = \"official\"").size(), "realm = \"community\"");
    Mode mode;
    const auto effective = apply({}, "roleplay", parse(stock), mode);
    const auto &cmd = get(effective, "player_commands"), &ui = get(effective, "ui");
    check(mode.communityDefaults && !mode.characterFallback, "community preset inherits Roleplay");
    check(contains(cmd,"allowed","pay") && contains(cmd,"allowed","me") && contains(cmd,"allowed","jobs") &&
          !contains(cmd,"allowed","spawncar") && contains(cmd,"no_session","apartments"), "Roleplay commands");
    check(contains(ui,"resources","character") && contains(ui,"hud_modules","economy"), "picker and economy HUD");
    check(!get(get(get(effective,"resource_config"),"gameplay.characters"),"auto_select").as_bool(), "picker remains manual");
    check(!get(get(get(effective,"resource_config"),"gameplay.characters"),"auto_create").as_bool(), "first join opens creation");
    // The preset of 0.2.45, and one with every command 0.2.46 adds: both are SixM's own list.
    auto old = stock, latest = stock;
    for (const std::string name : {"texts", "deal", "courier", "city"}) {
        const auto entry = "\"" + name + "\",";
        if (const auto at = old.find(entry); at != std::string::npos) old.erase(at, entry.size());
        if (latest.find(entry) == std::string::npos) latest.insert(latest.find("\"money-give\","), entry + " ");
    }
    for (const auto &preset : {old, latest}) {
        const auto rp = apply({}, "roleplay", parse(preset), mode);
        check(contains(get(rp,"player_commands"),"allowed","me") && contains(get(rp,"player_commands"),"allowed","pay") &&
              !contains(get(rp,"player_commands"),"allowed","spawncar") && mode.communityDefaults && mode.ownCommands.empty(),
              "SixM's own additions keep Roleplay's list");
    }
    check(contains(get(parse(latest),"player_commands"),"allowed","courier") && !contains(get(parse(old),"player_commands"),"allowed","texts"), "the two presets differ");
    // One command of the owner's own: the list is theirs, exactly as written.
    for (const auto &preset : {old, latest}) {
        auto grown = preset;
        grown.insert(grown.find("\"money-give\","), "\"casino\", ");
        const auto more = apply({}, "roleplay", parse(grown), mode);
        check(get(get(more,"player_commands"),"allowed") == get(get(parse(grown),"player_commands"),"allowed") &&
              contains(get(more,"player_commands"),"allowed","spawncar") && !contains(get(more,"player_commands"),"allowed","me"),
              "a list with an owner's command stays exactly that list");
        check(mode.ownCommands == std::vector<std::string>{"casino"}, "the hint names the owner's command only");
    }
    auto changed = stock;
    changed.replace(changed.find("\"money-give\","), std::string("\"money-give\",").size(), "");
    const auto custom = apply({}, "roleplay", parse(changed), mode);
    check(!contains(get(custom,"player_commands"),"allowed","me") && !contains(get(custom,"player_commands"),"allowed","money-give"),
          "preserve a customised command policy");
    const auto manual = apply({}, "roleplay", parse("[ui]\nresources = [\"hud\", \"chat\"]\n"), mode);
    check(mode.characterFallback && get(get(get(manual,"resource_config"),"gameplay.characters"),"auto_select").as_bool() &&
          !contains(get(manual,"ui"),"resources","character"), "missing picker resumes last character");
    check(get(get(get(manual,"resource_config"),"gameplay.characters"),"auto_create").as_bool(), "first join without a picker");
    const auto edited = apply({}, "roleplay", parse("[ui]\n\"resources-\" = [\"character\"]\n"), mode);
    check(mode.characterFallback && !contains(get(edited,"ui"),"resources","character"), "picker removed by list edit");
    const auto free = apply({}, "freeroam", parse(stock), mode);
    check(!mode.communityDefaults && !mode.characterFallback && contains(get(free,"player_commands"),"allowed","spawncar"),
          "Freeroam unaffected");
}
