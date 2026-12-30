// SixM app on the game's phone: the module's page model, the client's relay and the records between them.
// No game is involved (docs/NATIVE_PHONE_APP.md).
#include "adapters/larp/native_phone.hpp"
#include "adapters/larp/phone_contacts.hpp"
#include "client/native_phone.hpp"
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
void check(bool condition, const char* description) {
    if (!condition) throw std::runtime_error(std::string("native phone: ") + description);
}
int32_t field(const std::vector<int32_t>& v, std::string_view name) {
    const auto names = sixm::larp::phone::fieldNames();
    for (size_t i = 0; i < names.size(); ++i) if (names[i].name == name) return v[i];
    throw std::runtime_error("native phone: no field " + std::string(name));
}
}

namespace {
// The game's loaded scripts as phone_contacts reads them: the image header, a heap and one program in it.
struct Scripts {
    static constexpr std::uint64_t image = 0x7FFD00000000ull, program = 0xA7E210000ull;
    mutable std::map<std::uint64_t, std::uint8_t> bytes;
    mutable int writes{};
    int writesAllowed{1000};
    // What the game has allocated: {begin, end}. The program lies in the third one, not at its start.
    std::vector<std::pair<std::uint64_t, std::uint64_t>> regions{
        {0x56DA0000ull, 0x56DB0000ull}, {0x900000000ull, 0x908000000ull}, {program - 0x30000, program + 0x1040000}, {0x7FFD00000000ull, 0x7FFD0B000000ull}};
    bool loaded{true};
    bool region(std::uint64_t from, std::uint64_t& begin, std::uint64_t& end) const {
        for (const auto& r : regions) {
            if (r.second <= from || (!loaded && r.second > program && r.first <= program)) continue;
            begin = r.first, end = r.second;
            return true;
        }
        return false;
    }
    bool peek(std::uint64_t a, std::uint32_t& v) const { return read(a, &v, 4); }
    template <class T> void set(std::uint64_t a, T v) {
        std::uint8_t raw[sizeof v];
        std::memcpy(raw, &v, sizeof v);
        for (std::size_t i = 0; i < sizeof v; ++i) bytes[a + i] = raw[i];
    }
    bool read(std::uint64_t a, void* out, std::size_t n) const {
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = bytes.find(a + i);
            if (it == bytes.end()) return false;
            static_cast<std::uint8_t*>(out)[i] = it->second;
        }
        return true;
    }
    bool write(std::uint64_t a, const void* data, std::size_t n) const {
        if (writes >= writesAllowed) return false;
        ++writes;
        for (std::size_t i = 0; i < n; ++i) bytes[a + i] = static_cast<const std::uint8_t*>(data)[i];
        return true;
    }
    static constexpr std::uint64_t code() { return program + sixm::larp::phone_contacts::codeStart + sixm::larp::phone_contacts::function; }
    Scripts() {
        namespace pc = sixm::larp::phone_contacts;
        set<std::uint32_t>(image + 0x3C, 0x100);
        set<std::uint32_t>(image + 0x108, pc::gameBuild);
        set<std::uint32_t>(image + 0x150, pc::imageSize);
        set<std::uint32_t>(program + pc::hashOff, pc::sharedProgram);
        set<std::uint64_t>(program + pc::codeOff, program + pc::codeStart);
        set<std::uint32_t>(program + pc::codeBytesOff, pc::sharedCodeBytes);
        for (std::size_t i = 0; i < pc::length; ++i) bytes[code() + i] = pc::stock[i];
    }
    std::uint8_t at(std::size_t i) const { return bytes.at(code() + i); }
    bool stock() const {
        for (std::size_t i = 0; i < sixm::larp::phone_contacts::length; ++i)
            if (at(i) != sixm::larp::phone_contacts::stock[i]) return false;
        return true;
    }
};

void phoneContactsTest() {
    namespace pc = sixm::larp::phone_contacts;
    std::uint64_t at = 0;
    {
        // On a SixM body the function stores the hash, jumps over the check and takes Lucia's; nothing else changes.
        Scripts game;
        pc::Contacts contacts;
        check(!contacts.step(game, game.image, false, 0, 1000) && game.stock() && !game.writes, "Contacts: nothing outside a session");
        check(!contacts.step(game, game.image, true, pc::jason, 1300) && game.stock() && !contacts.safe(), "Contacts: the story character is left alone");
        check(contacts.step(game, game.image, true, 0, 1600) && contacts.safe(), "Contacts: Lucia's list on a SixM body");
        const std::uint8_t branch[5] = {0xB8, 0x65, 0x69, 0x19, 0xA4}, lucia[4] = {0x3E, 0x71, 0x1F, 0xA6};
        for (std::size_t i = 0; i < pc::length; ++i) {
            const auto want = i >= 19 && i < 24 ? branch[i - 19] : i >= 38 && i < 42 ? lucia[i - 38] : pc::stock[i];
            check(game.at(i) == want, "Contacts: exactly the nine bytes");
        }
        pc::Search search;
        check(pc::find(game, game.image, search, at, 100000) == pc::Found::patched && at == game.code() && search.program == game.program, "Contacts: found again");
        // The game loaded its scripts again: done again at the next check, without another line.
        for (std::size_t i = 0; i < pc::length; ++i) game.bytes[game.code() + i] = pc::stock[i];
        check(!contacts.due(1700) && contacts.due(1850), "Contacts: asked four times a second");
        check(!contacts.step(game, game.image, true, 0, 4000) && !game.stock() && contacts.safe(), "Contacts: kept after a reload");
        // A story character, or the session's end, gets the game's own function back.
        check(contacts.step(game, game.image, true, pc::lucia, 4300) && game.stock() && !contacts.safe(), "Contacts: back for the story character");
        check(contacts.step(game, game.image, true, 0x1234u, 4600) && contacts.safe(), "Contacts: any body without a list");
        check(contacts.step(game, game.image, false, 0, 4601) && game.stock() && !contacts.safe(), "Contacts: back when the session ends");
    }
    {
        // Native call operands the game may have bound are kept as they are.
        Scripts game;
        for (std::size_t i = 0; i < pc::length; ++i) if (pc::native(i)) game.bytes[game.code() + i] = 0x5A;
        pc::Contacts contacts;
        check(contacts.step(game, game.image, true, 0, 1000) && contacts.safe() && game.at(5) == 0x5A && game.at(32) == 0x5A, "Contacts: bound calls");
    }
    // Anything unexpected: not a byte is written, and it stays off with the warning in its place.
    const auto refused = [](Scripts& game, const char* what) {
        const auto before = game.bytes;
        pc::Contacts contacts;
        check(contacts.step(game, game.image, true, 0, 1000) && contacts.off() && !contacts.safe() && !contacts.due(90000) &&
              !game.writes && game.bytes == before, what);
    };
    for (std::size_t i = 0; i < pc::length; ++i) {
        if (pc::native(i)) continue;
        Scripts game;
        game.bytes[game.code() + i] ^= 1;
        refused(game, "Contacts: any other byte in the function refuses");
    }
    { Scripts game; game.set<std::uint32_t>(game.image + 0x108, pc::gameBuild + 1); refused(game, "Contacts: another game build"); }
    // Not this program: another size, another hash, a copy of the words elsewhere. Never written, looked for again later, and
    // said once after a minute.
    for (int what = 0; what < 3; ++what) {
        Scripts game;
        if (what == 0) game.set<std::uint32_t>(game.program + pc::codeBytesOff, pc::sharedCodeBytes + 1);
        if (what == 1) game.set<std::uint32_t>(game.program + pc::hashOff, 1);
        if (what == 2) game.set<std::uint64_t>(game.program + pc::codeOff, 0xA00000180ull);
        pc::Contacts contacts;
        int lines = 0;
        for (std::uint64_t now = 1000; now < 200000; now += 1000)
            if (contacts.due(now) && contacts.step(game, game.image, true, 0, now)) ++lines;
        check(lines == 1 && !contacts.safe() && !contacts.off() && !game.writes && game.stock(), "Contacts: another program");
    }
    {
        Scripts game;  // not loaded yet: waits, then does it
        game.loaded = false;
        pc::Contacts contacts;
        check(!contacts.step(game, game.image, true, 0, 1000) && !contacts.off() && !contacts.due(5999) && contacts.due(6000), "Contacts: waits for the scripts");
        game.loaded = true;
        check(contacts.step(game, game.image, true, 0, 6000) && contacts.safe(), "Contacts: once they are loaded");
    }
    {
        // A big heap is looked through in slices, one a pass, and the program is found all the same.
        Scripts game;
        game.regions.insert(game.regions.begin() + 1, {0x800000000ull, 0x840000000ull});
        pc::Contacts contacts;
        int passes = 0;
        while (!contacts.safe() && passes < 100) {
            check(contacts.due(1000 + passes), "Contacts: the search goes on at the next pass");
            contacts.step(game, game.image, true, 0, 1000 + passes++);
        }
        check(passes > 4 && passes < 20 && !game.stock(), "Contacts: found in slices");
    }
    {
        Scripts game;  // the second write fails: the function still behaves as the game's own, and it is off
        game.writesAllowed = 1;
        pc::Contacts contacts;
        check(contacts.step(game, game.image, true, 0, 1000) && contacts.off() && !contacts.safe(), "Contacts: a failed write turns it off");
        for (std::size_t i = 0; i < 5; ++i) check(game.at(19 + i) == pc::stock[19 + i], "Contacts: the check is still the game's own");
    }
    {
        Scripts game;
        pc::Contacts contacts;
        contacts.switchOff();
        check(!contacts.due(1000) && !contacts.step(game, game.image, true, 0, 1000) && game.stock(), "Contacts: switched off");
    }
}
}

void nativePhoneTest() {
    phoneContactsTest();
    using namespace sixm;
    using namespace sixm::larp;
    using phone::Press;

    // Names: unique fields and channels, hashed like the pause page's.
    {
        std::set<std::string> seen;
        for (const auto& f : phone::fieldNames()) check(seen.insert(f.name).second, "field names are unique");
        std::set<uint32_t> hashes;
        for (const auto& c : phone::channels()) check(hashes.insert(phone::channel(c.name)).second, "channel hashes are unique");
        check(!hashes.count(phone::channel("SIXM_PHONE_ENTER")) && hashes.count(phone::channel("SIXM_PHONE_MARKET")),
              "no focus activation, only explicit selection");
        check(phone::channel("SIXM_PHONE_BUY") == pause_page::joaat("sixm_phone_buy", false), "channels are lowercased");
    }

    {
        phone::PanelVisit visit;
        const auto& event = visit.event;
        check(!visit.sample(1, 21, 0, true, false, true), "no panel receiver leaves the directory alone");
        check(!visit.sample(2, 21, 42, false, true, true), "no synthetic open on connection");
        check(visit.sample(10, 21, 42, true, false, true) && event.version == 1 && event.pid == 21 &&
              event.connection == 42 && event.serial && event.stamp == 10 && event.visible, "first entry");
        const auto serial = event.serial;
        check(visit.sample(11, 21, 42, false, false, true) && event.serial == serial, "retry a busy mailbox");
        visit.dirty = false;
        check(!visit.sample(25, 21, 42, true, false, true), "row refocus cannot reopen");
        check(visit.sample(111, 21, 42, true, false, true) && event.serial == serial &&
              event.stamp == 111 && event.visible, "keepalive preserves serial");
        visit.dirty = false;
        check(visit.sample(112, 21, 42, false, false, false) && !event.visible, "unsafe state closes immediately");
        check(visit.sample(113, 21, 42, false, false, true) && !event.visible, "retry failed close");
        visit.dirty = false;
        check(!visit.sample(250, 21, 42, true, false, true), "recovery requires a new visit");
        check(!visit.sample(275, 21, 42, true, true, true), "exit wins over focus");
        check(visit.sample(300, 21, 42, true, false, true) && event.serial == serial + 1 && event.visible, "revisit");
        visit.dirty = false;
        check(visit.sample(301, 21, 42, false, true, true) && !event.visible, "leaving closes before next heartbeat");
        check(visit.sample(310, 21, 42, true, false, true) && event.visible, "new visit replaces unsent close");
        check(!visit.sample(315, 21, 43, false, false, true) && !event.visible, "no heartbeat crosses admissions");
    }

    PhoneView view{};
    view.version = 1;
    view.connection = 42;
    view.dealerKnown = view.dealerOpen = 1;
    view.cash = 2'000'000;
    view.bank = 5'000'000;
    view.items[0] = {3'092'250, 1, 0, 1};
    view.items[3] = {6'500'000, 1, 1, 0};
    phone::Model m;

    // Offline: only the page bools.
    auto v = m.values(nullptr, false);
    check(field(v, "offline") && field(v, "atDirectory") && field(v, "realtyList") && !field(v, "inDealer"), "offline directory");
    check(!field(v, "cash"), "offline shows no money");

    {
        phone::Model board;
        phone::PressFrame input{phone::Page::directory};
        input.offer(Press::refresh, 0);
        input.offer(Press::period, 0);
        input.offer(Press::market, 0);
        check(input.resolved() == Press::market, "explicit market press ignores hidden controls");
        auto data = view;
        check(!board.press(Press::market, 0, &data) && board.page == phone::Page::directory,
              "disabled site cannot open");
        data.market.state = PhoneMarket::State::idle;
        check(field(board.values(&data, true), "marketEnabled"), "connected directory shows the market");
        check(board.press(Press::market, 0, &data).action == PhoneAction::refreshMarket, "select loads public board");
        const auto loading = board.values(&data, true);
        check(field(loading, "onMarket") && field(loading, "inDealer") && !field(loading, "atDirectory") &&
              field(loading, "marketWait") && !field(loading, "marketReady"), "only native market page has focus");
        phone::PressFrame hidden{board.page};
        hidden.offer(Press::dealer, 0);
        hidden.offer(Press::buy, 0);
        hidden.offer(Press::homeBuy, 0);
        check(hidden.resolved() == Press::none, "hidden shop commands ignored");
        constexpr auto fixture = R"({"updated":1000000,"sixm":{"price":0.00012345,"cap":125000,"vol":{"h24":512.34,"m5":0}},"sol":141.25})";
        using State = PhoneMarket::State;
        data.market = client::marketSnapshot(fixture, 1000001);
        auto shown = board.values(&data, true);
        check(field(shown, "marketReady") && field(shown, "marketCap") == 12500000 &&
              field(shown, "marketPrice") == 12345 && field(shown, "marketSol") == 14125 &&
              field(shown, "marketVolume") == 51234 && field(shown, "range3"), "prices, scale and default day");
        check(!board.press(Press::period, 0, &data), "volume period never sends a command");
        shown = board.values(&data, true);
        check(field(shown, "range0") && field(shown, "hasVolume") && field(shown, "marketVolume") == 0,
              "zero is a valid volume");
        board.press(Press::period, 0, &data);
        check(field(board.values(&data, true), "noVolume"), "missing volume does not pretend to be zero");
        check(client::marketSnapshot(fixture, 1200001).state == State::unavailable &&
              client::marketSnapshot(fixture, 1).state == State::unavailable, "reject stale and future timestamps");
        for (auto bad : {"", "{}", "[]", "<html>", R"({"updated":1000000,"sixm":null})",
                         R"({"updated":1000000,"sixm":{"price":1,"cap":1e19},"sol":2})"})
            check(client::marketSnapshot(bad, 1000001).state == State::unavailable, "bad board cannot display a price");
        data.market = {State::unavailable};
        check(field(board.values(&data, true), "marketError") &&
              board.press(Press::refresh, 0, &data).action == PhoneAction::refreshMarket, "failure and retry");
        board.press(Press::back, 0, &data);
        check(field(board.values(&data, true), "atDirectory") && !field(board.values(&data, true), "onMarket"),
              "native Back restores directory");
        board.press(Press::market, 0, &data);
        board.reset();
        check(board.page == phone::Page::directory && board.marketRange == 3, "put away resets page and filters");
    }

    // A real native Select produced DEALER, COLOUR and PICK0 in one frame.
    for (auto page : {phone::Page::directory, phone::Page::dealer, phone::Page::dealerItem}) {
        phone::PressFrame input{page};
        input.offer(Press::dealer, 0);
        input.offer(Press::colourNext, 0);
        input.offer(Press::pick, 0);
        const auto expected = page == phone::Page::directory ? Press::dealer :
                              page == phone::Page::dealer ? Press::pick : Press::colourNext;
        check(input.resolved() == expected, "native Select cannot cascade through invisible pages");
    }
    phone::PressFrame conflict{phone::Page::propertyItem};
    conflict.offer(Press::homeBuy, 0);
    conflict.offer(Press::homeSell, 0);
    check(conflict.resolved() == Press::none, "conflicting order actions never spend");
    conflict.offer(Press::back, 0);
    check(conflict.resolved() == Press::back, "back always wins");
    phone::ContactsNotice contacts;
    check(!contacts.poll(false, 1000) && contacts.poll(true, 1000) && !contacts.poll(true, 1200) && contacts.poll(true, 1250),
          "Contacts warning: asked four times a second, in a session only");
    check(!contacts.show(false, true) && !contacts.show(true, false), "not as the story character, not without the phone");
    check(contacts.show(true, true) && !contacts.show(true, true) && !contacts.poll(true, 9000), "shown once in a game run");
    phone::LeaveKey leave;
    check(!leave.update(true, true) && !leave.update(true, true), "Escape held since before the page opened does nothing");
    check(!leave.update(true, false) && leave.update(true, true) && !leave.update(true, true), "one press leaves once");
    check(!leave.update(true, false) && !leave.update(false, true) && !leave.update(true, true), "a press while the page is closed is not kept");
    phone::MarketKeys keys;
    check(!keys.keep(1000, false, false) && keys.keep(1010, true, true), "the page has the keyboard: the game gets no key");
    keys.key(0x1B, true);
    check(keys.escape() && keys.keep(1020, true, true) && keys.keep(1030, false, false) && keys.keep(1300, false, false),
          "the Escape that closed the page is kept from the game while it is held");
    keys.key(0x1B, false);
    check(!keys.keep(1310, false, false) && !keys.keep(1320, false, false), "and the next one is the game's");
    check(!keys.keep(1400, true, false), "a page still loading leaves the game its Back key");
    keys.key(0x1B, true);
    check(keys.keep(1410, true, false) && keys.keep(1500, false, false), "but not Escape");
    keys.key(0x1B, false);
    keys.key(0x1B, true);
    keys.key(0x1B, false);
    check(keys.escape(), "an Escape shorter than a frame closes the page too");
    (void)keys.keep(3000, false, false);
    check(!keys.escape(), "once");
    // Directory -> dealer asks for the dealer's state.
    auto ask = m.press(Press::dealer, 0, &view);
    check(ask.action == PhoneAction::refreshDealer && m.page == phone::Page::dealer, "dealer opens with a refresh");
    v = m.values(&view, true);
    check(field(v, "onDealer") && field(v, "inDealer") && !field(v, "atDirectory"), "dealer page");
    check(field(v, "dListed0") && !field(v, "dListed1") && field(v, "dPrice0") == 309'225'000 && field(v, "cash") == 200'000'000, "dealer rows (cents)");

    // A row not listed does nothing; a listed one opens the vehicle.
    check(!m.press(Press::pick, 1, &view) && m.page == phone::Page::dealer, "unlisted row");
    m.press(Press::pick, 0, &view);
    check(m.page == phone::Page::dealerItem && m.item == 0, "vehicle page");
    v = m.values(&view, true);
    check(field(v, "dSel0") && field(v, "selPrice") == 309'225'000 && field(v, "col0") && field(v, "deliverNow"), "vehicle defaults");
    check(!field(v, "garageAllowed") && field(v, "noGarageHome"), "no garage without a home");
    check(!m.press(Press::deliverGarage, 0, &view) && !m.garage, "garage refused without a home");

    // A home with a garage makes garage delivery possible; Next cycles the owned garages.
    view.homes[2].owned = view.homes[2].hasGarage = 1;
    view.homes[5].owned = view.homes[5].hasGarage = 1;
    for (int i = 0; i < 3; ++i) m.press(Press::colourNext, 0, &view);
    m.press(Press::deliverGarage, 0, &view);
    check(m.garage && m.garageHome == 2 && m.colour == 3, "garage picks the first owned garage");
    m.press(Press::garageNext, 0, &view);
    check(m.garageHome == 5, "next garage");
    m.press(Press::garageNext, 0, &view);
    check(m.garageHome == 2, "garages wrap");
    v = m.values(&view, true);
    check(field(v, "gHome2") && !field(v, "gHome5") && field(v, "col3") && !field(v, "col0") && field(v, "canBuy"), "garage choice shown");

    {
        auto poor = view;
        poor.cash = 100100; poor.bank = 0;
        check(!m.press(Press::buy, 0, &poor) && field(m.values(&poor,true), "shortCash"), "short vehicle funds");
        poor.bank = poor.items[0].price - poor.cash;
        check(m.canBuy(&poor), "exact combined vehicle funds");
        poor.items[0].cashOnly = 1;
        check(!m.canBuy(&poor), "cash-only dealer excludes bank");
    }
    // Buy: one request with everything; busy until the client answers that serial.
    ask = m.press(Press::buy, 0, &view);
    check(ask.action == PhoneAction::buyVehicle && ask.slot == 0 && ask.colour == 3 && ask.garage == 1 && ask.home == 2, "buy request");
    m.sent(77);
    v = m.values(&view, true);
    check(field(v, "rWorking") && !field(v, "canBuy"), "working while unanswered");
    check(!m.press(Press::buy, 0, &view), "no second buy while busy");
    {
        auto navigating = m;
        navigating.press(Press::back, 0, &view);
        check(navigating.busy(&view) && !navigating.press(Press::pick, 0, &view), "back preserves pending order");
        navigating.reset();
        check(navigating.busy(&view) && !navigating.press(Press::property, 0, &view), "put away preserves pending order");
    }
    view.answered = 77;
    view.result = PhoneResult::funds;
    v = m.values(&view, true);
    check(field(v, "rFunds") && !field(v, "rWorking") && field(v, "canBuy"), "result shown");
    view.homes[2].hasGarage = 0;
    check(!m.press(Press::buy, 0, &view), "stale garage selection refused");
    view.homes[2].hasGarage = 1;
    for (int i = 0; i < 3; ++i) m.press(Press::colourNext, 0, &view);
    check(m.colour == 0, "colours wrap");

    // An aircraft never goes to a garage.
    m.press(Press::back, 0, &view);
    m.press(Press::pick, 3, &view);
    check(!m.press(Press::deliverGarage, 0, &view) && !m.garage, "aircraft not to a garage");
    v = m.values(&view, true);
    check(field(v, "selAir") && !field(v, "noGarageHome") && !field(v, "rFunds"), "aircraft page, result cleared");
    check(field(v, "dPrice3") == 650'000'000, "price in cents");

    // Back twice reaches the directory; the phone put away resets.
    m.press(Press::back, 0, &view);
    m.press(Press::back, 0, &view);
    check(m.page == phone::Page::directory, "back to the directory");
    m.press(Press::property, 0, &view);
    m.reset();
    check(m.page == phone::Page::directory && m.item == -1, "reset");

    // Property: list, detail, buy only when for sale and not owned, sell only when owned and priced.
    view.propertyKnown = view.propertyOpen = 1;
    view.homes[3] = {};
    view.homes[3].listed = 1;
    view.homes[3].forSale = 1;
    view.homes[3].price = 8500;
    view.homes[3].salePrice = 5100;
    view.homes[3].garageSlots = 4;
    ask = m.press(Press::property, 0, &view);
    check(ask.action == PhoneAction::refreshProperty, "property refresh");
    m.press(Press::home, 3, &view);
    check(m.page == phone::Page::propertyItem && m.home == 3, "home page");
    check(!m.values(&view, true).empty() && field(m.values(&view, true), "atDirectory"), "the SixM app shows its directory under SixM Realty");
    v = m.values(&view, true);
    check(field(v, "pSel3") && field(v, "homePrice") == 850'000 && !field(v, "realtyList") && field(v, "onPropertyItem") && field(v, "selForSale") && field(v, "canBuyHome") && !field(v, "canSellHome"), "home for sale");
    check(m.press(Press::homeSell, 0, &view).action == PhoneAction::none, "cannot sell what you do not own");
    ask = m.press(Press::homeBuy, 0, &view);
    check(ask.action == PhoneAction::buyHome && ask.slot == 3, "home buy");
    m.sent(78);
    view.homes[3].owned = 1;
    view.answered = 78;
    view.result = PhoneResult::bought;
    v = m.values(&view, true);
    check(field(v, "rDone") && field(v, "selOwned") && field(v, "canSellHome") && !field(v, "canBuyHome"), "owned home");
    check(m.press(Press::homeRoute, 0, &view).action == PhoneAction::routeHome, "waypoint");

    // SixM Realty opened from the Real Estate tile: a row works without the directory press.
    {
        phone::Model fresh;
        fresh.press(Press::home, 3, &view);
        check(fresh.page == phone::Page::propertyItem, "a home row from the Real Estate tile");
        fresh.press(Press::back, 0, &view);
        check(fresh.page == phone::Page::property && field(fresh.values(&view, true), "realtyList"), "back to the list");
        check(!fresh.press(Press::pick, 7, &view) && fresh.page == phone::Page::property, "dealer rows only on the dealer");
    }
    // Huge balances are clamped, never wrapped.
    view.cash = 50'000'000;
    check(field(m.values(&view, true), "cash") == INT32_MAX, "cash clamped");

    // ---- the client: commands, replies --------------------------------------------------------------------------------
    char command[320];
    PhoneRequest q{};
    q.action = PhoneAction::buyVehicle;
    q.slot = 0; q.colour = 3; q.garage = 1; q.home = 2;
    check(client::phoneCommand(q, 9, command, sizeof(command)), "buy command");
    check(std::string(command) == R"(ui {"id":3,"method":"online.dealer.buy","params":{"slot":0,"colour":3,"delivery":"garage","home":"vc-heights","key":"phone-9"}})", "buy command text");
    q.garage = 0;
    check(client::phoneCommand(q, 10, command, sizeof(command)) &&
          std::string(command) == R"(ui {"id":3,"method":"online.dealer.buy","params":{"slot":0,"colour":3,"delivery":"now","key":"phone-10"}})", "buy now text");
    q.slot = 5;
    check(!client::phoneCommand(q, 11, command, sizeof(command)), "empty dealer slot refused");
    q.slot = 0; q.colour = 6;
    check(!client::phoneCommand(q, 11, command, sizeof(command)), "colour out of range refused");
    q = {}; q.action = PhoneAction::sellHome; q.slot = 7;
    check(client::phoneCommand(q, 12, command, sizeof(command)) &&
          std::string(command) == R"(ui {"id":3,"method":"online.property.sell","params":{"id":"pegassi-residences","key":"phone-12"}})", "sell text");
    q.slot = 8;
    check(!client::phoneCommand(q, 13, command, sizeof(command)), "home slot out of range refused");

    namespace json = msix::rt::json;
    json::Value r;
    json::ParseError err;
    check(json::parse(R"({"enabled":true,"cash":1500.9,"bank":-3,"items":[{"slot":0,"model":"apc","price":3092250,"air":false,"garage":true},
        {"slot":1,"model":"lazer","price":1},{"slot":9,"model":"apc","price":1},{"slot":3,"model":"lazer","price":6500000,"air":true}],
        "homes":[{"id":"key-lento-house","garage":true},{"id":"nowhere","garage":true}]})", r, err), "dealer json");
    PhoneView pv{};
    client::phoneDealerFromResult(r, pv);
    check(pv.dealerKnown && pv.dealerOpen && pv.cash == 1500 && pv.bank == 0, "dealer money");
    check(pv.items[0].listed && pv.items[0].garage && !pv.items[1].listed && pv.items[3].listed && pv.items[3].air, "slot must match its model");
    check(pv.homes[4].hasGarage && !pv.homes[4].owned && !pv.homes[2].hasGarage, "garage homes (ownership comes from SixM Realty)");
    check(json::parse(R"({"enabled":true,"cash":10,"bank":20,"homes":[{"id":"starlet-motel","price":8500,"owned":false,"for_sale":true,
        "sale_price":5100,"garage_slots":4},{"id":"rico-huxley","price":0,"owned":true,"current":true,"for_sale":false}]})", r, err), "property json");
    client::phonePropertyFromResult(r, pv);
    check(pv.propertyOpen && pv.homes[3].listed && pv.homes[3].forSale && pv.homes[3].price == 8500 && pv.homes[3].garageSlots == 4, "home rows");
    check(pv.homes[0].owned && pv.homes[0].current && !pv.homes[2].listed && pv.homes[4].hasGarage, "owned home, garage flag kept");
    {
        phone::Model listing;
        listing.press(Press::property,0,&pv);
        listing.press(Press::home,3,&pv);
        check(!listing.press(Press::homeBuy,0,&pv) && field(listing.values(&pv,true),"shortHomeCash"),"short home funds");
        pv.bank = 8490;
        check(listing.canBuyHome(&pv),"exact combined home funds");
        pv.homes[3].cashOnly = 1;
        check(!listing.canBuyHome(&pv),"cash-only property excludes bank");
        check(json::parse(R"({"enabled":false,"homes":[{"id":"rico-huxley","price":0},{"id":"vc-heights","price":45000},{"id":"starlet-motel","price":8500,"owned":true}]})",r,err),"legacy catalogue");
        client::phonePropertyFromResult(r,pv);
        check(pv.propertyOpen && pv.homes[0].listed && !pv.homes[2].listed && pv.homes[3].listed && !pv.homes[3].forSale,"browse free and owned, hide unverified interiors");
        check(json::parse(R"({"enabled":false,"browse":true,"homes":[{"id":"rico-huxley","price":0,"available":false},{"id":"banner-hotel","price":0,"available":true}]})",r,err),"free listing");
        client::phonePropertyFromResult(r,pv);
        check(pv.propertyOpen && !pv.homes[0].listed && pv.homes[1].listed && !pv.homes[3].listed,"hide unavailable and stale listings");
    }
    check(client::phoneResultFromCode("insufficient_funds") == PhoneResult::funds && client::phoneResultFromCode("no_garage") == PhoneResult::noGarage &&
          client::phoneResultFromCode("whatever") == PhoneResult::failed, "refusal codes");

    // The relay end to end over the mappings: once per serial, only for its connection, the answer in the view.
    client::PhoneWallet wallet;
    check(wallet.notice(R"({"t":"event","name":"wallet.changed","data":{"cash":100000,"bank":0},"script":false})"),
          "real activation wallet arrives before the phone");
    check(!wallet.notice(R"({"t":"event","name":"wallet.changed","data":{"cash":3,"bank":2},"script":true})") &&
          !wallet.notice(R"({"t":"event","name":"wallet.changed","data":{"cash":0},"script":false})") &&
          !wallet.notice(R"({"t":"event","name":"wallet.changed","data":{"cash":1,"bank":-1},"script":false})") &&
          !wallet.notice(R"({"t":"event","name":"wallet.changed","data":{"cash":1,"bank":2}})") &&
          wallet.cash == 100000 && wallet.bank == 0, "script, incomplete or invalid wallet cannot replace the account");
    const DWORD pid = GetCurrentProcessId() ^ 0x40000000u;
    HeldChannel<PhoneRequest> requests;
    HeldChannel<PhoneView> views;
    {
        client::NativePhone first;
        check(first.bind(pid) && requests.available(pid) && views.available(pid), "connected before rejoin");
    }
    HeldChannels::sweep();
    check(!requests.available(pid) && !views.available(pid), "orphaned wallet and requests released on disconnect");
    client::MarketFeed feed(+[]() -> PhoneMarket {
        return {PhoneMarket::State::ready, 123, 456, 789, {1, 2, 3, 4}};
    });
    client::NativePhone relay;
    check(relay.bind(pid, &feed), "relay binds after rejoin");
    check(requests.available(pid) && views.available(pid), "module side opens");
    Id now = GetTickCount64(), issued = 0;
    std::string sent;
    auto send = [&](const char* cmd) { sent = cmd; return ++issued + 1000; };
    relay.tick(now, send, wallet);
    PhoneView published{};
    check(views.read(pid, published) && published.connection && published.pid == pid, "view published");
    check(published.cash == 100000 && published.bank == 0 &&
          field(phone::Model{}.values(&published, true), "cash") == 10000000, "wallet delivered as cents before any shop response");
    for (int i = 0; i < 50; ++i) {
        now += 100;
        relay.tick(now, send, wallet);
        check(views.read(pid,published) && phoneFresh(published.stamp,now) && published.cash == 100000,
              "native reader stays online across repeated polls without reopening its mapping");
    }
    PhoneRequest req{};
    req.pid = pid; req.connection = published.connection; req.serial = 5; req.stamp = now; req.action = PhoneAction::buyHome; req.slot = 3;
    check(requests.write(pid, req), "request written");
    relay.tick(now + 40, send);
    check(sent.find("online.property.buy") != std::string::npos && sent.find("starlet-motel") != std::string::npos && issued == 1, "sent once");
    relay.tick(now + 80, send);
    check(issued == 1, "a serial is sent once");
    Message reply{Kind::result};
    reply.request = 1001;
    reply.text = R"({"t":"reply","id":3,"ok":false,"code":"insufficient_funds","message":"Not enough money"})";
    check(relay.reply(reply), "reply taken");
    check(relay.view().answered == 5 && relay.view().result == PhoneResult::funds, "refusal reaches the view");
    req.serial = 6; req.connection = 1; req.stamp = now + 100;
    check(requests.write(pid, req), "foreign request written");
    relay.tick(now + 140, send);
    check(issued == 1, "another connection's request is ignored");
    req.connection = published.connection;
    check(requests.write(pid, req), "retry on own connection");
    relay.tick(now + 180, [](const char*) -> Id { return 0; });
    check(relay.view().answered == 6 && relay.view().result == PhoneResult::unavailable, "failed send releases order");
    req.serial = 5;
    check(requests.write(pid, req), "replay older order");
    relay.tick(now + 220, send);
    check(issued == 1, "older order ignored after intervening press");
    req.serial = 7; req.action = PhoneAction::refreshDealer;
    check(requests.write(pid, req), "slow refresh");
    relay.tick(now + 260, send);
    req.serial = 8; req.action = PhoneAction::buyHome; req.stamp = now + 300;
    check(requests.write(pid, req), "queued order");
    relay.tick(now + 8300, send);
    relay.tick(now + 8340, send);
    reply.request = 1002;
    check(!relay.reply(reply) && issued == 2 && relay.view().answered == 8 &&
          relay.view().result == PhoneResult::unavailable, "expired order resolved without spending, late reply ignored");
    req.serial = 9; req.action = PhoneAction::refreshProperty; req.stamp = now + 8400;
    check(requests.write(pid, req), "refresh sent before a wallet change");
    relay.tick(now + 8400, send, wallet);
    check(wallet.notice(R"({"t":"event","name":"wallet.changed","data":{"cash":0,"bank":100000},"script":false})"),
          "deposit can empty the cash account");
    reply.request = 1003;
    reply.text = R"({"t":"reply","id":3,"ok":true,"result":{"enabled":true,"cash":100000,"bank":0,"homes":[]}})";
    check(relay.reply(reply), "older realty reply received");
    relay.tick(now + 8440, send, wallet);
    check(views.read(pid, published) && published.cash == 0 && published.bank == 100000 &&
          field(phone::Model{}.values(&published, true), "bank") == 10000000, "old shop reply cannot undo bank deposit");

    check(published.market.state == PhoneMarket::State::idle, "no quote request on focus or shopping");
    req.action = PhoneAction::refreshMarket;
    req.serial = 10;
    req.stamp = now + 8500;
    check(requests.write(pid, req), "native market request written");
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
        relay.tick(now + 8500 + 300 * attempt, send, wallet);
        if (views.read(pid, published) && published.market.state == PhoneMarket::State::ready) break;
        Sleep(1);
    }
    check(issued == 3 && published.market.price == 123 && published.market.volume[3] == 4 &&
          published.bank == 100000 && published.answered == 8,
          "local quote reaches native phone without a game server call, wallet change or purchase response");
    check(feed.poll(now + 100000).state == PhoneMarket::State::unavailable, "cached quote expires");

}
