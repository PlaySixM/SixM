#pragma once
// SixM Online lobby chat, the client's side (0.2.41).
//
// The chat page (ui_host/ui/chat, a CEF view) is created when Y opens it and destroyed when it closes, and server
// events reach only open views: every open started with an empty box and every message sent while it was closed was
// lost. The client now keeps the session's chat itself:
//   * ChatHistory: the last `capacity` lines (every online.chat event: players, your own echoed messages, command
//     replies and server notices) and the last messages you sent (Up recalls them). The page asks for both when it
//     opens (the UI method sixm.chat.history, answered by the client, never the server).
//   * cleanChatText(): what is kept of untrusted text: valid UTF-8 only, control and direction-override characters
//     replaced, colour codes stripped, whitespace collapsed, bounded.
// Plain data and std only (+ the runtime's JSON reader); unit-tested in chat-tests.
#include "shared/json.hpp"
#include "shared/text_markup.hpp"

#include <msix/runtime/sdk/json.hpp>

#include <cstdint>
#include <deque>
#include <string>
#include <string_view>

namespace sixm::chat {

/// Untrusted text as the chat keeps, shows and logs it: invalid UTF-8 dropped, control characters (C0, DEL, C1) and
/// line breaks become spaces, bidirectional overrides and zero-width marks are removed (no reversed or hidden text in a
/// log), ~x~ colour codes are stripped, runs of spaces collapse, both ends trimmed, at most `maxBytes` (cut between
/// characters).
inline std::string cleanChatText(std::string_view in, std::size_t maxBytes = 512) {
    std::string decoded;
    decoded.reserve(in.size());
    for (std::size_t i = 0; i < in.size();) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        const std::size_t len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        bool ok = len && i + len <= in.size();
        std::uint32_t cp = len == 1 ? c : len == 2 ? c & 0x1Fu : len == 3 ? c & 0x0Fu : c & 0x07u;
        for (std::size_t k = 1; ok && k < len; ++k) {
            const unsigned char cc = static_cast<unsigned char>(in[i + k]);
            ok = (cc & 0xC0) == 0x80;
            cp = (cp << 6) | (cc & 0x3Fu);
        }
        // Overlong forms, surrogates and values past U+10FFFF are not valid UTF-8.
        if (ok && ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) ||
                   (cp >= 0xD800 && cp <= 0xDFFF)))
            ok = false;
        if (!ok) {
            ++i;  // an invalid byte: skipped
            continue;
        }
        if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp <= 0x9F))
            decoded += ' ';
        else if (cp == 0x200B || cp == 0x200E || cp == 0x200F || (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2066 && cp <= 0x2069) ||
                 cp == 0xFEFF)
            ;  // direction overrides, zero-width space and byte order mark: dropped
        else
            decoded.append(in.substr(i, len));
        i += len;
    }
    const std::string plain = stripMarkup(decoded);
    std::string out;
    out.reserve(plain.size());
    for (const char ch : plain) {
        if (ch == ' ' && (out.empty() || out.back() == ' ')) continue;
        out += ch;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    if (out.size() > maxBytes) {
        std::size_t cut = maxBytes;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;  // not inside a character
        out.resize(cut);
        while (!out.empty() && out.back() == ' ') out.pop_back();
    }
    return out;
}

/// One chat line. `kind`: "" (a player's message), "notice" (server announcement) or "reply" (a command's answer,
/// only you see it). `role`: the sender's operator role ("owner", "admin", "developer", "moderator", "viewer") or "".
struct ChatLine {
    std::uint64_t seq{};    ///< 1, 2, 3... in arrival order (this client process)
    std::int64_t atMs{};    ///< when it arrived: Unix time in milliseconds
    std::string from, text, role, kind;
    std::string line;       ///< the finished line the server wrote ("* Ada waves"), shown instead of "from: text"; or ""
    char colour{}, nameColour{};  ///< the server's colours (text_markup.hpp chatColour); 0: SixM's own
    bool earlier{};         ///< sent before you joined (the server's recent chat on join)
};

inline bool knownRole(std::string_view r) {
    return r == "owner" || r == "admin" || r == "developer" || r == "moderator" || r == "viewer";
}

/// The line an online.chat event carries ({"name":"online.chat","data":{from, text, line?, role?, kind?, earlier?,
/// color?, name_color?}}); false for
/// any other event, a malformed one or one with no text.
inline bool parseChatEvent(std::string_view eventJson, ChatLine &out) {
    namespace json = msix::rt::json;
    json::Value v;
    json::ParseError err;
    if (!json::parse(eventJson, v, err) || !v.is_object()) return false;
    const json::Value *name = v.find("name");
    const json::Value *data = v.find("data");
    if (!name || !name->is_string() || name->string() != "online.chat" || !data || !data->is_object()) return false;
    auto str = [&](const char *key) -> std::string {
        const json::Value *f = data->find(key);
        return f && f->is_string() ? f->string() : std::string();
    };
    out = {};
    out.text = cleanChatText(str("text"), 1000);
    if (out.text.empty()) return false;
    out.from = cleanChatText(str("from"), 64);
    out.line = cleanChatText(str("line"), 1000);  // plain text, cleaned as `text` is
    const std::string role = str("role"), kind = str("kind");
    if (knownRole(role)) out.role = role;
    out.colour = chatColour(str("color"));
    out.nameColour = chatColour(str("name_color"));
    if (kind == "notice" || kind == "reply") out.kind = kind;
    if (const json::Value *e = data->find("earlier"); e && e->is_bool()) out.earlier = e->boolean();
    return true;
}

class ChatHistory {
  public:
    static constexpr std::size_t capacity = 100;  ///< lines kept for the session
    static constexpr std::size_t sentCapacity = 30;  ///< your own messages Up recalls

    /// Keeps `line` (seq and time set here) and returns it; nullptr when it was dropped: an "earlier" line (the
    /// server's recent chat, sent again on a reconnect) that is already here.
    const ChatLine *add(ChatLine line, std::int64_t nowMs) {
        if (line.earlier)
            for (const auto &l : lines_)
                if (l.from == line.from && l.text == line.text && l.line == line.line && l.role == line.role && l.kind == line.kind) return nullptr;
        line.seq = ++seq_;
        line.atMs = nowMs;
        lines_.push_back(std::move(line));
        while (lines_.size() > capacity) lines_.pop_front();
        return &lines_.back();
    }
    /// A message you sent (the page's online.chat.send): the newest last, an immediate repeat kept once.
    void sent(std::string_view text) {
        std::string t = cleanChatText(text, 240);
        if (t.empty()) return;
        if (!sent_.empty() && sent_.back() == t) return;
        sent_.push_back(std::move(t));
        while (sent_.size() > sentCapacity) sent_.pop_front();
    }
    const std::deque<ChatLine> &lines() const { return lines_; }
    const std::deque<std::string> &sentTexts() const { return sent_; }
    void clear() {
        lines_.clear();
        sent_.clear();
    }

    /// The answer to sixm.chat.history: {"lines":[{seq, at, from, text, line?, role?, kind?, earlier?}], "sent":[...]},
    /// oldest first.
    std::string json() const {
        std::string out = "{\"lines\":[";
        bool first = true;
        for (const auto &l : lines_) {
            out += first ? "{" : ",{";
            first = false;
            out += "\"seq\":" + std::to_string(l.seq) + ",\"at\":" + std::to_string(l.atMs) + ",\"from\":\"" + jsonEscape(l.from) +
                   "\",\"text\":\"" + jsonEscape(l.text) + "\"";
            if (!l.line.empty()) out += ",\"line\":\"" + jsonEscape(l.line) + "\"";
            if (!l.role.empty()) out += ",\"role\":\"" + l.role + "\"";
            if (!l.kind.empty()) out += ",\"kind\":\"" + l.kind + "\"";
            if (l.earlier) out += ",\"earlier\":true";
            out += "}";
        }
        out += "],\"sent\":[";
        first = true;
        for (const auto &s : sent_) {
            out += first ? "\"" : ",\"";
            first = false;
            out += jsonEscape(s) + "\"";
        }
        return out + "]}";
    }

  private:
    std::deque<ChatLine> lines_;
    std::deque<std::string> sent_;
    std::uint64_t seq_{};
};

}  // namespace sixm::chat
