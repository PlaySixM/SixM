// SixM Online pool: the records, the table maths every game must do alike, the client's commands, the server event
// into PoolState and the client's relay (adapters/larp/pool_records.hpp, client/pool_mailbox.hpp). Headless: no game.
#include "client/pool_mailbox.hpp"
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sixm;
namespace larp = sixm::larp;

namespace {
void check(bool pass, const char *what) {
    if (!pass) throw std::runtime_error(std::string("failed: ") + what);
}
bool approx(double a, double b, double eps = 1e-3) { return std::fabs(a - b) <= eps; }

void records() {
    check(larp::poolBallKeys[0] == 0xF09E41F14FEB602Cull, "ball 0 is the cue ball (prop_am_pool_ball_cue)");
    for (int a = 0; a < larp::poolBalls; ++a)
        for (int b = a + 1; b < larp::poolBalls; ++b) check(larp::poolBallKeys[a] != larp::poolBallKeys[b], "16 distinct ball models");
    check(std::string(larp::poolTableModelId(0x85D0327384C390FCull)) == "prop_am_pool_table_01a", "table model 01a");
    check(std::string(larp::poolTableModelId(0x301C91A7E61709BCull)) == "prop_am_pool_table_03a", "table model 03a");
    check(std::string(larp::poolTableModelId(0x893DD7C3EDEC2753ull)) == "prop_am_pool_table_top_01a", "table model top 01a");
    check(!larp::poolTableModelId(0x1234), "anything else is not a pool table");
    check(larp::poolMatchHash("pool-a-1") != larp::poolMatchHash("pool-a-2") && larp::poolMatchHash("pool-a-1") != 0,
          "match ids hash apart");
    check(larp::poolFresh(1000, 2000) && !larp::poolFresh(1000, 3000) && !larp::poolFresh(0, 10) && !larp::poolFresh(20, 10),
          "a record is fresh within its lease, never from the future");
    const auto packed = larp::poolPack2(1.5f, -2.0f);
    float x, y;
    const std::uint32_t lo = std::uint32_t(packed), hi = std::uint32_t(packed >> 32);
    std::memcpy(&x, &lo, 4);
    std::memcpy(&y, &hi, 4);
    check(x == 1.5f && y == -2.0f, "a Vector2 is x and y in one cell");
}

// A table centred at (100, 200, 10), its length along 30 degrees, 2 m by 1 m: the six pockets in world space.
struct Table {
    float pockets[6][3];
    float ax = std::cos(30.f * 3.14159265f / 180.f), ay = std::sin(30.f * 3.14159265f / 180.f);
    Table() {
        const float local[6][2] = {{-1.f, -0.5f}, {0.f, -0.52f}, {1.f, -0.5f}, {-1.f, 0.5f}, {0.f, 0.52f}, {1.f, 0.5f}};
        for (int i = 0; i < 6; ++i) {
            pockets[i][0] = 100.f + local[i][0] * ax - local[i][1] * ay;
            pockets[i][1] = 200.f + local[i][0] * ay + local[i][1] * ax;
            pockets[i][2] = 9.5f;
        }
    }
};

void frame() {
    Table t;
    // The entity's front along the length: heading 300 (front = (-sin h, cos h) = (cos 30, sin 30)).
    auto f = larp::poolTableFrame(t.pockets, 6, 100.2f, 199.9f, 9.0f, 300.f);
    check(f.fromPockets, "the frame comes from the pockets");
    check(approx(f.cx, 100) && approx(f.cy, 200) && approx(f.z, 9.5), "the centre is the pockets' mean");
    check(approx(f.ax, t.ax) && approx(f.ay, t.ay), "x runs along the table's length");
    check(approx(f.halfLength, 1.0) && approx(f.halfWidth, 0.52), "half length and width from the pockets");
    const larp::PoolBall p{0.4f, -0.2f};
    float wx, wy;
    f.toWorld(p, wx, wy);
    const auto back = f.toTable(wx, wy);
    check(approx(back.x, 0.4) && approx(back.y, -0.2), "table space round trip");
    check(approx(f.toTable(t.pockets[2][0], t.pockets[2][1]).x, 1.0) && approx(f.toTable(t.pockets[2][0], t.pockets[2][1]).y, -0.5),
          "a pocket where it is in table space");
    // The same table seen with the entity turned round: x flips with it (every game uses the same entity, so agrees).
    auto g = larp::poolTableFrame(t.pockets, 6, 100.f, 200.f, 9.f, 120.f);
    check(approx(g.ax, -t.ax) && approx(g.ay, -t.ay), "the sign follows the entity's front");
    // The front across the table: its right decides.
    auto h = larp::poolTableFrame(t.pockets, 6, 100.f, 200.f, 9.f, 30.f);
    check(approx(std::fabs(h.ax), t.ax) && approx(std::fabs(h.ay), t.ay), "still along the length");
    auto h2 = larp::poolTableFrame(t.pockets, 6, 100.f, 200.f, 9.f, 30.f);
    check(h.ax == h2.ax && h.ay == h2.ay, "deterministic");
    // No pockets: the entity.
    auto e = larp::poolTableFrame(nullptr, 0, 5.f, 6.f, 7.f, 90.f);
    check(!e.fromPockets && approx(e.cx, 5) && approx(e.ax, -1) && approx(e.ay, 0), "without pockets the entity's front");
    float bad[6][3] = {};
    check(!larp::poolTableFrame(bad, 6, 0, 0, 0, 0).fromPockets, "six pockets in one place are not a table");
    bad[0][0] = NAN;
    check(!larp::poolTableFrame(bad, 6, 0, 0, 0, 0).fromPockets, "not finite: not a table");
}

void angles() {
    Table t;
    auto f = larp::poolTableFrame(t.pockets, 6, 100.f, 200.f, 9.f, 300.f);
    check(approx(larp::poolWorldHeading(f, 0.f), 300.0, 0.01), "table 0 degrees: along +x");
    check(approx(larp::poolWorldHeading(f, 90.f), 30.0, 0.01), "table 90 degrees: along +y");
    check(approx(larp::poolEngineAngle(f, 0.f, 300.f), 0.0, 0.01), "the engine's angle is relative to the table's rotation");
    check(approx(larp::poolEngineAngle(f, 90.f, 300.f), 90.0, 0.01), "a quarter turn");
    check(approx(larp::poolEngineAngle(f, -90.f, 300.f), 270.0, 0.01), "in [0, 360)");
    const float a = larp::poolEngineAngle(f, 725.f, 300.f);
    check(a >= 0.f && a < 360.f && approx(a, 5.0, 0.01), "whole turns fold away");
}

void pocketed() {
    using larp::poolPocketed;
    check(!poolPocketed(10.02f, 10.0f, {0.5f, 0.2f}, 1.0f, 0.5f), "on the cloth");
    check(poolPocketed(9.9f, 10.0f, {0.5f, 0.2f}, 1.0f, 0.5f), "dropped below the cloth");
    check(poolPocketed(10.0f, 10.0f, {1.3f, 0.0f}, 1.0f, 0.5f), "off the end");
    check(!poolPocketed(10.0f, 10.0f, {1.1f, 0.0f}, 1.0f, 0.5f), "in the jaws is still on");
    check(poolPocketed(NAN, 10.0f, {0, 0}, 1.0f, 0.5f), "no reading: gone");
}

void watch() {
    std::array<larp::PoolBall, larp::poolBalls> at{};
    for (int b = 0; b < larp::poolBalls; ++b) at[b] = {-0.8f + (b % 8) * 0.2f, -0.3f + (b / 8) * 0.3f};
    larp::PoolShotWatch w;
    w.start(at, 0xFFFF, 1000);
    check(!w.sample(at, 0xFFFF, 1016), "not stopped before the cue ball moves");
    at[0].x += 0.05f;
    check(!w.sample(at, 0xFFFF, 1032) && w.cueMoved() && w.firstHit() == -1, "the cue ball rolls");
    at[0].x += 0.05f;
    at[5].y += 0.01f;
    check(!w.sample(at, 0xFFFF, 1048) && w.firstHit() == 5, "ball 5 is hit first");
    at[9].y += 0.02f;
    check(!w.sample(at, 0xFFFF & ~(1u << 3), 1064) && w.firstHit() == 5, "the first stays the first; ball 3 drops");
    check(!w.sample(at, 0xFFFF & ~(1u << 3), 1300), "still for a moment");
    check(!w.sample(at, 0xFFFF & ~(1u << 3), 1600), "not yet 500 ms");
    check(w.sample(at, 0xFFFF & ~(1u << 3), 1850), "stopped after 500 ms without movement");

    larp::PoolShotWatch miss;
    for (int b = 0; b < larp::poolBalls; ++b) at[b] = {-0.8f + (b % 8) * 0.2f, -0.3f + (b / 8) * 0.3f};
    miss.start(at, 0xFFFF, 0);
    check(!miss.sample(at, 0xFFFF, 600) && !miss.sample(at, 0xFFFF, 1200), "nothing moved yet: keep watching");
    check(miss.sample(at, 0xFFFF, 2600), "nothing ever moved: give up and report");
    check(miss.firstHit() == -1 && !miss.cueMoved(), "nothing hit, the cue ball never moved");

    larp::PoolShotWatch drop;
    drop.start(at, 0xFFFF, 0);
    at[0].x += 0.1f;
    (void)drop.sample(at, 0xFFFF, 16);
    (void)drop.sample(at, 0xFFFF & ~(1u << 7), 32);
    check(drop.firstHit() == 7, "a ball that went straight down was hit");
}

void commands() {
    char out[1600];
    larp::PoolRequest r{};
    r.kind = larp::PoolRequest::join;
    r.x = 101.25f; r.y = -3.5f; r.z = 9.75f; r.heading = 271.5f; r.model = 0x301C91A7E61709BCull;
    check(larp::poolCommand(r, out, sizeof(out)) &&
              std::string(out) == R"(ui {"id":4,"method":"online.pool.join","params":{"x":101.250,"y":-3.500,"z":9.750,"heading":271.50,"model":"prop_am_pool_table_03a"}})",
          "join names the table the game found");
    r.model = 0xDEAD;
    check(!larp::poolCommand(r, out, sizeof(out)), "only a pool table model");
    r.model = 0x301C91A7E61709BCull;
    r.x = NAN;
    check(!larp::poolCommand(r, out, sizeof(out)), "no NaN on the wire");
    larp::PoolRequest l{};
    l.kind = larp::PoolRequest::leave;
    check(larp::poolCommand(l, out, sizeof(out)) && std::string(out) == R"(ui {"id":4,"method":"online.pool.leave"})", "leave");
    l.kind = larp::PoolRequest::get;
    check(larp::poolCommand(l, out, sizeof(out)) && std::string(out) == R"(ui {"id":4,"method":"online.pool.get"})", "get");
    larp::PoolRequest s{};
    s.kind = larp::PoolRequest::strike;
    s.shot = 3; s.angle = 123.5f; s.power = 0.75f; s.spin = -0.5f; s.ox = 0.25f; s.oy = 0;
    check(larp::poolCommand(s, out, sizeof(out)) &&
              std::string(out) == R"(ui {"id":4,"method":"online.pool.strike","params":{"serial":3,"angle":123.500,"power":0.7500,"spin":-0.500,"ox":0.250,"oy":0.000}})",
          "strike");
    s.shot = 0;
    check(!larp::poolCommand(s, out, sizeof(out)), "a shot needs its number");
    larp::PoolRequest res{};
    res.kind = larp::PoolRequest::result;
    res.shot = 4;
    res.pocketed = (1u << 3) | (1u << 11);
    res.firstHit = 3;
    for (int b = 0; b < larp::poolBalls; ++b) res.pos[b] = {b * 0.1f, -0.25f};
    check(larp::poolCommand(res, out, sizeof(out)), "result fits");
    const std::string rs = out;
    check(rs.rfind(R"(ui {"id":4,"method":"online.pool.result","params":{"serial":4,"pocketed":[3,11],"first_hit":3,"pos":[0.0000,-0.2500,0.1000,-0.2500,)", 0) == 0,
          "result: pocketed, first ball hit, then 32 numbers");
    check(rs.size() > 20 && rs.substr(rs.size() - 3) == "]}}", "a closed JSON object");
    namespace json = msix::rt::json;
    json::Value v;
    json::ParseError e;
    check(json::parse(rs.substr(3), v, e) && v.find("params")->find("pos")->array().size() == 32, "valid JSON with 32 positions");
    res.firstHit = -2;
    check(larp::poolCommand(res, out, sizeof(out)) && std::string(out).find("first_hit") == std::string::npos, "an unknown first ball is left out");
    res.firstHit = -1;
    check(larp::poolCommand(res, out, sizeof(out)) && std::string(out).find(R"("first_hit":-1)") != std::string::npos, "nothing hit");
    res.pos[7].x = INFINITY;
    check(!larp::poolCommand(res, out, sizeof(out)), "no infinity on the wire");
    larp::PoolRequest wit{};
    wit.kind = larp::PoolRequest::witness;
    wit.shot = 4;
    check(larp::poolCommand(wit, out, sizeof(out)) &&
              std::string(out) == R"(ui {"id":4,"method":"online.pool.witness","params":{"serial":4,"pocketed":[]}})",
          "witness: what this replay potted");
    char tiny[40];
    check(!larp::poolCommand(res, tiny, sizeof(tiny)), "a buffer too small is refused");
}

std::string snapshot(const std::string &state, const std::string &phase, const std::string &extra = "") {
    std::string pos;
    for (int i = 0; i < 32; ++i) pos += (i ? "," : "") + std::to_string(i % 2 ? -0.25 : i * 0.03);
    return R"({"t":"event","script":true,"name":"online.pool.match","data":{"match":"pool-ab-3","state":")" + state +
           R"(","phase":")" + phase +
           R"(","you":2,"shooter":1,"serial":4,"revision":17,"rack":false,"on":65527,"pos":[)" + pos +
           R"(],"table":{"id":"bar","x":100.5,"y":200.25,"z":10,"heading":90,"model":"prop_am_pool_table_01a","key":"85D0327384C390FC"},)" +
           R"("players":[{"name":"Ada","group":"solids","left":5},{"name":"Bo\u0007b","group":"stripes","left":7}],)" +
           R"("turn_ms":42000,"text":"Ada potted 3; Ada shoots again","winner":0,"reason":"")" + extra + "}}";
}

void events() {
    larp::PoolState s{};
    s.connection = 77;
    s.ackSerial = 5;
    check(client::poolStateFromEvent(snapshot("playing", "aiming"), s, 1000), "a match snapshot");
    check(s.match == larp::poolMatchHash("pool-ab-3") && std::string(s.matchId) == "pool-ab-3", "the match");
    check(s.phase == larp::PoolState::aiming && s.you == 2 && s.shooter == 1 && s.serial == 4 && s.revision == 17, "turn facts");
    check(!s.rack && s.on == 65527 && approx(s.pos[1].x, 0.06) && approx(s.pos[1].y, -0.25), "the layout");
    check(approx(s.tableX, 100.5) && approx(s.tableHeading, 90) && s.tableModel == 0x85D0327384C390FCull &&
              std::string(s.tableId) == "bar", "the table");
    check(std::string(s.names[0]) == "Ada" && std::string(s.names[1]) == "Bo b" && s.groups[0] == 1 && s.groups[1] == 2 &&
              s.left[0] == 5, "players, groups (control characters cleaned)");
    check(s.turnEndsAt == 43000, "the clock in this client's time");
    check(s.strikeSerial == 0, "no shot while aiming");
    check(s.connection == 77 && s.ackSerial == 5, "the client's own fields are kept");
    check(client::poolStateFromEvent(snapshot("playing", "rolling",
              R"(,"strike":{"serial":5,"angle":12.5,"power":0.6,"spin":-1,"ox":0.25,"oy":0})"), s, 2000),
          "a shot to play");
    check(s.phase == larp::PoolState::rolling && s.strikeSerial == 5 && approx(s.angle, 12.5) && approx(s.power, 0.6) &&
              approx(s.spin, -1) && approx(s.ox, 0.25) && s.turnEndsAt == 0, "the shot's values");
    std::string ended = snapshot("ended", "");
    ended.replace(ended.find(R"("winner":0)"), 10, R"("winner":1)");
    check(client::poolStateFromEvent(ended, s, 3000) && s.phase == larp::PoolState::ended && s.winner == 1 && s.strikeSerial == 0,
          "ended, with the winner");
    const auto before = s;
    check(!client::poolStateFromEvent(R"({"t":"event","script":true,"name":"online.race.lobby","data":{}})", s, 0), "other events");
    check(!client::poolStateFromEvent(R"({"t":"event","script":false,"name":"online.pool.match","data":{"match":"x"}})", s, 0),
          "only script events");
    std::string wrongKey = snapshot("playing", "aiming");
    wrongKey.replace(wrongKey.find("85D0327384C390FC"), 16, "0000000000001234");
    check(!client::poolStateFromEvent(wrongKey, s, 0), "only the game's pool tables");
    std::string shortPos = snapshot("playing", "aiming");
    shortPos.replace(shortPos.find("[0.000000,"), 10, "[");
    check(!client::poolStateFromEvent(shortPos, s, 0), "a layout needs 32 numbers");
    check(std::memcmp(&before, &s, sizeof(s)) == 0, "a refused event changes nothing");
    std::string rack = R"({"t":"event","script":true,"name":"online.pool.match","data":{"match":"pool-ab-3","state":"playing","phase":"aiming","rack":true,"on":65535,"table":{"x":1,"y":2,"z":3,"key":"85D0327384C390FC"},"revision":2}})";
    check(client::poolStateFromEvent(rack, s, 0) && s.rack == 1 && s.on == 0xFFFF, "the rack needs no positions");
    s.ackSerial = 9;
    check(client::poolStateFromEvent(R"({"t":"event","script":true,"name":"online.pool.match","data":{"match":"pool-ab-3","state":"none","revision":0}})", s, 0),
          "none");
    check(s.match == 0 && s.phase == larp::PoolState::none && s.connection == 77 && s.ackSerial == 9, "cleared, the client's fields kept");
}

void relay() {
    const DWORD pid = GetCurrentProcessId() ^ 0x20000000u;
    std::vector<std::string> sent;
    sixm::Id nextId = 1000;
    auto send = [&](const char *command) { sent.emplace_back(command); return ++nextId; };
    client::PoolMailbox box;
    check(box.bind(pid), "the client owns the pool mappings");
    box.tick(2000, send);
    larp::PoolState st{};
    {
        larp::RecordChannel<larp::PoolState> ch;
        check(ch.open(pid, false) && ch.transfer(st, false) && st.pid == pid && st.connection && st.stamp == 2000,
              "the game reads a fresh state with the connection");
    }
    check(box.notice(snapshot("playing", "aiming"), 2010) && box.state().you == 2, "the server's match");
    check(!box.notice(R"({"t":"event","script":true,"name":"online.notify","data":{"text":"x"}})", 2010), "not ours");
    auto request = [&](larp::PoolRequest r, sixm::Id stamp, std::uint64_t serial, std::uint64_t connection) {
        r.version = 1; r.pid = pid; r.connection = connection; r.serial = serial; r.stamp = stamp;
        larp::RecordChannel<larp::PoolRequest> ch;
        check(ch.open(pid, false) && ch.transfer(r, true), "the game writes a request");
    };
    larp::PoolRequest strike{};
    strike.kind = larp::PoolRequest::strike;
    strike.shot = 5; strike.angle = 10; strike.power = 0.5f;
    request(strike, 2050, 1, st.connection ^ 1);
    box.tick(2060, send);
    check(sent.empty(), "another connection's request is ignored");
    request(strike, 100, 2, st.connection);
    box.tick(6000, send);
    check(sent.empty(), "a stale request is ignored");
    request(strike, 6050, 3, st.connection);
    box.tick(6060, send);
    check(sent.size() == 1 && sent[0].find("online.pool.strike") != std::string::npos, "the strike is sent");
    box.tick(6100, send);
    check(sent.size() == 1, "once per serial");
    check(box.state().ackSerial == 3 && box.state().ackState == larp::PoolState::sent, "sent, waiting for the server");
    request(strike, 6150, 4, st.connection);
    box.tick(6160, send);
    check(sent.size() == 1 && box.state().ackSerial == 4 && box.state().ackState == larp::PoolState::refused,
          "one request at a time");
    Message reply{Kind::result};
    reply.request = 1;
    check(!box.reply(reply, 6200), "a reply to another request is not ours");
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":4,"ok":false,"code":"not_your_turn","message":"not-your-turn: it is Ada's shot"})";
    check(box.reply(reply, 6200), "the pending request's reply");
    check(box.state().ackSerial == 3 && box.state().ackState == larp::PoolState::refused &&
              std::string(box.state().ackText) == "not-your-turn: it is Ada's shot", "the server's no reaches the game");
    larp::PoolRequest leave{};
    leave.kind = larp::PoolRequest::leave;
    request(leave, 7000, 5, st.connection);
    box.tick(7010, send);
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":4,"ok":true,"result":{"left":true}})";
    check(box.reply(reply, 7050) && box.state().ackState == larp::PoolState::done, "done");
    larp::PoolRequest bad{};
    bad.kind = 99;
    request(bad, 8000, 6, st.connection);
    box.tick(8010, send);
    check(box.state().ackSerial == 6 && box.state().ackState == larp::PoolState::refused, "an unknown request is refused");
    request(strike, 9000, 7, st.connection);
    box.tick(9010, send);
    box.tick(14100, send);
    check(box.state().ackSerial == 7 && box.state().ackState == larp::PoolState::failed, "no answer in 5 s fails");
}

std::string nearEvent(const std::string &data) {
    return R"({"t":"event","script":true,"name":"online.pool.near","data":)" + data + "}";
}

// online.pool.near (2026-12-16, nm2_1: the prompt now comes from the server's table, not the game's lookup).
void nearby() {
    larp::PoolNear n{};
    const std::string table =
        R"("table":{"id":"nm2_1","x":-276.71,"y":894.2,"z":21.82,"heading":280,"model":"prop_am_pool_table_03a","key":"301C91A7E61709BC"})";
    check(client::poolNearFromEvent(nearEvent("{" + table + R"x(,"name":"Pool table (nm2)","state":"free"})x"), n, 1000), "a table near");
    check(n.state == larp::PoolNear::free && std::string(n.id) == "nm2_1" && std::string(n.name) == "Pool table (nm2)" &&
              n.model == 0x301C91A7E61709BCull && approx(n.x, -276.71) && approx(n.y, 894.2) && approx(n.z, 21.82) &&
              approx(n.heading, 280) && n.autoAt == 0 && n.revision == 1, "its place, model and state");
    check(client::poolNearFromEvent(nearEvent("{" + table + R"(,"state":"waiting","waiting":"Ada\u0007","auto":{"in_ms":9500,"with":"Ada","table":"nm2_1"}})"), n, 2000),
          "someone waits, a countdown");
    check(n.state == larp::PoolNear::waiting && std::string(n.waiter) == "Ada " && n.autoAt == 11500 &&
              std::string(n.autoWith) == "Ada" && n.revision == 2, "who waits; the countdown in this client's time");
    check(client::poolNearFromEvent(nearEvent("{" + table + R"(,"state":"playing"})"), n, 3000) &&
              n.state == larp::PoolNear::playing && n.autoAt == 0, "a game on, no countdown");
    check(client::poolNearFromEvent(nearEvent("{}"), n, 4000) && n.state == larp::PoolNear::none && !n.id[0], "nothing near");
    std::string wrong = "{" + table + R"(,"state":"free"})";
    wrong.replace(wrong.find("301C91A7E61709BC"), 16, "0000000000001234");
    check(client::poolNearFromEvent(nearEvent(wrong), n, 5000) && n.state == larp::PoolNear::none, "only the game's pool tables");
    check(client::poolNearFromEvent(nearEvent(R"({"auto":{"in_ms":0,"with":"Bo"}})"), n, 6000) && n.state == larp::PoolNear::none &&
              n.autoAt == 6001, "a countdown at its end, away from the prompt");
    const auto before = n;
    check(!client::poolNearFromEvent(R"({"t":"event","script":true,"name":"online.pool.match","data":{}})", n, 0), "not this event");
    check(!client::poolNearFromEvent(R"({"t":"event","script":false,"name":"online.pool.near","data":{}})", n, 0), "only script events");
    check(std::memcmp(&before, &n, sizeof n) == 0, "a refused event changes nothing");

    // A match event never touches the table near; clearing the match keeps it.
    larp::PoolState s{};
    check(client::poolNearFromEvent(nearEvent("{" + table + R"(,"state":"free"})"), s.nearby, 100), "near");
    check(client::poolStateFromEvent(snapshot("playing", "aiming"), s, 200) && std::string(s.nearby.id) == "nm2_1", "a match keeps it");
    check(client::poolStateFromEvent(R"({"t":"event","script":true,"name":"online.pool.match","data":{"match":"pool-ab-3","state":"none"}})", s, 300) &&
              s.match == 0 && std::string(s.nearby.id) == "nm2_1", "and so does the match's end");

    // Through the client's relay.
    const DWORD pid = GetCurrentProcessId() ^ 0x10000000u;
    client::PoolMailbox box;
    check(box.bind(pid), "the client owns the pool mappings");
    check(box.notice(nearEvent("{" + table + R"(,"state":"free"})"), 500) && box.state().nearby.state == larp::PoolNear::free, "relayed");
    std::string named = snapshot("playing", "aiming");
    named.replace(named.find("Ada potted 3"), 12, "online.pool.near");
    check(box.notice(named, 600) && box.state().match && box.state().nearby.state == larp::PoolNear::free,
          "a match whose text names the near event is still a match");
    box.tick(700, [](const char *) { return sixm::Id{}; });
    larp::PoolState st{};
    larp::RecordChannel<larp::PoolState> ch;
    check(ch.open(pid, false) && ch.transfer(st, false) && std::string(st.nearby.id) == "nm2_1", "the game reads it");
}

void prompt() {
    larp::PoolNear n{};
    char line[64], count[64];
    check(!larp::poolPromptText(n, 0, line, sizeof line, count, sizeof count) && !line[0] && !count[0], "no table: nothing");
    n.state = larp::PoolNear::free;
    check(larp::poolPromptText(n, 0, line, sizeof line, count, sizeof count) && std::string(line) == "Pool: play" && !count[0],
          "free: play");
    n.state = larp::PoolNear::waiting;
    std::snprintf(n.waiter, sizeof n.waiter, "Ada");
    check(larp::poolPromptText(n, 0, line, sizeof line, count, sizeof count) && std::string(line) == "Pool: play Ada", "play Ada");
    n.state = larp::PoolNear::playing;
    check(!larp::poolPromptText(n, 0, line, sizeof line, count, sizeof count) && std::string(line) == "Pool: a game is on",
          "a game on: shown, E does nothing");
    n.state = larp::PoolNear::yours;
    check(!larp::poolPromptText(n, 0, line, sizeof line, count, sizeof count) && !line[0], "yours: the match box shows instead");
    n.state = larp::PoolNear::free;
    n.autoAt = 10000;
    std::snprintf(n.autoWith, sizeof n.autoWith, "Bo");
    check(larp::poolPromptText(n, 1500, line, sizeof line, count, sizeof count) && std::string(line) == "Pool: play now" &&
              std::string(count) == "Pool with Bo in 9 s", "a countdown: E plays now");
    check(larp::poolPromptText(n, 9999, line, sizeof line, count, sizeof count) && std::string(count) == "Pool with Bo in 1 s", "last second");
    check(larp::poolPromptText(n, 10000, line, sizeof line, count, sizeof count) && std::string(count) == "Pool with Bo: starting",
          "starting");
    check(larp::poolPromptRadius < 4.0f && larp::poolPromptRadius > 2.0f,
          "inside the server's join radius, and past a pool hall's inside point (2 m) a step back shows its door");
    // The owner beside ds_4 behind the hall's glass (2026-12-16): 2.8 m from the table, out of the table's prompt, inside
    // the hall door's "Enter Pool hall" ring; ds_4's and ds_5's inside points are that table's hall, the street door not.
    check(std::hypot(2.55, 1.26) > larp::poolPromptRadius && std::hypot(2.55, 1.26) < larp::poolHallNearRadius &&
              larp::poolHallNearHeight >= larp::poolPromptHeight, "behind the glass: no table prompt, the hall's way in");
    check(larp::poolHallOfTable(-621.10, -797.71, 34.41, -623.05, -798.14, 33.41), "ds_4's inside point: its hall");
    check(larp::poolHallOfTable(-617.23, -795.86, 34.41, -623.05, -798.14, 33.41), "ds_5's (6.3 m on): the same hall");
    check(!larp::poolHallOfTable(-598.66, -794.25, 3.10, -623.05, -798.14, 33.41) &&
              !larp::poolHallOfTable(-1084.31, -1364.25, 3.6, -623.05, -798.14, 33.41), "a street door or another hall: not");

    check(approx(larp::poolPowerMeter(0), 0.05) && approx(larp::poolPowerMeter(1600), 1.0) && approx(larp::poolPowerMeter(800), 0.525) &&
              approx(larp::poolPowerMeter(3200), 0.05) && approx(larp::poolPowerMeter(2400), 0.525), "power: up in 1.6 s, back down");
    check(approx(larp::poolAimStep(0, 1, false, 100), 7.0) && approx(larp::poolAimStep(0, -1, true, 1000), -0.8),
          "70 degrees a second, 8 with Shift, a long frame counts 0.1 s");
    check(approx(larp::poolAimStep(178, 1, false, 100), -175.0) && approx(larp::poolAimStep(-179, -1, false, 50), 177.5),
          "the aim wraps within -180..180 as the F8 page's");

    larp::PoolRequest r{};
    r.kind = larp::PoolRequest::decline;
    char out[256];
    check(larp::poolCommand(r, out, sizeof out) && std::string(out) == R"(ui {"id":4,"method":"online.pool.decline"})", "Not Now");
}
}  // namespace

int main(int argc, char **argv) try {
    if (argc < 2) return 2;
    const std::string suite = argv[1];
    if (suite == "records") records();
    else if (suite == "frame") frame();
    else if (suite == "angles") angles();
    else if (suite == "pocketed") pocketed();
    else if (suite == "watch") watch();
    else if (suite == "commands") commands();
    else if (suite == "events") events();
    else if (suite == "relay") relay();
    else if (suite == "near") nearby();
    else if (suite == "prompt") prompt();
    else return 2;
    std::cout << "passed pool-" << suite << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
