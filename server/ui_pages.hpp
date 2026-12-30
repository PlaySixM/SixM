// Bounded UI messages: every UI reply and UI event fits one protocol record (protocol/codec.hpp
// maxText) whole. Lists that can grow (inventory items, characters, payees) are sent in pages packed
// to fit, with a cursor for the next page; nothing is ever cut, so a page always receives valid JSON.
#pragma once

#include <msix/server/json.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::ui {

namespace srv = msix::server;

/// Most entries in one page; a page may hold fewer when they would not fit one record.
constexpr std::size_t maxPage = 50;
/// Longest cursor a page may send back ("<16 hex digits>.<offset>").
constexpr std::size_t maxCursor = 40;

/// Cuts UTF-8 text to at most `bytes`, never inside a character.
std::string clip(std::string_view text, std::size_t bytes);

/// A list as the pages see it, with the sizes of its entries and its revision: 16 hex digits that
/// change whenever any entry changes (FNV-1a 64 of the entries' JSON).
struct List {
    explicit List(std::vector<srv::Json> entries);
    std::vector<srv::Json> entries;
    std::vector<std::size_t> sizes;
    std::string revision;
};

/// Where a page starts, from the page's "cursor" and "limit" parameters. On a bad parameter `code`
/// is "invalid_params"; for a cursor of an earlier revision of the list, "cursor_expired".
struct Start {
    std::size_t offset = 0;
    std::size_t limit = maxPage;
    std::string code, message;
};
Start start(const srv::Json *cursor, const srv::Json *limit, const List &list);

/// Sets in `out` the page of `list` from `offset`: `key` (the entries), and `prefix` + "total",
/// "revision" and "next_cursor" (null on the last page). Takes at most `limit` entries, and only as
/// many as keep the serialized `out` within `budget` bytes. False when not even one entry fits.
bool page(srv::Json &out, std::string_view key, std::string_view prefix, const List &list, std::size_t offset,
          std::size_t limit, std::size_t budget);

/// Bytes left for the result of the reply with this id, or for the data of this event, in one record.
std::size_t replyBudget(std::int64_t id);
std::size_t eventBudget(std::string_view name, bool script);

/// The BRIDGE reply and event texts (see server/gameplay.cpp: uiReply, uiEvent).
std::string replyText(std::int64_t id, srv::Json result);
std::string eventText(std::string_view name, srv::Json data, bool script);

} // namespace sixm::ui
