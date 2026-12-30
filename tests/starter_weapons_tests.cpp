// Starter weapons (0.2.43): gameplay.toml [spawn] starter_weapons on the server (server/starter_weapons.hpp), the
// player.starter_weapons notice and the client's record (client/starter_weapons_link.hpp), and the rules the SixM Menu
// gives and takes back by (adapters/larp/starter_weapons.hpp). No game, no network: the game's answers are stand-ins.
#include "server/starter_weapons.hpp"
#include "adapters/larp/starter_weapons.hpp"
#if defined(_WIN32) && __has_include(<msix/runtime/sdk/json.hpp>)
#include "client/starter_weapons_link.hpp"
#define SIXM_TEST_STARTER_CLIENT 1
#endif

#include <msix/scripting/scripting.hpp>

#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace scr = msix::script;
namespace larp = sixm::larp;
namespace starter = sixm::starter;
using scr::Value;
using Kind = larp::StarterAction::Kind;
using Given = larp::StarterWeaponPlan::Given;
using Occasion = larp::StarterWeaponPlan::Occasion;

constexpr std::uint32_t kPistol = 0x5875B5DCu;  // Klose K17 (the Online preset's)
constexpr std::uint32_t kKnife = 0x936EE6A6u;   // any second hash

void check(bool ok, const std::string &why) {
    if (!ok) throw std::runtime_error("FAILED: " + why);
    std::cout << "  [ ok ] " << why << '\n';
}
Value spawnSection(const std::string &text) {
    auto parsed = scr::parse_toml(text, "test");
    if (!parsed) throw std::runtime_error("bad test TOML: " + parsed.error().message());
    const Value *s = parsed.value().find("spawn");
    return s ? *s : Value();
}
starter::Config config(const std::string &text) { return starter::parse(spawnSection(text)); }
std::string refused(const std::string &text) {
    try {
        (void)config(text);
    } catch (const std::runtime_error &e) {
        return e.what();
    }
    return {};
}
bool has(const std::string &text, const std::string &part) { return text.find(part) != std::string::npos; }

// ---- server ---------------------------------------------------------------------------------------------------------
void serverConfig() {
    check(config("").weapons.empty(), "no [spawn]: nobody is given anything");
    check(config("[spawn]\n").weapons.empty(), "[spawn] without starter_weapons: nothing");
    const auto c = config("[spawn]\nstarter_weapons = [{weapon = \"0x5875B5DC\", ammo = 120}]\n");
    check(c.weapons.size() == 1 && c.weapons[0].hash == kPistol && c.weapons[0].ammo == 120 && c.weapons[0].name == "0x5875B5DC",
          "the Online preset's line: the Klose K17 with 120 rounds");
    const auto s = config("[spawn]\nstarter_weapons_components_experimental = true\nstarter_weapons = [{weapon = \"0x5875B5DC\", ammo = 120, components = [\"0x15DDE7F6\", \"0x15dde7f6\", \"COMPONENT_X\"]}]\n");
    check(s.weapons[0].components.size() == 2 && s.weapons[0].components[0] == 0x15DDE7F6u && s.weapons[0].components[1] == starter::joaat("component_x"),
          "components: hashes or names, a repeat dropped");
    check(c.weapons[0].components.empty(), "no components: none");
    check(s.componentsExperimental && !c.componentsExperimental, "final review #7: components only behind the experimental switch");
    const auto e = config("[spawn]\nstarter_weapons_components_experimental = false\nstarter_weapons = [{weapon = \"0x5875B5DC\", components = []}]\n");
    check(e.weapons.size() == 1 && e.weapons[0].components.empty() && !e.componentsExperimental,
          "an empty components list needs no switch (the Online preset's line)");
    const auto t = config("[[spawn.starter_weapons]]\nweapon = \"WEAPON_PISTOL\"\nammo = 60\n[[spawn.starter_weapons]]\nweapon = \"0x936ee6a6\"\n");
    check(t.weapons.size() == 2 && t.weapons[0].hash == 0x1B06D571u && t.weapons[0].ammo == 60 && t.weapons[1].hash == kKnife &&
              t.weapons[1].ammo == 0,
          "tables work too; a name is the game's joaat of it (WEAPON_PISTOL = 0x1B06D571), lower-case hex is fine, ammo defaults to 0");
    check(starter::weaponHash("weapon_pistol") == starter::weaponHash("WEAPON_PISTOL"), "names are case-blind, as the game hashes them");
    check(!starter::weaponHash("0x") && !starter::weaponHash("0x123456789") && !starter::weaponHash("0xZZ") && !starter::weaponHash("0x0") &&
              !starter::weaponHash("") && !starter::weaponHash("pistol!") && !starter::weaponHash("WEAPON_UNARMED") &&
              !starter::weaponHash("0x5595784F"),
          "not a weapon: an empty or overlong hex, a non-hex digit, zero, punctuation, unarmed (GTA V's and GTA VI's)");
    const std::string full = "[spawn]\nstarter_weapons = [" + [] {
        std::string s;
        for (int i = 1; i <= 9; ++i) s += (i > 1 ? ", " : "") + std::string("{weapon = \"0x") + std::to_string(i) + "\"}";
        return s;
    }() + "]\n";
    struct Bad { const char *toml, *says; };
    for (const Bad &b : {Bad{"[spawn]\nstarter = 1\n", "unknown key \"starter\""},
                         Bad{"spawn = 3\n", "must be a table"},
                         Bad{"[spawn]\nstarter_weapons = \"0x5875B5DC\"\n", "must be a list"},
                         Bad{"[spawn]\nstarter_weapons = [\"0x5875B5DC\"]\n", "starter_weapons[1] must be a table"},
                         Bad{"[spawn]\nstarter_weapons = [{ammo = 120}]\n", "starter_weapons[1]: weapon is a hash"},
                         Bad{"[spawn]\nstarter_weapons = [{weapon = \"0xNOPE\"}]\n", "is not a weapon hash"},
                         Bad{"[spawn]\nstarter_weapons = [{weapon = \"0x1\"}, {weapon = \"0x01\"}]\n", "starter_weapons[2]: weapon \"0x01\" is listed twice"},
                         Bad{"[spawn]\nstarter_weapons = [{weapon = \"0x1\", ammo = -1}]\n", "ammo is a whole number from 0 to 9999"},
                         Bad{"[spawn]\nstarter_weapons = [{weapon = \"0x1\", ammo = 10000}]\n", "ammo is a whole number from 0 to 9999"},
                         Bad{"[spawn]\nstarter_weapons = [{weapon = \"0x1\", ammo = 1.5}]\n", "ammo is a whole number"},
                         Bad{"[spawn]\nstarter_weapons = [{weapon = \"0x1\", tint = 2}]\n", "unknown key \"tint\" (weapon, ammo, components)"},
                         Bad{"[spawn]\nstarter_weapons = [{weapon = \"0x1\", components = \"0x2\"}]\n", "components is a list of up to 4"},
                         Bad{"[spawn]\nstarter_weapons = [{weapon = \"0x1\", components = [2]}]\n", "components is a list of up to 4"},
                         Bad{"[spawn]\nstarter_weapons = [{weapon = \"0x1\", components = [\"0x0\"]}]\n", "components is a list of up to 4"},
                         Bad{"[spawn]\nstarter_weapons = [{weapon = \"0x1\", components = [\"0x2\", \"0x3\", \"0x4\", \"0x5\", \"0x6\"]}]\n", "components is a list of up to 4"},
                         Bad{"[spawn]\nstarter_weapons = [{weapon = \"0x1\", components = [\"0x2\"]}]\n",
                             "starter_weapons[1]: components are experimental (an unconfirmed game native): add starter_weapons_components_experimental = true"},
                         Bad{"[spawn]\nstarter_weapons_components_experimental = false\nstarter_weapons = [{weapon = \"0x1\", components = [\"0x2\"]}]\n",
                             "components are experimental"},
                         Bad{"[spawn]\nstarter_weapons_components_experimental = 1\n", "starter_weapons_components_experimental is true or false"},
                         Bad{full.c_str(), "more than 8 weapons"}}) {
        const std::string why = refused(b.toml);
        check(has(why, "gameplay.toml: [spawn] ") && has(why, b.says), std::string("refused with a reason: ") + why);
    }
}

void serverBook() {
    starter::Book book;
    book.configure(config("[spawn]\nstarter_weapons_components_experimental = true\nstarter_weapons = [{weapon = \"0x5875B5DC\", ammo = 120, components = [\"0x15DDE7F6\"]}]\n"));
    check(!book.occasion("7", "join"), "a client that did not ask (an old client) is sent nothing");
    book.setClient("7", true);
    const auto join = book.occasion("7", "join");
    check(join && join->find("serial")->as_int() == 1 && join->find("reason")->as_string() == "join", "a join: serial 1");
    const auto &list = join->find("weapons")->as_array();
    check(list.size() == 1 && list[0].find("hash")->as_int() == std::int64_t(kPistol) && list[0].find("ammo")->as_int() == 120 &&
              list[0].find("weapon")->as_string() == "0x5875B5DC" && list[0].find("components")->as_array().size() == 1 &&
              list[0].find("components")->as_array()[0].as_int() == 0x15DDE7F6,
          "the weapons: hash as a number, the ammo, the configured text and the components");
    const auto respawn = book.occasion("7", "respawn");
    check(respawn && respawn->find("serial")->as_int() == 2 && respawn->find("reason")->as_string() == "respawn",
          "each respawn is a new serial (a new occasion for the game)");
    check(!book.occasion("", "join"), "no session: nothing");
    book.setClient("7", false);
    check(!book.occasion("7", "join"), "a disconnected session is forgotten");
    book.setClient("7", true);
    check(book.occasion("7", "join")->find("serial")->as_int() == 1, "its next connection starts at serial 1 (a new client run)");
    starter::Book none;
    none.setClient("8", true);
    const auto empty = none.occasion("8", "join");
    check(empty && empty->find("weapons")->as_array().empty(), "no [spawn]: an empty list, so the game knows there is nothing");
}

// ---- the record and the plan ----------------------------------------------------------------------------------------
larp::StarterLink link(std::uint64_t connection, std::uint32_t serial, std::vector<larp::StarterWeaponsV1::Weapon> weapons) {
    larp::StarterLink l;
    l.online = true;
    l.connection = connection;
    l.serial = serial;
    for (const auto &w : weapons) l.weapons[l.count++] = w;
    return l;
}
larp::StarterPed up(std::uint64_t key) { return {key, true, true}; }

void record() {
    larp::StarterWeaponsV1 r{};
    r.pid = 42;
    r.connection = 9;
    r.stamp = 1000;
    r.live = 1;
    r.serial = 3;
    r.reason = larp::StarterWeaponsV1::respawn;
    r.count = 4;
    r.weapons[0] = {kPistol, 120, {0, 0x15DDE7F6u, 0, 7}};
    r.weapons[1] = {0, 50, {}};
    r.weapons[2] = {kPistol, 5, {}};
    r.weapons[3] = {kKnife, 20000, {}};
    auto l = larp::readStarterLink(r, true, 42, 1500);
    check(l.online && l.connection == 9 && l.serial == 3 && l.reason == larp::StarterWeaponsV1::respawn, "a fresh live record");
    check(l.count == 2 && l.weapons[0].hash == kPistol && l.weapons[0].ammo == 120 && l.weapons[1].hash == kKnife &&
              l.weapons[1].ammo == larp::StarterWeaponsV1::maxAmmo,
          "a zero hash and a second copy are dropped, ammo is clamped");
    check(l.weapons[0].components[0] == 0x15DDE7F6u && l.weapons[0].components[1] == 7 && l.weapons[0].components[2] == 0,
          "components packed, zeros dropped");
    check(!larp::readStarterLink(r, false, 42, 1500).online, "no client mapping: offline");
    check(!larp::readStarterLink(r, true, 43, 1500).online, "another game's record: offline");
    check(!larp::readStarterLink(r, true, 42, 1000 + larp::starterStaleMs + 1).online, "a stalled client (old stamp): offline");
    check(!larp::readStarterLink(r, true, 42, 999).online, "a stamp from the future: offline");
    auto off = r;
    off.live = 0;
    check(!larp::readStarterLink(off, true, 42, 1500).online, "live = 0 (left, or no list heard yet): offline");
    auto bad = r;
    bad.count = larp::StarterWeaponsV1::maxWeapons + 1;
    check(!larp::readStarterLink(bad, true, 42, 1500).online, "a count past the end: offline");
    bad = r;
    bad.layout = 12;
    check(!larp::readStarterLink(bad, true, 42, 1500).online, "another layout (another release): offline");
}

void planJoin() {
    larp::StarterWeaponPlan p;
    const auto l = link(1, 1, {{kPistol, 120}});
    const int no[] = {0}, yes[] = {1};
    check(p.step(0, l, up(11), nullptr).kind == Kind::none && p.wantsFacts(), "a join: the plan wants to know what the player owns");
    check(p.step(1000, l, up(11), no).kind == Kind::none, "not before the player stood free for settleMs");
    const auto a = p.step(3000, l, up(11), no);
    check(a.kind == Kind::give && a.ped == 11 && a.hash == kPistol && a.ammo == 120 && p.busy(), "then the pistol with 120 rounds");
    check(p.step(3250, l, up(11), no).kind == Kind::none, "one job at a time");
    p.given(a, Given::given, 30);
    check(p.grants().size() == 1 && p.grants()[0].ped == 11 && p.grants()[0].ammoBefore == 30, "the grant is remembered with the ammo before");
    check(p.step(3500, l, up(11), yes).kind == Kind::none && !p.wantsFacts() && p.counts().given == 1, "done: nothing more this occasion");
    check(p.step(60000, l, up(11), yes).kind == Kind::none, "and nothing later while nothing happens (no refill, ever)");

    larp::StarterWeaponPlan q;
    (void)q.step(0, l, up(11), nullptr);
    check(q.step(3000, l, up(11), yes).kind == Kind::none && q.counts().owned == 1 && q.grants().empty() && !q.wantsFacts(),
          "a player who already owns it: nothing given, ammo untouched, nothing to take back");

    larp::StarterWeaponPlan r;
    const auto two = link(1, 1, {{kPistol, 120}, {kKnife, 0}});
    const int mixed[] = {1, 0};
    (void)r.step(0, two, up(11), nullptr);
    const auto k = r.step(3000, two, up(11), mixed);
    check(k.kind == Kind::give && k.hash == kKnife && k.ammo == 0, "of two, only the one not owned (ammo 0: left alone)");
    r.given(k, Given::owned, -1);
    check(r.grants().empty() && r.counts().owned == 2, "the job found it owned after all: no grant");
}

void planRetries() {
    larp::StarterWeaponPlan p;
    const auto l = link(1, 1, {{kPistol, 120}});
    const int no[] = {0}, unknown[] = {-1};
    (void)p.step(0, l, up(11), nullptr);
    for (std::uint64_t t : {3000ull, 5000ull, 7000ull}) {
        const auto a = p.step(t, l, up(11), no);
        check(a.kind == Kind::give, "a give at " + std::to_string(t) + " ms");
        check(p.step(t + 500, l, up(11), no).kind == Kind::none, "busy");
        p.given(a, Given::failed, -1);
        check(p.step(t + 1000, l, up(11), no).kind == Kind::none, "then retryMs between tries");
    }
    check(p.step(9000, l, up(11), no).kind == Kind::none && p.counts().gaveUp == 1 && p.counts().failed == 3 && !p.wantsFacts(),
          "three tries, then left until the next occasion");

    larp::StarterWeaponPlan u;
    (void)u.step(0, l, up(11), nullptr);
    for (std::uint64_t t : {3000ull, 5000ull, 7000ull}) check(u.step(t, l, up(11), unknown).kind == Kind::none, "an unread fact gives nothing");
    check(u.step(9000, l, up(11), unknown).kind == Kind::none && u.counts().gaveUp == 1, "three unread tries also give up");

    larp::StarterWeaponPlan c;
    (void)c.step(0, l, up(11), nullptr);
    auto a = c.step(3000, l, up(11), no);
    c.cancel(a);
    check(!c.busy() && c.step(4000, l, up(11), no).kind == Kind::none, "a job the menu could not start: not busy, asked again after retryMs");
    for (int i = 0; i < 3; ++i) {
        a = c.step(5000 + 2000 * std::uint64_t(i), l, up(11), no);
        check(a.kind == Kind::give, "a cancelled try does not count");
        c.given(a, Given::failed, -1);
    }
    larp::StarterWeaponPlan b;
    (void)b.step(0, l, up(11), nullptr);
    a = b.step(3000, l, up(11), no);
    check(b.step(3000 + larp::StarterWeaponPlan::busyTimeoutMs - 1, l, up(11), no).kind == Kind::none, "a job that never reports blocks...");
    check(b.step(3000 + larp::StarterWeaponPlan::busyTimeoutMs, l, up(11), no).kind == Kind::give && b.counts().timeouts == 1,
          "...until busyTimeoutMs, then the weapon is tried again");
}

void planOccasions() {
    larp::StarterWeaponPlan p;
    auto l = link(1, 1, {{kPistol, 120}});
    const int no[] = {0}, yes[] = {1};
    (void)p.step(0, l, up(11), nullptr);
    auto a = p.step(3000, l, up(11), no);
    p.given(a, Given::given, 0);
    (void)p.step(3250, l, up(11), yes);
    // A death: the respawn notice (a new serial) and the player back on their feet.
    check(p.step(10000, l, {11, false, true}, nullptr).kind == Kind::none && !p.wantsFacts(), "dead: nothing");
    l.serial = 2;
    check(p.step(11000, l, up(11), nullptr).kind == Kind::none && p.wantsFacts() && p.occasion() == Occasion::recovered,
          "back up after a respawn: an occasion");
    check(p.step(13000, l, up(11), no).kind == Kind::none, "settling");
    a = p.step(14000, l, up(11), no);
    check(a.kind == Kind::give && a.ammo == 120, "the game took the pistol on death: given again, full");
    p.given(a, Given::given, 0);
    check(p.grants().size() == 1 && p.counts().given == 2, "one grant per ped and weapon (the first ammo before holds)");
    // Died again, but the game let the player keep it: nothing, ammo untouched.
    (void)p.step(20000, l, {11, false, true}, nullptr);
    (void)p.step(21000, l, up(11), nullptr);
    check(p.step(24000, l, up(11), yes).kind == Kind::none && p.counts().owned >= 1 && !p.wantsFacts(), "kept through a death: no refill");
    // A respawn notice alone (the ped never seen dead).
    l.serial = 3;
    check(p.step(30000, l, up(11), nullptr).kind == Kind::none && p.occasion() == Occasion::serial && p.wantsFacts(), "a new serial: an occasion");
    check(p.step(32999, l, up(11), no).kind == Kind::none && p.step(33000, l, up(11), no).kind == Kind::give, "acted on after settleMs");
    p = larp::StarterWeaponPlan{};
    l = link(1, 1, {{kPistol, 120}});
    (void)p.step(0, l, up(11), nullptr);
    p.given(p.step(3000, l, up(11), no), Given::given, 0);
    // An arrest, a cutscene, a fade, a switch: not free, then free again.
    (void)p.step(40000, l, {11, true, false}, nullptr);
    check(p.step(40250, l, up(11), nullptr).kind == Kind::none && p.occasion() == Occasion::recovered, "an arrest (not free) ending: an occasion");
    a = p.step(43250, l, up(11), no);
    check(a.kind == Kind::give, "the police took it: given again");
    p.given(a, Given::given, 0);
    // A new body (a character switch, the creator's): its own occasion.
    check(p.step(50000, l, up(22), nullptr).kind == Kind::none && p.occasion() == Occasion::body, "a new player ped: an occasion");
    a = p.step(53000, l, up(22), no);
    check(a.kind == Kind::give && a.ped == 22, "the new body gets it");
    p.given(a, Given::given, 7);
    check(p.grants().size() == 2, "both bodies are remembered for taking back");
    check(p.step(54000, l, {0, false, false}, nullptr).kind == Kind::none, "no ped at all (loading): nothing");
}

void planBodies() {
    // No refill by changing bodies (a look change, a character switch): the ammo the last body had.
    larp::StarterWeaponPlan p;
    const auto l = link(1, 1, {{kPistol, 120}});
    const int no[] = {0};
    (void)p.step(0, l, up(11), nullptr);
    p.given(p.step(3000, l, up(11), no), Given::given, 0);
    p.ammoSeen(11, kPistol, 40);  // 80 rounds fired
    p.ammoSeen(99, kPistol, 500);  // not the current body: ignored
    (void)p.step(10000, l, up(22), nullptr);
    auto a = p.step(13000, l, up(22), no);
    check(a.kind == Kind::give && a.ped == 22 && a.ammo == 40, "a new body gets the pistol with the 40 rounds the last one had, not 120");
    p.given(a, Given::given, 0);
    p.ammoSeen(22, kPistol, 25);
    (void)p.step(20000, l, up(11), nullptr);
    check(p.step(23000, l, up(11), no).ammo == 25, "back to the first body (the game took it there): 25, still no refill");
    // A death in between: the respawn gives it in full.
    larp::StarterWeaponPlan d;
    (void)d.step(0, l, up(11), nullptr);
    d.given(d.step(3000, l, up(11), no), Given::given, 0);
    d.ammoSeen(11, kPistol, 3);
    (void)d.step(5000, l, {11, false, true}, nullptr);
    (void)d.step(6000, l, up(33), nullptr);
    a = d.step(9000, l, up(33), no);
    check(a.kind == Kind::give && a.ammo == 120, "died, then a new body: full again");
}

void planLeave() {
    larp::StarterWeaponPlan p;
    auto l = link(1, 1, {{kPistol, 120}});
    const int no[] = {0}, yes[] = {1};
    (void)p.step(0, l, up(11), nullptr);
    p.given(p.step(3000, l, up(11), no), Given::given, 30);
    (void)p.step(10000, l, up(22), nullptr);
    p.given(p.step(13000, l, up(22), no), Given::given, -1);
    const larp::StarterLink gone{};
    check(p.step(20000, gone, up(22), nullptr).kind == Kind::none && !p.online(), "the client is gone: offline");
    check(p.step(20000 + larp::StarterWeaponPlan::leaveGraceMs - 1, gone, up(22), nullptr).kind == Kind::none, "a short gap is not a leave");
    auto r = p.step(20000 + larp::StarterWeaponPlan::leaveGraceMs, gone, up(22), nullptr);
    check(r.kind == Kind::revoke && r.ped == 11 && r.hash == kPistol && r.restoreAmmo == 30,
          "after leaveGraceMs (before live_pause lets the story save) the first body's pistol is taken back, ammo to at most 30");
    check(p.step(21600, gone, up(22), nullptr).kind == Kind::none, "one at a time");
    p.revoked(r, true, 77);
    r = p.step(21750, gone, up(22), nullptr);
    check(r.kind == Kind::revoke && r.ped == 22 && r.restoreAmmo == -1, "then the second body's (its ammo before unknown: left alone)");
    p.revoked(r, true, 55);
    check(p.grants().empty() && p.step(22000, gone, up(22), nullptr).kind == Kind::none && p.counts().revoked == 2, "nothing left to take back");
    // The same client comes back (a stall, a reconnect in one run): the ammo it had, not a full grant.
    l.serial = 1;
    check(p.step(30000, l, up(22), nullptr).kind == Kind::none && p.occasion() == Occasion::resume, "the same connection: a resume");
    check(p.step(32999, l, up(22), no).kind == Kind::none, "settles first");
    auto a = p.step(33000, l, up(22), no);
    check(a.kind == Kind::give && a.ammo == 55, "its pistol back with the 55 rounds it had, not 120");
    p.given(a, Given::given, 0);
    // A take-back that could not remove it (stored in the inventory) is forgotten, not tried forever.
    r = p.step(40000, gone, up(22), nullptr);
    r = p.step(41500, gone, up(22), nullptr);
    check(r.kind == Kind::revoke, "left again");
    p.revoked(r, false, -1);
    check(p.grants().empty() && p.counts().keptBack == 1 && p.step(42000, gone, up(22), nullptr).kind == Kind::none, "kept back once, logged");
    // Another client run (a new join from the launcher): a full grant.
    auto fresh = link(2, 1, {{kPistol, 120}});
    check(p.step(50000, fresh, up(22), nullptr).kind == Kind::none && p.occasion() == Occasion::join, "another connection: a join");
    a = p.step(53000, fresh, up(22), no);
    check(a.kind == Kind::give && a.ammo == 120, "full 120 again");
    p.given(a, Given::given, 0);
    // A stall shorter than the grace takes nothing back and gives nothing on return.
    (void)p.step(60000, gone, up(22), nullptr);
    check(p.step(61000, fresh, up(22), nullptr).kind == Kind::none && p.grants().size() == 1, "back within the grace: nothing taken");
    check(p.step(64000, fresh, up(22), yes).kind == Kind::none, "and nothing given (still owned)");
    // A respawn clears the remembered ammo: the next grant is full.
    larp::StarterWeaponPlan s;
    l.serial = 1;
    (void)s.step(0, l, up(11), nullptr);
    s.given(s.step(3000, l, up(11), no), Given::given, 0);
    (void)s.step(5000, gone, up(11), nullptr);
    s.revoked(s.step(6500, gone, up(11), nullptr), true, 9);
    check(s.step(7000, l, up(11), nullptr).kind == Kind::none && s.occasion() == Occasion::resume, "resumed with 9 rounds remembered");
    l.serial = 2;
    check(s.step(8000, l, up(11), nullptr).kind == Kind::none && s.occasion() == Occasion::serial, "then a respawn before it was given back");
    a = s.step(11000, l, up(11), no);
    check(a.kind == Kind::give && a.ammo == 120, "a respawn clears the remembered ammo: full again");
}

#ifdef SIXM_TEST_STARTER_CLIENT
/// The server's notice text from its data (the shape ui::eventText writes: t, name, data, script).
std::string json(const Value &v) {
    if (v.is_int()) return std::to_string(v.as_int());
    if (v.is_bool()) return v.as_bool() ? "true" : "false";
    if (v.is_string()) return "\"" + v.as_string() + "\"";
    std::string out;
    if (v.is_array()) {
        for (const auto &e : v.as_array()) out += (out.empty() ? "" : ",") + json(e);
        return "[" + out + "]";
    }
    for (const auto &e : v.as_map()) out += (out.empty() ? "" : ",") + ("\"" + e.key + "\":" + json(e.value));
    return "{" + out + "}";
}
std::string wire(const Value &data, bool script = false) {
    return "{\"t\":\"event\",\"name\":\"player.starter_weapons\",\"data\":" + json(data) + ",\"script\":" + (script ? "true" : "false") + "}";
}

void clientNotice() {
    starter::Book book;
    book.configure(config("[spawn]\nstarter_weapons_components_experimental = true\nstarter_weapons = [{weapon = \"0x5875B5DC\", ammo = 120, components = [\"0x15DDE7F6\"]}, {weapon = \"0x936EE6A6\"}]\n"));
    book.setClient("1", true);
    larp::StarterWeaponsV1 r{};
    check(sixm::client::starterWeaponsFromEvent(wire(*book.occasion("1", "join")), r), "the server's notice is read");
    check(r.serial == 1 && r.reason == larp::StarterWeaponsV1::join && r.count == 2 && r.weapons[0].hash == kPistol && r.weapons[0].ammo == 120 &&
              r.weapons[1].hash == kKnife && r.weapons[1].ammo == 0 && r.weapons[0].components[0] == 0x15DDE7F6u &&
              r.weapons[0].components[1] == 0 && r.weapons[1].components[0] == 0,
          "serial, reason, both weapons and the pistol's suppressor");
    check(sixm::client::starterWeaponsFromEvent(wire(*book.occasion("1", "respawn")), r) && r.serial == 2 &&
              r.reason == larp::StarterWeaponsV1::respawn,
          "a respawn");
    const auto kept = r;
    auto same = [&](const larp::StarterWeaponsV1 &x) { return x.serial == kept.serial && x.count == kept.count && x.weapons[0].hash == kept.weapons[0].hash; };
    for (const char *bad : {
             R"({"t":"event","name":"player.starter_weapons","data":{"serial":3,"reason":"join","weapons":[{"hash":0,"ammo":1}]},"script":false})",
             R"({"t":"event","name":"player.starter_weapons","data":{"serial":3,"reason":"join","weapons":[{"hash":4294967296,"ammo":1}]},"script":false})",
             R"({"t":"event","name":"player.starter_weapons","data":{"serial":3,"reason":"join","weapons":[{"hash":1.5,"ammo":1}]},"script":false})",
             R"({"t":"event","name":"player.starter_weapons","data":{"serial":3,"reason":"join","weapons":[{"hash":"0x5875B5DC","ammo":1}]},"script":false})",
             R"({"t":"event","name":"player.starter_weapons","data":{"serial":3,"reason":"join","weapons":[{"hash":5,"ammo":10000}]},"script":false})",
             R"({"t":"event","name":"player.starter_weapons","data":{"serial":3,"reason":"join","weapons":[{"hash":5,"ammo":1,"components":[0]}]},"script":false})",
             R"({"t":"event","name":"player.starter_weapons","data":{"serial":3,"reason":"join","weapons":[{"hash":5,"ammo":1,"components":[1,2,3,4,5]}]},"script":false})",
             R"({"t":"event","name":"player.starter_weapons","data":{"serial":3,"reason":"join","weapons":[{"hash":5,"ammo":1,"components":"1"}]},"script":false})",
             R"({"t":"event","name":"player.starter_weapons","data":{"serial":0,"reason":"join","weapons":[]},"script":false})",
             R"({"t":"event","name":"player.starter_weapons","data":{"serial":3,"weapons":[]},"script":false})",
             R"({"t":"event","name":"player.starter_weapons","data":{"serial":3,"reason":"join","weapons":[1,2,3,4,5,6,7,8,9]},"script":false})",
             R"({"t":"event","name":"player.starter_weapons","data":{"serial":3,"reason":"join","weapons":[]},"script":true})",
             R"({"t":"event","name":"player.menu","data":{"serial":3,"reason":"join","weapons":[]},"script":false})",
             R"({"t":"event","name":"player.starter_weapons","data":{"serial":3,"reason":"join","weapons":[)",
         }) {
        larp::StarterWeaponsV1 x = kept;
        check(!sixm::client::starterWeaponsFromEvent(bad, x) && same(x), std::string("refused, the last good list kept: ") + std::string(bad).substr(60, 70));
    }
    check(sixm::client::starterWeaponsFromEvent(
              R"({"t":"event","name":"player.starter_weapons","data":{"serial":4,"reason":"later","weapons":[]}})", r) &&
              r.count == 0 && r.reason == larp::StarterWeaponsV1::other,
          "an empty list clears it; an unknown reason is 'other'; no script field is a server event");
}

void clientLink() {
    const DWORD pid = 0x7E570000u + (GetCurrentProcessId() & 0xFFFF);  // no real game has it
    auto read = [&](larp::StarterWeaponsV1 &out) {
        larp::RecordChannel<larp::StarterWeaponsV1> c;
        return c.open(pid, false) && c.transfer(out, false);
    };
    larp::StarterWeaponsV1 got{};
    {
        sixm::client::StarterWeaponsLink link;
        link.tick(pid, false, 1000);
        check(!link.open() && !read(got), "not admitted: no record");
        link.tick(pid, true, 1000);
        check(link.open() && read(got) && got.pid == pid && got.connection && got.live == 0 && got.stamp == 1000,
              "admitted: the record, not live until the server's list is heard (no list is not an empty list)");
        const auto connection = got.connection;
        check(link.notice(R"({"t":"event","name":"player.starter_weapons","data":{"serial":1,"reason":"join","weapons":[{"hash":1484109276,"ammo":120,"weapon":"0x5875B5DC"}]},"script":false})"),
              "the join notice");
        check(!link.notice(R"({"t":"event","name":"player.vitals","data":{}})"), "other notices are not its");
        link.tick(pid, true, 1100);
        check(read(got) && got.live == 1 && got.serial == 1 && got.count == 1 && got.weapons[0].hash == kPistol && got.stamp == 1100,
              "written at once when heard");
        const auto l = larp::readStarterLink(got, true, pid, 1200);
        check(l.online && l.count == 1 && l.weapons[0].ammo == 120, "and the menu reads it as online with the pistol");
        link.tick(pid, true, 1500);
        check(read(got) && got.stamp == 1100, "not rewritten before a second");
        link.tick(pid, true, 2100);
        check(read(got) && got.stamp == 2100, "refreshed every second");
        link.tick(pid, false, 2200);
        check(!link.open() && !read(got), "leaving: the record goes (the menu sees no publisher and takes back what it gave)");
        link.tick(pid, true, 3000);
        check(read(got) && got.connection == connection && got.live == 0 && got.count == 0,
              "admitted again in the same run: the same connection (a resume), waiting for this admission's list");
    }
    {
        // Seen in game 2026-12-28: choosing another character suspends the world for a moment. The server does not send the
        // list again, so the new body never got its pistol.
        const char *join = R"({"t":"event","name":"player.starter_weapons","data":{"serial":7,"reason":"join","weapons":[{"hash":1484109276,"ammo":120,"weapon":"0x5875B5DC"}]},"script":false})";
        sixm::client::StarterWeaponsLink link;
        link.tick(pid, true, 1000);
        check(link.notice(join), "a list");
        link.tick(pid, true, 1100);
        check(read(got) && got.live == 1, "live");
        link.tick(pid, false, 1200, true);
        link.tick(pid, false, 1260, true);
        check(!link.open() && !read(got), "the character is being replaced: no record meanwhile");
        link.tick(pid, true, 1300, true);
        check(read(got) && got.live == 1 && got.serial == 7 && got.count == 1 && got.weapons[0].hash == kPistol,
              "the same session goes on: the server's list is still there");
        link.tick(pid, false, 1400, true);
        link.tick(pid, false, 1500, false);
        link.tick(pid, true, 3000);
        check(read(got) && got.live == 0 && got.count == 0, "the session ended while the character was replaced: the list goes with it");
    }
    check(!read(got), "a client that ends closes it");
}
#endif

// 2026-12-18: on by default only for SixM Online (its preset), off for every other server that ships here.
std::string readFile(const std::filesystem::path &p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + p.string());
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}
void defaults() {
    const std::filesystem::path root = SIXM_SOURCE_DIR;
    const auto online = config(readFile(root / "server/presets/online/gameplay.toml"));
    check(online.weapons.size() == 1 && online.weapons[0].hash == kPistol && online.weapons[0].ammo == 120 &&
              online.weapons[0].components.empty() && !online.componentsExperimental,
          "SixM Online's preset: on, the Klose K17 with 120 rounds; no components (experimental until checked in game, review #7)");
    std::vector<std::filesystem::path> others{root / "server/data/gameplay.toml"};
    for (const auto &d : std::filesystem::directory_iterator(root / "server/presets"))
        if (d.path().filename() != "online" && std::filesystem::exists(d.path() / "gameplay.toml")) others.push_back(d.path() / "gameplay.toml");
    for (const auto &m : std::filesystem::directory_iterator(root / "server/modes"))
        if (m.path().extension() == ".toml") others.push_back(m.path());
    check(others.size() >= 5, "every other shipped configuration and built-in mode is checked (" + std::to_string(others.size()) + ")");
    for (const auto &p : others)
        check(config(readFile(p)).weapons.empty(), "off by default: " + std::filesystem::relative(p, root).generic_string());
}

void pipeline() {
    // The server's [spawn] line, a join and a respawn, through the record, to what the menu does.
    starter::Book book;
    book.configure(config("[spawn]\nstarter_weapons = [{weapon = \"0x5875B5DC\", ammo = 120}]\n"));
    book.setClient("5", true);
    larp::StarterWeaponsV1 r{};
    r.pid = 77;
    r.connection = 1;
    r.live = 1;
    auto take = [&](const Value &data) {
        r.serial = std::uint32_t(data.find("serial")->as_int());
        r.count = 0;
        for (const auto &w : data.find("weapons")->as_array())
            r.weapons[r.count++] = {std::uint32_t(w.find("hash")->as_int()), std::int32_t(w.find("ammo")->as_int())};
    };
    take(*book.occasion("5", "join"));
    larp::StarterWeaponPlan plan;
    std::map<std::uint64_t, std::pair<bool, int>> game{{11, {false, 0}}};  // ped -> owns the pistol, ammo of its type
    auto tick = [&](std::uint64_t now, std::uint64_t ped, bool alive = true) {
        r.stamp = now;
        const auto l = larp::readStarterLink(r, true, 77, now);
        int owned[1] = {game[ped].first ? 1 : 0};
        const auto a = plan.step(now, l, {ped, alive, true}, plan.wantsFacts() ? owned : nullptr);
        if (a.kind == Kind::give) {
            const int before = game[a.ped].second;
            game[a.ped] = {true, std::max(before, a.ammo)};
            plan.given(a, Given::given, before);
        }
        return a;
    };
    for (std::uint64_t t = 0; t <= 4000; t += 250) (void)tick(t, 11);
    check(game[11].first && game[11].second == 120, "join: the player has the pistol and 120 rounds");
    game[11].second = 17;  // shots fired
    (void)tick(5000, 11, false);  // died, kept it
    take(*book.occasion("5", "respawn"));
    for (std::uint64_t t = 6000; t <= 10000; t += 250) (void)tick(t, 11);
    check(game[11].first && game[11].second == 17, "a respawn with the pistol kept: still 17 rounds (no refill, no stacking)");
    game[11] = {false, 17};  // the game took it on the next death
    take(*book.occasion("5", "respawn"));
    for (std::uint64_t t = 11000; t <= 15000; t += 250) (void)tick(t, 11);
    check(game[11].first && game[11].second == 120, "taken by the game: given again, at least 120 rounds");
}

// ---- 0.2.43 final review #8: the take-back never removes the player's own weapon of that class -------------------------
void takeBack() {
    const std::uint32_t own = 0x1B06D571u;  // any other handgun
    check(!larp::takeBackHitsOwn(kPistol, 2, {{kPistol, 2}, {kKnife, 1}}), "only SixM's handgun of its class: it is taken back");
    check(larp::takeBackHitsOwn(kPistol, 2, {{kPistol, 2}, {own, 2}}), "the player's own handgun on the body too: skipped");
    check(larp::takeBackHitsOwn(kPistol, 2, {{own, 2}}), "and so when only theirs is listed (SixM's out of hand)");
    check(larp::takeBackHitsOwn(kPistol, 2, {{kPistol, 2}, {own, -1}}), "a carried weapon of unknown class: skipped (it might be one)");
    check(!larp::takeBackHitsOwn(kPistol, 2, {{kPistol, 2}, {kKnife, 1}, {0x22222222u, 3}, {0x33333333u, 0}}),
          "other classes (melee, long guns, unlimited) never block it");
    check(larp::takeBackHitsOwn(kPistol, 0, {}) && larp::takeBackHitsOwn(kPistol, -1, {}), "no carry class to remove by: nothing removed");
    check(!larp::takeBackHitsOwn(kPistol, 2, {{0, 2}}), "an empty slot is not a weapon");
    // r3 review fix 9: SixM's ammo goes whether or not the weapon itself could be taken back.
    check(larp::takeBackAmmo(120, 30) == 30, "r3: the type back to what the ped had before the give");
    check(larp::takeBackAmmo(120, 0) == 0, "r3: none before: 0 (the K17 left on the body holds nothing)");
    check(larp::takeBackAmmo(20, 30) == -1, "r3: already below what it had: left alone (never raised)");
    check(larp::takeBackAmmo(120, -1) == -1, "r3: the ammo before the give unknown: left alone (never the player's own guessed)");
}

// ---- 0.2.43 final review #7: experimental components, bounded and checked ------------------------------------------------
void components() {
    using SA = larp::ScriptArrays;
    // A header the game made for a mods list: type, count 3 (capacity 0x20 in the upper half), element size 8.
    const std::uint64_t game[SA::headerCells] = {0x7FF600001234ull, (0x20ull << 32) | 3, 8, 0x55, 0x66};
    check(SA::listOk(game) && SA::count(game) == 3 && SA::elementSize(game) == 8, "a game-made header is believed");
    const std::uint64_t cells[3] = {0xAAAA000011111111ull, 0x22222222ull, 0x33333333ull};
    check(SA::hashes(game, reinterpret_cast<const unsigned char *>(cells)) == std::vector<std::uint32_t>{0x11111111u, 0x22222222u, 0x33333333u},
          "the list's hashes: the low 4 bytes of each element");
    std::uint64_t bad[SA::headerCells] = {0, 300, 8, 0, 0};
    check(!SA::listOk(bad), "a count above 256 is not believed");
    bad[1] = 3, bad[2] = 12;
    check(!SA::listOk(bad), "an element size other than 4, 8 or 16 is not believed");
    std::vector<std::uint64_t> out(SA::builtCells + 1, 0xFEEDull);
    check(SA::build(game, 0x3A7594D0u, out.data()), "an array is built on the game's header");
    bool body = true;
    for (std::size_t i = SA::headerCells; i < SA::builtCells; ++i) body = body && out[i] == 0x3A7594D0u;
    check(out[0] == game[0] && out[1] == ((0x20ull << 32) | 1) && out[2] == 8 && out[3] == 0x55 && out[4] == 0x66,
          "its header is the game's, with the count 1 and the capacity kept");
    check(body && out[SA::builtCells] == 0xFEEDull, "every element is the component, and nothing past the buffer is written");
    const std::uint64_t packed[SA::headerCells] = {1, 2, 4, 0, 0};
    check(SA::build(packed, 0xABCD1234u, out.data()) && out[SA::headerCells] == 0xABCD1234ABCD1234ull,
          "4-byte elements: both halves of every cell hold it");
    const std::uint64_t empty[SA::headerCells] = {1, 0, 8, 0, 0};
    check(!SA::build(empty, 1, out.data()) && !SA::build(bad, 1, out.data()) && !SA::build(game, 0, out.data()) &&
              !SA::build(nullptr, 1, out.data()),
          "no array from an empty list, a header not believed, a zero component or no header");

    using Fit = larp::ComponentFit;
    using V = Fit::Verdict;
    const std::array<std::uint32_t, 4> candidates{0x3A7594D0u, 0x8C8F4FA6u, 0x285B70B8u, 0};
    const std::vector<std::uint32_t> mods{0x8C8F4FA6u, 0x285B70B8u, 0x99999999u};
    Fit f;
    Fit::Skip why{};
    check(f.next(kPistol, candidates, nullptr, &why) == 0 && why == Fit::Skip::noList, "no mods list: nothing is ever fitted blind");
    check(f.next(kPistol, candidates, &mods, &why) == 0x8C8F4FA6u && why == Fit::Skip::notListed,
          "a candidate the game does not list as a mod is passed over; the next listed one is tried");
    f.called(true);
    check(f.seen(kPistol, 0x8C8F4FA6u, true, false) == V::takeOff, "on but not silenced: taken off again");
    check(f.next(kPistol, candidates, &mods) == 0x285B70B8u, "and the next candidate is tried");
    f.called(true);
    check(f.seen(kPistol, 0x285B70B8u, false, false) == V::again && f.next(kPistol, candidates, &mods) == 0x285B70B8u,
          "not on: tried again on a later draw");
    check(f.lost(kPistol, 0x285B70B8u) == V::again && f.lost(kPistol, 0x285B70B8u) == V::dropped && f.next(kPistol, candidates, &mods) == 0,
          "at most three tries; then nothing is left to try");
    Fit g;
    g.called(true);
    check(g.seen(kPistol, 0x8C8F4FA6u, true, true) == V::kept && g.winner(kPistol) == 0x8C8F4FA6u, "silenced: kept, the winner");
    check(g.next(kPistol, candidates, &mods) == 0x8C8F4FA6u, "the winner is fitted on every later draw (a new weapon object)");
    for (unsigned i = 0; i < Fit::maxCalls; ++i) g.called(true);
    check(g.next(kPistol, candidates, &mods) == 0x8C8F4FA6u && g.next(kKnife, {0x99999999u, 0, 0, 0}, &mods) == 0,
          "past the cap only a fit seen to work goes on");
    Fit h;
    h.called(false);
    check(h.off() && h.next(kPistol, candidates, &mods) == 0, "a fit that did not return: off for the session");
    Fit k;
    k.switchOff();
    check(k.next(kPistol, candidates, &mods) == 0, "switched off (a reading not available): nothing");
}
}  // namespace

int main(int argc, char **argv) try {
    if (argc != 2) return 2;
    const std::map<std::string, void (*)()> suites = {
        {"server-config", serverConfig}, {"server-book", serverBook}, {"record", record},          {"plan-join", planJoin},
        {"plan-retries", planRetries},   {"plan-occasions", planOccasions}, {"plan-leave", planLeave}, {"plan-bodies", planBodies}, {"pipeline", pipeline},
        {"defaults", defaults}, {"take-back", takeBack}, {"components", components},
#ifdef SIXM_TEST_STARTER_CLIENT
        {"client-notice", clientNotice}, {"client-link", clientLink},
#endif
    };
    suites.at(argv[1])();
    std::cout << "passed " << argv[1] << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
