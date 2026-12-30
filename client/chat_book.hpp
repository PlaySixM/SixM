#pragma once
// The network client's side of the game-drawn chat box (adapters/larp/chat_box.hpp, 0.2.41.2): the session's chat
// (shared/chat_history.hpp) as the ChatBook the game draws, and the call that sends what the player typed in it.
#include "adapters/larp/chat_box.hpp"
#include "shared/chat_history.hpp"

#include <string>
#include <string_view>

namespace sixm::client {

/// Fills the book's lines (the newest maxLines, oldest first) and your sent messages (the newest maxSent).
inline void fillChatBook(larp::ChatBook &book, const chat::ChatHistory &history) {
    const auto &lines = history.lines();
    const std::size_t skip = lines.size() > larp::ChatBook::maxLines ? lines.size() - larp::ChatBook::maxLines : 0;
    book.count = 0;
    for (std::size_t i = skip; i < lines.size(); ++i) {
        const auto &l = lines[i];
        auto &out = book.lines[book.count++];
        out = {};
        larp::ChatFeed scratch{};
        larp::chatFeedAdd(scratch, 1, l.kind, l.role, l.from, l.text.empty() ? std::string_view(" ") : std::string_view(l.text), l.line, l.colour, l.nameColour);
        out = scratch.lines[0];
        out.at = l.atMs > 0 ? static_cast<std::uint64_t>(l.atMs) : 1;
        out.earlier = l.earlier ? 1 : 0;
    }
    for (std::size_t i = book.count; i < larp::ChatBook::maxLines; ++i) book.lines[i] = {};
    const auto &sent = history.sentTexts();
    const std::size_t skipSent = sent.size() > larp::ChatBook::maxSent ? sent.size() - larp::ChatBook::maxSent : 0;
    book.sentCount = 0;
    for (std::size_t i = skipSent; i < sent.size(); ++i) larp::chatFeedCopy(book.sent[book.sentCount++], sent[i]);
    for (std::size_t i = book.sentCount; i < larp::ChatBook::maxSent; ++i) book.sent[i][0] = 0;
}

/// online.chat.style {place, show_s}: where the server puts the chat and how long a line stays. Untrusted: a word this
/// client does not know is the default place, the seconds stay within 3 to 60. False: another event.
struct ChatStyle { std::uint32_t place{}, showMs{}; };
inline bool parseChatStyle(std::string_view event, ChatStyle &out) {
    namespace json = msix::rt::json;
    if (event.find("\"online.chat.style\"") == std::string_view::npos) return false;
    json::Value v;
    json::ParseError err;
    if (!json::parse(std::string(event), v, err) || !v.is_object()) return false;
    const auto *name = v.find("name"), *data = v.find("data");
    if (!name || !name->is_string() || name->string() != "online.chat.style" || !data || !data->is_object()) return false;
    out = {};
    if (const auto *p = data->find("place"); p && p->is_string()) out.place = std::uint32_t(larp::chatPlaceOf(p->string()));
    if (const auto *s = data->find("show_s"); s && s->is_number()) {
        const double seconds = s->number();
        out.showMs = std::uint32_t((seconds >= 3 ? seconds <= 60 ? seconds : 60 : 3) * 1000);
    }
    return true;
}

/// The page call the chat page made for a message (online.chat.send), for the session server.
inline std::string chatSendCall(std::int64_t id, std::string_view text) {
    std::string call = "{\"t\":\"call\",\"id\":" + std::to_string(id) + ",\"kind\":\"app\",\"method\":\"online.chat.send\",\"params\":{\"text\":";
    msix::rt::json::quote(call, text);
    return call + "}}";
}

/// The reason a refused send gives the player ("Not sent: ..."), from the server's reply; empty when it was sent.
inline std::string chatSendRefusal(std::string_view reply) {
    namespace json = msix::rt::json;
    json::Value v;
    json::ParseError err;
    if (!json::parse(std::string(reply), v, err) || !v.is_object()) return "Not sent: no answer from the server";
    if (const auto *ok = v.find("ok"); ok && ok->is_bool() && ok->boolean()) return {};
    std::string why;
    if (const auto *m = v.find("message"); m && m->is_string()) why = m->string();
    if (why.empty())
        if (const auto *c = v.find("code"); c && c->is_string()) why = c->string();
    // "rate-limited: too many commands" -> "too many commands" (the chat page drops the code the same way).
    if (const auto colon = why.find(": "); colon != std::string::npos && colon < 24 && why.find(' ') > colon) why = why.substr(colon + 2);
    return "Not sent: " + (why.empty() ? std::string("refused") : why);
}

} // namespace sixm::client
