// 0.2.43 r4: the pocket limit's record reader (adapters/larp/native_cash.hpp limit::guardedFind, its diagnostics) and its
// retry (pocket_limit.hpp waiting). Windows only: the reader checks memory with VirtualQuery and reads under SEH.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "adapters/larp/native_cash.hpp"
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {
void check(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}

// 0.2.43 r4 (12-18): the pocket limit's reader
// (native_cash.hpp limit::guardedFind) over a fake item manager laid out as build 1.0.2.1's own code reads it (the lookup
// 0x00B1ED80: count +0x60, array +0x58, 0x68-byte records keyed at +0; 0x02EB6BB0: list record + 0x48, count + 0x50,
// {int64 most, uint32 variant} 0x10 apart). What it accepts, and what its diagnostics say when it refuses.
void pocketRecord() {
    namespace L = sixm::larp::native_cash::limit;
    constexpr std::uint32_t cash = sixm::larp::native_cash::walk::kMoneyItem;
    struct Fake {
        unsigned char manager[0x70]{};
        unsigned char records[3 * 0x68]{};
        unsigned char list[40 * 0x10]{};
    };
    auto fake = std::make_unique<Fake>();
    std::uint64_t managerPtr = reinterpret_cast<std::uint64_t>(fake->manager);
    const std::uint64_t base = reinterpret_cast<std::uint64_t>(&managerPtr) - L::kManagerRva;
    auto put = [](unsigned char *p, auto v) { std::memcpy(p, &v, sizeof v); };
    put(fake->manager + L::kRecordsOff, reinterpret_cast<std::uint64_t>(fake->records));
    put(fake->manager + L::kRecordCountOff, std::uint16_t(3));
    const std::uint32_t keys[3] = {0x10u, cash, 0xF0000000u};
    for (int i = 0; i < 3; ++i) put(fake->records + i * 0x68, keys[i]);
    unsigned char *rec = fake->records + 0x68;
    put(rec + 8, std::uint64_t(0x1234));  // the item definition pointer (diagnostics only)
    put(rec + L::kMostListOff, reinterpret_cast<std::uint64_t>(fake->list));
    auto entries = [&](int count, std::int64_t most) {
        put(rec + L::kMostCountOff, std::uint16_t(count));
        for (int i = 0; i < 40; ++i) {
            put(fake->list + i * 0x10, i == 0 ? most : std::int64_t(999999999));
            put(fake->list + i * 0x10 + 8, i == 0 ? 0xD7E2D44Au : 0x1000u + std::uint32_t(i));
        }
    };
    {
        entries(0, 20000);
        L::Record r;
        L::Diag d;
        check(L::guardedFind(base, &r, &d) == 3 && d.step == L::Step::countZero, "r4: an empty list: refused, and the log says so");
        check(d.manager == managerPtr && d.n == 3 && d.index == 1 && d.key == cash && d.keyBefore == 0x10u && d.def == 0x1234 &&
                  d.list == reinterpret_cast<std::uint64_t>(fake->list) && d.count == 0 && d.recRead && std::uint32_t(d.raw[0]) == cash,
              "r4: the diagnostics hold every value the checks saw (manager, n, index, key, its neighbour, definition, list)");
    }
    {
        entries(2, 20000);
        L::Record r;
        L::Diag d;
        check(L::guardedFind(base, &r, &d) == 0 && d.step == L::Step::ok && r.count == 2 && r.entries[0].most == 20000 &&
                  r.entries[0].variant == 0xD7E2D44Au && r.entries[1].most == 999999999,
              "r4: the game's layout: the default variant's $20,000 and another variant's limit");
        check(sixm::larp::PocketLimit::plan(r.entries, r.count) == 1u, "r4: only the $20,000 entry would be raised");
        check(d.shown == 2 && d.first[0].most == 20000, "r4: the entries are logged");
    }
    {
        entries(20, 20000);
        L::Record r;
        L::Diag d;
        check(L::guardedFind(base, &r, &d) == 0 && r.count == 20, "r4: a list of 20 variants is read (was refused above 16)");
    }
    {
        entries(40, 20000);
        L::Record r;
        L::Diag d;
        check(L::guardedFind(base, &r, &d) == 3 && d.step == L::Step::countMany && d.count == 40 && d.shown == 8 && d.first[0].most == 20000,
              "r4: a list longer than SixM accepts: refused, its first 8 entries logged");
    }
    {
        put(fake->records + 0x68, 0x20u);  // no cash record
        L::Record r;
        L::Diag d;
        check(L::guardedFind(base, &r, &d) == 2 && d.step == L::Step::noKey && d.key == 0xF0000000u && d.index == 2,
              "r4: no record keyed by the cash item: the record found instead is named");
        put(fake->records + 0x68, cash);
    }
    {
        entries(2, 20000);
        put(rec + L::kMostListOff, std::uint64_t(0));
        L::Record r;
        L::Diag d;
        check(L::guardedFind(base, &r, &d) == 3 && d.step == L::Step::listNull, "r4: a null list: refused");
        put(rec + L::kMostListOff, reinterpret_cast<std::uint64_t>(fake->list));
    }
    {
        std::uint64_t none = 0;
        L::Record r;
        L::Diag d;
        check(L::guardedFind(reinterpret_cast<std::uint64_t>(&none) - L::kManagerRva, &r, &d) == 1 && d.step == L::Step::manager,
              "r4: no manager yet: not loaded");
    }
    // The retry: a refused record (data the game may build later) never switches the raise off for the run.
    sixm::larp::PocketLimit l;
    for (int i = 0; i < 20; ++i) l.waiting(1000);
    check(!l.off() && !l.raised() && l.effective() == 20000, "r4: retried for as long as the mirror wants it, the $20,000 pocket meanwhile");
    check(!l.due(true, 1000 + sixm::larp::PocketLimit::kRetryMs) && l.due(true, 1000 + sixm::larp::PocketLimit::kSlowRetryMs),
          "r4: after kMaxFailures tries, every 30 s");
    l.held(50000);
    check(l.raised() && l.effective() == sixm::larp::PocketLimit::kRaised, "r4: raised once a check passes");
}
}  // namespace

int main(int argc, char **argv) try {
    if (argc != 2 || std::string(argv[1]) != "pocket-record") {
        std::cerr << "usage: pocket-record-tests pocket-record\n";
        return 2;
    }
    pocketRecord();
    std::cout << "passed pocket-record\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
