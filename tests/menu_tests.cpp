// SixM Menu (F8, SixMMenu.asi): the records between the menu and the network client, the client's relay, the voice
// settings record, Online > Apartments and Personal Vehicle, and the Vehicle Spawner's list. menu-tests <suite> [source dir]
#include "adapters/menu/menu_bridge.hpp"
#include "adapters/menu/first_person_view.hpp"
#include "adapters/menu/menu_pad.hpp"
#include "adapters/menu/quit_row.hpp"
#include "adapters/menu/social_bridge.hpp"
#include "client/key_bindings_link.hpp"
#include "client/menu_mailbox.hpp"
#include "client/pages_way.hpp"
#include "adapters/larp/player_actions.hpp"
#include "shared/presentation.hpp"
#include <msix/runtime/sdk/json.hpp>

#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace sixm;
using larp::MenuAction;

void check(bool pass, const char *what) {
    if (!pass) throw std::runtime_error(std::string("failed: ") + what);
}

void wire() {
    char out[192];
    larp::MenuRequest r{};
    r.action = MenuAction::spawnFlight;
    check(larp::menuCommand(r, out, sizeof(out)) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.freeroam.flight"})"),
          "server chooses the flight bike and limits");
    r.action = MenuAction::spawnVehicle;
    larp::menuCopyText(r.model, sizeof(r.model), "banshee");
    check(larp::menuCommand(r, out, sizeof(out)) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.freeroam.spawn","params":{"model":"banshee"}})"),
          "spawn command carries the model");
    for (const char *bad : {"", "Banshee", "a\"b", "a b", "a\\b", "car\n", "{}", "a,b"}) {
        larp::menuCopyText(r.model, sizeof(r.model), bad);
        check(!larp::menuCommand(r, out, sizeof(out)), "a model outside a-z 0-9 _ - is never sent");
    }
    check(larp::menuModelValid("216cstreamer") && larp::menuModelValid("sports-classic_2"), "catalogue spellings pass");
    const std::string longest(63, 'a'), tooLong(64, 'a');
    check(larp::menuModelValid(longest.c_str()) && !larp::menuModelValid(tooLong.c_str()), "63 characters at most");
    r.action = MenuAction::deleteVehicle;
    check(larp::menuCommand(r, out, sizeof(out)) && !std::strcmp(out, R"(ui {"id":3,"method":"online.freeroam.delete"})"),
          "delete has no parameters (the model field is ignored)");
    r.action = MenuAction::openHomes;
    check(larp::menuCommand(r, out, sizeof(out)) && !std::strcmp(out, R"(ui {"id":3,"method":"online.property.open"})"),
          "Online > Homes asks the server to open its Homes page (0.2.43)");
    r.action = MenuAction::none;
    check(!larp::menuCommand(r, out, sizeof(out)), "no method for none");
    r.action = MenuAction(99);
    check(!larp::menuCommand(r, out, sizeof(out)), "no method for an unknown action");
    check(!std::strcmp(larp::menuActionMethod(MenuAction::repairVehicle), "online.freeroam.repair") &&
              !std::strcmp(larp::menuActionMethod(MenuAction::lockVehicle), "online.freeroam.lock") &&
              !std::strcmp(larp::menuActionMethod(MenuAction::unlockVehicle), "online.freeroam.unlock") &&
              !std::strcmp(larp::menuActionMethod(MenuAction::heal), "online.freeroam.heal"),
          "every action maps to its server method");
    check(larp::menuFresh(1000, 1000) && larp::menuFresh(1000, 6000) && !larp::menuFresh(1000, 6001) &&
              !larp::menuFresh(2000, 1000) && !larp::menuFresh(0, 0),
          "fresh for 5 s; never from the future; 0 is no stamp");
    char small[6];
    larp::menuCopyText(small, sizeof(small), "ab\xC3\xA9\xC3\xA9");  // "abéé": the second é doesn't fit whole
    check(!std::strcmp(small, "ab\xC3\xA9"), "text is cut between characters");
}

// The menu (RequestPoster) and the client (MenuMailbox) in one process, on a pid no game uses.
void relay() {
    const DWORD pid = GetCurrentProcessId() ^ 0x40000000u;
    menu::RequestPoster poster(pid, 500);
    menu::RequestPoster::Answer answer;
    check(!poster.online(1000) && poster.post(MenuAction::heal, nullptr, 1000) == menu::RequestPoster::Post::offline,
          "offline until a client binds");
    check(poster.post(MenuAction::spawnVehicle, "Bad Name", 1000) == menu::RequestPoster::Post::invalid,
          "an invalid model is refused in the menu");
    std::vector<std::string> sent;
    sixm::Id nextId = client::MenuMailbox::replyTimeoutMs;  // any id the reply can match
    auto send = [&](const char *command) { sent.emplace_back(command); return ++nextId; };
    {
        client::MenuMailbox client;
        check(client.bind(pid), "the client owns the mappings");
        client.tick(2000, send);
        check(poster.online(2000), "online once the client writes a fresh result with its connection");
        check(poster.post(MenuAction::spawnVehicle, "banshee", 2000) == menu::RequestPoster::Post::posted, "spawn posted");
        check(poster.post(MenuAction::heal, nullptr, 2010) == menu::RequestPoster::Post::busy, "one request at a time");
        client.tick(2040, send);
        check(sent.size() == 1 && sent[0] == R"(ui {"id":3,"method":"online.freeroam.spawn","params":{"model":"banshee"}})",
              "the client sends the spawn on its own connection");
        client.tick(2100, send);
        check(sent.size() == 1, "once per serial");
        check(!poster.poll(2100, answer), "no answer before the server's");
        Message reply{Kind::result};
        reply.request = 12345;
        reply.text = R"({"t":"reply","id":3,"ok":true})";
        check(!client.reply(reply, 2150), "a reply to another request isn't ours");
        reply.request = nextId;
        reply.text = R"({"t":"reply","id":3,"ok":true,"result":{"result":"spawned banshee v1 1"}})";
        check(client.reply(reply, 2150), "the pending request's reply");
        client.tick(2400, send);
        check(poster.poll(2400, answer) && answer.ok && answer.text.find("everyone") != std::string::npos,
              "the menu reads the server's yes");
        check(!poster.poll(2600, answer), "each answer once");

        check(poster.post(MenuAction::repairVehicle, nullptr, 3000) == menu::RequestPoster::Post::posted, "repair posted");
        client.tick(3040, send);
        check(sent.size() == 2 && sent[1] == R"(ui {"id":3,"method":"online.freeroam.repair"})", "repair sent");
        reply.request = nextId;
        reply.text = R"({"t":"reply","id":3,"ok":false,"code":"too_fast","message":"too-fast: wait before you repair\u0007 again"})";
        check(client.reply(reply, 3100), "refusal is ours");
        client.tick(3300, send);
        check(poster.poll(3300, answer) && !answer.ok && answer.text == "too-fast: wait before you repair  again",
              "the server's reason, control characters removed");

        check(poster.post(MenuAction::lockVehicle, nullptr, 4000) == menu::RequestPoster::Post::posted, "lock posted");
        client.tick(4040, send);
        client.tick(4040 + client::MenuMailbox::replyTimeoutMs, send);
        check(poster.poll(4040 + client::MenuMailbox::replyTimeoutMs, answer) && !answer.ok &&
                  answer.text == "The server did not answer",
              "no reply: failed after the timeout");

        // A request with a stale stamp, or for another connection, is never sent.
        larp::RecordChannel<larp::MenuRequest> raw;
        larp::RecordChannel<larp::MenuResult> results;
        check(raw.open(pid, false) && results.open(pid, false), "the menu side opens the client's mappings");
        larp::MenuResult live{};
        check(results.transfer(live, false) && live.connection, "the client publishes its connection");
        const std::size_t before = sent.size();
        larp::MenuRequest stale{};
        stale.pid = pid;
        stale.connection = live.connection;
        stale.serial = 900000;
        stale.stamp = 1;
        stale.action = MenuAction::heal;
        check(raw.transfer(stale, true), "stale request written");
        client.tick(20000, send);
        larp::MenuRequest other = stale;
        other.serial = 900001;
        other.stamp = 20100;
        other.connection = live.connection + 1;
        check(raw.transfer(other, true), "other connection's request written");
        client.tick(20100, send);
        check(sent.size() == before, "stale or foreign requests are never sent");
    }
    check(!poster.online(30000), "offline once the client is gone");
}

// Settings > Voice on the voice chat's records: the client owns both; the menu reads the status and proposes settings.
void voiceLink() {
    namespace voice = sixm::voice;
    const DWORD pid = GetCurrentProcessId() ^ 0x20000000u;
    menu::VoiceLink link(pid);
    voice::StatusRecord status{};
    voice::Settings s{};
    check(!link.status(1000, status) && !link.propose(s, 0, 1000), "no client: no status and nothing to propose to");
    larp::RecordChannel<voice::StatusRecord> statusOut;    // as the client creates them
    larp::RecordChannel<voice::SettingsRecord> settingsIn;
    check(statusOut.open(pid, true) && settingsIn.open(pid, true), "the client owns both mappings");
    voice::StatusRecord published{};
    published.pid = pid;
    published.stamp = 1000;
    published.settingsSerial = 7;  // applied before this menu started (a hot reload)
    published.inputCount = 1;
    larp::menuCopyText(published.inputs[0].id, sizeof(published.inputs[0].id), "{0.0.1.00000000}.{mic}");
    larp::menuCopyText(published.inputs[0].name, sizeof(published.inputs[0].name), "Microphone (USB)");
    check(statusOut.transfer(published, true), "status published");
    check(link.status(1500, status) && status.inputCount == 1 && !std::strcmp(status.inputs[0].name, "Microphone (USB)"),
          "the menu reads a fresh status");
    check(!link.status(3001, status), "a status older than 2 s means no client");
    check(!link.status(999, status), "a status from the future is not fresh");
    published.pid = pid + 1;
    check(statusOut.transfer(published, true) && !link.status(1500, status), "another game's status is ignored");
    published.pid = pid;
    check(statusOut.transfer(published, true), "status restored");

    s.mode = voice::Mode::open;
    s.pttKey = 0x56;
    s.pttPad = 0x0200 | 0x0004 | 0x0400;  // RB + left, and LT, which no push-to-talk combination may hold
    s.inputVolume = 250;
    s.openThresholdDb = -80;
    s.radioKey = 0x42;
    larp::menuCopyText(s.inputDevice, sizeof(s.inputDevice), "{0.0.1.00000000}.{mic}");
    check(link.propose(s, 7, 1600), "proposed");
    voice::SettingsRecord got{};
    check(settingsIn.transfer(got, false), "the client reads the proposal");
    check(got.version == voice::SettingsRecord::currentVersion && got.pid == pid && got.serial == 8 && got.stamp == 1600,
          "newer than the serial the client applied last, for this game");
    check(got.settings.mode == voice::Mode::open && got.settings.pttKey == 0x56 && got.settings.radioKey == 0x42 && got.settings.pttPad == (0x0200 | 0x0004) &&
              got.settings.inputVolume == 200 && got.settings.openThresholdDb == -70 &&
              !std::strcmp(got.settings.inputDevice, "{0.0.1.00000000}.{mic}"),
          "values in range before they leave the menu");
    check(link.propose(s, 7, 1700) && settingsIn.transfer(got, false) && got.serial == 9 && link.lastSerial() == 9,
          "each change a newer serial");
    check(link.propose(s, 20, 1800) && settingsIn.transfer(got, false) && got.serial == 21,
          "never at or below what the client already applied");
}

// The Vehicle Spawner lists exactly the server's catalogue, under its categories.
struct Entry { const char *category, *model, *label; };
const Entry kCatalogue[] = {
#include "adapters/menu/vehicle_catalogue.inc"
};
// 0.2.38 (report 2026-12-14: a jet never appeared and the old car was gone): what the game made of the
// requested vehicle reaches the menu, and a failed create brings back the last car that worked.
void createReports() {
    {  // the server took the spawn and the game says nothing: the player is told once
        menu::SpawnWatch w;
        w.asked(0x10);
        check(!w.lost(100000), "no answer yet: the server's own timeout says so");
        w.answered(true, 1000);
        check(!w.lost(20999) && w.lost(21000) == 0x10 && !w.lost(60000), "20 s without a word: said once");
        w.asked(0x10);
        w.answered(true, 1000);
        w.reported(0x10);
        check(!w.lost(60000), "created (or refused with its reason): nothing to add");
        w.asked(0x10);
        w.answered(false, 1000);
        check(!w.lost(60000), "refused by the server: its reason was shown");
        w.asked(0x10);
        w.answered(true, 1000);
        w.answered(true, 15000);
        w.reported(0x20);
        check(w.lost(21000) == 0x10, "another request's answer or another car's report does not hide it");
    }
    const DWORD pid = GetCurrentProcessId() ^ 0x20000000u;
    menu::CreateReports reader(pid);
    larp::VehicleCreateReport seen{};
    check(!reader.next(1000, seen), "nothing before the game module writes");
    larp::RecordChannel<larp::VehicleCreateReport> owner;
    check(owner.open(pid, true), "the game module owns the record");
    larp::VehicleCreateReport r{};
    check(!reader.next(1300, seen), "an empty record is no report");
    r.serial = 1; r.stamp = 1400; r.model = 0x1234; r.state = larp::VehicleCreateReport::failed;
    larp::menuCopyText(r.reason, sizeof(r.reason), "model_not_loaded");
    check(owner.transfer(r, true), "written");
    check(!reader.next(1450, seen), "read at most every 250 ms");
    check(reader.next(1600, seen) && seen.model == 0x1234 && seen.state == larp::VehicleCreateReport::failed &&
              !std::strcmp(seen.reason, "model_not_loaded"), "the failure arrives with its reason");
    check(!reader.next(1900, seen), "each report once");
    r.serial = 2; r.stamp = 100; r.state = larp::VehicleCreateReport::created;
    check(owner.transfer(r, true), "written");
    check(!reader.next(20000, seen), "a report older than 10 s is history (a reloaded menu)");

    menu::SpawnFallback f;
    f.asked("toros", 0xA);
    check(f.failed(0xA).empty(), "no car worked yet: nothing to bring back");
    f.asked("toros", 0xA);
    f.created(0xA, "toros", true);
    check(f.good() == "toros", "the created car is remembered");
    f.asked("jet", 0xB);
    check(f.failed(0xC).empty(), "a failure of another model (someone else's car) changes nothing");
    check(f.failed(0xB) == "toros", "the jet failed: the Toros comes back");
    check(f.failed(0xB).empty(), "once");
    f.asked("toros", 0xA);
    check(f.failed(0xA).empty() && f.good().empty(), "the car that comes back failing too ends it: no loop");
    f.asked("cypher", 0xD);
    f.created(0xD, "", true);
    check(f.good().empty(), "a model not on the list is never asked for");

    // Report 2026-12-16: the player died in the Lazer they spawned from a Maverick; their next car failed and the
    // menu brought the Lazer back. Only a land vehicle that worked comes back, or none.
    check(menu::groundVehicle("Super", "furia") && menu::groundVehicle("Military", "rhino") &&
              !menu::groundVehicle("Military", "lazer") && !menu::groundVehicle("Helicopters", "maverick") &&
              !menu::groundVehicle("Planes", "dodo") && !menu::groundVehicle("Boats", "dinghy") && !menu::groundVehicle(nullptr, "x"),
          "land vehicles may come back; aircraft and boats never");
    menu::SpawnFallback air;
    air.asked("maverick", 0x1);
    air.created(0x1, "maverick", false);
    air.asked("lazer", 0x2);
    air.created(0x2, "lazer", false);
    air.asked("furia", 0x3);
    check(air.good().empty() && air.failed(0x3).empty(), "only aircraft worked: nothing comes back");
    air.asked("toros", 0x4);
    air.created(0x4, "toros", true);
    air.asked("lazer", 0x2);
    air.created(0x2, "lazer", false);
    check(air.good() == "toros", "an aircraft that worked does not replace the land vehicle that worked before it");
    air.asked("furia", 0x3);
    check(air.failed(0x3) == "toros", "after the jet, a failed car brings back the land vehicle, not the jet");
    air.asked("lazer", 0x2);
    check(air.failed(0x2) == "toros", "a failed aircraft brings back the land vehicle too");

}

void catalogue(const std::string &root) {
    std::ifstream in(root + "/server/presets/online/vehicle-catalogue.json", std::ios::binary);
    check(bool(in), "catalogue readable");
    std::stringstream text;
    text << in.rdbuf();
    namespace json = msix::rt::json;
    json::Value doc;
    json::ParseError err;
    check(json::parse(text.str(), doc, err) && doc.is_object(), "catalogue parses");
    const json::Value *models = doc.find("models");
    check(models && models->is_object(), "catalogue has models");
    const std::map<std::string, std::string> categoryName = {
        {"boat", "Boats"}, {"commercial", "Commercial"}, {"compact", "Compacts"}, {"coupe", "Coupes"}, {"cycle", "Cycles"},
        {"emergency", "Emergency"}, {"helicopter", "Helicopters"}, {"industrial", "Industrial"}, {"military", "Military"},
        {"motorcycle", "Motorcycles"}, {"muscle", "Muscle"}, {"off-road", "Off-Road"}, {"pickup", "Pickups"},
        {"plane", "Planes"}, {"sedan", "Sedans"}, {"service", "Service"}, {"sports", "Sports"},
        {"sports-classic", "Sports Classics"}, {"super", "Super"}, {"suv", "SUVs"}, {"utility", "Utility"}, {"van", "Vans"}};
    std::map<std::string, std::string> server;
    for (const auto &[model, spec] : models->object()) {
        const json::Value *cat = spec.find("category");
        check(cat && cat->is_string() && categoryName.count(cat->string()), "every server category has a menu name");
        server[model] = categoryName.at(cat->string());
    }
    std::set<std::string> listed;
    for (const Entry &e : kCatalogue) {
        check(larp::menuModelValid(e.model), "every listed model can be sent");
        check(server.count(e.model) && server.at(e.model) == e.category,
              "every listed model is the server's, under its category (rerun tools/menu/gen_vehicle_catalogue.py)");
        check(*e.label != '\0', "every model has a name");
        check(listed.insert(e.model).second, "no model twice");
    }
    check(listed.size() == server.size(), "every server model is listed (rerun tools/menu/gen_vehicle_catalogue.py)");
    // menu::groundVehicle knows the Military category by name: its only aircraft is the Lazer.
    std::set<std::string> military;
    for (const Entry &e : kCatalogue)
        if (!std::strcmp(e.category, "Military")) military.insert(e.model);
    check(military == std::set<std::string>{"apc", "lazer", "rhino", "ridgway"},
          "a new Military model: say in menu::groundVehicle whether it flies");
}
}  // namespace

// Online: Open Chat and Leave Server are the client's own; Players asks the server and the list reaches the menu with
// the positions this game knows.
void online() {
    const DWORD pid = GetCurrentProcessId() ^ 0x50000000u;
    menu::RequestPoster poster(pid, 700);
    menu::RequestPoster::Answer answer;
    char out[192];
    larp::MenuRequest r{};
    r.action = MenuAction::listPlayers;
    check(larp::menuCommand(r, out, sizeof(out)) && !std::strcmp(out, R"(ui {"id":3,"method":"online.players.list"})"),
          "the player list is a server call");
    r.action = MenuAction::openChat;
    check(!larp::menuCommand(r, out, sizeof(out)) && larp::menuActionLocal(MenuAction::openChat) &&
              larp::menuActionLocal(MenuAction::leaveServer) && !larp::menuActionLocal(MenuAction::listPlayers),
          "chat and leave never reach the server");
    std::vector<std::string> sent;
    sixm::Id nextId = 100;
    auto send = [&](const char *command) { sent.emplace_back(command); return ++nextId; };
    client::MenuMailbox client;
    check(client.bind(pid), "the client owns the mappings");
    client.locate = [](const std::string &name, float &x, float &y, float &z) {
        if (name != "Lucia") return false;
        x = 1; y = 2; z = 3;
        return true;
    };
    client.facts(48, "0.2.36", "SixM Official", 3, 64);
    client.tick(2000, send);
    larp::MenuPlayers list{};
    check(menu::readPlayers(pid, 2000, list) && list.myPingMs == 48 && !std::strcmp(list.release, "0.2.36") &&
              !std::strcmp(list.server, "SixM Official") && list.players == 3 && list.capacity == 64 && !list.listedAt,
          "server facts before any list");

    check(poster.post(MenuAction::openChat, nullptr, 2100) == menu::RequestPoster::Post::posted, "open chat posted");
    client.tick(2140, send);
    check(sent.empty() && client.takeLocal() == MenuAction::openChat && client.takeLocal() == MenuAction::none,
          "open chat is the client's, once");
    check(poster.poll(2400, answer) && answer.ok, "the menu hears it was done");

    check(poster.post(MenuAction::listPlayers, nullptr, 3000) == menu::RequestPoster::Post::posted, "players posted");
    client.tick(3040, send);
    check(sent.size() == 1, "the list is asked of the server");
    Message reply{Kind::result};
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,"ok":true,"result":{"server":"SixM Official","players":[)"
                 R"({"name":"Jason","voice":"on","me":true,"ping_ms":48},{"name":"Lucia","voice":"talking","ping_ms":71},)"
                 R"({"name":"Cal\u007f","voice":"unavailable","me":false}],"capacity":64,"profile":"online","realm":"official"}})";
    check(client.reply(reply, 3100), "the list reply is ours");
    client.tick(3400, send);
    check(menu::readPlayers(pid, 3400, list) && list.listedAt == 3100 && list.count == 3 && list.players == 3 && list.capacity == 64 &&
              !std::strcmp(list.profile, "online"),
          "the list reaches the menu");
    check(!std::strcmp(list.rows[0].name, "Jason") && list.rows[0].me && list.rows[0].pingMs == 48 && list.rows[0].voice == 2 &&
              !list.rows[0].located,
          "you");
    check(!std::strcmp(list.rows[1].name, "Lucia") && list.rows[1].voice == 3 && list.rows[1].located && list.rows[1].x == 1 &&
              list.rows[1].z == 3,
          "a nearby player with a position for the waypoint");
    check(!std::strcmp(list.rows[2].name, "Cal ") && list.rows[2].pingMs == -1 && list.rows[2].voice == 0 && !list.rows[2].located,
          "control characters dropped; unknown ping; not nearby");
    check(poster.poll(3400, answer) && answer.ok, "answered");

    check(poster.post(MenuAction::listPlayers, nullptr, 4000) == menu::RequestPoster::Post::posted, "asked again");
    client.tick(4040, send);
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,"ok":false,"code":"unsupported","message":"SixM Online is not running on this server"})";
    check(client.reply(reply, 4100), "a refusal is ours");
    client.tick(4400, send);
    check(menu::readPlayers(pid, 4400, list) && !std::strcmp(list.text, "SixM Online is not running on this server") && list.count == 3,
          "the reason reaches the menu; the last list stays");
    check(poster.poll(4400, answer) && !answer.ok, "refused");

    check(poster.post(MenuAction::leaveServer, nullptr, 5000) == menu::RequestPoster::Post::posted, "leave posted");
    client.tick(5040, send);
    check(client.takeLocal() == MenuAction::leaveServer, "leave is the client's");
    check(!menu::readPlayers(pid, 20000, list), "a stale list is not shown");
    {   // 12-24, in the game: the client ended before the menu read its answer, and the menu said it did not answer.
        const DWORD other = pid ^ 0x1000u;
        menu::RequestPoster leaver(other, 900);
        {
            client::MenuMailbox ending;
            check(ending.bind(other), "a client");
            ending.tick(6000, send);
            check(leaver.post(MenuAction::leaveServer, nullptr, 6000) == menu::RequestPoster::Post::posted, "leave posted");
            check(!leaver.poll(6050, answer), "no answer yet");
        }
        std::uint64_t t = 6150;
        for (; t < 20000 && !leaver.poll(t, answer); t += 100) {}
        check(answer.ok && answer.left && t < 7000, "asked to leave and the client is gone: left, and at once");
        {
            client::MenuMailbox ending;
            check(ending.bind(other), "another client");
            ending.tick(30000, send);
            check(leaver.post(MenuAction::openChat, nullptr, 30000) == menu::RequestPoster::Post::posted, "something else posted");
        }
        for (t = 30050; t < 50000 && !leaver.poll(t, answer); t += 100) {}
        check(!answer.ok && !answer.left && answer.text.rfind("No answer", 0) == 0, "any other request to a client that went away: no answer");
    }
}

// Online > Apartments and Personal Vehicle: the commands, the look the menu reads for Register This Vehicle, the client's
// copy of the server's answers (MenuOnline) and putting a saved look back on the car.
void homes() {
    char out[1400];
    larp::MenuRequest r{};
    r.action = MenuAction::listHomes;
    check(larp::menuCommand(r, out, sizeof(out)) && !std::strcmp(out, R"(ui {"id":3,"method":"online.home.get"})"), "the list");
    r.action = MenuAction::moveHome;
    larp::menuCopyText(r.model, sizeof(r.model), "banner-hotel");
    check(larp::menuCommand(r, out, sizeof(out)) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.home.move","params":{"home_id":"banner-hotel"}})"),
          "move carries the apartment id");
    larp::menuCopyText(r.model, sizeof(r.model), "a\"},\"x");
    check(!larp::menuCommand(r, out, sizeof(out)), "an apartment id outside a-z 0-9 _ - is never sent");
    r.action = MenuAction::homeSpawnOn;
    check(larp::menuCommand(r, out, sizeof(out)) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.home.spawn","params":{"enabled":true}})"), "home spawn on");
    r.action = MenuAction::homeSpawnOff;
    check(larp::menuCommand(r, out, sizeof(out)) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.home.spawn","params":{"enabled":false}})"), "home spawn off");
    r.action = MenuAction::pvpProtectionOn;
    check(larp::menuCommand(r, out, sizeof(out)) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.freeroam.pvp_protection","params":{"enabled":true}})"), "PvP protection on");
    r.action = MenuAction::pvpProtectionOff;
    check(larp::menuCommand(r, out, sizeof(out)) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.freeroam.pvp_protection","params":{"enabled":false}})"), "PvP protection off");
    r.action = MenuAction::routeHome;
    check(larp::menuCommand(r, out, sizeof(out)) && !std::strcmp(out, R"(ui {"id":3,"method":"online.home.route"})"), "route");
    check(!std::strcmp(larp::menuActionMethod(MenuAction::personalVehicle), "online.garage.get") &&
              !std::strcmp(larp::menuActionMethod(MenuAction::requestVehicle), "online.garage.request") &&
              !std::strcmp(larp::menuActionMethod(MenuAction::releaseVehicle), "online.garage.release"),
          "the personal vehicle's methods");
    r.action = MenuAction::registerVehicle;
    check(larp::menuCommand(r, out, sizeof(out)) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.garage.register","params":{"slots":""}})"),
          "register without a look: the model only");
    larp::MenuVehicleLook look{};
    look.count = 3;
    look.slots[0] = {0xFDB508CBu, 0x1A2Bu};
    look.slots[1] = {0x96853611u, 0};  // empty: left out
    look.slots[2] = {0x5A3D8325u, 0xFFFFFFFFu};
    check(larp::menuCommand(r, out, sizeof(out), &look) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.garage.register","params":{"slots":"FDB508CB:00001A2B,5A3D8325:FFFFFFFF"}})"),
          "register carries the slots as fixed hex");
    look.count = larp::MenuVehicleLook::maxSlots;
    for (auto &sl : look.slots) sl = {0xFFFFFFFFu, 0xFFFFFFFFu};
    check(larp::menuCommand(r, out, sizeof(out), &look) && std::strlen(out) < 1400, "64 slots fit one command");
    check(!larp::menuCommand(r, out, 200, &look), "a buffer too small is refused, never cut");

    // The relay: menu and client in one process.
    const DWORD pid = GetCurrentProcessId() ^ 0x60000000u;
    menu::RequestPoster poster(pid, 900);
    menu::RequestPoster::Answer answer;
    std::vector<std::string> sent;
    sixm::Id nextId = 300;
    auto send = [&](const char *command) { sent.emplace_back(command); return ++nextId; };
    client::MenuMailbox client;
    check(client.bind(pid), "the client owns the mappings");
    client.tick(1000, send);
    larp::MenuOnline info{};
    check(menu::readOnline(pid, 1000, info) && !info.homesAt && !info.vehicleAt, "nothing known before the first answer");

    check(poster.post(MenuAction::listHomes, nullptr, 2000) == menu::RequestPoster::Post::posted, "list posted");
    client.tick(2040, send);
    check(sent.size() == 1 && sent[0] == R"(ui {"id":3,"method":"online.home.get"})", "the list is asked of the server");
    Message reply{Kind::result};
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,"ok":true,"result":{"home":{"id":"rico-huxley","name":"Rico Huxley Hotels"},"spawn_at_home":true,)"
                 R"("inside":false,"apartments":[{"id":"rico-huxley","name":"Rico Huxley Hotels","area":"Downtown, Vice City",)"
                 R"("tier":"Starter","price":0,"price_text":"Free","available":true,"current":true},)"
                 R"({"id":"bam1-condos","name":"Bam1\u0007 Condos","area":"Downtown, Vice City","tier":"Condo","price_text":"Free",)"
                 R"("available":false,"current":false},{"id":"Bad Id","name":"x"},{"id":"banner-hotel","name":"Banner Hotel & Spa",)"
                 R"("area":"Downtown, Vice City","tier":"Starter","price_text":"Free","available":true,"current":false}]}})";
    check(client.reply(reply, 2100), "the list reply is ours");
    client.tick(2400, send);
    check(menu::readOnline(pid, 2400, info) && info.homesAt == 2100 && info.homeCount == 3 && info.haveHome && info.spawnAtHome,
          "the list reaches the menu (an id it could not send back is left out)");
    check(!std::strcmp(info.homes[0].id, "rico-huxley") && info.homes[0].current && info.homes[0].available &&
              !std::strcmp(info.homes[0].area, "Downtown, Vice City") && !std::strcmp(info.homes[0].tier, "Starter") &&
              !std::strcmp(info.homes[0].price, "Free"),
          "your home, its area, tier and price");
    check(!std::strcmp(info.homes[1].name, "Bam1  Condos") && !info.homes[1].available, "control characters dropped; not available");
    check(!std::strcmp(info.homes[2].id, "banner-hotel"), "the third apartment");
    check(poster.poll(2400, answer) && answer.ok, "answered");

    check(poster.post(MenuAction::moveHome, "Bad Id", 3000) == menu::RequestPoster::Post::invalid, "an invalid id is refused in the menu");
    check(poster.post(MenuAction::moveHome, "banner-hotel", 3000) == menu::RequestPoster::Post::posted, "move posted");
    client.tick(3040, send);
    check(sent.back() == R"(ui {"id":3,"method":"online.home.move","params":{"home_id":"banner-hotel"}})", "move sent");
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,"ok":false,"code":"unavailable","message":"unavailable: this apartment has no confirmed exterior spawn yet"})";
    check(client.reply(reply, 3100), "a refusal is ours");
    client.tick(3400, send);
    check(poster.poll(3400, answer) && !answer.ok && answer.text.find("no confirmed exterior") != std::string::npos, "the reason");
    check(menu::readOnline(pid, 3400, info) && info.homeCount == 3 && info.homesAt == 2100, "a refused move keeps the list");

    // A move the server takes: its own sentence (colour codes dropped) is what the player is told (0.2.41: where they start).
    check(poster.post(MenuAction::moveHome, "banner-hotel", 3500) == menu::RequestPoster::Post::posted, "move posted again");
    client.tick(3540, send);
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,"ok":true,"result":{"home":{"id":"banner-hotel","name":"Banner Hotel & Spa"},"spawn_at_home":false,)"
                 R"("apartments":[{"id":"banner-hotel","name":"Banner Hotel & Spa","available":true,"current":true}],)"
                 R"("text":"You moved to ~y~Banner Hotel & Spa~s~. You start at the marina. Turn on Start at Home to start here."}})";
    check(client.reply(reply, 3600), "the move reply is ours");
    client.tick(3900, send);
    check(poster.poll(3900, answer) && answer.ok &&
              answer.text == "You moved to Banner Hotel & Spa. You start at the marina. Turn on Start at Home to start here.",
          "the server's sentence, without colour codes");
    check(menu::readOnline(pid, 3900, info) && info.homeCount == 1 && !info.spawnAtHome && info.homes[0].current, "the new list");

    // Register This Vehicle: the look travels with the request of the same serial.
    larp::MenuVehicleLook mine{};
    mine.count = 2;
    mine.slots[0] = {0xFDB508CBu, 0x11u};
    mine.slots[1] = {0x96853611u, 0x22u};
    check(poster.post(MenuAction::registerVehicle, nullptr, 4000, &mine) == menu::RequestPoster::Post::posted, "register posted");
    client.tick(4040, send);
    check(sent.back() == R"(ui {"id":3,"method":"online.garage.register","params":{"slots":"FDB508CB:00000011,96853611:00000022"}})",
          "the client sends the look the menu read");
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,"ok":true,"result":{"vehicle":{"vehicle_id":"v1","model":"banshee","label":"Banshee",)"
                 R"("state":"stored","slots":2,"look":"FDB508CB:00000011,96853611:00000022"},"text":"Banshee is your personal vehicle"}})";
    check(client.reply(reply, 4100), "register reply");
    client.tick(4400, send);
    check(poster.poll(4400, answer) && answer.ok && answer.text == "Banshee is your personal vehicle", "the server's own sentence");
    check(menu::readOnline(pid, 4400, info) && info.vehicleAt == 4100 && info.vehicleState == 1 &&
              !std::strcmp(info.vehicleModel, "banshee") && !std::strcmp(info.vehicleLabel, "Banshee") && info.slotCount == 2 &&
              info.slots[1].slot == 0x96853611u && info.slots[1].item == 0x22u,
          "the personal vehicle and its look reach the menu");

    // A look record from an older request is not sent with a newer one.
    check(poster.post(MenuAction::registerVehicle, nullptr, 5000) == menu::RequestPoster::Post::posted, "register without a look");
    client.tick(5040, send);
    check(sent.back() == R"(ui {"id":3,"method":"online.garage.register","params":{"slots":""}})", "the model only");
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,"ok":true,"result":{"vehicle":{"model":"banshee","state":"spawned","look":"FDB508CB:00000011,zz"}}})";
    check(client.reply(reply, 5100), "reply");
    client.tick(5400, send);
    // 0.2.43: looks are read with the shared parser (shared/vehicle_look.hpp), which refuses a broken look instead of
    // keeping a part of it (the server only ever stores canonical looks).
    check(menu::readOnline(pid, 5400, info) && info.vehicleState == 2 && info.slotCount == 0, "a broken look is not fitted at all");
    check(poster.poll(5400, answer) && answer.ok && answer.text == "This is your personal vehicle now", "no sentence: the menu's own");

    check(poster.post(MenuAction::releaseVehicle, nullptr, 6000) == menu::RequestPoster::Post::posted, "release posted");
    client.tick(6040, send);
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,"ok":true,"result":{"text":"Banshee is no longer your personal vehicle"}})";
    check(client.reply(reply, 6100), "reply");
    client.tick(6400, send);
    check(menu::readOnline(pid, 6400, info) && !info.vehicleModel[0] && !info.vehicleState && !info.slotCount, "none now");
    check(poster.poll(6400, answer) && answer.ok, "release completed");
    check(poster.post(MenuAction::moveHome, "vc-heights", 7000) == menu::RequestPoster::Post::posted, "priced apartment move");
    client.tick(7040, send);
    reply.request = nextId;
    reply.status = 1;
    reply.text.clear();
    check(client.reply(reply, 7100), "failed move reply");
    client.tick(7400, send);
    check(poster.poll(7400, answer) && !answer.ok && answer.text.find("/homes") != std::string::npos,
          "a refusal without details directs the player to the property page");
    check(menu::readOnline(pid, 7400, info) && info.homeCount == 1 && info.homes[0].current &&
          !std::strcmp(info.homes[0].id, "banner-hotel"), "an unsuccessful move retains the previous home");

    // Putting a saved look back: take the old item off, fit, check, and a slot already right is left alone.
    struct FakeCar : menu::LookGame {
        std::map<std::uint32_t, std::int64_t> slots;
        std::vector<std::string> calls;
        bool stubborn = false;
        std::int64_t read(std::uint32_t slot) override { auto it = slots.find(slot); return it == slots.end() ? -1 : it->second; }
        void remove(std::uint32_t item) override {
            calls.push_back("remove " + std::to_string(item));
            for (auto &[s, i] : slots) if (i == item) i = 0;
        }
        void fit(std::uint32_t item) override {
            calls.push_back("fit " + std::to_string(item));
            if (stubborn) { stubborn = false; return; }
            slots[item >> 8] = item;  // this fake's slot of an item
        }
    } car;
    car.slots = {{0x1, 0x105}, {0x2, 0x202}};
    const larp::MenuVehicleSlot saved[] = {{0x1, 0x101}, {0x2, 0x202}, {0x3, 0x303}, {0, 0}};
    car.stubborn = true;
    auto first = menu::applyLook(car, saved, 4);
    check(first.asked == 3 && first.already == 1 && first.fitted == 2 && first.unknown == 1, "two fitted, one already on");
    check(car.calls.size() == 3 && car.calls[0] == "remove 261" && car.calls[1] == "fit 257" && car.calls[2] == "fit 771",
          "the old item off before the new one; the slot already right untouched");
    check(menu::lookHeld(car, saved, 4) == 2, "one fit did not take");
    menu::applyLook(car, saved, 4);
    check(menu::lookHeld(car, saved, 4) == 3, "the retry fits it");
}

// Online > Character (SixM Online character creator): the requests, the client's relay of the saved look into
// MenuCreator, the creator page's control record for the game module and the camera framing.
void creator() {
    char out[1400];
    larp::MenuRequest r{};
    r.action = MenuAction::creatorGet;
    check(larp::menuCommand(r, out, sizeof(out)) && !std::strcmp(out, R"(ui {"id":3,"method":"online.creator.get"})"), "get");
    r.action = MenuAction::creatorReset;
    check(larp::menuCommand(r, out, sizeof(out)) && !std::strcmp(out, R"(ui {"id":3,"method":"online.creator.reset"})"), "reset");
    r.action = MenuAction::creatorSet;
    larp::menuCopyText(r.model, sizeof(r.model), "a_f_y_aa_streetwear_casual_mixed_mid_00");
    check(larp::menuCommand(r, out, sizeof(out)) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.creator.set","params":{"model":"a_f_y_aa_streetwear_casual_mixed_mid_00"}})"),
          "set carries the person");
    r.fat = -35;
    r.muscle = 80;
    check(larp::menuCommand(r, out, sizeof(out)) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.creator.set","params":{"model":"a_f_y_aa_streetwear_casual_mixed_mid_00","fat":-35,"muscle":80}})"),
          "and the body shape when it has one");
    r.fat = 900;
    r.muscle = -900;
    check(larp::menuCommand(r, out, sizeof(out)) && std::strstr(out, R"("fat":100,"muscle":-40)"), "a body shape is sent inside its ranges");
    r.fat = larp::menuShapeNone;
    check(larp::MenuRequest{}.fat == larp::menuShapeNone, "a request leaves the saved body shape by default");
    // The outfit (0.2.40): one of the person's own looks, 8 hex digits; 0 leaves the saved one.
    r.outfit = 0xBF8C5F40u;
    check(larp::menuCommand(r, out, sizeof(out)) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.creator.set","params":{"model":"a_f_y_aa_streetwear_casual_mixed_mid_00","outfit":"BF8C5F40"}})"),
          "set carries the outfit");
    r.fat = 10;
    r.muscle = 0;
    check(larp::menuCommand(r, out, sizeof(out)) && std::strstr(out, R"("fat":10,"muscle":0,"outfit":"BF8C5F40"}})"),
          "with the body shape too");
    r.fat = larp::menuShapeNone;
    r.outfit = 0;
    check(larp::MenuRequest{}.outfit == 0 && larp::menuCommand(r, out, sizeof(out)) && !std::strstr(out, "outfit"),
          "no outfit: the saved one stays");
    larp::menuCopyText(r.model, sizeof(r.model), "x\",\"model\":\"y");
    check(!larp::menuCommand(r, out, sizeof(out)), "a person id outside a-z 0-9 _ - is never sent");

    // The reply into the record: a person, the story character, a refusal and a key that is not 16 hex digits.
    larp::MenuCreator look{};
    std::string error;
    const std::string person = R"({"ok":true,"result":{"look":{"model":"ag_beu_player02_f_00","model_key":"FAAFCB17DB4446FE",)"
                               R"("body":"female","label":"Online\u0007 A","index":1,"count":24},"saved":true,"story":false,"people":48}})";
    check(client::menuCreatorFromReply(person, look, error) && look.modelKey == 0xFAAFCB17DB4446FEull && look.saved &&
              look.people == 48 && !std::strcmp(look.model, "ag_beu_player02_f_00") && !std::strcmp(look.label, "Online  A") &&
              !std::strcmp(look.body, "female"),
          "a person: key, label (cleaned), body, saved");
    check(look.fat == 0 && look.muscle == 0, "a reply without a body shape: the person's own body");
    check(client::menuCreatorFromReply(R"({"ok":true,"result":{"look":{"model":"ag_beu_player02_f_00","model_key":"FAAFCB17DB4446FE",)"
                                       R"("shape":{"fat":-20,"muscle":45}},"saved":true}})", look, error) &&
              look.fat == -20 && look.muscle == 45,
          "the saved body shape reaches the menu");
    check(client::menuCreatorFromReply(R"({"ok":true,"result":{"look":{"model":"ag_beu_player02_f_00","model_key":"FAAFCB17DB4446FE",)"
                                       R"("shape":{"fat":-200,"muscle":"x"}},"saved":true}})", look, error) &&
              look.fat == 0 && look.muscle == 0,
          "a shape outside the ranges is the person's own body");
    check(client::menuCreatorFromReply(R"({"ok":true,"result":{"look":{"model":"ag_beu_player02_f_00","model_key":"FAAFCB17DB4446FE",)"
                                       R"("outfit":"660AB8C4","outfit_index":2,"outfits":9},"saved":true}})", look, error) &&
              look.outfit == 0x660AB8C4u && look.outfits == 9,
          "the reply carries the outfit and how many the person has");
    check(client::menuCreatorFromReply(R"({"ok":true,"result":{"look":{"model":"ag_beu_player02_f_00","model_key":"FAAFCB17DB4446FE",)"
                                       R"("outfit":"nothex!!"},"saved":true}})", look, error) && !look.outfit,
          "an outfit that is not 8 hex digits is none");
    check(client::menuCreatorFromReply(R"({"ok":true,"result":{"look":{"model":"","model_key":"","label":"Story character"},"saved":true}})",
                                       look, error) && !look.modelKey && !look.model[0] && look.saved,
          "the story character");
    check(!client::menuCreatorFromReply(R"({"ok":false,"code":"not_found","message":"not-found: that person is not in this server's creator"})",
                                        look, error) && error.find("not in this server") != std::string::npos, "a refusal says why");
    check(!client::menuCreatorFromReply(R"({"ok":true,"result":{"look":{"model":"a_m_x","model_key":"12"},"saved":true}})", look, error),
          "a key that is not 16 hex digits is refused");
    check(client::menuCreatorFromReply(R"({"ok":true,"result":{"look":{"model":"","model_key":""},"saved":true,"changed_ms":1765800000000}})",
                                       look, error) && look.changedAt == 1765800000000ull, "the server's look carries when it changed");
    check(client::menuCreatorFromReply(R"({"ok":true,"result":{"look":{"model":"","model_key":""},"saved":true,"changed_ms":-5}})",
                                       look, error) && !look.changedAt, "a change time that is not a Unix time is unknown");
    check(client::menuCreatorFromReply(person, look, error) && !look.changedAt, "an older server: no change time");

    // sixm-look.json (the launcher's look) against the server's look (audit 0.2.39 round 2, M8).
    auto lookFile = [](const char *text) { return menu::parseLookFile(text); };
    menu::LookFile lf = lookFile(R"({"schema":"sixm.look.v1","model":"ag_beu_player02_f_00","serial":1765800000500,"source":"launcher"})");
    check(lf.valid && lf.model == "ag_beu_player02_f_00" && lf.serial == 1765800000500ull, "the launcher's look file");
    lf = lookFile(R"({"schema": "sixm.look.v1", "model":"", "serial": 42})");
    check(lf.valid && lf.model.empty() && lf.serial == 42, "the story character, spaces after the colons");
    check(!lookFile(R"({"schema":"other","model":"a"})").valid && !lookFile(R"({"schema":"sixm.look.v1","model":"A b"})").valid &&
              !lookFile(R"({"schema":"sixm.look.v1"})").valid && !lookFile((std::string(R"({"schema":"sixm.look.v1","model":"a",)") +
                                                                           std::string(9000, ' ') + "}").c_str()).valid,
          "another schema, a model outside a-z 0-9 _, no model and a file over 8 KB (0.2.42: pieces) are not looks");
    check(lookFile(R"({"schema":"sixm.look.v1","model":"a"})").valid && !lookFile(R"({"schema":"sixm.look.v1","model":"a"})").serial,
          "a look without a serial is the oldest");
    larp::MenuCreator server{};
    larp::menuCopyText(server.model, sizeof(server.model), "a_m_y_other_00");
    server.saved = 1;
    server.changedAt = 1765800000000ull;
    menu::LookFile mine = lookFile(R"({"schema":"sixm.look.v1","model":"ag_beu_player02_f_00","serial":1765800000500})");
    check(menu::lookFileWins(mine, server) && !menu::lookFileStale(mine, server), "a look chosen after the server's is sent");
    mine.serial = 1765799999000ull;
    check(!menu::lookFileWins(mine, server) && menu::lookFileStale(mine, server),
          "a look changed on the server (staff, another PC) after the file wins: the file is rewritten, nothing is sent");
    server.changedAt = 0;
    check(menu::lookFileWins(mine, server) && !menu::lookFileStale(mine, server), "a server without change times gets the file's look");
    server.saved = 0;
    server.model[0] = 0;
    mine.serial = 0;
    check(menu::lookFileWins(mine, server), "a character without a look gets the file's look");
    larp::menuCopyText(server.model, sizeof(server.model), "ag_beu_player02_f_00");
    server.saved = 1;
    server.changedAt = 5;
    check(!menu::lookFileWins(mine, server) && !menu::lookFileStale(mine, server), "the same person: nothing to do");
    check(!menu::lookFileWins(menu::LookFile{}, server) && menu::lookFileStale(menu::LookFile{}, server),
          "no file: the server's look is written for the launcher");
    // The body shape in the look file (feature/body) with the newer-wins rule (audit M8).
    lf = lookFile(R"({"schema":"sixm.look.v1","model":"ag_beu_player02_f_00","shape":{"fat":-20,"muscle":35},"serial":9})");
    check(lf.valid && lf.hasShape && lf.fat == -20 && lf.muscle == 35, "the look file carries the body shape");
    check(!lookFile(R"({"schema":"sixm.look.v1","model":"a","shape":{"fat":300,"muscle":0}})").hasShape &&
              !lookFile(R"({"schema":"sixm.look.v1","model":"a","shape":{"fat":"x"}})").hasShape &&
              !lookFile(R"({"schema":"sixm.look.v1","model":"a"})").hasShape,
          "a shape out of range, not a number or missing is no shape");
    larp::MenuCreator same{};
    larp::menuCopyText(same.model, sizeof(same.model), "ag_beu_player02_f_00");
    same.saved = 1;
    same.changedAt = 5;
    same.fat = 0;
    same.muscle = 35;
    check(menu::lookFileWins(lf, same) && !menu::lookFileStale(lf, same), "same person, a newer different body: sent");
    same.changedAt = 10;
    check(!menu::lookFileWins(lf, same) && menu::lookFileStale(lf, same), "the server's newer body wins: the file is rewritten");
    same.fat = -20;
    check(!menu::lookFileWins(lf, same) && !menu::lookFileStale(lf, same), "same person and body: nothing to do");
    lf.hasShape = false;
    same.fat = 60;
    check(!menu::lookFileWins(lf, same) && !menu::lookFileStale(lf, same), "a file without a shape (older launcher) keeps the server's body");
    // The outfit in the look file (0.2.40), with the same newer-wins rule.
    lf = lookFile(R"({"schema":"sixm.look.v1","model":"ag_beu_player02_f_00","shape":{"fat":0,"muscle":0},"outfit":"660ab8c4","serial":20})");
    check(lf.valid && lf.outfit == 0x660AB8C4u, "the look file carries the outfit");
    check(!lookFile(R"({"schema":"sixm.look.v1","model":"a","outfit":"660AB8C"})").outfit &&
              !lookFile(R"({"schema":"sixm.look.v1","model":"a","outfit":"660AB8CZ"})").outfit &&
              !lookFile(R"({"schema":"sixm.look.v1","model":"a"})").outfit,
          "an outfit that is not 8 hex digits, or none, is no outfit");
    larp::MenuCreator dressed{};
    larp::menuCopyText(dressed.model, sizeof(dressed.model), "ag_beu_player02_f_00");
    dressed.saved = 1;
    dressed.changedAt = 10;
    dressed.outfit = 0x4D4D874Au;
    check(menu::lookFileWins(lf, dressed) && !menu::lookFileStale(lf, dressed), "same person and body, a newer other outfit: sent");
    dressed.changedAt = 30;
    check(!menu::lookFileWins(lf, dressed) && menu::lookFileStale(lf, dressed), "the server's newer outfit wins");
    dressed.outfit = 0x660AB8C4u;
    check(!menu::lookFileWins(lf, dressed) && !menu::lookFileStale(lf, dressed), "the same outfit: nothing to do");
    lf.outfit = 0;
    dressed.outfit = 0x4D4D874Au;
    check(!menu::lookFileWins(lf, dressed) && !menu::lookFileStale(lf, dressed), "a file without an outfit keeps the server's");

    // Where the look file is (M9): LarpCity and VODKA load the menu from <profile>\Larp\mods, larp-amd from
    // <profile>\Larp\mods\vicehook; outside a prepared profile there is none.
    const std::set<std::wstring> dirs = {L"C:\\SixM\\profiles\\amd\\Larp", L"C:\\SixM\\profiles\\larp\\Larp",
                                         L"C:\\Users\\me\\Desktop\\Larp", L"C:\\SixM\\profiles\\nomarker\\Larp"};
    const std::set<std::wstring> files = {L"C:\\SixM\\profiles\\amd\\sixm-host-profile.json",
                                          L"C:\\SixM\\profiles\\larp\\sixm-host-profile.json"};
    auto where = [&](const wchar_t *module) {
        return menu::lookFileFor(std::wstring(module), [&](const std::wstring &p) { return dirs.count(p) > 0; },
                                 [&](const std::wstring &p) { return files.count(p) > 0; });
    };
    check(where(L"C:\\SixM\\profiles\\larp\\Larp\\mods\\SixMMenu.asi") == L"C:\\SixM\\profiles\\larp\\sixm-look.json",
          "LarpCity / VODKA: <profile>\\Larp\\mods");
    check(where(L"C:\\SixM\\profiles\\amd\\Larp\\mods\\vicehook\\SixMMenu.asi") == L"C:\\SixM\\profiles\\amd\\sixm-look.json",
          "larp-amd: <profile>\\Larp\\mods\\vicehook");
    check(where(L"C:\\Users\\me\\Desktop\\Larp\\mods\\SixMMenu.asi").empty() &&
              where(L"C:\\SixM\\profiles\\nomarker\\Larp\\mods\\SixMMenu.asi").empty() && where(L"SixMMenu.asi").empty() &&
              where(L"C:\\SixMMenu.asi").empty(),
          "a Larp folder without the host profile marker (the player's own copy) has no look file");

    // The relay: menu and client in one process.
    const DWORD pid = GetCurrentProcessId() ^ 0x70000000u;
    menu::RequestPoster poster(pid, 1100);
    menu::RequestPoster::Answer answer;
    std::vector<std::string> sent;
    sixm::Id nextId = 500;
    auto send = [&](const char *command) { sent.emplace_back(command); return ++nextId; };
    client::MenuMailbox client;
    check(client.bind(pid), "the client owns the mappings");
    client.tick(1000, send);
    check(menu::readCreator(pid, 1000, look) && !look.lookAt, "nothing known before the first answer");
    check(poster.post(MenuAction::creatorSet, "Bad Id", 2000) == menu::RequestPoster::Post::invalid, "an invalid id is refused in the menu");
    check(poster.post(MenuAction::creatorSet, "ag_beu_player02_f_00", 2000) == menu::RequestPoster::Post::posted, "set posted");
    client.tick(2040, send);
    check(sent.size() == 1 && sent[0] == R"(ui {"id":3,"method":"online.creator.set","params":{"model":"ag_beu_player02_f_00"}})", "set sent");
    Message reply{Kind::result};
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,)" + person.substr(1);
    check(client.reply(reply, 2100), "the reply is ours");
    client.tick(2400, send);
    check(menu::readCreator(pid, 2400, look) && look.lookAt == 2100 && look.modelKey == 0xFAAFCB17DB4446FEull, "the look reaches the menu");
    check(poster.poll(2400, answer) && answer.ok && answer.text.find("Look saved") != std::string::npos, "answered");
    check(poster.post(MenuAction::creatorSet, "ag_beu_player02_f_00", 2500, nullptr, 15, -40) == menu::RequestPoster::Post::posted,
          "set with a body shape posted");
    client.tick(2540, send);
    check(sent.size() == 2 &&
              sent[1] == R"(ui {"id":3,"method":"online.creator.set","params":{"model":"ag_beu_player02_f_00","fat":15,"muscle":-40}})",
          "the body shape is sent with the person");
    reply.request = nextId;
    check(client.reply(reply, 2600), "that reply is ours too");
    client.tick(2700, send);
    check(poster.poll(2700, answer) && answer.ok, "answered too");
    check(poster.post(MenuAction::creatorGet, nullptr, 3000) == menu::RequestPoster::Post::posted, "get posted");
    client.tick(3040, send);
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,"ok":false,"code":"unsupported","message":"SixM Online is not running on this server"})";
    check(client.reply(reply, 3100), "a refusal is ours");
    client.tick(3400, send);
    check(menu::readCreator(pid, 3400, look) && look.lookAt == 2600 && look.text[0] && look.fat == 0, "a refused get keeps the look and says why");

    // The creator page and the game module: the control record lives as long as the page.
    larp::RecordChannel<larp::CreatorControl> owned;  // the game module's side
    check(owned.open(pid, true), "the game module owns the control record");
    menu::CreatorLink link(pid, 40);
    check(!link.active() && !link.visit(), "closed");
    const larp::CreatorFace *f = larp::creatorFaceOf('f', 3);
    check(f && f->body == 'f', "the fourth woman");
    link.open(f->key, 10000);
    larp::CreatorControl c{};
    check(owned.transfer(c, false) && c.open && c.visit == 41 && c.preview == f->key && c.view == 2 && c.stamp == 10000 && !c.action,
          "opening writes the visit and the person");
    check(c.version == larp::CreatorControl::currentVersion && c.version == 4 && !c.fat && !c.muscle && !c.detail.any() &&
              c.pieces.empty() && c.zoom == 100 && c.idle == 1 && !c.intro,
          "version 4: the person's own body, face and clothes, the camera straight on, idling, no intro");
    link.view(larp::CreatorView::face);
    link.turn(200);
    link.shape(150, -60);
    link.tick(10010);
    check(owned.transfer(c, false) && c.view == 0 && c.turn == -160 && c.stamp == 10010, "a change is written at once; turns wrap");
    check(c.fat == 100 && c.muscle == -40, "the sliders' body shape, inside its ranges, for the preview person");
    link.tick(10100);
    check(owned.transfer(c, false) && c.stamp == 10010, "otherwise every 250 ms");
    link.tick(10260);
    check(owned.transfer(c, false) && c.stamp == 10260, "the lease is renewed while open");
    check(larp::creatorFresh(c.stamp, 11000) && !larp::creatorFresh(c.stamp, 12000), "a record 1.5 s old is stale");
    check(link.finish(larp::CreatorControl::save, 10500) == 41 && !link.active(), "Save ends the visit");
    check(owned.transfer(c, false) && !c.open && c.action == larp::CreatorControl::save && c.actionSerial == 41, "the save is written");
    link.tick(12000);
    check(owned.transfer(c, false) && c.stamp == 12000, "written for 2 s more");
    link.tick(13000);
    check(owned.transfer(c, false) && c.stamp == 12000, "then left to go stale");
    link.open(f->key, 20000);
    check(link.visit() == 42 && link.finish(larp::CreatorControl::cancel, 20100) == 42, "a new visit, cancelled");
    check(owned.transfer(c, false) && c.action == larp::CreatorControl::cancel && !c.open, "the cancel is written");
    larp::RecordChannel<larp::CreatorStatus> statusOwned;
    check(statusOwned.open(pid, true), "the game module owns the status");
    larp::CreatorStatus s{};
    s.pid = pid;
    s.stamp = 20000;
    s.visit = 42;
    s.state = larp::CreatorStatus::failed;
    std::snprintf(s.text, sizeof(s.text), "The creator opens when get out of the vehicle first");
    check(statusOwned.transfer(s, true), "status written");
    larp::CreatorStatus got{};
    check(link.status(20500, got) && got.visit == 42 && got.state == larp::CreatorStatus::failed, "the menu reads it");
    check(!link.status(24000, got), "a status older than 3 s is not used");

    // The camera: in front of the person, looking at them (heading 0 faces +Y; the camera looks back along -Y).
    float pitch = 0, yaw = 0;
    larp::creatorLookAt(0, 1, 0, 0, 0, 0, pitch, yaw);
    check(std::fabs(std::fabs(yaw) - 180.f) < 0.01f && std::fabs(pitch) < 0.01f, "looking back along -Y is yaw 180");
    larp::creatorLookAt(0, 0, 0, -1, 0, 0, pitch, yaw);
    check(std::fabs(yaw - 90.f) < 0.01f, "looking along -X is yaw 90 (the game's heading)");
    for (float facing : {0.f, 90.f, 217.f}) {
        for (auto view : {larp::CreatorView::face, larp::CreatorView::body, larp::CreatorView::full}) {
            const larp::CreatorShot shot = larp::creatorShot(view, 100.f, -50.f, 10.f, facing);
            const double a = facing * 3.14159265358979 / 180.0;
            const double ahead = (shot.x - 100.f) * -std::sin(a) + (shot.y + 50.f) * std::cos(a);
            check(ahead > 0.8, "the camera stands in front of the person");
            check(std::fabs(larp::creatorHeading(shot.yaw) - larp::creatorHeading(facing + 180.f)) < 0.05f, "and looks back at them");
            check(shot.pitch <= 0.f && shot.pitch > -10.f && shot.fov >= 30.f && shot.fov <= 45.f, "level, a little from above");
        }
    }
    const auto face = larp::creatorShot(larp::CreatorView::face, 0, 0, 0, 0), full = larp::creatorShot(larp::CreatorView::full, 0, 0, 0, 0);
    check(face.z > full.z - 0.2f && face.y < full.y && face.fov < full.fov, "Face is close at the head, Full further back");
    check(larp::creatorHeading(-30.f) == 330.f && larp::creatorHeading(725.f) == 5.f, "headings wrap");
    {
        const auto start = larp::creatorBlend(face, full, 0.f), end = larp::creatorBlend(face, full, 1.f), mid = larp::creatorBlend(face, full, 0.5f);
        check(start.y == face.y && start.fov == face.fov && end.y == full.y && end.fov == full.fov, "a move starts at one shot and ends at the next");
        check(mid.y > face.y && mid.y < full.y && larp::creatorEase(0.1f) < 0.1f && larp::creatorEase(0.9f) > 0.9f, "it eases in and out");
        larp::CreatorShot a{0, 0, 0, 0, 170.f, 40.f}, b{0, 0, 0, 0, -170.f, 40.f};
        const auto half = larp::creatorBlend(a, b, 0.5f);
        check(std::fabs(std::fmod(half.yaw + 360.f, 360.f) - 180.f) < 0.01f, "yaw takes the short way round (170 to -170 passes 180)");
    }
    {
        const auto r = larp::creatorCamRotation(larp::CreatorShot{0, 0, 0, -4.3f, 180.f, 40.f});
        check(std::fabs(r.yaw - 3.14159f) < 0.001f && std::fabs(r.pitch + 0.07505f) < 0.001f && r.roll == 0.f,
              "the camera native gets radians (180 degrees sent as-is turned the camera to 180 radians, at the sky)");
        check(std::fabs(larp::creatorNativeHeading(90.f) - 1.5708f) < 0.001f && std::fabs(larp::creatorNativeHeading(270.f) + 1.5708f) < 0.001f &&
                  std::fabs(larp::creatorNativeHeading(-30.f) + 0.5236f) < 0.001f,
              "entity headings go to the game in radians within [-pi, pi] (the game ignores 90)");
        check(std::fabs(larp::creatorDegreesFromNative(1.5708f) - 90.f) < 0.01f && std::fabs(larp::creatorDegreesFromNative(-1.5708f) - 270.f) < 0.01f,
              "and come back as degrees");
    }
}

// 0.2.42: the creator's pieces and tattoos (shared/look_pieces.hpp, creator_pieces.hpp), the camera's new framings and
// look around, and the pieces through the menu's request and the server's answers.
void creatorPieces() {
    namespace lk = sixm::look;
    // The catalogue: slots, pieces, colour groups.
    check(larp::creatorSlotCount >= 30 && larp::creatorPieceCount > 6000, "the game's clothing catalogue (6,203 pieces)");
    const int tees = larp::creatorSlotIndex("tshirts"), hats = larp::creatorSlotIndex("hats"), ink = larp::creatorInkSlot();
    check(tees >= 0 && hats >= 0 && ink >= 0 && larp::creatorSlotIndex("wings") == -1, "slots by id");
    std::set<std::uint32_t> items;
    for (const auto &p : larp::creatorPieces) {
        check(p.item && items.insert(p.item).second, "every piece once");
        check(p.slot < larp::creatorSlotCount && (p.body == 'a' || p.body == 'm' || p.body == 'f') && p.name[0], "a slot, a body, a name");
        check(larp::creatorPieceByItem(p.item) == &p, "found by item");
    }
    const auto *tee = larp::creatorPieceByItem(0x5A25A67Eu);
    check(tee && tee->slot == std::size_t(tees) && tee->body == 'm', "a men's T-shirt");
    const larp::CreatorSlotList list{std::size_t(tees), 'm'};
    std::size_t g = 99, c = 99;
    check(list.groups() > 100 && list.find(tee->item, g, c) && list.group(g) && list.group(g)->group == tee->group,
          "its piece in the men's T-shirt list");
    check(list.colour(tee->group, c) == tee && list.colours(tee->group) >= 1, "and its colour");
    check(!larp::CreatorSlotList{std::size_t(tees), 'f'}.find(tee->item, g, c), "not in the women's list");

    // Pieces: one per slot, off, ink, fitting a body, equality.
    lk::Pieces p;
    check(p.set(std::size_t(tees), tee->item) && p.set(std::size_t(hats), 0, true) && p.count == 2, "a T-shirt and no hat");
    check(!p.set(std::size_t(hats), tee->item), "a T-shirt is not a hat");
    check(p.addInk(0xB18CFC9Au) && p.addInk(0xB18CFC9Au) && p.inkCount == 1 && !p.addInk(tee->item), "a tattoo once; a T-shirt is not ink");
    check(p.set(std::size_t(hats), 0, false) && p.count == 1 && !p.in(std::size_t(hats)), "the hat back to their own");
    lk::Pieces q = p;
    check(q == p, "equal");
    q.fitTo('f');
    check(q.count == 0 && q.inkCount == 0, "men's pieces do not fit a woman");

    // The wire: written, read back (JSON and the look file's text).
    p.set(std::size_t(hats), 0, true);
    char text[2400];
    check(lk::writePiecesJson(p, text, sizeof text), "written");
    check(std::string(text) == R"("pieces":{"tshirts":"5A25A67E","hats":"off"},"ink":["B18CFC9A"])", (std::string("as SCHEMA.md: ") + text).c_str());
    lk::Pieces back;
    check(lk::readPiecesText(std::string("{\"schema\":\"sixm.look.v1\",") + text + "}", back) && back == p, "read back from the look file");
    msix::rt::json::Value v;
    msix::rt::json::ParseError err;
    check(msix::rt::json::parse(std::string("{") + text + R"(,"other":1})", v, err), "JSON");
    lk::readPieces(v, back);
    check(back == p, "read back from the server's JSON");
    check(msix::rt::json::parse(R"({"pieces":{"tshirts":"5A25A67E","hats":"5A25A67E","wings":"off","shoes":"zz"},"ink":["5A25A67E","B18CFC9A"]})", v, err), "JSON 2");
    lk::readPieces(v, back);
    check(back.count == 1 && back.in(std::size_t(tees)) && back.inkCount == 1 && back.ink[0] == 0xB18CFC9Au,
          "a piece in another slot, an unknown slot, a bad id and a non-tattoo in ink are left out");

    // The menu's request carries them.
    larp::MenuRequest r{};
    r.action = larp::MenuAction::creatorSet;
    larp::menuCopyText(r.model, sizeof r.model, "a_m_y_aa_streetwear_casual_mixed_mid_00");
    r.hasPieces = 1;
    r.pieces = p;
    char out[4096];
    check(larp::menuCommand(r, out, sizeof out) &&
              std::string(out) == R"(ui {"id":3,"method":"online.creator.set","params":{"model":"a_m_y_aa_streetwear_casual_mixed_mid_00","pieces":{"tshirts":"5A25A67E","hats":"off"},"ink":["B18CFC9A"]}})",
          (std::string("online.creator.set with pieces: ") + out).c_str());
    // The server's answer back into MenuCreator.
    larp::MenuCreator mc{};
    std::string error;
    check(client::menuCreatorFromReply(R"({"ok":true,"result":{"look":{"model":"a_m_y_aa_streetwear_casual_mixed_mid_00","model_key":"2D0764B63AE0CB7E","body":"male","label":"Streetwear","pieces":{"tshirts":"5A25A67E","hats":"off"},"ink":["B18CFC9A"]},"saved":true,"people":1018}})",
                                       mc, error) && mc.pieces == p,
          ("the saved pieces come back to the menu: " + error).c_str());
    // And through online.look / online.outfits into the presentation record.
    sixm::Presentation b;
    b.setSession(7);
    check(b.apply(R"({"t":"event","name":"online.look","script":true,"data":{"model":"a_m_y_aa_streetwear_casual_mixed_mid_00","model_key":"2D0764B63AE0CB7E","outfit":"F55B4ADD","pieces":{"tshirts":"5A25A67E","hats":"off"},"ink":["B18CFC9A"]}})", 10) &&
              b.record().lookPieces == p, "online.look's pieces");
    check(b.apply(R"({"t":"event","name":"online.outfits","script":true,"data":{"full":true,"outfits":[{"session":"3","entity":"9001","model_key":"2D0764B63AE0CB7E","outfit":"F55B4ADD","pieces":{"tshirts":"5A25A67E"},"ink":[]}]}})", 20),
          "online.outfits with pieces");
    lk::Pieces peer;
    check(sixm::peerPiecesOf(b.record(), 9001, peer) && peer.count == 1 && peer.in(std::size_t(tees)) && !sixm::peerPiecesOf(b.record(), 9002, peer),
          "everyone else's pieces by entity");

    // The camera: every framing in front of the person (back from behind), look around and the right third.
    for (std::uint32_t view = 0; view < larp::creatorViewCount; ++view) {
        const auto shot = larp::creatorShot(larp::CreatorView(view), 0, 0, 0, 0);
        const bool behind = larp::CreatorView(view) == larp::CreatorView::back;
        check(behind ? shot.y < 0.f : shot.y > 0.5f, "in front (back: behind)");
        check(shot.fov >= 28.f && shot.fov <= 45.f, "a portrait field of view");
    }
    const auto face = larp::creatorShot(larp::CreatorView::face, 0, 0, 0, 0), feet = larp::creatorShot(larp::CreatorView::feet, 0, 0, 0, 0),
               chest = larp::creatorShot(larp::CreatorView::chest, 0, 0, 0, 0), legs = larp::creatorShot(larp::CreatorView::legs, 0, 0, 0, 0);
    check(face.z > chest.z && chest.z > legs.z && feet.pitch < -10.f, "head above chest above legs; the feet seen from above");
    const auto turned = larp::creatorShot(larp::CreatorView::body, 0, 0, 0, 0, larp::creatorOrbit(90, 0, 100));
    check(turned.x < -1.f && std::fabs(turned.y) < 0.1f, "look around 90 degrees: the camera at the person's side");
    const auto up = larp::creatorShot(larp::CreatorView::body, 0, 0, 0, 0, larp::creatorOrbit(0, 30, 100));
    const auto body = larp::creatorShot(larp::CreatorView::body, 0, 0, 0, 0);
    check(up.z > body.z + 0.5f && up.pitch < body.pitch, "and up, looking down");
    const auto wide = larp::creatorShot(larp::CreatorView::body, 0, 0, 0, 0, larp::creatorOrbit(0, 0, 150));
    check(wide.y > body.y * 1.4f, "zoomed out");
    const auto right = larp::creatorShot(larp::CreatorView::body, 0, 0, 0, 0, {}, larp::creatorScreenX);
    check(right.yaw > body.yaw + 3.f && right.yaw < body.yaw + 20.f && right.x == body.x,
          "the person right of the middle: the camera turns left, it does not move");
    const auto o = larp::creatorOrbit(400, 90, 10);
    check(o.yaw == 40.f && o.pitch == 35.f && o.zoom == 0.6f, "look around is clamped");
    larp::CreatorShot intro{};
    check(larp::creatorIntroShot(100, 0, 0, 0, 0, intro) && intro.z > 30.f && intro.pitch < -15.f, "the intro starts high, looking down");
    check(larp::creatorIntroShot(8000, 0, 0, 0, 0, intro) && intro.z < 2.5f, "and ends in front of the player");
    check(!larp::creatorIntroShot(larp::creatorIntroMs, 0, 0, 0, 0, intro), "then it is over");
}

// The launcher's look on join (0.2.40 in-game bug): a fresh character with no saved look joins; the server sends
// online.look (the story character) to the game module only; sixm-look.json holds a newer launcher look with a body.
// MenuCreator has no answer until something asks online.creator.get, so the once-per-admission check never ran and
// nothing was logged. The menu now asks itself, quietly, and then sends the launcher's look with its body.
// 0.2.40: the creator's body type, parts and face, from the menu to the server and back (shared/body_look.hpp).
void creatorDetail() {
    namespace lk = sixm::look;
    char out[1400];
    larp::MenuRequest r{};
    check(r.version == 3 && !r.hasDetail && !r.hasPieces && sizeof(larp::MenuRequest) == 180 + sizeof(sixm::look::Pieces),
          "MenuRequest 3: no detail or pieces unless the menu sends them");
    r.action = MenuAction::creatorSet;
    larp::menuCopyText(r.model, sizeof(r.model), "ag_beu_player02_f_00");
    r.fat = 10;
    r.muscle = 0;
    r.hasDetail = 1;
    lk::applyType(r.detail, lk::athletic);
    r.detail.face[lk::jawWidth] = -30;
    r.detail.face[lk::chinSize] = 120;  // out of range: sent clamped
    check(larp::menuCommand(r, out, sizeof(out)) &&
              std::strstr(out, R"("fat":10,"muscle":0,"type":"athletic","parts":{"chest_fat":-35,"chest_muscle":45,)") &&
              std::strstr(out, R"("face":{"jaw_width":-30,"chin_size":100}}})"),
          "the detail rides with the person and the body shape, sparse and in range");
    r.fat = larp::menuShapeNone;
    check(larp::menuCommand(r, out, sizeof(out)) && std::strstr(out, R"({"model":"ag_beu_player02_f_00","type":"athletic",)"),
          "a detail without fat and muscle");
    // The worst case fits the client's 1400-byte command.
    for (int i = 0; i < lk::partCount; ++i) r.detail.parts[i] = -100;
    for (int i = 0; i < lk::faceCount; ++i) r.detail.face[i] = -100;
    r.fat = -100;
    r.muscle = -40;
    check(larp::menuCommand(r, out, sizeof(out)) && std::strlen(out) < 1400, "every value set still fits");

    // The server's answer into MenuCreator.
    larp::MenuCreator look{};
    std::string error;
    check(client::menuCreatorFromReply(R"({"ok":true,"result":{"look":{"model":"ag_beu_player02_f_00","model_key":"FAAFCB17DB4446FE",)"
                                       R"("shape":{"fat":5,"muscle":0,"v":2,"type":"curvy","parts":{"hip_width":60},"face":{"cheeks_out":40}}},"saved":true}})",
                                       look, error) &&
              look.fat == 5 && look.detail.type == lk::curvy && look.detail.parts[lk::hipWidth] == 60 && look.detail.face[lk::cheeksOut] == 40,
          "the saved type, parts and face reach the menu");
    check(client::menuCreatorFromReply(R"({"ok":true,"result":{"look":{"model":"ag_beu_player02_f_00","model_key":"FAAFCB17DB4446FE",)"
                                       R"("shape":{"fat":0,"muscle":0}},"saved":true}})", look, error) && !look.detail.any(),
          "a look without them: the person's own");

    // sixm-look.json with a detail (the launcher's Character page writes the same).
    menu::LookFile lf = menu::parseLookFile(R"({"schema":"sixm.look.v1","model":"ag_beu_player02_f_00","shape":{"fat":-20,"muscle":35,)"
                                            R"("type":"heavy","parts":{"belly_fat":100,"neck_fat":70,"bogus":5},"face":{"jaw_size":-40}},"serial":9})");
    check(lf.valid && lf.hasShape && lf.fat == -20 && lf.muscle == 35 && lf.hasDetail && lf.detail.type == lk::heavy &&
              lf.detail.parts[lk::bellyFat] == 100 && lf.detail.parts[lk::neckFat] == 70 && lf.detail.face[lk::jawSize] == -40,
          "the look file's type, parts and face");
    lf = menu::parseLookFile(R"({"schema":"sixm.look.v1","model":"a","shape":{"fat":-20,"muscle":35},"serial":9})");
    check(lf.hasShape && !lf.hasDetail, "an older file has no detail (the server's stays)");
    larp::MenuCreator server{};
    larp::menuCopyText(server.model, sizeof(server.model), "a");
    server.saved = 1;
    server.fat = -20;
    server.muscle = 35;
    server.changedAt = 5;
    check(!menu::lookFileWins(lf, server), "same person and body, no detail in the file: nothing to send");
    lf = menu::parseLookFile(R"({"schema":"sixm.look.v1","model":"a","shape":{"fat":-20,"muscle":35,"face":{"jaw_size":-40}},"serial":9})");
    check(lf.hasDetail && menu::lookFileWins(lf, server), "a face shape the server does not have: the newer file is sent");
    server.detail.face[lk::jawSize] = -40;
    check(!menu::lookFileWins(lf, server), "the same face shape: nothing to send");
    lk::ShapeDetail d{};
    check(lk::readDetailText(R"("shape":{"parts":{ "hips_fat" : 30 , "legs_fat":1.5,"arms_fat":-101}})", d) && d.parts[lk::hipsFat] == 30 &&
              !d.parts[lk::legsFat] && !d.parts[lk::armsFat] && d.type == lk::custom,
          "the text reader: spaces, not whole numbers and out of range");

    // The relay: the detail goes from the menu through the client to the server.
    const DWORD pid = GetCurrentProcessId() ^ 0x71000000u;
    menu::RequestPoster poster(pid, 1100);
    std::vector<std::string> sent;
    sixm::Id nextId = 700;
    auto send = [&](const char *command) { sent.emplace_back(command); return ++nextId; };
    client::MenuMailbox client;
    check(client.bind(pid), "the client owns the mappings");
    client.tick(1000, send);
    lk::ShapeDetail detail{};
    detail.face[lk::eyeSpacing] = 25;
    check(poster.post(MenuAction::creatorSet, "ag_beu_player02_f_00", 2000, nullptr, 0, 0, 0, &detail) == menu::RequestPoster::Post::posted,
          "set with a face shape posted");
    client.tick(2040, send);
    check(sent.size() == 1 &&
              sent[0] == R"(ui {"id":3,"method":"online.creator.set","params":{"model":"ag_beu_player02_f_00","fat":0,"muscle":0,"type":"own","parts":{},"face":{"eye_spacing":25}}})",
          "sent with the person");

    // The preview: CreatorControl 3 carries the detail, clamped.
    larp::RecordChannel<larp::CreatorControl> owned;
    check(owned.open(pid, true), "the game module owns the control record");
    menu::CreatorLink link(pid, 80);
    link.open(0x1234, 5000);
    lk::ShapeDetail big{};
    big.parts[lk::buttSize] = 127;
    big.face[lk::headWidth] = -128;
    link.shape(0, 0, big);
    link.tick(5010);
    larp::CreatorControl c{};
    check(owned.transfer(c, false) && c.detail.parts[lk::buttSize] == 100 && c.detail.face[lk::headWidth] == -100,
          "the preview gets the sliders' detail, inside -100..100");
}

// Edit Appearance auto-save (0.2.43): one save 1 s after the last change, one request at a time, retries with backoff,
// nothing sent for an unchanged look or while the poster waits for another answer.
void creatorAutoSave() {
    using A = menu::CreatorAutoSave;
    menu::CreatorPageLook saved;
    saved.person = 0x1111, saved.shape = true, saved.fat = 0;
    A a;
    a.open(saved);
    check(!a.due(saved, 0, true) && a.state() == A::State::idle && !a.waiting(saved), "opened: nothing to save");
    // Holding Right on Body Fat: a step every 110 ms for 4 s is one save, sent 1 s after the last step.
    menu::CreatorPageLook now = saved;
    uint64_t t = 1000;
    int sends = 0;
    for (int i = 0; i < 36; ++i, t += 110) {
        now.fat = 5 * (i + 1);
        if (a.due(now, t, true)) ++sends;
    }
    check(sends == 0 && a.state() == A::State::pending && a.waiting(now), "no save while the selector is held");
    const uint64_t last = t - 110;
    check(!a.due(now, last + 999, true), "not before 1 s after the last change");
    check(!a.due(now, last + 1000, false), "never while the poster waits for another answer");
    check(a.due(now, last + 1000, true), "1 s after the last change: send");
    a.posted(now);
    check(a.state() == A::State::saving && !a.due(now, last + 5000, true), "one request at a time");
    // A change while it is in flight is sent after the answer.
    menu::CreatorPageLook more = now;
    more.muscle = 20;
    check(!a.due(more, last + 1200, true), "in flight: waits");
    a.answered(true, last + 1300);
    check(a.state() == A::State::saved, "answered: Saved");
    check(!a.due(more, last + 1300, true) && a.due(more, last + 2200, true), "the next change 1 s after it was made");
    a.posted(more);
    // Failures: Couldn't save, retrying after 2, 5, 10 then 30 s.
    a.answered(false, 10000);
    check(a.state() == A::State::retrying && a.failures() == 1, "a failed save says so");
    check(!a.due(more, 11999, true) && a.due(more, 12000, true), "first retry after 2 s");
    a.posted(more);
    a.answered(false, 12000);
    check(!a.due(more, 16999, true) && a.due(more, 17000, true), "second retry after 5 s");
    a.posted(more);
    a.answered(false, 17000);
    a.posted(more), a.answered(false, 27000);
    a.posted(more), a.answered(false, 57000);
    check(!a.due(more, 86999, true) && a.due(more, 87000, true), "then every 30 s, never a storm");
    a.posted(more);
    a.answered(true, 87000);
    check(a.state() == A::State::saved && a.failures() == 0 && !a.waiting(more), "the retry went through");
    // Discard Changes back to the saved look: nothing to send.
    check(!a.due(more, 99000, true), "the saved look is not sent again");
    a.answered(true, 99000);
    check(a.state() == A::State::saved, "a stray answer changes nothing");
}

// Edit Appearance (0.2.41): leaving the page (Back, closing the menu) saves a changed look and cancels an unchanged one
// (report 2026-12-15: leaving was always Cancel, so a Body Fat change was silently lost).
void creatorLeave() {
    namespace lk = sixm::look;
    using menu::CreatorLeave;
    menu::CreatorPageLook opened;
    opened.person = 0x1111, opened.outfit = 0xBF8C5F40u, opened.shape = true, opened.fat = 10, opened.muscle = -5;
    opened.detail.face[lk::jawWidth] = 20;
    menu::CreatorPageLook now = opened;
    check(menu::creatorLeave(opened, now, false) == CreatorLeave::cancel, "no change: Cancel, as you were");
    check(menu::creatorLeave(opened, now, true) == CreatorLeave::cancel, "no change while the creator failed: Cancel");
    now.fat = 35;
    check(menu::creatorLeave(opened, now, false) == CreatorLeave::save, "Body Fat changed: leaving saves it");
    check(menu::creatorLeave(opened, now, true) == CreatorLeave::notShown, "a change the creator never showed is not saved blind");
    now = opened, now.muscle = 0;
    check(menu::creatorLookChanged(opened, now), "Muscle changed");
    now = opened, now.person = 0x2222;
    check(menu::creatorLookChanged(opened, now), "another person");
    now = opened, now.outfit = 0;
    check(menu::creatorLookChanged(opened, now), "another outfit");
    now = opened, now.detail.parts[lk::hipWidth] = 15;
    check(menu::creatorLookChanged(opened, now), "a body part");
    now = opened, now.detail.face[lk::jawWidth] = 0;
    check(menu::creatorLookChanged(opened, now), "the face shape");
    now = opened, lk::applyType(now.detail, lk::athletic);
    check(menu::creatorLookChanged(opened, now), "a body type");
    // A game build without the body rows: the server keeps the saved shape, so the rows can't make a change.
    opened.shape = false;
    now = opened, now.fat = 80;
    now.shape = false;
    check(!menu::creatorLookChanged(opened, now), "body rows off: their values are not a change");
    now.person = 0x3333;
    check(menu::creatorLookChanged(opened, now), "body rows off: the person still is");
}

// Online > Controls (0.2.41): a page key chosen for one row gives the other row the other key, so every choice is a
// valid pair and is used at once (it needed Enter before and was lost on Back).
void keyPairs() {
    using keys::pageKeys;
    const keys::Bindings def{};
    keys::Bindings b = menu::pagePair(def, true, pageKeys[1]);
    check(b.chat == pageKeys[1] && b.players == pageKeys[0] && keys::check(b, 0, nullptr), "chat on PgUp: the list takes Y");
    b = menu::pagePair(b, false, pageKeys[1]);
    check(b.players == pageKeys[1] && b.chat == pageKeys[0] && keys::check(b, 0, nullptr), "the list back on PgUp: chat takes Y");
    b = menu::pagePair(def, true, def.chat);
    check(b == def, "choosing the key a row has keeps the pair");
}

void lookJoin() {
    using menu::AdmissionLook;
    const DWORD pid = GetCurrentProcessId() ^ 0x71000000u;
    menu::RequestPoster poster(pid, 4100);
    menu::RequestPoster::Answer answer;
    std::vector<std::string> sent;
    sixm::Id nextId = 900;
    auto send = [&](const char *command) { sent.emplace_back(command); return ++nextId; };
    client::MenuMailbox client;
    check(client.bind(pid), "the client owns the mappings (the admission is live)");
    AdmissionLook sync;
    larp::MenuCreator look{};

    // The state the game was in: admitted, the client writing MenuCreator, no answer about the look yet.
    for (sixm::Id t = 1000; t <= 3000; t += 250) client.tick(t, send);
    const bool fresh = menu::readCreator(pid, 3000, look);
    check(fresh && look.connection && !look.lookAt && !look.saved, "admitted: MenuCreator is fresh but holds no answer");
    check(sent.empty(), "nothing asked the server's look: the old check (fresh && lookAt) could never run");
    check(!sync.shouldCheck(fresh, look, poster.waiting()), "no comparison without the server's look");
    check(sync.shouldAsk(fresh, look, 3000, true) == false, "never asked over another request's answer");
    check(sync.shouldAsk(fresh, look, 3000, poster.waiting()), "the menu asks the server's look itself");

    // The automatic online.creator.get and the server's answer for a character without a look (online.creator describe()).
    check(poster.post(MenuAction::creatorGet, nullptr, 3000) == menu::RequestPoster::Post::posted, "get posted");
    sync.asked(look.connection, 3000);
    check(!sync.shouldAsk(fresh, look, 3100, poster.waiting()) && !sync.shouldAsk(fresh, look, 3100, false), "asked once");
    client.tick(3040, send);
    check(sent.size() == 1 && sent[0] == R"(ui {"id":3,"method":"online.creator.get"})", "online.creator.get sent");
    Message reply{Kind::result};
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,"ok":true,"result":{"look":{"model":"","model_key":"","body":"","label":"Story character",)"
                 R"("outfit":"","shape":{"fat":0,"muscle":0}},"saved":false,"story":false,"people":323,"male":183,"female":140,)"
                 R"("changed_ms":0}})";
    check(client.reply(reply, 3100), "the reply is the menu's");
    client.tick(3200, send);
    check(menu::readCreator(pid, 3200, look) && look.lookAt == 3100 && !look.saved && !look.model[0] && !look.changedAt &&
              look.people == 323,
          "the menu has the server's look: none saved");
    check(!sync.shouldCheck(true, look, poster.waiting()), "compared only once the poster has taken the answer");
    check(poster.poll(3200, answer) && answer.ok, "answered");
    check(sync.shouldCheck(true, look, poster.waiting()) && !sync.shouldAsk(true, look, 9000, false), "now compared, not asked again");

    // The launcher's file exactly as the 0.2.40 kit wrote it.
    const menu::LookFile file = menu::parseLookFile(
        R"({"schema":"sixm.look.v1","model":"ag_tss_player01_m_00","shape":{"fat":20,"muscle":15},"serial":1797339833425,"source":"launcher"})");
    check(file.valid && file.model == "ag_tss_player01_m_00" && file.hasShape && file.fat == 20 && file.muscle == 15 &&
              file.serial == 1797339833425ull,
          "the launcher's file reads");
    check(menu::lookFileWins(file, look) && !menu::lookFileStale(file, look), "a character without a look gets the launcher's look");
    const larp::CreatorFace *f = larp::creatorFaceById(file.model.c_str());
    check(f != nullptr, "Online C is a person this game knows");
    check(!larp::creatorFaceById("ag_beu_player03_m_00"), "a launcher look of a retired arcade model (0.2.41.1) is not sent");
    sync.checked(look.connection);
    check(!sync.shouldCheck(true, look, false), "once per admission");
    check(poster.post(MenuAction::creatorSet, f->id, 3300, nullptr, int16_t(file.fat), int16_t(file.muscle)) ==
              menu::RequestPoster::Post::posted,
          "the launcher's look posted");
    client.tick(3340, send);
    check(sent.size() == 2 &&
              sent[1] == R"(ui {"id":3,"method":"online.creator.set","params":{"model":"ag_tss_player01_m_00","fat":20,"muscle":15}})",
          "sent with its body");
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,"ok":true,"result":{"look":{"model":"ag_tss_player01_m_00","model_key":")" +
                 [&] { char k[17]; std::snprintf(k, sizeof(k), "%016llX", (unsigned long long)f->key); return std::string(k); }() +
                 R"(","shape":{"fat":20,"muscle":15}},"saved":true,"changed_ms":1797339900000}})";
    check(client.reply(reply, 3400), "the set's reply");
    client.tick(3500, send);
    check(menu::readCreator(pid, 3500, look) && look.saved && look.fat == 20 && look.muscle == 15 && look.modelKey == f->key,
          "the server keeps the launcher's look");
    check(!sync.shouldCheck(true, look, false) && !sync.shouldAsk(true, look, 9000, false),
          "the set's answer (a newer lookAt) is not compared again");

    // Retries: a refused ask (the character not active yet, a server without the creator) leaves lookAt at 0.
    larp::MenuCreator other{};
    other.connection = 0x1234;
    AdmissionLook retry;
    check(retry.shouldAsk(true, other, 100, false), "a new admission asks");
    retry.asked(other.connection, 100);
    check(!retry.shouldAsk(true, other, 100 + AdmissionLook::retryMs - 1, false) && retry.shouldAsk(true, other, 100 + AdmissionLook::retryMs, false),
          "a refused ask is tried again after retryMs");
    for (int i = 1; i < AdmissionLook::maxTries; ++i) retry.asked(other.connection, 100 + i * AdmissionLook::retryMs);
    check(retry.tries() == AdmissionLook::maxTries && !retry.shouldAsk(true, other, 1000000, false), "at most maxTries per admission");
    check(!retry.shouldAsk(false, other, 1000000, false), "a stale record (no admission) asks nothing");
    other.connection = 0x5678;
    check(retry.shouldAsk(true, other, 1000000, false), "the next admission asks again");
    retry.asked(other.connection, 1000000);
    check(retry.tries() == 1, "with its own tries");
    // The player opened Online > Character first: their answer is used, nothing more is asked.
    other.connection = 0x9abc;
    other.lookAt = 50;
    AdmissionLook opened;
    check(!opened.shouldAsk(true, other, 60, false) && opened.shouldCheck(true, other, false), "the player's own answer is compared");
}

// The creator's people: every ambient and gang person the game has (181 men and 139 women), the game's keys, the same list as the server's config and the appearance
// catalogue the server reports models against (rerun tools/creator/gen_creator_catalogue.py when they differ).
// Online > Emotes & Name Tags (online.social): the requests through the client, the name tag toggle for the game module
// and what the game module says it plays.
void social() {
    char out[256];
    larp::MenuRequest r{};
    r.action = MenuAction::emote;
    larp::menuCopyText(r.model, sizeof(r.model), "dance_techno");
    check(larp::menuCommand(r, out, sizeof(out)) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.social.emote","params":{"emote":"dance_techno"}})"),
          "an emote request carries its id");
    for (const char *bad : {"", "Dance", "a\"b", "a b", "x\",\"emote\":\"y"}) {
        larp::menuCopyText(r.model, sizeof(r.model), bad);
        check(!larp::menuCommand(r, out, sizeof(out)), "an emote id outside a-z 0-9 _ - is never sent");
    }
    r.action = MenuAction::emoteStop;
    check(larp::menuCommand(r, out, sizeof(out)) && !std::strcmp(out, R"(ui {"id":3,"method":"online.social.stop"})"), "stop");
    check(!larp::menuActionLocal(MenuAction::emote) && !larp::menuActionLocal(MenuAction::emoteStop), "both go to the server");

    // Through the client: the poster checks the id, the client sends it, the server's refusal comes back as the reason.
    const DWORD pid = GetCurrentProcessId() ^ 0x20000000u;
    menu::RequestPoster poster(pid, 700);
    check(poster.post(MenuAction::emote, "Not Valid", 1000) == menu::RequestPoster::Post::invalid, "a bad id is refused in the menu");
    std::vector<std::string> sent;
    sixm::Id nextId = client::MenuMailbox::replyTimeoutMs;
    auto send = [&](const char *command) { sent.emplace_back(command); return ++nextId; };
    {
        client::MenuMailbox client;
        check(client.bind(pid), "the client owns the mappings");
        client.tick(2000, send);
        check(poster.post(MenuAction::emote, "smoke", 2000) == menu::RequestPoster::Post::posted, "smoke posted");
        client.tick(2040, send);
        check(sent.size() == 1 && sent[0] == R"(ui {"id":3,"method":"online.social.emote","params":{"emote":"smoke"}})", "sent");
        Message reply{Kind::result};
        reply.request = nextId;
        reply.text = R"({"t":"reply","id":3,"ok":false,"code":"moving","message":"moving: stand still to use an emote"})";
        check(client.reply(reply, 2100), "the reply");
        client.tick(2400, send);
        menu::RequestPoster::Answer answer;
        check(poster.poll(2400, answer) && !answer.ok && answer.text.find("stand still") != std::string::npos, "the reason is shown");
        check(poster.post(MenuAction::emoteStop, nullptr, 3000) == menu::RequestPoster::Post::posted, "stop posted");
        client.tick(3040, send);
        check(sent.size() == 2 && sent[1] == R"(ui {"id":3,"method":"online.social.stop"})", "stop sent");
        reply.request = nextId;
        reply.text = R"({"t":"reply","id":3,"ok":true,"result":{"stopped":true}})";
        check(client.reply(reply, 3100), "stop answered");
        client.tick(3400, send);
        check(poster.poll(3400, answer) && answer.ok && answer.text == "Emote stopped", "stopped");
    }

    // The name tag toggle: written only while the game module owns the record; on change at once, else every second.
    const DWORD game = GetCurrentProcessId() ^ 0x10000000u;
    menu::SocialLink link(game);
    check(!link.showTags(false, 1000), "no game module: nothing to write to");
    larp::RecordChannel<larp::SocialPrefs> prefs;
    larp::RecordChannel<larp::SocialStatus> status;
    check(prefs.open(game, true) && status.open(game, true), "the game module owns both records");
    larp::SocialPrefs p{};
    check(link.showTags(false, 1000) && prefs.transfer(p, false) && p.version == 1 && p.pid == game && p.stamp == 1000 && !p.showTags,
          "off reaches the game module");
    check(link.showTags(false, 1500) && prefs.transfer(p, false) && p.stamp == 1000, "unchanged: not rewritten within a second");
    check(link.showTags(true, 1600) && prefs.transfer(p, false) && p.stamp == 1600 && p.showTags, "a change at once");
    larp::SocialStatus st{};
    check(!link.status(2000, st), "no status written yet");
    larp::SocialStatus w{};
    w.pid = game;
    w.stamp = 2000;
    w.state = larp::SocialStatus::playing;
    w.serial = 4;
    std::strcpy(w.emote, "dance");
    check(status.transfer(w, true) && link.status(2500, st) && st.state == larp::SocialStatus::playing && !std::strcmp(st.emote, "dance"),
          "what plays");
    check(!link.status(4001, st), "stale after 2 s");
}

// Every emote the menu offers is one online.social's config.toml has.
void socialConfig(const std::string &root) {
    std::ifstream in(root + "/server/examples/online.social/config.toml");
    std::stringstream text;
    text << in.rdbuf();
    check(!text.str().empty(), "online.social config.toml");
    for (const auto &row : menu::kSocialEmotes) {
        check(larp::socialEmoteIdValid(row.id), "a valid emote id");
        check(text.str().find(std::string("id = \"") + row.id + "\"") != std::string::npos, row.id);
    }
}

void creatorCatalogue(const std::string &root) {
    check(larp::creatorBodyCount('m') == 613 && larp::creatorBodyCount('f') == 405 && larp::creatorFaceCount == 1018,
          "0.2.42: 613 and 405, as many of the game's people as the server's appearance catalogue holds (1,024 models)");
    // 0.2.41.1: the beat-'em-up arcade player models can't run (tools/creator/gen_creator_catalogue.py RETIRED): not offered.
    for (std::uint64_t gone : {0x682F75490EDA43FBull, 0x04394769D3930D70ull, 0xFAAFCB17DB4446FEull})
        check(!larp::creatorFaceByKey(gone), "an arcade player model that can't run is not a creator person");
    {
        std::size_t grouped = 0;
        for (char g : {'p', 'y', 'x', 'm', 'o', 'g', 'l', 'w', 'b', 'n'})
            for (char b : {'m', 'f'}) {
                const std::size_t n = larp::creatorBodyCount(b, g);
                if (!n) continue;  // a group may be all men or all women
                check(n > 0, "every group has people of both bodies");
                grouped += n;
                const larp::CreatorFace *first = larp::creatorFaceOf(b, 0, g);
                check(first && first->group == g && larp::creatorFaceIndex(first->key, g) == 0, "a group's list starts at its first person");
            }
        check(grouped == larp::creatorFaceCount, "every person is in exactly one group");
        check(larp::creatorFaceOf('m', 0)->group == 'p', "the online player models come first");
    }
    std::set<std::uint64_t> keys;
    for (const auto &f : larp::creatorFaces) {
        check(f.key && keys.insert(f.key).second, "every person has its own key");
        check(larp::menuModelValid(f.id) && std::strlen(f.id) < sizeof(larp::MenuCreator::model), "every id can be sent");
        check(std::strlen(f.label) > 0 && std::strlen(f.label) < sizeof(larp::MenuCreator::label), "every person has a name");
        check(larp::creatorFaceByKey(f.key) == &f && larp::creatorFaceById(f.id) == &f, "found by key and id");
        check(larp::creatorFaceOf(f.body, std::size_t(larp::creatorFaceIndex(f.key))) == &f, "its place in its body's list");
    }
    check(!larp::creatorFaceOf('m', 613) && larp::creatorFaceIndex(0x6B13B6B43F959856ull) == -1, "past the end; Lucia is not a creator person");
    auto read = [&](const char *rel) {
        std::ifstream in(root + rel, std::ios::binary);
        check(bool(in), rel);
        std::stringstream t;
        t << in.rdbuf();
        return t.str();
    };
    // server/examples/online.creator/config.toml: [[faces]] id / body / label / model_key, in list order.
    std::istringstream config(read("/server/examples/online.creator/config.toml"));
    std::vector<std::map<std::string, std::string>> rows;
    for (std::string line; std::getline(config, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "[[faces]]") { rows.emplace_back(); continue; }
        const auto eq = line.find(" = \"");
        if (rows.empty() || eq == std::string::npos || line.back() != '"') continue;
        rows.back()[line.substr(0, eq)] = line.substr(eq + 4, line.size() - eq - 5);
    }
    check(rows.size() == larp::creatorFaceCount, "the server offers the same people");
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto &f = larp::creatorFaces[i];
        char key[17];
        std::snprintf(key, sizeof(key), "%016llX", (unsigned long long)f.key);
        check(rows[i]["id"] == f.id && rows[i]["model_key"] == key && rows[i]["label"] == f.label &&
                  rows[i]["body"] == (f.body == 'f' ? "female" : "male"),
              "the server's person matches");
        // Outfits (0.2.40): the server accepts exactly the outfits the game module and the menu offer.
        std::string outfits;
        for (std::size_t o = 0; o < larp::creatorOutfits(f.key); ++o) {
            char h[10];
            std::snprintf(h, sizeof(h), o ? ",%08X" : "%08X", unsigned(larp::creatorOutfitAt(f.key, o)));
            outfits += h;
        }
        check(rows[i]["outfits"] == outfits && !outfits.empty(), "the server's outfits of a person match the game's");
    }
    namespace json = msix::rt::json;
    json::Value doc;
    json::ParseError err;
    check(json::parse(read("/server/data/appearance-catalogue.larp.json"), doc, err) && doc.is_object(), "the appearance catalogue parses");
    const json::Value *models = doc.find("models");
    check(models && models->is_object(), "it has models");
    for (const auto &f : larp::creatorFaces) {
        const json::Value *m = models->find(f.id);
        const json::Value *rt = m ? m->find("runtime") : nullptr;
        const json::Value *k = rt ? rt->find("model_key") : nullptr;
        char key[17];
        std::snprintf(key, sizeof(key), "%016llX", (unsigned long long)f.key);
        check(k && k->is_string() && k->string() == key, "every person is a catalogue model with its key");
    }
    for (const char *gone : {"ag_beu_player01_m_00", "ag_beu_player03_m_00", "ag_beu_player02_f_00"})
        check(models->find(gone) != nullptr, "a retired person stays in the appearance catalogue (its etag is unchanged)");
    // The online preset reports every person (a body the server would refuse never gets the player admitted).
    const std::string preset = read("/server/presets/online/gameplay.toml");
    const std::string hosting = read("/deploy/hosting/gameplay.toml.in");
    for (const auto &f : larp::creatorFaces)
        check(preset.find(std::string("\"") + f.id + "\"") != std::string::npos &&
                  hosting.find(std::string("\"") + f.id + "\"") != std::string::npos,
              "every person is a reportable model of the online preset and the hosting template");
}

// Online > Controls: the menu proposes, the client checks, applies and keeps keys.cfg, and says what is in effect.
// Online > Missions (SixM Online co-op missions): the requests, the parser of the server's answer and the relay into
// MenuMissions for the menu's page.
void missions() {
    char out[256];
    larp::MenuRequest r{};
    r.action = MenuAction::missionsList;
    check(larp::menuCommand(r, out, sizeof(out)) && !std::strcmp(out, R"(ui {"id":3,"method":"online.missions.list"})"), "list");
    r.action = MenuAction::missionReady;
    check(larp::menuCommand(r, out, sizeof(out)) && !std::strcmp(out, R"(ui {"id":3,"method":"online.missions.ready"})"), "ready");
    r.action = MenuAction::missionStart;
    larp::menuCopyText(r.model, sizeof(r.model), "package-sweep");
    check(larp::menuCommand(r, out, sizeof(out)) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.missions.start","params":{"mission_id":"package-sweep"}})"), "start");
    larp::menuCopyText(r.model, sizeof(r.model), "x\",\"y");
    check(!larp::menuCommand(r, out, sizeof(out)), "a mission id that could break the JSON is never sent");
    check(larp::menuMissionsAction(MenuAction::missionStart) && !larp::menuMissionsAction(MenuAction::leaveActivity), "answers");

    const std::string list = R"({"ok":true,"result":{"text":"Package Sweep lobby: 1/4 players.","current":{"id":"package-sweep",)"
        R"("name":"Package Sweep","state":"lobby","players":1,"max_players":4,"ready":0,"you_ready":false},"missions":[)"
        R"({"id":"package-sweep","name":"Package Sweep","description":"Four packages.","min_players":1,"max_players":4,)"
        R"("players":1,"state":"lobby","joined":true,"reward":"$6,000 + 800 RP","note":""},)"
        R"({"id":"Bad Id","name":"Nope"},)"
        R"({"id":"hold-the-docks","name":"Hold the Docks\u0007","min_players":2,"max_players":6,"players":0,"state":"none",)"
        R"("joined":false,"reward":"$7,500 + 1000 RP","note":"cooldown 9:59","extra":1}]}})";
    larp::MenuMissions m{};
    std::string error;
    const bool parsed = larp::menuMissionsFromReply(list, m, error);
    if (!parsed) std::cerr << "menu-missions: " << error << "\n";
    check(parsed && m.count == 2, "two missions; an id the menu can't send back is dropped");
    check(!std::strcmp(m.rows[0].id, "package-sweep") && m.rows[0].state == larp::MenuMission::lobby && m.rows[0].joined &&
              m.rows[0].players == 1 && m.rows[0].maxPlayers == 4 && !std::strcmp(m.rows[0].reward, "$6,000 + 800 RP"), "the first row");
    check(!std::strcmp(m.rows[1].name, "Hold the Docks ") && !std::strcmp(m.rows[1].note, "cooldown 9:59") &&
              m.rows[1].minPlayers == 2 && m.rows[1].state == larp::MenuMission::none, "control characters cleaned");
    check(m.inMission && m.currentState == larp::MenuMission::lobby && m.currentMax == 4 && !m.youReady &&
              !std::strcmp(m.currentName, "Package Sweep") && !std::strcmp(m.text, "Package Sweep lobby: 1/4 players."), "current");
    check(larp::menuMissionsFromReply(R"({"ok":true,"result":{"text":"","missions":[]}})", m, error) && !m.count && !m.inMission,
          "no current run: not in a mission");
    check(!larp::menuMissionsFromReply(R"({"ok":false,"code":"unsupported","message":"SixM Online is not running on this server"})", m, error) &&
              error == "SixM Online is not running on this server", "a refusal says why");
    check(!larp::menuMissionsFromReply(R"({"ok":true,"result":{"missions":{}}})", m, error), "not a list");

    // The relay: menu and client in one process.
    const DWORD pid = GetCurrentProcessId() ^ 0x71000000u;
    menu::RequestPoster poster(pid, 1100);
    menu::RequestPoster::Answer answer;
    std::vector<std::string> sent;
    sixm::Id nextId = 700;
    auto send = [&](const char *command) { sent.emplace_back(command); return ++nextId; };
    client::MenuMailbox client;
    check(client.bind(pid), "the client owns the mappings");
    client.tick(1000, send);
    larp::MenuMissions seen{};
    check(menu::readMissions(pid, 1000, seen) && !seen.listedAt, "nothing known before the first answer");
    check(poster.post(MenuAction::missionStart, "Bad Id", 2000) == menu::RequestPoster::Post::invalid, "an invalid id is refused in the menu");
    check(poster.post(MenuAction::missionStart, "package-sweep", 2000) == menu::RequestPoster::Post::posted, "start posted");
    client.tick(2040, send);
    check(sent.size() == 1 && sent[0] == R"(ui {"id":3,"method":"online.missions.start","params":{"mission_id":"package-sweep"}})", "sent");
    Message reply{Kind::result};
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,)" + list.substr(1);
    check(client.reply(reply, 2100), "the reply is ours");
    client.tick(2400, send);
    check(menu::readMissions(pid, 2400, seen) && seen.listedAt == 2100 && seen.count == 2 && seen.inMission, "the list reaches the menu");
    check(poster.poll(2400, answer) && answer.ok && answer.text == "Package Sweep lobby: 1/4 players.", "the server's sentence");
    check(poster.post(MenuAction::missionReady, nullptr, 3000) == menu::RequestPoster::Post::posted, "ready posted");
    client.tick(3040, send);
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,"ok":false,"code":"invalid_params","message":"invalid: the mission has started"})";
    check(client.reply(reply, 3100), "a refusal is ours");
    client.tick(3400, send);
    check(menu::readMissions(pid, 3400, seen) && seen.listedAt == 2100 && seen.count == 2, "a refused ready keeps the list");
    check(poster.poll(3400, answer) && !answer.ok && answer.text.find("has started") != std::string::npos, "and says why");
}

// Online > Heroes (powers.freeroam): the requests, the parser of the server's answer and the relay into MenuHeroes.
void heroes() {
    char out[192];
    larp::MenuRequest r{};
    r.action = MenuAction::heroesList;
    check(larp::menuCommand(r, out, sizeof(out)) && !std::strcmp(out, R"(ui {"id":3,"method":"powers.freeroam.state"})"), "list");
    r.action = MenuAction::heroChoose;
    larp::menuCopyText(r.model, sizeof(r.model), "drdoom");
    check(larp::menuCommand(r, out, sizeof(out)) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"powers.freeroam.choose","params":{"what":"drdoom"}})"), "choose");
    larp::menuCopyText(r.model, sizeof(r.model), "x\"}");
    check(!larp::menuCommand(r, out, sizeof(out)), "an id that could break the JSON is never sent");

    const std::string list = R"({"ok":true,"result":{"on":true,"look":"sky","text":"Dr Doom, trail: none","heroes":[)"
        R"({"id":"paragon","name":"Paragon","note":"Flight"},{"id":"Bad Id","name":"no"},{"id":"drdoom","name":"Dr\u0007Doom","note":"Bolt","on":true},{"id":"plain"}]}})";
    larp::MenuHeroes h{};
    std::string error;
    check(larp::menuHeroesFromReply(list, h, error) && h.count == 3 && h.on, "three heroes; an id the menu can't send back is dropped");
    check(!h.rows[0].mine && h.rows[1].mine && !std::strcmp(h.rows[1].name, "Dr Doom") && !std::strcmp(h.rows[2].name, "plain"),
          "mine; control characters cleaned; no name: the id");
    check(!larp::menuHeroesFromReply(R"({"ok":false,"code":"no_character","message":"Choose a character first"})", h, error) &&
              error == "Choose a character first" && h.count == 3, "a refusal says why and keeps the list");
    check(!larp::menuHeroesFromReply(R"({"ok":true,"result":{"heroes":{}}})", h, error), "not a list");

    const DWORD pid = GetCurrentProcessId() ^ 0x73000000u;
    menu::RequestPoster poster(pid, 1100);
    menu::RequestPoster::Answer answer;
    std::vector<std::string> sent;
    sixm::Id nextId = 700;
    auto send = [&](const char *command) { sent.emplace_back(command); return ++nextId; };
    client::MenuMailbox client;
    check(client.bind(pid), "the client owns the mappings");
    client.tick(1000, send);
    larp::MenuHeroes seen{};
    check(menu::readHeroes(pid, 1000, seen) && !seen.listedAt, "nothing known before the first answer");
    check(poster.post(MenuAction::heroChoose, "Bad Id", 2000) == menu::RequestPoster::Post::invalid, "an invalid id is refused in the menu");
    check(poster.post(MenuAction::heroChoose, "drdoom", 2000) == menu::RequestPoster::Post::posted, "choice posted");
    client.tick(2040, send);
    check(sent.size() == 1 && sent[0].find(R"("what":"drdoom")") != std::string::npos, "sent");
    Message reply{Kind::result};
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,)" + list.substr(1);
    check(client.reply(reply, 2100), "the reply is ours");
    client.tick(2400, send);
    check(menu::readHeroes(pid, 2400, seen) && seen.listedAt == 2100 && seen.count == 3 && seen.rows[1].mine, "the list reaches the menu");
    check(poster.poll(2400, answer) && answer.ok && answer.text == "Dr Doom, trail: none", "the server's sentence");
    check(!menu::readHeroes(pid, 60000, seen), "an old record is no list");
}

// Online > Races (0.2.43): the requests, the parser of the server's answer, the relay into MenuRaces for the menu's
// pages, and the row's value.
void races() {
    char out[192];
    larp::MenuRequest r{};
    r.action = MenuAction::racesList;
    check(larp::menuCommand(r, out, sizeof(out)) && !std::strcmp(out, R"(ui {"id":3,"method":"online.races.list"})"), "list");
    r.action = MenuAction::raceLeave;
    check(larp::menuCommand(r, out, sizeof(out)) && !std::strcmp(out, R"(ui {"id":3,"method":"online.races.leave"})"), "leave");
    r.action = MenuAction::raceJoin;
    larp::menuCopyText(r.model, sizeof(r.model), "marina-dash");
    check(larp::menuCommand(r, out, sizeof(out)) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.races.join","params":{"race_id":"marina-dash"}})"), "join");
    r.action = MenuAction::raceRoute;
    check(larp::menuCommand(r, out, sizeof(out)) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.races.route","params":{"race_id":"marina-dash"}})"), "route");
    larp::menuCopyText(r.model, sizeof(r.model), "x\",\"y");
    check(!larp::menuCommand(r, out, sizeof(out)), "a race id that could break the JSON is never sent");
    check(larp::menuRacesAction(MenuAction::raceJoin) && larp::menuRacesAction(MenuAction::racesList) &&
              !larp::menuRacesAction(MenuAction::leaveActivity), "answers");

    const std::string list = R"({"ok":true,"result":{"text":"Joined Marina Dash: the race starts with 2 cars",)"
        R"("current":{"id":"marina-dash","name":"Marina Dash","state":"lobby"},"races":[)"
        R"({"id":"marina-dash","name":"Marina Dash","mode":"vehicle","players":1,"min_players":2,"max_players":8,)"
        R"("length_m":2400,"state":"waiting","joined":true,"distance_m":35},)"
        R"({"id":"Bad Id","name":"Nope"},)"
        R"({"id":"north-sprint","name":"North\u0007Sprint","mode":"foot","players":0,"min_players":2,"max_players":8,)"
        R"("length_m":900,"state":"racing","joined":false,"distance_m":1834},)"
        R"({"id":"west","state":"closed"}]}})";
    larp::MenuRaces m{};
    std::string error;
    const bool parsed = larp::menuRacesFromReply(list, m, error);
    if (!parsed) std::cerr << "menu-races: " << error << "\n";
    check(parsed && m.count == 3, "three races; an id the menu can't send back is dropped");
    check(!std::strcmp(m.rows[0].id, "marina-dash") && m.rows[0].state == larp::MenuRace::waiting && m.rows[0].joined &&
              m.rows[0].players == 1 && m.rows[0].minPlayers == 2 && m.rows[0].distanceM == 35 && !m.rows[0].foot &&
              m.rows[0].lengthM == 2400, "the first row");
    check(!std::strcmp(m.rows[1].name, "North Sprint") && m.rows[1].foot && m.rows[1].state == larp::MenuRace::racing,
          "control characters cleaned");
    check(!std::strcmp(m.rows[2].name, "west") && m.rows[2].distanceM == -1 && m.rows[2].state == larp::MenuRace::closed,
          "no name: the id; no distance: unknown");
    check(m.current == larp::MenuRaces::lobby && !std::strcmp(m.currentId, "marina-dash") && !std::strcmp(m.currentName, "Marina Dash") &&
              !std::strcmp(m.text, "Joined Marina Dash: the race starts with 2 cars"), "current");
    char line[64];
    larp::menuRaceSummary(m.rows[0], line, sizeof line);
    check(!std::strcmp(line, "1/2  35 m  Joined"), line);
    larp::menuRaceSummary(m.rows[1], line, sizeof line);
    check(!std::strcmp(line, "0/2  1.8 km  Racing"), line);
    larp::menuRaceSummary(m.rows[2], line, sizeof line);
    check(!std::strcmp(line, "0/0  Closed"), line);
    check(larp::menuRacesFromReply(R"({"ok":true,"result":{"text":"","races":[]}})", m, error) && !m.count &&
              m.current == larp::MenuRaces::notInRace && !m.currentId[0], "no current race: not in a race");
    check(!larp::menuRacesFromReply(R"({"ok":false,"code":"unsupported","message":"SixM Online is not running on this server"})", m, error) &&
              error == "SixM Online is not running on this server", "a refusal says why");
    check(!larp::menuRacesFromReply(R"({"ok":true,"result":{"races":{}}})", m, error), "not a list");

    // The relay: menu and client in one process.
    const DWORD pid = GetCurrentProcessId() ^ 0x73000000u;
    menu::RequestPoster poster(pid, 1200);
    menu::RequestPoster::Answer answer;
    std::vector<std::string> sent;
    sixm::Id nextId = 800;
    auto send = [&](const char *command) { sent.emplace_back(command); return ++nextId; };
    client::MenuMailbox client;
    check(client.bind(pid), "the client owns the mappings");
    client.tick(1000, send);
    larp::MenuRaces seen{};
    check(menu::readRaces(pid, 1000, seen) && !seen.listedAt, "nothing known before the first answer");
    check(poster.post(MenuAction::raceJoin, "Bad Id", 2000) == menu::RequestPoster::Post::invalid, "an invalid id is refused in the menu");
    check(poster.post(MenuAction::raceJoin, "marina-dash", 2000) == menu::RequestPoster::Post::posted, "join posted");
    client.tick(2040, send);
    check(sent.size() == 1 && sent[0] == R"(ui {"id":3,"method":"online.races.join","params":{"race_id":"marina-dash"}})", "sent");
    Message reply{Kind::result};
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,)" + list.substr(1);
    check(client.reply(reply, 2100), "the reply is ours");
    client.tick(2400, send);
    check(menu::readRaces(pid, 2400, seen) && seen.listedAt == 2100 && seen.count == 3 && seen.current == larp::MenuRaces::lobby,
          "the list reaches the menu");
    check(poster.poll(2400, answer) && answer.ok && answer.text == "Joined Marina Dash: the race starts with 2 cars", "the server's sentence");
    check(poster.post(MenuAction::raceLeave, nullptr, 3000) == menu::RequestPoster::Post::posted, "leave posted");
    client.tick(3040, send);
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,"ok":false,"code":"not_found","message":"not-found: you are not in a race"})";
    check(client.reply(reply, 3100), "a refusal is ours");
    client.tick(3400, send);
    check(menu::readRaces(pid, 3400, seen) && seen.listedAt == 2100 && seen.count == 3, "a refused leave keeps the list");
    check(poster.poll(3400, answer) && !answer.ok && answer.text.find("not in a race") != std::string::npos, "and says why");
    check(!menu::readRaces(pid, 9000, seen), "a stale record (the client stopped): nothing");
}

// First Person: the port's own key (F7) switches the view; the menu follows it and says so, never for the game's own.
void firstPersonView() {
    using Say = menu::ViewWatch::Say;
    menu::ViewWatch w;
    check(w.tick(false, 0, false, 1.0) == Say::nothing && !w.first(), "third person");
    check(w.tick(true, 0, false, 2.0) == Say::nothing, "the key alone says nothing: the view has not changed");
    check(w.tick(false, 1, false, 2.3) == Say::on && w.first(), "the view changed right after it: on");
    check(w.tick(false, 1, false, 9.0) == Say::nothing && w.first(), "said once, and the switch shows it");
    check(w.tick(false, -1, false, 9.5) == Say::nothing && w.first(), "an unreadable view changes nothing");
    w.tick(true, 1, false, 10.0);
    check(w.tick(false, 0, false, 10.2) == Say::off && !w.first(), "off");
    check(w.tick(false, 1, false, 30.0) == Say::nothing && !w.first(), "a scope or a scene: not the key's");
    check(w.tick(false, 0, false, 31.0) == Say::nothing, "and its end neither");
    w.tick(true, 0, true, 40.0);
    check(w.tick(false, 1, true, 40.1) == Say::nothing && !w.first(), "the menu's own First Person speaks for itself");
    // F12, F7, F12: the port took over while the menu's was on. The view stays, so the switch shows it and F7 leaves it.
    w.tick(false, 1, true, 45.0);
    check(w.tick(false, 1, false, 45.2) == Say::nothing && w.tick(false, 1, false, 45.7) == Say::stays && w.first(),
          "the view stays after the menu let go: the port's key holds it");
    w.tick(true, 1, false, 47.0);
    check(w.tick(false, 0, false, 47.2) == Say::off && !w.first(), "and that key ends it");
    w.tick(false, 1, true, 50.0);
    check(w.tick(false, 1, false, 55.0) == Say::nothing && w.tick(false, 1, false, 56.0) == Say::nothing && !w.first() &&
              w.tick(false, 0, false, 56.2) == Say::nothing, "without that key nothing holds it");
    w.tick(true, 1, true, 60.0);
    check(w.tick(false, 0, false, 62.0) == Say::nothing && w.tick(false, 1, false, 70.0) == Say::nothing && !w.first(),
          "the key under the menu's view, and the view went back: nothing");
    check(menu::viewOf(0) == 0 && menu::viewOf(1) == 1 && menu::viewOf(0x7FF61200u) == 0 && menu::viewOf(0x7FF61201u) == 1,
          "the native's bool is its low byte");
}

// Online > Server Pages: the client's list reaches the menu, and the page chosen there comes back by its id. Only a page
// of the list opens; the server is never asked.
void serverPages() {
    struct Row { std::string id, title; std::uint32_t key; bool listed = true; };
    const DWORD pid = GetCurrentProcessId() ^ 0x73000000u;
    std::vector<std::string> sent;
    auto send = [&](const char *command) { sent.emplace_back(command); return sixm::Id(1); };
    client::MenuMailbox client;
    check(client.bind(pid), "the client owns the mappings");
    client.tick(1000, send);
    larp::MenuPages seen{};
    check(menu::readPages(pid, 1000, seen) && !seen.count, "a server without pages: an empty list");
    client.pages(std::vector<Row>{{"homes", "Homes", 0}, {"messages", "", 0}, {"builder", "House builder", 0, false}, {"underworld", "Underworld", 0x79}, {"Bad Id", "x", 0}});
    client.tick(1040, send);
    check(menu::readPages(pid, 1040, seen) && seen.count == 3 && !std::strcmp(seen.rows[0].title, "Homes") &&
              !std::strcmp(seen.rows[1].title, "messages") && seen.rows[2].key == 0x79,
          "every page the player can open, by title; an id the menu could not send back and a page that is not listed are left out");
    menu::RequestPoster poster(pid, 900);
    menu::RequestPoster::Answer answer;
    check(poster.post(MenuAction::openPage, "", 2000) == menu::RequestPoster::Post::invalid, "a page id is needed");
    check(poster.post(MenuAction::openPage, "underworld", 2000) == menu::RequestPoster::Post::posted, "open posted");
    client.tick(2040, send);
    check(client.takeLocal() == MenuAction::openPage && client.localPage() == "underworld" && client.takeLocal() == MenuAction::none &&
              sent.empty(), "the client opens that page itself, once");
    client.tick(2400, send);
    check(poster.poll(2400, answer) && answer.ok, "answered");
    client.pages(std::vector<Row>{{"homes", "Homes", 0}});
    check(poster.post(MenuAction::openPage, "underworld", 3000) == menu::RequestPoster::Post::posted, "a page that is gone");
    client.tick(3040, send);
    check(client.takeLocal() == MenuAction::none, "is not opened");
    client.tick(3400, send);
    check(poster.poll(3400, answer) && !answer.ok && answer.text == "This server has no such page", "and says why");
    // Pages that take the input but stay invisible: the last row shows them another way, and the choice is kept.
    using client::PagesWay;
    for (const bool second : {false, true}) {
        client.pages(std::vector<Row>{{"homes", "Homes", 0}, {PagesWay::row, PagesWay::title(second), 0}});
        client.tick(second ? 5000 : 4000, send);
        check(menu::readPages(pid, second ? 5000 : 4000, seen) && seen.count == 2 && !std::strcmp(seen.rows[1].title, PagesWay::title(second)),
              "the row's title fits the menu");
    }
    check(poster.post(MenuAction::openPage, PagesWay::row, 5100) == menu::RequestPoster::Post::posted, "chosen");
    client.tick(5140, send);
    check(client.takeLocal() == MenuAction::openPage && client.localPage() == PagesWay::row, "comes back like a page");
    const auto file = std::filesystem::temp_directory_path() / ("sixm-pages-way-" + std::to_string(GetCurrentProcessId())) / "pages.cfg";
    check(!PagesWay::second(file) && PagesWay::keep(file, true) && PagesWay::second(file) && PagesWay::keep(file, false) && !PagesWay::second(file),
          "no file: the normal way; the choice is kept");
    std::filesystem::remove_all(file.parent_path());
    client::PageReport report;
    check(report.update(false, {1000, 5, 5, 5}).empty() && report.update(true, {2000, 5, 40, 7}).empty() && report.update(true, {3000, 9, 60, 7}).empty(),
          "nothing while a page is open");
    check(report.update(false, {5250, 11, 90, 9}) == "page closed after 3.2 s: 6 pictures from it, 50 frames shown, 2 inputs", "one line when it closes");
    check(report.update(false, {6000, 11, 90, 9}).empty(), "once");
    for (int i = 1; i < client::PageReport::most; ++i) report.update(true, {}), check(!report.update(false, {}).empty(), "the next pages too");
    report.update(true, {});
    check(report.update(false, {}).empty(), "but a log is not filled with them");
    check(!menu::readPages(pid, 20000, seen), "a stale record (the client stopped): nothing");
}

// Online > Respawn at Checkpoint and Leave Race show only in a race; Leave Race and Leave Mission ask twice (0.2.41).
void raceRows() {
    const DWORD pid = GetCurrentProcessId() ^ 0x72000000u;
    PresentationRecord r{};
    r.pid = pid;
    r.session = 9;
    r.stamp = 10000;
    check(!menu::raceState(r, pid, 10000).inRace, "free roam: no race rows");
    r.raceActive = 1;  // online.race.lobby
    auto s = menu::raceState(r, pid, 10000);
    check(s.inRace && !s.racing, "in the lobby: Leave Race, no respawn");
    r.countdown = 2;
    check(!menu::raceState(r, pid, 10000).racing, "the countdown: no respawn yet");
    r.countdown = 0;
    r.raceStart = 9000;  // go
    s = menu::raceState(r, pid, 10000);
    check(s.inRace && s.racing, "racing: both rows");
    r.raceTimeMs = 61000;  // online.race.finished
    s = menu::raceState(r, pid, 10000);
    check(s.inRace && !s.racing, "finished, waiting for the others: Leave Race only");
    r.raceTimeMs = -1;
    check(!menu::raceState(r, pid, 15001).inRace, "a stale record (the client stopped): no race rows");
    check(!menu::raceState(r, pid ^ 1, 10000).inRace, "another game's record: no race rows");
    PresentationRecord off = r;
    off.session = 0;
    check(!menu::raceState(off, pid, 10000).inRace, "no session: no race rows");
    off = r;
    off.version = 1;
    check(!menu::raceState(off, pid, 10000).inRace, "another record version: no race rows");
    check(!menu::readRace(pid, 10000).inRace, "no client: no race rows");
    {  // the client's record, through the real mapping
        larp::RecordChannel<PresentationRecord> owner;
        check(owner.open(pid, true) && owner.transfer(r, true), "the client publishes");
        s = menu::readRace(pid, 10000);
        check(s.inRace && s.racing, "the menu reads the client's race state");
    }

    menu::PressTwice twice;
    check(!twice.press(1000) && twice.armed(1000), "the first press arms");
    check(twice.press(3000) && !twice.armed(3000), "a second press within 4 s confirms");
    check(!twice.press(10000), "the next press arms again");
    check(!twice.press(14001) && twice.armed(14001), "a second press after 4 s only arms again");
    twice.reset();
    check(!twice.armed(14002) && !twice.press(14002), "reset: the next press arms");
}

// Online > Players > a player (online.chat's player actions): the requests, the sessions in the list, the spectate
// state the menu reads, Set Waypoint and Waypoint to Nearest Player from the player blips, and the game module's math.
void playerActions() {
    char out[192];
    larp::MenuRequest r{};
    r.action = MenuAction::playerWaypoint;
    larp::menuCopyText(r.model, sizeof r.model, "42");
    check(larp::menuCommand(r, out, sizeof out) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.players.waypoint","params":{"player":"42"}})"), "a waypoint to a player");
    r.action = MenuAction::playerTeleport;
    check(larp::menuCommand(r, out, sizeof out) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.players.teleport","params":{"player":"42"}})"), "teleport to a player");
    r.action = MenuAction::playerSpectate;
    check(larp::menuCommand(r, out, sizeof out) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.players.spectate","params":{"player":"42"}})"), "spectate a player");
    larp::menuCopyText(r.model, sizeof r.model, "4\"2");
    check(!larp::menuCommand(r, out, sizeof out), "a session is digits only: nothing can break out of the JSON");
    larp::menuCopyText(r.model, sizeof r.model, "123456789012345678901");
    check(!larp::menuCommand(r, out, sizeof out), "at most 20 digits");
    larp::menuCopyText(r.model, sizeof r.model, "42");
    r.action = MenuAction::blockPlayer;
    check(larp::menuCommand(r, out, sizeof out) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.players.block","params":{"player":"42","blocked":true}})"), "Block Teleports on");
    r.action = MenuAction::unblockPlayer;
    check(larp::menuCommand(r, out, sizeof out) &&
              !std::strcmp(out, R"(ui {"id":3,"method":"online.players.block","params":{"player":"42","blocked":false}})"), "and off");
    r.action = MenuAction::nearestWaypoint;
    r.model[0] = 0;
    check(larp::menuCommand(r, out, sizeof out) && !std::strcmp(out, R"(ui {"id":3,"method":"online.players.waypoint"})"),
          "the nearest player: no player named, the server picks");
    r.action = MenuAction::spectateStop;
    check(larp::menuCommand(r, out, sizeof out) && !std::strcmp(out, R"(ui {"id":3,"method":"online.players.spectate_stop"})"),
          "stop spectating");

    // The poster sends a session, and nothing else, for the player actions.
    const DWORD pid = GetCurrentProcessId() ^ 0x61000000u;
    std::vector<std::string> sent;
    sixm::Id nextId = 300;
    auto send = [&](const char *command) { sent.emplace_back(command); return ++nextId; };
    client::MenuMailbox client;
    check(client.bind(pid), "the client owns the mappings");
    client.tick(1000, send);
    menu::RequestPoster poster(pid, 900);
    check(poster.post(MenuAction::playerTeleport, "12a", 1100) == menu::RequestPoster::Post::invalid, "not a session: not posted");
    check(poster.post(MenuAction::playerTeleport, "12", 1100) == menu::RequestPoster::Post::posted, "teleport posted");
    client.tick(1140, send);
    check(sent.size() == 1 && sent.back() == R"(ui {"id":3,"method":"online.players.teleport","params":{"player":"12"}})",
          "the client sends it with the session");
    Message reply{Kind::result};
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,"ok":true,"result":{"text":"Teleporting to Lucia","player":"12","name":"Lucia"}})";
    check(client.reply(reply, 1200), "the answer is ours");
    client.tick(1500, send);
    menu::RequestPoster::Answer answer;
    check(poster.poll(1500, answer) && answer.ok && answer.text == "Teleporting to Lucia", "the server's sentence is the notice");
    check(poster.post(MenuAction::nearestWaypoint, nullptr, 2000) == menu::RequestPoster::Post::posted, "nearest posted");
    client.tick(2040, send);
    check(sent.back() == R"(ui {"id":3,"method":"online.players.waypoint"})", "the nearest player is the server's pick");
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,"ok":false,"code":"not_found","message":"not-found: Nobody else is in your session right now"})";
    check(client.reply(reply, 2100), "a refusal");
    client.tick(2400, send);
    check(poster.poll(2400, answer) && !answer.ok && answer.text == "Nobody else is in your session right now",
          "nobody else: said so, without the code");

    // The list's sessions.
    check(poster.post(MenuAction::listPlayers, nullptr, 3000) == menu::RequestPoster::Post::posted, "players posted");
    client.tick(3040, send);
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,"ok":true,"result":{"server":"S","players":[)"
                 R"({"name":"Jason","voice":"on","me":true,"session":"7"},{"name":"Lucia","voice":"on","session":"12","blocked":true},)"
                 R"({"name":"Cal","voice":"off","session":"1;2"},{"name":"Old","voice":"off"}],"capacity":8}})";
    check(client.reply(reply, 3100), "the list");
    client.tick(3400, send);
    larp::MenuPlayers list{};
    check(menu::readPlayers(pid, 3400, list) && list.count == 4, "read");
    check(!std::strcmp(list.rows[0].session, "7") && !std::strcmp(list.rows[1].session, "12") && !list.rows[2].session[0] &&
              !list.rows[3].session[0],
          "each row's session; one that is not digits, or none (an older server), is no target");
    check(list.rows[1].blocked && !list.rows[0].blocked && !list.rows[2].blocked, "Lucia's teleports are blocked (Teleports blocked)");
    check(poster.poll(3400, answer), "answered");
    check(poster.post(MenuAction::blockPlayer, "1;2", 3500) == menu::RequestPoster::Post::invalid, "block: a session only");
    check(poster.post(MenuAction::unblockPlayer, "12", 3500) == menu::RequestPoster::Post::posted, "unblock posted");
    client.tick(3540, send);
    check(sent.back() == R"(ui {"id":3,"method":"online.players.block","params":{"player":"12","blocked":false}})", "sent");
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":3,"ok":false,"code":"blocked","message":"blocked: Ana doesn't accept teleports from you"})";
    check(client.reply(reply, 3600), "a refusal");
    client.tick(3900, send);
    check(poster.poll(3900, answer) && !answer.ok && answer.text == "Ana doesn't accept teleports from you", "the sentence");

    // Spectate as the menu reads it (the presentation record: the server's word).
    PresentationRecord rec{};
    rec.pid = pid;
    rec.session = 5;
    rec.stamp = 5000;
    check(!menu::spectateState(rec, pid, 5000).active, "not spectating");
    rec.spectateActive = 1;
    rec.spectateSerial = 3;
    larp::menuCopyText(rec.spectateSession, sizeof rec.spectateSession, "12");
    larp::menuCopyText(rec.spectateName, sizeof rec.spectateName, "Lucia");
    auto st = menu::spectateState(rec, pid, 5000);
    check(st.active && st.serial == 3 && st.session == "12" && st.name == "Lucia", "spectating Lucia: Stop Spectating shows");
    check(!menu::spectateState(rec, pid, 10001).active, "a stale record: not spectating");
    check(!menu::spectateState(rec, pid ^ 1, 5000).active, "another game's record");

    // Set Waypoint and the nearest player from online.social's player blips (layer "players", id "p<session>").
    Presentation pres;
    pres.setFlags(PresentationRecord::gameBlips);
    pres.setSession(5);
    check(pres.apply(R"({"t":"event","name":"online.blips","script":true,"data":{"layer":"players","blips":[)"
                     R"({"id":"p12","kind":"player","entity":"12345","x":300,"y":400,"z":10},{"id":"p20","kind":"player","x":30,"y":40,"z":0}]}})", 10),
          "the player blips");
    const PresentationRecord &blips = pres.record();
    const auto *b = menu::playerBlip(blips, "12");
    check(b && b->x == 300 && b->y == 400, "Lucia's blip: her position at any distance");
    check(!menu::playerBlip(blips, "99") && !menu::playerBlip(blips, "1;2"), "no blip: the server is asked instead");
    std::uint32_t row = 0;
    float metres = 0;
    check(menu::nearestPlayerBlip(blips, list, 0, 0, 0, row, metres) && row == 1 && std::fabs(metres - 500.1f) < 0.5f,
          "the nearest listed player with a blip (session 20 is not in the list)");
    list.rows[1].me = 1;
    check(!menu::nearestPlayerBlip(blips, list, 0, 0, 0, row, metres), "never yourself; nobody else with a blip: ask the server");
    check(menu::distanceText(42.4f) == "42 m" && menu::distanceText(1450.f) == "1.4 km", "the distance in the notice");
    const auto revBefore = blips.blipsRevision;
    auto nearby = [](std::uint64_t entity, float &x, float &y, float &z) {
        if (entity != 12345) return false;
        x = 10; y = 5; z = 7;
        return true;
    };
    check(pres.followPlayerBlips(nearby) && blips.blipsRevision != revBefore &&
          menu::playerBlip(blips, "12")->x == 10 && menu::playerBlip(blips, "20")->x == 30,
          "a nearby replica moves its own map marker while legacy markers use server coordinates");
    check(!pres.followPlayerBlips(nearby), "no marker churn while stopped");
    check(pres.apply(R"({"t":"event","name":"online.blips","script":true,"data":{"layer":"players","blips":[]}})", 11)
          && !pres.followPlayerBlips(nearby) && !menu::playerBlip(blips, "12"), "out-of-scope markers cannot return from stale local motion");

    check(pres.apply(R"({"t":"event","name":"online.blips","script":true,"data":{"layer":"players_2","blips":[)"
                     R"({"id":"p41","kind":"player","entity":"777","x":8,"y":9,"z":1}]}})", 12)
          && menu::playerBlip(blips, "41") && menu::playerBlip(blips, "41")->x == 8, "a full server's second layer of players has waypoints too");
    check(pres.apply(R"({"t":"event","name":"online.blips","script":true,"data":{"layer":"players_2","blips":[]}})", 13)
          && !menu::playerBlip(blips, "41"), "and loses them when the layer is emptied");

    // The game module's math (player_actions.hpp): behind the target, the camera looks at them, glides, focus steps.
    const float quarter = 3.14159265f / 2;
    auto close = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
    {
        using G = larp::ArrivalGuard;
        const auto yes = [] { return true; };
        const auto no = [] { return false; };
        G g;
        check(g.step(0, 0, no) == G::Do::nothing, "arrival: nothing before a placement");
        g.begin(3, 1000);
        check(g.step(1000, 3, no) == G::Do::nothing && !g.held(), "arrival: someone who stands is never held");
        check(g.step(1500, -20, yes) == G::Do::nothing, "arrival: a fall off a roof is left alone");
        g.step(6000, 3, no);
        check(!g.active(), "arrival: watched for 5 s");
        g.begin(3, 1000);
        check(g.step(1200, 1, no) == G::Do::nothing, "arrival: a small drop is nothing");
        check(g.step(1900, -4, no) == G::Do::hold && g.held(), "arrival: caught under the map");
        check(g.step(2500, 4, no) == G::Do::nothing && g.step(3000, 4, yes) == G::Do::release && !g.held(), "arrival: let go once the ground is there");
        check(g.step(4000, -9, no) == G::Do::hold && g.step(11999, 4, no) == G::Do::nothing && g.step(12000, 4, no) == G::Do::release,
              "arrival: held 8 s at most");
        check(g.step(12500, -9, no) == G::Do::nothing, "arrival: caught twice at most, never an endless loop");
    }
    larp::ActionPoint spot = larp::teleportSpot(10, 20, 5, 0, false);
    check(close(spot.x, 10) && close(spot.y, 18) && spot.z == 5, "facing +Y: 2 m behind is -Y");
    spot = larp::teleportSpot(10, 20, 5, quarter, true);  // facing -X (the game's 90)
    check(close(spot.x, 17) && close(spot.y, 20), "with a car: 7 m behind someone facing -X is +X");
    spot = larp::teleportSpot(10, 20, 5, 0, true, true);
    check(spot.x == 10 && spot.y == 20 && spot.z == 5, "a script's exact point: that very point, on foot or in a car");
    const larp::ActionPoint eye = larp::spectateEye(0, 0, 0, 0);
    check(close(eye.y, -larp::spectateBack) && close(eye.z, larp::spectateUp), "the camera behind and above");
    const larp::SpectateShot shot = larp::spectateShot(eye, 0, 0, 0);
    check(close(shot.yaw, 0) && shot.pitch < 0, "it looks forward (+Y) and down at them");
    const larp::ActionPoint half = larp::spectateGlide({0, 0, 0}, {10, 0, 0}, 250);
    check(half.x > 6 && half.x < 7, "a glide covers ~63% in 250 ms");
    check(larp::spectateGlide({0, 0, 0}, {10, 0, 0}, 10000).x == half.x, "a long frame never overshoots");
    check(larp::focusDue({}, {}, 0, 0, false), "the first focus at once");
    check(!larp::focusDue({0, 0, 0}, {10, 0, 0}, 1000, 2000, true), "not every frame");
    check(larp::focusDue({0, 0, 0}, {40, 0, 0}, 1000, 2000, true) && larp::focusDue({0, 0, 0}, {0, 0, 0}, 1000, 4000, true),
          "after 30 m or 3 s");
    check(larp::spectateSource(true, true) == larp::SpectateSource::replica &&
              larp::spectateSource(false, true) == larp::SpectateSource::server &&
              larp::spectateSource(false, false) == larp::SpectateSource::none,
          "the replica first, else the server's position");
}

void controllerNavigation() {
    using sixm_menu::controller::Motion;
    Motion m;
    const auto sample = [&](int x, int y, unsigned buttons = 0) { m.update(true, x, y, 0, 0, buttons, false, false); };
    sample(30000, 0);
    check(!m.held && !m.pressed, "pad: no inherited movement when opening");
    sample(13000, 0);
    sample(30000, 0);
    check(!m.held, "pad: rearm requires neutral");
    sample(0, 0);
    sample(15000, -8000);
    check(!m.held, "pad: ignore drift");
    sample(-21000, 26000);
    check(m.held == Motion::up && m.pressed == Motion::up, "pad: diagonal selects only one axis");
    sample(-30000, 12000);
    check(m.held == Motion::up && !m.pressed, "pad: held axis stays stable without repeating a press");
    sample(-32768, 0);
    check(m.pressed == Motion::left, "pad: horizontal adjustment");
    sample(32767, 0);
    check(m.pressed == Motion::right, "pad: direction change");
    sample(32767, 0, Motion::up);
    sample(32767, 0);
    check(!m.held && !m.pressed, "pad: physical D-pad wins until stick neutral");
    sample(0, 0);
    sample(0, -32768);
    check(m.pressed == Motion::down, "pad: downward step");
    m.update(true, 0, 0, 30000, -31000, 0, false, true);
    check(!m.held && m.yaw == 1 && m.pitch == -1 && m.zoom == -1, "pad: orbit and zoom independent of navigation");
    m.update(false, 0, 0, 30000, -31000, 0, false, true);
    check(!m.held && !m.pressed && !m.yaw && !m.pitch && !m.zoom, "pad: clear disconnected, captured or unfocused input");
    m.update(true, 0, 0, 30000, -31000, 0, false, true);
    check(!m.yaw && !m.pitch && !m.zoom, "pad: no stale orbit on reconnect");
    sample(0, 0);
    m.update(true, 0, 0, -32768, 32767, 0, true, false);
    check(m.yaw == -1 && m.pitch == 1 && m.zoom == 1, "pad: opposite camera inputs");
    m.update(true, 0, 0, 0, 0, 0, true, true);
    check(!m.yaw && !m.pitch && !m.zoom, "pad: simultaneous triggers cancel");
}

void keyBindings() {
    const DWORD pid = GetCurrentProcessId() ^ 0x60000000u;
    const auto file = std::filesystem::temp_directory_path() / ("sixm-keys-test-" + std::to_string(GetCurrentProcessId()) + ".cfg");
    std::filesystem::remove(file);
    menu::KeysLink menu(pid);
    keys::KeyStatusRecord status{};
    check(!menu.status(1000, status), "no status before a client binds");
    std::vector<keys::Bindings> applied;
    bool uiAccepts = true;
    auto apply = [&](const keys::Bindings &b, std::string &why) {
        if (!uiAccepts) { why = "Y already opens bank"; return false; }
        applied.push_back(b);
        return true;
    };
    {
        client::KeyBindingsLink link(file);
        check(link.keys() == keys::Bindings{}, "the defaults without keys.cfg");
        check(link.bind(pid), "the client owns both mappings");
        link.tick(1000, 'N', apply);
        check(menu.status(1000, status) && status.keys == keys::Bindings{} && !status.applied, "the menu reads the defaults");
        // 0.2.41.5: Controls lists only the F-keys that open a page here (SixM Online: the HUD's F5, no F6 Online menu).
        check(!status.pageKeys, "no in-game UI yet: no page keys");
        link.setPageKeys(keys::pageKeyBit(VK_F5));
        link.tick(1050, 'N', apply);
        check(menu.status(1050, status) && status.pageKeys == keys::pageKeyBit(VK_F5) && !(status.pageKeys & keys::pageKeyBit(VK_F6)),
              "the page keys reach the menu: F5 listed, F6 not");
        check(keys::pageKeyBit(VK_F1) == 1u && keys::pageKeyBit(VK_F12) == 1u << 11 && !keys::pageKeyBit('Y') && !keys::pageKeyBit(VK_F13),
              "page key bits are F1-F12 only");
        check(menu.propose({0x21, 0x59}, status.applied, 1100), "proposed the swap: chat on PgUp");
        check(link.tick(1200, 'N', apply) && link.keys().chat == 0x21 && applied.size() == 1, "taken and applied");
        check(menu.status(1200, status) && status.keys.chat == 0x21 && status.applied == menu.lastSerial() && !status.refused[0],
              "in effect");
        check(menu.propose({0x59, 0x21}, status.applied, 1300), "proposed the defaults");
        check(!link.tick(1400, 0x59, apply) && link.keys().chat == 0x21, "push to talk's key is refused");
        check(menu.status(1400, status) && std::string(status.refused).find("push-to-talk") != std::string::npos, "and the menu says why");
        // RB + D-pad Down opens a server page only while the F8 menu does not have the controller.
        check(!link.menuOpen(1400), "the F8 menu never said it is open: closed");
        menu.menuOpen(true, 1400);
        check(link.menuOpen(1400) && link.menuOpen(2400) && !link.menuOpen(2401), "open, and forgotten a second after its last word");
        menu.menuOpen(true, 2500);
        check(link.menuOpen(2600), "said again while it stays open");
        check(!link.typing(2600), "no text box");
        check(menu.menuOpen(true, 2605, true) == 1 && link.typing(2605) && link.menuOpen(2605), "a text box of the menu: said at once");
        menu.menuOpen(false, 2610);
        check(!link.typing(2610), "and gone with the menu");
        check(!link.menuOpen(2610), "closed at once");
        keys::MenuOpenRecord other{};
        other.pid = pid + 1, other.stamp = 2610;
        check(!other.open(pid, 2610), "another game's menu does not count");
        uiAccepts = false;
        check(menu.propose({0x59, 0x21}, status.applied, 1500), "proposed the defaults again");
        check(!link.tick(1600, 'N', apply) && link.keys().chat == 0x21, "the UI's refusal keeps the old key");
        check(menu.status(1600, status) && std::string(status.refused) == "Y already opens bank", "with the UI's reason");
        uiAccepts = true;
        keys::KeysRecord old{};
        old.pid = pid;
        old.serial = 1;
        old.keys = {0x59, 0x21};
        larp::RecordChannel<keys::KeysRecord> raw;
        check(raw.open(pid, false) && raw.transfer(old, true), "an old serial written");
        check(!link.tick(1700, 'N', apply) && link.keys().chat == 0x21, "an old serial is ignored");
    }
    client::KeyBindingsLink again(file);
    check(again.keys() == keys::Bindings{0x21, 0x59}, "keys.cfg keeps the binding for the next session");
    std::filesystem::remove(file);
}

// The join switch-off's timing (sixm_menu.cpp combatDefaults) and the rows it adds to the player's own (0.2.42 audit).
void joinOff() {
    menu::JoinSwitchOff j;
    check(!j.due(false, 1000, 0), "nothing while not on a server");
    check(j.due(true, 2000, 0), "runs as the menu finds the server");
    check(!j.due(true, 2200, 0) && j.due(true, 2500, 0), "every half second");
    check(j.due(true, 22000, 0) && !j.due(true, 22600, 0), "for 20 s after joining, then no more");
    // Slow load: Remember Options restored 28 s after the join (5 s in control), past the first window.
    check(j.due(true, 30000, 1), "runs again at once when a restore completes while on the server");
    check(!j.due(true, 30100, 1) && j.due(true, 30500, 1), "every half second after the restore too");
    check(j.due(true, 50000, 1) && !j.due(true, 50600, 1), "for 20 s after the restore");
    check(!j.due(true, 60000, 1), "an unchanged count reopens nothing");
    check(!j.due(false, 61000, 1) && !j.due(false, 62000, 2), "a restore off the server: nothing");
    check(j.due(true, 70000, 2) && !j.due(true, 90600, 2), "joining again opens a new window");
    // A restore before the join: the join's own window covers it.
    menu::JoinSwitchOff early;
    check(!early.due(false, 1000, 1) && early.due(true, 4000, 1) && !early.due(true, 24600, 1), "restored, then joined");

    for (auto [page, row] : {std::pair{"wanted", "Lock Wanted Level"}, {"ammo", "Infinite Ammo"}, {"ammo", "No Reload"},
                             {"gun_modes", "One-Hit Kills"}, {"vehicle_protection", "Indestructible"},
                             {"vehicle_protection", "Auto Repair"}})
        check(menu::joinOffRow(page, row), "a fight-helping row of another page goes off on joining");
    for (auto [page, row] : {std::pair{"ammo", "Refill All Ammo"}, {"gun_modes", "Explosion Sound"},
                             {"vehicle_protection", "Fix Tyres"}, {"weapons", "Infinite Ammo"}, {"vehicle_jump", "Auto Repair"}})
        check(!menu::joinOffRow(page, row), "other rows stay as they are (page and English name must both match)");
}

// The server's menu policy (gameplay.toml [menu], 0.2.43): the "player.menu" event into the client's MenuPolicy record,
// the menu reading it for the live admission, which pages, rows, hotkeys and requests each feature covers, the toast
// and the blocked reports.
void policy() {
    namespace pol = menu::policy;
    // The event, as the server sends it (server/menu_policy.hpp eventData; script false).
    larp::MenuPolicy p{};
    const std::string everyone =
        R"({"t":"event","name":"player.menu","script":false,"data":{"enabled":true,"mode":"everyone","features":{"teleport":false,"god_mode":false,"weapons":true}}})";
    check(client::menuPolicyFromEvent(everyone, p) && p.enabled == 1, "player.menu is read");
    check(!(p.features & (1u << pol::teleport)) && !(p.features & (1u << pol::godMode)) && (p.features & (1u << pol::weapons)) &&
              (p.features & (1u << pol::appearance)), "false features are off; true and unlisted ones stay");
    check(std::string(p.mode) == "everyone", "the mode is kept");
    check(!(p.features & (1u << pol::specialVehicles)), "legacy policies cannot enable flight");
    check(client::menuPolicyFromEvent(R"({"t":"event","name":"player.menu","script":false,"data":{"enabled":true,"features":{"special_vehicles":true}}})", p)
              && (p.features & (1u << pol::specialVehicles)), "an explicit grant enables flight");
    larp::MenuPolicy q{};
    check(!client::menuPolicyFromEvent(R"({"t":"event","name":"player.menu","script":true,"data":{"enabled":false}})", q),
          "a resource's script event cannot set the policy");
    check(!client::menuPolicyFromEvent(R"({"t":"event","name":"player.menu","script":false,"data":{}})", q), "enabled is required");
    check(!client::menuPolicyFromEvent(R"({"t":"event","name":"player.combat","script":false,"data":{"enabled":false}})", q),
          "another event is not the policy");

    // The client's record, read by the menu for the live admission only.
    const DWORD pid = GetCurrentProcessId() ^ 0x50000000u;
    std::vector<std::string> sent;
    sixm::Id nextId = 100;
    auto send = [&](const char *command) { sent.emplace_back(command); return ++nextId; };
    {
        client::MenuMailbox mailbox;
        check(mailbox.bind(pid), "the client owns the mappings");
        mailbox.tick(1000, send);
        larp::MenuPolicy rec{};
        check(menu::readPolicy(pid, 1000, rec) && !pol::fromRecord(rec).known, "before any event: no policy, everything stays");
        check(pol::fromRecord(rec).allows(pol::noclip) && !pol::fromRecord(rec).allows(pol::specialVehicles),
              "unknown policies keep legacy actions only");
        check(mailbox.notice(R"({"t":"event","name":"player.menu","script":false,"data":{"enabled":false,"mode":"off","features":{}}})"),
              "the client takes the event");
        mailbox.tick(1100, send);
        check(menu::readPolicy(pid, 1100, rec), "the menu reads the record");
        pol::State off = pol::fromRecord(rec);
        check(off.known && !off.enabled && !off.allows(pol::weapons), "mode off: no menu, no feature");
        check(!menu::readPolicy(pid, 9000, rec), "a stale record (the client stopped) is no policy");
        check(mailbox.notice(everyone), "a later change");
        mailbox.tick(9100, send);
        check(menu::readPolicy(pid, 9100, rec) && rec.serial == 2, "each event raises the serial");
        const pol::State on = pol::fromRecord(rec);
        check(on.enabled && !on.allows(pol::teleport) && on.allows(pol::weapons) && on != off, "the change reaches the menu");
        // 0.2.48: no mod feature at all: F8 opens the Online page alone.
        pol::State player = on;
        player.features = (1u << pol::playerList) | (1u << pol::appearance) | (1u << pol::pvpProtection);
        check(pol::onlineOnly(player) && !pol::onlineOnly(on) && !pol::onlineOnly(off) && !pol::onlineOnly(pol::State{}),
              "Online alone: only on a server that allows no mod feature; never in single player");
        player.features |= 1u << pol::vehicleSpawn;
        check(!pol::onlineOnly(player), "one allowed mod feature brings the main menu back");
        check(!mailbox.notice(R"({"t":"event","name":"wallet.changed","script":false,"data":{"cash":1}})"), "other notices are ignored");

        // A blocked press, reported to the server (sixm.menu.blocked) on the client's own connection.
        menu::RequestPoster poster(pid, 700);
        check(poster.post(MenuAction::blockedFeature, "noclip", 9200) == menu::RequestPoster::Post::posted, "the report is posted");
        mailbox.tick(9240, send);
        check(!sent.empty() && sent.back() == R"(ui {"id":3,"method":"sixm.menu.blocked","params":{"feature":"noclip"}})",
              "the client sends sixm.menu.blocked {feature}");
        check(poster.post(MenuAction::blockedFeature, "No Clip!", 20000) == menu::RequestPoster::Post::invalid,
              "a feature name that is not plain is refused");
    }

    // What each feature covers in the menu (pages by image id or title, single rows, hotkeys, requests).
    check(pol::pageFeature("teleport") == pol::teleport && pol::pageFeature("saved_locations") == pol::teleport, "Teleport pages");
    check(pol::pageFeature("vehicle_spawner") == pol::vehicleSpawn && pol::pageFeature("vehicle_options") == pol::vehicleTools,
          "the Vehicle Spawner and the Vehicle page");
    check(pol::pageFeature("player_abilities") == pol::godMode && pol::pageFeature("wanted") == pol::neverWanted &&
              pol::pageFeature("heat") == pol::neverWanted, "Health & Abilities, Wanted Level and Heat");
    check(pol::pageFeature("gun_modes") == pol::weapons && pol::pageFeature("player_movement") == pol::noclip &&
              pol::pageFeature("creator_freecam") == pol::freecam, "Weapons, Movement, Creator & Freecam");
    check(pol::pageFeature("sandbox_tornado") == pol::sandbox && pol::pageFeature("Spooner") == pol::sandbox &&
              pol::pageFeature("bodyguards") == pol::sandbox && pol::pageFeature("Visuals") == pol::visuals,
          "the Sandbox's toys, the Spooner (by title), Bodyguards, Visuals");
    check(pol::pageFeature("online") == pol::none && pol::pageFeature("menu_settings") == pol::none &&
              pol::pageFeature("voice") == pol::none && pol::pageFeature("player") == pol::none,
          "Online, Settings, Voice and the Player page itself are never locked whole");
    check(pol::rowFeature("player", "God Mode") == pol::godMode && pol::rowFeature("online", "Character") == pol::appearance &&
              pol::rowFeature("online", "Players") == pol::playerList && pol::rowFeature("players", "Teleport to Player") == pol::teleport &&
              pol::rowFeature("players", "Spectate") == pol::spectate && pol::rowFeature("players", "Block Teleports") == pol::none,
          "single rows: God Mode, Character, Players, Teleport to Player, Spectate (Block Teleports never)");
    check(pol::rowFeature("online", "PvP Protection") == pol::pvpProtection && pol::rowFeature("player", "PvP Protection") == pol::pvpProtection && pol::actionFeature(MenuAction::pvpProtectionOn) == pol::pvpProtection &&
              pol::actionFeature(MenuAction::pvpProtectionOff) == pol::pvpProtection && std::string(pol::label(pol::pvpProtection)) == "PvP Protection",
          "PvP Protection (0.2.43): its row and requests are the pvp_protection feature");
    check(pol::hotkeyFeature(3) == pol::noclip && pol::hotkeyFeature(2) == pol::freecam && pol::hotkeyFeature(5) == pol::teleport &&
              pol::hotkeyFeature(0) == pol::none && pol::hotkeyFeature(11) == pol::none,
          "hotkeys: noclip, Ghost Observer, waypoint teleport; never the menu key or the plugin reload");
    check(pol::actionFeature(MenuAction::spawnVehicle) == pol::vehicleSpawn && pol::actionFeature(MenuAction::heal) == pol::godMode &&
              pol::actionFeature(MenuAction::playerTeleport) == pol::teleport && pol::actionFeature(MenuAction::creatorSet) == pol::appearance &&
              pol::actionFeature(MenuAction::spectateStop) == pol::none && pol::actionFeature(MenuAction::creatorGet) == pol::none,
          "requests: spawn, heal, teleport, creator save are features; stopping spectate and reading the look never");
    for (int f = 0; f < larp::menuFeatureCount; ++f)
        check(std::string(pol::name(f)) == larp::menuFeatureNames[f], "the menu's feature names are the server's");

    // "The menu is turned off on this server": once per admission; blocked presses said once every 2 s per feature.
    pol::OffToast toast;
    check(toast.due(7) && !toast.due(7) && toast.due(8), "the off toast once per admission");
    pol::BlockedSay say;
    check(say.due(pol::noclip, 1000) && !say.due(pol::noclip, 2500) && say.due(pol::teleport, 2500) && say.due(pol::noclip, 3100),
          "a blocked feature is said (and reported) at most once every 2 s");
}

// Leave and Quit Game while the game closes: what the player is told, and the row that stops it.
void quitRow() {
    using namespace sixm::larp::quit;
    const auto state = [](std::uint64_t serial, Phase phase, Hold hold = Hold::none) {
        QuitState s;
        s.serial = serial, s.phase = phase, s.hold = hold;
        return s;
    };
    const auto has = [](const char *text, const char *part) { return text && std::string(text).find(part) != std::string::npos; };
    menu::QuitRow row;
    check(!row.closing() && !row.tick(nullptr, 1000), "nothing asked: nothing said");
    row.asked(3, 1000);
    check(row.closing() && has(row.value(), "closing"), "the row shows that it closes at once");
    auto s = state(3, Phase::closing);
    check(has(row.tick(&s, 1250), "closing") && !row.tick(&s, 1500) && has(row.tick(&s, 9300), "closing"), "said at once, and again while it takes");
    s.hold = Hold::vehicle;
    check(has(row.tick(&s, 9500), "Get out of the vehicle") && !row.tick(&s, 9700) && has(row.value(), "vehicle"), "what the player holds it up with");
    s.hold = Hold::none;
    check(!row.tick(&s, 10000), "no new sentence when it goes on");
    s = state(3, Phase::gaveUp, Hold::cutscene);
    check(has(row.tick(&s, 61000), "stays open") && !row.closing() && !row.tick(&s, 61300), "giving up is said, once");
    row.asked(4, 70000);
    check(!row.tick(&s, 70100) && row.closing(), "the state of the press before is not this one's");
    s = state(5, Phase::cancelled);
    check(has(row.tick(&s, 70400), "stays open") && !row.closing(), "stopped with the same row");
    row.asked(6, 80000);
    check(!row.tick(nullptr, 85000) && has(row.tick(nullptr, 86100), "pause menu") && !row.closing(), "a game module that does not answer");
}

int main(int argc, char **argv) try {
    if (argc < 2) return 2;
    const std::string suite = argv[1];
    if (suite == "wire") wire();
    else if (suite == "relay") relay();
    else if (suite == "voice") voiceLink();
    else if (suite == "online") online();
    else if (suite == "homes") homes();
    else if (suite == "keys") { keyBindings(); keyPairs(); controllerNavigation(); }
    else if (suite == "create") createReports();
    else if (suite == "catalogue" && argc == 3) catalogue(argv[2]);
    else if (suite == "creator") creator();
    else if (suite == "creator-detail") creatorDetail();
    else if (suite == "creator-pieces") creatorPieces();
    else if (suite == "creator-leave") creatorLeave();
    else if (suite == "creator-autosave") creatorAutoSave();
    else if (suite == "look-join") lookJoin();
    else if (suite == "social") social();
    else if (suite == "social-config" && argc == 3) socialConfig(argv[2]);
    else if (suite == "missions") missions();
    else if (suite == "heroes") heroes();
    else if (suite == "race") raceRows();
    else if (suite == "races") races();
    else if (suite == "pages") serverPages();
    else if (suite == "first-person") firstPersonView();
    else if (suite == "quit") quitRow();
    else if (suite == "players") playerActions();
    else if (suite == "join-off") joinOff();
    else if (suite == "policy") policy();
    else if (suite == "creator-catalogue" && argc == 3) creatorCatalogue(argv[2]);
    else return 2;
    std::cout << "passed menu-" << suite << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
