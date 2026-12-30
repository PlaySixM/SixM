// Included by vicehook_callback.cpp on the game script fiber (after returned()). 0.2.43: a car's look read and fitted
// with the mod-item natives (VEHICLES.md 3A fallback, adapters/larp/vehicle_look_apply.hpp). Only natives: the one game
// memory read is the result array _GET_POSSIBLE_PRESETS_FOR_VEHICLE hands out (copyOut, under SEH).
namespace vehiclelook {
// IN-GAME CHECK (VEHICLES.md step 1): whether these read and fit anything on a ViceHook-created car outside the Mod Shop.
// The SixM Menu calls them on the player's own car (sixm_menu.cpp captureLook / lookTick); Kerosene in game on cars it
// spawns. Never checked by SixM on another player's copy.
constexpr uint64_t kGetModItem = 0x5F92584040AFFA8Bull;     // _GET_CURRENT_MOD_ITEM_IN_SLOT_ON_VEHICLE(Vehicle, slot)
constexpr uint64_t kAddModItem = 0xF8D9720AB9633C40ull;     // _ADD_MOD_ITEM_TO_VEHICLE
constexpr uint64_t kRemoveModItem = 0xBAF45734DD937C4Eull;  // _REMOVE_MOD_ITEM_FROM_VEHICLE (ViceHook removes trackers with it)
inline bool available() {
    static const bool ok = nativeExists(kGetModItem) != FALSE && nativeExists(kAddModItem) != FALSE && nativeExists(kRemoveModItem) != FALSE;
    return ok;
}
// 0.2.43 fix (two-client test 2026-12-18): radio and siren as look state slots (vlook::radioSlot, sirenSlot).
// GTA VI's radio natives take and return JOAAT32 station hashes (VISE explosions-radio-weapons-1.0.2.1.md 2.2; in this
// build's native table unnamed with the same argument cells). IN-GAME CHECK: every one of them on a ViceHook car.
constexpr uint64_t kEntityRadioStation = 0x383462BD52AD0E50ull;  // _GET_ENTITY_RADIO_STATION(Entity) -> u32 hash (0: none)
constexpr uint64_t kEntityRadioIsOn = 0x2D6C7D8A73506B74ull;     // _GET_ENTITY_RADIO_IS_ON(Entity, BOOL) -> BOOL
constexpr uint64_t kChangeEntityRadio = 0xBB4785FF35F169D8ull;   // _CHANGE_ENTITY_RADIO_STATION(Entity, u32, BOOL, BOOL)
constexpr uint64_t kEntityRadioOn = 0x31B01D2DA84EFE7Bull;       // _TURN_ENTITY_RADIO_ON(Entity, BOOL)
constexpr uint64_t kEntityRadioOff = 0xE762788D92177600ull;      // _TURN_ENTITY_RADIO_OFF(Entity, BOOL)
constexpr uint64_t kPlayerRadioIndex = 0x3F95236C1750883Bull;    // GET_PLAYER_RADIO_STATION_INDEX() -> i32 (255: off)
constexpr uint64_t kRadioStationName = 0xFB9357464D7135EAull;    // GET_RADIO_STATION_NAME(i32) -> u32 hash on this build
constexpr uint64_t kSirenOn = 0x2BD8340A7E0612F6ull;             // IS_VEHICLE_SIREN_ON(Vehicle) -> BOOL
constexpr uint64_t kSetSiren = 0xBF8DB1700AE93DC1ull;            // SET_VEHICLE_SIREN(Vehicle, BOOL)
inline bool radioAvailable() {
    static const bool ok = nativeExists(kEntityRadioStation) != FALSE && nativeExists(kChangeEntityRadio) != FALSE;
    return ok;
}
/// The station the car plays (radioOff: off; -1: unknown). `playerInside`: the local player sits in it (the player's
/// radio is the car's: its index takes precedence over a cached vehicle station).
inline int64_t readRadio(Vehicle v, bool playerInside) {
    if (!radioAvailable()) return -1;
    if (playerInside && nativeExists(kPlayerRadioIndex)) {
        const int index = vh::invoke<int>(kPlayerRadioIndex);
        if (returned()) {
            if (index == 255 || index == -1) return vlook::radioOff;
            if (index >= 0 && index < 255 && nativeExists(kRadioStationName)) {
                const auto station = vh::invoke<uint32_t>(kRadioStationName, index);
                if (returned() && station) return station;
            }
        }
    }
    if (nativeExists(kEntityRadioIsOn)) {
        const BOOL on = vh::invoke<BOOL>(kEntityRadioIsOn, v, FALSE);
        if (returned() && !(uint32_t(on) & 0xFF)) return vlook::radioOff;
    }
    const uint32_t hash = vh::invoke<uint32_t>(kEntityRadioStation, v);
    if (returned() && hash) return hash;
    return -1;
}
inline void tuneRadio(Vehicle v, uint32_t station) {
    if (!radioAvailable()) return;
    if (station == vlook::radioOff) {
        if (nativeExists(kEntityRadioOff)) vh::invoke<BOOL>(kEntityRadioOff, v, TRUE);
        return;
    }
    if (nativeExists(kEntityRadioOn)) vh::invoke<BOOL>(kEntityRadioOn, v, TRUE);
    vh::invoke<BOOL>(kChangeEntityRadio, v, uint64_t(station), TRUE, FALSE);  // VISE: (entity, hash, true, false)
}
// ---- the car's condition (0.2.43 fix 3: one player's car damaged and smoking, fine on the other's screen) ----------------
// Read on the car the local player drives, set on every other copy. Smoke and fire follow the engine and tank health as
// the game itself does (no separate fire call). Not carried: deformation (this build has no SET_VEHICLE_DAMAGE or
// GET_VEHICLE_DEFORMATION_AT_POS; its part-damage natives need part hashes nobody has mapped), indicators and the horn
// (no getter), extras, neon and plate text (no setter in this build's table). Fix 6: so dents do not sync: the body health
// is a number only (what the repair rule and the HUD read), the engine's smoke and fire and broken glass are what a viewer
// sees of a crash. IN-GAME CHECK: every native below on a
// ViceHook copy (names and argument cells from the build's native table and rage.tools; none behaviour-checked by SixM).
constexpr uint64_t kBodyHealth = 0x81CC3E91BDEEC47Aull, kSetBodyHealth = 0x0D73985FAA33551Bull;
constexpr uint64_t kEngineHealth = 0xBC4DDF7E6F240053ull, kSetEngineHealth = 0x74B9AB107423A466ull;
constexpr uint64_t kTankHealth = 0x92AF6741E1A564CAull, kSetTankHealth = 0x1C4136B3954D6E71ull;
constexpr uint64_t kTyreBurst = 0x0522993D57192214ull;      // IS_VEHICLE_TYRE_BURST(Vehicle, wheel, BOOL onRim)
constexpr uint64_t kSetTyreBurst = 0x7EBEF0D1E7E88C8Dull;   // SET_VEHICLE_TYRE_BURST(Vehicle, wheel, BOOL onRim, float)
constexpr uint64_t kSetTyreFixed = 0xE96DF8FD94B93678ull;   // SET_VEHICLE_TYRE_FIXED(Vehicle, wheel)
constexpr uint64_t kWindowIntact = 0xC1FA4ED3F186EF59ull;   // IS_VEHICLE_WINDOW_INTACT(Vehicle, window)
constexpr uint64_t kSmashWindow = 0x6E20D1C36CF323AEull;    // SMASH_VEHICLE_WINDOW(Vehicle, window)
constexpr uint64_t kRollDownWindow = 0x295C2A6C00FD3840ull; // ROLL_DOWN_WINDOW(Vehicle, window)
constexpr uint64_t kRollUpWindow = 0xDA11EA31D6B94BA3ull;   // ROLL_UP_WINDOW(Vehicle, window)
constexpr uint64_t kRemoveWindow = 0xEA0D220E8BA0EA5Dull;   // REMOVE_VEHICLE_WINDOW(Vehicle, window): the glass off
constexpr uint64_t kDoorBroken = 0xFD52CBFD168644A9ull;     // _IS_VEHICLE_DOOR_BROKEN(Vehicle, door)
constexpr uint64_t kSetDoorBroken = 0x5E39287F699930DFull;  // SET_VEHICLE_DOOR_BROKEN(Vehicle, door, BOOL deleteDoor)
constexpr uint64_t kDoorOpen = 0xC3856EF8851E6EEBull;       // IS_VEHICLE_DOOR_FULLY_OPEN(Vehicle, door)
constexpr uint64_t kSetDoorOpen = 0x5B98DBEDAAF31C6Dull;    // SET_VEHICLE_DOOR_OPEN(Vehicle, door, BOOL loose, BOOL instantly)
constexpr uint64_t kSetDoorShut = 0xE02F15F695C3DB46ull;    // SET_VEHICLE_DOOR_SHUT(Vehicle, door, BOOL instantly)
constexpr uint64_t kEngineRunning = 0xD33613CFE552CF8Aull;  // GET_IS_VEHICLE_ENGINE_RUNNING(Vehicle)
constexpr uint64_t kSetEngineOn = 0x3465D18749B305EBull;    // SET_VEHICLE_ENGINE_ON(Vehicle, on, instantly, disableAutoStart)
constexpr uint64_t kHeadlights = 0x869C1F4818C690F1ull;     // _GET_HEADLIGHT_STATE(Vehicle) -> 0..7
constexpr uint64_t kSetHeadlights = 0x4F5D183C846CFE99ull;  // _SET_HEADLIGHT_STATE_OF_VEHICLE(Vehicle, state, mode, time)
constexpr uint64_t kHasRoof = 0x1D786AA96BCE2FAFull;        // DOES_VEHICLE_HAVE_ROOF(Vehicle)
constexpr uint64_t kRoofState = 0xB0FD0B996326BA85ull;      // GET_CONVERTIBLE_ROOF_STATE(Vehicle) (0: raised)
constexpr uint64_t kLowerRoof = 0x2B04D92D74EB602Dull, kRaiseRoof = 0x7B979FB614C5499Eull;  // (Vehicle, BOOL instantly)
constexpr uint64_t kDirt = 0x08DEC77710F86AAAull, kSetDirt = 0x116EA2F58A73CB9Full;
constexpr uint64_t kFixed = 0x562E51A9867EED7Dull;          // SET_VEHICLE_FIXED(Vehicle)
constexpr int tyreCount = 6, windowCount = 8, doorCount = 6;  // GTA's wheel 0..5, window 0..7, door 0..5 (4 hood, 5 trunk)
inline bool has(uint64_t native) {
    static std::map<uint64_t, bool> known;
    auto it = known.find(native);
    if (it == known.end()) it = known.emplace(native, nativeExists(native) != FALSE).first;
    return it->second;
}
inline bool isTrue(BOOL b) { return returned() && (uint32_t(b) & 0xFF); }
// 0.2.43 fix 4: a number getter's whole cell (sixm::larp::cellNumber): every health read 0 on this build as a float.
inline std::optional<uint64_t> rawCell(Vehicle v, uint64_t native) {
    if (!has(native)) return std::nullopt;
    const uint64_t raw = vh::invoke<uint64_t>(native, v);
    return returned() ? std::optional<uint64_t>(raw) : std::nullopt;
}
constexpr float kHealthLo = -4000.f, kHealthHi = 100000.f;  // above 1000: armoured models; vlook::health clamps
inline std::optional<float> readNumber(Vehicle v, uint64_t native, float lo, float hi, std::optional<float> zero = std::nullopt) {
    const auto raw = rawCell(v, native);
    return raw ? sixm::larp::cellNumber(*raw, lo, hi, zero) : std::nullopt;
}
// 0.2.43 fix 5: this build's health getters and setters take a fraction of full (1.0 a fresh car); the wire carries game units.
inline sixm::larp::HealthScale healthScale;
inline bool isHealth(uint64_t native) { return native == kBodyHealth || native == kEngineHealth || native == kTankHealth; }
inline std::optional<float> readHealthUnits(Vehicle v, uint64_t native) {
    const auto h = readNumber(v, native, kHealthLo, kHealthHi);
    return h ? std::optional<float>(healthScale.toUnits(*h)) : std::nullopt;
}
inline int64_t readHealth(Vehicle v, uint64_t native) {
    const auto h = readHealthUnits(v, native);
    return h ? int64_t(vlook::health(*h)) : -1;
}
// 0.2.43 fix 6: the setters take a float fraction (VISE 1.0.2.1; fix 4 probed an integer form, which left the passenger's
// copy at body 0.2 and engine 0). Only the driver's value is pushed, as a float, and read back settleMs later
// (sixm::larp::SetterCheck): the read in the same frame does not show the set yet.
struct NumberNative {
    const char *name;
    uint64_t get, set;
    float slack;  ///< in the wire's units (health: game units, dirt: level 0..15)
    sixm::larp::SetterCheck check{};
    Vehicle pendingCar{};  ///< the copy the pending push went on
};
inline NumberNative bodyNumber{"body", kBodyHealth, kSetBodyHealth, 15.f};
inline NumberNative engineNumber{"engine", kEngineHealth, kSetEngineHealth, 15.f};
inline NumberNative tankNumber{"tank", kTankHealth, kSetTankHealth, 15.f};
inline NumberNative dirtNumber{"dirt", kDirt, kSetDirt, 1.f};
/// The dirt level 0..15 (fix 6: the getter's fraction scaled; a clean car reads 0).
inline std::optional<float> readDirt(Vehicle v) {
    const auto d = readNumber(v, kDirt, 0.f, 15.f, 0.f);
    return d ? std::optional<float>(std::clamp(sixm::larp::dirtLevel(*d), 0.f, 15.f)) : std::nullopt;
}
/// What `n`'s getter reads on `v`, in the wire's units.
inline std::optional<float> readValue(Vehicle v, const NumberNative &n) {
    return n.get == kDirt ? readDirt(v) : readHealthUnits(v, n.get);
}
inline void logSetter(const NumberNative &n, const char *what, Vehicle v, const char *facts) {
    const auto raw = rawCell(v, n.get);
    char line[320];
    std::snprintf(line, sizeof line, "SixM vehicle condition_setter %s %s native=0x%016llX form=float_fraction %s raw_now=0x%016llX", n.name,
                  what, (unsigned long long)n.set, facts, raw ? (unsigned long long)*raw : ~0ull);
    logLine(line);
}
/// Puts the driver's `want` (wire units) on this copy: always the float fraction, never anything else.
inline void setNumber(Vehicle v, NumberNative &n, float want) {
    if (!has(n.set) || !std::isfinite(want)) return;
    const auto before = readValue(v, n);
    const float cell = n.get == kDirt ? sixm::larp::dirtCell(want) : healthScale.toCell(want);
    if (!std::isfinite(cell)) return;
    vh::invoke<void>(n.set, v, cell);
    n.pendingCar = v;
    if (!n.check.push(want, before, GetTickCount64())) return;
    char facts[160], b[24] = "?";
    if (before) std::snprintf(b, sizeof b, "%.0f", double(*before));
    std::snprintf(facts, sizeof facts, "pushed=%.4f want=%.0f before=%s", double(cell), double(want), b);
    char what[24];
    std::snprintf(what, sizeof what, "push=%u", n.check.pushes);
    logSetter(n, what, v, facts);
}
/// 0.2.43 fix 6: a push on `v` read back once settleMs have passed (called every look tick of the copy); its outcome logged
/// for the pushes setNumber logged, and the first one that took.
inline void settleNumbers(Vehicle v) {
    const uint64_t now = GetTickCount64();
    for (NumberNative *n : {&bodyNumber, &engineNumber, &tankNumber, &dirtNumber}) {
        if (!n->check.due(now) || !(n->pendingCar == v)) continue;
        const uint64_t after = now - n->check.at;
        const auto read = readValue(v, *n);
        const auto s = n->check.settle(read, n->slack);
        if (!s.log) continue;
        char facts[160], r[24] = "?";
        if (read) std::snprintf(r, sizeof r, "%.0f", double(*read));
        std::snprintf(facts, sizeof facts, "want=%.0f read=%s after_ms=%llu misses=%u", double(n->check.pushed), r, (unsigned long long)after,
                      n->check.misses);
        char what[32];
        std::snprintf(what, sizeof what, "%s push=%u", s.outcome == sixm::larp::SetterCheck::Outcome::took ? "took" : "missed", n->check.pushes);
        logSetter(*n, what, v, facts);
    }
}
/// A condition slot as this copy reads it (an item, -1: unknown).
inline int64_t readCondition(Vehicle v, uint32_t slot) {
    switch (slot) {
    case vlook::bodySlot: return readHealth(v, kBodyHealth);
    case vlook::engineSlot: return readHealth(v, kEngineHealth);
    case vlook::tankSlot: return readHealth(v, kTankHealth);
    case vlook::tyresSlot: {
        if (!has(kTyreBurst)) return -1;
        uint32_t bits = 0;
        for (int i = 0; i < tyreCount; ++i) {
            if (isTrue(vh::invoke<BOOL>(kTyreBurst, v, i, FALSE))) bits |= 1u << i;
            if (isTrue(vh::invoke<BOOL>(kTyreBurst, v, i, TRUE))) bits |= 1u << (8 + i);
        }
        return vlook::flags(bits);
    }
    case vlook::windowsSlot: {
        if (!has(kWindowIntact)) return -1;
        uint32_t bits = 0;
        for (int i = 0; i < windowCount; ++i) {
            const BOOL intact = vh::invoke<BOOL>(kWindowIntact, v, i);
            if (returned() && !(uint32_t(intact) & 0xFF)) bits |= 1u << i;
        }
        return vlook::flags(bits);
    }
    case vlook::doorsSlot: {
        if (!has(kDoorBroken)) return -1;
        uint32_t bits = 0;
        for (int d = 0; d < doorCount; ++d)
            if (isTrue(vh::invoke<BOOL>(kDoorBroken, v, d))) bits |= 1u << d;
        if (has(kDoorOpen))
            for (int d = 4; d < doorCount; ++d)  // the hood and the trunk: the side doors open and shut with every entry
                if (!(bits & (1u << d)) && isTrue(vh::invoke<BOOL>(kDoorOpen, v, d))) bits |= 1u << (8 + d);
        return vlook::flags(bits);
    }
    case vlook::engineOnSlot: {
        if (!has(kEngineRunning)) return -1;
        const BOOL on = vh::invoke<BOOL>(kEngineRunning, v);
        return returned() ? int64_t(vlook::flags((uint32_t(on) & 0xFF) ? 1 : 0)) : -1;
    }
    case vlook::lightsSlot: {
        if (!has(kHeadlights) || !has(kSetHeadlights)) return -1;
        const int state = vh::invoke<int>(kHeadlights, v);
        return returned() ? int64_t(vlook::flags(uint32_t(state) & 7)) : -1;
    }
    case vlook::roofSlot: {
        if (!has(kHasRoof) || !has(kRoofState)) return -1;
        if (!isTrue(vh::invoke<BOOL>(kHasRoof, v))) return -1;  // the game's scripts ask only cars with a roof
        const uint32_t state = vh::invoke<uint32_t>(kRoofState, v);
        return returned() ? int64_t(vlook::flags(state & 0xFF)) : -1;
    }
    case vlook::sirenOnSlot: {
        if (!has(kSirenOn) || !has(kSetSiren)) return -1;
        const BOOL on = vh::invoke<BOOL>(kSirenOn, v);
        return returned() ? int64_t(vlook::flags((uint32_t(on) & 0xFF) ? 1 : 0)) : -1;
    }
    case vlook::dirtSlot: {
        const auto dirt = readDirt(v);
        return dirt ? int64_t(vlook::flags(uint32_t(*dirt + .5f))) : -1;
    }
    default: return -1;
    }
}
/// Puts one condition slot on this copy (the read differed). `smash`: the windows smashed rather than rolled down
/// (sixm::larp::smashMask).
inline void setCondition(Vehicle v, uint32_t slot, uint32_t item, int64_t current, uint32_t smash = sixm::larp::windscreens) {
    const uint32_t want = vlook::flagsOf(item), had = current >= 0 ? vlook::flagsOf(uint32_t(current)) : 0;
    switch (slot) {
    case vlook::bodySlot: setNumber(v, bodyNumber, vlook::healthOf(item)); break;
    case vlook::engineSlot: setNumber(v, engineNumber, vlook::healthOf(item)); break;  // below 400 the game smokes it
    case vlook::tankSlot: setNumber(v, tankNumber, vlook::healthOf(item)); break;
    case vlook::tyresSlot:
        for (int i = 0; i < tyreCount; ++i) {
            const bool burst = want & (1u << i), rim = want & (1u << (8 + i));
            const bool wasBurst = had & (1u << i), wasRim = had & (1u << (8 + i));
            if ((burst || rim) && (burst != wasBurst || rim != wasRim) && has(kSetTyreBurst))
                vh::invoke<void>(kSetTyreBurst, v, i, rim ? TRUE : FALSE, 1000.f);
            else if (!burst && !rim && (wasBurst || wasRim) && has(kSetTyreFixed))
                vh::invoke<void>(kSetTyreFixed, v, i);
        }
        break;
    case vlook::windowsSlot:
        // 0.2.43 fix 4: IS_VEHICLE_WINDOW_INTACT is false for a window rolled down as well as a broken one, so a window that
        // goes without damage is rolled down (no glass). Fix 6: a windscreen never rolls (the live test's crash broke window
        // 6 and rolling it did nothing), and a side window that went in a crash is smashed (sixm::larp::windowStep).
        for (int i = 0; i < windowCount; ++i) {
            using W = sixm::larp::WindowStep;
            switch (sixm::larp::windowStep(i, want & (1u << i), had & (1u << i), smash & (1u << i))) {
            case W::smash:
                if (has(kSmashWindow)) vh::invoke<void>(kSmashWindow, v, i);
                else if (has(kRemoveWindow)) vh::invoke<void>(kRemoveWindow, v, i);
                break;
            case W::rollDown:
                if (has(kRollDownWindow)) vh::invoke<void>(kRollDownWindow, v, i);
                else if (has(kSmashWindow)) vh::invoke<void>(kSmashWindow, v, i);
                break;
            case W::rollUp:
                if (has(kRollUpWindow)) vh::invoke<void>(kRollUpWindow, v, i);
                break;
            case W::none: break;
            }
        }
        break;
    case vlook::doorsSlot:
        for (int d = 0; d < doorCount; ++d) {
            if ((want & (1u << d)) && !(had & (1u << d))) { if (has(kSetDoorBroken)) vh::invoke<void>(kSetDoorBroken, v, d, TRUE); continue; }
            if (d < 4 || (want & (1u << d))) continue;
            const bool open = want & (1u << (8 + d)), wasOpen = had & (1u << (8 + d));
            if (open && !wasOpen && has(kSetDoorOpen)) vh::invoke<void>(kSetDoorOpen, v, d, FALSE, FALSE);
            else if (!open && wasOpen && has(kSetDoorShut)) vh::invoke<void>(kSetDoorShut, v, d, FALSE);
        }
        break;
    case vlook::engineOnSlot: if (has(kSetEngineOn)) vh::invoke<void>(kSetEngineOn, v, want ? TRUE : FALSE, TRUE, FALSE); break;
    case vlook::lightsSlot: if (has(kSetHeadlights)) vh::invoke<void>(kSetHeadlights, v, int(want & 7), 0, 0); break;
    case vlook::roofSlot:  // 0 is raised (the game's scripts compare 0); any other state a lowered or moving roof
        if (current < 0) break;
        if (!want && has(kRaiseRoof)) vh::invoke<void>(kRaiseRoof, v, FALSE);
        else if (want && !had && has(kLowerRoof)) vh::invoke<void>(kLowerRoof, v, FALSE);
        break;
    case vlook::dirtSlot: setNumber(v, dirtNumber, float(want)); break;
    case vlook::sirenOnSlot: if (has(kSetSiren)) vh::invoke<void>(kSetSiren, v, want ? TRUE : FALSE); break;
    default: break;  // the radio track and its start: RadioFollow (vehicle_host.inl), on time
    }
}
/// What the copy reads for the slots needsRepair looks at.
inline sixm::larp::CarCondition conditionOf(const vlook::Look &look) {
    sixm::larp::CarCondition c{};
    if (const auto b = look.itemIn(vlook::bodySlot); b && !sixm::larp::unreadHealth(vlook::bodySlot, b)) c.body = vlook::healthOf(b);
    c.tyres = vlook::flagsOf(look.itemIn(vlook::tyresSlot));
    c.windows = vlook::flagsOf(look.itemIn(vlook::windowsSlot));
    c.doors = vlook::flagsOf(look.itemIn(vlook::doorsSlot));
    return c;
}
/// The condition slots in the order the driver's game reads them (the order the look keeps): the body first (a repair),
/// the radio's track last (read apart, readRadioTrack).
inline constexpr uint32_t conditionSlots[] = {vlook::bodySlot, vlook::tyresSlot, vlook::windowsSlot, vlook::doorsSlot, vlook::engineSlot,
                                              vlook::tankSlot, vlook::engineOnSlot, vlook::lightsSlot, vlook::roofSlot, vlook::dirtSlot,
                                              vlook::sirenOnSlot};
// Every slot a driver's read can carry fits one look: paint and parts, the station, the condition, the track and its start,
// and the siren slot a server may add.
static_assert(std::size(vlook::lookSlots) + 1 + std::size(conditionSlots) + 2 + 1 <= vlook::maxSlots);
// ---- the radio's track (0.2.43 fix 3: the same station on both screens, but not the same song) ---------------------------
// VISE explosions-radio-weapons 1.0.2.1 2.2 and rage.tools: per station hash, the current track's sound hash and the
// seconds into it; a track forced onto a station and a skip to a time in the current track. Stations play as one
// timeline per game (as in GTA V, where GTA Online's host keeps them in step); SixM keeps the passenger's in step with the
// driver's. IN-GAME CHECK: all four on this build (they take a JOAAT32 station hash).
constexpr uint64_t kTrackName = 0x82C12348BE8EF532ull;      // GET_CURRENT_TRACK_SOUND_NAME(station) -> u32
constexpr uint64_t kTrackTime = 0x9F04FC8DDB7DC4CAull;      // _GET_CURRENT_TRACK_TIME(station) -> f32 seconds
constexpr uint64_t kTrackDuration = 0xBD161DCEA2827A85ull;  // _GET_CURRENT_TRACK_DURATION(station) -> f32 seconds
constexpr uint64_t kForceTrack = 0x998A94AA11CD5714ull;     // _FORCE_RADIO_STATION_TRACK(station, track)
constexpr uint64_t kFreezeStation = 0xEC7A2C2F79854901ull, kResumeStation = 0xC84DC8F4AF232CC2ull;
constexpr uint64_t kAdvanceStation = 0x26B0B99597630CA0ull;
inline bool queueTrack(uint32_t station, uint32_t track) {
    if (!has(kFreezeStation) || !has(kResumeStation) || !has(kForceTrack)) return false;
    vh::invoke<void>(kFreezeStation, station);
    const bool frozen = returned();
    if (frozen) vh::invoke<void>(kForceTrack, station, track);
    const bool queued = frozen && returned();
    // Always pair the operations on this same script tick, including failure.
    vh::invoke<void>(kResumeStation, station);
    return returned() && queued;
}
constexpr uint64_t kSkipToTime = 0xB5F36A8274590B89ull;     // _SKIP_RADIO_CURRENT_TRACK_TO_TIME(station, seconds) -> BOOL
inline bool trackAvailable() { return has(kTrackName) && has(kTrackTime); }
inline bool trackSettable() { return has(kForceTrack) && has(kSkipToTime) && has(kTrackName) && has(kTrackTime); }
struct TrackNow { uint32_t track{}; float time{-1}, duration{}; };
inline TrackNow trackOf(uint32_t station) {
    TrackNow t{};
    if (!trackAvailable() || !station || station == vlook::radioOff) return t;
    t.track = vh::invoke<uint32_t>(kTrackName, uint64_t(station));
    if (!returned()) return {};
    t.time = vh::invoke<float>(kTrackTime, uint64_t(station));
    if (!returned() || !std::isfinite(t.time)) return {};
    if (has(kTrackDuration)) {
        t.duration = vh::invoke<float>(kTrackDuration, uint64_t(station));
        if (!returned() || !std::isfinite(t.duration)) t.duration = 0;
    }
    return t;
}
// ---- the factory preset (0.2.43 car colour fix, vehicle_look_apply.hpp) --------------------------------------------------
// A car red on its driver's screen and silver on another player's with every slot held: each copy is built from the factory
// preset the game picked for it at random, which no native reads back. SixM now puts one preset on every copy (the look's,
// or the one its paint picks) and remembers it per copy, so the driver's reports name it. Natives (VISE 1.0.2.1
// vehicle-paints-cosmetics 2.5; Kerosene vehpresets.cpp, in game: police versions and tracker-free presets on spawned
// cars): the possible presets are the copy's kit's, as a script array whose pointer lands in the first result cell
// (Kerosene; the same managed array GET_PED_NEARBY_VEHICLES gives, vehicle_host.inl).
constexpr uint64_t kPossiblePresets = 0xC16C62D9131B10A7ull;  // _GET_POSSIBLE_PRESETS_FOR_VEHICLE(Vehicle, out*)
constexpr uint64_t kApplyPreset = 0x6641A3E95C5A9BCFull;      // _APPLY_VEHICLE_PRESET_BY_HASH(Vehicle, u32 preset)
constexpr uint64_t kPresetForKey = 0x68495DFA15517D68ull;     // _IS_VEHICLE_PRESET_ITEM_FOR_KEY(u32 preset, u32 key) -> BOOL
constexpr uint64_t kPaintRgb = 0xCC9674C536710C5Cull;         // _GET_PURCHASABLE_PAINT_RGB(u32 item, i32* r, i32* g, i32* b) -> BOOL
constexpr uint32_t kKeyPolice = 0x79FBB0C5u, kKeyTaxi = 0xC703DB5Fu;  // joaat "police", "taxi": preset tags (Kerosene)
constexpr uint32_t kTrackerItems[] = {0x8BC8BE8Du, 0x3A402C7Eu, 0xBCD8A25Fu, 0x2147F71Cu, 0x6CFDDD3Eu};  // ViceHook's list
inline bool presetsAvailable() {
    static const bool ok = nativeExists(kPossiblePresets) != FALSE && nativeExists(kApplyPreset) != FALSE;
    return ok;
}
/// A copy's preset memory: the preset SixM put on it (0: the game's own pick) and its possible presets, read once.
struct CopyPreset {
    Vehicle car{};
    uint32_t preset{};
    bool choicesRead{};
    std::vector<uint32_t> choices;
    std::map<uint32_t, bool> plain;  ///< presetPlain answers
    uint64_t usedAt{};
};
inline std::vector<CopyPreset> copyPresets;
inline unsigned presetListLogs{}, presetPutLogs{};  ///< each capped: traffic must not use up the player cars' lines
inline CopyPreset &copyPreset(Vehicle v) {
    const uint64_t now = GetTickCount64();
    for (auto &c : copyPresets)
        if (c.car == v) {
            c.usedAt = now;
            return c;
        }
    if (copyPresets.size() >= 256) {  // a copy long gone (handles are not reused soon): the least recently used goes
        auto oldest = std::min_element(copyPresets.begin(), copyPresets.end(), [](const auto &a, const auto &b) { return a.usedAt < b.usedAt; });
        copyPresets.erase(oldest);
    }
    copyPresets.push_back({v});
    copyPresets.back().usedAt = now;
    return copyPresets.back();
}
inline uint64_t modelOf(Vehicle v) {
    const uint64_t m = vh::invoke<uint64_t>(0x6DEF2C9A2589560Cull, v);  // GET_ENTITY_MODEL
    return returned() ? m : 0;
}
/// Game memory a native handed out (its result array), copied under SEH: a bad pointer is a failed read, never a crash.
inline bool copyOut(uint64_t from, void *to, size_t n) noexcept {
    if (from < 0x10000 || from + n < from) return false;
#if defined(_MSC_VER)
    __try { std::memcpy(to, reinterpret_cast<const void *>(from), n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
#else
    MEMORY_BASIC_INFORMATION mi{};
    for (uint64_t q = from & ~0xFFFull; q < from + n; q += 0x1000)
        if (!VirtualQuery(reinterpret_cast<void *>(q), &mi, sizeof(mi)) || mi.State != MEM_COMMIT || (mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
            return false;
    std::memcpy(to, reinterpret_cast<const void *>(from), n);
    return true;
#endif
}
/// The copy's possible presets, read once per copy; logged once (with why there are none).
inline const std::vector<uint32_t> &presetChoices(Vehicle v) {
    auto &c = copyPreset(v);
    if (c.choicesRead) return c.choices;
    c.choicesRead = true;
    const char *why = "ok";
    uint8_t head[sixm::larp::presetArrayHead]{};
    if (!presetsAvailable()) {
        why = "no_native";
    } else {
        alignas(16) uint64_t buf[8] = {};
        vh::invoke<void>(kPossiblePresets, v, reinterpret_cast<Any>(buf));
        if (!returned()) {
            why = "call_failed";
        } else if (!copyOut(buf[0], head, sizeof head)) {
            why = "no_array";
        } else if (const size_t n = sixm::larp::presetArrayCount(head); !n) {
            why = "bad_count";
        } else {
            uint32_t hashes[sixm::larp::maxPresets]{};
            if (!copyOut(buf[0] + sixm::larp::presetArrayHead, hashes, n * 4)) why = "no_items";
            else for (size_t i = 0; i < n; ++i) if (hashes[i]) c.choices.push_back(hashes[i]);
        }
    }
    if (presetListLogs < 160) {
        ++presetListLogs;
        uint32_t w[3]{};
        std::memcpy(w, head + 0x08, sizeof w);
        std::string list;
        for (size_t i = 0; i < c.choices.size() && i < 24; ++i) {
            char h[12];
            std::snprintf(h, sizeof h, "%s%08X", i ? "," : "", c.choices[i]);
            list += h;
        }
        char line[400];
        std::snprintf(line, sizeof line, "SixM vehicle look_presets car=%016llX:%016llX model=0x%016llX result=%s count=%zu head=%u/%u/%u presets=%s",
                      (unsigned long long)v.a, (unsigned long long)v.b, (unsigned long long)modelOf(v), why, c.choices.size(), w[0], w[1], w[2],
                      list.empty() ? "-" : list.c_str());
        logLine(line);
    }
    return c.choices;
}
/// Not a police or taxi preset (a look that names no preset never turns a plain car into one).
inline bool presetPlain(Vehicle v, uint32_t preset) {
    auto &c = copyPreset(v);
    if (auto it = c.plain.find(preset); it != c.plain.end()) return it->second;
    bool plain = true;
    if (has(kPresetForKey))
        for (const uint32_t key : {kKeyPolice, kKeyTaxi}) {
            const BOOL tagged = vh::invoke<BOOL>(kPresetForKey, uint64_t(preset), uint64_t(key));
            if (returned() && (uint32_t(tagged) & 0xFF)) plain = false;
        }
    return c.plain[preset] = plain;
}
/// Puts `preset` on the copy (its parts swap over the next frames) and remembers it.
inline bool applyPreset(Vehicle v, uint32_t preset) {
    if (!presetsAvailable() || !preset) return false;
    auto &c = copyPreset(v);
    const uint32_t before = c.preset;
    vh::invoke<void>(kApplyPreset, v, uint64_t(preset));
    if (!returned()) return false;
    c.preset = preset;
    if (presetPutLogs < 160) {
        ++presetPutLogs;
        char line[200];
        std::snprintf(line, sizeof line, "SixM vehicle look_preset_put car=%016llX:%016llX model=0x%016llX preset=0x%08X before=0x%08X of=%zu",
                      (unsigned long long)v.a, (unsigned long long)v.b, (unsigned long long)modelOf(v), preset, before, c.choices.size());
        logLine(line);
    }
    return true;
}
/// The tracker a preset may bring (584 of the game's presets fit one) off again, as ViceHook does on every SixM car.
inline void dropTracker(Vehicle v) {
    const uint32_t r = vh::invoke<uint32_t>(kGetModItem, v, uint64_t(vlook::trackerSlot));
    if (!returned() || !r || r == vlook::trackerSlot) return;
    for (const uint32_t item : kTrackerItems) vh::invoke<void>(kRemoveModItem, v, uint64_t(item));
    vh::invoke<void>(kRemoveModItem, v, uint64_t(r));
}
/// A paint item's colour as the game's paint catalog gives it (0xRRGGBB), for the evidence lines; cached per item.
inline std::optional<uint32_t> paintRgb(uint32_t item) {
    static std::map<uint32_t, std::optional<uint32_t>> known;
    if (!item || !has(kPaintRgb)) return std::nullopt;
    if (auto it = known.find(item); it != known.end()) return it->second;
    alignas(16) int64_t c[3] = {-1, -1, -1};
    const BOOL ok = vh::invoke<BOOL>(kPaintRgb, uint64_t(item), reinterpret_cast<Any>(&c[0]), reinterpret_cast<Any>(&c[1]),
                                     reinterpret_cast<Any>(&c[2]));
    std::optional<uint32_t> rgb;
    const auto part = [](int64_t x) { return uint32_t(std::clamp(int32_t(uint32_t(x)), 0, 255)); };
    if (returned() && (uint32_t(ok) & 0xFF)) rgb = part(c[0]) << 16 | part(c[1]) << 8 | part(c[2]);
    if (known.size() < 4096) known[item] = rgb;
    return rgb;
}
/// " rgb=FDB508CB:#RRGGBB,96853611:#RRGGBB,5A3D8325:?": the three paint slots of a look as colours ("-": empty slot).
inline std::string rgbText(const vlook::Look &look) {
    std::string out = " rgb=";
    bool first = true;
    for (const uint32_t slot : {0xFDB508CBu, 0x96853611u, 0x5A3D8325u}) {
        const uint32_t item = look.itemIn(slot);
        const auto rgb = paintRgb(item);
        char part[32];
        if (!item) std::snprintf(part, sizeof part, "%s%08X:-", first ? "" : ",", slot);
        else if (rgb) std::snprintf(part, sizeof part, "%s%08X:#%06X", first ? "" : ",", slot, *rgb);
        else std::snprintf(part, sizeof part, "%s%08X:?", first ? "" : ",", slot);
        out += part;
        first = false;
    }
    return out;
}
/// The item in `slot` (-1: the game does not know the slot on this car, or the call failed).
inline int64_t readSlot(Vehicle v, uint32_t slot) {
    if (slot == vlook::radioSlot) return readRadio(v, false);
    if (vlook::conditionSlot(slot)) return readCondition(v, slot);
    if (slot == vlook::sirenSlot) {
        const BOOL on = vh::invoke<BOOL>(kSirenOn, v);
        return returned() ? int64_t((uint32_t(on) & 0xFF) ? 1 : 0) : -1;
    }
    const uint32_t r = vh::invoke<uint32_t>(kGetModItem, v, uint64_t(slot));
    if (!returned()) return -1;
    return r == slot ? -1 : int64_t(r);  // the slot's own hash back: unknown
}
// ---- the condition in the log (0.2.43 fix 4: the live test could not tell what the driver read or the viewer set) --------
inline const char *conditionName(uint32_t slot) {
    switch (slot) {
    case vlook::bodySlot: return "body";
    case vlook::tyresSlot: return "tyres";
    case vlook::windowsSlot: return "windows";
    case vlook::doorsSlot: return "doors";
    case vlook::engineSlot: return "engine";
    case vlook::tankSlot: return "tank";
    case vlook::engineOnSlot: return "engine_on";
    case vlook::lightsSlot: return "lights";
    case vlook::roofSlot: return "roof";
    case vlook::dirtSlot: return "dirt";
    case vlook::sirenOnSlot: return "siren";
    default: return "slot";
    }
}
/// " name=value" (a health as a number, flags in hex, "?" unknown), `back` >= -1: " name=want>back" (set, then read back).
inline void describeCondition(std::string &out, uint32_t slot, int64_t item, int64_t back = -2) {
    auto value = [slot](int64_t i, char *b, size_t n) {
        if (i < 0) std::snprintf(b, n, "?");
        else if (slot == vlook::bodySlot || slot == vlook::engineSlot || slot == vlook::tankSlot)
            std::snprintf(b, n, "%.0f", vlook::healthOf(uint32_t(i)));
        else std::snprintf(b, n, "0x%X", unsigned(vlook::flagsOf(uint32_t(i))));
    };
    char a[24], b[24];
    value(item, a, sizeof a);
    out += ' ';
    out += conditionName(slot);
    out += '=';
    out += a;
    if (back < -1) return;
    value(back, b, sizeof b);
    out += '>';
    out += b;
}
/// The condition part of a look (no radio track: its start moves on every read), for the driver's evidence line.
inline std::string conditionText(const vlook::Look &look) {
    std::string out;
    for (const uint32_t slot : conditionSlots) {
        const uint32_t item = look.itemIn(slot);
        describeCondition(out, slot, item ? int64_t(item) : -1);
    }
    return out;
}
struct Game {
    Vehicle v;
    sixm::larp::CopyCondition *memory = nullptr;  ///< this copy's repair memory (null: never repaired, traffic)
    std::string *applied = nullptr;  ///< 0.2.43 fix 4: what setState and beginStates did, for the log (null: not logged)
    int64_t read(uint32_t slot) { return readSlot(v, slot); }
    // 0.2.43 car colour fix: the factory preset (LookApplier::presetGame).
    uint32_t presetOn() { return copyPreset(v).preset; }
    std::vector<uint32_t> presetChoices() { return vehiclelook::presetChoices(v); }
    bool presetPlain(uint32_t preset) { return vehiclelook::presetPlain(v, preset); }
    bool presetKnown(uint32_t preset) { return sixm::larp::presetOfModel(modelOf(v), preset); }
    bool applyPreset(uint32_t preset) { return vehiclelook::applyPreset(v, preset); }
    void dropTracker() { vehiclelook::dropTracker(v); }
    /// 0.2.43 fix 3: before the condition goes on, a copy of a car its driver repaired is repaired first (needsRepair).
    void beginStates(const vlook::Look &look) {
        if (!memory || !look.itemIn(vlook::bodySlot)) return;
        const auto target = conditionOf(look);
        const bool hadBefore = memory->known;
        const sixm::larp::CarCondition before = memory->last;
        memory->smash = sixm::larp::smashMask(memory->smash, target, hadBefore ? &before : nullptr);  // fix 6
        memory->last = target;
        memory->known = true;
        const uint64_t now = GetTickCount64();
        if (!has(kFixed) || (memory->repairedAt && now - memory->repairedAt < sixm::larp::repairEveryMs)) return;
        vlook::Look copy{};
        for (const uint32_t slot : {vlook::bodySlot, vlook::tyresSlot, vlook::windowsSlot, vlook::doorsSlot}) {
            const int64_t item = readCondition(v, slot);
            if (item > 0) vlook::add(copy, slot, uint32_t(item));
        }
        if (!sixm::larp::needsRepair(target, conditionOf(copy), hadBefore ? &before : nullptr)) return;
        vh::invoke<void>(kFixed, v);
        memory->repairedAt = now ? now : 1;
        if (applied) *applied += " fixed=1";
    }
    void remove(uint32_t item) { vh::invoke<void>(kRemoveModItem, v, uint64_t(item)); }
    // IN-GAME CHECK: SixM pushes vehicle, item, 0, 0 (as sixm_menu.cpp does); Kerosene/VISE call it with (vehicle,
    // item, false). The 0.4 s check below shows whether the item went on.
    void fit(uint32_t item) { vh::invoke<void>(kAddModItem, v, uint64_t(item), uint64_t(0), uint64_t(0)); }
    void setState(uint32_t slot, uint32_t item) {
        if (slot == vlook::radioTrackSlot || slot == vlook::radioStartSlot) return;  // RadioFollow (vehicle_host.inl), on time
        if (vlook::conditionSlot(slot)) {
            setCondition(v, slot, item, readCondition(v, slot), memory ? memory->smash : sixm::larp::windscreens);
            if (applied) describeCondition(*applied, slot, item, readCondition(v, slot));  // read back: did it take?
            return;
        }
        if (slot == vlook::radioSlot) tuneRadio(v, item);
        else if (slot == vlook::sirenSlot && nativeExists(kSetSiren)) vh::invoke<void>(kSetSiren, v, item ? TRUE : FALSE);
    }
};
/// The car's look over vlook::lookSlots; `unknown`: slots the game could not read. `radio` (the car the local player
/// drives): its radio station too (vlook::radioSlot), so passengers and viewers hear the driver's station, and (0.2.43
/// fix 3) its condition and the radio's track (conditionSlots, vlook::radioTrackSlot / radioStartSlot).
/// 0.2.43 car colour fix: the look names the factory preset SixM put on this copy (none read back from the game: a copy
/// SixM never put one on reads without, and the look's paint then picks one, vehicle_look_apply.hpp).
inline vlook::Look read(Vehicle v, unsigned &unknown, bool radio = false) {
    vlook::Look look{};
    look.preset = copyPreset(v).preset;
    unknown = 0;
    for (const uint32_t slot : vlook::lookSlots) {
        const int64_t item = readSlot(v, slot);
        if (item < 0) { ++unknown; continue; }
        vlook::add(look, slot, uint32_t(item));
    }
    if (radio) {
        const int64_t station = readRadio(v, true);
        if (station > 0) vlook::add(look, vlook::radioSlot, uint32_t(station));
        // 0.2.43 fix 3: the car's condition, then the radio's track and when it started (this game's GetTickCount64).
        for (const uint32_t slot : conditionSlots)
            if (const int64_t item = readCondition(v, slot); item > 0) vlook::add(look, slot, uint32_t(item));
        if (station > 0 && uint32_t(station) != vlook::radioOff)
            if (const auto t = trackOf(uint32_t(station)); t.track && t.time >= 0.f) {
                uint32_t start = uint32_t(GetTickCount64() - uint64_t(double(t.time) * 1000.0));
                vlook::add(look, vlook::radioTrackSlot, t.track);
                vlook::add(look, vlook::radioStartSlot, start ? start : 1);
            }
    }
    return look;
}
/// The evidence line: "SixM vehicle look <what> ... slots=N unknown=U look=<canonical text> rgb=<paint slots' colours>".
/// 0.2.43 car colour fix: the look starts with the factory preset ("PPPPPPPP;") once SixM put one on the copy, and the rgb
/// part gives the colours the game's paint catalog has for the three paint items (the owner's and the viewer's lines for
/// the same car should agree on both).
inline void log(const char *what, const char *facts, const vlook::Look &look, unsigned unknown) {
    std::string line = "SixM vehicle ";
    line += what;
    line += ' ';
    line += facts;
    char counts[64];
    std::snprintf(counts, sizeof counts, " slots=%u unknown=%u look=", look.count, unknown);
    line += counts;
    line += look.empty() ? std::string("-") : vlook::format(look);
    line += rgbText(look);
    logLine(line.c_str());
}
} // namespace vehiclelook
