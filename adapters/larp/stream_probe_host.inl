// In-game probes of server-sent content, run only when
// their request file exists in %LOCALAPPDATA%\SixM\Launcher\stream\ (no file: nothing happens, no native is called):
//
//   probe-txd.txt    "<dictionary> <texture>": T2. Requests the streamed dictionary by its 64-bit key, logs whether the
//                    game knows it and when it loads, draws the texture in the middle of the screen for 60 s
//                    (_DRAW_SCRIPT_SPRITE_WITH_UV: dictionary key, texture joaat, as VISE's ui_kit_draw.luau), then lets
//                    it go and logs whether it unloads.
//   probe-model.txt  "<model>": N1/M1. Logs IS_MODEL_IN_CDIMAGE / IS_MODEL_VALID, requests the model by its 64-bit
//                    key for up to 20 s, creates it 3 m in front of the player, keeps it 60 s, deletes it and lets the
//                    model go.
//
// Every step is a "SixM stream probe:" line in ViceHook.log. Included in vicehook_callback.cpp (natives, logLine).
struct StreamProbeHost {
    enum class Step { idle, txdRequest, txdDraw, txdRelease, modelRequest, modelShown, done };
    Step txd = Step::idle, model = Step::idle;
    std::string dict, texture, modelName;
    std::uint64_t dictKey{}, modelKey{};
    std::uint32_t textureHash{};
    ULONGLONG nextCheck{}, since{}, nextRequest{};
    Object shown{};
    std::filesystem::path root;

    static bool ok() { return returned(); }
    static std::uint32_t joaat(const std::string &s) {
        std::uint32_t h = 0;
        for (unsigned char c : s) {
            h += static_cast<std::uint32_t>(c >= 'A' && c <= 'Z' ? c + 32 : c);
            h += h << 10;
            h ^= h >> 6;
        }
        h += h << 3;
        h ^= h >> 11;
        return h + (h << 15);
    }
    static void say(const std::string &line) { logLine(("SixM stream probe: " + line).c_str()); }
    static bool readWords(const std::filesystem::path &p, std::string &a, std::string &b) {
        std::ifstream in(p);
        if (!in) return false;
        in >> a >> b;
        const auto good = [](const std::string &s) {
            return s.size() <= 63 && std::all_of(s.begin(), s.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; });
        };
        return !a.empty() && good(a) && good(b);
    }

    void tick(ULONGLONG now) {
        if (root.empty()) {
            if (const char *local = std::getenv("LOCALAPPDATA"); local && *local)
                root = std::filesystem::path(local) / SIXM_SERVICE_FOLDER / "Launcher" / "stream";
            else
                return;
        }
        if (now >= nextCheck && txd == Step::idle && model == Step::idle) {
            nextCheck = now + 2000;
            std::error_code ec;
            std::string a, b;
            if (std::filesystem::exists(root / "probe-txd.txt", ec) && readWords(root / "probe-txd.txt", a, b) && !b.empty()) {
                dict = a, texture = b;
                dictKey = sixm::rage::key64(dict);
                textureHash = joaat(texture);
                txd = Step::txdRequest;
                since = now;
                char line[200];
                std::snprintf(line, sizeof line, "T2 start: dictionary %s key %016llX, texture %s joaat %08X", dict.c_str(),
                              (unsigned long long)dictKey, texture.c_str(), textureHash);
                say(line);
                std::filesystem::remove(root / "probe-txd.txt", ec);  // once per request file
            } else if (std::filesystem::exists(root / "probe-model.txt", ec) && readWords(root / "probe-model.txt", a, b)) {
                modelName = a;
                modelKey = sixm::rage::key64(modelName);
                model = Step::modelRequest;
                since = now;
                const auto inImage = vh::invoke<std::uint64_t>(0x8E930071290C4928ull, modelKey) & 0xFF;  // IS_MODEL_IN_CDIMAGE
                const bool inOk = ok();
                const auto valid = vh::invoke<std::uint64_t>(0xF848F103C6D37271ull, modelKey) & 0xFF;     // IS_MODEL_VALID
                char line[220];
                std::snprintf(line, sizeof line, "N1 start: model %s key %016llX in_cdimage=%d valid=%d (calls %s)", modelName.c_str(),
                              (unsigned long long)modelKey, int(inImage), int(valid), inOk && ok() ? "ok" : "failed");
                say(line);
                std::filesystem::remove(root / "probe-model.txt", ec);
            }
        }
        tickTxd(now);
        tickModel(now);
    }

    void tickTxd(ULONGLONG now) {
        switch (txd) {
        case Step::txdRequest: {
            if (now >= nextRequest) {
                nextRequest = now + 1000;
                vh::invoke<void>(0x4B9BA7B224E42F80ull, dictKey, 0ull);  // REQUEST_STREAMED_TXD
                const auto exists = vh::invoke<std::uint64_t>(0x883D2D2F45FE9C4Dull, dictKey) & 0xFF;  // DOES_STREAMED_TXD_EXIST
                const auto loaded = vh::invoke<std::uint64_t>(0xEAF6001B418DA6E2ull, dictKey) & 0xFF;  // HAS_STREAMED_TXD_LOADED
                char line[160];
                std::snprintf(line, sizeof line, "T2 %llu ms: exists=%d loaded=%d", (unsigned long long)(now - since), int(exists), int(loaded));
                say(line);
                if (loaded) {
                    const auto inDict = vh::invoke<std::uint64_t>(0x42128CC45D5AE796ull, dictKey, std::uint64_t(textureHash)) & 0xFF;  // _IS_TEXTURE_IN_DICT
                    say(std::string("T2 loaded; texture in dictionary: ") + (inDict ? "yes" : "no") + "; drawing it for 60 s");
                    txd = Step::txdDraw;
                    since = now;
                } else if (now - since > 15000) {
                    say("T2 failed: not loaded after 15 s");
                    txd = Step::txdRelease;
                    since = now;
                }
            }
            break;
        }
        case Step::txdDraw:
            vh::invoke<void>(0xE374C7EB303387C6ull, 4ull);  // SET_SCRIPT_GFX_DRAW_ORDER: above the HUD
            vh::invoke<void>(0x9F47B86CD5A28148ull, dictKey, std::uint64_t(textureHash), 0.5f, 0.5f, 0.25f, 0.25f * 16.f / 9.f, 0.f, 255ull,
                             255ull, 255ull, 255ull, 0.f, 0.f, 1.f, 1.f);  // _DRAW_SCRIPT_SPRITE_WITH_UV
            if (now - since > 60000) {
                say("T2 drawn for 60 s; letting the dictionary go");
                txd = Step::txdRelease;
                since = now;
            }
            break;
        case Step::txdRelease:
            if (since == now) vh::invoke<void>(0x089D534D7DCD0C82ull, dictKey);  // SET_STREAMED_TXD_AS_NO_LONGER_NEEDED
            if (now - since > 5000) {
                const auto loaded = vh::invoke<std::uint64_t>(0xEAF6001B418DA6E2ull, dictKey) & 0xFF;
                say(std::string("T2 done; 5 s after release loaded=") + (loaded ? "1 (still resident)" : "0 (unloaded)"));
                txd = Step::idle;
            }
            break;
        default: break;
        }
    }

    void tickModel(ULONGLONG now) {
        switch (model) {
        case Step::modelRequest: {
            if (now < nextRequest) break;
            nextRequest = now + 500;
            vh::invoke<void>(0x9DB903CF05D701C5ull, modelKey, 0ull);  // REQUEST_MODEL
            const auto loaded = vh::invoke<std::uint64_t>(0x622A2E49ED7C4747ull, modelKey) & 0xFF;  // HAS_MODEL_LOADED
            if (!loaded) {
                if (now - since > 20000) {
                    say("N1 failed: model not loaded after 20 s");
                    model = Step::done;
                }
                break;
            }
            char line[120];
            std::snprintf(line, sizeof line, "N1 model loaded after %llu ms", (unsigned long long)(now - since));
            say(line);
            const Ped me = PLAYER::PLAYER_PED_ID();
            const Vector3 at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
            const float heading = ENTITY::GET_ENTITY_HEADING(me);  // radians in GTA VI (furniture_host.inl)
            const Vector3 front{at.x - std::sin(heading) * 3.f, at.y + std::cos(heading) * 3.f, at.z};
            Object o{};
            if (!spawnObject(modelKey, front, &o) || !o.valid()) {
                say("N1 failed: spawnObject refused the model");
                model = Step::done;
                break;
            }
            ENTITY::SET_ENTITY_AS_MISSION_ENTITY(o, TRUE, TRUE);
            shown = o;
            std::snprintf(line, sizeof line, "N1 object created 3 m in front (ref %016llX); kept 60 s: walk into it (collision?)", (unsigned long long)o.a);
            say(line);
            model = Step::modelShown;
            since = now;
            break;
        }
        case Step::modelShown:
            if (now - since > 60000) {
                if (shown.valid() && ENTITY::DOES_ENTITY_EXIST(shown)) {
                    Entity ref = shown;
                    ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&ref));
                }
                shown = Object{};
                vh::invoke<void>(0xD742B065B5269106ull, modelKey);  // SET_MODEL_AS_NO_LONGER_NEEDED
                say("N1 done: object deleted, model let go");
                model = Step::done;
            }
            break;
        case Step::done: model = Step::idle; break;
        default: break;
        }
    }
};
