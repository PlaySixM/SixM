// msix.weapons, msix.players.control and the checks of online.blips (server/player_loadout.hpp, server/map_places.hpp):
// what the player's game is told, what is kept for a new body, and when it ends. No game, no network.
#include "server/map_places.hpp"
#include "server/player_loadout.hpp"

#include <iostream>
#include <stdexcept>

namespace {
using namespace sixm;
using msix::script::Value;
constexpr std::int64_t pistol = 0x5875B5DC, knife = 0x936EE6A6;

void check(bool ok, const std::string &why) {
    if (!ok) throw std::runtime_error("FAILED: " + why);
    std::cout << "  [ ok ] " << why << '\n';
}
Value weapon(const char *w, std::int64_t ammo = -1) {
    Value::Map m{{"weapon", Value(w)}};
    if (ammo >= 0) m.push_back({"ammo", Value(ammo)});
    return Value(std::move(m));
}
Value list(Value::Array a) { return Value::map({{"weapons", Value(std::move(a))}}); }
std::vector<loadout::Item> read(const Value &v, bool names = false) {
    std::string error;
    auto r = loadout::items(v, names ? loadout::maxTake : loadout::maxGive, names, error);
    if (!r) throw std::runtime_error("FAILED: " + error);
    return *r;
}
std::string refused(const Value &v, bool names = false) {
    std::string error;
    return loadout::items(v, names ? loadout::maxTake : loadout::maxGive, names, error) ? std::string() : error;
}
std::int64_t serial(const Value &v) { return v.find("serial")->as_int(); }

void weapons() {
    check(read(weapon("0x5875B5DC", 30)) == std::vector<loadout::Item>{{std::uint32_t(pistol), 30}}, "one weapon by its hash");
    check(!read(weapon("WEAPON_PISTOL")).front().ammo, "without ammo the game decides the rounds");
    check(!refused(weapon("not a name")).empty() && !refused(weapon("0x5875B5DC", 10000)).empty(), "a bad name and too many rounds are refused");
    check(!refused(list({weapon("0x5875B5DC"), weapon("0x5875b5dc")})).empty(), "a weapon listed twice is refused");
    check(read(Value::map({{"weapons", Value(Value::Map{})}})).empty(), "an empty Lua table is an empty list");
    check(read(list({Value("0x5875B5DC"), Value("0x936EE6A6")}), true).size() == 2, "a remove takes plain names");
    Value::Array many;
    for (int i = 1; i <= 17; ++i) many.push_back(weapon(("0x000000" + std::string(i < 10 ? "0" : "") + std::to_string(i)).c_str()));
    check(!refused(list(many)).empty(), "17 weapons are more than one notice holds");

    loadout::Book book;
    std::string error;
    auto n = book.give("7", read(weapon("0x5875B5DC", 30)), error);
    check(n && serial(*n) == 1 && !n->find("clear")->as_bool() && n->find("give")->as_array().front().find("hash")->as_int() == pistol &&
              n->find("give")->as_array().front().find("ammo")->as_int() == 30 && n->find("take")->as_array().empty(),
          "a give: the serial starts at 1, nothing is cleared, exactly 30 rounds");
    check(!book.again("7") && !book.owns("7"), "a give without a set is given once, not after a respawn");
    const auto set = book.set("7", "acme.police", 1, read(list({weapon("0x5875B5DC", 60)})));
    check(serial(set) == 2 && set.find("clear")->as_bool() && book.owns("7"), "a set clears first and is kept");
    n = book.give("7", read(list({weapon("0x5875B5DC", 12), weapon("0x936EE6A6")})), error);
    auto again = book.again("7");
    check(again && serial(*again) == 4 && again->find("clear")->as_bool() && again->find("give")->as_array().size() == 2 &&
              again->find("give")->as_array().front().find("ammo")->as_int() == 12 && !again->find("give")->as_array().back().find("ammo"),
          "after a give the kept list has the new weapon and the new rounds");
    const auto gone = book.remove("7", read(weapon("0x936EE6A6")));
    check(gone.find("take")->as_array().front().as_int() == knife && book.list("7")->size() == 1, "a removed weapon leaves the list too");
    Value::Array fill;
    for (int i = 1; i <= 16; ++i) fill.push_back(weapon(("0x000000" + std::string(i < 10 ? "0" : "") + std::to_string(i)).c_str()));
    check(!book.give("7", read(list(fill)), error) && !error.empty() && book.list("7")->size() == 1, "a list over 16 is refused whole");
    check(!book.again("8"), "another player is not touched");
    book.sweep([](const std::string &) { return 1u; });
    check(book.owns("7"), "the resource still runs: the list stays");
    book.sweep([](const std::string &) { return 2u; });
    check(!book.owns("7") && !book.again("7"), "the resource started over: the list ends");
    (void)book.set("7", "a", 1, {});
    check(book.again("7")->find("give")->as_array().empty(), "a set of nothing is kept as nothing");
    book.ended("7");
    check(!book.owns("7") && serial(*book.give("7", read(weapon("0x5875B5DC")), error)) == 8, "the character ends it; the serial goes on");
    (void)book.set("7", "a", 1, read(weapon("0x5875B5DC", 60)));
    book.resumed("7", "12");
    again = book.again("12");
    check(!book.owns("7") && again && serial(*again) == 10 && again->find("give")->as_array().size() == 1, "a lost connection comes back with a new number: the list and its serial go with it");
    book.resumed("99", "12");
    book.resumed("12", "12");
    check(book.owns("12"), "somebody who had none changes nothing");
}

void control() {
    std::string error;
    const auto cuffed = loadout::control(Value::map({{"session", Value("7")}, {"pose", Value("cuffed")}, {"weapons", Value(false)}, {"vehicles", Value(false)}}), error);
    check(cuffed && !cuffed->normal() && !cuffed->freeze, "cuffed without weapons and vehicles");
    const auto data = loadout::controlData(*cuffed);
    check(data.as_map().size() == 3 && !data.find("freeze"), "the notice leaves out what is normal");
    check(!loadout::control(Value::map({{"pose", Value("dance")}}), error) && !loadout::control(Value::map({{"freez", Value(true)}}), error) &&
              !loadout::control(Value::map({{"freeze", Value("yes")}}), error),
          "an unknown pose, an unknown key and a word for a yes or no are refused");
    loadout::Controls c;
    c.set("7", "roleplay.jobs", 1, *cuffed, 1000);
    check(c.of("7") && !c.harmless("7", 2999) && c.harmless("7", 3000), "a shot already on its way counts; two seconds later none does");
    auto moved = *cuffed;
    moved.freeze = true;
    c.set("7", "roleplay.jobs", 1, moved, 5000);
    check(c.harmless("7", 5001), "another state without weapons does not start those two seconds again");
    check(c.sweep([](const std::string &) { return 1u; }).empty() && c.sweep([](const std::string &) { return 0u; }) == std::vector<std::string>{"7"} && c.empty(),
          "a resource that stopped lets its players go");
    c.set("7", "a", 1, *cuffed, 0);
    c.set("7", "a", 1, loadout::Control{}, 0);
    check(!c.of("7"), "the normal state is no state");
    c.set("7", "a", 1, *cuffed, 0);
    c.resumed("7", "12");
    c.resumed("12", "12");
    check(!c.of("7") && c.of("12") && *c.of("12") == *cuffed && c.harmless("12", 3000), "a lost connection opens no handcuffs");
}

void poses() {
    loadout::Poses board;
    std::map<std::string, std::string> told;
    const auto run = [&](std::vector<loadout::Poses::Posed> posed, std::vector<loadout::Poses::Viewer> viewers) {
        told.clear();
        board.update(posed, viewers, [&](const std::string &s, const Value &v) {
            std::string line;
            for (const auto &p : v.find("poses")->as_array()) line += p.find("entity")->as_string() + "=" + p.find("pose")->as_string() + ";";
            told[s] = line;
        });
    };
    using Told = std::map<std::string, std::string>;
    run({}, {{"1", ""}, {"2", ""}});
    check(told.empty(), "nobody was ever posed: nothing is sent");
    run({{"1", "", "101", "cuffed"}}, {{"1", ""}, {"2", ""}, {"3", "house"}});
    check(told == Told{{"1", ""}, {"2", "101=cuffed;"}, {"3", ""}}, "the others of the instance hear of the pose, the player's own list is without it");
    run({{"1", "", "101", "cuffed"}}, {{"1", ""}, {"2", ""}, {"3", "house"}});
    check(told.empty(), "nothing changed: nothing is sent");
    run({{"1", "house", "101", "cuffed"}}, {{"1", "house"}, {"2", ""}, {"3", "house"}, {"4", "house"}});
    check(told == Told{{"1", ""}, {"2", ""}, {"3", "101=cuffed;"}, {"4", "101=cuffed;"}}, "into a house: gone outside, there for those inside and for one who joins");
    board.joined("4");
    run({{"1", "house", "101", "cuffed"}}, {{"1", "house"}, {"3", "house"}, {"4", "house"}});
    check(told == Told{{"4", "101=cuffed;"}}, "a reconnected game is told once more, only it");
    run({}, {{"3", "house"}, {"4", "house"}});
    check(told == Told{{"3", ""}, {"4", ""}}, "the posed player left: an empty list");
    std::vector<loadout::Poses::Posed> crowd;
    for (int i = 0; i < 40; ++i) crowd.push_back({"p" + std::to_string(i), "", "1", "hands_up"});
    run(crowd, {{"9", ""}});
    check(told["9"].size() == 32 * std::string("1=hands_up;").size(), "at most 32 in a list");
}

void places() {
    std::set<std::string> unknown;
    const auto blips = [&](Value::Map blip) {
        unknown.clear();
        return mapplaces::check(Value::map({{"layer", Value("gas")}, {"blips", Value(Value::Array{Value(std::move(blip))})}}), unknown);
    };
    check(blips({{"kind", Value("area_red")}, {"radius", Value(250)}}).empty() && unknown.empty(), "an area of 250 m");
    check(!blips({{"kind", Value("area_red")}, {"radius", Value(4)}}).empty() && !blips({{"kind", Value("home")}, {"radius", Value(5001.0)}}).empty() &&
              !blips({{"kind", Value("home")}, {"radius", Value("big")}}).empty(),
          "a radius under 5 m, over 5000 m or not a number is refused");
    check(blips({{"kind", Value("gas")}, {"as", Value("taxi")}}).empty() && unknown == std::set<std::string>{"gas"}, "a kind the game has no icon for is named");
    check(mapplaces::check(Value::map({{"layer", Value("x")}, {"blips", Value(Value::Map{})}}), unknown).empty(), "an emptied layer passes");
}
}  // namespace

int main() {
    try {
        weapons();
        control();
        poses();
        places();
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    std::cout << "PLAYER LOADOUT PASSED\n";
}
