// The big map's Online switch in the game (map_filter.hpp has the logic and says what is read and why). Runs in the
// script loop, every frame while the map is open. Included by vicehook_callback.cpp before the presenter, which owns it.
class MapFilterHost {
    struct Memory {
        bool read(uint64_t address, void *out, size_t n) const { return native_cash::peek(address, out, n); }
    };
    struct Natives {
        bool hide(int h) {
            vh::invoke<BOOL>(0x40E921D099D2C9B5ull, h, Hash(map_filter::hiddenModifier));  // BLIP_ADD_MODIFIER
            return returned();
        }
        void show(int h) { vh::invoke<BOOL>(0xC2873E904FA62842ull, h, Hash(map_filter::hiddenModifier)); }  // BLIP_REMOVE_MODIFIER
        void add(int h, uint32_t modifier) { vh::invoke<BOOL>(0x40E921D099D2C9B5ull, h, Hash(modifier)); }
    };
    Memory memory;
    Natives natives;
    map_filter::Hidden hidden;
    map_filter::Mode mode{};
    map_filter::Reason reason{map_filter::Reason::offline};
    map_filter::Press press;
    std::vector<map_filter::Blip> game;
    uint64_t base{}, nextLook{}, nextAsk{}, nextStatus{}, lastSerial{}, lastFrame{}, openedAt{}, padRetry{};
    uint32_t openFrames{};
    int lastState{-100}, statesSaid{}, gapsSaid{}, probes{}, looksSaid{};
    map_filter::Patience patience;
    map_filter::Look found;
    uint64_t noticeUntil{};
    bool verified{};
    bool loaded{}, baseRead{}, open{}, probed{}, controller{}, counted{}, lastTab{};
    HeldChannel<map_filter::Ask> asks;
    RecordChannel<map_filter::Status> statusChannel;
    bool statusTried{}, statusOpen{};
    using PadState = DWORD(WINAPI *)(DWORD, void *);
    PadState padState{};
    bool padTried{};

    static std::filesystem::path file() {
        const char *local = std::getenv("LOCALAPPDATA");
        return local && *local ? std::filesystem::path(local) / SIXM_SERVICE_FOLDER / "map-filter.cfg" : std::filesystem::path();
    }
    void load() {
        if (loaded) return;
        loaded = true;
        const auto path = file();
        if (path.empty()) return;
        std::ifstream in(path, std::ios::binary);
        char text[64]{};
        in.read(text, sizeof text - 1);
        mode = map_filter::settingFrom({text, size_t(in.gcount())});
    }
    void choose(map_filter::Mode m, const char *how) {
        if (m == mode) return;
        mode = m;
        nextLook = nextStatus = 0;
        char line[120];
        std::snprintf(line, sizeof line, "SixM map filter: %s (%s)", map_filter::label(m), how);
        logLine(line);
        const auto path = file();
        if (path.empty()) return;
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << map_filter::settingText(m);
        if (!out) logLine("SixM map filter: the choice could not be saved");
    }
    void refuse(map_filter::Reason why) {
        if (reason == why) return;
        reason = why;
        nextStatus = 0;
        noticeUntil = GetTickCount64() + map_filter::noticeMs;
        const auto back = hidden.restore(natives);
        char line[160];
        std::snprintf(line, sizeof line, "SixM map filter off: %s (%zu icons given back)", map_filter::text(why), back);
        logLine(line);
    }
    void records(uint64_t now) {
        if (now >= nextAsk) {
            nextAsk = now + 100;
            map_filter::Ask ask{};
            if (asks.read(GetCurrentProcessId(), ask) && ask.version == map_filter::Ask::currentVersion &&
                ask.pid == GetCurrentProcessId() && ask.serial && ask.serial != lastSerial) {
                lastSerial = ask.serial;
                choose(map_filter::modeOf(ask.mode), "F8");
            }
        }
        if (now < nextStatus) return;
        nextStatus = now + 500;
        if (!statusTried) { statusTried = true; statusOpen = statusChannel.open(GetCurrentProcessId(), true); }
        if (!statusOpen) return;
        map_filter::Status s{};
        s.pid = GetCurrentProcessId();
        s.stamp = now;
        s.mode = uint8_t(mode);
        s.reason = uint8_t(reason);
        s.open = open;
        s.hidden = uint32_t(hidden.list().size());
        statusChannel.transfer(s, true);
    }
    /// O, or the left stick pressed in (the map uses neither). Only for the game's own window.
    bool pressed(bool blocked, uint64_t now) {
        DWORD pid{};
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        const bool ours = pid == GetCurrentProcessId();
        const bool key = ours && (GetAsyncKeyState('O') & 0x8000) != 0;
        if (!padTried) {
            padTried = true;
            if (HMODULE m = LoadLibraryW(L"xinput1_4.dll")) padState = reinterpret_cast<PadState>(GetProcAddress(m, "XInputGetState"));
        }
        bool stick = false;
        if (ours && padState && now >= padRetry) {
            struct { DWORD packet; WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; } pad{};
            if (padState(0, &pad) == ERROR_SUCCESS) {
                stick = (pad.buttons & 0x0040) != 0;  // XINPUT_GAMEPAD_LEFT_THUMB
                if (pad.buttons || std::abs(int(pad.lx)) > 12000 || std::abs(int(pad.ly)) > 12000) controller = true;
            } else {
                padRetry = now + 2000;  // asking for a pad that is not there is slow
                controller = false;
            }
        }
        if (key) controller = false;
        return press.step(open && !blocked, key || stick);
    }
    /// Once, on one blip (a few, when the modifier is not seen on the first: a blip on a person or car keeps it elsewhere):
    /// hiding must leave the blip's other modifiers alone. The game replaces a modifier by another of
    /// the same group; if the hidden one is in such a group, the switch would cost blips their colour or icon, so it is
    /// refused.
    bool probe(const std::vector<int> &want) {
        if (probed) return true;
        for (const int h : want) {
            if (probes >= 8) { probed = true; break; }
            const auto before = std::find_if(game.begin(), game.end(), [h](const map_filter::Blip &b) { return b.handle == h; });
            if (before == game.end() || before->hidden || !before->modifiers) continue;
            const map_filter::Blip was = *before;
            ++probes;
            if (!natives.hide(h)) { natives.show(h); return false; }
            std::vector<map_filter::Blip> after;
            const bool read = map_filter::blips(memory, base, after) == map_filter::Pool::ok;
            const auto is = std::find_if(after.begin(), after.end(), [h](const map_filter::Blip &b) { return b.handle == h; });
            const auto lost = read && is != after.end() ? map_filter::lost(was, *is) : std::vector<uint32_t>{};
            char line[200];
            std::snprintf(line, sizeof line, "SixM map filter check: blip %08X style %08X had %u modifiers, now %u, hidden %s, lost %zu", h, was.style,
                          was.modifiers, read && is != after.end() ? is->modifiers : 0, read && is != after.end() && is->hidden ? "yes" : "not seen", lost.size());
            logLine(line);
            natives.show(h);
            for (const auto m : lost) natives.add(h, m);
            if (!lost.empty()) return false;
            if (read && is != after.end() && is->hidden) { probed = true; break; }
        }
        return true;  // none of these has a modifier to lose: looked at again next time
    }
    void look(const std::vector<map_filter::Blip> &own, map_filter::Mode does, uint64_t now) {
        if (now < nextLook) return;
        nextLook = now + 250;
        game.clear();
        if (!map_filter::showsGame(does) || (does != map_filter::Mode::all && !probed)) {
            const bool ok = map_filter::blips(memory, base, game, &found) == map_filter::Pool::ok && map_filter::agrees(game, own, &found);
            if (!ok && !patience.waiting() && looksSaid < 20) {
                ++looksSaid;
                logLine(("SixM map filter: the icons' pool " + map_filter::explain(found) + "; trying again").c_str());
            }
            const bool giveUp = patience.out(ok);
            if (!ok) game.clear();
            if (!ok && !map_filter::showsGame(does)) {  // Game only hides SixM's own: no list needed
                if (!giveUp) return;                      // what is hidden stays so until the next look
                logLine(("SixM map filter: the icons' pool still " + map_filter::explain(found)).c_str());
                return refuse(map_filter::Reason::pool);
            }
        }
        const auto want = map_filter::wanted(does, game, own);
        if (!probe(want)) return refuse(map_filter::Reason::native);
        const auto before = hidden.list().size();
        const auto step = hidden.converge(want, game, natives, 200);
        if (step == map_filter::Hidden::Step::refused) return refuse(map_filter::Reason::native);
        if (step == map_filter::Hidden::Step::more) nextLook = now;  // on with it next frame
        if (!counted && !want.empty()) {
            counted = true;
            char line[160];
            std::snprintf(line, sizeof line, "SixM map filter: %zu icons in the game, %zu SixM's, %zu to hide", game.size(), own.size(), want.size());
            logLine(line);
            if (!game.empty()) logLine(("SixM map filter: the icons' pool " + map_filter::explain(found)).c_str());
            verified = false;
        } else if (!verified && step == map_filter::Hidden::Step::done && !game.empty() && before && before == hidden.list().size()) {  // one look later: did the game do it?
            verified = true;
            size_t done = 0;
            for (const int h : hidden.list())
                done += std::any_of(game.begin(), game.end(), [h](const map_filter::Blip &b) { return b.handle == h && b.hidden; });
            char line[120];
            std::snprintf(line, sizeof line, "SixM map filter: %zu of %zu carry the game's hidden mark now", done, hidden.list().size());
            logLine(line);
        }
    }

  public:
    /// Everything back at once: SixM left, the server changed, the session ended.
    void off() {
        if (const auto n = hidden.restore(natives)) {
            char line[100];
            std::snprintf(line, sizeof line, "SixM map filter: the session ended; %zu icons given back", n);
            logLine(line);
        }
        open = false;
        load();
        reason = map_filter::Reason::offline;
        records(GetTickCount64());
        lastFrame = 0;
    }
    /// True: the map is open, draw again next frame. `onlineTab`: the game's list stands on SixM's own tab (map_tab.hpp).
    bool frame(const std::vector<map_filter::Blip> &own, bool onlineTab, bool blocked, PresenterText &text, HudText &hud) {
        const auto now = GetTickCount64();
        load();
        if (!baseRead) { baseRead = true; base = native_cash::buildBase(getGameBase()); }
        if (reason == map_filter::Reason::offline) reason = map_filter::Reason::none;
        // Whether SixM's script runs while the map is open differs by host and by the pause setting: a stop is said, so
        // a test shows why the switch did nothing.
        if (lastFrame && now - lastFrame > 1500 && gapsSaid < 5) {
            ++gapsSaid;
            char line[120];
            std::snprintf(line, sizeof line, "SixM map filter: SixM's script stood still for %llu ms", (unsigned long long)(now - lastFrame));
            logLine(line);
        }
        lastFrame = now;
        records(now);
        if (!base) { refuse(map_filter::Reason::build); return false; }
        const int state = map_filter::mapState(memory, base);
        if (state != lastState && statesSaid < 40) {
            ++statesSaid;
            char line[80];
            std::snprintf(line, sizeof line, "SixM map filter: map state %d -> %d", lastState, state);
            logLine(line);
        }
        lastState = state;
        if (state == -1) { open = false; refuse(map_filter::Reason::map); return false; }
        if (reason == map_filter::Reason::map) reason = map_filter::Reason::none;  // it can be read again
        const bool shown = state == map_filter::mapShown;
        if (shown != open) {  // a refusal over the pool is for this opening only
            patience.reset();
            if (reason == map_filter::Reason::pool) reason = map_filter::Reason::none;
        }
        if (shown && !open) {
            openedAt = now; openFrames = 0; nextLook = nextStatus = 0; counted = false;
            if (reason != map_filter::Reason::none) noticeUntil = now + map_filter::noticeMs;
        }
        if (!shown && open) {
            const auto back = hidden.restore(natives);
            char line[140];
            std::snprintf(line, sizeof line, "SixM map filter: map closed after %llu ms and %u frames; %zu icons given back",
                          (unsigned long long)(now - openedAt), openFrames, back);
            logLine(line);
            nextStatus = 0;
        }
        open = shown;
        const bool hit = open && pressed(blocked, now);
        if (!open) { press.step(false, false); return false; }
        ++openFrames;
        if (hit && reason == map_filter::Reason::pool) {  // asked again: the pool gets another chance, with the same choice
            reason = map_filter::Reason::none;
            patience.reset();
            nextLook = nextStatus = 0;
        } else if (hit && reason == map_filter::Reason::none) choose(map_filter::next(mode), "key on the map");
        if (reason != map_filter::Reason::none) return refused(now, text, hud);
        const auto does = map_filter::effective(mode, onlineTab);
        if (onlineTab != lastTab) {  // at once, not a quarter of a second late
            lastTab = onlineTab;
            nextLook = 0;
            char line[140];
            std::snprintf(line, sizeof line, "SixM map filter: the Online tab is %s; the switch stands on %s and does %s", onlineTab ? "chosen" : "left",
                          map_filter::label(mode), map_filter::label(does));
            logLine(line);
        }
        look(own, does, now);
        if (reason != map_filter::Reason::none) return refused(now, text, hud);
        box(map_filter::hint(mode, controller, onlineTab), text, hud);
        return true;
    }

  private:
    /// Why the switch is off, for a few seconds; then the map is the game's alone.
    bool refused(uint64_t now, PresenterText &text, HudText &hud) {
        if (now >= noticeUntil) return false;
        box(map_filter::notice(reason, controller), text, hud);
        return true;
    }
    void box(const std::string &line, PresenterText &text, HudText &hud) {
        const auto b = map_filter::hintBox(hud.width(stripMarkup(line), map_filter::hintSize));
        fillBox(hud, b.x, b.y, b.w, b.h, 0x110718DBu);
        text.accent(b.x, b.y, b.h);
        text.spans(line, b.x + b.w / 2, hud.capsIn(b.y, b.h, b.size), b.size, 1, 1);
    }
};
