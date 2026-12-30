// SixM Builder (online.builder): what crosses between the server, the network client, the game module and the builder's page, and the
// maths of the build camera (adapters/larp/house_records.hpp, client/house_mailbox.hpp). Headless: no game, no window; the records go
// through real mappings under this process's own number.
#include "client/house_mailbox.hpp"
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace sixm;
namespace json = msix::rt::json;
using larp::FVec;

namespace {
void check(bool pass, const std::string &what) {
    if (!pass) throw std::runtime_error("failed: " + what);
}
bool approx(double a, double b, double eps = 1e-3) { return std::fabs(a - b) <= eps; }
bool near3(FVec a, FVec b, double eps = 2e-3) { return approx(a.x, b.x, eps) && approx(a.y, b.y, eps) && approx(a.z, b.z, eps); }
json::Value value(const std::string &s) {
    json::Value v;
    json::ParseError e;
    check(json::parse(s, v, e, {1 << 20, 32}), "the test's own JSON reads: " + s.substr(0, 80));
    return v;
}
std::string quoted(const std::string &s) {
    std::string o = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') o += '\\';
        o += c;
    }
    return o + '"';
}
const std::string kHut = R"({"v":1,"base":"raised","outside":"stucco","roof":"slate","details":{"rail":"turned","steps":true,"door":"solid","window":"frame","pitch":"low","eaves":"narrow"},"levels":[{"walls":[[0,0,0,2],[0,0,3,0],[0,2,3,2],[3,0,3,2]],"openings":[{"x":1,"y":0,"d":"h","k":"door.front","flip":0}],"closets":[],"porch":[],"stairs":[],"rooms":[]}],"outside_items":[]})";
std::string event(const std::string &name, const std::string &data) { return R"({"t":"event","name":")" + name + R"(","script":true,"data":)" + data + "}"; }
std::string part(const std::string &lot, int rev, int n, int of, const std::string &doc, const std::string &more = "") {
    return event("online.builder.houses", R"({"lot":")" + lot + R"(","rev":)" + std::to_string(rev) + R"(,"part":)" + std::to_string(n) + R"(,"parts":)" + std::to_string(of) +
                                              R"(,"base":{"x":100,"y":200,"z":30,"h":90},"w":8,"h":6,"cell":3,"floor":30.6,"doc":)" + quoted(doc) + more + "}");
}

void places() {
    // The server's words: a heading is clockwise from +y; x to the right, y away from the street.
    const larp::HousePlace north(10, 20, 0, 5), east(10, 20, 90, 5);
    check(near3(north.world({3, 0, 0}), {13, 20, 5}) && near3(north.world({0, 3, 1}), {10, 23, 6}), "facing north: right is east");
    check(near3(east.world({0, 3, 0}), {13, 20, 5}) && near3(east.world({3, 0, 0}), {10, 17, 5}), "facing east: away is east, right is south");
    for (float h : {0.f, 33.f, 90.f, 211.f, -45.f}) {
        const larp::HousePlace p(-5, 7, h, 2);
        const FVec a{1.5f, 4.25f, .5f};
        check(near3(p.local(p.world(a)), a) && near3(p.unturn(p.turn(a)), a), "there and back");
        // A piece's rotation turns with the house: its forward (heading 0) in the world is the house's away.
        const float yaw = p.yaw(0);
        check(near3(p.turn({0, 1, 0}), {-std::sin(yaw), std::cos(yaw), 0}), "a piece keeps its place in the house");
    }
}

larp::HouseEye above(float height, float yaw = 0, float pitch = -60) { return {{9, -4, height}, yaw, pitch, 60, 16.f / 9}; }
void eye() {
    const larp::HousePlace place(0, 0, 0, 0);
    for (const float yaw : {0.f, 30.f, -120.f})
        for (const float sx : {.1f, .5f, .8f})
            for (const float sy : {.3f, .5f, .9f}) {
                const auto e = above(12, yaw);
                float x, y, px, py;
                check(larp::houseCursor(e, place, 3, 0, sx, sy, x, y), "a camera looking down sees the floor");
                check(e.project(place.world({x * 3, y * 3, 0}), px, py) && approx(px, sx) && approx(py, sy), "the point under the cursor is drawn under the cursor");
            }
    const auto up = above(12, 0, 40);
    float x, y;
    check(!larp::houseCursor(up, place, 3, 0, .5f, .5f, x, y), "the sky is no floor");
    check(!up.project({9, -10, 12}, x, y), "nothing behind the camera");
    const auto e = above(12);
    float x1, y1, x2, y2;
    check(larp::houseCursor(e, place, 3, 0, .5f, .5f, x1, y1) && larp::houseCursor(e, place, 3, 1, .5f, .5f, x2, y2) && y2 < y1, "the upper floor is nearer");
}

void wall() {
    const auto plan = house::parse(kHut);
    check(plan.has_value(), "the hut");
    const auto A = house::analyse(*plan);
    const larp::HousePlace place(0, 0, 0, 0);
    // From the street, at eye height, straight ahead: the front wall's outside.
    larp::HouseEye e{{4.5f, -8, 1.7f}, 0, 0, 60, 16.f / 9};
    auto h = larp::houseWall(e, place, 3, 0, A[0], .5f, .5f, false);
    check(h && h->at == house::Edge{1, 0, false} && h->side == 0, "the front wall from outside is side 0");
    e.at.y = 3;
    h = larp::houseWall(e, place, 3, 0, A[0], .5f, .5f, false);
    check(h && h->at == house::Edge{1, 2, false} && h->side == 0, "the back wall from inside is side 0");
    e.yaw = 180;
    h = larp::houseWall(e, place, 3, 0, A[0], .5f, .5f, false);
    check(h && h->at == house::Edge{1, 0, false} && h->side == 1, "the front wall from inside is side 1");
    e.pitch = 80;
    check(!larp::houseWall(e, place, 3, 0, A[0], .5f, .5f, false), "over the walls: none");
    // From above, near an edge.
    const larp::HouseEye top{{4.5f, 3, 25}, 0, -89, 60, 1};
    float sx, sy;
    check(top.project({4.5f, 5.7f, 0}, sx, sy), "seen");
    h = larp::houseWall(top, place, 3, 0, A[0], sx, sy, true);
    check(h && h->at == house::Edge{1, 2, false} && h->side == 0, "from above: the edge beside the cursor, on the cursor's side");
    check(top.project({4.5f, 3, 0}, sx, sy) && !larp::houseWall(top, place, 3, 0, A[0], sx, sy, true), "the middle of a room is no wall");
}

void lines() {
    int n = 0;
    float covered = 0;
    const auto add = [&](float x, float y, float w, float h) {
        check(x >= -2 && y >= -2 && x + w <= 1922 && y + h <= 1082 && w > 0 && h > 0, "inside the window");
        covered += w;
        ++n;
    };
    check(larp::houseLine(10, 10, 510, 110, 1920, 1080, 2, 400, add) == n && n == 50 && approx(covered, 500, .01), "a flat line is a few long runs");
    n = 0;
    check(larp::houseLine(-1e7f, 500, 1e7f, 520, 1920, 1080, 2, 400, add) == n && n <= 2, "a line far out of the window is cut first");
    check(larp::houseLine(-50, -50, -10, 900, 1920, 1080, 2, 400, add) == 0, "out of the window: nothing");
    check(larp::houseLine(0, 0, NAN, 10, 1920, 1080, 2, 400, add) == 0, "not a number: nothing");
    n = 0;
    larp::houseLine(0, 0, 1080, 1080, 1920, 1080, 1, 64, add);
    check(n == 64, "never more than asked for");
    const float x[4] = {100, 200, 200, 100}, y[4] = {100, 100, 200, 200};
    float area = 0;
    larp::houseFill(x, y, 1920, 1080, 4, 100, [&](float, float, float w, float h) { area += w * h; });
    check(approx(area, 10000, 1), "a square is filled");
    const float dx[4] = {150, 200, 150, 100}, dy[4] = {100, 150, 200, 150};
    area = 0;
    larp::houseFill(dx, dy, 1920, 1080, 2, 100, [&](float, float, float w, float h) { area += w * h; });
    check(approx(area, 5000, 60), "so is a square on its corner");
}

void ground() {
    larp::HouseGround g;
    g.begin(6, 4);
    check(g.size() == 6 * 4 * 5 && !g.done(), "five points a cell");
    float x, y;
    g.point(5 * 7 + 2, x, y);
    check(approx(x, 1.88) && approx(y, 1.12), "the points lie in their cell");
    while (!g.done()) {
        g.point(g.next, x, y);
        g.put(x > 5 && y > 3 ? 14.f : x < 1 && y < 1 ? NAN : 10.f + x * .05f); // a building in one corner, a hole in another
    }
    std::uint64_t blocked[4];
    const float top = g.judge(blocked, 3);
    const auto is = [&](int cx, int cy) { return blocked[(cy * 16 + cx) / 64] >> ((cy * 16 + cx) % 64) & 1; };
    check(is(5, 3) && is(0, 0) && !is(4, 3) && !is(2, 2), "the building and the hole are blocked, a gentle slope is not");
    check(approx(top, 10 + 5.88 * .05), "the house stands on the highest free ground");
    g.begin(4, 4);
    while (!g.done()) g.put(NAN);
    check(g.judge(blocked, 3) == 3 && is(3, 3), "no ground at all: everything blocked");
}

void keep() {
    auto plan = *house::parse(kHut);
    const auto before = house::build(plan, house::analyse(plan), .6f);
    auto ids = larp::houseKeep(before.pieces, before.pieces);
    for (std::size_t i = 0; i < ids.size(); ++i) check(ids[i] >= 0, "nothing changed: everything stays");
    std::sort(ids.begin(), ids.end());
    check(std::adjacent_find(ids.begin(), ids.end()) == ids.end(), "no piece is taken twice");
    plan.levels[0].walls.push_back({3, 0, 5, 0});
    plan = house::clean(plan);
    const auto after = house::build(plan, house::analyse(plan), .6f);
    ids = larp::houseKeep(before.pieces, after.pieces);
    const auto kept = std::count_if(ids.begin(), ids.end(), [](int i) { return i >= 0; });
    check(kept > std::ptrdiff_t(before.pieces.size()) * 3 / 4 && kept < std::ptrdiff_t(after.pieces.size()), "one more wall: most of the house stays");
    // The biggest house, as often as a page call: fast enough for one frame.
    std::string walls;
    for (int i = 0; i <= 8; ++i) walls += (i ? ",[0," : "[0,") + std::to_string(i) + ",8," + std::to_string(i) + "],[" + std::to_string(i) + ",0," + std::to_string(i) + ",8]";
    auto text = kHut;
    text.replace(text.find("[0,0,0,2]"), std::string("[0,0,0,2],[0,0,3,0],[0,2,3,2],[3,0,3,2]").size(), walls);
    const auto t0 = std::chrono::steady_clock::now();
    const auto big = *house::parse(text);
    const auto built = house::build(big, house::analyse(big), .6f);
    (void)larp::houseKeep(built.pieces, built.pieces);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::cout << built.pieces.size() << " pieces in " << ms << " ms; sizes: plan " << sizeof(house::Plan) << ", level " << sizeof(house::Level) << ", house " << sizeof(house::House) << '\n';
    check(ms < 50, "a big house is worked out quickly");
    // The same work on a small stack: the game's script fiber has no more to give, and nobody has measured it.
    struct Job {
        const std::string *text;
        std::size_t pieces;
    } job{&text, 0};
    const HANDLE thread = CreateThread(nullptr, 96 * 1024, [](void *p) -> DWORD {
        auto &j = *static_cast<Job *>(p);
        if (const auto plan = house::parse(*j.text)) j.pieces = house::build(*plan, house::analyse(*plan), .6f).pieces.size();
        return 0;
    }, &job, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    check(thread && WaitForSingleObject(thread, 10000) == WAIT_OBJECT_0 && job.pieces == built.pieces.size(), "worked out on a small stack");
    CloseHandle(thread);
}

void clear() {
    const auto plan = *house::parse(kHut);
    const auto A = house::analyse(plan);
    const auto at = [&](float x, float y, float z) { return larp::houseStandClear(A, {}, {x, y, z}, .6f); };
    check(!at(-4, 3, -.6f) && !at(20, 20, -.6f), "away from the house: nobody moves");
    auto p = at(4.5f, 4.4f, -.6f);
    check(p && near3(*p, {4.5f, 4.5f, .05f}), "on the ground under the floor: up onto it");
    check(!at(4.5f, 4.4f, .02f), "already standing in the room: stays");
    p = at(3.05f, 4.5f, 0);
    check(p && near3(*p, {4.5f, 4.5f, .05f}), "in a wall's place: to the middle of the room");
    p = at(4.5f, -.2f, -.6f);
    check(p && near3(*p, {4.5f, -1.5f, -.6f}), "outside against the wall: a step away, at the same height");
    const std::vector<house::Cell> stairs{{0, 0}, {1, 0}};
    p = larp::houseStandClear(A, stairs, {1.5f, 1.5f, -.6f}, .6f);
    check(p && near3(*p, {1.5f, 4.5f, .05f}), "where the stairs come: beside them");
    check(!larp::houseStandClear(A, stairs, {NAN, 0, 0}, .6f), "not a number: nothing");
}

void events() {
    client::HouseMailbox m;
    check(!m.notice(event("online.furniture", "{}")) && !m.notice("online.builder.") && !m.notice(R"({"t":"event","name":"online.builder.gone","data":{"lot":"*"}})"),
          "other events, and what no script of the server sent, are not ours");
    const std::string a = kHut.substr(0, 200), b = kHut.substr(200);
    check(m.notice(part("oak-1", 3, 2, 2, b)) && m.index().count == 0, "one part of two shows nothing");
    check(m.notice(part("oak-1", 3, 1, 2, a, R"(,"lock":"owner","may":true,"open":[[0,1,0,"h"],[0,9,9,"x"],[7,1,0,"h"]])")) && m.index().count == 1, "the second part completes it, in any order");
    const auto &l = m.index().lots[0];
    check(std::string(l.lot) == "oak-1" && l.rev == 3 && l.w == 8 && l.d == 6 && approx(l.floor, 30.6) && l.locked && l.may && l.openCount == 1 && l.open[0].x == 1,
          "the lot, its lock and the doors that stand open");
    check(m.text("oak-1") == kHut, "the text is the canonical one");
    // A new revision replaces it once whole; doors and locks change on their own.
    (void)m.notice(part("oak-1", 4, 1, 2, a, R"(,"lock":"open")"));
    check(m.index().lots[0].rev == 3, "half a new house changes nothing");
    (void)m.notice(event("online.builder.door", R"({"lot":"oak-1","level":0,"x":1,"y":0,"d":"h","open":true,"by":true})"));
    check(m.index().lots[0].openCount == 1, "a door is not open twice");
    (void)m.notice(part("oak-1", 4, 2, 2, b));
    check(m.index().lots[0].rev == 4 && !m.index().lots[0].locked && m.index().lots[0].openCount == 1, "the door that opened while the parts came is open in the new house");
    (void)m.notice(event("online.builder.door", R"({"lot":"oak-1","level":0,"x":1,"y":0,"d":"h","open":false,"by":false})"));
    check(m.index().lots[0].openCount == 0, "and closes again");
    (void)m.notice(event("online.builder.lock", R"({"lot":"oak-1","lock":"friends","may":false})"));
    check(m.index().lots[0].locked && !m.index().lots[0].may, "locked, and not for this player");
    // Nonsense changes nothing.
    (void)m.notice(part("oak-1", 5, 1, 1, "{\"v\":1}"));
    check(m.index().lots[0].rev == 4, "a text that is no house leaves the old one");
    for (const char *bad : {R"({"lot":"../x","rev":1})", R"({"lot":"a","rev":0,"part":1,"parts":1,"doc":""})", "[]", R"({"lot":"a","rev":1,"part":9,"parts":2,"doc":""})"})
        (void)m.notice(event("online.builder.houses", bad));
    check(m.index().count == 1, "messages without sense are dropped");
    // More houses than there is room for: the one sent longest ago goes.
    for (int i = 0; i < 40; ++i) (void)m.notice(part("h" + std::to_string(i), 1, 1, 1, kHut));
    check(m.index().count == larp::HouseIndex::maxLots && m.text("oak-1").empty() && !m.text("h39").empty(), "32 houses at most, the newest");
    (void)m.notice(event("online.builder.gone", R"({"lot":"h39"})"));
    check(m.index().count == larp::HouseIndex::maxLots - 1 && m.text("h39").empty(), "one goes");
    (void)m.notice(event("online.builder.edit", R"({"lot":"oak-1","label":"Oak <1>","base":{"x":1,"y":2,"z":3,"h":45},"w":6,"h":7,"cell":3,"rev":0,"limit":780})"));
    check(m.index().building && std::isnan(m.index().edit.floor) && m.index().edit.d == 7, "build mode on a lot nothing was built on");
    (void)m.notice(event("online.builder.edit", "{}"));
    check(!m.index().building, "and out of it");
    (void)m.notice(event("online.builder.edit", R"({"lot":"oak-1","base":{"x":1,"y":2,"z":3,"h":45},"w":6,"h":7,"cell":3})"));
    (void)m.notice(event("online.builder.gone", R"({"lot":"*"})"));
    check(!m.index().building && m.index().count == 0, "everything goes at once");
}

/// The game's side of the records.
struct Game {
    larp::RecordChannel<larp::HouseIndex> index;
    larp::RecordChannel<larp::HouseText> texts;
    larp::RecordChannel<larp::HouseRequest> requests;
    larp::HouseIndex i{};
    larp::HouseText t{};
    larp::HouseRequest r{};
    Game() {
        const auto pid = GetCurrentProcessId();
        check(index.open(pid, false) && texts.open(pid, false) && requests.open(pid, false), "the game finds the client's records");
        check(index.transfer(i, false), "the index");
        r.pid = pid;
        r.connection = i.connection;
    }
};

void texts() {
    client::HouseMailbox m;
    check(m.notice(part("a", 1, 1, 1, kHut)), "a house before the game's records are there");
    check(m.bind(GetCurrentProcessId()) && m.bind(GetCurrentProcessId()), "bound once, however often it is asked");
    const auto none = [](const char *) { return Id{}; };
    m.tick(1000, none);
    Game g;
    check(g.i.count == 1 && g.i.stamp == 1000 && std::string(g.i.lots[0].lot) == "a", "is there afterwards");
    strcpy_s(g.r.wantLot, "a");
    g.r.wantRev = 1;
    g.requests.transfer(g.r, true);
    m.tick(1100, none);
    check(g.texts.transfer(g.t, false) && g.t.rev == 1 && std::string(g.t.text, g.t.bytes) == kHut, "the wanted text");
    larp::HouseText empty{};
    g.texts.transfer(empty, true);
    m.tick(1200, none);
    check(g.texts.transfer(g.t, false) && g.t.bytes == 0, "written once");
    m.tick(2200, none);
    check(g.texts.transfer(g.t, false) && g.t.bytes == kHut.size(), "and again a second later while it is still wanted");
    g.r.wantRev = 2;
    g.requests.transfer(g.r, true);
    g.texts.transfer(empty, true);
    m.tick(4000, none);
    check(g.texts.transfer(g.t, false) && g.t.bytes == 0, "a revision there is not: nothing");
}

void doors() {
    larp::HouseRequest q{};
    char out[256];
    check(!larp::houseDoorCommand(q, out, sizeof out), "no lot: no command");
    strcpy_s(q.lot, "a\"b");
    check(!larp::houseDoorCommand(q, out, sizeof out), "a lot id that is none never gets into a command");
    client::HouseMailbox m;
    check(m.bind(GetCurrentProcessId()), "bound");
    std::vector<std::string> sent;
    const auto send = [&](const char *c) { sent.push_back(c); return Id(70 + sent.size()); };
    m.tick(1000, send);
    Game g;
    strcpy_s(g.r.lot, "a");
    g.r.door = {1, 4, -2, 1};
    g.r.open = 1;
    g.r.serial = 1;
    g.r.stamp = 1050;
    g.requests.transfer(g.r, true);
    m.tick(1100, send);
    m.tick(1200, send);
    check(sent.size() == 1 && sent[0] == R"(ui {"id":4,"method":"online.builder.door","params":{"lot":"a","level":1,"x":4,"y":-2,"d":"v","open":true}})", "one press, one command");
    Message reply{};
    reply.request = 71;
    reply.text = R"({"ok":false,"message":"this door is locked"})";
    check(m.reply(reply) && m.index().ackState == larp::HouseIndex::refused && std::string(m.index().ackText) == "Locked", "refused, with a word for the player");
    check(!m.reply(reply), "one answer");
    g.r.serial = 2;
    g.r.stamp = 100;
    g.requests.transfer(g.r, true);
    m.tick(9000, send);
    check(sent.size() == 1, "an old press is not sent");
    g.r.serial = 3;
    g.r.stamp = 9040;
    g.requests.transfer(g.r, true);
    m.tick(9050, send);
    m.tick(15000, send);
    check(sent.size() == 2 && m.index().ackState == larp::HouseIndex::failed, "no answer: said so after five seconds");
}

void page() {
    larp::HouseControl c{};
    std::optional<house::Plan> plan;
    const auto call = [&](const std::string &p) { return client::houseControlFromParams(value(p), c, plan); };
    check(call(R"({"x":0.25,"y":0.75,"over":true,"look":{"dx":5,"dy":-3},"move":"wde","fast":true,"wheel":120,"level":1,"view":"plan","roof":true,"docrev":1,"doc":)" + quoted(kHut) + "}"),
          "a call with the drawing");
    check(c.over && approx(c.x, .25) && c.lookX == 5 && c.wheel == 120 && c.level == 1 && c.plan && c.roof && c.textRev == 1 && std::string(c.text, c.bytes) == kHut && plan, "all of it");
    check(!call(R"({"x":7,"y":0.5,"look":{"dx":5},"wheel":-20,"doc":)" + quoted(kHut) + "}") && approx(c.x, .25) && c.lookX == 10 && c.wheel == 100 && c.textRev == 1 && !c.plan,
          "a number out of range is left out, sums add up, the same drawing is no change");
    check(!call(R"({"doc":"nonsense"})") && c.bytes == kHut.size(), "a drawing that is none leaves the last");
    (void)call(R"({"lit":[[0,1,2],[3,1,2],["a"]],"ghost":{"kind":"room","ok":true,"x1":1,"y1":2,"x2":4,"y2":5}})");
    check(c.litCount == 1 && c.lit[0][2] == 2 && c.ghost.kind == larp::HouseGhost::room && c.ghost.ok && c.ghost.y2 == 5, "a room being drawn, a cell lit");
    (void)call(R"({"level":1,"ghost":{"kind":"opening","ok":false,"x":1,"y":2,"d":"v","k":"door.sliding","flip":0}})");
    check(c.ghost.kind == larp::HouseGhost::opening && c.ghost.what == house::doorSliding && c.ghost.edge.v == 1 && c.ghost.edge.level == 1 && !c.litCount, "a door on its edge");
    (void)call(R"({"level":0})");
    (void)call(R"({"ghost":{"kind":"erase","ok":true,"edges":[[1,2,"h"],[1,2,"q"]],"cells":[[3,4]]}})");
    check(c.ghost.edgeCount == 1 && c.ghost.cellCount == 1, "what the eraser takes");
    (void)call(R"({"ghost":{"kind":"erase","ok":true,"edges":[],"cells":[],"items":[{"k":"light.post","x":1,"y":2,"rz":0}]}})");
    check(c.ghost.kind == larp::HouseGhost::erase && c.ghost.itemCount == 1, "or a lamp");
    (void)call(R"({"ghost":{"kind":"opening","ok":true,"x":1,"y":0,"d":"h","k":"window.tall","flip":0,"row":[[1,0,"h"],[2,0,"h"],[3,0,"h"]]}})");
    check(c.ghost.edgeCount == 3 && c.ghost.edges[2].x == 3 && c.ghost.edges[0].level == 0 && !c.ghost.gone, "a row of windows");
    (void)call(R"({"ghost":{"kind":"opening","ok":true,"x":1,"y":0,"d":"h","k":"door.front","flip":1,"gone":true}})");
    check(c.ghost.edgeCount == 1 && c.ghost.edges[0].x == 1 && c.ghost.gone && c.ghost.side == 1, "a door that a click takes out");
    (void)call(R"({"ghost":{"kind":"item","ok":true,"items":[{"k":"tree.oak","x":2.5,"y":3.25,"rz":90},{"k":"ufo","x":1,"y":1},{"k":"path","x":0.5,"y":0.5,"rz":0}]}})");
    check(c.ghost.kind == larp::HouseGhost::item && c.ghost.itemCount == 2 && c.ghost.items[0].what == house::treeOak && approx(c.ghost.items[0].y, 3.25), "a tree and a path, no ufo");
    (void)call(R"({"ghost":{"kind":"plan","ok":true,"doc":)" + quoted(kHut) + "}}");
    check(c.ghost.kind == larp::HouseGhost::plan && c.ghostBytes == kHut.size(), "a drawing being placed");
    for (const char *bad : {R"({"kind":"room","x1":1})", R"({"kind":"opening","x":1,"y":1,"d":"h","k":"door.trap"})", R"({"kind":"stairs","x":1,"y":1,"dir":9,"len":3})", R"({"kind":"boo"})",
                            R"({"kind":"item","items":[{"k":"bush","x":1e30,"y":1}]})", R"({"kind":"plan","doc":"x"})", R"({"kind":"cells","cells":7})"}) {
        (void)call(std::string(R"({"ghost":)") + bad + "}");
        check(c.ghost.kind == larp::HouseGhost::none, std::string("not drawn: ") + bad);
    }
    std::string lit = "[0,1,1]";
    for (int i = 0; i < 900; ++i) lit += ",[0,1,1]";
    (void)call(R"({"lit":[)" + lit + "]}");
    check(c.litCount == larp::HouseControl::maxLit, "a list has an end");
}

void answer() {
    client::HouseEditorLink link;
    check(link.bind(GetCurrentProcessId()), "bound");
    const auto call = value(R"({"x":0.5,"y":0.5,"over":true,"level":0,"docrev":1,"doc":)" + quoted(kHut) + "}");
    check(link.pointer(call, 5000) == R"({"live":false})", "no game yet");
    larp::RecordChannel<larp::HouseView> view;
    check(view.open(GetCurrentProcessId(), false), "the game's side");
    larp::HouseView v{};
    v.pid = GetCurrentProcessId();
    v.stamp = 5100;
    v.camera = v.ready = 1;
    v.cx = 4.5f, v.cy = -8, v.cz = 11.7f; // over the street, looking into the house's front
    v.pitch = -45;
    v.cell = 3, v.floor = 10, v.blockedRev = 2;
    v.blocked[0] = 1ull << 17;
    view.transfer(v, true);
    const auto r = value(link.pointer(call, 5120));
    check(r.find("live")->boolean() && approx(r.find("x")->number(), 1.5) && approx(r.find("y")->number(), -2.1, .01), "where the cursor is on the floor, in cells");
    check(r.find("wall") && !r.find("wall")->is_object() && approx(r.find("floor")->number(), 10) && r.find("blocked")->array().size() == 1 && r.find("blocked")->array()[0].array()[0].number() == 1,
          "the floor and the blocked cells");
    v.pitch = -5;
    view.transfer(v, true);
    const auto again = value(link.pointer(value(R"({"x":0.5,"y":0.5,"over":true})"), 5140));
    check(!again.find("blocked") && again.find("wall")->is_object() && again.find("wall")->find("d")->string() == "h", "the blocked cells once; the wall under the cursor");
    check(!value(link.pointer(value(R"({"x":0.5,"y":0.5,"over":false})"), 5160)).find("x"), "the cursor over the page is nowhere on the lot");
    link.tick(5200, true);
    check(link.control().open, "open while it talks");
    link.tick(6400, true);
    check(!link.control().open && link.control().bytes == 0, "a page quiet for a second: the game lets the camera go");
    check(link.pointer(call, 6500) == R"({"live":false})", "the game's last word is too old now");
}
} // namespace

int main(int argc, char **argv) try {
    if (argc < 2) return 2;
    const std::string suite = argv[1];
    if (suite == "places") places();
    else if (suite == "eye") eye();
    else if (suite == "wall") wall();
    else if (suite == "lines") lines();
    else if (suite == "ground") ground();
    else if (suite == "keep") keep();
    else if (suite == "clear") clear();
    else if (suite == "events") events();
    else if (suite == "texts") texts();
    else if (suite == "doors") doors();
    else if (suite == "page") page();
    else if (suite == "answer") answer();
    else return 2;
    std::cout << "passed house-relay-" << suite << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
