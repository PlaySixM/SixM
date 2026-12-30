#pragma once
// The F8 menu's side of adapters/larp/menu_mailbox.hpp, in the game process (SixMMenu.asi). No game calls and no
// Kerosene types: the menu code (sixm_menu.cpp) asks this for what to say and draws it itself. C++17.
#include <windows.h>
#include "../larp/menu_mailbox.hpp"
#include "../larp/menu_heroes.hpp"
#include "../larp/menu_missions.hpp"
#include "../larp/menu_pages.hpp"
#include "../larp/quit_plan.hpp"
#include "../larp/menu_races.hpp"
#include "../larp/map_filter.hpp"
#include "../larp/creator_catalogue.hpp"
#include "../larp/creator_outfits.hpp"
#include "../larp/creator_records.hpp"
#include "../larp/observation_channel.hpp"
#include "../../shared/key_bindings.hpp"
#include "../../shared/presentation_record.hpp"
#include "../../shared/voice_settings.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

namespace sixm::menu {

/// Vehicle actions that every player sees: written to the network client's request record, answered by the server.
class RequestPoster {
    DWORD pid_;
    std::uint64_t nextSerial_, awaiting_{}, awaitingSince_{}, nextPoll_{}, checkedAt_{};
    larp::MenuResult seen_{};
    bool online_{}, leaving_{};
    std::uint64_t goneSince_{};

    bool readResult(larp::MenuResult &out) const {
        larp::RecordChannel<larp::MenuResult> channel;  // the client owns it; opened for this read only
        return channel.open(pid_, false) && channel.transfer(out, false) && out.version == 1 && out.pid == pid_;
    }

public:
    enum class Post { posted, offline, busy, invalid };
    struct Answer {
        bool ok{};          ///< the server did it
        std::string text;   ///< what to tell the player
        bool left{};        ///< Leave Server, and the client is gone: that is the answer
    };
    static constexpr std::uint64_t answerTimeoutMs = 8000;

    /// pid: the game process (GetCurrentProcessId()). firstSerial: anything not used before in this game run, such as
    /// GetTickCount64() at start, so a hot-reloaded menu never repeats a serial the client already took.
    RequestPoster(DWORD pid, std::uint64_t firstSerial) : pid_(pid), nextSerial_(firstSerial ? firstSerial : 1) {}

    /// True while a network client relays requests for a live admission (read at most once a second).
    bool online(std::uint64_t now) {
        if (checkedAt_ && now - checkedAt_ < 1000 && now >= checkedAt_) return online_;
        checkedAt_ = now;
        larp::MenuResult r{};
        online_ = readResult(r) && r.connection && larp::menuFresh(r.stamp, now);
        return online_;
    }
    bool waiting() const { return awaiting_ != 0; }

    /// look: registerVehicle's paint and part slots (written for the client before the request; none: the model only).
    /// fat, muscle: creatorSet's body shape (fat larp::menuShapeNone: the saved one stays). outfit: creatorSet's outfit,
    /// one of the person's own (0: the saved one stays). detail: creatorSet's body type, parts and face (none: the saved
    /// one stays).
    Post post(larp::MenuAction action, const char *model, std::uint64_t now, const larp::MenuVehicleLook *look = nullptr,
              std::int16_t fat = larp::menuShapeNone, std::int16_t muscle = 0, std::uint32_t outfit = 0,
              const look::ShapeDetail *detail = nullptr, const look::Pieces *pieces = nullptr) {
        if (!larp::menuActionMethod(action) && !larp::menuActionLocal(action)) return Post::invalid;
        const bool named = action == larp::MenuAction::spawnVehicle || action == larp::MenuAction::moveHome ||
                           action == larp::MenuAction::creatorSet || action == larp::MenuAction::emote ||
                           action == larp::MenuAction::missionStart || action == larp::MenuAction::blockedFeature ||
                           action == larp::MenuAction::raceJoin || action == larp::MenuAction::raceRoute ||
                           action == larp::MenuAction::openPage || action == larp::MenuAction::heroChoose;
        // The player actions name another player by session (digits only).
        const bool player = action == larp::MenuAction::playerWaypoint || action == larp::MenuAction::playerTeleport ||
                            action == larp::MenuAction::playerSpectate || action == larp::MenuAction::blockPlayer ||
                            action == larp::MenuAction::unblockPlayer;
        if (named && !larp::menuModelValid(model)) return Post::invalid;
        if (player && !larp::menuSessionValid(model)) return Post::invalid;
        if (awaiting_ && now - awaitingSince_ < answerTimeoutMs) return Post::busy;
        larp::MenuResult r{};
        if (!readResult(r) || !r.connection || !larp::menuFresh(r.stamp, now)) {
            online_ = false;
            checkedAt_ = now;
            return Post::offline;
        }
        larp::MenuRequest req{};
        req.pid = pid_;
        req.connection = r.connection;
        req.serial = nextSerial_++;
        req.stamp = now;
        req.action = action;
        if (named || player) larp::menuCopyText(req.model, sizeof(req.model), model);
        if (action == larp::MenuAction::creatorSet) {
            req.fat = fat, req.muscle = muscle, req.outfit = outfit;
            if (detail) req.hasDetail = 1, req.detail = *detail;
            if (pieces) req.hasPieces = 1, req.pieces = *pieces;
        }
        if (action == larp::MenuAction::registerVehicle) {
            larp::MenuVehicleLook l = look ? *look : larp::MenuVehicleLook{};
            l.version = 1;
            l.pid = pid_;
            l.serial = req.serial;
            if (l.count > l.slots.size()) l.count = std::uint32_t(l.slots.size());
            larp::RecordChannel<larp::MenuVehicleLook> looks;  // the client owns it; opened for this write only
            if (!looks.open(pid_, false) || !looks.transfer(l, true)) return Post::offline;
        }
        larp::RecordChannel<larp::MenuRequest> channel;
        if (!channel.open(pid_, false) || !channel.transfer(req, true)) return Post::offline;
        awaiting_ = req.serial;
        leaving_ = action == larp::MenuAction::leaveServer;
        goneSince_ = 0;
        awaitingSince_ = now;
        nextPoll_ = 0;
        return Post::posted;
    }

    /// The answer to the request posted last, once (every 100 ms while one is awaited); false while there is none.
    bool poll(std::uint64_t now, Answer &out) {
        if (!awaiting_ || now < nextPoll_) return false;
        nextPoll_ = now + 100;
        larp::MenuResult r{};
        const bool there = readResult(r);
        out.left = false;
        // A client that leaves often ends before its answer is read. Asked to leave and gone: it left.
        if (!leaving_ || (there && larp::menuFresh(r.stamp, now))) goneSince_ = 0;
        else if (!goneSince_) goneSince_ = now;
        else if (now - goneSince_ >= 300) {
            awaiting_ = 0;
            out.ok = out.left = true;
            out.text = "You left the server";
            return true;
        }
        if (there && r.serial == awaiting_ && r.state >= 2) {
            awaiting_ = 0;
            out.ok = r.state == 2;
            r.text[sizeof(r.text) - 1] = '\0';
            out.text = r.text;
            return true;
        }
        if (now - awaitingSince_ >= answerTimeoutMs) {
            awaiting_ = 0;
            out.ok = false;
            out.text = "No answer from the SixM client: are you still connected?";
            return true;
        }
        return false;
    }
};

/// The game module's vehicle create reports (VehicleCreateReport), read at most every 250 ms; each report once.
class CreateReports {
    DWORD pid_;
    std::uint64_t seen_{}, nextRead_{};

public:
    explicit CreateReports(DWORD pid) : pid_(pid) {}
    bool next(std::uint64_t now, larp::VehicleCreateReport &out) {
        if (now < nextRead_) return false;
        nextRead_ = now + 250;
        larp::RecordChannel<larp::VehicleCreateReport> channel;  // the game module owns it; opened for this read only
        if (!channel.open(pid_, false) || !channel.transfer(out, false) || !out.serial || out.serial == seen_) return false;
        seen_ = out.serial;
        // A report from before this menu (re)loaded is history, not news.
        if (out.stamp > now || now - out.stamp > 10000) return false;
        out.reason[sizeof(out.reason) - 1] = '\0';
        return true;
    }
};

/// Vehicle Spawner: whether the fallback may bring this vehicle back (2026-12-16): a land vehicle only. Never an
/// aircraft (the player may have just died in it, and it would come back in front of them on the ground) or a boat.
/// category: the catalogue's menu category (vehicle_catalogue.inc), model: its id. The Military category mixes both:
/// its only aircraft is the Lazer (the menu-catalogue test fails when another Military model appears).
inline bool groundVehicle(const char *category, const char *model) {
    if (!category || !model) return false;
    for (const char *notGround : {"Helicopters", "Planes", "Boats"})
        if (std::strcmp(category, notGround) == 0) return false;
    return std::strcmp(model, "lazer") != 0;
}

/// Vehicle Spawner: which car to bring back when the game cannot create the one the player asked for: the last land
/// vehicle that the game created for the player, or none. Pure logic.
class SpawnFallback {
    std::string asked_, good_;
    std::uint64_t askedKey_{}, goodKey_{};

public:
    /// The player asked the server for `model` (catalogue id, key `key`).
    void asked(const std::string &model, std::uint64_t key) { asked_ = model; askedKey_ = key; }
    /// The game created a car of model `key` for the player; `model` is its catalogue id ("" if not on the list),
    /// `ground` whether it may come back (groundVehicle). An aircraft or a boat that worked is never brought back, and
    /// the land vehicle that worked before it still is.
    void created(std::uint64_t key, const std::string &model, bool ground) {
        if (key == askedKey_) { asked_.clear(); askedKey_ = 0; }
        if (!model.empty() && ground) { good_ = model; goodKey_ = key; }
    }
    /// The game could not create a car of model `key`. Returns the catalogue id to ask for instead, or "" when there is
    /// none (not the car the player just asked for, no car worked before, or the failed model is the one that worked).
    std::string failed(std::uint64_t key) {
        if (!key || key != askedKey_) return {};
        asked_.clear();
        askedKey_ = 0;
        if (key == goodKey_) { good_.clear(); goodKey_ = 0; return {}; }
        return good_;
    }
    const std::string &good() const { return good_; }
};

/// Vehicle Spawner: a spawn the server accepted but the game never showed nor refused ("spawning does nothing"). Without
/// this the player reads "Vehicle spawned" and then nothing. Pure logic.
class SpawnWatch {
    std::uint64_t key_{}, since_{};

public:
    static constexpr std::uint64_t patienceMs = 20000;  ///< the game module gives up after 15 s and says so itself
    void asked(std::uint64_t key) { key_ = key; since_ = 0; }
    void answered(bool ok, std::uint64_t now) {
        if (!key_ || since_) return;
        if (ok) since_ = now ? now : 1;
        else key_ = 0;
    }
    /// The game module's word on a car of the player's: created or failed, either way it was heard of.
    void reported(std::uint64_t key) { if (key == key_) key_ = since_ = 0; }
    /// The model key of a car nothing was heard of, once; else 0.
    std::uint64_t lost(std::uint64_t now) {
        if (!key_ || !since_ || now - since_ < patienceMs) return 0;
        const auto key = key_;
        key_ = since_ = 0;
        return key;
    }
};

/// Online > Players and Server Info: the client's copy of the server's player list (MenuPlayers), for the live admission.
inline bool readPlayers(DWORD pid, std::uint64_t now, larp::MenuPlayers &out) {
    larp::RecordChannel<larp::MenuResult> results;  // the admission the list must belong to
    larp::MenuResult r{};
    if (!results.open(pid, false) || !results.transfer(r, false) || r.version != 1 || r.pid != pid || !r.connection ||
        !larp::menuFresh(r.stamp, now))
        return false;
    larp::RecordChannel<larp::MenuPlayers> channel;  // the client owns it; opened for this read only
    if (!channel.open(pid, false) || !channel.transfer(out, false)) return false;
    if (out.version != larp::MenuPlayers::currentVersion || out.pid != pid || out.connection != r.connection ||
        !larp::menuFresh(out.stamp, now))
        return false;
    if (out.count > out.rows.size()) out.count = std::uint32_t(out.rows.size());
    for (auto &p : out.rows) {
        p.name[sizeof(p.name) - 1] = 0;
        if (!larp::menuSessionValid(p.session)) p.session[0] = 0;  // only a session the actions can send
    }
    out.server[sizeof(out.server) - 1] = out.profile[sizeof(out.profile) - 1] = out.release[sizeof(out.release) - 1] =
        out.text[sizeof(out.text) - 1] = 0;
    return true;
}

/// Online > Apartments and Personal Vehicle: the client's copy of the server's answers (MenuOnline), for the live
/// admission.
inline bool readOnline(DWORD pid, std::uint64_t now, larp::MenuOnline &out) {
    larp::RecordChannel<larp::MenuResult> results;  // the admission it must belong to
    larp::MenuResult r{};
    if (!results.open(pid, false) || !results.transfer(r, false) || r.version != 1 || r.pid != pid || !r.connection ||
        !larp::menuFresh(r.stamp, now))
        return false;
    larp::RecordChannel<larp::MenuOnline> channel;  // the client owns it; opened for this read only
    if (!channel.open(pid, false) || !channel.transfer(out, false)) return false;
    if (out.version != 1 || out.pid != pid || out.connection != r.connection || !larp::menuFresh(out.stamp, now)) return false;
    if (out.homeCount > out.homes.size()) out.homeCount = std::uint32_t(out.homes.size());
    if (out.slotCount > out.slots.size()) out.slotCount = std::uint32_t(out.slots.size());
    for (auto &h : out.homes)
        h.id[sizeof(h.id) - 1] = h.name[sizeof(h.name) - 1] = h.area[sizeof(h.area) - 1] = h.tier[sizeof(h.tier) - 1] =
            h.price[sizeof(h.price) - 1] = 0;
    out.text[sizeof(out.text) - 1] = out.vehicleModel[sizeof(out.vehicleModel) - 1] = out.vehicleLabel[sizeof(out.vehicleLabel) - 1] = 0;
    return true;
}

/// Online > Character: the client's copy of the server's answer about the character's look (MenuCreator), for the live
/// admission.
inline bool readCreator(DWORD pid, std::uint64_t now, larp::MenuCreator &out) {
    larp::RecordChannel<larp::MenuResult> results;  // the admission it must belong to
    larp::MenuResult r{};
    if (!results.open(pid, false) || !results.transfer(r, false) || r.version != 1 || r.pid != pid || !r.connection ||
        !larp::menuFresh(r.stamp, now))
        return false;
    larp::RecordChannel<larp::MenuCreator> channel;  // the client owns it; opened for this read only
    if (!channel.open(pid, false) || !channel.transfer(out, false)) return false;
    if (out.version != larp::MenuCreator::currentVersion || out.pid != pid || out.connection != r.connection ||
        !larp::menuFresh(out.stamp, now))
        return false;
    out.model[sizeof(out.model) - 1] = out.label[sizeof(out.label) - 1] = out.body[sizeof(out.body) - 1] =
        out.text[sizeof(out.text) - 1] = 0;
    return true;
}

/// Online > Missions: the client's copy of the server's answer to online.missions.* (MenuMissions), for the live admission.
inline bool readMissions(DWORD pid, std::uint64_t now, larp::MenuMissions &out) {
    larp::RecordChannel<larp::MenuResult> results;  // the admission it must belong to
    larp::MenuResult r{};
    if (!results.open(pid, false) || !results.transfer(r, false) || r.version != 1 || r.pid != pid || !r.connection ||
        !larp::menuFresh(r.stamp, now))
        return false;
    larp::RecordChannel<larp::MenuMissions> channel;  // the client owns it; opened for this read only
    if (!channel.open(pid, false) || !channel.transfer(out, false)) return false;
    if (out.version != 1 || out.pid != pid || out.connection != r.connection || !larp::menuFresh(out.stamp, now)) return false;
    if (out.count > out.rows.size()) out.count = std::uint32_t(out.rows.size());
    for (auto &m : out.rows)
        m.id[sizeof(m.id) - 1] = m.name[sizeof(m.name) - 1] = m.description[sizeof(m.description) - 1] =
            m.reward[sizeof(m.reward) - 1] = m.note[sizeof(m.note) - 1] = 0;
    out.currentName[sizeof(out.currentName) - 1] = out.text[sizeof(out.text) - 1] = 0;
    return true;
}

/// Leave and Quit Game: asks the game module to close the game once SixM has put back what it changed (quit_plan.hpp).
/// The menu keeps the mapping, so the module can read it after the client is gone.
/// `cancel`: the row again: the game stays open. The request's serial, 0 when it could not be sent.
inline std::uint64_t askQuit(DWORD pid, std::uint64_t now, bool cancel = false) {
    static larp::RecordChannel<larp::quit::QuitRecord> channel;
    static bool open = false;
    static std::uint64_t serial = 0;
    if (!open) {
        channel.close();
        open = channel.open(pid, true);
    }
    larp::quit::QuitRecord r{};
    r.pid = pid;
    r.serial = ++serial;
    r.stamp = now;
    r.cancel = cancel;
    return open && channel.transfer(r, true) ? serial : 0;
}

/// How far the closing is (quit_row.hpp).
inline bool readQuit(DWORD pid, larp::quit::QuitState &out) {
    larp::RecordChannel<larp::quit::QuitState> channel;  // the game module owns it; opened for this read only
    return channel.open(pid, false) && channel.transfer(out, false) && out.version == 1 && out.pid == pid;
}

/// Online > Server Pages: the pages this server sent (MenuPages), for the live admission.
inline bool readPages(DWORD pid, std::uint64_t now, larp::MenuPages &out) {
    larp::RecordChannel<larp::MenuResult> results;  // the admission it must belong to
    larp::MenuResult r{};
    if (!results.open(pid, false) || !results.transfer(r, false) || r.version != 1 || r.pid != pid || !r.connection ||
        !larp::menuFresh(r.stamp, now))
        return false;
    larp::RecordChannel<larp::MenuPages> channel;  // the client owns it; opened for this read only
    if (!channel.open(pid, false) || !channel.transfer(out, false)) return false;
    if (out.version != 1 || out.pid != pid || out.connection != r.connection || !larp::menuFresh(out.stamp, now)) return false;
    if (out.count > out.rows.size()) out.count = std::uint32_t(out.rows.size());
    for (auto &p : out.rows) p.id[sizeof(p.id) - 1] = p.title[sizeof(p.title) - 1] = 0;
    return true;
}

/// Online > Heroes: the client's copy of the server's answer to powers.freeroam.* (MenuHeroes), for the live admission.
inline bool readHeroes(DWORD pid, std::uint64_t now, larp::MenuHeroes &out) {
    larp::RecordChannel<larp::MenuResult> results;  // the admission it must belong to
    larp::MenuResult r{};
    if (!results.open(pid, false) || !results.transfer(r, false) || r.version != 1 || r.pid != pid || !r.connection ||
        !larp::menuFresh(r.stamp, now))
        return false;
    larp::RecordChannel<larp::MenuHeroes> channel;  // the client owns it; opened for this read only
    if (!channel.open(pid, false) || !channel.transfer(out, false)) return false;
    if (out.version != 1 || out.pid != pid || out.connection != r.connection || !larp::menuFresh(out.stamp, now)) return false;
    if (out.count > out.rows.size()) out.count = std::uint32_t(out.rows.size());
    for (auto &h : out.rows) h.id[sizeof(h.id) - 1] = h.name[sizeof(h.name) - 1] = h.note[sizeof(h.note) - 1] = 0;
    out.unavailable[sizeof(out.unavailable) - 1] = out.text[sizeof(out.text) - 1] = 0;
    return true;
}

/// Online > Races: the client's copy of the server's answer to online.races.* (MenuRaces), for the live admission.
inline bool readRaces(DWORD pid, std::uint64_t now, larp::MenuRaces &out) {
    larp::RecordChannel<larp::MenuResult> results;  // the admission it must belong to
    larp::MenuResult r{};
    if (!results.open(pid, false) || !results.transfer(r, false) || r.version != 1 || r.pid != pid || !r.connection ||
        !larp::menuFresh(r.stamp, now))
        return false;
    larp::RecordChannel<larp::MenuRaces> channel;  // the client owns it; opened for this read only
    if (!channel.open(pid, false) || !channel.transfer(out, false)) return false;
    if (out.version != 1 || out.pid != pid || out.connection != r.connection || !larp::menuFresh(out.stamp, now)) return false;
    if (out.count > out.rows.size()) out.count = std::uint32_t(out.rows.size());
    for (auto &m : out.rows) m.id[sizeof(m.id) - 1] = m.name[sizeof(m.name) - 1] = 0;
    out.currentId[sizeof(out.currentId) - 1] = out.currentName[sizeof(out.currentName) - 1] = out.text[sizeof(out.text) - 1] = 0;
    return true;
}

/// Online > Respawn at Checkpoint and Leave Race show only in a race (0.2.41): what the game's race HUD shows, from the
/// client's presentation record (shared/presentation_record.hpp), never a guess of the menu's own.
struct RaceState {
    bool inRace = false;  ///< in a race's lobby, its countdown, racing, or finished and waiting for the others
    bool racing = false;  ///< the race has started and this player has not finished: a respawn makes sense
    bool operator==(const RaceState &o) const { return inRace == o.inRace && racing == o.racing; }
    bool operator!=(const RaceState &o) const { return !(*this == o); }
};
/// The race state in a presentation record: nothing unless it is this game's, for a session, and fresh (5 s).
inline RaceState raceState(const PresentationRecord &r, DWORD pid, std::uint64_t now) {
    RaceState s;
    if (r.version != PresentationRecord::currentVersion || r.pid != pid || !r.session || !larp::menuFresh(r.stamp, now) ||
        !r.raceActive)
        return s;
    s.inRace = true;
    s.racing = r.raceStart != 0 && r.raceTimeMs < 0;  // raceStart: set at "go" (and by every position update)
    return s;
}
/// Spectate (Online > Players > a player): whom this game's camera follows, from the client's presentation record (the
/// server's word), so the menu shows Stop Spectating and Backspace ends it.
struct SpectateState {
    bool active = false;
    std::uint32_t serial = 0;
    std::string session, name;  ///< the spectated player's session and name
    bool operator==(const SpectateState &o) const {
        return active == o.active && serial == o.serial && session == o.session && name == o.name;
    }
    bool operator!=(const SpectateState &o) const { return !(*this == o); }
};
inline SpectateState spectateState(const PresentationRecord &r, DWORD pid, std::uint64_t now) {
    SpectateState s;
    if (r.version != PresentationRecord::currentVersion || r.pid != pid || !r.session || !larp::menuFresh(r.stamp, now) ||
        !r.spectateActive)
        return s;
    s.active = true;
    s.serial = r.spectateSerial;
    s.session.assign(r.spectateSession, strnlen(r.spectateSession, sizeof(r.spectateSession)));
    s.name.assign(r.spectateName, strnlen(r.spectateName, sizeof(r.spectateName)));
    if (!larp::menuSessionValid(s.session.c_str())) s.session.clear();
    return s;
}
/// Reads the client's presentation record for this game: the record while it is this game's, for a session and fresh,
/// else null. Opened for this read only: the client owns the mapping, and a reader kept open would hold an old
/// session's mapping alive across a rejoin. The record stays valid until the next read (one reader, the menu tick).
inline const PresentationRecord *readPresentation(DWORD pid, std::uint64_t now) {
    larp::RecordChannel<PresentationRecord> channel;
    static PresentationRecord r;  // large: not on the menu thread's stack
    if (!channel.open(pid, false) || !channel.transfer(r, false)) return nullptr;
    if (r.version != PresentationRecord::currentVersion || r.pid != pid || !r.session || !larp::menuFresh(r.stamp, now))
        return nullptr;
    return &r;
}
/// PvP protection (0.2.43, F8 > Online > PvP Protection): the server's word in the presentation record
/// ("player.pvp_protection"). Unknown without a fresh record of this game's session.
struct PvpState {
    bool known = false;      ///< a fresh record of a combat server
    bool on = false;         ///< protected now
    bool available = false;  ///< the server lets this player switch it
    bool operator==(const PvpState &o) const { return known == o.known && on == o.on && available == o.available; }
    bool operator!=(const PvpState &o) const { return !(*this == o); }
};
inline PvpState pvpState(const PresentationRecord &r, DWORD pid, std::uint64_t now) {
    PvpState s;
    if (r.version != PresentationRecord::currentVersion || r.pid != pid || !r.session || !larp::menuFresh(r.stamp, now) ||
        !(r.combatFlags & PresentationRecord::combatOn))
        return s;
    s.known = true;
    s.on = (r.combatFlags & PresentationRecord::pvpProtected) != 0;
    s.available = (r.combatFlags & PresentationRecord::pvpAvailable) != 0;
    return s;
}
inline RaceState readRace(DWORD pid, std::uint64_t now, SpectateState *spectate = nullptr, PvpState *pvp = nullptr) {
    const PresentationRecord *r = readPresentation(pid, now);
    if (spectate) *spectate = r ? spectateState(*r, pid, now) : SpectateState{};
    if (pvp) *pvp = r ? pvpState(*r, pid, now) : PvpState{};
    return r ? raceState(*r, pid, now) : RaceState{};
}

/// Set Waypoint and Waypoint to Nearest Player from online.social's player blips (the layer "players": every other
/// player of your session, id "p<session>", positions already in the game's frame, renewed every second): the menu sets
/// the waypoint itself when the blip is there, and asks the server (online.players.waypoint) only when it is not (a
/// freeroam server without online.social, a player who just joined).
inline const PresentationRecord::Blip *playerBlip(const PresentationRecord &r, const char *session) {
    if (!larp::menuSessionValid(session)) return nullptr;
    char id[24];
    const int n = std::snprintf(id, sizeof id, "p%s", session);
    if (n <= 0 || std::size_t(n) >= sizeof id) return nullptr;
    // The layers online.social sends them in: one message holds about 40 players.
    for (const std::string_view layer : {"players", "players_2", "players_3", "players_4"}) {
        const std::uint32_t want = presentationBlipId(layer.data(), layer.size(), id, std::size_t(n));
        for (const auto &b : r.blips)
            if (b.id == want) return &b;
    }
    return nullptr;
}
/// The nearest other player of `list` with a blip, from (x, y, z): its row and the distance in metres. False: none.
inline bool nearestPlayerBlip(const PresentationRecord &r, const larp::MenuPlayers &list, float x, float y, float z,
                              std::uint32_t &row, float &metres) {
    bool found = false;
    const std::uint32_t count = list.count < list.rows.size() ? list.count : std::uint32_t(list.rows.size());
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto &p = list.rows[i];
        if (p.me) continue;
        const auto *b = playerBlip(r, p.session);
        if (!b) continue;
        const float dx = b->x - x, dy = b->y - y, dz = b->z - z;
        const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!found || d < metres) { found = true; row = i; metres = d; }
    }
    return found;
}
/// "12 m", "1.4 km": a distance for the notice.
inline std::string distanceText(float metres) {
    char out[24];
    if (metres >= 1000.f) std::snprintf(out, sizeof out, "%.1f km", double(metres) / 1000.0);
    else std::snprintf(out, sizeof out, "%d m", int(metres + 0.5f));
    return out;
}

/// "Press again to confirm" for the menu's leave actions (Leave Server, Leave Race, Leave Mission, Release Vehicle): the
/// first press arms it, a second press within `window` ms confirms; after that the next press arms it again.
class PressTwice {
    std::uint64_t armedAt_ = 0;

  public:
    static constexpr std::uint64_t window = 4000;
    /// True when this press confirms.
    bool press(std::uint64_t now) {
        if (armedAt_ && now >= armedAt_ && now - armedAt_ <= window) {
            armedAt_ = 0;
            return true;
        }
        armedAt_ = now ? now : 1;
        return false;
    }
    bool armed(std::uint64_t now) const { return armedAt_ && now >= armedAt_ && now - armedAt_ <= window; }
    void reset() { armedAt_ = 0; }
};

/// The look shared with the launcher's creator, <host profile>\sixm-look.json:
/// {"schema":"sixm.look.v1","model":"<creator id or \"\" for the story character>","shape":{"fat":N,"muscle":N,
/// "type":"...","parts":{...},"face":{...}},"outfit":"<8 hex>","serial":<Unix ms>,"source":"..."} (shape: the body, from
/// launchers and games with Body Fat and Muscle; type, parts and face 0.2.40, a file without them keeps the server's;
/// outfit: one of the person's own looks, 0.2.40; all optional).
/// The launcher writes it when the player chooses a person there; the game writes it on Save in F8 and when the server's
/// look is newer. Untrusted: at most 4 KB, and the model must be a plain id (a-z 0-9 _, under 64).
struct LookFile {
    bool valid{};
    std::string model;          ///< "" is the story character
    std::uint64_t serial{};     ///< when it was chosen (Unix ms); 0 when the file has none
    bool hasShape{};            ///< the file carries a body shape (an older launcher's file has none: the server's stays)
    int fat{}, muscle{};        ///< the body shape (fat -100..100, muscle -40..100) when hasShape
    bool hasDetail{};           ///< the file carries a body type, parts and face (0.2.40)
    look::ShapeDetail detail{}; ///< when hasDetail
    std::uint32_t outfit{};     ///< the outfit (8 hex digits in the file; 0: none or an older file: the server's stays)
    bool hasPieces{};           ///< always for a readable file (0.2.42): a file without pieces or ink means none (their
                                ///< own clothes), as the launcher writes it (SCHEMA.md, launcher notes)
    look::Pieces pieces{};
};
inline LookFile parseLookFile(std::string_view text) {
    LookFile out;
    if (text.size() > 8192 || text.find("\"sixm.look.v1\"") == std::string_view::npos) return out;
    look::readPiecesText(text, out.pieces);
    out.hasPieces = true;
    const auto at = text.find("\"model\":\"");
    if (at == std::string_view::npos) return out;
    const auto from = at + 9, to = text.find('"', from);
    if (to == std::string_view::npos || to - from > 63) return out;
    const std::string_view model = text.substr(from, to - from);
    for (const char c : model)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return out;
    out.model.assign(model);
    const auto s = text.find("\"serial\":");
    if (s != std::string_view::npos) {
        std::uint64_t v = 0;
        int digits = 0;
        auto i = s + 9;
        while (i < text.size() && text[i] == ' ') ++i;
        for (; i < text.size() && text[i] >= '0' && text[i] <= '9' && digits < 17; ++i, ++digits)
            v = v * 10 + std::uint64_t(text[i] - '0');
        out.serial = v;
    }
    // "shape":{"fat":-20,"muscle":35}: both whole numbers in range, or no shape at all.
    if (const auto sh = text.find("\"shape\":{"); sh != std::string_view::npos) {
        auto end = std::string_view::npos;  // the shape's own closing brace (it holds parts and face objects)
        for (std::size_t i = sh + 8, depth = 0; i < text.size(); ++i) {
            if (text[i] == '{') ++depth;
            else if (text[i] == '}' && --depth == 0) { end = i; break; }
        }
        const std::string_view obj = text.substr(sh, end == std::string_view::npos ? 0 : end - sh);
        const auto num = [&](std::string_view key, int lo, int hi, int &v) {
            const auto k = obj.find(key);
            if (k == std::string_view::npos) return false;
            auto i = k + key.size();
            while (i < obj.size() && obj[i] == ' ') ++i;
            const bool neg = i < obj.size() && obj[i] == '-';
            if (neg) ++i;
            int n = 0, digits = 0;
            for (; i < obj.size() && obj[i] >= '0' && obj[i] <= '9' && digits < 4; ++i, ++digits) n = n * 10 + (obj[i] - '0');
            if (!digits) return false;
            n = neg ? -n : n;
            if (n < lo || n > hi) return false;
            v = n;
            return true;
        };
        out.hasShape = num("\"fat\":", -100, 100, out.fat) && num("\"muscle\":", -40, 100, out.muscle);
        if (!out.hasShape) out.fat = out.muscle = 0;
        out.hasDetail = out.hasShape && look::readDetailText(obj, out.detail);
        if (!out.hasDetail) out.detail = {};
    }
    // "outfit":"BF8C5F40": exactly 8 hex digits, else none.
    if (const auto o = text.find("\"outfit\":\""); o != std::string_view::npos && o + 19 <= text.size() && text[o + 18] == '"') {
        std::uint32_t v = 0;
        bool ok = true;
        for (std::size_t i = o + 10; i < o + 18; ++i) {
            const char c = text[i];
            const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            ok = ok && d >= 0;
            v = (v << 4) | std::uint32_t(d < 0 ? 0 : d);
        }
        out.outfit = ok ? v : 0;
    }
    out.valid = true;
    return out;
}
/// The file's body shape differs from the server's (only when the file has one, and never for the story character).
inline bool lookFileShapeDiffers(const LookFile &file, const larp::MenuCreator &server) {
    return (file.hasShape && !file.model.empty() &&
            (file.fat != server.fat || file.muscle != server.muscle ||
             (file.hasDetail && (std::memcmp(file.detail.parts, server.detail.parts, sizeof file.detail.parts) != 0 ||
                                 std::memcmp(file.detail.face, server.detail.face, sizeof file.detail.face) != 0)))) ||
           (file.outfit && !file.model.empty() && file.outfit != server.outfit) ||  // the outfit, when the file has one
           (file.hasPieces && !file.model.empty() && file.pieces != server.pieces);  // the pieces, when it has them
}
/// At an admission: send the file's look to the server? Only when it differs from the server's look (the person, or the
/// body shape when the file has one) and is newer than it
/// (the server sends when its look last changed, 0.2.39), or the server has no look. A look changed on the server (staff
/// creator-set / creator-reset, the player on another PC) after the file was written wins. A server older than 0.2.39
/// (no change time) gets the file's look as before.
inline bool lookFileWins(const LookFile &file, const larp::MenuCreator &server) {
    if (!file.valid) return false;
    const std::string have(server.model, strnlen(server.model, sizeof(server.model)));
    if (file.model == have && !lookFileShapeDiffers(file, server)) return false;
    if (!server.saved) return true;
    return file.serial > server.changedAt;
}
/// The server's look is newer than the file (or there is no readable file): the game writes it there, so the launcher's
/// creator shows the same person and the next admission does not send the older one back.
inline bool lookFileStale(const LookFile &file, const larp::MenuCreator &server) {
    if (!server.saved || !server.changedAt) return false;
    if (!file.valid) return true;
    const std::string have(server.model, strnlen(server.model, sizeof(server.model)));
    return (file.model != have || lookFileShapeDiffers(file, server)) && server.changedAt >= file.serial;
}
/// When the menu compares the launcher's look with the server's, once per admission. MenuCreator only holds the server's
/// look after an answer to online.creator.get / set / reset (lookAt); the server's online.look event at character
/// activation goes to the game module, not to the menu. So the menu asks for the look itself as soon as the admission is
/// live (shouldAsk, quietly), and compares once the answer is there (shouldCheck). Without the ask nothing reads the
/// look until the player opens F8 > Online > Character, so a launcher look was never sent on join. A refused ask (the character
/// is not active yet, a server without the creator) is tried again every retryMs, at most maxTries times per admission.
/// Pure: the caller passes readCreator's result, the poster's state and the time.
class AdmissionLook {
    std::uint64_t askedFor_{}, askedAt_{}, checkedFor_{};
    int tries_{};

public:
    static constexpr std::uint64_t retryMs = 3000;
    static constexpr int maxTries = 5;

    /// Ask the server's look (online.creator.get) now? fresh: readCreator's result for `look`. waiting: another request
    /// is being answered (the menu never queues behind the player's own).
    bool shouldAsk(bool fresh, const larp::MenuCreator &look, std::uint64_t now, bool waiting) const {
        if (!fresh || look.lookAt || waiting || !look.connection || look.connection == checkedFor_) return false;
        if (look.connection != askedFor_) return true;
        return tries_ < maxTries && now - askedAt_ >= retryMs;
    }
    /// The ask was posted for this admission.
    void asked(std::uint64_t connection, std::uint64_t now) {
        if (connection != askedFor_) askedFor_ = connection, tries_ = 0;
        ++tries_;
        askedAt_ = now;
    }
    /// Compare the launcher's look with the server's now? Once per admission, once the server's look is known and no
    /// request is being answered.
    bool shouldCheck(bool fresh, const larp::MenuCreator &look, bool waiting) const {
        return fresh && look.lookAt && look.connection && look.connection != checkedFor_ && !waiting;
    }
    void checked(std::uint64_t connection) { checkedFor_ = connection; }
    int tries() const { return tries_; }
};
/// Where the look file is for the menu module at `module` (SixMMenu.asi): the nearest folder above it, at most 6 levels,
/// that holds both Larp\ and sixm-host-profile.json (the profile Prepare made). LarpCity and VODKA load the menu from
/// <profile>\Larp\mods, larp-amd from <profile>\Larp\mods\vicehook. "" outside a prepared profile.
/// isDir / isFile: the file system (tests pass their own).
template <class IsDir, class IsFile>
std::wstring lookFileFor(std::wstring module, IsDir isDir, IsFile isFile) {
    for (int up = 0; up < 6; ++up) {
        const auto cut = module.find_last_of(L"\\/");
        if (cut == std::wstring::npos || cut == 0) return std::wstring();
        module.resize(cut);
        if (module.size() <= 3 && module.back() == L':') return std::wstring();  // a drive root: no profile above it
        if (isDir(module + L"\\Larp") && isFile(module + L"\\sixm-host-profile.json")) return module + L"\\sixm-look.json";
    }
    return std::wstring();
}
inline std::wstring lookFileFor(const std::wstring &module) {
    return lookFileFor(
        module,
        [](const std::wstring &p) {
            const DWORD a = GetFileAttributesW(p.c_str());
            return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
        },
        [](const std::wstring &p) {
            const DWORD a = GetFileAttributesW(p.c_str());
            return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
        });
}

/// Online > Character > Edit Appearance: what the creator page asks of the game module's creator (creator_records.hpp).
/// Pure logic over the records: the page edits the fields, tick() writes the control record (at least every 250 ms while
/// open, so the creator lives exactly as long as the page) and reads the status.
class CreatorLink {
    DWORD pid_;
    larp::CreatorControl control_{};
    std::uint64_t nextWrite_{}, visits_{}, finishedAt_{};

public:
    explicit CreatorLink(DWORD pid, std::uint64_t firstSerial) : pid_(pid), visits_(firstSerial ? firstSerial : 1) {
        control_.pid = pid;
    }
    /// Starts a visit showing `preview` (a creator person's model key).
    void open(std::uint64_t preview, std::uint64_t now, std::uint8_t intro = 0) {
        control_ = {};
        control_.intro = intro;
        control_.pid = pid_;
        control_.visit = ++visits_;
        control_.open = 1;
        control_.preview = preview;
        control_.view = std::uint32_t(larp::CreatorView::full);
        nextWrite_ = finishedAt_ = 0;
        tick(now);
    }
    bool active() const { return control_.open != 0; }
    std::uint64_t visit() const { return control_.open ? control_.visit : 0; }
    std::uint64_t preview() const { return control_.preview; }
    void show(std::uint64_t key) { control_.preview = key; nextWrite_ = 0; }
    void view(larp::CreatorView v) { control_.view = std::uint32_t(v); nextWrite_ = 0; }
    void turn(int degrees) {
        while (degrees > 180) degrees -= 360;
        while (degrees < -180) degrees += 360;
        control_.turn = degrees;
        nextWrite_ = 0;
    }
    int turned() const { return control_.turn; }
    /// The body shape shown on the preview person (body_shape.hpp ranges; clamped).
    void shape(int fat, int muscle, const look::ShapeDetail &detail = {}) {
        control_.fat = std::int16_t(std::clamp(fat, -100, 100));
        control_.muscle = std::int16_t(std::clamp(muscle, -40, 100));
        control_.detail = detail;
        for (auto &v : control_.detail.parts) v = look::clampValue(v);
        for (auto &v : control_.detail.face) v = look::clampValue(v);
        nextWrite_ = 0;
    }
    /// The outfit shown on the preview person (one of its own looks; 0: as the game made them).
    /// The intro before the creator (0.2.42): 1 play it (set before open's first write), 2 skip the rest.
    void intro(std::uint8_t v) { control_.intro = v; nextWrite_ = 0; }
    /// The welcome card after this visit's Save (0.2.42, a first look): the player's name for it.
    void welcome(const char *name) {
        control_.welcome = control_.visit;
        std::snprintf(control_.welcomeName, sizeof control_.welcomeName, "%s", name ? name : "");
        nextWrite_ = 0;
    }
    /// The pieces and tattoos shown on the preview person (0.2.42).
    void pieces(const look::Pieces &p) {
        control_.pieces = p;
        nextWrite_ = 0;
    }
    const look::Pieces &pieces() const { return control_.pieces; }
    /// Look around (0.2.42): the camera's orbit round the person (clamped as creatorOrbit does).
    void orbit(int yaw, int pitch, int zoomPercent) {
        const larp::CreatorOrbit o = larp::creatorOrbit(yaw, pitch, zoomPercent);
        control_.orbitYaw = std::int16_t(o.yaw);
        control_.orbitPitch = std::int16_t(o.pitch);
        control_.zoom = std::int16_t(std::lround(o.zoom * 100.f));
        nextWrite_ = 0;
    }
    void outfit(std::uint32_t hash) {
        control_.outfit = hash;
        nextWrite_ = 0;
    }
    /// Save (the person now shown becomes the player's body) or Cancel; either ends the visit.
    std::uint64_t finish(larp::CreatorControl::Action a, std::uint64_t now) {
        if (!control_.open) return 0;
        control_.action = a;
        control_.actionSerial = control_.visit;
        control_.open = 0;
        nextWrite_ = 0;
        finishedAt_ = now ? now : 1;
        tick(now);
        return control_.actionSerial;
    }
    /// Writes the control record when something changed and every 250 ms while open; a finished visit is written for
    /// 2 s more so the game module sees its action even if it missed a frame.
    void tick(std::uint64_t now) {
        if (!control_.visit || now < nextWrite_) return;
        if (!control_.open && (!finishedAt_ || now - finishedAt_ > 2000)) return;
        control_.version = larp::CreatorControl::currentVersion;
        control_.stamp = now;
        nextWrite_ = now + 250;
        larp::RecordChannel<larp::CreatorControl> channel;  // the game module owns it; opened for this write only
        if (channel.open(pid_, false)) (void)channel.transfer(control_, true);
    }
    const larp::CreatorControl &control() const { return control_; }
    /// The game module's status, when fresh.
    bool status(std::uint64_t now, larp::CreatorStatus &out) const {
        larp::RecordChannel<larp::CreatorStatus> channel;
        if (!channel.open(pid_, false) || !channel.transfer(out, false)) return false;
        out.text[sizeof(out.text) - 1] = 0;
        return out.version == 1 && out.pid == pid_ && larp::creatorFresh(out.stamp, now, 3000);
    }
};

/// Edit Appearance (0.2.41): the look on the page, as Save sends it. Leaving the page (Back, closing the menu) with a
/// look other than the one it opened on saves it through the same request as the Save row; the same look ends the visit
/// as Cancel. Report 2026-12-15: leaving was always Cancel, so a Body Fat change showed and was then silently lost.
struct CreatorPageLook {
    std::uint64_t person{};      ///< the creator person's model key (0: none)
    std::uint32_t outfit{};      ///< one of the person's own looks (0: none)
    look::Pieces pieces{};       ///< the pieces and tattoos over it (0.2.42)
    bool shape{};                ///< the body rows are on; else the server keeps the saved shape and it is not compared
    int fat{}, muscle{};
    look::ShapeDetail detail{};  ///< body type, parts and face
};
inline bool creatorLookChanged(const CreatorPageLook &opened, const CreatorPageLook &now) {
    if (opened.person != now.person || opened.outfit != now.outfit || opened.pieces != now.pieces) return true;
    if (!now.shape) return false;
    return opened.fat != now.fat || opened.muscle != now.muscle || opened.detail.type != now.detail.type ||
           std::memcmp(opened.detail.parts, now.detail.parts, sizeof now.detail.parts) != 0 ||
           std::memcmp(opened.detail.face, now.detail.face, sizeof now.detail.face) != 0;
}
enum class CreatorLeave {
    cancel,    ///< nothing changed: the game gives the player back as they were
    save,      ///< send the look (online.creator.set) and end the visit as Save
    notShown,  ///< changed, but the creator never showed this visit: not saved blind, the player is told why
};
/// What leaving the Edit Appearance page does. failed: the game module said it can't open the creator for this visit.
inline CreatorLeave creatorLeave(const CreatorPageLook &opened, const CreatorPageLook &now, bool failed) {
    if (!creatorLookChanged(opened, now)) return CreatorLeave::cancel;
    return failed ? CreatorLeave::notShown : CreatorLeave::save;
}

/// Edit Appearance auto-save (0.2.43): every change is saved by itself, through the same request as
/// the Save row (online.creator.set; the server checks it as before). Saving only stores the look: the game module
/// applies a saved look only while no creator visit runs (creator_host.inl), so the player stays in the preview until
/// they leave or press Save, which still end the visit as before.
///   due()      each menu tick: true when the page's look should be sent now (1 s after the last change, one request at
///              a time, never while the poster waits for another answer; after a failure, with 2/5/10/30 s backoff)
///   posted()   the look was handed to the poster;  answered() the server's answer to it
/// Holding Left/Right on a selector changes the look every few frames: that is one save, 1 s after the last step.
class CreatorAutoSave {
  public:
    enum class State { idle, pending, saving, saved, retrying };
    static constexpr std::uint64_t delayMs = 1000;
    static constexpr std::uint64_t retryMs[4] = {2000, 5000, 10000, 30000};

    /// The page opened on `saved` (the server's look, or what it starts from): nothing to save yet.
    void open(const CreatorPageLook &saved) { *this = CreatorAutoSave{}; saved_ = seen_ = saved; }
    bool due(const CreatorPageLook &now, std::uint64_t t, bool posterFree) {
        if (creatorLookChanged(seen_, now) || creatorLookChanged(now, seen_)) { seen_ = now; changedAt_ = t; if (!inFlight_) failures_ = 0; }
        const bool changed = creatorLookChanged(saved_, now) || creatorLookChanged(now, saved_);
        if (inFlight_) return false;
        if (!changed) { if (state_ != State::idle) state_ = State::saved; failures_ = 0; return false; }  // back to the saved look
        if (failures_) { state_ = State::retrying; return posterFree && t >= retryAt_ && t - changedAt_ >= delayMs; }
        state_ = State::pending;
        return posterFree && t - changedAt_ >= delayMs;
    }
    /// Leaving the page: true when a change is waiting (the caller's leave path sends it).
    bool waiting(const CreatorPageLook &now) const { return inFlight_ || creatorLookChanged(saved_, now) || creatorLookChanged(now, saved_); }
    void posted(const CreatorPageLook &sent) { inFlight_ = true; sent_ = sent; state_ = State::saving; }
    void answered(bool ok, std::uint64_t t) {
        if (!inFlight_) return;
        inFlight_ = false;
        if (ok) { saved_ = sent_; failures_ = 0; state_ = State::saved; return; }
        retryAt_ = t + retryMs[failures_ < 3 ? failures_ : 3];
        ++failures_;
        state_ = State::retrying;
    }
    bool inFlight() const { return inFlight_; }
    State state() const { return state_; }
    int failures() const { return failures_; }

  private:
    CreatorPageLook saved_{}, seen_{}, sent_{};
    std::uint64_t changedAt_{}, retryAt_{};
    bool inFlight_{};
    int failures_{};
    State state_{State::idle};
};

/// Online > Controls: chat and the player list share the two page keys (keys::pageKeys). Choosing one for a row gives
/// the other row the other key, so a change is always a valid pair and is used at once (before 0.2.41 a choice was
/// only used after Enter and was lost on Back).
inline keys::Bindings pagePair(keys::Bindings b, bool chatRow, std::uint32_t key) {
    std::uint32_t other = key;
    for (const auto k : keys::pageKeys)
        if (k != key) { other = k; break; }
    (chatRow ? b.chat : b.players) = key;
    (chatRow ? b.players : b.chat) = other;
    return b;
}

/// Personal Vehicle: puts saved paint and part slots back on a car of the same model in this game (the owner's own
/// view: other players see the plain model until vehicle.state carries looks). Pure logic over a game interface, so the
/// order (read, take the old item off, fit, read back once and retry once) is tested without the game.
struct LookGame {
    virtual ~LookGame() = default;
    virtual std::int64_t read(std::uint32_t slot) = 0;   ///< the item in a slot; -1 unknown
    virtual void remove(std::uint32_t item) = 0;
    virtual void fit(std::uint32_t item) = 0;
};
struct LookResult {
    std::uint32_t asked{}, fitted{}, already{}, unknown{};
};
/// One pass: every saved slot whose item differs is emptied and fitted. Returns what it did.
inline LookResult applyLook(LookGame &g, const larp::MenuVehicleSlot *slots, std::uint32_t count) {
    LookResult r;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto &s = slots[i];
        if (!s.slot || !s.item) continue;
        ++r.asked;
        const std::int64_t cur = g.read(s.slot);
        if (cur == std::int64_t(s.item)) { ++r.already; continue; }
        if (cur < 0) ++r.unknown;
        if (cur > 0) g.remove(std::uint32_t(cur));
        g.fit(s.item);
        ++r.fitted;
    }
    return r;
}
/// The check 0.4 s later: how many saved slots now hold their item.
inline std::uint32_t lookHeld(LookGame &g, const larp::MenuVehicleSlot *slots, std::uint32_t count) {
    std::uint32_t n = 0;
    for (std::uint32_t i = 0; i < count; ++i)
        if (slots[i].slot && slots[i].item && g.read(slots[i].slot) == std::int64_t(slots[i].item)) ++n;
    return n;
}

/// Online > Controls: the key bindings the client keeps (shared/key_bindings.hpp). The menu reads what is in effect and
/// proposes changes with a newer serial.
class KeysLink {
    DWORD pid_;
    std::uint64_t serial_{};

public:
    explicit KeysLink(DWORD pid) : pid_(pid) {}
    bool status(std::uint64_t now, keys::KeyStatusRecord &out) const {
        larp::RecordChannel<keys::KeyStatusRecord> channel;
        if (!channel.open(pid_, false) || !channel.transfer(out, false)) return false;
        out.refused[sizeof(out.refused) - 1] = 0;
        return out.version == keys::KeyStatusRecord::currentVersion && out.pid == pid_ && out.stamp && out.stamp <= now &&
               now - out.stamp <= 2000;
    }
    bool propose(const keys::Bindings &b, std::uint64_t applied, std::uint64_t now) {
        keys::KeysRecord r{};
        r.pid = pid_;
        r.serial = (serial_ > applied ? serial_ : applied) + 1;
        r.stamp = now;
        r.keys = b;
        larp::RecordChannel<keys::KeysRecord> channel;
        if (!channel.open(pid_, false) || !channel.transfer(r, true)) return false;
        serial_ = r.serial;
        return true;
    }
    std::uint64_t lastSerial() const { return serial_; }
    /// Tells the client whether the menu is open (keys::MenuOpenRecord): at once on a change, then every 250 ms while open.
    /// Returns 1 when the client was told now, 0 when there was none to tell, -1 when nothing was due.
    int menuOpen(bool open, std::uint64_t now, bool typing = false) {
        if (now < retry_ || (open == saidOpen_ && typing == saidTyping_ && (!open || now < nextOpen_))) return -1;
        nextOpen_ = now + 250;
        keys::MenuOpenRecord r{};
        r.pid = pid_;
        r.stamp = open ? now : 0;
        r.typing = open && typing;
        larp::RecordChannel<keys::MenuOpenRecord> channel;
        if (channel.open(pid_, false) && channel.transfer(r, true)) {
            saidOpen_ = open;
            saidTyping_ = typing;
            return 1;
        }
        retry_ = now + 250;  // no client to tell
        return 0;
    }

private:
    bool saidOpen_{}, saidTyping_{};
    std::uint64_t nextOpen_{}, retry_{};
};

/// Settings > Voice, on the voice chat's records (shared/voice_settings.hpp). The network client owns both mappings and
/// voice.cfg: the menu reads the status (the settings in effect, the devices, the microphone level) and proposes changes
/// as a SettingsRecord with a newer serial. With no fresh status there is no client to change them with.
class VoiceLink {
    DWORD pid_;
    std::uint64_t serial_{};

public:
    static constexpr std::uint64_t staleMs = 2000;  // the client rewrites its status every 100 ms while connected
    explicit VoiceLink(DWORD pid) : pid_(pid) {}

    /// The client's status, when it is fresh and for this game.
    bool status(std::uint64_t now, voice::StatusRecord &out) const {
        larp::RecordChannel<voice::StatusRecord> channel;  // the client owns it; opened for this read only
        if (!channel.open(pid_, false) || !channel.transfer(out, false)) return false;
        return out.version == voice::StatusRecord::currentVersion && out.pid == pid_ && out.stamp && out.stamp <= now &&
               now - out.stamp <= staleMs;
    }
    /// Proposes new settings; the client applies them (sanitized) when the serial is newer than the last it applied.
    /// applied: the status's settingsSerial, so a menu that was reloaded still sends a newer serial.
    bool propose(const voice::Settings &settings, std::uint64_t applied, std::uint64_t now) {
        voice::SettingsRecord r{};
        r.pid = pid_;
        r.serial = (serial_ > applied ? serial_ : applied) + 1;
        r.stamp = now;
        r.settings = voice::sanitize(settings);
        larp::RecordChannel<voice::SettingsRecord> channel;
        if (!channel.open(pid_, false) || !channel.transfer(r, true)) return false;
        serial_ = r.serial;
        return true;
    }
    std::uint64_t lastSerial() const { return serial_; }
};

/// When SixM's join switch-off (sixm_menu.cpp combatDefaults) runs: every half second for the 20 s after the menu finds
/// a SixM server, and again for 20 s after each time Remember Options set rows back while on one. Its restore waits for
/// the player to be in control for 5 s, which after a slow load is past the first window (0.2.42 audit). restores is
/// Kerosene's remember::restores(), a count that goes up after each restore.
class JoinSwitchOff {
    bool wasOnline_{};
    int restoresSeen_{};
    std::uint64_t since_{}, next_{};

public:
    static constexpr std::uint64_t windowMs = 20000, everyMs = 500;
    bool due(bool online, std::uint64_t now, int restores) {
        const bool joined = online && !wasOnline_, restored = restores != restoresSeen_;
        wasOnline_ = online;
        restoresSeen_ = restores;
        if (!online) return false;
        if (joined || restored) since_ = next_ = now;
        if (now - since_ > windowMs || now < next_) return false;
        next_ = now + everyMs;
        return true;
    }
};

/// Rows of the menu's other pages that the join switch-off turns off with the player's own (player::State): the page's
/// image id and the row's English name (Item::key), neither of them translated.
inline bool joinOffRow(std::string_view page, std::string_view row) {
    struct Row {
        std::string_view page, row;
    };
    static constexpr Row rows[] = {{"wanted", "Lock Wanted Level"},       {"ammo", "Infinite Ammo"},
                                   {"ammo", "No Reload"},                 {"gun_modes", "One-Hit Kills"},
                                   {"vehicle_protection", "Indestructible"}, {"vehicle_protection", "Auto Repair"}};
    return std::any_of(std::begin(rows), std::end(rows), [&](const Row &r) { return r.page == page && r.row == row; });
}
/// The server's menu policy as the menu applies it (gameplay.toml [menu], server/menu_policy.hpp; 0.2.43). Pure logic:
/// which pages, rows, hotkeys and requests belong to which feature, and what the record says.
namespace policy {
enum Feature : int {
    teleport, vehicleSpawn, vehicleTools, godMode, neverWanted, weapons, noclip, freecam, sandbox, visuals, playerList,
    spectate, appearance, pvpProtection, specialVehicles, none = -1
};
static_assert(larp::menuFeatureCount == specialVehicles + 1, "the menu's features follow the server's order");
inline const char *name(int f) { return f >= 0 && f < larp::menuFeatureCount ? larp::menuFeatureNames[f] : ""; }
/// What the player reads next to the feature ("Teleport: Disabled on this server").
inline const char *label(int f) {
    static const char *const labels[] = {"Teleport", "Vehicle Spawner", "Vehicle tools", "God Mode and Health", "Wanted Level",
                                         "Weapons", "Noclip and Movement", "Freecam", "Spawners and Sandbox", "Visuals",
                                         "Player list", "Spectate", "Character creator", "PvP Protection", "Special Vehicles"};
    return f >= 0 && f < larp::menuFeatureCount ? labels[f] : "This";
}
inline constexpr const char *kRowText = "Disabled on this server.";
inline constexpr const char *kOffToast = "The menu is turned off on this server";

/// A whole page of a feature: its rows and every link to it. `page`: the page's image id, or its title when it has none.
inline int pageFeature(std::string_view page) {
    struct Page { std::string_view id; int feature; };
    static constexpr Page pages[] = {
        {"teleport", teleport}, {"saved_locations", teleport}, {"bookmark", teleport}, {"locations", teleport},
        {"locations_region", teleport}, {"locations_category", teleport},
        {"vehicle_spawner", vehicleSpawn}, {"vehicle_category", vehicleSpawn}, {"vehicle_search", vehicleSpawn},
        {"vehicle_saved", vehicleSpawn},
        {"vehicle_options", vehicleTools}, {"vehicle_performance", vehicleTools}, {"vehicle_jump", vehicleTools},
        {"vehicle_protection", vehicleTools}, {"vehicle_fuel", vehicleTools}, {"vehicle_mods", vehicleTools},
        {"vehicle_paint", vehicleTools}, {"vehicle_shop", vehicleTools}, {"vehicle_wheels", vehicleTools},
        {"auto_drive", vehicleTools}, {"auto_drive_saved", vehicleTools}, {"auto_drive_places", vehicleTools},
        {"player_abilities", godMode},
        {"wanted", neverWanted}, {"heat", neverWanted},
        {"weapons", weapons}, {"give_weapons", weapons}, {"weapon_category", weapons}, {"ammo", weapons},
        {"gun_modes", weapons}, {"loadouts", weapons}, {"loadout_builder", weapons}, {"loadout_saved", weapons},
        {"player_movement", noclip},
        {"creator_freecam", freecam},
        {"ped_spawner", sandbox}, {"ped_category", sandbox}, {"ped_search", sandbox}, {"story_characters", sandbox},
        {"ped_animals", sandbox}, {"animal_controls", sandbox}, {"bodyguards", sandbox}, {"spawn_by_hash", sandbox},
        {"Spooner", sandbox},
        {"Visuals", visuals},
    };
    for (const auto &p : pages)
        if (p.id == page) return p.feature;
    if (page.substr(0, 7) == "sandbox") return sandbox;  // the Sandbox and each toy's page
    return none;
}
/// Single rows of a feature on pages that hold other things too (by the row's English name, Item::key or label).
inline int rowFeature(std::string_view page, std::string_view row) {
    if (page == "player" && row == "God Mode") return godMode;
    if (page == "online" && row == "Players") return playerList;
    if (page == "online" && row == "Character") return appearance;
    if (page == "spawner" && row == "Spawn Special") return specialVehicles;
    if ((page == "online" || page == "player") && row == "PvP Protection") return pvpProtection;
    if (page == "players" && (row == "Set Waypoint" || row == "Waypoint to Nearest Player")) return playerList;
    if (page == "players" && row == "Teleport to Player") return teleport;
    if (page == "players" && row == "Spectate") return spectate;
    return none;
}
/// Kerosene's hotkeys (ui::Hotkey: Menu, CleanMode, Ghost, Noclip, FirstPerson, Waypoint, UndoTeleport, AutoDrive,
/// VehicleJump, RestoreCharacter, Spooner, ReloadPlugins).
inline int hotkeyFeature(int hotkey) {
    switch (hotkey) {
    case 2: return freecam;       // Ghost Observer
    case 3: return noclip;
    case 5: case 6: return teleport;  // teleport to the waypoint, undo the last teleport
    case 7: case 8: return vehicleTools;  // Auto Drive, Vehicle Jump
    case 10: return sandbox;      // Spooner
    default: return none;         // the menu itself, clean recording, first person, plugin reload: never blocked
    }
}
/// The menu's server requests of a feature (the server refuses them too).
inline int actionFeature(larp::MenuAction a) {
    using A = larp::MenuAction;
    switch (a) {
    case A::spawnVehicle: case A::deleteVehicle: case A::lockVehicle: case A::unlockVehicle: return vehicleSpawn;
    case A::spawnFlight: return specialVehicles;
    case A::repairVehicle: return vehicleTools;
    case A::heal: return godMode;
    case A::playerTeleport: return teleport;
    case A::playerSpectate: return spectate;
    case A::listPlayers: case A::playerWaypoint: case A::nearestWaypoint: return playerList;
    case A::creatorSet: case A::creatorReset: return appearance;
    case A::pvpProtectionOn: case A::pvpProtectionOff: return pvpProtection;
    default: return none;
    }
}

/// Until the server opts in, legacy features remain available.
static_assert(larp::legacyMenuMask == (1u << specialVehicles) - 1);
struct State {
    bool known = false;    ///< the server sent a policy for this admission
    bool enabled = true;
    std::uint32_t features = larp::legacyMenuMask;
    std::uint64_t connection = 0, serial = 0;
    bool allows(int f) const { return f < 0 || (enabled && ((features >> f) & 1u)); }
    bool operator==(const State &o) const {
        return known == o.known && enabled == o.enabled && features == o.features && connection == o.connection;
    }
    bool operator!=(const State &o) const { return !(*this == o); }
};
/// The server lets this player use nothing of the mod menu (0.2.48, the default): F8 then opens the Online page alone.
/// The player list, the character and PvP protection belong to playing online, not to the mod menu.
inline bool onlineOnly(const State &s) {
    constexpr std::uint32_t mods = ((1u << larp::menuFeatureCount) - 1) & ~((1u << playerList) | (1u << appearance) | (1u << pvpProtection));
    return s.known && s.enabled && !(s.features & mods);
}
inline State fromRecord(const larp::MenuPolicy &r) {
    State s;
    if (!r.serial) return s;
    s.known = true;
    s.enabled = r.enabled != 0;
    s.features = r.features;
    s.connection = r.connection;
    s.serial = r.serial;
    return s;
}

/// "The menu is turned off on this server": once per admission, however often F8 is pressed.
class OffToast {
    std::uint64_t shownFor_ = 0;
  public:
    bool due(std::uint64_t connection) {
        if (!connection || connection == shownFor_) return false;
        shownFor_ = connection;
        return true;
    }
};
/// A blocked row or hotkey is said (and reported to the server) at most once every 2 s per feature.
class BlockedSay {
    std::uint64_t at_[larp::menuFeatureCount]{};
  public:
    bool due(int f, std::uint64_t now) {
        if (f < 0 || f >= larp::menuFeatureCount) return false;
        if (at_[f] && now >= at_[f] && now - at_[f] < 2000) return false;
        at_[f] = now ? now : 1;
        return true;
    }
};
}  // namespace policy

/// The client's copy of the server's menu policy (MenuPolicy) for the live admission; false: none (everything stays).
inline bool readPolicy(DWORD pid, std::uint64_t now, larp::MenuPolicy &out) {
    larp::RecordChannel<larp::MenuResult> results;  // the admission it must belong to
    larp::MenuResult r{};
    if (!results.open(pid, false) || !results.transfer(r, false) || r.version != 1 || r.pid != pid || !r.connection ||
        !larp::menuFresh(r.stamp, now))
        return false;
    larp::RecordChannel<larp::MenuPolicy> channel;  // the client owns it; opened for this read only
    if (!channel.open(pid, false) || !channel.transfer(out, false)) return false;
    if (out.version != larp::MenuPolicy::currentVersion || out.pid != pid || out.connection != r.connection ||
        !larp::menuFresh(out.stamp, now))
        return false;
    out.mode[sizeof(out.mode) - 1] = 0;
    return true;
}
}  // namespace sixm::menu
