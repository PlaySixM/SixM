#include "client/native_session_page.hpp"
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

void testNativeSessionClient() {
    using namespace sixm;
    using namespace sixm::larp;
    auto require = [](bool pass) { if (!pass) throw std::runtime_error("native session client correlation"); };
    // Separate from the frontend test's current-process mappings.
    const DWORD pid = GetCurrentProcessId() ^ 0x80000000u;
    client::NativeSessionPage client;
    require(client.bind(pid));
    RecordChannel<FrontendPageRequest> requests;
    RecordChannel<FrontendPageSnapshot> snapshots;
    require(requests.open(pid, false) && snapshots.open(pid, false));
    Id issued = 0;
    auto send = [&](const char *cmd) {
        require(!std::strcmp(cmd, R"(ui {"id":1,"method":"online.sessions.current"})"));
        return ++issued;
    };
    FrontendPageSnapshot data{};
    auto read = [&] { require(snapshots.transfer(data, false)); };
    client.tick(1000, send);
    read();
    require(!issued && data.connection && !data.page && data.state == FrontendState::waiting);
    FrontendPageRequest req{1,pid,data.connection,10,1100};
    auto select = [&](Id page, Id now) {
        req.page = page; req.stamp = now;
        require(requests.transfer(req, true));
        client.tick(now, send);
    };
    select(10, 1100);
    require(issued == 1);
    select(0, 1200);
    select(11, 1300);
    Message msg{Kind::result};
    msg.request = 1;
    msg.text = R"({"t":"reply","id":1,"ok":true,"result":{"server":"Private","players":2,"capacity":8,"room":{"mode":"public","players":2}}})";
    client.reply(msg, 1400);
    client.tick(2101, send);
    read();
    require(issued == 2 && data.page == 11 && data.state == FrontendState::waiting && !*data.server);
    msg.request = 2;
    client.reply(msg, 2200);
    client.tick(2200, send);
    read();
    require(data.page == 11 && data.state == FrontendState::ready && data.serverPlayers == 2 &&
            data.capacity == 8 && data.roomPlayers == 2 && !std::strcmp(data.server,"Private"));
    select(11, 3200);
    msg.request = 3;
    msg.text = R"({"t":"reply","id":1,"ok":true,"result":{"server":"Private","players":2,"capacity":8,"room":{"mode":"solo","players":1}}})";
    client.reply(msg, 3210);
    client.tick(3210, send);
    read();
    require(data.page == 11 && data.roomPlayers == 1 && !std::strcmp(data.roomMode,"solo"));
    select(11, 4300);
    msg.request = 4;
    msg.text = R"({"t":"reply","id":7,"ok":true})";
    client.reply(msg, 4310);
    client.tick(4310, send);
    read();
    require(data.state == FrontendState::unavailable && !*data.server && data.roomPlayers == 0);
    client.tick(9400, send);
    read();
    require(!data.page && !*data.server && issued == 4);
}

// Native Online menu actions: the client sends one UI method per serial, for its own live connection only.
void testNativeActionClient() {
    using namespace sixm;
    using namespace sixm::larp;
    auto require = [](bool pass, const char *what) { if (!pass) throw std::runtime_error(what); };
    const DWORD pid = GetCurrentProcessId() ^ 0x40000000u;
    client::NativeSessionPage client;
    require(client.bind(pid), "bind");
    RecordChannel<FrontendPageSnapshot> snapshots;
    RecordChannel<FrontendActionRequest> actions;
    require(snapshots.open(pid, false) && actions.open(pid, false), "mappings");
    std::vector<std::string> sent;
    auto send = [&](const char *cmd) { sent.emplace_back(cmd); return Id(sent.size()); };
    client.tick(1000, send);
    FrontendPageSnapshot data{};
    require(snapshots.transfer(data, false) && data.connection, "heartbeat");
    FrontendActionRequest act{1, pid, data.connection, 5, 1000, FrontendAction::soloSession};
    require(actions.transfer(act, true), "post");
    client.tick(1100, send);
    require(sent.size() == 1 && sent[0] == R"(ui {"id":2,"method":"online.sessions.solo"})", "solo sent");
    client.tick(1200, send);
    require(sent.size() == 1, "one send per serial");
    act.serial = 6; act.connection ^= 1; act.action = FrontendAction::routeHome;
    require(actions.transfer(act, true), "post other connection");
    client.tick(1300, send);
    require(sent.size() == 1, "another connection's action is ignored");
    act.connection ^= 1; act.stamp = 100;
    require(actions.transfer(act, true), "post stale");
    client.tick(9000, send);
    require(sent.size() == 1, "a stale action is ignored");
    act.serial = 7; act.stamp = 9000; act.action = FrontendAction::none;
    require(actions.transfer(act, true), "post none");
    client.tick(9100, send);
    require(sent.size() == 1, "no method, nothing sent");
    act.serial = 8; act.stamp = 9100; act.action = FrontendAction::routeHome;
    require(actions.transfer(act, true), "post home");
    client.tick(9200, send);
    require(sent.size() == 2 && sent[1] == R"(ui {"id":2,"method":"online.home.route"})", "home route sent");
    // Leave Online: no server command; the network loop leaves as for the Online menu's Leave.
    require(!client.leaveRequested(), "not leaving yet");
    act.serial = 9; act.stamp = 9200; act.action = FrontendAction::leaveOnline;
    require(actions.transfer(act, true), "post leave");
    client.tick(9300, send);
    require(client.leaveRequested() && sent.size() == 2, "leave requested, nothing sent");
}
