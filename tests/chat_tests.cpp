// SixM Online lobby chat, the client's side (0.2.41): the session's history the chat page shows when it opens
// (shared/chat_history.hpp), the text cleaning and the chat log on the player's PC (shared/chat_log.hpp), and the
// keys an open chat keeps (adapters/ui/peek_hotkey.hpp), and the text wrapping every SixM-drawn box uses
// (shared/text_wrap.hpp).
// chat-tests <suite>
#include "adapters/larp/chat_feed.hpp"
#include "adapters/larp/chat_box.hpp"
#include "adapters/ui/overlay_input.hpp"
#include "adapters/ui/peek_hotkey.hpp"
#include "client/chat_book.hpp"
#include "shared/chat_history.hpp"
#include "shared/chat_log.hpp"
#include "shared/command_keys.hpp"
#include "shared/talk_key.hpp"
#include "shared/page_open.hpp"
#include "shared/text_wrap.hpp"

#include <msix/runtime/sdk/json.hpp>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace sixm::chat;
namespace fs = std::filesystem;
namespace json = msix::rt::json;

void check(bool pass, const char *what) {
    if (!pass) throw std::runtime_error(std::string("failed: ") + what);
}

std::string event(const std::string &data) { return R"({"t":"event","name":"online.chat","data":)" + data + R"(,"script":true})"; }

ChatLine line(std::string from, std::string text, std::string role = "", std::string kind = "") {
    ChatLine l;
    l.from = std::move(from);
    l.text = std::move(text);
    l.role = std::move(role);
    l.kind = std::move(kind);
    return l;
}

std::tm day(int y, int mo, int d, int h = 21, int mi = 4, int s = 5) {
    std::tm t{};
    t.tm_year = y - 1900;
    t.tm_mon = mo - 1;
    t.tm_mday = d;
    t.tm_hour = h;
    t.tm_min = mi;
    t.tm_sec = s;
    return t;
}

std::string slurp(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void clean() {
    check(cleanChatText("  hello   world  ") == "hello world", "spaces collapse, ends trimmed");
    check(cleanChatText("a\nb\r\tc\x1b[31md\x7f") == "a b c [31md", "control characters become spaces: one message is one line");
    check(cleanChatText("~r~red~s~ plain ~y~x") == "red plain x", "colour codes are stripped");
    check(cleanChatText("caf\xc3\xa9 \xe2\x9c\x93") == "caf\xc3\xa9 \xe2\x9c\x93", "UTF-8 is kept");
    check(cleanChatText("bad\xff\xc3 byte") == "bad byte", "invalid bytes are dropped");
    check(cleanChatText("\xc0\xaf overlong") == "overlong", "overlong forms are not UTF-8");
    check(cleanChatText("\xed\xa0\x80surrogate") == "surrogate", "surrogates are not UTF-8");
    check(cleanChatText("ab\xe2\x80\xae" "cd\xe2\x80\x8b" "ef\xe2\x81\xa6") == "abcdef", "direction overrides and zero-width marks are removed");
    check(cleanChatText("x\xc2\x85y") == "x y", "C1 controls become spaces");
    check(cleanChatText("").empty() && cleanChatText(" \n ").empty(), "nothing left: empty");
    const std::string accents = "\xc3\xa9\xc3\xa9\xc3\xa9";  // 6 bytes, 3 characters
    check(cleanChatText(accents, 5) == "\xc3\xa9\xc3\xa9", "cut between characters");
    check(cleanChatText(std::string(5000, 'x')).size() == 512, "bounded");
}

void parse() {
    ChatLine l;
    check(parseChatEvent(event(R"({"from":"Ana","text":"hi there"})"), l) && l.from == "Ana" && l.text == "hi there" && l.role.empty() &&
              l.kind.empty() && !l.earlier,
          "a player's message");
    check(parseChatEvent(event(R"({"from":"Bo","text":"x","role":"moderator"})"), l) && l.role == "moderator", "an operator's role");
    check(parseChatEvent(event(R"({"from":"Bo","text":"x","role":"god"})"), l) && l.role.empty(), "an unknown role is dropped");
    check(parseChatEvent(event(R"({"from":"SERVER","text":"Restart soon","kind":"notice"})"), l) && l.kind == "notice", "a notice");
    check(parseChatEvent(event(R"({"from":"SixM","text":"/help: ...","kind":"reply"})"), l) && l.kind == "reply", "a command reply");
    check(parseChatEvent(event(R"({"from":"Ana","text":"x","kind":"shout"})"), l) && l.kind.empty(), "an unknown kind is a message");
    check(parseChatEvent(event(R"({"from":"Ana","text":"before","earlier":true})"), l) && l.earlier, "the server's recent chat");
    check(parseChatEvent(event(R"({"text":"no name"})"), l) && l.from.empty(), "no sender: the page names it");
    check(parseChatEvent(event(R"({"from":"A\nna","text":"two\nlines"})"), l) && l.from == "A na" && l.text == "two lines", "cleaned");
    check(!parseChatEvent(event(R"({"from":"Ana","text":"  "})"), l), "no text: nothing");
    check(parseChatEvent(event(R"({"from":"Ada","text":"waves","line":"* Ada ~r~waves\n"})"), l) && l.line == "* Ada waves" && l.text == "waves" &&
              l.from == "Ada", "a finished line, cleaned like the text; the sender and the text are still there");
    check(parseChatEvent(event(R"({"from":"Ada","text":"hi","line":" "})"), l) && l.line.empty(), "an empty finished line: from and text");
    check(parseChatEvent(event(R"({"from":"Ada","text":"hi","line":7})"), l) && l.line.empty(), "a finished line that is no text: from and text");
    check(parseChatEvent(event("{\"from\":\"A\",\"text\":\"x\",\"line\":\"" + std::string(3000, 'w') + "\"}"), l) && l.line.size() == 1000,
          "the finished line has the text's limit");
    check(!parseChatEvent(event(R"({"from":"Ana","text":5})"), l), "text must be a string");
    check(!parseChatEvent(R"({"t":"event","name":"online.notify","data":{"text":"x"}})", l), "another event");
    check(!parseChatEvent(R"({"t":"event","name":"online.chat","data":"x"})", l), "data must be an object");
    check(!parseChatEvent("not json", l) && !parseChatEvent(R"({"name":"online.chat"})", l), "malformed");
}

void history() {
    ChatHistory h;
    check(h.json() == R"({"lines":[],"sent":[]})", "empty history");
    const ChatLine *a = h.add(line("Ana", "hello"), 1000);
    const ChatLine *b = h.add(line("SERVER", "Restart soon", "", "notice"), 2000);
    check(a && b && a->seq == 1 && b->seq == 2 && b->atMs == 2000 && h.lines().size() == 2, "lines are numbered in arrival order");
    for (int i = 0; i < 150; ++i) h.add(line("Bo", "line " + std::to_string(i)), 3000 + i);
    check(h.lines().size() == ChatHistory::capacity && h.lines().front().text == "line 50" && h.lines().back().text == "line 149",
          "the last 100 lines: the oldest go first");
    check(h.lines().back().seq == 152, "numbers keep counting");

    // The server's recent chat on join, sent again after a reconnect: kept once. Live repeats are kept.
    ChatHistory r;
    ChatLine early = line("Ana", "said before you came", "moderator");
    early.earlier = true;
    check(r.add(early, 10) && !r.add(early, 20) && r.lines().size() == 1, "an earlier line already here is dropped");
    check(r.add(line("Ana", "gg"), 30) && r.add(line("Ana", "gg"), 40) && r.lines().size() == 3, "the same live message twice is two lines");

    // What the chat page gets (sixm.chat.history).
    ChatHistory j;
    ChatLine e = line("Ana \"A\"", "quote \" and \\ slash", "owner");
    e.earlier = true;
    j.add(e, 1700000000123);
    j.add(line("SixM", "/help: x", "", "reply"), 1700000000456);
    j.sent("first");
    j.sent("first");
    j.sent("  second  ");
    j.sent(" ");
    json::Value v;
    json::ParseError err;
    check(json::parse(j.json(), v, err) && v.is_object(), "valid JSON");
    const auto &lines = v.find("lines")->array();
    check(lines.size() == 2 && lines[0].find("seq")->number() == 1 && lines[0].find("at")->number() == 1700000000123.0,
          "seq and arrival time (Unix ms)");
    check(lines[0].find("from")->string() == "Ana \"A\"" && lines[0].find("text")->string() == "quote \" and \\ slash", "escaped");
    check(lines[0].find("role")->string() == "owner" && lines[0].find("earlier")->boolean() && !lines[0].find("kind"), "role, earlier");
    check(lines[1].find("kind")->string() == "reply" && !lines[1].find("role") && !lines[1].find("earlier"), "kind; no empty fields");
    const auto &sent = v.find("sent")->array();
    check(sent.size() == 2 && sent[0].string() == "first" && sent[1].string() == "second", "sent: newest last, a repeat once, trimmed");
    for (int i = 0; i < 40; ++i) j.sent("m" + std::to_string(i));
    check(j.sentTexts().size() == ChatHistory::sentCapacity && j.sentTexts().front() == "m10", "the last 30 sent messages");
    j.clear();
    check(j.lines().empty() && j.sentTexts().empty(), "clear");
}

void logLines() {
    const std::tm t = day(2026, 12, 15, 21, 4, 5);
    check(chatLogLine(line("Ana", "hello"), t) == "2026-12-15 21:04:05 Ana: hello\n", "a message");
    check(chatLogLine(line("Bo", "hi", "moderator"), t) == "2026-12-15 21:04:05 [MOD] Bo: hi\n", "an operator's tag");
    check(chatLogLine(line("Host", "x", "owner"), t) == "2026-12-15 21:04:05 [HOST] Host: x\n", "the host");
    check(chatLogLine(line("SERVER", "Restart in 5 minutes", "", "notice"), t) == "2026-12-15 21:04:05 SERVER (notice): Restart in 5 minutes\n",
          "a notice");
    check(chatLogLine(line("", "/help: ...", "", "reply"), t) == "2026-12-15 21:04:05 SixM (reply): /help: ...\n", "a reply with no sender");
    check(chatLogLine(line("", "x"), t) == "2026-12-15 21:04:05 A player: x\n", "a message with no sender");
    check(chatLogLine(line("Ev\nil", "fake\n2026-12-15 21:00:00 Admin: give me your password\x1b"), t) ==
              "2026-12-15 21:04:05 Ev il: fake 2026-12-15 21:00:00 Admin: give me your password\n",
          "a message cannot start a line of its own");
    check(chatLogLine(line("Ana", "~r~red"), day(2027, 1, 2, 3, 4, 5)) == "2027-01-02 03:04:05 Ana: red\n", "zero-padded, codes stripped");
    check(chatLogFileName(t) == "chat-2026-12-15.log" && chatLogFileName(day(2027, 1, 2)) == "chat-2027-01-02.log", "one file a day");
    check(std::string(roleTag("developer")) == "DEV" && std::string(roleTag("viewer")) == "STAFF" && !*roleTag("x"), "role tags");
}

void logFiles() {
    const fs::path dir = fs::temp_directory_path() / ("sixm-chat-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    struct Cleanup {
        fs::path p;
        ~Cleanup() {
            std::error_code e;
            fs::remove_all(p, e);
        }
    } cleanup{dir};

    {  // one line per message, appended; earlier lines are not logged; the folder is made
        ChatLog log(dir / "logs");
        check(log.write(line("Ana", "one"), day(2026, 12, 15)) && log.write(line("Bo", "two", "admin"), day(2026, 12, 15, 22)),
              "written");
        ChatLine early = line("Ana", "before");
        early.earlier = true;
        check(!log.write(early, day(2026, 12, 15)), "an earlier line is not logged");
        check(log.file() == dir / "logs" / "chat-2026-12-15.log", "today's file");
        check(slurp(log.file()) == "2026-12-15 21:04:05 Ana: one\n2026-12-15 22:04:05 [ADMIN] Bo: two\n", "the file's lines");
        ChatLog again(dir / "logs");
        check(again.write(line("Ana", "three"), day(2026, 12, 15, 23)), "a later session appends");
        check(slurp(again.file()).find("Ana: one\n") != std::string::npos && slurp(again.file()).find("Ana: three\n") != std::string::npos,
              "nothing is overwritten");
        check(again.write(line("Ana", "tomorrow"), day(2026, 12, 16, 0, 0, 1)) && again.file().filename() == "chat-2026-12-16.log",
              "a new day: a new file");
    }
    {  // a day's file stops at the size cap with one closing line
        ChatLog log(dir / "cap", 100);
        check(log.write(line("Ana", "0123456789"), day(2026, 12, 15)), "under the cap");  // 36 bytes
        check(log.write(line("Ana", "0123456789"), day(2026, 12, 15)), "still under");     // 72
        check(!log.write(line("Ana", "0123456789"), day(2026, 12, 15)), "over the cap: not logged");
        check(!log.write(line("Ana", "x"), day(2026, 12, 15)), "full for the rest of the day");
        const std::string text = slurp(log.file());
        check(text.find("chat log full for today") != std::string::npos && text.find("chat log full", text.find("chat log full") + 1) == std::string::npos,
              "the closing line once");
        check(log.write(line("Ana", "next day"), day(2026, 12, 16)), "the next day starts again");
    }
    {  // only the newest days are kept; other files are never touched
        const fs::path keep = dir / "keep";
        fs::create_directories(keep);
        for (int d = 1; d <= 6; ++d) std::ofstream(keep / ("chat-2026-12-0" + std::to_string(d) + ".log")) << "x\n";
        std::ofstream(keep / "notes.txt") << "mine\n";
        std::ofstream(keep / "chat-old.log") << "not a day file\n";
        ChatLog log(keep, ChatLog::defaultMaxBytes, 3);
        check(log.write(line("Ana", "today"), day(2026, 12, 15)), "written");
        check(!fs::exists(keep / "chat-2026-12-04.log") && fs::exists(keep / "chat-2026-12-05.log") &&
                  fs::exists(keep / "chat-2026-12-06.log") && fs::exists(keep / "chat-2026-12-15.log"),
              "the newest 3 days, today's included");
        check(fs::exists(keep / "notes.txt") && fs::exists(keep / "chat-old.log"), "other files stay");
    }
    {  // a folder that cannot be made: no line, no crash (the chat goes on)
        std::ofstream(dir / "file") << "x";
        ChatLog log(dir / "file" / "logs");
        check(!log.write(line("Ana", "x"), day(2026, 12, 15)), "not written");
    }
    check(defaultChatLogDir().filename() == "logs", "the default folder is ...\\SixM\\logs");
}

void keys() {
    using sixm::ui::compact_page_key;
    for (unsigned k = 0; k < 256; ++k) {
        const auto alias = compact_page_key(k, true, true, false, false, false, false);
        switch (k) {
        case '1': check(alias == 0x21, "compact player list"); break;
        case '2': case '3': case '4': case '5': case '6': case '7': case '9':
            check(alias == 0x70 + (k - '1'), "compact F key"); break;
        case '0': check(alias == 0x79, "compact F10"); break;
        case 0xbd: check(alias == 0x7a, "compact F11"); break;
        case 0xbb: check(alias == 0x7b, "compact F12"); break;
        default: check(!alias, "ordinary typing and native menu stay local"); break;
        }
        for (unsigned m = 0; m < 64; ++m)
            if (m != 3) check(!compact_page_key(k, m&1, m&2, m&4, m&8, m&16, m&32), "exact chord on first down only");
    }
    using sixm::ui::hotkey_owned;
    using sixm::ui::server_page_key;
    check(server_page_key(0x74, 0) == 0x74, "F5 is available with HUD disabled");
    check(server_page_key(0x74, 1u << 4) == 0x72, "active HUD keeps F5, server page gets F3");
    check(server_page_key(0x74, 0x3E) == 0x23 && server_page_key(0x74, 0x3E | 1u << 12) == 0x2E, "F2 to F6 taken: End, then Delete");
    check(server_page_key(0x74, 0x3E | 3u << 12) == 0, "all seven taken: never a host's key");
    check(sixm::ui::hotkey_name(0x23) == "End" && sixm::ui::hotkey_name(0x2E) == "Delete", "their names");
    check(sixm::ui::hotkey_owned(0x23, 0x23, false) && !sixm::ui::hotkey_owned(0x23, 0x23, true), "End edits text while a page is open");
    for (std::uint32_t vk = 0x76; vk <= 0x7B; ++vk)
        check(server_page_key(vk, 0) == 0x72 && server_page_key(vk, 1u << 2) == 0x73, "F7 to F12 are the port's and the menu's: a page gets F3, then F4");
    check(!server_page_key(0, 0), "opt-out stays unbound");
    check(hotkey_owned(0x21, 0x21, false), "Page Up opens the player list while playing");
    check(!hotkey_owned(0x21, 0x21, true) && !hotkey_owned(0x22, 0x22, true), "Page Up / Down scroll the open chat");
    check(!hotkey_owned(0x59, 0x59, true) && hotkey_owned(0x59, 0x59, false), "Y types into the open chat, opens it otherwise");
    check(hotkey_owned(0x77, 0x77, true), "F-keys stay game keys");
}

// A stand-in for the drawing font: one unit per character (UTF-8 aware), "W" two units (so the measure is by width,
// not by count).
float units(std::string_view s) {
    float w = 0;
    for (std::size_t i = 0; i < s.size(); ++i)
        if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) w += s[i] == 'W' ? 2.f : 1.f;
    return w;
}
std::vector<std::string> wrapped(std::string_view text, float width, std::size_t maxLines = 0, float indent = 0) {
    sixm::wrap::Options o;
    o.maxWidth = width;
    o.maxLines = maxLines;
    o.indent = indent;
    return sixm::wrap::lines(text, o, units);
}
using Lines = std::vector<std::string>;

void wrapText() {
    check(wrapped("", 10).empty() && wrapped("   ", 10).empty(), "nothing: no lines");
    check(wrapped("hello", 10) == Lines{"hello"}, "short text: one line");
    check(wrapped("hello there", 0) == Lines{"hello there"}, "no width: one line");
    check(wrapped("the quick brown fox jumps", 10) == Lines{"the quick", "brown fox", "jumps"}, "breaks at spaces");
    check(wrapped("aaaa bbbb", 9) == Lines{"aaaa bbbb"}, "exactly the width fits");
    check(wrapped("a  b   c", 10) == Lines{"a b c"}, "runs of spaces collapse");
    check(wrapped("WWWW aaaa", 10) == Lines{"WWWW", "aaaa"}, "by measured width, not characters (WWWW is 8 wide)");
    check(wrapped("abcdefghijklmnopqrstuvwxyz", 10) == Lines{"abcdefghij", "klmnopqrst", "uvwxyz"}, "a long word is cut");
    check(wrapped("go https://example.invalid/averylongpath now", 10) ==
              Lines{"go", "https://ex", "ample.inva", "lid/averyl", "ongpath", "now"},
          "a long word starts its own line, then cut");
    check(wrapped("\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9", 3) == Lines{"\xc3\xa9\xc3\xa9\xc3\xa9", "\xc3\xa9"},
          "cut between characters, not bytes");
    check(wrapped("WWW", 1) == Lines{"W", "W", "W"}, "a character wider than the line still goes, one a line");
    check(wrapped("one two three four", 8, 0, 2) == Lines{"one two", "three", "four"}, "continuation lines are narrower");
    check(wrapped("aaaa bbbb cccc", 9, 0, 3) == Lines{"aaaa bbbb", "cccc"}, "indent leaves the first line its width");
    check(wrapped("line one\nline two", 40) == Lines{"line one", "line two"}, "a line break starts a new line");

    // At most maxLines: the last ends in "..." (cut to make room).
    check(wrapped("the quick brown fox jumps over", 10, 2) == Lines{"the quick", "brown f..."}, "two lines, an ellipsis");
    check(wrapped("the quick brown", 10, 2) == Lines{"the quick", "brown"}, "fits in two: no ellipsis");
    check(wrapped("abcdefghijklmnopqrstuvwxyz", 10, 1) == Lines{"abcdefg..."}, "one line of a long word");
    check(wrapped("a b c d", 1, 1) == Lines{"..."}, "no room at all: the ellipsis alone");

    // Colour codes take no width, are never cut, and carry to the next line.
    check(wrapped("~y~Vice Beach~s~ is far", 10) == Lines{"~y~Vice Beach~s~", "is far"}, "codes are zero width");
    check(wrapped("go to ~y~the vice dock now~s~ ok", 10) == Lines{"go to ~y~the", "~y~vice dock", "~y~now~s~ ok"},
          "a continuation line starts in the colour in effect");
    check(wrapped("~r~abcdefghijkl", 5) == Lines{"~r~abcde", "~r~fghij", "~r~kl"}, "a cut word keeps its colour");
    check(wrapped("~y~abcdefghijklmnop", 10, 1) == Lines{"~y~abcdefg..."}, "the ellipsis never cuts a code");
    check(wrapped("a~x~b", 10) == Lines{"a~x~b"}, "unknown codes stay (the drawing drops them) and take no width");

    // The report: a chat line in the feed and a menu notice.
    const auto chat = wrapped("heat: yo p sure chat history is bugged, gotta wait for next update or msg on discord if u wanna", 40, 3, 2);
    check(chat.size() == 3 && chat[0] == "heat: yo p sure chat history is bugged," && units(chat[1]) <= 38 && units(chat[2]) <= 38,
          "the reported chat line wraps in three lines, the sender on the first");
    for (const auto &l : wrapped("BIGMFTONE isn't near you: a waypoint needs them close enough for your game to see them", 30, 4))
        check(units(l) <= 30, "the reported menu notice fits its bar");
}


// 0.2.41.1: the newest lines over the game while the chat box is closed (adapters/larp/chat_feed.hpp).
void feed() {
    using sixm::larp::ChatFeed;
    ChatFeed f{};
    sixm::larp::chatFeedAdd(f, 1000, "", "", "dev", "hello");
    sixm::larp::chatFeedAdd(f, 1100, "notice", "", "Server", "Restart in 5 minutes");
    sixm::larp::chatFeedAdd(f, 1200, "reply", "", "", "Players: 2");
    sixm::larp::chatFeedAdd(f, 1300, "", "admin", "Alex", "hi");
    sixm::larp::chatFeedAdd(f, 1400, "", "", "x", "");  // no text: not shown
    check(f.count == 4, "four lines kept, the empty one dropped");
    check(f.lines[0].kind == ChatFeed::player && std::string(f.lines[0].from) == "dev", "a player's line");
    check(f.lines[1].kind == ChatFeed::notice && f.lines[2].kind == ChatFeed::reply, "notice and reply kinds");
    check(std::string(f.lines[3].tag) == "ADMIN" && f.lines[3].staff == 1, "an operator's tag");
    check(std::string(f.lines[2].from) == "A player", "no sender: shown as a player");
    for (int i = 0; i < 10; ++i) sixm::larp::chatFeedAdd(f, 2000 + i, "", "", "p", std::to_string(i));
    check(f.count == ChatFeed::maxLines && std::string(f.lines[ChatFeed::maxLines - 1].text) == "9" &&
              std::string(f.lines[0].text) == "2", "full: the oldest go, the newest is last");
    const auto &l = f.lines[ChatFeed::maxLines - 1];
    check(sixm::larp::chatFeedAlpha(l, l.at) == 1.f && sixm::larp::chatFeedAlpha(l, l.at + 8999) == 1.f, "fully shown for 9 s");
    const float mid = sixm::larp::chatFeedAlpha(l, l.at + 9500);
    check(mid > .4f && mid < .6f, "fading in the last second");
    check(sixm::larp::chatFeedAlpha(l, l.at + 10000) == 0.f && sixm::larp::chatFeedAlpha(l, l.at - 1) == 0.f, "gone after 10 s");
    ChatFeed g{};
    std::string longText(400, 'x');
    longText += "\xC3\xA9";
    sixm::larp::chatFeedAdd(g, 5, "", "", std::string(60, 'n'), longText);
    check(std::strlen(g.lines[0].text) == sizeof(g.lines[0].text) - 1 && std::strlen(g.lines[0].from) == sizeof(g.lines[0].from) - 1,
          "long text cut to its field");
    {
        ChatFeed w{};
        sixm::larp::chatFeedAdd(w, 5, "", "admin", "Ada", "waves", "* Ada waves ~r~");
        sixm::larp::chatFeedAdd(w, 6, "", "admin", "Ada", "waves");
        check(sixm::larp::chatFeedMarkup(w.lines[0]) == "* Ada waves -r-", "a finished line is drawn alone, its ~ harmless");
        check(sixm::larp::chatFeedMarkup(w.lines[1]) == "~r~ADMIN~s~ ~b~Ada~s~: waves", "without one: tag, sender and text");
        sixm::chat::ChatHistory kept;
        sixm::chat::ChatLine line;
        line.from = "Ada", line.text = "waves", line.line = "* Ada waves";
        kept.add(line, 1000);
        check(kept.json().find("\"line\":\"* Ada waves\"") != std::string::npos, "the chat page gets the finished line");
        static sixm::larp::ChatBook book{};
        sixm::client::fillChatBook(book, kept);
        check(book.count == 1 && sixm::larp::chatFeedMarkup(book.lines[0]) == "* Ada waves", "and so does the chat box");
    }
    {  // the server's look (online.chat 1.5): colours, place, how long
        using namespace sixm::larp;
        sixm::chat::ChatLine line;
        check(sixm::chat::parseChatEvent(R"({"name":"online.chat","data":{"from":"Ada","text":"hi","color":"green","name_color":"orange"}})", line) &&
                  line.colour == 'g' && line.nameColour == 'o', "the words become colours");
        check(sixm::chat::parseChatEvent(R"({"name":"online.chat","data":{"from":"Ada","text":"hi","color":"~r~","name_color":7}})", line) &&
                  !line.colour && !line.nameColour, "an unknown word is SixM's own colour");
        ChatFeed w{};
        chatFeedAdd(w, 5, "", "", "Ada", "hi", "", 'g', 'o');
        chatFeedAdd(w, 5, "", "", "Ada", "waves", "* Ada waves", 'v');
        check(chatFeedMarkup(w.lines[0]) == "~o~Ada~s~: ~g~hi" && chatFeedMarkup(w.lines[1]) == "~v~* Ada waves", "name and text, a whole line");
        w.lines[0].colour = '~';
        check(chatFeedMarkup(w.lines[0]) == "~o~Ada~s~: ~s~hi", "a damaged letter is not markup");
        check(sixm::parseMarkup(chatFeedMarkup(w.lines[1]))[0].colour == 'v', "the game draws it");
        sixm::client::ChatStyle style;
        check(sixm::client::parseChatStyle(R"({"name":"online.chat.style","data":{"place":"top-right","show_s":20}})", style) &&
                  style.place == std::uint32_t(ChatPlace::topRight) && style.showMs == 20000, "place and seconds");
        check(sixm::client::parseChatStyle(R"({"name":"online.chat.style","data":{"place":"moon","show_s":9000}})", style) &&
                  style.place == 0 && style.showMs == 60000, "unknown place: the default; seconds bounded");
        check(!sixm::client::parseChatStyle(R"({"name":"online.chat","data":{"text":"\"online.chat.style\""}})", style), "a chat line is not a style");
        check(chatFeedAlpha(w.lines[0], 15000, 20000) == 1.f && chatFeedAlpha(w.lines[0], 15000) == 0.f, "a line stays as long as the server says");
        const float above = .70f;
        check(chatSpot(0, .27f, .2f, above).x == .012f && chatSpot(0, .27f, .2f, above).top > .499f, "the default: where it always was");
        for (std::uint32_t place = 0; place < 6; ++place)
            for (const float h : {.03f, .3f, .42f}) {
                const auto spot = chatSpot(place, .27f, h, above);
                check(spot.x >= 0 && spot.x + .27f <= 1 && spot.top >= 0 && spot.top + h <= 1, "always on screen");
            }
    }
    ChatFeed h{};
    std::string cut(198, 'a');
    cut += "\xC3\xA9";  // a 2-byte character across the 199-byte limit
    sixm::larp::chatFeedAdd(h, 5, "", "", "a", cut);
    check(std::strlen(h.lines[0].text) == 198, "never cut inside a character");
    // The game's checks on the shared record.
    ChatFeed r = f;
    r.pid = 42;
    r.stamp = 10000;
    check(sixm::larp::chatFeedUsable(r, 42, 12000), "fresh, this game's: usable");
    check(!sixm::larp::chatFeedUsable(r, 43, 12000), "another game's: not used");
    check(!sixm::larp::chatFeedUsable(r, 42, 16001), "stale (the client stopped): not used");
    r.version = ChatFeed::currentVersion + 1;
    check(!sixm::larp::chatFeedUsable(r, 42, 12000), "another version: not used");
    r = f;
    r.pid = 42;
    r.stamp = 10000;
    r.count = 99;
    std::memset(r.lines[0].text, 'z', sizeof(r.lines[0].text));
    r.lines[1].kind = 7;
    check(sixm::larp::chatFeedUsable(r, 42, 12000) && r.count == ChatFeed::maxLines && std::strlen(r.lines[0].text) < sizeof(r.lines[0].text) &&
              r.lines[1].kind == ChatFeed::player, "bad count, unterminated text and an unknown kind are made safe");
}
} // namespace

// ---- 0.2.41.2: the game-drawn chat box (adapters/larp/chat_box.hpp) and seamless page input (overlay_input.hpp) ----

void boxEdit() {
    using sixm::larp::ChatBox;
    ChatBox b;
    b.open();
    check(b.isOpen() && b.text().empty() && b.caret() == 0, "the box opens empty");
    b.insert("helo");
    b.left(false);
    b.insert("l");
    check(b.text() == "hello" && b.caret() == 4, "typing goes in at the caret");
    b.end();
    b.insert(" w\xC3\xB6rld");  // "w", o with umlaut (two bytes), "rld"
    b.left(false), b.left(false), b.left(false);
    check(b.caret() == 9, "the caret steps over a two-byte character as one");
    b.backspace(false);
    check(b.text() == "hello wrld" && b.caret() == 7, "Backspace removes the whole character");
    b.end();
    b.backspace(true);
    check(b.text() == "hello ", "Ctrl+Backspace removes a word");
    b.insert(std::string("a\x01\x7F\tb"));
    check(b.text() == "hello ab", "control characters are not typed");
    b.selectAll();
    b.insert("x");
    check(b.text() == "x" && !b.selectedAll(), "Ctrl+A then typing replaces everything");
    b.home();
    b.erase(false);
    check(b.text().empty(), "Delete removes the character after the caret");
    b.insert(std::string(300, 'a'));
    check(b.text().size() == ChatBox::maxBytes, "the line stops at the server's limit");
    b.close();
    b.open();
    b.insert(std::string(ChatBox::maxBytes - 1, 'a'));
    b.insert("\xC3\xB6");
    check(b.text().size() == ChatBox::maxBytes - 1, "a character that does not fit whole is not cut in half");
    b.close();
    b.open();
    b.insert("  gg wp  ");
    const std::string sent = b.submit();
    check(sent == "gg wp" && !b.isOpen(), "Enter sends the trimmed line and closes the box");
    b.open();
    b.insert("   ");
    check(b.submit().empty(), "Enter on spaces sends nothing");
}

void boxRecall() {
    using sixm::larp::ChatBox;
    ChatBox b;
    const std::deque<std::string> sent{"first", "second"};
    b.open();
    b.insert("draft");
    b.older(sent);
    check(b.text() == "second" && b.caret() == 6, "Up recalls your last message");
    b.older(sent);
    b.older(sent);
    check(b.text() == "first", "Up stops at your oldest message");
    b.newer(sent);
    check(b.text() == "second", "Down goes forward again");
    b.newer(sent);
    check(b.text() == "draft", "Down past the newest gives back what you were typing");
    b.scrollBy(4, 10);
    b.scrollBy(10, 10);
    check(b.scroll() == 10, "Page Up stops at the oldest line");
    b.lineArrived(11);
    check(b.scroll() == 11, "a new line keeps a scrolled reader's lines in view");
    b.scrollBy(-20, 11);
    b.lineArrived(12);
    check(b.scroll() == 0, "following the newest line keeps following");
}

void boxKeys() {
    using sixm::larp::ChatKey;
    using sixm::larp::chatKeyAction;
    check(chatKeyAction(0x1B, false, false) == ChatKey::close && chatKeyAction(0xC4, false, false) == ChatKey::close,
          "Esc and a pad's B close the box");
    check(chatKeyAction(0x0D, false, false) == ChatKey::send, "Enter sends");
    check(chatKeyAction('V', true, false) == ChatKey::paste && chatKeyAction('V', false, false) == ChatKey::none,
          "Ctrl+V pastes, V types");
    check(chatKeyAction('V', true, true) == ChatKey::none, "AltGr+V types (AltGr is Ctrl+Alt)");
    check(chatKeyAction(0x21, false, false) == ChatKey::pageUp && chatKeyAction(0x24, true, false) == ChatKey::top,
          "Page Up and Ctrl+Home scroll the history");
    check(chatKeyAction(0x09, false, true) == ChatKey::none, "Alt+Tab is Windows'");
    sixm::larp::KeyRepeat r;
    r.down(0x08, 1000);
    check(!r.due(1200) && r.due(1450) == 0x08 && !r.due(1460) && r.due(1483) == 0x08, "a held key repeats after a pause");
    check(r.due(5000) == 0x08 && !r.due(5001), "a long frame repeats once, not a burst");
    r.up(0x08);
    check(!r.due(9000), "a released key stops");
}

void boxRecords() {
    using namespace sixm::larp;
    ChatOutbox out;
    ChatTyped t{};
    check(out.push("one") && out.push("two"), "messages wait for the client");
    out.offer(t);
    check(t.serial == 1 && std::string(t.text) == "one", "the oldest is offered first");
    out.ack(1);
    out.offer(t);
    check(t.serial == 2 && std::string(t.text) == "two", "the next once the client took the first");
    out.ack(2);
    out.offer(t);
    check(t.serial == 0 && !t.text[0] && out.size() == 0, "nothing offered when all were taken");
    for (int i = 0; i < 6; ++i) out.push("x");
    check(out.size() == ChatOutbox::maxPending, "a stuck client holds a few messages, not a flood");

    // The client's book from its history.
    ChatHistory h;
    for (int i = 0; i < 70; ++i) h.add(line("p" + std::to_string(i), "msg " + std::to_string(i)), 1000 + i);
    ChatLine old = line("ann", "said before");
    old.earlier = true;
    h.add(old, 2000);
    ChatLine err;
    err.text = "Not sent: too many commands";
    err.kind = "error";
    h.add(err, 2001);
    for (int i = 0; i < 12; ++i) h.sent("sent " + std::to_string(i));
    static ChatBook book{};
    sixm::client::fillChatBook(book, h);
    check(book.count == ChatBook::maxLines && std::string(book.lines[book.count - 1].text) == "Not sent: too many commands" &&
              book.lines[book.count - 1].kind == ChatFeed::error,
          "the book holds the newest lines, a refusal as an error line");
    check(book.lines[book.count - 2].earlier == 1 && std::string(book.lines[book.count - 2].from) == "ann", "an earlier line stays dimmed");
    check(book.sentCount == ChatBook::maxSent && std::string(book.sent[book.sentCount - 1]) == "sent 11", "your newest sent messages");
    book.pid = 7;
    book.stamp = 5000;
    check(chatBookUsable(book, 7, 6000) && !chatBookUsable(book, 8, 6000) && !chatBookUsable(book, 7, 9001),
          "the game takes only its own fresh book");

    // The call and the refusal text.
    const std::string call = sixm::client::chatSendCall(1000000001, "say \"hi\"");
    json::Value v;
    json::ParseError e;
    check(json::parse(call, v, e) && v.find("method")->string() == "online.chat.send" &&
              v.find("params")->find("text")->string() == "say \"hi\"",
          "what was typed goes to the server as the chat page sent it");
    check(sixm::client::chatSendRefusal(R"({"t":"reply","id":1,"ok":true,"result":null})").empty(), "a sent message");
    check(sixm::client::chatSendRefusal(R"({"t":"reply","id":1,"ok":false,"code":"refused","message":"rate-limited: too many commands"})") ==
              "Not sent: too many commands",
          "a refusal tells why");
}

void pageInput() {
    using namespace sixm::ui;
    // A 3840x2160 window at (-200, 0) on a 2560x1440 monitor.
    const Rect seen = visibleArea({-200, 0, 3840, 2160}, {0, 0, 2560, 1440});
    check(seen == Rect{200, 0, 2560, 1440} && usable(seen), "pages go in the part of the window the monitor shows");
    check(visibleArea({4000, 0, 800, 600}, {0, 0, 2560, 1440}).empty(), "a window off its monitor shows nothing");
    check(!usable(visibleArea({3300, 0, 800, 600}, {0, 0, 2560, 1440})), "a sliver is not enough for a page");
    check(closeKey(0x1B) && closeKey(0x08) && closeKey(0x0D) && closeKey(0x77) && !closeKey('W'), "the keys that close a page");
    CloseGuard g;
    check(!g.update(100, true, false), "an open page: its own input, no guard");
    check(g.update(200, false, true) && g.update(1000, false, true), "closed with Esc still down: the game still gets no keys");
    check(!g.update(1010, false, false), "Esc released: the game gets its keys");
    g.update(2000, true, false);
    check(g.update(2000, false, false) && g.update(2059, false, false) && !g.update(2060, false, false),
          "a quick close holds the keys for one game tick");
    g.update(3000, true, false);
    g.update(3000, false, true);
    check(!g.update(4500, false, true), "a stuck key never strands the player");
    // F8 > Server Pages chosen with A on a pad: the page opens with A still down, and must not take it as Enter.
    struct Pad { bool connected = true; std::uint16_t buttons = 0; std::uint8_t left_trigger = 0, right_trigger = 0; std::int16_t thumb_lx = 0, thumb_ly = 0; };
    constexpr std::uint16_t A = 0x1000, B = 0x2000;
    HeldAtOpen held;
    const auto seenBy = [&](Pad p) { return held.filter(p); };
    check(!seenBy({true, A, 200, 0, 0, -30000}).buttons && !seenBy({true, A, 200, 0, 0, -30000}).left_trigger && !seenBy({true, A, 0, 0, 0, -30000}).thumb_ly,
          "what was held when the page opened is not the page's");
    check(seenBy({true, std::uint16_t(A | B)}).buttons == B, "another button counts at once");
    check(!seenBy({true, 0}).buttons && seenBy({true, A, 200, 0, 0, -30000}).buttons == A && seenBy({true, A, 200, 0, 0, -30000}).left_trigger == 200 &&
              seenBy({true, A, 0, 0, 0, -30000}).thumb_ly == -30000, "let go once: they count");
    held.closed();
    check(!seenBy({true, A}).buttons, "the next page starts again");
    UnseenPage u;
    check(!u.update(1, true, false) && !u.update(1999, true, false) && u.update(2001, true, false),
          "a page nobody can see closes after 2 s");
    check(!u.update(5000, true, true) && !u.update(9000, false, false), "a page on screen stays");
}

// VODKA players could not aim or hit (0.2.41.2): VODKA flips its cursor lock on F6's WM_KEYDOWN in
// the game window. The F6 that opens SixM's Online page reaches the game; the one that closes it goes to the page, which
// has the foreground since 0.2.41.2. A press SixM used goes to the game window once more, so the two always pair up.
/// [client.command_keys]: which names are keys, what the client keeps of an event, and what counts as a press.
void commandKeys() {
    namespace ck = sixm::command_keys;
    check(ck::code("X") == 'X' && ck::code("7") == '7' && ck::code("NUM1") == 0x61, "letters, digits and the number pad are keys");
    for (const char *no : {"", "W", "A", "S", "D", "E", "F", "x", "F6", "NUM", "NUMX", "ESC", "NUM10"}) check(!ck::code(no), no);
    check(ck::command("me waves") && !ck::command("/me waves") && !ck::command("") && !ck::command("a\nb") && !ck::command(std::string(101, 'a')), "one command line without the slash");
    const auto read = [](const char *text) {
        msix::rt::json::Value v;
        msix::rt::json::ParseError err;
        check(msix::rt::json::parse(text, v, err), "the test's own JSON");
        return ck::read(&v);
    };
    check(!read(R"({"world":{}})"), "an event about something else changes no key");
    check(read(R"({"command_keys":{}})")->empty(), "an empty table takes the keys away");
    const auto two = read(R"({"command_keys":{"X":"handsup","F6":"no","K":"cuff","J":5,"L":"/no"}})");
    check(two && two->size() == 2, "what this client does not know is left out");

    ck::Presses keys;
    keys.set({{'X', "handsup"}, {'K', "cuff"}});
    char held = 'X';
    const auto down = [&held](std::uint32_t vk) { return char(vk) == held; };
    check(keys.update(1000, true, down).empty(), "a key held since before is no press");
    held = 0, check(keys.update(1010, true, down).empty(), "nothing held");
    held = 'X', check(keys.update(1020, true, down) == "handsup", "a press runs its command");
    check(keys.update(1400, true, down).empty(), "once, however long it is held");
    held = 0, (void)keys.update(1410, false, down);
    held = 'K', check(keys.update(1420, false, down).empty(), "not while a page has the keyboard");
    check(keys.update(1430, true, down).empty(), "nor for a key still down when the page closes");
    held = 0, (void)keys.update(1440, true, down);
    held = 'K', check(keys.update(1450, true, down) == "cuff", "the next press counts");
    held = 0, (void)keys.update(1460, true, down);
    held = 'X', check(keys.update(1470, true, down).empty(), "two commands are at least 300 ms apart");
}

/// Push to talk and the radio key while somebody types (shared/talk_key.hpp).
void talkKey() {
    using sixm::voice::writes;
    for (const std::uint32_t vk : {0x4Eu, 0xBCu, 0x37u, 0x61u, 0x20u}) check(writes(vk), "N, comma, 7, NUM1 and space are text");
    for (const std::uint32_t vk : {0x05u, 0x14u, 0x70u, 0xA2u, 0xA4u}) check(!writes(vk), "a mouse button, Caps Lock, F1, Ctrl and Alt are not");
    sixm::voice::TalkKey k;
    check(k.update(true, false, 'N'), "in the game it talks");
    check(k.update(true, true, 'N'), "and goes on when a page opens under it");
    check(!k.update(false, true, 'N') && !k.update(true, true, 'N'), "a letter of a chat line is no talk");
    check(!k.update(true, false, 'N'), "nor while it is still held when the box closes");
    check(!k.update(false, false, 'N') && k.update(true, false, 'N'), "the next press is");
    k.update(false, true, 5);
    check(k.update(true, true, 5), "a mouse button talks while you type");
}

void hostEcho() {
    using namespace sixm::ui;
    constexpr std::uint32_t F5 = 0x74, F6 = 0x75, F7 = 0x76, F8 = 0x77;
    check(hostEchoKey("vodka/0.7.6", F6) && hostEchoKey("vodka/0.7.5", F5) && hostEchoKey("vodka/rdna-1.4.0", F6),
          "VODKA and its forks: F5 and F6 are their own toggles");
    check(!hostEchoKey("vodka/0.7.6", F7) && !hostEchoKey("vodka/0.7.6", F8) && !hostEchoKey("vodka/0.7.6", 'Y') &&
              !hostEchoKey("vodka/0.7.6", 0x1B),
          "keys VODKA polls (F7) or cycles (F8), the chat key and Esc are never sent again");
    check(!hostEchoKey("larp/1.3.0", F6) && !hostEchoKey("larp/amd-4.7.3", F5) && !hostEchoKey("", F6) &&
              !hostEchoKey("headless", F6) && !hostEchoKey("vodkax/1.0", F6),
          "other hosts, or none named: nothing sent");
    // The host's toggle across a page opened and closed with F6, as the game window sees the presses.
    auto vodkaUnlocked = [](bool closeReachesGame) {
        bool unlocked = false;
        auto gameWindowGets = [&] { unlocked = !unlocked; };  // mnk.rs: USER_UNLOCKED.fetch_xor on WM_KEYDOWN F6
        gameWindowGets();                                     // F6 opens the Online page: the game had the keyboard
        if (hostEchoKey("vodka/0.7.6", F6)) gameWindowGets(); // SixM used it: sent again
        if (closeReachesGame) {                               // the page was refused the foreground (before 0.2.41.2)
            gameWindowGets();
            if (hostEchoKey("vodka/0.7.6", F6)) gameWindowGets();
        }
        return unlocked;
    };
    check(!vodkaUnlocked(false) && !vodkaUnlocked(true), "the cursor lock is left as it was, whichever window got the close");
    check(portToggles("xx mouse and keyboard: force on-foot mode toggled (F5)mouse and keyboard: cursor lock toggled (F6)") == 3 &&
              portToggles("mouse: force on-foot mode toggled (F5)") == 1 && portToggles("kbm: force on-foot mode toggled (F9)") == 0,
          "which of the two keys a port uses is read from its own words");
    check(portEchoKey(2, F6) && !portEchoKey(2, F5) && portEchoKey(1, F5) && !portEchoKey(1, F6) && !portEchoKey(3, F7), "and only those are sent again");
    FreeMouse mouse;
    check(!mouse.update(1000, true) && !mouse.update(5000, true) && mouse.update(6000, true) && !mouse.update(7000, true) && !mouse.update(8000, false) &&
              !mouse.update(9000, true) && !mouse.update(14500, true) && mouse.update(66000, true),
          "a mouse the port let go of is said after 5 s, once a minute at most");
    constexpr auto down = keyMessageLParam(0x40, false), up = keyMessageLParam(0x40, true);
    check(down == 0x00400001u && !(down & (1u << 30)), "the sent WM_KEYDOWN is one press, not a repeat (VODKA ignores repeats)");
    check(up == 0xC0400001u, "the sent WM_KEYUP: previous state down, transition up");
}

// ViceHook.log "SixM input:" lines: when SixM starts keeping the game's keys and mouse buttons, why, and for how long.
void inputHold() {
    using sixm::ui::HoldReport;
    HoldReport r;
    check(r.update(1000, 0).empty() && !r.holding(), "nothing kept: no line");
    const auto start = r.update(1000, HoldReport::chatBox);
    check(start.find("kept from it (chat box open)") != std::string::npos && r.holding(), "the chat box opens: said once");
    check(r.update(1016, HoldReport::chatBox).empty(), "every frame after: quiet");
    check(r.update(2000, HoldReport::chatClosing).empty(), "Enter sent: the closing key still held, still quiet");
    const auto back = r.update(2100, 0);
    check(back.find("back after 1100 ms (chat box open, chat box closing key held)") != std::string::npos && !r.holding(),
          "given back: how long and every reason");
    check(r.update(2200, 0).empty(), "said once");
    check(!r.update(5000, HoldReport::page).empty(), "a page");
    check(r.update(14999, HoldReport::page).empty(), "under 10 s: quiet");
    const auto stuck = r.update(15000, HoldReport::page);
    check(stuck.find("kept for 10 s (SixM page)") != std::string::npos, "held 10 s: said, as evidence of input kept too long");
    check(r.update(20000, HoldReport::page).empty() && !r.update(25000, HoldReport::page).empty(), "and every 10 s after");
}

// online.page.open {page}: a server asks the game to open one of its pages (online.property's /homes).
void pageOpen() {
    using sixm::content::pageToOpen;
    check(pageToOpen(R"({"t":"event","name":"online.page.open","data":{"page":"homes"}})") == "homes", "a server's page");
    check(pageToOpen(R"({"t":"event","name":"online.chat","data":{"page":"homes"}})").empty(), "another event");
    check(pageToOpen(R"({"t":"event","name":"online.page.open","data":{"page":"Homes!"}})").empty(), "not a page id");
    check(pageToOpen(R"({"t":"event","name":"online.page.open","data":{"page":"../bank"}})").empty(), "no paths");
    check(pageToOpen(R"({"t":"event","name":"online.page.open","data":{}})").empty(), "no page");
    check(pageToOpen(R"({"t":"event","name":"online.page.open","data":"homes"})").empty(), "data not an object");
    check(pageToOpen(R"({"t":"event","name":"online.page.open","data":{"page":"homes"})").empty(), "truncated JSON");
    check(pageToOpen(R"({"t":"event","name":"online.chat","data":{"text":"type \"online.page.open\" for fun"}})").empty(), "the name in a chat line");
    sixm::content::PageWait w;
    check(w.early("pick", false, false, 1000) && w.early("pick", false, true, 9000) && w.early("pick", true, false, 20000), "joining: the request waits");
    check(!w.early("pick", true, true, 21000), "page and world there: opens");
    w.done();
    check(w.early("nope", false, true, 30000) && !w.early("nope", false, true, 90000), "a page that never comes: a minute");
    check(w.early("other", false, true, 90001), "another page: its own minute");
    w.done();
    check(!w.early("homes", true, true, 100000), "in the game: at once");
    const auto yes = [](const std::string &) { return true; };
    const auto no = [](const std::string &) { return false; };
    w.opened("pick", 200000);
    check(w.lost(200400, yes) == "pick" && w.lost(200500, yes).empty(), "the join's loading screen closed it: wanted again, once");
    w.opened("pick", 300000);
    check(w.lost(300400, no).empty(), "the player closed it: gone");
    w.opened("pick", 400000);
    check(w.lost(410000, yes).empty(), "a page that was open for a while: gone with the world");
    using sixm::content::PagePlace;
    PagePlace p;
    p.asked("homes", 1000);
    check(!p.left(true, 900, 0, 1100), "opened by a chat command: no place");
    p.pressed(100, 0, 2000);
    p.asked("street", 2300);
    check(!p.left(false, 100, 0, 2400) && !p.left(true, 100, 0, 2500) && !p.left(true, 125, 0, 9000), "at the place, or near it");
    check(p.left(true, 1000, 0, 9100) && !p.left(true, 1000, 0, 9200), "teleported away: closes, once");
    p.pressed(100, 0, 10000);
    p.asked("street", 10100);
    check(!p.left(true, 100, 0, 10200) && !p.left(false, 100, 0, 10300) && !p.left(true, 1000, 0, 10400), "closed by the player, opened elsewhere with its key");
    p.pressed(100, 0, 20000);
    p.asked("street", 20100);
    check(!p.left(false, 100, 0, 26000) && !p.left(true, 1000, 0, 26100), "never came up");
    p.pressed(100, 0, 30000);
    p.asked("city", 40000);
    check(!p.left(true, 1000, 0, 40100), "long after the press");
}

int main(int argc, char **argv) {
    const char *suite = argc > 1 ? argv[1] : "all";
    const struct {
        const char *name;
        void (*fn)();
    } suites[] = {{"clean", clean}, {"parse", parse}, {"history", history}, {"log-lines", logLines}, {"log-files", logFiles}, {"keys", keys}, {"wrap", wrapText}, {"feed", feed},
                   {"box-edit", boxEdit}, {"box-recall", boxRecall}, {"box-keys", boxKeys}, {"box-records", boxRecords},
                   {"page-input", pageInput}, {"host-echo", hostEcho}, {"input-hold", inputHold}, {"page-open", pageOpen}, {"command-keys", commandKeys}, {"talk-key", talkKey}};
    try {
        bool ran = false;
        for (const auto &s : suites)
            if (!std::strcmp(suite, "all") || !std::strcmp(suite, s.name)) {
                s.fn();
                ran = true;
                std::cout << "chat " << s.name << ": passed\n";
            }
        if (!ran) {
            std::cerr << "unknown suite " << suite << "\n";
            return 2;
        }
    } catch (const std::exception &e) {
        std::cerr << "chat " << suite << ": " << e.what() << "\n";
        return 1;
    }
    return 0;
}
