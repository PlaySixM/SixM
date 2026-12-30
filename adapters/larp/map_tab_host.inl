// The Online tab in the game (map_tab.hpp says what and why). Runs in the script loop. Included by vicehook_callback.cpp
// before the presenter, which owns it.
bool ownFlag(const std::wstring &name);  // vicehook_callback.cpp, further down
class MapTabHost {
    struct Memory {
        bool read(uint64_t address, void *out, size_t n) const { return native_cash::peek(address, out, n); }
        bool write(uint64_t address, const void *in, size_t n) {
            __try { std::memcpy(reinterpret_cast<void *>(address), in, n); std::atomic_thread_fence(std::memory_order_release); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
    };
    struct Natives {
        bool add(const map_tab::Listed &l) {
            struct alignas(16) Status { uint32_t hash, pad[3]; float x, y, z, w; } s{l.name, {}, l.x, l.y, l.z, 0};
            static_assert(sizeof(Status) == 32);
            const auto ok = vh::invoke<int>(map_tab::addNative, &s, Hash(l.row));
            return returned() && (ok & 0xFF) != 0;
        }
        void remove(const map_tab::Listed &l) { vh::invoke<int>(map_tab::removeNative, Hash(l.name), Hash(l.row)); }
    };
    /// SixM's labels in the game's text table (map_tab.hpp "text"). A text is {functions, words}, as the game's own; its
    /// functions are the game's except the first, which would free it. Nothing here is ever freed: the game may read it.
    class Texts {
        struct alignas(16) Text { uint64_t functions; const char *words; };
        struct Label { uint32_t hash; uint8_t turn; char words[2][40]; };
        static constexpr size_t most = 512;  // SixM's five and one per place ever listed (races, homes for sale, businesses)
        inline static std::array<Text, most> texts{};
        inline static std::array<Label, most> labels{};
        inline static std::array<uint64_t, 7> functions{};
        inline static size_t count{};
        static void *keep(void *self, unsigned) { return self; }
        static bool call(uint64_t function, uint64_t lock) {
            __try { reinterpret_cast<void (*)(uint64_t)>(function)(lock); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        int state{};  // 0: not looked at, 1: usable, -1: not the build this was written for
        map_tab::TextTable table;

        bool put(Memory &m, uint64_t base, size_t from) {  // labels `from` and after, those that are not in the table yet
            if (!call(base + map_tab::lockRva, base + map_tab::textLockRva)) { state = -1; return false; }
            // Under the lock the table cannot be taken away: looked up again, not remembered.
            const bool ok = map_tab::textTable(m, base, table);
            bool last = false;
            for (size_t i = from; ok && i < count; ++i) last = map_tab::putText(m, table, labels[i].hash, uint64_t(&texts[i]));
            call(base + map_tab::unlockRva, base + map_tab::textLockRva);
            return ok && last;
        }
        bool add(uint32_t hash, const char *words) {
            if (count == most) return false;
            auto &l = labels[count];
            l.hash = hash;
            std::snprintf(l.words[0], sizeof l.words[0], "%s", words);
            texts[count++] = {uint64_t(functions.data()), l.words[0]};
            return true;
        }

      public:
        /// 1: SixM's own texts are in the table. 0: the game has not loaded it yet. -1: they cannot be.
        int look(Memory &m, uint64_t base) {
            if (state < 0) return -1;
            if (!map_tab::textTable(m, base, table)) return 0;
            if (!state) {
                // A text that is always there ("Races") says whether the table and its texts are what this build has.
                map_tab::TextPlace races;
                uint64_t f{};
                std::array<uint8_t, 12> in{}, out{};
                if (!map_tab::textPlace(m, table, map_legend::nameLabel(map_legend::style("race")), races) || !races.text) return 0;
                state = m.read(races.text, &f, 8) && f == base + map_tab::textFunctionsRva && m.read(f, functions.data(), sizeof functions) &&
                        m.read(base + map_tab::lockRva, in.data(), in.size()) && in == map_tab::lockBytes &&
                        m.read(base + map_tab::unlockRva, out.data(), out.size()) && out == map_tab::unlockBytes ? 1 : -1;
                if (state < 0) return -1;
                functions[0] = reinterpret_cast<uint64_t>(&keep);
                for (const char *t : map_tab::texts) add(map_tab::joaat(t), t);
            }
            put(m, base, 0);
            return state;
        }
        bool has(Memory &m, uint32_t label) const {
            map_tab::TextPlace p;
            return state > 0 && map_tab::textPlace(m, table, label, p) && p.text >= uint64_t(texts.data()) && p.text < uint64_t(texts.data() + count);
        }
        /// The words of a label, new or changed. The game reads one of two copies, and only the other is ever written.
        bool set(Memory &m, uint64_t base, uint32_t hash, const char *words) {
            if (state <= 0) return false;
            size_t i = 0;
            while (i < count && labels[i].hash != hash) ++i;
            if (i == count) return add(hash, words) && put(m, base, i);
            auto &l = labels[i];
            if (std::strcmp(l.words[l.turn], words) != 0) {
                l.turn ^= 1;
                std::snprintf(l.words[l.turn], sizeof l.words[0], "%s", words);
                std::atomic_thread_fence(std::memory_order_release);
                *const_cast<const char *volatile *>(&texts[i].words) = l.words[l.turn];
            }
            return true;
        }
    };

    Memory memory;
    Natives natives;
    Texts texts;
    map_tab::Listing listing;
    uint64_t base{}, nextLook{}, nextRows{}, nextTexts{};
    std::array<map_tab::Node, 2> nodes{};
    std::vector<uint32_t> tabs;
    std::size_t rowsSaid = std::size_t(-1);
    int lastCondition{-2}, nodesSaid{}, tabsSaid{}, knownSaid{-2}, refusals{}, textsNow{};
    bool baseRead{}, textsSaid{}, tableMissed{}, listed{}, installed{}, lastByServer{};

    static void say(const char *format, ...) {
        char line[400];
        va_list a;
        va_start(a, format);
        std::vsnprintf(line, sizeof line, format, a);
        va_end(a);
        logLine(line);
    }
    /// The labels are put in before the map is first opened, session or not, and again when the game has another table.
    void lookTexts() {
        textsNow = texts.look(memory, base);
        if (!textsNow && listed && !tableMissed) {
            tableMissed = true;
            say("SixM map tab: the map is up and the game's text table is not found; SixM's own texts are left out until it is");
        }
        if (textsSaid || !textsNow) return;
        textsSaid = true;
        if (textsNow < 0) { say("SixM map tab: the game's text table is not the known one; SixM's own texts are left out"); return; }
        std::string names;
        for (const char *t : map_tab::texts) { names += texts.has(memory, map_tab::joaat(t)) ? " \"" : " NOT \""; names += t; names += '"'; }
        say("SixM map tab: in the game's text table:%s", names.c_str());
    }
    void look() {
        std::vector<uint32_t> now;
        const bool read = map_tab::tabs(memory, base, now);
        if (read && now != tabs && tabsSaid < 20) {
            ++tabsSaid;
            std::string ids;
            for (const auto id : now) { char t[12]; std::snprintf(t, sizeof t, " %08X", id); ids += t; }
            const bool there = std::find(now.begin(), now.end(), map_tab::tab) != now.end();
            say("SixM map tab: the game's list has %zu tabs, Online %s:%s", now.size(), there ? "is one of them" : "is NOT there", ids.c_str());
        }
        if (read) tabs = std::move(now);
        std::size_t known = 0;
        int first = 0;
        for (const auto &r : map_tab::rows) {
            const int k = map_tab::rowKnown(memory, base, r.id);
            if (&r == map_tab::rows.data()) first = k;
            known += k == 1;
        }
        listed = known != 0;
        if (const int now2 = first < 0 ? -1 : int(known); now2 != knownSaid) {
            knownSaid = now2;
            if (now2 < 0) say("SixM map tab: the game has not loaded its list file yet");
            else say("SixM map tab: the game's list file has %zu of SixM's %zu rows%s", known, map_tab::rows.size(),
                     known ? "" : ": it is the game's own file, not SixM's");
        }
        const int c = map_tab::condition(memory, base, map_tab::treeCondition);
        if (c != lastCondition) {
            lastCondition = c;
            say("SixM map tab: tree %s (condition B7BFECB7 %d)", c == 1 ? "7A6EB480" : "Story000", c);
        }
    }
    void lookNodes() {
        for (int i = 0; i < 2; ++i) {
            map_tab::Node n;
            if (!map_tab::node(memory, base, i == 1, n) || n == nodes[size_t(i)]) continue;
            nodes[size_t(i)] = n;
            if (nodesSaid >= 80) continue;
            ++nodesSaid;
            say("SixM map tab: %s page %08X%s, filter %08X, %u icons, %u groups", i ? "second" : "map", n.name,
                n.name == map_tab::tab ? " (Online)" : !n.name ? " (none: every icon shows)" : "", n.filter, n.icons, n.children);
        }
    }

    bool ready() {
        if (!baseRead) {
            baseRead = true;
            // Install-GameContent.ps1 writes it into Larp\mods with the two map files and removes it without them.
            installed = ownFlag(L"sixm-map.on");
            if (!installed) say("SixM map tab: off, its files are not installed (sixm-map.on): the launcher's setting, or no game content");
            else base = native_cash::buildBase(getGameBase());
        }
        if (!base) return false;
        if (const auto now = GetTickCount64(); now >= nextTexts) { nextTexts = now + (textsNow ? 2000 : 250); lookTexts(); }
        return true;
    }

  public:
    /// The player has the Online tab or one of its rows open: the big map's switch (map_filter.hpp) hides nothing of it.
    bool chosen() const { return base && map_tab::chosen(memory, base); }
    /// The session ended, or its server hides the tab ([client.hud] hide = "online_map"): the rows go, and the tab with them.
    void off(bool byServer) {
        if (byServer != lastByServer) {
            lastByServer = byServer;
            if (byServer) say("SixM map tab: off on this server ([client.hud] hide = online_map)");
        }
        if (const auto n = listing.clear(natives)) say("SixM map tab: %s; %zu entries taken out", byServer ? "switched off" : "the session ended", n);
        rowsSaid = std::size_t(-1);
        ready();
    }
    void frame(const std::vector<map_tab::Place> &places, float x, float y) {
        const auto now = GetTickCount64();
        lastByServer = false;
        if (!ready()) return;
        lookNodes();
        if (now >= nextLook) { nextLook = now + 2000; look(); }
        if (now < nextRows || !listed) return;
        nextRows = now + 500;
        auto want = map_tab::wanted(places, x, y, textsNow > 0);
        std::erase_if(want, [&](const map_tab::Listed &l) {  // the words first: an entry without them would be an empty line
            char words[40];
            if (!l.what) return false;
            map_tab::entryWords(words, sizeof words, l, x, y);
            return !texts.set(memory, base, l.name, words);
        });
        if (!listing.converge(want, natives, 4)) {
            nextRows = now + 5000;
            if (++refusals <= 5) say("SixM map tab: the game took no entry for a row; %zu of %zu are in", listing.size(), want.size());
        }
        if (listing.size() == want.size() && rowsSaid != want.size()) {
            rowsSaid = want.size();
            say("SixM map tab: %zu entries under the Online rows, from %zu places", want.size(), places.size());
        }
    }
};
