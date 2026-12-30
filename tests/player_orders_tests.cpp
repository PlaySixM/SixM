// Orders of a server's scripts for one player (shared/player_orders.hpp), the events that carry them (shared/presentation.hpp),
// map areas, the vehicle_keys rule and the lightning clock.
#include "adapters/larp/lightning.hpp"
#include "shared/presentation.hpp"
#include "shared/prewarm.hpp"
#include "shared/server_rules.hpp"
#include <cstdio>
#include <string>

using namespace sixm;
static int failures = 0;
static void check(bool ok, const char *what) {
    if (!ok) ++failures, std::printf("FAILED: %s\n", what);
}
static std::string ev(const char *name, const std::string &data) {  // online.*: a script's, player.*: the server's own
    return std::string("{\"t\":\"event\",\"script\":") + (std::string(name).starts_with("online.") ? "true" : "false") + std::string(",\"name\":\"") + name + "\",\"data\":" + data + "}";
}

int main() {
    using namespace orders;
    {   // the events
        Presentation p;
        p.setSession(7);
        const auto &r = p.record();
        check(p.apply(ev("player.engine", "{\"on\":true}"), 100) && r.engineSerial == 1 && r.engineOn == 1 && r.engineStamp == 100, "engine on");
        check(p.apply(ev("player.engine", "{\"on\":false}"), 200) && r.engineSerial == 2 && !r.engineOn, "engine off is another order");
        check(!p.apply(ev("player.engine", "{}"), 200) && r.engineSerial == 2, "engine without on: refused");
        check(p.apply(ev("player.control", "{\"pose\":\"cuffed\",\"weapons\":false}"), 1) && r.control == (cuffed | noWeapons), "cuffed, no weapons");
        check(p.apply(ev("player.control", "{\"pose\":\"hands_up\",\"freeze\":true,\"vehicles\":false}"), 1) && r.control == (handsUp | frozen | noVehicles), "the whole state, not a change to it");
        check(p.apply(ev("player.control", "{\"pose\":\"dance\"}"), 1) && r.control == 0, "an unknown pose is none; {} is normal");
        check(p.apply(ev("player.poses", R"({"poses":[{"entity":"42","pose":"cuffed"},{"entity":"x","pose":"cuffed"},{"entity":"43","pose":"?"},{"entity":"44","pose":"hands_up"}]})"), 1) &&
                  r.peerPoseCount == 2 && r.peerPoses[0].entity == 42 && r.peerPoses[0].pose == orders::Pose::cuffed && r.peerPoses[1].entity == 44, "poses: the well-formed ones");
        check(p.apply(ev("player.poses", R"({"poses":{}})"), 1) && !r.peerPoseCount && !r.peerPoses[0].entity, "an empty Lua table clears them");
        check(p.apply(ev("world.keep_out", R"({"places":[{"x":100,"y":-20.5,"z":30,"radius":25},{"x":1},{"x":0,"y":0,"z":0,"radius":0}]})"), 1) && r.keepOut.count == 1 &&
                  r.keepOut.has(110, -10, 40) && !r.keepOut.has(130, -20, 30) && !r.keepOut.has(100, -20, 60), "places the game keeps its parked vehicles off");
        check(p.apply(ev("world.keep_out", R"({"places":{}})"), 1) && !r.keepOut.count && !r.keepOut.has(100, -20, 30), "none again");
        check(p.apply(ev("player.loadout", R"({"serial":1,"clear":true,"take":{},"give":[{"hash":5,"ammo":30},{"hash":6},{"hash":0},{"hash":7,"ammo":-4}]})"), 1) &&
                  r.loadouts.count == 1 && r.loadouts.list[0].clear && r.loadouts.list[0].giveCount == 3 && r.loadouts.list[0].give[0].ammo == 30 &&
                  r.loadouts.list[0].give[1].ammo == -1 && r.loadouts.list[0].give[2].ammo == -1, "a loadout");
        check(!p.apply(ev("player.loadout", R"({"serial":1,"take":[5]})"), 1) && r.loadouts.count == 1, "the same serial again: nothing");
        check(!p.apply(ev("player.loadout", R"({"take":[5]})"), 1), "no serial: refused");
        check(!p.apply(R"({"t":"event","script":true,"name":"player.control","data":{"freeze":true}})", 1) && !r.control, "a script's page event is not an order");
        check(p.apply(ev("player.loadout", R"({"serial":2,"take":[5,6]})"), 1) && r.loadouts.count == 2 && r.loadouts.list[1].takeCount == 2, "a take");
        check(p.apply(ev("player.loadout", R"({"serial":3,"clear":true})"), 1) && r.loadouts.count == 1 && r.loadouts.list[0].serial == 3, "a clear drops the orders before it");
        // map areas
        check(p.apply(ev("online.blips", R"({"layer":"t","blips":[{"id":"a","kind":"area_red","x":1,"y":2,"z":3,"radius":50},{"id":"b","kind":"area_blue","x":1,"y":2,"z":3},{"id":"c","kind":"pool","x":1,"y":2,"z":3,"radius":2}]})"), 1) &&
                  r.blips[0].radius == 50 && r.blips[1].radius == 100 && r.blips[2].radius == 0, "areas: their radius, 100 without one, none on an icon with a bad one");
        const auto rev = r.blipsRevision;
        check(p.apply(ev("online.blips", R"({"layer":"t","blips":[{"id":"a","kind":"area_red","x":1,"y":2,"z":3,"radius":60}]})"), 1) && r.blipsRevision != rev && r.blips[0].radius == 60, "a new radius alone counts as a change");
        p.setSession(8);
        check(!r.control && !r.loadouts.count && !r.engineSerial, "another session starts with none of it");
    }
    {   // more orders than fit
        Loadouts l;
        for (std::uint32_t i = 1; i <= 10; ++i) { Loadout o; o.serial = i; check(l.add(o), "added"); }
        check(l.count == Loadouts::most && l.list[0].serial == 3 && l.list[7].serial == 10, "the oldest go");
    }
    {   // restraints
        check(!blocked(0, false).any() && !blocked(0, true).any(), "normal");
        check(blocked(cuffed, false).fight && blocked(cuffed, false).acrobat && !blocked(cuffed, false).move && !blocked(cuffed, false).enter, "cuffed walks and can be put into a car");
        check(blocked(handsUp, false).move && blocked(handsUp, false).fight, "hands up stands still");
        check(blocked(noVehicles, false).enter && !blocked(noVehicles, false).move && blocked(noVehicles, true).move && !blocked(noVehicles, true).enter, "no vehicles: not in, not driving, but out");
        check(blocked(noWeapons, false).fight && !blocked(noWeapons, false).move, "no weapons");
        check(!blocked(frozen, false).fight && blocked(frozen, false).move && blocked(frozen, false).enter, "frozen");
    }
    check(mayRemoveClass(2, {}) && mayRemoveClass(2, {1, 3}) && !mayRemoveClass(2, {1, 2}) && !mayRemoveClass(2, {-1}), "no weapon is removed by a class one of the story character's own is in");
    {   // the menu's plan
        LoadoutPlan plan;
        Loadouts l;
        Loadout o; o.serial = 1; o.clear = 1; l.add(o);
        using S = LoadoutPlan::Step;
        check(plan.settled(), "nothing owed at first");
        check(plan.step(1000, true, 5, l, 9, true).kind == S::nothing, "a new body settles first");
        check(plan.step(1500, true, 5, l, 9, false).kind == S::nothing && plan.step(2400, true, 5, l, 9, true).kind == S::nothing, "not free: it starts over");
        auto s = plan.step(2600, true, 5, l, 9, true);
        check(s.kind == S::order && s.order_.serial == 1, "then the order");
        check(plan.step(2700, true, 5, l, 9, true).kind == S::nothing, "one job at a time");
        plan.remember(9, {{77, 12}});
        plan.remember(9, {{1, 1}});
        plan.orderDone(1);
        check(plan.before(9)->size() == 1 && plan.before(9)->front().hash == 77, "only the first memory of a body counts");
        check(plan.step(4000, true, 5, l, 9, true).kind == S::nothing, "once per serial");
        check(plan.step(4600, false, 0, l, 9, true).kind == S::nothing && !plan.settled(), "a moment without the session changes nothing");
        check(plan.step(5000, true, 5, l, 9, true).kind == S::nothing, "and it goes on");
        s = plan.step(6600, false, 0, l, 9, true);
        check(s.kind == S::putBack && s.body == 9, "the session is over: everything goes back");
        plan.putBackDone(9);
        check(plan.settled() && plan.step(6700, false, 0, l, 9, true).kind == S::nothing, "settled");
        check(plan.step(7000, true, 6, l, 9, true).kind == S::order, "another server's serial 1 counts");
        plan.remember(9, {});
        plan.orderDone(1);
        check(plan.step(7250, true, 7, l, 9, true).kind == S::putBack, "straight into another session: put right first");
        plan.putBackDone(9);
        check(plan.step(7500, true, 7, l, 9, true).kind == S::order, "then its orders");
        plan.cancel();
        check(plan.step(7750, true, 7, l, 9, true).kind == S::order, "a job that was not queued comes again");
        check(plan.step(7750 + LoadoutPlan::busyMs, true, 7, l, 9, true).kind == S::order, "and one that never reported");
    }
    {   // the engine
        EngineOrder e;
        using Do = EngineOrder::Do;
        check(e.step(0, false, 0, 5, true, true, 1000) == Do::nothing, "no order");
        check(e.step(1, true, 1000, 0, false, false, 1050) == Do::notDriver, "on foot");
        check(e.step(1, true, 1000, 5, true, false, 1100) == Do::nothing, "told once");
        check(e.step(2, true, 2000, 5, true, false, 2050) == Do::set && e.step(2, true, 2000, 5, true, false, 3000) == Do::nothing, "set, then a wait");
        check(e.step(2, true, 2000, 5, true, false, 3600) == Do::failed && e.step(2, true, 2000, 5, true, false, 3700) == Do::nothing, "it did not start: said once");
        check(e.step(3, true, 5000, 5, true, false, 5050) == Do::set && e.step(3, true, 5000, 5, true, true, 6600) == Do::nothing, "it runs");
        check(e.step(4, false, 7000, 5, true, true, 7050) == Do::set && e.step(4, false, 7000, 5, true, false, 9000) == Do::nothing, "off is never a failure");
        check(e.step(5, true, 9000, 5, true, false, 30000) == Do::nothing, "an old order");
    }
    {   // [client.world] vehicle_keys
        msix::rt::json::Value v;
        msix::rt::json::ParseError err;
        check(msix::rt::json::parse(R"({"world":{"vehicle_keys":false}})", v, err) && rules::apply(0, &v) == rules::noVehicleKeys, "no keys");
        check(msix::rt::json::parse(R"({"world":{"vehicle_keys":true}})", v, err) && rules::apply(rules::noVehicleKeys | rules::noWanted, &v) == rules::noWanted, "keys again");
        check(rules::describe(rules::noVehicleKeys).find("key") != std::string::npos, "said in the log");
        check(orders::opensStreetCar(3.f, false, false) && !orders::opensStreetCar(9.f, false, false), "a street car beside the player opens");
        check(!orders::opensStreetCar(3.f, true, false) && !orders::opensStreetCar(3.f, false, true), "not a car of the server or a player, nor one with a driver");
    }
    {   // lightning
        namespace li = larp::lightning;
        li::Clock a, b;
        unsigned seen = 0, same = 0;
        for (std::uint64_t t = 1000000; t < 1000000 + 3600000; t += 100) {
            const bool x = a.due(t, li::meanSeconds("thunder"));
            seen += x;
            same += x == b.due(t, li::meanSeconds("thunder"));
        }
        check(seen > 3600 / 14 / 2 && seen < 3600 / 14 * 2, "about one flash every 14 s");
        check(same == 36000, "the same moments for everybody");
        check(!li::meanSeconds("rain") && !li::Clock().due(5000, 0), "none in the rain");
    }
    {   // the height a teleport ends at
        prewarm::Settle st;
        check(!st.due({1, 1, 0, 9}, 100), "no jump: nothing");
        st.jumped({100, 100, 0, 36}, 1000);
        check(!st.due({100, 100, 0, 33}, 1500), "3 m lower: the same height");
        check(st.due({101, 100, 0, 5}, 2500) && !st.due({101, 100, 0, 4}, 3600), "let down to the ground: told once more");
        check(!st.due({200, 100, 0, 60}, 4000), "somewhere else is a jump of its own");
        check(st.due({100, 100, 0, 20}, 5000) && st.due({100, 100, 0, 5}, 6000) && !st.due({100, 100, 0, 50}, 7000), "three times at most");
        st.jumped({0, 0, 0, 40}, 10000);
        check(!st.due({0, 0, 0, 5}, 10000 + prewarm::settleMs + 1), "not for a fall much later");
    }
    std::printf(failures ? "%d failed\n" : "player orders: all passed\n", failures);
    return failures ? 1 : 0;
}
