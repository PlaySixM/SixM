// SixM Online minigolf on the client side: the server's online.minigolf.* events into GolfView, the putt report into
// the online.minigolf.shot command, the client's relay over the real Local\ records, the putt's game-free parts and the
// F8 menu's minigolf requests. golf-tests <suite>
#include "adapters/larp/golf_putt.hpp"
#include "client/golf_link.hpp"
#include "client/menu_mailbox.hpp"
#include <msix/runtime/sdk/json.hpp>

#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace sixm;

void check(bool pass, const char *what) {
    if (!pass) throw std::runtime_error(std::string("failed: ") + what);
}
std::string event(const char *name, const char *data) {
    return std::string(R"({"t":"event","script":true,"name":")") + name + R"(","data":)" + data + "}";
}
bool approx(float a, float b) { return std::fabs(a - b) < 1e-3f; }

void events() {
    larp::GolfView v{};
    check(!client::golfApply(v, event("online.race.lobby", "{}"), 10), "other events are not ours");
    check(!client::golfApply(v, R"({"t":"event","script":false,"name":"online.minigolf.turn","data":{}})", 10), "only script events");
    check(client::golfApply(v, event("online.minigolf.lobby", R"({"course_id":"kinggator","name":"King Gator","players":1,"max_players":4,"starts_in_ms":30000,"names":["A"]})"), 1000),
          "lobby");
    check(v.lobby == 1 && !v.active && v.lobbyPlayers == 1 && v.lobbyMax == 4 && v.lobbyEndsAt == 31000 && !std::strcmp(v.course, "King Gator"),
          "lobby fields");
    check(!client::golfApply(v, event("online.minigolf.hole", R"({"hole":1,"holes":9,"par":2,"tee":{"x":1,"y":2},"cup":{"x":1,"y":2,"z":3}})"), 1),
          "a hole without a full tee is refused");
    check(client::golfApply(v, event("online.minigolf.hole", R"({"game_id":"g","name":"King Gator","hole":2,"holes":9,"par":3,"tee":{"x":1,"y":2,"z":3,"heading":90},"cup":{"x":4,"y":5,"z":6}})"), 2000),
          "hole");
    check(!v.lobby && v.active && v.hole == 2 && v.holes == 9 && v.par == 3 && approx(v.tee.y, 2) && approx(v.cup.z, 6) && approx(v.teeHeading, 90),
          "hole fields");
    check(client::golfApply(v, event("online.minigolf.turn", R"({"turn":7,"hole":2,"shooter":"Bea\u0007","you":true,"stroke":2,"ball":{"x":1.5,"y":2,"z":3},"deadline_ms":45000,"balls":[{"name":"Bea","x":1.5,"y":2,"z":3,"you":true},{"name":"Al","x":9,"y":9,"z":3},{"bad":1}]})"), 3000),
          "turn");
    check(v.turn == 7 && v.myTurn && v.stroke == 2 && approx(v.ball.x, 1.5f) && v.deadlineAt == 48000 && !std::strcmp(v.shooter, "Bea "),
          "turn fields (control characters cleaned)");
    check(v.ballCount == 2 && v.balls[0].you && !std::strcmp(v.balls[1].name, "Al"), "resting balls; a malformed one is skipped");
    check(client::golfApply(v, event("online.minigolf.shot", R"({"turn":7,"shooter":"Bea","you":true,"stroke":2,"strokes":2,"path":[[1.5,2,3],[2,2,3],{"x":3,"y":2,"z":3},[1,2],["a",1,2]],"rest":{"x":3,"y":2,"z":3},"holed":false,"penalty":0,"reason":"ok"})"), 4000),
          "shot");
    check(v.shotSerial == 1 && v.shotYou && !v.shotHoled && v.shotPathCount == 3 && approx(v.shotPath[2].x, 3) && !std::strcmp(v.shotReason, "ok") &&
              v.shotStrokes == 2,
          "shot fields; malformed points skipped");
    check(!v.myTurn && v.turn == 0, "the shot ends the turn");
    std::string longPath = R"({"turn":8,"rest":{"x":0,"y":0,"z":0},"path":[)";
    for (int i = 0; i < 40; ++i) longPath += (i ? ",[" : "[") + std::to_string(i) + ",0,0]";
    longPath += "]}";
    check(client::golfApply(v, event("online.minigolf.shot", longPath.c_str()), 5000) && v.shotPathCount == larp::GolfView::maxPath &&
              v.shotSerial == 2,
          "a long path is cut to the record");
    check(client::golfApply(v, event("online.minigolf.scorecard", R"({"final":true,"par":[2,3],"rows":[{"name":"Al","strokes":[2,3],"total":5,"position":1,"cash":600,"rp":150,"you":false},{"name":"Bea","strokes":[3,4],"total":7,"position":2,"cash":0,"you":true}]})"), 6000),
          "scorecard");
    check(v.cardFinal && v.rowCount == 2 && v.par_[1] == 3 && v.rows[0].position == 1 && v.rows[0].cash == 600 && v.rows[1].you &&
              v.rows[1].strokes[1] == 4 && v.rows[1].rp == -1,
          "scorecard fields (a missing rp is -1)");
    check(client::golfApply(v, event("online.minigolf.ended", R"({"game_id":"g","reason":"finished"})"), 7000) && !v.active && !v.lobby &&
              v.endedAt == 7000 && !std::strcmp(v.endReason, "finished"),
          "ended");
    check(client::golfApply(v, event("online.minigolf.lobby", R"({"name":"Next","players":2,"max_players":4})"), 8000) && v.rowCount == 0 &&
              v.shotSerial == 2 && !v.endedAt,
          "a new lobby clears the last game, shot serials keep growing");
}

void command() {
    larp::GolfShotReport r{};
    r.turn = 12;
    r.holed = 1;
    r.durationMs = 1500;
    r.count = 2;
    r.path[0] = {1.f, 2.f, 3.f};
    r.path[1] = {1.5f, 2.25f, 3.f};
    char out[1400];
    check(larp::golfShotCommand(r, out, sizeof(out)), "command");
    check(!std::strcmp(out, R"(ui {"id":3,"method":"online.minigolf.shot","params":{"turn":12,"holed":true,"duration_ms":1500,"path":[[1.000,2.000,3.000],[1.500,2.250,3.000]]}})"),
          "the exact command");
    namespace json = msix::rt::json;
    json::Value v;
    json::ParseError e;
    r.count = larp::GolfView::maxPath;
    for (std::uint32_t i = 0; i < r.count; ++i) r.path[i] = {-3886.123f + float(i), 698.75f, 5.25f};
    check(larp::golfShotCommand(r, out, sizeof(out)) && json::parse(std::string_view(out + 3), v, e), "a full path fits and is JSON");
    r.count = 1;
    check(!larp::golfShotCommand(r, out, sizeof(out)), "one point is not a putt");
    r.count = 2;
    r.path[1].x = NAN;
    check(!larp::golfShotCommand(r, out, sizeof(out)), "no NaN");
    r.path[1].x = 1;
    r.turn = 0;
    check(!larp::golfShotCommand(r, out, sizeof(out)), "no turn, no command");
    r.turn = 1;
    check(!larp::golfShotCommand(r, out, 40), "too small a buffer fails, never truncates");
    std::vector<larp::GolfPoint> many(100);
    for (std::size_t i = 0; i < many.size(); ++i) many[i] = {float(i), 0, 0};
    std::array<larp::GolfPoint, larp::GolfView::maxPath> thin{};
    check(larp::golfThin(many, many.size(), thin) == larp::GolfView::maxPath && thin[0].x == 0 && thin[23].x == 99,
          "thinning keeps the first and the rest point");
}

void relay() {
    const DWORD pid = GetCurrentProcessId();
    client::GolfLink link;
    check(link.bind(pid), "bind");
    std::vector<std::string> sent;
    auto send = [&](const char *c) { sent.emplace_back(c); return Id(900 + sent.size()); };
    const Id t0 = GetTickCount64();
    link.notice(event("online.minigolf.turn", R"({"turn":3,"you":true,"stroke":1,"ball":{"x":1,"y":2,"z":3},"shooter":"Me"})"), t0);
    link.tick(t0, send);
    larp::RecordChannel<larp::GolfView> view;
    larp::GolfView seen{};
    check(view.open(pid, false) && view.transfer(seen, false) && seen.turn == 3 && seen.myTurn && seen.connection != 0 && seen.stamp == t0,
          "the game module reads the view");
    larp::RecordChannel<larp::GolfShotReport> shots;
    check(shots.open(pid, false), "the game module opens the report");
    larp::GolfShotReport r{};
    r.pid = pid;
    r.connection = seen.connection;
    r.serial = 1;
    r.stamp = GetTickCount64();
    r.turn = 3;
    r.count = 2;
    r.path[1] = {1, 2, 0};
    shots.transfer(r, true);
    link.tick(r.stamp + 40, send);
    check(sent.size() == 1 && sent[0].find("online.minigolf.shot") != std::string::npos, "sent once");
    link.tick(r.stamp + 80, send);
    check(sent.size() == 1, "the same serial is not sent again");
    Message m{};
    m.request = 901;
    check(link.reply(m, r.stamp) && !link.reply(m, r.stamp), "the reply is ours, once");
    r.serial = 2;
    r.connection = 5;
    shots.transfer(r, true);
    link.tick(r.stamp + 120, send);
    check(sent.size() == 1, "a report for another admission is ignored");
    r.serial = 3;
    r.connection = seen.connection;
    r.stamp = 1;
    shots.transfer(r, true);
    link.tick(GetTickCount64() + 200, send);
    check(sent.size() == 1, "a stale report is ignored");
}

void putt() {
    using namespace larp::golf;
    check(approx(meter(0), 0) && approx(meter(800), 1) && approx(meter(400), .5f) && approx(meter(1200), .5f) && approx(meter(1600), 0),
          "the meter fills and empties");
    const larp::GolfPoint ball{0, 0, 1}, cup{5, 0, 1.2f};
    bool holed = false;
    std::uint32_t ms = 0;
    // From 5 m at the power that leaves ~1 m/s at the cup: v0^2 = 1 + 2*1.5*5 -> v0 = 4 m/s -> power 4/7.
    auto path = simulate(ball, 1, 0, 4.f / 7.f, cup, holed, ms);
    check(holed && approx(path.back().x, 5) && approx(path.back().z, 1.2f) && path.front().x == 0 && ms > 1000 && ms < 3000,
          "a putt at the right pace drops");
    path = simulate(ball, 1, 0, 1.f, cup, holed, ms);
    check(!holed && path.back().x > 10, "full power lips out and runs on");
    path = simulate(ball, 0, 1, .5f, cup, holed, ms);
    check(!holed && approx(path.back().x, 0) && path.back().y > 1, "off line: misses");
    path = simulate(ball, 1, 0, 0, cup, holed, ms);
    check(path.size() == 2 && !holed && ms == 0, "no power: two points where the ball lies");
    check(inCup({5.05f, 0, 1.2f}, cup) && !inCup({5.3f, 0, 1.2f}, cup) && !inCup({5, 0, 1.3f}, cup), "in the cup");
}

void menu() {
    char out[192];
    larp::MenuRequest r{};
    r.action = larp::MenuAction::minigolfJoin;
    check(larp::menuCommand(r, out, sizeof(out)) && !std::strcmp(out, R"(ui {"id":3,"method":"online.minigolf.join"})"), "join");
    r.action = larp::MenuAction::minigolfStart;
    check(larp::menuCommand(r, out, sizeof(out)) && !std::strcmp(out, R"(ui {"id":3,"method":"online.minigolf.start"})"), "start");
    r.action = larp::MenuAction::minigolfLeave;
    check(larp::menuCommand(r, out, sizeof(out)) && !std::strcmp(out, R"(ui {"id":3,"method":"online.minigolf.leave"})"), "leave");
}
}  // namespace

int main(int argc, char **argv) try {
    if (argc < 2) return 2;
    const std::string suite = argv[1];
    if (suite == "events") events();
    else if (suite == "command") command();
    else if (suite == "relay") relay();
    else if (suite == "putt") putt();
    else if (suite == "menu") menu();
    else return 2;
    std::cout << "passed golf-" << suite << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
