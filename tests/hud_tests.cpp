// SixM Online's game-drawn HUD: the panel, session card and key hint rules (adapters/larp/hud_panel.hpp), the
// microphone images (hud_icons.hpp), the client's Hud block (client/hud_link.hpp), failure reasons
// (client/failure_text.hpp), the key bindings (shared/key_bindings.hpp) and the minimap keeper (minimap_keeper.hpp).
// hud-tests <suite>
#include "adapters/larp/hud_icons.hpp"
#include "adapters/larp/hud_panel.hpp"
#include "client/hud_words.hpp"
#include "adapters/larp/minimap_keeper.hpp"
#include "client/failure_text.hpp"
#include "client/hud_link.hpp"
#include "shared/key_bindings.hpp"
#include "shared/player_tag.hpp"

#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace sixm;
namespace hud = larp::hud;

void check(bool pass, const char *what) {
    if (!pass) throw std::runtime_error(std::string("failed: ") + what);
}

void panel() {
    check(hud::pingBars(-1) == 0 && hud::pingBars(12) == 4 && hud::pingBars(60) == 3 && hud::pingBars(99) == 3 &&
              hud::pingBars(100) == 2 && hud::pingBars(159) == 2 && hud::pingBars(400) == 1,
          "signal bars by round trip");
    check(hud::pingTone(40, 1) == hud::Tone::good && hud::pingTone(120, 1) == hud::Tone::fair && hud::pingTone(200, 1) == hud::Tone::poor &&
              hud::pingTone(40, 2) == hud::Tone::poor && hud::pingTone(-1, 0) == hud::Tone::off,
          "ping colour; stale is poor whatever the last value");
    check(hud::pingText(42, 1) == "42 MS" && hud::pingText(-1, 0) == "-- MS" && hud::pingText(42, 2) == "NO REPLY", "ping words");
    check(hud::money(0) == "$0" && hud::money(999) == "$999" && hud::money(1000) == "$1,000" && hud::money(1234567) == "$1,234,567" &&
              hud::money(-2500) == "-$2,500",
          "cash with thousands separators");

    hud::CashPop pop;
    pop.update(-1, 100);
    check(!pop.known() && !pop.active(100), "unknown cash shows nothing");
    pop.update(500, 200);
    check(pop.known() && pop.shown() == 500 && !pop.active(200), "the first value is no rise");
    pop.update(750, 1000);
    check(pop.active(1000) && pop.amount() == 250 && pop.alpha(1000) == 0 && pop.alpha(1250) == 1, "+$250 pops in");
    pop.update(800, 2000);
    check(pop.amount() == 300, "rises during a pop add up");
    check(!pop.active(2000 + hud::CashPop::popMs) && pop.alpha(2000 + hud::CashPop::popMs) == 0, "a pop lasts 3.5 s");
    pop.update(100, 9000);
    check(!pop.active(9000) && pop.shown() == 100, "spending shows no pop");
    pop.update(-1, 9500);
    pop.update(5000, 9600);
    check(!pop.active(9600), "a value after an unknown one is no rise");

    std::tm t{};
    t.tm_hour = 9; t.tm_min = 5; t.tm_wday = 1; t.tm_mday = 14; t.tm_mon = 11;
    check(hud::clockText(t) == "09:05" && hud::dateText(t) == "MON 14 DEC", "clock and date");

    voice::StatusRecord v{};
    check(hud::micState(nullptr) == hud::Mic::hidden, "no voice status: no microphone");
    check(hud::micState(&v) == hud::Mic::hidden, "a server without voice: no microphone");
    v.serverVoice = 1;
    v.available = 1;
    v.selfFlags = voice::microphone;
    check(hud::micState(&v) == hud::Mic::idle && hud::micCaption(hud::Mic::idle, &v) == "HOLD N", "idle: hold N");
    v.selfFlags |= voice::talking;
    check(hud::micState(&v) == hud::Mic::talking && hud::micCaption(hud::Mic::talking, &v) == "TALKING", "talking: green");
    v.settings.mode = voice::Mode::off;
    check(hud::micState(&v) == hud::Mic::off && hud::micCaption(hud::Mic::off, &v) == "VOICE OFF", "voice off: slashed");
    v.settings.mode = voice::Mode::open;
    v.selfFlags = voice::microphone;
    check(hud::micCaption(hud::micState(&v), &v) == "OPEN MIC", "open microphone");
    v.selfFlags = 0;
    check(hud::micState(&v) == hud::Mic::off, "no microphone: slashed");
    v.available = 0;
    check(hud::micCaption(hud::Mic::off, &v) == "NO MIC", "no device or codec");
    v.selfFlags = voice::operatorMuted | voice::microphone;
    check(hud::micState(&v) == hud::Mic::muted && hud::micCaption(hud::Mic::muted, &v) == "MUTED", "an operator's mute wins");
}

void card() {
    PresentationRecord::Hud h{};
    check(!hud::card(h).shown, "nothing before the client says anything");
    h.link = hud::connecting;
    std::strcpy(h.server, "SixM Official");
    auto c = hud::card(h);
    check(c.shown && c.busy && !c.live && c.title == "CONNECTING" && c.server == "SixM Official" && c.tone == hud::Tone::fair, "connecting");
    h.link = hud::synchronisingWorld;
    check(hud::card(h).title == "JOINING SESSION", "joining");
    h.link = hud::connected;
    c = hud::card(h);
    check(c.shown && c.live && !c.busy && c.title == "CONNECTED" && c.tone == hud::Tone::good, "always shown while connected");
    h.server[0] = 0;
    check(hud::card(h).server == "SixM Online", "a server without a name is SixM Online");
    // 12-24: after a death the bar of the running session stood alone on the black screen.
    check(hud::onScreen(true, true, false) && !hud::onScreen(true, false, false) && !hud::onScreen(true, true, true),
          "a live session's bar goes with the clock and cash: not on a black screen, back with the picture");
    check(hud::onScreen(false, false, true), "joining, reconnecting and lost are said on a black screen too");
    check(hud::playersText(3, 16) == "3/16" && hud::playersText(-1, 16) == "--" && hud::playersText(5, 0) == "5", "player count");
    h.link = hud::failed;
    std::strcpy(h.message, "The server is full.");
    c = hud::card(h);
    check(c.shown && !c.busy && !c.live && c.title == "COULDN'T JOIN" && c.detail == "The server is full." && c.tone == hud::Tone::poor,
          "a refused join says why");
    h.wasConnected = 1;
    check(hud::card(h).title == "CONNECTION LOST", "after being in it's a lost connection");
    h.message[0] = 0;
    check(!hud::card(h).detail.empty(), "a failure is never without words");
    h.link = hud::disconnected;
    std::strcpy(h.message, "You left the server.");
    check(hud::card(h).title == "LEFT SIXM ONLINE" && hud::card(h).detail == "You left the server.", "left");

    // The key hint: 12 s after joining, with the bindings in effect.
    h = {};
    h.link = hud::connected;
    h.chatKey = keys::defaultChatKey;
    h.playersKey = keys::defaultPlayersKey;
    h.hintAt = 10000;
    voice::StatusRecord v{};
    v.serverVoice = 1;
    auto list = hud::hints(h, &v);
    check(list.size() == 4 && list[0].key == "F8" && list[0].label == "SixM Menu" && list[1].key == "Y" && list[1].label == "Chat" &&
              list[2].key == "PgUp" && list[2].label == "Players" && list[3].key == "N" && list[3].label == "Push to talk",
          "F8 SixM Menu, Y Chat, PgUp Players, N Push to talk");
    h.chatKey = 0x21;
    h.playersKey = 0x59;
    v.settings.pttKey = 'B';
    list = hud::hints(h, &v);
    check(list[1].key == "PgUp" && list[2].key == "Y" && list[3].key == "B", "the hint shows the keys the player chose");
    v.settings.mode = voice::Mode::open;
    check(hud::hints(h, &v).size() == 3 && hud::hints(h, nullptr).size() == 3, "no push to talk without it");
    check(!hud::hintShown(h, 9999) && hud::hintShown(h, 10000) && hud::hintShown(h, 21999) && !hud::hintShown(h, 22000),
          "the hint shows 12 s");
    h.link = hud::spawning;
    check(!hud::hintShown(h, 10500), "only while in");
}

void icons() {
    using hud::MicIcon;
    const auto plain = hud::microphone(MicIcon::plain, 0xF2F2F2), slashed = hud::microphone(MicIcon::slashed, 0xB3B3B3, 0xE5484D);
    check(plain.w == 128 && plain.h == 128 && plain.rgba.size() == 128u * 128u * 4u, "128 x 128 RGBA");
    check(plain.alphaAt(0, 0) == 0 && plain.alphaAt(127, 0) == 0 && plain.alphaAt(0, 127) == 0, "transparent corners");
    const auto capsule = plain.at(64, 40);
    check(capsule[3] == 255 && capsule[0] == 0xF2, "the capsule is solid, in its colour");
    check(plain.alphaAt(64, 112) == 255 && plain.alphaAt(33, 70) == 255, "the base and the holder are drawn");
    check(plain.alphaAt(64, 79) == 0, "open between the capsule and the holder");
    // The slash (22,16)-(106,112) crosses the capsule at about (50,48): red there, and only there.
    const auto onSlash = slashed.at(50, 48);
    check(onSlash[3] == 255 && onSlash[0] == 0xE5 && onSlash[1] == 0x48, "the slash is red");
    check(plain.at(50, 48)[0] == 0xF2, "no slash on the plain one");
    // PNG: signature, IHDR, and the IEND chunk's well-known CRC; the stored deflate stream ends in an Adler-32.
    const auto png = hud::encodePng(plain);
    const unsigned char sig[] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    check(png.size() > 128u * 128u * 4u && std::memcmp(png.data(), sig, 8) == 0, "PNG signature");
    check(std::memcmp(png.data() + 12, "IHDR", 4) == 0 && png[16 + 3] == 128 && png[20 + 3] == 128 && png[24] == 8 && png[25] == 6,
          "IHDR: 128 x 128, 8-bit RGBA");
    const unsigned char iend[] = {0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xAE, 0x42, 0x60, 0x82};
    check(std::memcmp(png.data() + png.size() - 12, iend, 12) == 0, "IEND with its CRC");
    const unsigned char ihdrCrc[] = {png[29], png[30], png[31], png[32]};
    const auto crc = larp::hud::png_detail::crc(png.data() + 12, 17) ^ 0xFFFFFFFFu;
    check(ihdrCrc[0] == (crc >> 24) && ihdrCrc[3] == (crc & 0xFF), "IHDR CRC");
    // The race circle's soft ring (0.2.43): a soft band at 84% of the radius, a faint wash inside, clear edges.
    const auto ring = hud::softRing(0xF2C230);
    check(ring.w == 256 && ring.h == 256 && ring.rgba.size() == 256u * 256u * 4u, "ring: 256 x 256 RGBA");
    check(ring.alphaAt(0, 0) == 0 && ring.alphaAt(255, 128) == 0 && ring.alphaAt(128, 0) == 0, "ring: clear at the edges");
    const int band = 128 + int(.84f * 128);
    check(ring.alphaAt(band, 128) >= 240 && ring.at(band, 128)[0] == 0xF2 && ring.at(band, 128)[1] == 0xC2, "ring: the band, in its colour");
    check(ring.alphaAt(128, 128) > 0 && ring.alphaAt(128, 128) <= 32, "ring: a faint wash in the middle");
    int steps = 0;
    for (int x = 128; x < 255; ++x) steps += std::abs(int(ring.alphaAt(x + 1, 128)) - int(ring.alphaAt(x, 128))) > 40;
    check(steps == 0, "ring: no hard edge anywhere along a radius");
    // Heat vision's spots of light.
    const auto spot = hud::softSpot(0xFFF6E8, 0xFF7A4A, .62f);
    check(spot.w == 64 && spot.alphaAt(32, 32) >= 250 && spot.at(32, 32)[2] > 200 && spot.at(60, 32)[2] == 0x4A, "spot: bright in the middle, its own colour outside");
    check(spot.alphaAt(0, 0) == 0 && spot.alphaAt(63, 32) < 8 && spot.alphaAt(32, 0) < 8, "spot: nothing at its edge");
    const auto ringPng = hud::encodePng(ring);
    check(ringPng.size() > 256u * 256u * 4u && std::memcmp(ringPng.data(), sig, 8) == 0 &&
              std::memcmp(ringPng.data() + ringPng.size() - 12, iend, 12) == 0,
          "ring: a PNG of several stored blocks");
}

void failure() {
    check(client::failureText("join rejected: 7", false) == "The server is full.", "a full server");
    check(client::failureText("join rejected: 1", false).find("different SixM version") != std::string::npos, "an old client");
    check(client::failureText("join rejected: the server requires TLS (use --tls-pin)", false).find("secure") != std::string::npos,
          "TLS required");
    check(client::failureText("join rejected: the server needs game build 1.0.2.1", false) == "The server needs game build 1.0.2.1",
          "the server's own explanation, as a sentence");
    check(client::failureText("connection refused", false).find("offline") != std::string::npos, "nobody at the address");
    check(client::failureText("connection closed or timed out", true) == "The connection to the server timed out.", "lost while in");
    check(client::failureText("TLS: the server's key sha256/x does not match the pin sha256/y", false).find("identity") != std::string::npos,
          "a changed server key");
    const auto other = client::failureText("unexpected server record", true);
    check(other.find("lost") != std::string::npos && other.find("unexpected server record") != std::string::npos,
          "anything else keeps the client's words");
    check(client::rejectReasonText(42).find("42") != std::string::npos, "an unknown code is named");
}

void bindings() {
    check(keys::name(0x0D) == "Enter" && keys::name('Z') == "Z" && keys::name(0x77) == "F8" && keys::name(0x21) == "PgUp" && keys::name(0x64) == "Num 4" &&
              keys::name(0x05) == "Mouse 4" && keys::name(0xE9) == "Key 0xE9",
          "key names");
    std::string why;
    check(keys::check(keys::Bindings{}, 'N', &why) && why.empty(), "the defaults are fine");
    check(!keys::check({0x77, 0x21}, 'N', &why) && why.find("SixM Menu") != std::string::npos, "F8 is the menu's");
    check(!keys::check({0x59, 0x21}, 0x21, &why) && why.find("push-to-talk") != std::string::npos, "not the push-to-talk key");
    check(!keys::check({0x21, 0x21}, 'N', &why), "two different keys");
    check(!keys::check({0x1B, 0x21}, 0, &why) && !keys::check({0x71, 0x21}, 0, &why) && !keys::check({0, 0x21}, 0, &why), "Esc, F2, none");
    check(!keys::check({'T', 0x21}, 'N', &why) && why.find("Y or PgUp") != std::string::npos,
          "only Y and PgUp reach the pages: the host link forwards no other typing");
    check(!keys::check({0x0D, 0x21}, 'N', &why), "Enter is the game's confirm key and the F8 menu's select, never chat");
    check(!keys::check({0x76, 0x21}, 'N', &why), "F7 is Larp's first-person view");
    check(keys::check({0x21, 0x59}, 'N', &why), "swapped: chat on PgUp, the player list on Y");
    const keys::Bindings b{0x21, 0x59};
    check(keys::parse(keys::serialize(b)) == b, "keys.cfg round trip");
    check(keys::parse("chat=27\nplayers=13\n") == keys::Bindings{}, "a reserved key in the file is ignored (then a clash: defaults)");
    check(keys::parse("chat=90\n") == keys::Bindings{}, "a key the game doesn't pass (Z) is ignored");
    check(keys::parse("chat=33\nplayers=33\n") == keys::Bindings{}, "a clash falls back to the defaults");
    check(keys::parse("# x\r\nchat=abc\r\nplayers=999\r\nother=1\r\n") == keys::Bindings{}, "junk is ignored");
}

void link() {
    client::SessionStatus status;
    client::RttTracker rtt;
    client::HudLink hl;
    keys::Bindings k{0x21, 0x0D};
    auto h = hl.make(status, rtt, 1000, k);
    check(h.link == hud::connecting && h.pingState == 0 && h.pingMs == -1 && !h.hintAt && h.chatKey == 0x21 && !h.wasConnected,
          "connecting: no ping, no hint");
    status.joined(7, false);
    status.login(true);  // not spawn gated: connected
    rtt.sent(5, 1000);
    rtt.reply(5, 1042);
    h = hl.make(status, rtt, 1100, k);
    check(h.link == hud::connected && h.pingState == 1 && h.pingMs == 42 && h.hintAt == 1100 && h.wasConnected, "in: ping and hint");
    h = hl.make(status, rtt, 5000, k);
    check(h.hintAt == 1100, "the hint starts once");
    // 0.2.41.1: a death and the respawn's re-admission keep the session card on CONNECTED (no joining card).
    const auto ev = [](const char *name, const char *data) {
        return std::string("{\"t\":\"event\",\"name\":\"") + name + "\",\"script\":false,\"data\":" + data + "}";
    };
    {
        client::SessionStatus rp;
        rp.joined(7, true);
        rp.login(true);
        rp.notice(ev("session.spawned", R"({"entity":"7","selection":"31"})"));
        rp.notice(ev("player.died", R"({"cause":"fall"})"));
        rp.notice(R"({"t":"event","name":"player.respawned","script":true,"data":{"revived":true}})");
        rp.notice(ev("player.respawned", R"({"revived":"true"})"));
        check(rp.respawning(), "a script or malformed flag cannot clear pending respawn");
        rp.notice(ev("player.respawned", R"({"health":35,"revived":true})"));
        check(!rp.respawning() && rp.state() == client::Link::connected &&
              rp.json(0,rtt).find("\"selection\":\"31\"") != std::string::npos,
              "revived in place, still connected without another admission");
        rp.notice(ev("session.loading", R"({"phase":"world"})"));
        check(rp.state() == client::Link::synchronising_world, "in-place revival cannot hide a later world reload");
    }
    status.notice(ev("player.died", R"({"cause":"game"})"));
    status.notice(ev("session.loading", R"({"phase":"world"})"));
    status.notice(ev("player.respawned", R"({"health":100})"));
    status.notice(ev("session.spawn_target", R"({"selection":"35"})"));
    h = hl.make(status, rtt, 5100, k);
    check(h.link == hud::connected && hud::card(h).title == "CONNECTED" && hud::card(h).live && !hud::card(h).busy,
          "dying and respawning: still CONNECTED");
    // r3 review fix 5: connected and nothing heard for a few seconds: the card says so, with words, still busy.
    h = hl.make(status, rtt, 5200, k, true);
    auto trouble = hud::card(h);
    check(h.link == hud::reconnecting && trouble.shown && trouble.busy && trouble.explain && !trouble.live &&
              trouble.title == "RECONNECTING" && trouble.detail == client::HudLink::troubleText && status.state() == client::Link::connected,
          "r3: a connection problem: RECONNECTING with its words; the session itself stays connected");
    h = hl.make(status, rtt, 5300, k);
    check(h.link == hud::connected && hud::card(h).title == "CONNECTED" && std::string(h.message).empty(),
          "r3: heard again: CONNECTED, the words gone");
    status.end(true, client::failureText("connection closed or timed out", hl.wasConnected()));
    h = hl.make(status, rtt, 6000, k, true);  // troubled after the end: the end wins
    check(h.link == hud::failed && h.pingState == 0 && std::string(h.message) == "The connection to the server timed out." &&
              hud::card(h).title == "CONNECTION LOST",
          "a lost connection, with its reason");
    char small[8];
    client::HudLink::copy(small, sizeof(small), "ab\xC3\xA9\xC3\xA9\xC3\xA9");
    check(std::string(small) == "ab\xC3\xA9\xC3\xA9", "text is cut between characters");
}
// Player name tags: who is heard talking, the text size at every resolution, and how far tags reach.
void tags() {
    voice::StatusRecord s{};
    s.players[0] = {7, 1001, voice::talking | voice::heard, 80, 120};
    s.players[1] = {8, 1002, voice::microphone, 0, 300};
    s.players[2] = {9, 1003, voice::talking | voice::microphone, 0, 0};  // talking out of earshot: the server's flag only
    s.players[3] = {10, 0, voice::talking | voice::heard, 60, 80};       // heard, its character not known yet
    check(hud::speaking(&s, 0, 1001) && !hud::speaking(&s, 0, 1002) && !hud::speaking(&s, 0, 1004), "speaking by character entity");
    check(hud::speaking(&s, 7, 0) && hud::speaking(&s, 10, 0) && !hud::speaking(&s, 8, 0), "speaking by player id");
    check(hud::speaking(&s, 10, 5555), "the player id finds them when the entity does not");
    check(!hud::speaking(&s, 9, 1003), "talking out of earshot (no heard flag): no microphone on the tag");
    check(!hud::speaking(nullptr, 7, 1001) && !hud::speaking(&s, 0, 0), "no voice status or nobody named: not speaking");
    s.players[0].player = 0;
    check(!hud::speaking(&s, 0, 1001), "an empty slot is nobody");
    for (const float h : {720.f, 1080.f, 1440.f}) {
        const float px = 1.f / h;
        for (const double m : {0.0, 5.0, 20.0, 40.0, 60.0}) {
            const float size = hud::tagTextSize(m, px);
            check(size * h >= 10.f - 1e-3f && size >= .013f - 1e-6f && size <= .021f + 1e-6f, "tag text 10 px or more, within the band");
        }
        check(hud::tagTextSize(2, px) > hud::tagTextSize(40, px), "nearer tags are larger");
    }
    check(hud::tagTextSize(5, 1.f / 1080) * 1080 > 20, "up close the name is about 22 px at 1080p");
    // The client's default reach (client/main.cpp tagRange 50): full up to 42 m, gone at 50 m.
    check(playerTagOpacity(.5f, .5f, 42, 50) == 1 && playerTagOpacity(.5f, .5f, 46, 50) == .5f && playerTagOpacity(.5f, .5f, 50, 50) == 0,
          "tags reach 50 m and fade over the last 8 m");
    // 0.2.41: the tag sits on the head bone read each frame, smoothed, and holds through a flicker of the visibility check.
    check(usableHead(0, 0, 1, 0, .05f, 1.65f) && !usableHead(0, 0, 1, 0, 0, 1) && !usableHead(0, 0, 1, 0, 0, 4) &&
              !usableHead(0, 0, 1, NAN, 0, 1.6f),
          "a head bone counts only near the body (a missing bone reads as the root)");
    check(usableHead(0, 0, 1, .7f, 0, 1.05f), "a player lying down still has a usable head");
    TagAnchor a;
    a.follow(0, 0, 2, 1000);
    check(a.x == 0 && a.z == 2, "the first point is taken as it is");
    a.follow(0, 0, 2.1f, 1040);
    check(a.z > 2.f && a.z < 2.1f, "a head bob is smoothed");
    for (std::uint64_t t = 1080; t <= 1400; t += 40) a.follow(0, 0, 2.1f, t);
    check(std::abs(a.z - 2.1f) < 1e-3f, "and caught up within a few frames");
    a.follow(5, 0, 2.1f, 1440);
    check(a.x == 5, "a jump of over 2 m starts at the new point");
    a.follow(5.5f, 0, 2.1f, 3000);
    check(a.x == 5.5f, "a tag shown again starts at its player");
    check(tagShown(1000, 1000) && tagShown(1000, 1400) && !tagShown(1000, 1401) && !tagShown(0, 50),
          "an occlusion or off-screen reading hides the tag only after 400 ms");
}

// SixM Online keeps the game's minimap shown in gameplay (0.2.40) and gives it back to the game otherwise.
void minimapKeeper() {
    namespace mm = larp::minimap;
    check(mm::showOverrideNative == 0xA1EA197B49682366ull && mm::gameBuild == 1794606036u, "the native and the build it was read on");
    mm::Moment play{};
    play.online = true; play.build = mm::gameBuild; play.inWorld = true; play.control = true;
    check(mm::wanted(play), "gameplay in a SixM Online session: shown");
    auto with = [&](auto change) { mm::Moment m = play; change(m); return mm::wanted(m); };
    check(!with([](mm::Moment &m) { m.online = false; }), "story mode or another profile: the game decides");
    check(!with([](mm::Moment &m) { m.build = 1; }), "another game build: never called");
    check(!with([](mm::Moment &m) { m.inWorld = false; }), "loading screen, player switch or faded screen: hidden by the game");
    check(!with([](mm::Moment &m) { m.cutscene = true; }), "cutscene: hidden by the game");
    check(with([](mm::Moment &m) { m.control = false; }), "IS_PLAYER_CONTROL_ON reads false in normal play on this build: still shown");
    check(!with([](mm::Moment &m) { m.creator = true; }), "character creator: hidden by the game");
    check(!with([](mm::Moment &m) { m.menu = true; }), "the pause menu or its map: no minimap over it");
    check(!with([](mm::Moment &m) { m.hidden = true; }), "[client.hud] hide = minimap: the game's own rule");

    mm::Keeper k;
    check(k.step(false, 0) == mm::Call::none && !k.shown(), "nothing set, nothing to give back");
    check(k.step(true, 1000) == mm::Call::show && k.shown(), "shown at once");
    check(k.step(true, 1500) == mm::Call::none, "a sticky flag: not every frame");
    check(k.step(true, 2000) == mm::Call::show, "re-asserted once a second (a game script may clear it)");
    check(k.step(false, 2100) == mm::Call::release && !k.shown(), "a cutscene gives it back once");
    check(k.step(false, 2200) == mm::Call::none, "and only once");
    check(k.step(true, 2300) == mm::Call::show, "gameplay again: shown at once, not after the second");
    k.failed();
    check(k.off() && !k.shown() && k.step(true, 9000) == mm::Call::none && k.step(false, 9100) == mm::Call::none,
          "a call that did not return: off for the session, no more calls");
    k.reset();
    check(!k.off() && k.step(true, 9200) == mm::Call::show, "a new session tries again");
}
}  // namespace

// A join that stands still (a new game's first story mission, a long cutscene): the card says what helps, not before
// the time a normal load takes, and never once the player has been in.
void stuckEntering() {
    client::SessionStatus status;
    client::RttTracker rtt;
    client::HudLink link;
    keys::Bindings keys{};
    status.joined(7, true);
    (void)status.login(true);
    (void)status.notice(R"({"t":"event","script":false,"name":"session.loading","data":{"phase":"world"}})");
    auto h = link.make(status, rtt, 1000, keys);
    check(hud::card(h).title == "JOINING SESSION" && !hud::card(h).explain, "a normal load says nothing more");
    h = link.make(status, rtt, 1000 + client::HudLink::stuckMs - 1, keys);
    check(!hud::card(h).explain, "not a moment early");
    h = link.make(status, rtt, 1000 + client::HudLink::stuckMs, keys);
    check(hud::card(h).explain && hud::card(h).detail == words::table[words::linkFreeRoam].english, "stuck: load a free-roam save");
    check(words::set(words::current(), "link.free_roam", "Gioco libero"), "translated");
    check(hud::card(h).detail == "Gioco libero", "in the server's language");
    words::current() = {};
}

// The words a server replaces (online.texts): what reaches the HUD, what never does, and the shipped languages' keys.
void hudWords(const std::string &source) {
    using namespace sixm::words;
    HudWords w{};
    check(std::string(word(deathDied)) == "You died" && word(deathKilled, "{name}", "Ada") == "Ada killed you", "SixM's own words");
    check(client::applyTexts(R"({"name":"online.texts","data":{"death.killed":"{name} ti ha ucciso","mic.talking":"PARLI","mic.hold":"TIENI {key}","nope":"x","link.lost":7,"hint.menu":"~r~Menu\nSixM"}})", w), "taken");
    current() = w;
    check(word(deathKilled, "{name}", "{name}") == "{name} ti ha ucciso", "a player called {name} is only a name");
    check(hud::micCaption(hud::Mic::talking, nullptr) == "PARLI" && std::string(word(linkLost)) == "CONNECTION LOST", "the HUD says it; not text: English");
    check(std::string(word(hintMenu)) == "Menu SixM", "colour codes and line breaks are cleaned");
    check(!client::applyTexts(R"({"name":"online.texts","data":{"death.killed":"{name} ti ha ucciso","mic.talking":"PARLI","mic.hold":"TIENI {key}","hint.menu":"Menu SixM"}})", w), "the same words: nothing to write");
    check(!client::applyTexts(R"({"name":"online.chat","data":{"text":"\"online.texts\""}})", w), "a chat line is not the event");
    std::string longer(200, 'a');
    longer[94] = '\xC3', longer[95] = '\xA9';
    check(client::applyTexts("{\"name\":\"online.texts\",\"data\":{\"death.died\":\"" + longer + "\"}}", w) && std::strlen(w.text[deathDied]) == 94 &&
              !w.text[micTalking][0], "cut at a whole character; a word left out goes back to English");
    HudWords other = w;
    other.pid = 3;
    check(!usable(other, 4) && usable(other, 3), "only this game's record");
    // One server's words end with its client; the next one's are its own, the joining panel's too.
    struct Channel {
        const HudWords *record{};
        bool available(std::uint32_t) const { return record != nullptr; }
        bool read(std::uint32_t, HudWords &out) const { return record ? (out = *record, true) : false; }
    } channel;
    HudWords italian{}, none{};
    italian.pid = none.pid = 3;
    check(words::set(italian, "link.connecting", "COLLEGAMENTO"), "set");
    channel.record = &italian;
    follow(channel, 3);
    check(std::string(word(linkConnecting)) == "COLLEGAMENTO", "the client's words");
    channel.record = &none;
    follow(channel, 3);
    check(std::string(word(linkConnecting)) == "CONNECTING", "the next client starts with none");
    channel.record = &italian;
    follow(channel, 3);
    channel.record = nullptr;
    follow(channel, 3);
    check(std::string(word(linkConnecting)) == "CONNECTING", "no client: SixM's own");
    {   // What the game's log says about it: one line for each change, none while nothing changes or outside a session.
        int said = -1;
        check(followedLine(follow(channel, 3), said).empty(), "no session: no line");
        channel.record = &none;
        check(followedLine(follow(channel, 3), said).find("replaces no word") != std::string::npos, "a record without words is named");
        check(followedLine(follow(channel, 3), said).empty(), "once");
        channel.record = &italian;
        check(followedLine(follow(channel, 3), said) == "SixM words: 1 of " + std::to_string(unsigned(wordCount)) + " from the server", "how many came");
        check(followedLine(follow(channel, 3), said).empty(), "once");
        HudWords newer = italian;
        newer.version = HudWords::currentVersion + 1;
        channel.record = &newer;
        check(followedLine(follow(channel, 3), said).find("another version") != std::string::npos, "a record of another version is named");
        check(followedLine(Followed::busy, said).empty(), "a read the writer held up changes nothing");
        channel.record = nullptr;
        check(followedLine(follow(channel, 3), said).find("gone") != std::string::npos, "and that it went");
    }
    {   // The game module can't run here: its order is read from the source.
        std::ifstream file(source + "/adapters/larp/vicehook_callback.cpp", std::ios::binary);
        const std::string code{std::istreambuf_iterator<char>(file), {}};
        const auto draw = code.find("bool draw(const CharacterCapture &capture)"), read = code.find("readWords(", draw), panel = code.find("panel.draw(", draw);
        check(draw != std::string::npos && read < panel, "the words are read before the joining panel is drawn");
    }
    current() = {};
    // Every key of the shipped languages is one the game knows, and each language has them all.
    std::ifstream in(source + "/server/examples/online.texts/config.toml");
    std::string line;
    int languages = 0, known = 0;
    while (std::getline(in, line)) {
        if (line.rfind("[languages.", 0) == 0) { check(!languages || known == int(wordCount), "a complete language"); ++languages; known = 0; }
        if (!languages || line.empty() || line[0] != '"') continue;
        const auto key = line.substr(1, line.find('"', 1) - 1);
        const auto text = line.substr(line.find("= \"") + 3);
        check(words::set(other, key, "x"), key.c_str());
        check(text.size() <= HudWords::textBytes, "short enough");
        ++known;
    }
    check(languages == 6 && known == int(wordCount), "six languages, all complete");
}

int main(int argc, char **argv) try {
    if (argc < 2) return 2;
    const std::string suite = argv[1];
    if (suite == "panel") panel();
    else if (suite == "card") card();
    else if (suite == "icons") icons();
    else if (suite == "failure") failure();
    else if (suite == "bindings") bindings();
    else if (suite == "link") link();
    else if (suite == "tags") tags();
    else if (suite == "minimap") minimapKeeper();
    else if (suite == "stuck") stuckEntering();
    else if (suite == "words" && argc == 3) hudWords(argv[2]);
    else return 2;
    std::cout << "passed hud-" << suite << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
