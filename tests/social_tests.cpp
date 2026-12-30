// SixM Online name tags and emotes (online.social): the records, the client's event parsing, the game module's gate
// and the record's channel. The game-side scenario playback needs the game.
#include "client/social_link.hpp"
#include "adapters/larp/social_gate.hpp"
#include "adapters/larp/replica_lookup.hpp"
#include "shared/player_tag.hpp"
#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sixm;
using larp::SocialEmote;
using larp::SocialRecord;

namespace {
int checks = 0;
void check(bool ok, const std::string &what) {
    ++checks;
    if (!ok) throw std::runtime_error("FAILED: " + what);
}
std::string event(const std::string &name, const std::string &data, bool script = true) {
    return R"({"t":"event","name":")" + name + R"(","script":)" + (script ? "true" : "false") + R"(,"data":)" + data + "}";
}
// What online.social sends (server/examples/online.social/main.lua play_data), field for field.
const std::string kDance = R"({"entity":"101","self":false,"serial":7,"emote":"dance","scenario":"2D4B22B4","duration_ms":0,"enter":false})";
const std::string kSmoke = R"({"entity":"102","self":false,"serial":8,"emote":"smoke","scenario":"53C5566F","duration_ms":0,"enter":true,)"
                           R"("puff":{"asset":"core","fx":"ent_amb_smoke_factory_generic","scale":0.05,"every_ms":6000,"length_ms":600,"offset":[0,0.18,0.68]}})";
const std::string kDrinkSelf = R"({"entity":"100","self":true,"serial":9,"emote":"drink","scenario":"68AA60CB","duration_ms":0,"enter":true,)"
                               R"("drunk":{"level":0.6,"ms":90000,"shake":"DRUNK_SHAKE","shake_amplitude":1.5}})";

void records() {
    check(larp::socialJoaat("core") == 0xC27BFEA1u, "joaat(core), the always-loaded particle asset");
    check(larp::socialJoaat("default_scripted_camera") == 0x019286A9u, "joaat as the creator's camera name hash");
    check(larp::socialJoaat("CORE") == larp::socialJoaat("core"), "names hash lower case");
    SocialEmote e{};
    e.scenario = 1;
    e.receivedAt = 1000;
    check(larp::socialPlaying(e, 999999), "duration 0 plays until stopped");
    e.durationMs = 500;
    check(larp::socialPlaying(e, 1499) && !larp::socialPlaying(e, 1500), "a timed emote ends after its time");
    check(!larp::socialPlaying(e, 999), "a clock before the arrival does not play");
    e.scenario = 0;
    check(!larp::socialPlaying(e, 1200), "no scenario, nothing to play");
    check(larp::socialFresh(100, 5100) && !larp::socialFresh(100, 5101) && !larp::socialFresh(200, 100) && !larp::socialFresh(0, 1),
          "a record from the future, too old or unstamped is not used");
    check(larp::socialEmoteIdValid("dance_techno") && !larp::socialEmoteIdValid("Dance") && !larp::socialEmoteIdValid("") &&
          !larp::socialEmoteIdValid("a-b") && !larp::socialEmoteIdValid("x\"y") && !larp::socialEmoteIdValid("aaaaaaaaaaaaaaaaaaaaaaaa"),
          "emote ids: 1-23 of a-z, 0-9, _");
    check(SocialRecord::maxEmotes == 33 && SocialRecord{}.tagsEnabled == 1, "33 players, name tags on by default");

    // Audit 0.2.40 S11: a viewer keeps a remote emote as long as the server plays it, not 2 minutes. The server says what
    // is left of its maximum (max_ms -> limitMs); without it (an older server), its default 10 minutes. A little grace
    // for the server's stop to arrive first.
    SocialEmote v{};
    v.scenario = 1;
    v.receivedAt = 1000;
    check(!larp::socialHoldExpired(v, 1000 + 120001), "not released after 2 minutes");
    check(!larp::socialHoldExpired(v, 1000 + 600000) && larp::socialHoldExpired(v, 1000 + 600000 + larp::socialLimitGraceMs + 1),
          "without max_ms: the server's default 10 minutes");
    v.limitMs = 1800000;
    check(!larp::socialHoldExpired(v, 1000 + 900000) && larp::socialHoldExpired(v, 1000 + 1800000 + larp::socialLimitGraceMs + 1),
          "a server allowing 30 minutes: held 30 minutes");
    v.limitMs = 30000;
    check(!larp::socialHoldExpired(v, 1000 + 30000) && larp::socialHoldExpired(v, 1000 + 30000 + larp::socialLimitGraceMs + 1),
          "what was left of it when it arrived");
    check(!larp::socialHoldExpired(v, 500), "a clock before the arrival is not past it");
}

void clientEvents() {
    client::SocialState st;
    check(st.apply(event("online.emote", kDance), 5000), "a nearby player's dance");
    const auto &r = st.record();
    check(r.count == 1 && r.emotes[0].entity == 101 && !r.emotes[0].self && r.emotes[0].serial == 7 &&
          r.emotes[0].scenario == 0x2D4B22B4u && r.emotes[0].durationMs == 0 && r.emotes[0].receivedAt == 5000 &&
          std::string(r.emotes[0].emote) == "dance" && !(r.emotes[0].effects & larp::socialEnter), "the dance, as the server chose it");
    check(!st.apply(event("online.emote", kDance), 6000), "the same play again (a viewer re-added) changes nothing");
    check(st.apply(event("online.emote", kSmoke), 6000), "smoke");
    const auto &s = r.emotes[1];
    check((s.effects & larp::socialPuff) && (s.effects & larp::socialEnter) && s.fxAsset == 0xC27BFEA1u &&
          s.fxName == larp::socialJoaat("ent_amb_smoke_factory_generic") && s.fxEveryMs == 6000 && s.fxLengthMs == 600 &&
          s.fxScale > 0.049f && s.fxScale < 0.051f && s.fxOffset[2] > 0.67f && s.fxOffset[2] < 0.69f, "smoke: the puff");
    check(st.apply(event("online.emote", kDrinkSelf), 7000), "the local player's drink");
    const auto &d = r.emotes[2];
    check(d.self == 1 && (d.effects & larp::socialDrunk) && d.drunkMs == 90000 && d.shake == larp::socialJoaat("DRUNK_SHAKE") &&
          d.drunkLevel > 0.59f && d.drunkLevel < 0.61f, "drink: drunk, for the player who drinks");
    // A viewer never gets drunk, even if a server sent the effect.
    std::string viewerDrink = kDrinkSelf;
    viewerDrink.replace(viewerDrink.find("\"self\":true"), 11, "\"self\":false");
    viewerDrink.replace(viewerDrink.find("\"100\""), 5, "\"105\"");
    check(st.apply(event("online.emote", viewerDrink), 7000) && !(r.emotes[3].effects & larp::socialDrunk), "a viewer is not drunk");

    // A new play on the same player replaces the old; a stop for an older serial is ignored.
    check(st.apply(event("online.emote", R"({"entity":"101","serial":11,"emote":"cheer","scenario":"739EC644","duration_ms":10000})"), 8000),
          "a new emote on 101");
    check(r.count == 4 && r.emotes[0].serial == 11 && r.emotes[0].durationMs == 10000, "replaced in place");
    check(!st.apply(event("online.emote.stop", R"({"entity":"101","self":false,"serial":7})"), 8000), "the old dance's stop is late");
    check(st.apply(event("online.emote.stop", R"({"entity":"101","self":false,"serial":11})"), 8000) && r.count == 3, "stopped");
    check(st.apply(event("online.emote.stop", R"({"entity":"100","self":true,"serial":9})"), 8000) && r.count == 2, "own stop");
    check(!st.apply(event("online.emote.stop", R"({"entity":"999","serial":1})"), 8000), "nothing of 999");

    // Refused whole: a server event (script false), a bad hash, a bad id, a value out of range, a broken effect.
    client::SocialState bad;
    check(!bad.apply(event("online.emote", kDance, false), 1), "only resource events (script)");
    check(!bad.apply(event("online.emote", R"({"entity":"1","serial":1,"emote":"dance","scenario":"2D4B22B","duration_ms":0})"), 1), "7 hex digits");
    check(!bad.apply(event("online.emote", R"({"entity":"1","serial":1,"emote":"dance","scenario":"00000000","duration_ms":0})"), 1), "hash 0");
    check(!bad.apply(event("online.emote", R"({"entity":"1","serial":1,"emote":"Dance!","scenario":"2D4B22B4","duration_ms":0})"), 1), "id");
    check(!bad.apply(event("online.emote", R"({"entity":"x1","serial":1,"emote":"dance","scenario":"2D4B22B4","duration_ms":0})"), 1), "entity");
    check(!bad.apply(event("online.emote", R"({"entity":"1","serial":1,"emote":"dance","scenario":"2D4B22B4","duration_ms":-5})"), 1), "duration");
    check(!bad.apply(event("online.emote", R"({"entity":"1","serial":1,"emote":"s","scenario":"53C5566F","duration_ms":0,"puff":{"asset":"core","fx":"bad name!","scale":0.05,"every_ms":6000,"length_ms":600}})"), 1),
          "an effect name that is not a name");
    check(!bad.apply(event("online.emote", R"({"entity":"1","serial":1,"emote":"s","scenario":"53C5566F","duration_ms":0,"puff":{"asset":"core","fx":"a","scale":0.05,"every_ms":6000,"length_ms":600,"offset":[0,1]}})"), 1),
          "an offset of two numbers");
    check(!bad.apply(event("online.emote", R"({"entity":"1","serial":1,"emote":"s","scenario":"53C5566F","duration_ms":0,"prop":{"model_key":"12"}})"), 1),
          "a prop key of 2 digits");
    check(bad.apply(event("online.emote", R"({"entity":"1","serial":1,"emote":"s","scenario":"53C5566F","duration_ms":0,"prop":{"model_key":"0123456789ABCDEF","bone":57005,"offset":[0.1,0,0],"rotation":[0,90,0]}})"), 1) &&
          (bad.record().emotes[0].effects & larp::socialProp) && bad.record().emotes[0].propModel == 0x0123456789ABCDEFull &&
          bad.record().emotes[0].propBone == 57005, "a prop");
    check(!bad.apply("not json", 1) && !bad.apply(event("online.notify", R"({"text":"hi"})"), 1), "other notices");
    // S11: the server's remaining maximum.
    client::SocialState lim;
    check(lim.apply(event("online.emote", R"({"entity":"3","serial":1,"emote":"dance","scenario":"2D4B22B4","duration_ms":0,"max_ms":600000})"), 1) &&
          lim.record().emotes[0].limitMs == 600000, "max_ms carried");
    check(!lim.apply(event("online.emote", R"({"entity":"4","serial":1,"emote":"dance","scenario":"2D4B22B4","duration_ms":0,"max_ms":-1})"), 1) &&
          !lim.apply(event("online.emote", R"({"entity":"4","serial":1,"emote":"dance","scenario":"2D4B22B4","duration_ms":0,"max_ms":7200000})"), 1),
          "a max_ms out of range drops the event");
    // M13: the record says while the client is in a server with emotes (online), so a drunk effect ends when it leaves.
    client::SocialState fresh;
    check(!fresh.record().online, "not in a server yet");
    check(fresh.apply(event("online.nametags", R"({"enabled":true,"distance":50})"), 1) && fresh.record().online == 1,
          "the server's name tag setting (sent on entry): online");
    fresh.clear();
    check(!fresh.record().online, "leaving: not online");

    // Name tags.
    check(st.record().tagsEnabled == 1 && st.record().tagDistance == 0, "before the server says: on, the client's reach");
    check(st.apply(event("online.nametags", R"({"enabled":true,"distance":40})"), 1) && st.record().tagDistance == 40, "40 m");
    check(!st.apply(event("online.nametags", R"({"enabled":true,"distance":40})"), 1), "unchanged");
    check(st.apply(event("online.nametags", R"({"enabled":false,"distance":50})"), 1) && st.record().tagsEnabled == 0, "off");
    check(!st.apply(event("online.nametags", R"({"enabled":"no"})"), 1) && !st.apply(event("online.nametags", R"({"enabled":true,"distance":500})"), 1),
          "bad settings change nothing");

    // Run out, capacity, leaving.
    client::SocialState t;
    check(t.apply(event("online.emote", R"({"entity":"5","serial":1,"emote":"cheer","scenario":"739EC644","duration_ms":10000})"), 1000), "cheer");
    check(!t.expire(10999) && t.expire(11000) && t.record().count == 0, "a timed emote drops after its time");
    for (int i = 1; i <= 40; ++i)
        (void)t.apply(event("online.emote", R"({"entity":")" + std::to_string(i) + R"(","serial":1,"emote":"dance","scenario":"2D4B22B4","duration_ms":0})"), 1);
    check(t.record().count == SocialRecord::maxEmotes, "at most 33 emotes");
    t.clear();
    check(t.record().count == 0 && t.record().tagsEnabled == 1, "leaving clears everything");
}

// Audit 0.2.40 S10 and S12: the game module ended or refused the local player's emote on its own (a key press, a
// vehicle, the game did not play it). The client tells the server, once per play, so it ends for everyone.
void cancel() {
    client::SocialState st;
    check(st.apply(event("online.emote", kDrinkSelf), 1000), "the local player drinks (serial 9)");
    larp::SocialStatus s{};
    s.stamp = 2000;
    s.serial = 9;
    char out[160]{};
    s.state = larp::SocialStatus::playing;
    check(!st.cancelCommand(s, 2000, out, sizeof out), "playing: nothing to report");
    s.state = larp::SocialStatus::cancelled;
    check(!st.cancelCommand(s, 9000, out, sizeof out), "a stale status: nothing");
    check(st.cancelCommand(s, 2000, out, sizeof out) &&
              std::string(out) == R"(ui {"id":3,"method":"online.social.stop","params":{"serial":9}})",
          "cancelled by a key press: online.social.stop for that play");
    check(!st.cancelCommand(s, 2100, out, sizeof out), "once per play");
    // A refusal (in a vehicle) of a newer play is reported too; one of a play the server already replaced is not.
    check(st.apply(event("online.emote", R"({"entity":"100","self":true,"serial":12,"emote":"dance","scenario":"2D4B22B4","duration_ms":0})"), 3000),
          "a new dance (serial 12)");
    s.serial = 9;
    s.state = larp::SocialStatus::refused;
    s.stamp = 3000;
    check(!st.cancelCommand(s, 3000, out, sizeof out), "an older play: nothing");
    s.serial = 12;
    check(st.cancelCommand(s, 3000, out, sizeof out) && std::string(out).find("\"serial\":12") != std::string::npos,
          "refused in a vehicle: stopped for everyone");
    // Once the server's stop arrived, a late status changes nothing.
    client::SocialState gone;
    check(gone.apply(event("online.emote", R"({"entity":"100","self":true,"serial":20,"emote":"dance","scenario":"2D4B22B4","duration_ms":0})"), 1),
          "serial 20");
    check(gone.apply(event("online.emote.stop", R"({"entity":"100","self":true,"serial":20})"), 2), "stopped by the server");
    s.serial = 20;
    s.state = larp::SocialStatus::cancelled;
    check(!gone.cancelCommand(s, 3000, out, sizeof out), "nothing left to stop");
    // A viewer's play (not self) is never the local player's to stop.
    client::SocialState viewer;
    check(viewer.apply(event("online.emote", kDance), 1), "a remote dance, serial 7");
    s.serial = 7;
    check(!viewer.cancelCommand(s, 3000, out, sizeof out), "only the local player's own play");
}

// The shared replica lookup (adapters/larp/replica_lookup.hpp), used by emotes and body shape alike. In game (0.2.40
// two-player test) GET_CLOSEST_PED never returned the replica of entity 9 although ticket 1 was live and visible: emotes
// gave up ("no replica ped found"). The lookup goes entity -> ticket -> ViceHook's own ped for that ticket; an older
// ViceHook without the export falls back to the game's lists, taking a ped only when exactly one passes the rule.
struct FakePed {
    int id{};
    bool valid() const { return id != 0; }
    bool operator==(const FakePed &o) const { return id == o.id; }
};
void lookup() {
    using larp::ReplicaSource;
    ReplicaSource src{};
    // Candidates the game's lists would offer: 5 (an NPC on the pose), 7 (the replica), 7 again (both lists).
    const std::vector<int> offered{5, 7, 7};
    auto scan = [&](auto visit) { for (int id : offered) visit(FakePed{id}); };
    auto onlyReplica = [](const FakePed &p) { return p.id == 7; };
    int asked = 0;
    auto exact = [&](std::uint64_t ticket, FakePed &out) { ++asked; out = FakePed{ticket == 1 ? 7 : 0}; return ticket == 1 ? 1 : 0; };
    FakePed p = larp::resolveReplica<FakePed>(1, exact, scan, onlyReplica, src);
    check(p.id == 7 && src == ReplicaSource::handle && asked == 1, "ticket 1 (entity 9): ViceHook's own ped for that ticket");
    p = larp::resolveReplica<FakePed>(2, exact, scan, onlyReplica, src);
    check(!p.valid() && src == ReplicaSource::none, "the export says the ticket has no ped: nothing is guessed");
    p = larp::resolveReplica<FakePed>(0, exact, scan, onlyReplica, src);
    check(!p.valid(), "no lease for the entity (ticket 0): no ped");
    auto noExport = [](std::uint64_t, FakePed &) { return -1; };
    p = larp::resolveReplica<FakePed>(1, noExport, scan, onlyReplica, src);
    check(p.id == 7 && src == ReplicaSource::scan, "older ViceHook: the one ped of the lists that passes the rule");
    p = larp::resolveReplica<FakePed>(1, noExport, scan, [](const FakePed &) { return true; }, src);
    check(!p.valid() && src == ReplicaSource::none, "two peds pass: not an answer");
    p = larp::resolveReplica<FakePed>(1, noExport, scan, [](const FakePed &) { return false; }, src);
    check(!p.valid(), "none passes: no ped");
    auto empty = [](auto) {};
    p = larp::resolveReplica<FakePed>(1, noExport, empty, onlyReplica, src);
    check(!p.valid(), "nothing in the lists: no ped");
    // The rule a list ped must pass: owned by ViceHook's script (or unknown), the replica's model, on its pose.
    check(larp::replicaCandidate(0.01f, 0xA, 0xA, false, false, larp::ReplicaOwner::thisScript) &&
              !larp::replicaCandidate(0.01f, 0xA, 0xA, false, false, larp::ReplicaOwner::other) &&
              !larp::replicaCandidate(0.2f, 0xA, 0xA, false, false, larp::ReplicaOwner::thisScript),
          "an NPC of the same model on the spot, or a ped 0.45 m off, is not the replica");
}

void gate() {
    larp::SocialGate g;
    check(g.tagRange(50) == 50, "the client's reach by default");
    g.serverDistance = 30;
    check(g.tagRange(50) == 30 && g.tagRange(20) == 20, "the nearer of the server's and the client's");
    g.userTags = false;
    check(g.tagRange(50) == 0, "the player's own toggle hides them");
    g.userTags = true;
    g.serverTags = false;
    check(g.tagRange(50) == 0, "the server's setting hides them");
    check(playerTagOpacity(.5f, .5f, 2, g.tagRange(50)) == 0 && playerTagOpacity(.5f, .5f, 2, 50) == 1, "range 0 draws no tag");
    check(!g.holds(7), "nothing held");
    g.hold(7);
    g.hold(7);
    g.hold(0);
    check(g.holds(7) && !g.holds(8) && !g.holds(0) && g.heldCount == 1, "held once");
    for (std::uint64_t e = 100; e < 200; ++e) g.hold(e);
    check(g.heldCount == g.held.size(), "bounded");
    g.clearHolds();
    check(!g.holds(7), "cleared every update");
    check(!larp::socialMovedAway(0, 0, 0.5f, 0.5f) && larp::socialMovedAway(0, 0, 0.6f, 0.6f), "0.75 m releases a held replica");
}

void channel() {
    const DWORD pid = GetCurrentProcessId() + 7000000;  // a pid no game has: this test's own mappings
    client::SocialLink link;
    check(link.bind(pid), "the client owns the record");
    link.notice(event("online.emote", kDance), 1000);
    link.tick(1000);
    larp::RecordChannel<SocialRecord> reader;
    SocialRecord seen{};
    check(reader.open(pid, false) && reader.transfer(seen, false), "the game module reads it");
    check(seen.version == 1 && seen.pid == pid && seen.stamp == 1000 && seen.count == 1 && seen.emotes[0].entity == 101,
          "published with the pid and the stamp");
    link.tick(1200);
    check(reader.transfer(seen, false) && seen.stamp == 1000, "not rewritten before 500 ms");
    link.tick(1500);
    check(reader.transfer(seen, false) && seen.stamp == 1500, "kept fresh");
    link.clear(1600);
    check(reader.transfer(seen, false) && seen.count == 0 && seen.stamp == 1600, "leaving: no emote at once");
    client::SocialLink second;
    check(!second.bind(pid), "one owner per game");
}
}  // namespace

int main(int argc, char **argv) try {
    const std::string suite = argc > 1 ? argv[1] : "all";
    if (suite == "records" || suite == "all") records();
    if (suite == "client" || suite == "all") clientEvents();
    if (suite == "gate" || suite == "all") gate();
    if (suite == "channel" || suite == "all") channel();
    if (suite == "cancel" || suite == "all") cancel();
    if (suite == "lookup" || suite == "all") lookup();
    std::printf("social %s: %d checks passed\n", suite.c_str(), checks);
    return checks ? 0 : 1;
} catch (const std::exception &e) {
    std::cerr << e.what() << "\n";
    return 1;
}
