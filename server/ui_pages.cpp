#include "server/ui_pages.hpp"
#include "protocol/codec.hpp"

#include <charconv>
#include <cstdio>

namespace sixm::ui {

std::string clip(std::string_view text, std::size_t bytes) {
    if (text.size() <= bytes)
        return std::string(text);
    std::size_t n = bytes;
    while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80)
        --n; // text[n] continues a character: cut before the character starts
    return std::string(text.substr(0, n));
}

List::List(std::vector<srv::Json> e) : entries(std::move(e)) {
    std::uint64_t h = 1469598103934665603ull;
    auto mix = [&](unsigned char c) {
        h ^= c;
        h *= 1099511628211ull;
    };
    sizes.reserve(entries.size());
    for (const auto &x : entries) {
        const std::string s = x.dump();
        sizes.push_back(s.size());
        for (char c : s)
            mix(static_cast<unsigned char>(c));
        mix(0); // separates entries: ["ab"] and ["a","b"] differ
    }
    char hex[17];
    std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(h));
    revision = hex;
}

namespace {
std::string cursorOf(const List &list, std::size_t offset) { return list.revision + "." + std::to_string(offset); }
} // namespace

Start start(const srv::Json *cursor, const srv::Json *limit, const List &list) {
    Start s;
    if (limit && !limit->is_null()) {
        if (!limit->is_int() || limit->as_int() < 1 || limit->as_int() > static_cast<std::int64_t>(maxPage)) {
            s.code = "invalid_params";
            s.message = "limit must be a whole number from 1 to " + std::to_string(maxPage);
            return s;
        }
        s.limit = static_cast<std::size_t>(limit->as_int());
    }
    if (!cursor || cursor->is_null())
        return s;
    // "<16 hex digits>.<offset>", exactly as this server sent it.
    const std::string c = cursor->is_string() ? cursor->as_string() : std::string{};
    const auto dot = c.find('.');
    std::size_t offset = 0;
    bool ok = c.size() <= maxCursor && dot == 16 && dot + 1 < c.size();
    for (std::size_t i = 0; ok && i < dot; ++i)
        ok = (c[i] >= '0' && c[i] <= '9') || (c[i] >= 'a' && c[i] <= 'f');
    if (ok) {
        const char *b = c.data() + dot + 1, *e = c.data() + c.size();
        auto r = std::from_chars(b, e, offset);
        ok = r.ec == std::errc{} && r.ptr == e && (*b != '0' || e - b == 1);
    }
    if (!ok) {
        s.code = "invalid_params";
        s.message = "cursor must be a next_cursor value from this list";
        return s;
    }
    if (c.compare(0, dot, list.revision) != 0 || offset == 0 || offset >= list.entries.size()) {
        s.code = "cursor_expired";
        s.message = "the list changed; start again from the first page";
        return s;
    }
    s.offset = offset;
    return s;
}

bool page(srv::Json &out, std::string_view key, std::string_view prefix, const List &list, std::size_t offset,
          std::size_t limit, std::size_t budget) {
    const std::string p(prefix);
    const auto total = static_cast<std::int64_t>(list.entries.size());
    // The fields without entries, measured with the longest cursor this list can have.
    srv::Json probe = out;
    probe.set(key, srv::JsonArray{});
    probe.set(p + "total", srv::Json(total));
    probe.set(p + "revision", srv::Json(list.revision));
    probe.set(p + "next_cursor", srv::Json(cursorOf(list, list.entries.size())));
    std::size_t used = probe.dump().size();
    if (used > budget)
        return false;
    srv::JsonArray items;
    std::size_t i = offset;
    for (; i < list.entries.size() && items.size() < limit; ++i) {
        const std::size_t add = list.sizes[i] + (items.empty() ? 0 : 1); // the comma
        if (used + add > budget)
            break;
        used += add;
        items.push_back(list.entries[i]);
    }
    if (items.empty() && offset < list.entries.size())
        return false;
    out.set(key, srv::Json(std::move(items)));
    out.set(p + "total", srv::Json(total));
    out.set(p + "revision", srv::Json(list.revision));
    out.set(p + "next_cursor", i < list.entries.size() ? srv::Json(cursorOf(list, i)) : srv::Json());
    return true;
}

std::string replyText(std::int64_t id, srv::Json result) {
    return srv::Json::object({{"t", srv::Json("reply")}, {"id", srv::Json(id)}, {"ok", srv::Json(true)}, {"result", std::move(result)}})
        .dump();
}

std::string eventText(std::string_view name, srv::Json data, bool script) {
    return srv::Json::object({{"t", srv::Json("event")}, {"name", srv::Json(name)}, {"data", std::move(data)}, {"script", srv::Json(script)}})
        .dump();
}

std::size_t replyBudget(std::int64_t id) {
    const std::size_t envelope = replyText(id, srv::Json::object()).size() - 2; // without "{}"
    return maxText - envelope;
}

std::size_t eventBudget(std::string_view name, bool script) {
    const std::size_t envelope = eventText(name, srv::Json::object(), script).size() - 2;
    return envelope >= maxText ? 0 : maxText - envelope;
}

} // namespace sixm::ui
