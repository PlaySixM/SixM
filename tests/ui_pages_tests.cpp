// UI replies and events always fit one protocol record: pages, cursors and size bounds
// (server/ui_pages.hpp). Prints "ui-pages: N checks passed" or fails with the first broken check.
#include "protocol/codec.hpp"
#include "server/ui_pages.hpp"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sixm;
namespace srv = msix::server;

namespace {
int checks = 0;
void check(bool ok, const std::string &what) {
    if (!ok)
        throw std::runtime_error("FAILED: " + what);
    ++checks;
}

bool validUtf8(const std::string &s) {
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const std::size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (n == 0 || i + n > s.size())
            return false;
        for (std::size_t k = 1; k < n; ++k)
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80)
                return false;
        i += n;
    }
    return true;
}

// Payees with names of 1-4 byte characters, as many as a busy server could have.
std::vector<srv::Json> payees(std::size_t n) {
    static const char *parts[] = {"Ana", "Zoë", "Łukasz", "東京", "😀", "\"Q\"", "back\\slash"};
    std::vector<srv::Json> out;
    for (std::size_t i = 0; i < n; ++i) {
        std::string name = std::string(parts[i % 7]) + " " + std::string(parts[(i / 7) % 7]) + " " + std::to_string(i);
        out.push_back(srv::Json::object({{"id", srv::Json(std::to_string(100000 + i))}, {"name", srv::Json(name)}}));
    }
    return out;
}

// An inventory of `n` stacks with the longest labels an item definition allows (64 characters,
// here 3 bytes each) and long categories.
std::vector<srv::Json> items(std::size_t n) {
    std::vector<srv::Json> out;
    for (std::size_t i = 0; i < n; ++i) {
        std::string label;
        for (int k = 0; k < 64; ++k)
            label += "€";
        out.push_back(srv::Json::object({{"id", srv::Json("item_" + std::to_string(i) + std::string(20, 'x'))},
                                         {"name", srv::Json(label)},
                                         {"category", srv::Json(ui::clip(std::string(40, 'c'), 32))},
                                         {"quantity", srv::Json(std::int64_t{1000000000})},
                                         {"weight", srv::Json(std::int64_t{123456})},
                                         {"usable", srv::Json(true)}}));
    }
    return out;
}

// Walks a list page by page through replies to call `id`, as a page would: every reply fits one
// record, parses, and the pages together give every entry once, in order.
void walk(const ui::List &list, std::int64_t id, std::size_t limit, const std::string &what) {
    std::vector<srv::Json> seen;
    srv::Json cursor;
    srv::Json lim(static_cast<std::int64_t>(limit));
    for (int pages = 0;; ++pages) {
        check(pages <= 1000, what + ": ends");
        const ui::Start from = ui::start(&cursor, &lim, list);
        check(from.code.empty(), what + ": the cursor the server sent is accepted (" + from.message + ")");
        srv::Json out = srv::Json::object({{"weight", srv::Json(std::int64_t{1})}});
        check(ui::page(out, "items", "", list, from.offset, from.limit, ui::replyBudget(id)), what + ": page fits");
        const std::string text = ui::replyText(id, out);
        check(text.size() <= maxText, what + ": reply within one record (" + std::to_string(text.size()) + " bytes)");
        auto parsed = srv::Json::parse(text);
        check(parsed.ok(), what + ": reply is valid JSON");
        const srv::Json &result = *parsed.value().find("result");
        const auto &page = result.find("items")->as_array();
        check(!page.empty() || list.entries.empty(), what + ": a page is never empty while entries remain");
        check(page.size() <= limit, what + ": at most `limit` entries");
        check(result.find("total")->as_int() == static_cast<std::int64_t>(list.entries.size()), what + ": total");
        check(result.find("revision")->as_string() == list.revision, what + ": revision");
        seen.insert(seen.end(), page.begin(), page.end());
        cursor = *result.find("next_cursor");
        if (cursor.is_null())
            break;
        check(cursor.is_string() && cursor.as_string().size() <= ui::maxCursor, what + ": cursor length");
    }
    check(seen.size() == list.entries.size(), what + ": every entry once");
    for (std::size_t i = 0; i < seen.size(); ++i)
        check(seen[i] == list.entries[i], what + ": entries in order");
}

ui::Start startWith(const srv::Json &cursor, const ui::List &list, const srv::Json *limit = nullptr) {
    return ui::start(&cursor, limit, list);
}

void run() {
    // clip: never inside a character.
    const std::string mixed = "aé€😀b";
    for (std::size_t n = 0; n <= mixed.size() + 1; ++n) {
        const std::string c = ui::clip(mixed, n);
        check(c.size() <= n && validUtf8(c) && mixed.compare(0, c.size(), c) == 0, "clip " + std::to_string(n));
    }
    check(ui::clip(mixed, 3) == "aé" && ui::clip(mixed, 5) == "aé" && ui::clip(mixed, 6) == "aé€", "clip boundaries");

    // Revisions follow the content.
    const ui::List a(payees(10)), b(payees(10));
    auto changed = payees(10);
    changed[4] = srv::Json::object({{"id", srv::Json("100004")}, {"name", srv::Json("Someone else")}});
    check(a.revision == b.revision && a.revision.size() == 16, "same list, same revision");
    check(ui::List(changed).revision != a.revision, "a changed entry changes the revision");
    check(ui::List({srv::Json("ab")}).revision != ui::List({srv::Json("a"), srv::Json("b")}).revision, "entry boundaries count");
    check(ui::List({}).revision != ui::List({srv::Json("")}).revision, "an empty entry counts");

    // Large lists, paged through replies and with the smallest and largest ids.
    const ui::List many(payees(2000));
    walk(many, 0, ui::maxPage, "2000 payees");
    walk(many, INT64_MIN, ui::maxPage, "2000 payees, longest id");
    walk(many, 7, 7, "2000 payees, limit 7");
    const ui::List inventory(items(300));
    walk(inventory, 9223372036854775807, ui::maxPage, "300 long items");
    walk(ui::List({}), 1, ui::maxPage, "empty list");

    // inventory.changed carries the first page in one record.
    {
        srv::Json data = srv::Json::object({{"weight", srv::Json(std::int64_t{5})}, {"capacity", srv::Json(std::int64_t{30})}});
        check(ui::page(data, "items", "", inventory, 0, ui::maxPage, ui::eventBudget("inventory.changed", false)), "event page fits");
        const std::string text = ui::eventText("inventory.changed", data, false);
        check(text.size() <= maxText && srv::Json::parse(text).ok(), "inventory.changed within one record and valid");
        check(data.find("next_cursor")->is_string(), "a large inventory's event says there is more");
        const ui::List small(items(3));
        srv::Json d2 = srv::Json::object();
        check(ui::page(d2, "items", "", small, 0, ui::maxPage, ui::eventBudget("inventory.changed", false)) &&
                  d2.find("next_cursor")->is_null() && d2.find("items")->as_array().size() == 3,
              "a small inventory's event is complete");
    }

    // A page inside another result (bank.summary): prefixed fields, within the budget left.
    {
        srv::Json out = srv::Json::object({{"cash", srv::Json(std::int64_t{1})}, {"transactions", srv::Json(srv::JsonArray{})}});
        check(ui::page(out, "payees", "payees_", many, 0, ui::maxPage, ui::replyBudget(3)), "summary page fits");
        check(out.find("payees_total") && out.find("payees_next_cursor") && out.find("payees_revision") && !out.find("total"),
              "summary page fields are prefixed");
        check(ui::replyText(3, out).size() <= maxText, "summary within one record");
        check(startWith(*out.find("payees_next_cursor"), many).code.empty(), "the summary's cursor continues the list");
    }

    // Every budget is respected exactly, and pages are full.
    for (std::size_t budget = 60; budget <= 2000; budget += 7) {
        srv::Json out = srv::Json::object();
        const bool ok = ui::page(out, "items", "", many, 0, ui::maxPage, budget);
        if (!ok)
            continue;
        const std::size_t used = out.dump().size();
        check(used <= budget, "budget " + std::to_string(budget) + " respected (" + std::to_string(used) + ")");
        const auto n = out.find("items")->as_array().size();
        if (n < ui::maxPage)
            check(used + many.sizes[n] + 1 > budget - 8, "budget " + std::to_string(budget) + ": the page is full");
    }
    {
        // An entry that cannot fit even alone is refused, never cut.
        const ui::List huge({srv::Json(std::string(5000, 'x'))});
        srv::Json out = srv::Json::object();
        check(!ui::page(out, "items", "", huge, 0, ui::maxPage, ui::replyBudget(1)), "an entry too large alone is refused");
    }

    // Parameters: limits and cursors.
    const srv::Json okLimit(std::int64_t{5});
    check(ui::start(nullptr, nullptr, many).offset == 0 && ui::start(nullptr, nullptr, many).limit == ui::maxPage, "defaults");
    check(ui::start(nullptr, &okLimit, many).limit == 5, "limit 5");
    for (const srv::Json &bad : {srv::Json(std::int64_t{0}), srv::Json(std::int64_t{51}), srv::Json(std::int64_t{-1}), srv::Json("5"), srv::Json(2.5)})
        check(ui::start(nullptr, &bad, many).code == "invalid_params", "bad limit " + bad.dump());
    const std::string rev = many.revision;
    for (const std::string &bad : {std::string(""), std::string("x"), rev, rev + ".", rev + ".x", rev + ".-1", rev + ".01", rev + ". 5",
                                   rev + ".5x", rev + ".99999999999999999999999", std::string("ABCDEF0123456789.5"), rev.substr(1) + ".5", rev + "0.5",
                                   std::string(ui::maxCursor + 1, '1')})
        check(startWith(srv::Json(bad), many).code == "invalid_params", "malformed cursor \"" + bad + "\"");
    check(startWith(srv::Json(std::int64_t{5}), many).code == "invalid_params", "a cursor must be a string");
    check(startWith(srv::Json(a.revision + ".5"), many).code == "cursor_expired", "a cursor of another revision expires");
    check(startWith(srv::Json(rev + ".2000"), many).code == "cursor_expired", "a cursor past the end expires");
    check(startWith(srv::Json(rev + ".0"), many).code == "cursor_expired", "offset 0 was never sent");
    check(startWith(srv::Json(rev + ".1999"), many).offset == 1999, "a cursor gives its offset");
    check(startWith(srv::Json(), many).offset == 0, "a null cursor starts at the first page");
}
} // namespace

int main() {
    try {
        run();
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    std::cout << "ui-pages: " << checks << " checks passed\n";
    return 0;
}
