// Included by vicehook_callback.cpp on the game script fiber: car_parts.hpp on every car this game holds for SixM.
struct CarPartsHost {
    /// Every frame, after the cars' looks. Without the exact game build it does nothing (logged once).
    template <class Players, class Traffic> void frame(const Players &players, const Traffic &traffic) {
        const auto base = reinterpret_cast<uint64_t>(getGameBase());
        if (!checked_) {
            checked_ = true;
            guard_.memory().base = base;
            const char *why = parts::gate(guard_.memory(), base);
            on_ = !why;
            char line[160];
            std::snprintf(line, sizeof line, "SixM car parts: %s%s", why ? "guard off, " : "guard on", why ? why : "");
            logLine(line);
        }
        if (!on_) return;
        guard_.frame(base);
        auto look = [this](const Vehicle &car) {
            guard_.car(car.a, car.b, [this](parts::Case c, const parts::Found &f) { tell(c, f); });
        };
        players.forEachCar(look);
        traffic.forEachCar(look);
        if (guard_.off()) {
            on_ = false;
            logLine("SixM car parts: guard off, a car's draw data could not be written");
        }
    }

private:
    /// The first rebuilds, then one line a minute; a car it saved is always worth a line, up to 40.
    void tell(parts::Case c, const parts::Found &f) {
        const auto now = GetTickCount64();
        char line[256];
        if (c == parts::Case::saved) {
            if (saved_++ >= 40) return;
            std::snprintf(line, sizeof line,
                          "SixM car parts: SAVED car=%016llX:%016llX not drawn for %u frames, %u of %u drawn parts point at a freed record "
                          "(crash 0x11622F without the rebuild) saved=%u rebuilds=%u",
                          (unsigned long long)f.a, (unsigned long long)f.b, f.missed, f.stale, f.of, saved_, guard_.rebuilds());
        } else {
            if (guard_.rebuilds() > 5 && now < nextLine_) return;
            nextLine_ = now + 60000;
            std::snprintf(line, sizeof line, "SixM car parts: rebuild car=%016llX:%016llX not drawn for %u frames, state=0x%04X rebuilds=%u",
                          (unsigned long long)f.a, (unsigned long long)f.b, f.missed, unsigned(f.state), guard_.rebuilds());
        }
        logLine(line);
    }
    parts::Guard<parts::Image> guard_;
    bool checked_{}, on_{};
    unsigned saved_{};
    uint64_t nextLine_{};
};
