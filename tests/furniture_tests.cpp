// SixM Online furniture: the records, the editor's maths every game does alike (the cursor's ray, the piece boxes,
// standing a model on the floor, the home's zone, the fly camera, what to create, move and delete), the layout's parts
// put together, the H request, and the editor page's input and status (adapters/larp/furniture_records.hpp,
// client/furniture_mailbox.hpp). Headless: no game.
#include "client/furniture_mailbox.hpp"
#include "adapters/larp/context_key.hpp"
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
bool near3(larp::FVec a, larp::FVec b, double eps = 1e-3) { return approx(a.x, b.x, eps) && approx(a.y, b.y, eps) && approx(a.z, b.z, eps); }

void records() {
    check(larp::furnitureFresh(1000, 2000) && !larp::furnitureFresh(1000, 3000) && !larp::furnitureFresh(0, 10) && !larp::furnitureFresh(20, 10),
          "a record is fresh within its lease, never from the future");
    check(sizeof(larp::FurnitureLayout) < 8192, "the layout record stays small (128 pieces)");
    larp::FurnitureRequest r{};
    char out[256];
    check(!larp::furnitureCommand(r, out, sizeof out), "no kind: no command");
    r.kind = larp::FurnitureRequest::open;
    check(larp::furnitureCommand(r, out, sizeof out) && std::string(out) == R"(ui {"id":4,"method":"online.furniture.begin","params":{}})",
          "H asks the server to open the editor");
    check(!larp::furnitureCommand(r, out, 10), "no room: no command");
}

void angles() {
    check(approx(larp::wrap180(190), -170) && approx(larp::wrap180(-190), 170) && approx(larp::wrap180(540), -180) && approx(larp::wrap180(0), 0),
          "angles wrap into [-180, 180)");
    check(larp::wrap180(NAN) == 0, "not a number: 0");
    check(approx(larp::snapAngle(22, 15), 15) && approx(larp::snapAngle(23, 15), 30) && approx(larp::snapAngle(-8, 15), -15) &&
              approx(larp::snapAngle(7.3f, 0), 7.3f),
          "the 15 degree snap");
    check(near3(larp::camForward(0, 0), {0, 1, 0}) && near3(larp::camForward(90, 0), {-1, 0, 0}) && near3(larp::camForward(0, 90), {0, 0, 1}),
          "yaw 0 looks along +y, 90 along -x; pitch 90 straight up (the game's heading)");
    check(near3(larp::camRight(0), {1, 0, 0}) && near3(larp::camRight(90), {0, 1, 0}), "right is forward turned clockwise");
}

void ray() {
    // The centre of the window is the camera's forward.
    check(near3(larp::cursorRay(30, -20, 60, 16.f / 9, .5f, .5f), larp::camForward(30, -20)), "the centre: straight ahead");
    // The top edge at the centre column is half the vertical field of view up; the right edge is the horizontal half-angle.
    const auto up = larp::cursorRay(0, 0, 60, 16.f / 9, .5f, 0);
    check(approx(std::atan2(up.z, up.y) / larp::furnitureDeg, 30, .01), "top edge: half the field of view up");
    const auto right = larp::cursorRay(0, 0, 60, 1, 1, .5f);
    check(approx(std::atan2(right.x, right.y) / larp::furnitureDeg, 30, .01), "right edge (aspect 1): 30 degrees right");
    const auto low = larp::cursorRay(0, -30, 50, 16.f / 9, .25f, .75f);
    check(approx(larp::length(low), 1) && low.z < larp::camForward(0, -30).z && low.x < 0, "lower left: down and to the left, a unit");
    // The floor point under the cursor.
    larp::FVec at;
    check(larp::planePoint({0, 0, 2}, larp::unit({0, 1, -1}), 0, at) && near3(at, {0, 2, 0}), "45 degrees down from 2 m: 2 m ahead");
    check(!larp::planePoint({0, 0, 2}, {0, 1, 0}, 0, at), "level: never reaches the floor");
    check(!larp::planePoint({0, 0, 2}, larp::unit({0, 1, 1}), 0, at), "looking up: the floor is behind");
    check(!larp::planePoint({0, 0, 200}, larp::unit({0, 1, -1}), 0, at, 60), "farther than the reach");
    // Standing a model on what the ray hit: its bottom on the point.
    check(near3(larp::standAt({1, 2, 3}, 0), {1, 2, 3}) && near3(larp::standAt({1, 2, 3}, -.45f), {1, 2, 3.45f}) &&
              near3(larp::standAt({1, 2, 3}, 0, .5f), {1, 2, 3.5f}),
          "origin = hit - bottom (+ lift)");
}

void boxes() {
    const larp::FBox sofa{{-1.2f, -.5f, 0}, {1.2f, .5f, 1}};
    // A sofa at (0, 5, 0) facing +y: a ray from the camera straight at it hits its front face at about y 4.45.
    float t = larp::rayBox({0, 0, .5f}, {0, 1, 0}, {0, 5, 0}, 0, sofa, 100);
    check(approx(t, 4.45f, .01), "hit the front face (5 cm slack)");
    check(larp::rayBox({1.0f, 0, .5f}, {0, 1, 0}, {0, 5, 0}, 0, sofa, 100) > 0, "within its width");
    check(larp::rayBox({1.4f, 0, .5f}, {0, 1, 0}, {0, 5, 0}, 0, sofa, 100) < 0, "past its end: a miss");
    // Turned 90 degrees the sofa is long along y: the same ray at x 1.0 misses, the front is 1.2 m nearer the camera.
    check(larp::rayBox({1.0f, 0, .5f}, {0, 1, 0}, {0, 5, 0}, 90, sofa, 100) < 0, "turned: narrow along x");
    check(approx(larp::rayBox({0, 0, .5f}, {0, 1, 0}, {0, 5, 0}, 90, sofa, 100), 3.75f, .01), "turned: long along y");
    check(larp::rayBox({0, 0, .5f}, {0, 1, 0}, {0, 5, 0}, 0, sofa, 3) < 0, "behind a wall nearer than the box: a miss");
    check(larp::rayBox({0, 0, 3}, {0, 1, 0}, {0, 5, 0}, 0, sofa, 100) < 0, "over its top: a miss");
    check(approx(larp::rayBox({0, 5, .5f}, {0, 1, 0}, {0, 5, 0}, 0, sofa, 100), 0), "the camera inside the box: 0");
}

void zone() {
    const larp::FZone z{{100, 200, 10}, 10, 4, 6};
    check(larp::insideZone(z, {100, 200, 10}) && larp::insideZone(z, {109.4f, 200, 10}), "within the radius less the margin");
    check(!larp::insideZone(z, {109.6f, 200, 10}), "past the margin: outside (the server says outside too)");
    check(larp::insideZone(z, {100, 200, 6.1f}) && !larp::insideZone(z, {100, 200, 5.9f}), "down to the zone's floor");
    check(larp::insideZone(z, {100, 200, 15.4f}) && !larp::insideZone(z, {100, 200, 15.6f}), "up to its ceiling less the margin");
    check(!larp::insideZone(z, {NAN, 200, 10}), "not a number: outside");
    const auto c = larp::clampToZone(z, {130, 200, 40});
    check(approx(c.x, 109.5f) && approx(c.y, 200) && approx(c.z, 15.7f), "the camera is held inside the zone");
    check(near3(larp::clampToZone(z, {101, 201, 11}), {101, 201, 11}), "inside: unchanged");
    check(near3(larp::clampToZone(z, {NAN, 0, 0}), {100, 200, 11.6f}), "not a number: back at the inside point");
}

void camera() {
    const larp::FZone z{{0, 0, 0}, 10, 4, 6};
    const auto entry = larp::roomView(z, {1, 2, 0}, 6.11912f);
    check(near3(entry.at, {1, 2, .98f}) && approx(entry.yaw, -9.4, .01) && entry.pitch < 0.f, "face into the suite above the player");
    check(near3(larp::roomView(z, {30, 2, 0}, NAN).at, {0, 0, .98f}), "bad pose falls back to the room");
    check(larp::insideZone(z, larp::roomView(z, {0, 0, 5.9f}, 0).at, 0.f), "stay below zone ceiling");
    larp::FlyCam cam{{0, 0, 1.6f}, 0, 0};
    cam.look(100, 50);
    check(approx(cam.yaw, -12) && approx(cam.pitch, -6), "the mouse turns it (0.12 degrees a pixel; right turns clockwise, down looks down)");
    cam.look(0, -5000);
    check(approx(cam.pitch, 89), "it never looks past straight up");
    cam = {{0, 0, 1.6f}, 0, -40};
    cam.step(larp::FurnitureControl::forward, false, .1f, z);
    check(near3(cam.at, {0, .3f, 1.6f}), "W moves 3 m a second along the floor, even looking down");
    cam.step(larp::FurnitureControl::forward | larp::FurnitureControl::up, true, .1f, z);
    check(near3(cam.at, {0, 1.5f, 2.8f}), "Shift: four times as fast; E rises");
    cam.step(larp::FurnitureControl::right, false, 1.f, z);
    check(near3(cam.at, {.3f, 1.5f, 2.8f}), "a long frame counts as 0.1 s");
    for (int i = 0; i < 100; ++i) cam.step(larp::FurnitureControl::forward, true, .1f, z);
    check(std::hypot(cam.at.x, cam.at.y) <= 9.5f + 1e-3f, "it stays inside the home");
}

struct Standing {
    std::uint32_t id;
    std::uint64_t key;
    float x, y, z, rz;
};
void plan() {
    std::vector<Standing> now = {{1, 0xA, 0, 0, 0, 0}, {2, 0xB, 1, 0, 0, 0}, {3, 0xC, 2, 0, 0, 90}, {4, 0xD, 3, 0, 0, 0}};
    larp::FurniturePiece want[4]{};
    want[0] = {1, 0, 0xA, 0, 0, 0, 0};        // unchanged
    want[1] = {2, 0, 0xB, 1.5f, 0, 0, 0};     // moved
    want[2] = {3, 0, 0xE, 2, 0, 0, 90};       // restyled: another model
    want[3] = {5, 0, 0xF, 4, 0, 0, 0};        // new
    // 4 is gone; 3 must be made again with its new model; 2 moves.
    const auto p = larp::furniturePlan(now, now.size(), want, 4);
    check(p.removeCount == 2 && p.remove[0] == 3 && p.remove[1] == 4, "removed: the restyled one and the one gone");
    check(p.createCount == 2 && p.create[0] == 2 && p.create[1] == 3, "created: the restyled one and the new one");
    check(p.moveCount == 1 && p.move[0] == 1, "moved: the one whose place changed");
    std::vector<Standing> turned = {{1, 0xA, 0, 0, 0, 179.98f}};
    larp::FurniturePiece back[1] = {{1, 0, 0xA, 0, 0, 0, -179.99f}};
    check(larp::furniturePlan(turned, 1, back, 1).moveCount == 0, "179.98 and -179.99 degrees are the same yaw");
    check(larp::furniturePlan(now, 0, want, 0).removeCount == 0, "nothing standing, nothing wanted: nothing to do");
}

std::string part(int partNo, int parts, int rev, const std::string &pieces, const char *home = "key-lento-house", bool edit = true) {
    std::string base = *home ? R"(,"base":{"x":100,"y":200,"z":10},"zone":{"radius":10,"below":4,"above":6})" : "";
    return std::string(R"({"t":"event","script":true,"name":"online.furniture","data":{"home":")") + home + R"(","owner":"c1","edit":)" +
           (edit ? "true" : "false") + R"(,"rev":)" + std::to_string(rev) + R"(,"part":)" + std::to_string(partNo) + R"(,"parts":)" +
           std::to_string(parts) + base + R"(,"pieces":)" + pieces + "}}";
}

void events() {
    client::FurniturePart p;
    check(client::furniturePartFromEvent(part(1, 1, 3, R"([[1,"2C89E0D0DC2BE180",2.5,-1.25,0,90,-0.03],[2,"bad",0,0,0,0],[3,"4983BA20859B4B6C",1,1,1,1]])"), p),
          "a layout part");
    check(p.home == "key-lento-house" && p.owner == "c1" && p.edit && p.active && p.revision == 3 && p.part == 1 && p.parts == 1,
          "its home, owner, revision, part");
    check(approx(p.baseX, 100) && approx(p.baseZ, 10) && approx(p.radius, 10) && approx(p.below, 4) && approx(p.above, 6), "base and zone");
    check(p.pieces.size() == 2 && p.pieces[0].id == 1 && p.pieces[0].key == 0x2C89E0D0DC2BE180ull && approx(p.pieces[0].x, 2.5f) &&
              approx(p.pieces[0].rz, 90) && approx(p.pieces[0].bottom, -.03f) && p.pieces[1].bottom == 0,
          "pieces; a bad key is dropped; no bottom is 0");
    check(client::furniturePartFromEvent(part(1, 1, 0, "{}", "", true), p) && !p.active && !p.edit && p.pieces.empty(),
          "left the home: nothing, never editable");
    check(!client::furniturePartFromEvent(part(3, 2, 1, "[]"), p), "part 3 of 2");
    check(!client::furniturePartFromEvent(R"({"t":"event","script":true,"name":"online.furniture","data":{"home":"h","rev":1,"part":1,"parts":1,"pieces":[]}})", p),
          "a home without a base");
    check(!client::furniturePartFromEvent(R"({"t":"event","script":false,"name":"online.furniture","data":{}})", p), "not a game event");
    check(!client::furniturePartFromEvent(R"({"t":"event","script":true,"name":"online.notify","data":{}})", p), "another event");
    std::string farAway = part(1, 1, 1, R"([[1,"2C89E0D0DC2BE180",900,0,0,0]])");
    check(client::furniturePartFromEvent(farAway, p) && p.pieces.empty(), "a piece 900 m away is no furniture");
}

void assemble() {
    client::FurnitureAssembler a;
    larp::FurnitureLayout l{};
    l.connection = 77;
    client::FurniturePart p1, p2, p3;
    check(client::furniturePartFromEvent(part(1, 2, 5, R"([[1,"2C89E0D0DC2BE180",1,0,0,0]])"), p1) &&
              client::furniturePartFromEvent(part(2, 2, 5, R"([[2,"4983BA20859B4B6C",2,0,0,0]])"), p2),
          "two parts");
    check(!a.add(p1, l) && l.serial == 0, "half a room is not shown");
    check(a.add(p2, l) && l.serial == 1 && l.count == 2 && l.pieces[0].id == 1 && l.pieces[1].id == 2 && l.revision == 5 && l.active && l.edit &&
              std::string(l.home) == "key-lento-house" && l.connection == 77,
          "both parts: the whole room, the connection kept");
    // A newer revision's part 2 first, then its part 1 (any order).
    check(client::furniturePartFromEvent(part(2, 2, 6, R"([[3,"4983BA20859B4B6C",3,0,0,0]])"), p2) &&
              client::furniturePartFromEvent(part(1, 2, 6, R"([[1,"2C89E0D0DC2BE180",1,0,0,0]])"), p1),
          "revision 6");
    check(!a.add(p2, l) && a.add(p1, l) && l.serial == 2 && l.count == 2 && l.pieces[0].id == 1 && l.pieces[1].id == 3, "parts in their order");
    // A part of revision 7 interrupted by revision 8: the old one is dropped.
    check(client::furniturePartFromEvent(part(1, 2, 7, R"([[9,"2C89E0D0DC2BE180",1,0,0,0]])"), p1) &&
              client::furniturePartFromEvent(part(1, 1, 8, "[]"), p3),
          "revisions 7 and 8");
    check(!a.add(p1, l) && a.add(p3, l) && l.revision == 8 && l.count == 0, "revision 8 empty");
    check(client::furniturePartFromEvent(part(1, 1, 0, "[]", ""), p3) && a.add(p3, l) && !l.active && !l.edit && l.count == 0 && l.home[0] == 0,
          "left: an empty, inactive layout");
}

void relay() {
    const DWORD pid = GetCurrentProcessId() ^ 0x30000000u;
    std::vector<std::string> sent;
    sixm::Id nextId = 1000;
    auto send = [&](const char *command) { sent.emplace_back(command); return ++nextId; };
    client::FurnitureMailbox box;
    check(box.bind(pid), "the client owns the furniture mappings");
    box.tick(2000, send);
    larp::FurnitureLayout l{};
    {
        larp::RecordChannel<larp::FurnitureLayout> ch;
        check(ch.open(pid, false) && ch.transfer(l, false) && l.pid == pid && l.connection && l.stamp == 2000 && !l.active,
              "the game reads a fresh, empty layout with the connection");
    }
    check(box.notice(part(1, 1, 2, R"([[1,"2C89E0D0DC2BE180",1,0,0,0]])")) && box.layout().count == 1 && box.layout().edit, "the server's layout");
    check(!box.notice(R"({"t":"event","script":true,"name":"online.notify","data":{"text":"x"}})"), "not ours");
    auto request = [&](sixm::Id stamp, std::uint64_t serial, std::uint64_t connection) {
        larp::FurnitureRequest r{};
        r.pid = pid; r.connection = connection; r.serial = serial; r.stamp = stamp; r.kind = larp::FurnitureRequest::open;
        larp::RecordChannel<larp::FurnitureRequest> ch;
        check(ch.open(pid, false) && ch.transfer(r, true), "the game writes a request");
    };
    request(2050, 1, l.connection ^ 1);
    box.tick(2060, send);
    check(sent.empty(), "another connection's request is ignored");
    request(100, 2, l.connection);
    box.tick(6000, send);
    check(sent.empty(), "a stale request is ignored");
    request(6050, 3, l.connection);
    box.tick(6060, send);
    check(sent.size() == 1 && sent[0].find("online.furniture.begin") != std::string::npos, "H: begin is sent");
    box.tick(6100, send);
    check(sent.size() == 1 && box.layout().ackSerial == 3 && box.layout().ackState == larp::FurnitureLayout::sent, "once per serial");
    Message reply{Kind::result};
    reply.request = 1;
    check(!box.reply(reply), "a reply to another request is not ours");
    reply.request = nextId;
    reply.text = R"({"t":"reply","id":4,"ok":false,"code":"not_inside","message":"go inside your home to furnish it"})";
    check(box.reply(reply) && box.layout().ackState == larp::FurnitureLayout::refused &&
              std::string(box.layout().ackText) == "go inside your home to furnish it",
          "the server's refusal reaches the game");
}

void page() {
    larp_input::FurnitureKey key;
    check(!key.frame(true, true, 1) && !key.frame(true, false, 2), "H held on entering a home is not a press");
    key.event(true, false, 10);
    key.event(false, true, 12);
    check(key.frame(true, false, 66) && !key.frame(true, false, 67), "a quick H tap survives key-up exactly once");
    key.event(true, false, 70);
    check(key.frame(true, true, 80), "keyboard callback and polling share one press");
    key.event(true, true, 90);
    check(!key.frame(true, true, 100), "holding H does not repeat the editor request");
    check(!key.frame(true, false, 110) && key.frame(true, true, 120), "polling fallback without the keyboard handler");
    key.event(false, true, 122);
    key.event(true, false, 123);
    check(!key.frame(false, true, 130) && !key.frame(true, true, 140), "blocked or refocused while held cancels pending H");
    key.event(false, true, 141);
    key.event(true, false, 142);
    key.reset(); // chat or page takes input before the next frame
    key.event(false, true, 143);
    check(!key.frame(true, false, 150), "H consumed by typing never leaks through on release");
    key.event(true, false, 160);
    key.event(false, true, 161);
    check(!key.frame(true, false, 1100), "a delayed script tick cannot replay an old tap");
    key.event(true, false, 1110);
    check(key.frame(true, true, 1111), "fresh H after cancellation works");
    namespace json = msix::rt::json;
    auto params = [](const char *text) {
        json::Value v;
        json::ParseError e;
        check(json::parse(text, v, e), "params parse");
        return v;
    };
    larp::FurnitureControl c{};
    check(client::furnitureControlFromParams(params(R"({"over":true,"x":0.25,"y":0.75,"look":{"dx":10,"dy":-4},"move":"wdzq","fast":true,
        "mode":"place","model":"2C89E0D0DC2BE180","rz":375,"bottom":-0.2,"selected":0,"lift":0.3})"), c),
          "a place pointer");
    check(c.over && approx(c.x, .25f) && approx(c.y, .75f) && approx(c.lookX, 10) && approx(c.lookY, -4) && c.fast, "cursor, look, Shift");
    check(c.move == (larp::FurnitureControl::forward | larp::FurnitureControl::right | larp::FurnitureControl::down), "W D Q (z is no key)");
    check(c.mode == larp::FurnitureControl::placing && c.model == 0x2C89E0D0DC2BE180ull && approx(c.rz, 15) && approx(c.bottom, -.2f) &&
              approx(c.lift, .3f),
          "the model, its yaw wrapped, its bottom, the lift");
    check(client::furnitureControlFromParams(params(R"({"look":{"dx":5,"dy":1},"mode":"place","model":"nope"})"), c) && approx(c.lookX, 15) &&
              approx(c.lookY, -3) && c.mode == larp::FurnitureControl::browse && !c.over && c.move == 0,
          "looks add up; a bad model falls back to browsing");
    check(client::furnitureControlFromParams(params(R"({"mode":"drag","drag":0})"), c) && c.mode == larp::FurnitureControl::browse,
          "a drag of nothing is browsing");
    check(client::furnitureControlFromParams(params(R"({"mode":"drag","drag":12,"x":7,"y":-1,"look":{"dx":1e9}})"), c) &&
              c.mode == larp::FurnitureControl::dragging && c.drag == 12 && approx(c.x, .25f) && approx(c.lookX, 15),
          "out-of-range numbers are ignored");
    check(!client::furnitureControlFromParams(params("[1]"), c), "not an object");
    larp::FurnitureStatus s{};
    s.camera = 1; s.preview = larp::FurnitureStatus::ready; s.hit = 1; s.valid = 0; s.x = 1.5f; s.y = 2; s.z = 3; s.hover = 7; s.count = 12;
    std::snprintf(s.why, sizeof s.why, "%s", "Outside \"your\" home");
    json::Value v;
    json::ParseError e;
    check(json::parse(client::furnitureStatusJson(s, true), v, e) && v.is_object(), "the status is JSON");
    check(v.find("preview")->string() == "ready" && v.find("live")->boolean() && !v.find("valid")->boolean() && v.find("hover")->number() == 7 &&
              approx(v.find("x")->number(), 1.5) && v.find("why")->string() == "Outside 'your' home",
          "its fields, quotes made safe");
    check(json::parse(client::furnitureStatusJson(s, false), v, e) && !v.find("live")->boolean() && v.find("preview")->string() == "none" &&
              v.find("hover")->number() == 0,
          "no game: nothing live");
    // The overlay's link: open while the page calls; closed once it is quiet or closed.
    const DWORD pid = GetCurrentProcessId() ^ 0x31000000u;
    client::FurnitureEditorLink link;
    check(link.bind(pid), "the client owns the editor mappings");
    const auto reply = link.pointer(params(R"({"over":true,"x":0.5,"y":0.5,"mode":"browse"})"), 5000);
    check(reply.find("\"live\":false") != std::string::npos, "no game status yet: not live");
    larp::FurnitureControl seen{};
    {
        larp::RecordChannel<larp::FurnitureControl> ch;
        check(ch.open(pid, false) && ch.transfer(seen, false) && seen.open && seen.serial == 1 && seen.stamp == 5000, "the game sees the page open");
    }
    {
        larp::FurnitureStatus g{};
        g.pid = pid; g.stamp = 5100; g.camera = 1; g.preview = larp::FurnitureStatus::loading;
        larp::RecordChannel<larp::FurnitureStatus> ch;
        check(ch.open(pid, false) && ch.transfer(g, true), "the game writes its status");
    }
    check(link.pointer(params(R"({"mode":"browse"})"), 5200).find("\"preview\":\"loading\"") != std::string::npos, "the page reads it");
    link.tick(5500, true);
    check(link.control().open, "still open");
    link.tick(6300, true);
    check(!link.control().open, "a page quiet for a second: the game lets the camera go");
    link.pointer(params(R"({"look":{"dx":3}})"), 6400);
    link.tick(6450, false);
    check(!link.control().open && link.control().lookX == 0, "closed: the look sums start again");
}
}  // namespace

int main(int argc, char **argv) try {
    if (argc < 2) return 2;
    const std::string suite = argv[1];
    if (suite == "records") records();
    else if (suite == "angles") angles();
    else if (suite == "ray") ray();
    else if (suite == "boxes") boxes();
    else if (suite == "zone") zone();
    else if (suite == "camera") camera();
    else if (suite == "plan") plan();
    else if (suite == "events") events();
    else if (suite == "assemble") assemble();
    else if (suite == "relay") relay();
    else if (suite == "page") page();
    else return 2;
    std::cout << "passed furniture-" << suite << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
