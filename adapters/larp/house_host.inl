// SixM Builder in the game (server resource online.builder, adapters/larp/house_records.hpp). Included on the ViceHook game script fiber by
// vicehook_callback.cpp, after furniture_host.inl. The server owns every house; this only builds what it says and drives the build camera
// for the page:
//   * houses near the player (150 m): the document becomes pieces (shared/house_kit.hpp), each a frozen stock object, a few a frame, the
//     nearest house first. A house shows once all of it is there, and becomes solid in one go: whoever stands in its way is put on its
//     floor first, and it waits while the player's own car is in it. A model that cannot be loaded: no house at all, and one log line.
//     Rooms are furnished with finishes, lamps and stairs only within 60 m. Every game builds the same house from the same document.
//   * doors: E at a door asks the server; it opens for everyone with the server's event (HouseLot::open).
//   * build mode, while the page is open and talks (HouseControl): a camera over the lot, the ground measured once (blocked cells, the
//     floor's height), the page's drawing built as it changes and never solid, and the grid, the lot's border, blocked cells and what is
//     being drawn over the picture. HouseView goes back. The camera returns to the player for four seconds when they are hurt.
//
// Larp\mods\sixm-builder.off switches all of it off. NOTHING OF THIS HAS BEEN SEEN IN THE GAME YET (12-25): IN-GAME CHECK marks what only the
// game can answer; the log says what it found.
class HouseHost {
    static constexpr float kNear = 150.f, kGone = 190.f, kRooms = 60.f, kRoomsGone = 75.f, kDoorReach = 1.8f;
    static constexpr int kMaxObjects = 2400;                    ///< for all houses together: the nearest have it first
    static constexpr std::uint64_t kModelMs = 15000, kRetryMs = 60000, kHurtMs = 4000, kDoorMs = 450, kGraceMs = 5000;

    struct Made {
        Object obj{};
        bool seen{};
    };
    struct Stand {
        std::string lot, text;
        std::uint64_t rev{};
        HousePlace place{};
        float drop{}, floorZ{}, cell{};
        house::Plan plan{};
        std::vector<house::Level> levels;
        std::vector<house::Cell> stairs;
        house::House house;
        std::vector<Made> made;             ///< one for each piece of `house`
        std::vector<Object> old;            ///< pieces of the house before; they go when the new one is whole
        std::vector<float> doors;           ///< how far each door is open, 0..1
        std::vector<std::uint8_t> open;     ///< and whether it should be
        bool edit{}, whole{}, solid{}, rooms{}, waited{};
        std::uint64_t since{}, refusedUntil{};
        int tries{};
        float away{1e9f};
    };

    bool started_{}, off_{}, live_{};
    HeldChannel<HouseIndex> indexIn_;
    HeldChannel<HouseText> textIn_;
    HeldChannel<HouseRequest> requestOut_;
    HeldChannel<HouseControl> controlIn_;
    HeldChannel<HouseView> viewOut_;
    HouseIndex index_{};
    HouseText text_{};
    HouseRequest request_{};
    HouseControl ctl_{};
    HouseView view_{};
    std::vector<std::unique_ptr<Stand>> stands_;
    std::unique_ptr<Stand> edit_;
    std::vector<Object> trash_;
    struct Wait {
        std::uint64_t since{}, last{};
    };
    std::map<std::uint64_t, Wait> asked_;                       ///< model key -> since when it is being loaded, and when it was last asked for
    std::set<std::uint64_t> missing_;
    int objects_{};
    bool fullSaid_{};
    int turn_{};                                                ///< how the game takes a rotation: 0 not known yet, 1 radians, 2 degrees
    // The build camera.
    bool building_{};
    int cam_{-1};
    FlyCam fly_{}, free_{};
    bool flat_{};
    double lookX_{}, lookY_{}, wheel_{};
    std::uint64_t frameAt_{}, hurtUntil_{}, textRev_{};
    int health_{};
    HouseGround ground_{};
    int groundFlags_{1};
    std::uint32_t blockedRev_{};
    float top_{};
    HWND window_{};
    float aspect_{16.f / 9.f};
    std::string ghostText_;
    std::vector<house::Wall> ghostWalls_;
    // E at a door.
    std::uint64_t serial_{}, pressedAt_{};
    std::uint64_t swungAt_{}, aliveAt_{};

    static bool ok() { return returned(); }
    static Vector3 vec(FVec p) { return Vector3{p.x, p.y, p.z}; }
    static FVec fv(house::Vec p) { return {p.x, p.y, p.z}; }
    static bool yes(BOOL v) { return (std::uint32_t(v) & 0xFF) != 0; }
    template <class... A> static void say(const char *format, A... a) {
        char line[256];
        std::snprintf(line, sizeof line, format, a...);
        logLine(line);
    }

    // ---- objects ----
    void drop(Object &o) {
        if (o.valid()) trash_.push_back(o), --objects_;
        o = Object{};
    }
    static void erase(Object o) {
        const BOOL there = ENTITY::DOES_ENTITY_EXIST(o);
        if (!ok() || !yes(there)) return;
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(o, TRUE, TRUE);
        Entity ref = o; // the DELETE natives take the address of a reference and clear it
        ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&ref));
    }
    void sweep(std::size_t most) {
        for (; most && !trash_.empty(); --most) {
            erase(trash_.back());
            trash_.pop_back();
        }
    }
    static bool modelReady(std::uint64_t key) {
        vh::invoke<void>(0x9DB903CF05D701C5ull, key, FALSE); // REQUEST_MODEL
        const auto loaded = vh::invoke<std::uint64_t>(0x622A2E49ED7C4747ull, key); // HAS_MODEL_LOADED
        return ok() && (loaded & 0xFF) != 0;
    }
    /// The three angles of a piece. IN-GAME CHECK: SET_ENTITY_ROTATION in radians, order 2, like the heading and the script camera. The first
    /// piece that lies flat is read back: its forward must point straight up; if it does not, degrees are tried, and the log says which it was.
    void rotate(const Object &o, float pitch, float roll, float yaw) {
        const auto set = [&](float k) { ENTITY::SET_ENTITY_ROTATION(o, Vector3{pitch * k, roll * k, yaw * k}, 2, TRUE); };
        if (!turn_ && std::fabs(pitch) > 1.5f) {
            const float want = pitch > 0 ? 1.f : -1.f;
            for (int unit = 1; unit <= 2 && !turn_; ++unit) {
                set(unit == 1 ? 1.f : 1 / furnitureDeg);
                const Vector3 f = ENTITY::GET_ENTITY_FORWARD_VECTOR(o);
                if (ok() && std::isfinite(f.z) && f.z * want > .95f) turn_ = unit;
            }
            say("SixM builder: rotations are %s", turn_ == 1 ? "radians" : turn_ == 2 ? "degrees" : "neither radians nor degrees: floors will stand upright (order 2 is wrong)");
            if (!turn_) turn_ = 1;
        }
        set(turn_ == 2 ? 1 / furnitureDeg : 1.f);
    }
    /// The first thing under a point; `flags` 1 the map, 16 objects.
    static bool below(float x, float y, float from, float to, int flags, float &z) {
        const int h = SHAPETEST::START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE(Vector3{x, y, from}, Vector3{x, y, to}, flags, Entity{}, 7);
        if (!ok()) return false;
        alignas(16) std::uint64_t got[2] = {}, end[2] = {}, normal[2] = {}, ent[2] = {};
        const auto st = vh::invoke<std::uint32_t>(0xAEF704E212175383ull, h, got, end, normal, ent, FALSE); // GET_SHAPE_TEST_RESULT
        if (!ok() || st != 2 || !(got[0] & 0xFF)) return false;
        Vector3 at{};
        std::memcpy(&at, end, sizeof(Vector3));
        z = at.z;
        return std::isfinite(z);
    }
    /// Where a piece stands now, with its door `open` (0..1).
    void pose(const Stand &s, std::size_t i, float open) {
        const auto &q = s.house.pieces[i];
        const auto &o = s.made[i].obj;
        FVec at = s.place.world(fv(q.at + (q.openAt - q.at) * (q.door >= 0 ? open : 0.f)));
        if (q.ground) { // the garden follows the ground, not the floor
            const float over = q.at.z + s.drop;
            float z{};
            if (below(at.x, at.y, s.floorZ + 1.5f, s.floorZ - s.drop - 5.f, 1, z)) at.z = z + over;
        }
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(o, vec(at), FALSE, FALSE, FALSE, -1.f);
        rotate(o, q.pitch, q.roll, s.place.yaw(q.yaw + (q.door >= 0 ? (q.openYaw - q.yaw) * open : 0.f)));
    }
    bool wanted(const Stand &s, const house::Piece &q) const { return !q.indoor || s.rooms || s.edit; }
    /// What build mode leaves out of the picture: the roof, and the floor above the one being worked on.
    bool shown(const Stand &s, const house::Piece &q) const {
        if (!s.edit) return s.whole;
        const auto level = std::uint8_t(ctl_.level);
        if (q.part == house::Part::outside) return true;
        if (q.level > level) return ctl_.roof && !ctl_.plan;
        const bool lid = q.part == house::Part::ceiling || q.part == house::Part::band || q.part == house::Part::lamp;
        return q.level < level || !lid || (ctl_.roof && !ctl_.plan);
    }
    /// Without this piece the house is not whole: everything but what is only to look at.
    static bool needed(const house::Piece &q) {
        using house::Part;
        return q.part == Part::stairs || (q.solid && q.part != Part::outside && q.part != Part::fitting && !q.indoor);
    }
    bool create(Stand &s, std::size_t i, std::uint64_t now) {
        const auto &q = s.house.pieces[i];
        const auto key = house::kitKeys()[q.row];
        if (missing_.contains(key)) return false;
        const auto &name = house::kKit[q.row].name;
        const auto wait = asked_.try_emplace(key).first;
        auto &w = wait->second;
        if (w.last == now) return false; // asked a moment ago: not there yet
        const bool ready = modelReady(key);
        Object o{};
        if (!ready || !spawnObject(key, vec(s.place.world(fv(q.at))), &o) || !o.valid()) {
            if (!w.since || now - w.last > 2000) w.since = now; // nobody wanted it for a while: the wait begins again
            w.last = now;
            if (now - w.since > kModelMs) {
                missing_.insert(key);
                asked_.erase(wait);
                say("SixM builder: model missing: %s (%s)", name, ready ? "spawnObject refused it" : "not loaded after 15 s");
            }
            return false;
        }
        asked_.erase(wait);
        ++objects_;
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(o, TRUE, TRUE);
        ENTITY::FREEZE_ENTITY_POSITION(o, TRUE);
        ENTITY::SET_ENTITY_INVINCIBLE(o, TRUE);
        vh::invoke<void>(0xDE3E9304FE45C512ull, o, TRUE); // SET_DISABLE_FRAG_DAMAGE: panels and panes are fragments; they must not break in one game only
        if (!q.indoor) ENTITY::SET_ENTITY_LOD_DIST(o, 200); // IN-GAME CHECK: theirs is 60 to 100 m
        ENTITY::SET_ENTITY_COLLISION(o, FALSE, FALSE, FALSE);
        s.made[i].obj = o;
        pose(s, i, q.door >= 0 ? std::max(0.f, s.doors[std::size_t(q.door)]) : 0.f);
        s.made[i].seen = true;
        see(s, i);
        if (s.solid && q.solid) ENTITY::SET_ENTITY_COLLISION(o, TRUE, TRUE, FALSE); // a room's things in a house that stands already
        return true;
    }
    void see(Stand &s, std::size_t i) {
        auto &m = s.made[i];
        const auto &q = s.house.pieces[i];
        const bool on = shown(s, q) && !(q.openGone && q.door >= 0 && s.doors[std::size_t(q.door)] > .5f);
        if (!m.obj.valid() || on == m.seen) return;
        ENTITY::SET_ENTITY_VISIBLE(m.obj, on ? TRUE : FALSE);
        m.seen = on;
    }

    // ---- one house ----
    static int doorOf(const Stand &s, const HouseDoorAt &d) {
        for (std::size_t i = 0; i < s.house.doors.size(); ++i) {
            const auto &e = s.house.doors[i];
            if (e.level == d.level && e.at.x == d.x && e.at.y == d.y && e.at.v == (d.v != 0)) return int(i);
        }
        return -1;
    }
    /// Makes a stand the house of `text` at this place; pieces that stay the same keep their objects.
    bool become(Stand &s, std::string_view text, float x, float y, float h, float ground, float floorZ, std::uint64_t now) {
        auto plan = house::parse(text);
        if (!plan) return false;
        auto levels = house::analyse(*plan);
        const float drop = floorZ - ground;
        auto next = house::build(*plan, levels, drop);
        const bool moved = s.place.x != x || s.place.y != y || s.place.h != h || s.floorZ != floorZ;
        const auto keep = houseKeep(s.house.pieces, next.pieces);
        std::vector<Made> made(next.pieces.size());
        for (std::size_t i = 0; i < keep.size(); ++i)
            if (keep[i] >= 0) std::swap(made[i], s.made[std::size_t(keep[i])]);
        for (auto &m : s.made)
            if (m.obj.valid()) s.old.push_back(m.obj);
        s.text = text;
        s.plan = std::move(*plan);
        s.levels = std::move(levels);
        s.house = std::move(next);
        s.made = std::move(made);
        s.stairs.clear();
        for (const auto &t : s.plan.levels[0].stairs)
            for (const auto &c : house::stairCells(t)) s.stairs.push_back(c);
        s.place = HousePlace(x, y, h, floorZ);
        s.floorZ = floorZ;
        s.drop = drop;
        s.doors.assign(s.house.doors.size(), 0.f);
        s.open.assign(s.house.doors.size(), 0);
        s.whole = s.solid = s.waited = false;
        s.since = now;
        if (moved)
            for (std::size_t i = 0; i < s.made.size(); ++i)
                if (s.made[i].obj.valid()) pose(s, i, 0);
        return true;
    }
    void clear(Stand &s) {
        for (auto &m : s.made) drop(m.obj);
        for (auto &o : s.old) drop(o);
        s.old.clear();
        s.house = {};
        s.made.clear();
        s.text.clear();
        s.whole = s.solid = false;
    }
    /// A few more pieces. Returns how many were made; `left` tells whether the budget still has room.
    int grow(Stand &s, int most, std::uint64_t now, perf::Budget &time) {
        int n = 0;
        bool all = true, broken = false;
        for (std::size_t i = 0; i < s.made.size(); ++i) {
            const auto &q = s.house.pieces[i];
            if (s.made[i].obj.valid()) continue;
            if (!wanted(s, q)) continue;
            if (missing_.contains(house::kitKeys()[q.row])) {
                broken = broken || needed(q);
                continue;
            }
            if (n < most && objects_ < kMaxObjects && !time.spent() && create(s, i, now)) ++n;
            else all = all && !needed(q);
        }
        if (objects_ >= kMaxObjects && !fullSaid_) {
            fullSaid_ = true;
            say("SixM builder: %d objects stand, the most this game may have; houses farther away wait", objects_);
        }
        if (broken && !s.edit) { // half a house is worse than none
            say("SixM builder: house %s is not shown: a model it needs is missing", s.lot.c_str());
            clear(s);
            s.refusedUntil = ++s.tries < 3 ? now + kRetryMs : ~0ull; // three times is enough for the log
            return n;
        }
        if (all && !s.whole) {
            s.whole = true;
            for (auto &o : s.old) drop(o);
            s.old.clear();
            for (std::size_t i = 0; i < s.made.size(); ++i) see(s, i);
            if (!s.edit) say("SixM builder: house %s stands: %u pieces in %llu ms", s.lot.c_str(), unsigned(s.made.size()), (unsigned long long)(now - s.since));
        }
        return n;
    }
    /// Solid, once nobody of this game is in the way. Each game looks after its own player.
    void settle(Stand &s) {
        if (!s.whole || s.solid || s.edit) return;
        const Ped me = PLAYER::PLAYER_PED_ID();
        const Vector3 p = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        if (!ok()) return;
        const FVec at = s.place.local({p.x, p.y, p.z - 1.f}); // a ped's origin is a metre over its feet
        const auto &lo = s.house.lo, &hi = s.house.hi;
        const bool in = at.x > lo.x - 3 && at.y > lo.y - 3 && at.x < hi.x + 3 && at.y < hi.y + 3 && at.z > -s.drop - 3 && at.z < hi.z + 1;
        if (in && yes(PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) && ok()) {
            if (!s.waited) say("SixM builder: house %s waits: your car is in it", s.lot.c_str());
            s.waited = true;
            return;
        }
        if (in)
            if (const auto to = houseStandClear(s.levels, s.stairs, at, s.drop)) {
                const FVec w = s.place.world(*to);
                ENTITY::SET_ENTITY_COORDS_NO_OFFSET(me, Vector3{w.x, w.y, w.z + 1.02f}, FALSE, FALSE, FALSE, -1.f);
                say("SixM builder: moved the player onto the floor of house %s", s.lot.c_str());
            }
        s.solid = true;
        for (std::size_t i = 0; i < s.made.size(); ++i)
            if (s.made[i].obj.valid() && s.house.pieces[i].solid) ENTITY::SET_ENTITY_COLLISION(s.made[i].obj, TRUE, TRUE, FALSE);
        for (std::size_t d = 0; d < s.doors.size(); ++d) s.doors[d] = -1; // every door is put where it belongs
    }
    /// The doors on their way: not solid while they move.
    void swing(Stand &s, const HouseLot &lot, float dt) {
        std::fill(s.open.begin(), s.open.end(), std::uint8_t{});
        for (std::uint32_t i = 0; i < lot.openCount && i < lot.open.size(); ++i)
            if (const int d = doorOf(s, lot.open[i]); d >= 0) s.open[std::size_t(d)] = 1;
        for (std::size_t d = 0; d < s.doors.size(); ++d) {
            const float want = s.open[d] ? 1.f : 0.f, was = s.doors[d];
            if (was == want) continue;
            const float step = dt * 1000.f / float(kDoorMs);
            const float now = was < 0 || s.away > 60 ? want : want > was ? std::min(want, was + step) : std::max(want, was - step);
            s.doors[d] = now;
            const float eased = now * now * (3 - 2 * now);
            for (std::size_t i = 0; i < s.made.size(); ++i) {
                const auto &q = s.house.pieces[i];
                if (q.door != int(d) || !s.made[i].obj.valid()) continue;
                pose(s, i, eased);
                see(s, i);
                const bool solid = now == want && !(q.openGone && now > .5f);
                ENTITY::SET_ENTITY_COLLISION(s.made[i].obj, solid ? TRUE : FALSE, solid ? TRUE : FALSE, FALSE);
            }
        }
    }

    // ---- all houses ----
    Stand *find(std::string_view lot) {
        for (auto &s : stands_)
            if (s->lot == lot) return s.get();
        return nullptr;
    }
    const HouseLot *entry(std::string_view lot) const {
        for (std::uint32_t i = 0; i < index_.count && i < index_.lots.size(); ++i)
            if (lot == index_.lots[i].lot) return &index_.lots[i];
        return nullptr;
    }
    static bool sane(HouseLot &l) {
        l.lot[sizeof l.lot - 1] = 0;
        l.openCount = std::min<std::uint32_t>(l.openCount, HouseLot::maxOpen);
        return l.lot[0] && l.w >= 1 && l.d >= 1 && l.w <= house::kLotMax && l.d <= house::kLotMax && std::isfinite(l.x + l.y + l.z + l.h) &&
               std::fabs(l.cell - house::kCell) < .01f; // the kit has one size; a server with another cell gets no houses
    }
    bool readIndex(std::uint64_t now) {
        const auto pid = GetCurrentProcessId();
        if (!indexIn_.available(pid)) return false;
        (void)indexIn_.read(pid, index_); // the writer has it now: the last one is still good
        if (index_.version != 1 || index_.pid != pid || !furnitureFresh(index_.stamp, now, 5000)) return false;
        index_.count = std::min<std::uint32_t>(index_.count, HouseIndex::maxLots);
        index_.ackText[sizeof index_.ackText - 1] = 0;
        return true;
    }
    void send() {
        request_.version = 1;
        request_.pid = GetCurrentProcessId();
        request_.connection = index_.connection;
        requestOut_.write(request_.pid, request_);
    }
    void want(const HouseLot *l) {
        const std::string_view lot = l ? l->lot : "";
        if (lot == request_.wantLot && (!l || l->rev == request_.wantRev) && request_.connection == index_.connection) return;
        std::snprintf(request_.wantLot, sizeof request_.wantLot, "%.*s", int(lot.size()), lot.data());
        request_.wantRev = l ? l->rev : 0;
        send();
    }
    static FVec middle(const HouseLot &l) {
        return HousePlace(l.x, l.y, l.h, l.z).world({float(l.w) * l.cell / 2, float(l.d) * l.cell / 2, 0});
    }
    void removeAll(const char *why) {
        if (building_) stopBuilding(why);
        if (!stands_.empty() || edit_) say("SixM builder: %u houses removed (%s)", unsigned(stands_.size() + (edit_ ? 1 : 0)), why);
        for (auto &s : stands_) clear(*s);
        if (edit_) clear(*edit_);
        stands_.clear();
        edit_.reset();
    }
    /// Which houses stand: those of the index that are near, with the text the client has for them.
    void follow(std::uint64_t now) {
        const Vector3 p = ENTITY::GET_ENTITY_COORDS(PLAYER::PLAYER_PED_ID(), FALSE);
        if (!ok() || !std::isfinite(p.x + p.y)) return;
        const auto away = [&](const HouseLot &l) {
            const FVec m = middle(l);
            return std::hypot(m.x - p.x, m.y - p.y);
        };
        for (auto it = stands_.begin(); it != stands_.end();) {
            auto &s = **it;
            const auto *l = entry(s.lot);
            s.away = l ? away(*l) : 1e9f;
            if (s.away > kGone) {
                clear(s);
                it = stands_.erase(it);
                continue;
            }
            const bool rooms = s.away < (s.rooms ? kRoomsGone : kRooms);
            if (rooms != s.rooms) {
                s.rooms = rooms;
                if (!rooms)
                    for (std::size_t i = 0; i < s.made.size(); ++i)
                        if (s.house.pieces[i].indoor) drop(s.made[i].obj), s.made[i] = {};
            }
            ++it;
        }
        const HouseLot *next = nullptr;
        float closest = 1e9f;
        for (std::uint32_t i = 0; i < index_.count; ++i) {
            auto &l = index_.lots[i];
            if (!sane(l) || !std::isfinite(l.floor) || (edit_ && edit_->lot == l.lot)) continue;
            const float d = away(l);
            auto *s = find(l.lot);
            if ((s && (s->rev == l.rev || now < s->refusedUntil)) || d > kNear || d >= closest) {
                if (s && s->rev == l.rev && s->text.empty() && s->refusedUntil && now >= s->refusedUntil) s->rev = 0, missing_.clear(); // try once more
                continue;
            }
            next = &l, closest = d;
        }
        want(next);
        if (next && textIn_.read(GetCurrentProcessId(), text_) && text_.version == 1 && text_.connection == index_.connection && text_.rev == next->rev &&
            text_.bytes <= sizeof text_.text && std::string_view(text_.lot, strnlen(text_.lot, sizeof text_.lot)) == next->lot) {
            auto *s = find(next->lot);
            if (!s) {
                stands_.push_back(std::make_unique<Stand>());
                s = stands_.back().get();
                s->lot = next->lot;
                s->away = closest;
            }
            s->rev = next->rev;
            s->cell = next->cell;
            s->rooms = closest < kRooms;
            if (!become(*s, {text_.text, text_.bytes}, next->x, next->y, next->h, next->z, next->floor, now)) say("SixM builder: the text of house %s could not be read", s->lot.c_str());
        }
        std::sort(stands_.begin(), stands_.end(), [](const auto &a, const auto &b) { return a->away < b->away; });
        if (objects_ < kMaxObjects) return;
        const auto waits = std::find_if(stands_.begin(), stands_.end(), [](const auto &s) { return !s->text.empty() && !s->whole; });
        if (waits == stands_.end()) return;
        for (auto it = stands_.end(); --it != waits;) // the farthest makes room for a nearer one
            if ((*it)->away > (*waits)->away + 20 && std::any_of((*it)->made.begin(), (*it)->made.end(), [](const Made &m) { return m.obj.valid(); })) {
                clear(**it);
                (*it)->rev = 0;
                break;
            }
    }

    // ---- doors ----
    bool doorPrompt(bool blocked, std::uint64_t now) {
        if (blocked || promptBoard.taken(now)) return false;
        const Ped me = PLAYER::PLAYER_PED_ID();
        const Vector3 p = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        if (!ok() || (yes(PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) && ok())) return false;
        Stand *at = nullptr;
        int which = -1;
        float closest = kDoorReach;
        FVec local{};
        for (auto &s : stands_) {
            if (!s->solid || s->away > 60) continue;
            const FVec l = s->place.local({p.x, p.y, p.z - 1.f});
            for (std::size_t i = 0; i < s->house.doors.size(); ++i) {
                const FVec d = fv(s->house.doors[i].centre) - l;
                if (std::fabs(d.z) > 1.2f || std::hypot(d.x, d.y) >= closest) continue;
                closest = std::hypot(d.x, d.y);
                at = s.get(), which = int(i), local = l;
            }
        }
        const auto *lot = at ? entry(at->lot) : nullptr;
        if (!lot) return false;
        const auto &d = at->house.doors[std::size_t(which)];
        const bool open = at->open[std::size_t(which)] != 0;
        const bool inside = at->levels[0].room.at(int(std::floor(local.x / house::kCell)), int(std::floor(local.y / house::kCell))) >= 0;
        const bool locked = !open && d.outside && lot->locked && !lot->may && !inside;
        const bool said = pressedAt_ && now - pressedAt_ < 2500 && index_.ackSerial == serial_ && index_.ackState >= HouseIndex::refused && index_.ackText[0];
        if (locked) {
            promptRow(nullptr, nullptr, "Locked", 0.885f);
            return true;
        }
        promptRow("E", nullptr, said ? index_.ackText : words::word(open ? words::doorClose : words::doorOpen), 0.885f, said ? 0xFF5D63u : 0xF2F2F2u);
        if (contextKey.pressed && now - pressedAt_ > 400) {
            pressedAt_ = now;
            request_.serial = ++serial_;
            request_.stamp = now;
            std::snprintf(request_.lot, sizeof request_.lot, "%s", at->lot.c_str());
            request_.door = {std::int8_t(d.level), std::int8_t(d.at.x), std::int8_t(d.at.y), std::int8_t(d.at.v)};
            request_.open = !open;
            send();
        }
        return true;
    }

    // ---- build mode ----
    bool readControl(std::uint64_t now) {
        const auto pid = GetCurrentProcessId();
        if (!controlIn_.available(pid)) return false;
        (void)controlIn_.read(pid, ctl_);
        if (ctl_.version != 1 || ctl_.pid != pid || !ctl_.open || !furnitureFresh(ctl_.stamp, now, 1000)) return false;
        ctl_.level = std::min(ctl_.level, 1u);
        ctl_.bytes = std::min<std::uint32_t>(ctl_.bytes, sizeof ctl_.text);
        ctl_.ghostBytes = std::min<std::uint32_t>(ctl_.ghostBytes, sizeof ctl_.ghostText);
        ctl_.litCount = std::min<std::uint32_t>(ctl_.litCount, HouseControl::maxLit);
        ctl_.ghost.cellCount = std::min(ctl_.ghost.cellCount, HouseGhost::maxMarks);
        ctl_.ghost.edgeCount = std::min(ctl_.ghost.edgeCount, HouseGhost::maxMarks);
        ctl_.ghost.itemCount = std::min(ctl_.ghost.itemCount, HouseGhost::maxItems);
        return std::isfinite(ctl_.x + ctl_.y) && std::isfinite(ctl_.lookX + ctl_.lookY + ctl_.wheel);
    }
    FZone zone() const {
        const auto &l = index_.edit;
        FVec m = middle(l);
        m.z = l.z;
        return {m, std::hypot(float(l.w), float(l.d)) * l.cell / 2 + 30.f, 1.f, 70.f};
    }
    void startBuilding(std::uint64_t now) {
        const auto &l = index_.edit;
        building_ = true;
        if (!edit_ || edit_->lot != l.lot) {
            if (edit_) clear(*edit_);
            edit_.reset();
            for (auto it = stands_.begin(); it != stands_.end(); ++it)
                if ((*it)->lot == l.lot) { // the saved house becomes the drawing's: nothing is built twice
                    edit_ = std::move(*it);
                    stands_.erase(it);
                    break;
                }
            if (!edit_) edit_ = std::make_unique<Stand>();
            edit_->lot = l.lot;
            edit_->cell = l.cell;
            edit_->solid = false; // what is new is not solid; what stood keeps its collision, or whoever builds from upstairs would fall
            groundFlags_ = 1;
            ground_.begin(l.w, l.d);
            view_ = {};
            const FVec m = middle(l);
            const HousePlace place(l.x, l.y, l.h, l.z);
            const float across = std::max(float(l.w), float(l.d)) * l.cell;
            const FVec at = place.world({float(l.w) * l.cell / 2, -across * .45f, across * .75f});
            fly_ = {at, wrap180(-l.h), 0};
            fly_.pitch = -std::atan2(at.z - l.z, std::hypot(m.x - at.x, m.y - at.y)) / furnitureDeg;
            free_ = fly_;
            flat_ = false;
        }
        edit_->edit = true;
        textRev_ = 0;
        lookX_ = ctl_.lookX, lookY_ = ctl_.lookY, wheel_ = ctl_.wheel;
        frameAt_ = now;
        const int health = ENTITY::GET_ENTITY_HEALTH(PLAYER::PLAYER_PED_ID());
        health_ = ok() ? health : 0;
        cam_ = CAM::CREATE_CAMERA(0x019286A9u, FALSE); // as the furniture editor's
        if (!ok()) cam_ = -1;
        if (cam_ >= 0) {
            CAM::SET_CAM_ACTIVE(cam_, TRUE);
            aim();
            CAM::RENDER_SCRIPT_CAMS(TRUE, FALSE, 0, TRUE, FALSE, 0);
        }
        say("SixM builder: build mode on at %s (%d x %d cells, %s)", l.lot, l.w, l.d, cam_ >= 0 ? "script camera" : "no script camera");
    }
    void aim() {
        if (cam_ < 0) return;
        CAM::SET_CAM_COORD(cam_, vec(fly_.at), FALSE);
        CAM::SET_CAM_ROT(cam_, Vector3{fly_.pitch * furnitureDeg, 0.f, fly_.yaw * furnitureDeg}, 2, FALSE);
        CAM::SET_CAM_FOV(cam_, 60.f);
    }
    /// Gives the camera back. The drawing stays until the server says build mode is over (update), so a page that hangs for a second, or a
    /// player who is hurt, does not build the house again.
    void stopBuilding(const char *why) {
        if (cam_ >= 0) {
            CAM::SET_CAM_ACTIVE(cam_, FALSE);
            CAM::DESTROY_CAM(cam_, FALSE);
        }
        cam_ = -1;
        CAM::RENDER_SCRIPT_CAMS(FALSE, FALSE, 0, TRUE, FALSE, 0);
        building_ = false;
        view_.camera = 0;
        publish();
        say("SixM builder: build camera off (%s)", why);
    }
    /// Build mode is over: the drawing's pieces become the saved house again, which follows the index from here (its text decides).
    void release() {
        if (!edit_) return;
        auto s = std::move(edit_);
        const auto *l = entry(s->lot);
        if (!l || s->made.empty()) {
            clear(*s);
            return;
        }
        s->edit = s->whole = s->solid = false;
        s->rev = 0; // read again: the pieces that are in the saved house stay
        s->text.clear(); // and until then nothing of the drawing becomes solid
        s->since = GetTickCount64();
        stands_.push_back(std::move(s));
    }
    void publish() {
        view_.version = 1;
        view_.pid = GetCurrentProcessId();
        view_.stamp = GetTickCount64();
        viewOut_.write(view_.pid, view_);
    }
    /// The ground under the lot, 24 points a frame: only the map counts. IN-GAME CHECK: whether flag 1 finds the ground everywhere; when it
    /// finds nothing at all, objects count too, and after that the lot is taken as flat at the height it was made at.
    void measure() {
        const auto &l = index_.edit;
        const HousePlace place(l.x, l.y, l.h, l.z);
        for (int n = 0; n < 24 && !ground_.done(); ++n) {
            float x, y, z;
            ground_.point(ground_.next, x, y);
            const FVec at = place.world({x * l.cell, y * l.cell, 0});
            ground_.put(below(at.x, at.y, l.z + 25.f, l.z - 10.f, groundFlags_, z) ? z : NAN);
        }
        if (!ground_.done() || view_.ready) return;
        const bool none = std::none_of(ground_.z.begin(), ground_.z.end(), [](float z) { return std::isfinite(z); });
        if (none && groundFlags_ == 1) {
            groundFlags_ = 1 | 16;
            ground_.begin(l.w, l.d);
            say("SixM builder: no ground found with the map flag, objects count too");
            return;
        }
        top_ = ground_.judge(view_.blocked, l.z);
        if (none) {
            std::fill(std::begin(view_.blocked), std::end(view_.blocked), 0ull);
            top_ = l.z;
        }
        int blocked = 0;
        for (const auto b : view_.blocked) blocked += std::popcount(b);
        view_.ready = 1;
        view_.blockedRev = ++blockedRev_;
        say("SixM builder: ground of %s: %s, highest %.2f (the lot was made at %.2f), %d of %d cells blocked", l.lot, none ? "NOT FOUND, taken as flat" : "measured", double(top_), double(l.z),
            blocked, l.w * l.d);
    }
    void buildFrame(std::uint64_t now) {
        const auto &l = index_.edit;
        const float dt = std::clamp(float(now - frameAt_) / 1000.f, 0.f, .1f);
        frameAt_ = now;
        const bool flat = ctl_.plan != 0;
        const FZone z = zone();
        if (flat != flat_) {
            flat_ = flat;
            if (flat) {
                free_ = fly_;
                const float high = std::max(float(l.w) / aspect_, float(l.d)) * l.cell * .5f / std::tan(30 * furnitureDeg) * 1.25f;
                fly_ = {z.base + FVec{0, 0, high + std::max(0.f, view_.floor - l.z)}, wrap180(-l.h), -89.f};
            } else fly_ = free_;
        }
        const double dx = ctl_.lookX - lookX_, dy = ctl_.lookY - lookY_, wheel = ctl_.wheel - wheel_;
        lookX_ = ctl_.lookX, lookY_ = ctl_.lookY, wheel_ = ctl_.wheel;
        const float high = std::max(3.f, fly_.at.z - l.z);
        if (flat) { // looking straight down: the right button moves the plan under the cursor
            const float metres = 2 * high * std::tan(30 * furnitureDeg) / 1080.f;
            const FVec r = camRight(fly_.yaw), f = camForward(fly_.yaw, 0);
            fly_.at = clampToZone(z, fly_.at + r * (float(-dx) * metres) + f * (float(dy) * metres) + FVec{0, 0, float(-wheel) * high * .1f});
        } else {
            fly_.look(float(dx), float(dy));
            fly_.at = clampToZone(z, fly_.at + camForward(fly_.yaw, fly_.pitch) * (float(wheel) * 1.5f));
        }
        fly_.step(ctl_.move, ctl_.fast != 0, dt, z, std::clamp(high * .6f, 5.f, 18.f));
        aim();
        if (!view_.ready) measure();
        auto &s = *edit_;
        const float floorZ = (view_.ready ? top_ : l.z) + house::kBaseHeight[s.text.empty() ? 1 : s.plan.base];
        if (ctl_.textRev != textRev_ && ctl_.bytes) {
            textRev_ = ctl_.textRev;
            const std::string_view text(ctl_.text, ctl_.bytes);
            const auto plan = house::parse(text);
            const float at = (view_.ready ? top_ : l.z) + house::kBaseHeight[plan ? plan->base : 1];
            if (plan && (text != s.text || at != s.floorZ)) become(s, text, l.x, l.y, l.h, l.z, at, now);
        } else if (!s.text.empty() && floorZ != s.floorZ) become(s, std::string(s.text), l.x, l.y, l.h, l.z, floorZ, now); // the ground is known now
        for (auto &o : s.old) drop(o); // a drawing changes at once
        s.old.clear();
        for (std::size_t i = 0; i < s.made.size(); ++i) see(s, i);

        std::snprintf(view_.lot, sizeof view_.lot, "%s", l.lot);
        view_.handled = ctl_.serial;
        view_.camera = cam_ >= 0;
        view_.cx = fly_.at.x, view_.cy = fly_.at.y, view_.cz = fly_.at.z;
        view_.yaw = fly_.yaw, view_.pitch = fly_.pitch, view_.fov = 60, view_.aspect = aspect_;
        view_.x = l.x, view_.y = l.y, view_.h = l.h, view_.cell = l.cell;
        view_.floor = s.text.empty() ? floorZ : s.floorZ;
        view_.pieces = std::uint32_t(s.made.size());
        view_.standing = std::uint32_t(std::count_if(s.made.begin(), s.made.end(), [](const Made &m) { return m.obj.valid(); }));
        publish();
        picture(s, l);
    }

    // ---- the drawing over the picture ----
    struct Pen {
        const HudText &hud;
        HouseEye eye;
        HousePlace place;
        float w, h;
        int left{2200}; ///< rectangles this frame
        void rect(float x, float y, float rw, float rh, std::uint32_t rgba) {
            const float x0 = std::round(x), y0 = std::round(y), x1 = std::max(x0 + 1, std::round(x + rw)), y1 = std::max(y0 + 1, std::round(y + rh));
            drawRect(x0 / w, y0 / h, (x1 - x0) / w, (y1 - y0) / h, rgba);
        }
        bool at(FVec local, float &x, float &y) const {
            if (!eye.project(place.world(local), x, y)) return false;
            x *= w, y *= h;
            return true;
        }
        void line(FVec a, FVec b, std::uint32_t rgba, float thick, int most) {
            // The part behind the camera is cut off, not the line.
            const FVec f = camForward(eye.yaw, eye.pitch);
            float da = dot(place.world(a) - eye.at, f), db = dot(place.world(b) - eye.at, f);
            if (da < .3f && db < .3f) return;
            if (da < .3f) a = a + (b - a) * ((.3f - da) / (db - da));
            else if (db < .3f) b = b + (a - b) * ((.3f - db) / (da - db));
            float x0, y0, x1, y1;
            if (left <= 0 || !at(a, x0, y0) || !at(b, x1, y1)) return;
            left -= houseLine(x0, y0, x1, y1, w, h, thick, std::min(most, left), [&](float x, float y, float rw, float rh) { rect(x, y, rw, rh, rgba); });
        }
        void face(FVec a, FVec b, FVec c, FVec d, std::uint32_t rgba, int most = 48) {
            const FVec p[4] = {a, b, c, d};
            float x[4], y[4];
            for (int i = 0; i < 4; ++i)
                if (!at(p[i], x[i], y[i])) return;
            if (left > 0) left -= houseFill(x, y, w, h, 3, std::min(most, left), [&](float rx, float ry, float rw, float rh) { rect(rx, ry, rw, rh, rgba); });
        }
        void outline(FVec a, FVec b, FVec c, FVec d, std::uint32_t rgba, float thick = 2) {
            line(a, b, rgba, thick, 160), line(b, c, rgba, thick, 160), line(c, d, rgba, thick, 160), line(d, a, rgba, thick, 160);
        }
        void word(FVec local, const char *text, std::uint32_t rgb) {
            float x, y;
            if (at(local, x, y)) readable(hud, text, x / w, y / h - .012f, .024f, rgb, 1, 1);
        }
    };
    static constexpr std::uint32_t kGood = 0x5CE68A00u, kBad = 0xFF4A4A00u, kLit = 0xFFD24A00u, kWhite = 0xF2F2F200u;
    void picture(const Stand &s, const HouseLot &l) {
        const HudText &hud = overlayText();
        Pen pen{hud, {fly_.at, fly_.yaw, fly_.pitch, 60, aspect_}, HousePlace(l.x, l.y, l.h, view_.floor), 1 / hud.pixelW(), 1 / hud.pixelH()};
        const float c = l.cell, z = house::kStorey * float(ctl_.level) + .03f, W = float(l.w) * c, D = float(l.d) * c;
        const auto spot = [&](float x, float y, float up = 0) { return FVec{x * c, y * c, z + up}; };
        const auto cells = [&](auto is, std::uint32_t rgba) { // runs of cells as one piece each
            for (int y = -4; y < l.d + 4; ++y)
                for (int x = -4; x < l.w + 4; ++x) {
                    if (!is(x, y)) continue;
                    int k = 1;
                    while (is(x + k, y) && x + k < l.w + 4) ++k;
                    pen.face(spot(float(x), float(y)), spot(float(x + k), float(y)), spot(float(x + k), float(y + 1)), spot(float(x), float(y + 1)), rgba, 24);
                    x += k;
                }
        };
        cells([&](int x, int y) { return x >= 0 && y >= 0 && x < l.w && y < l.d && x < 16 && (view_.blocked[(y * 16 + x) / 64] >> ((y * 16 + x) % 64) & 1); }, 0xE5343466u);
        if (ctl_.litCount) {
            std::set<std::pair<int, int>> lit;
            for (std::uint32_t i = 0; i < ctl_.litCount; ++i)
                if (ctl_.lit[i][0] == int(ctl_.level)) lit.insert({ctl_.lit[i][1], ctl_.lit[i][2]});
            cells([&](int x, int y) { return lit.contains({x, y}); }, kLit | 0x60);
        }
        for (int i = 1; i < l.w; ++i) pen.line({float(i) * c, 0, z}, {float(i) * c, D, z}, kWhite | 0x30, 1, 40);
        for (int i = 1; i < l.d; ++i) pen.line({0, float(i) * c, z}, {W, float(i) * c, z}, kWhite | 0x30, 1, 40);
        pen.outline({0, 0, z}, {W, 0, z}, {W, D, z}, {0, D, z}, kWhite | 0xD0, 3);
        if (ctl_.plan && ctl_.level < s.plan.levels.size())
            for (const auto &w : s.plan.levels[ctl_.level].walls) pen.line(spot(w.x1, w.y1), spot(w.x2, w.y2), kWhite | 0xF0, 4, 160);
        pen.left = std::max(pen.left, 0) + 800; // what is being drawn is never the part left out
        ghost(pen, c, z);
    }
    void ghost(Pen &pen, float c, float z) {
        const auto &g = ctl_.ghost;
        const std::uint32_t rgb = g.ok && !g.gone && g.kind != HouseGhost::erase ? kGood : kBad;
        const auto spot = [&](float x, float y, float up = 0) { return FVec{x * c, y * c, z + up}; };
        const auto wall = [&](float x1, float y1, float x2, float y2, float up = house::kClear) {
            pen.face(spot(x1, y1), spot(x2, y2), spot(x2, y2, up), spot(x1, y1, up), rgb | 0x55);
            pen.line(spot(x1, y1), spot(x2, y2), rgb | 0xFF, 3, 160);
            pen.line(spot(x1, y1, up), spot(x2, y2, up), rgb | 0xFF, 2, 160);
        };
        const auto edge = [&](const HouseDoorAt &e, float from, float to, float low, float high) {
            const float x = float(e.x), y = float(e.y), dx = e.v ? 0.f : 1.f, dy = e.v ? 1.f : 0.f;
            const FVec a = spot(x + dx * from, y + dy * from, low), b = spot(x + dx * to, y + dy * to, low), up{0, 0, high - low};
            pen.face(a, b, b + up, a + up, rgb | 0x70);
            pen.outline(a, b, b + up, a + up, rgb | 0xFF);
        };
        const auto floor = [&](float x, float y, float w, float d) {
            pen.face(spot(x, y), spot(x + w, y), spot(x + w, y + d), spot(x, y + d), rgb | 0x55);
            pen.outline(spot(x, y), spot(x + w, y), spot(x + w, y + d), spot(x, y + d), rgb | 0xFF);
        };
        const auto item = [&](const HouseGhostItem &i) {
            if (house::itemOnEdge(std::uint8_t(i.what))) {
                const float a = i.rz * furnitureDeg, ux = std::cos(a) * .5f, uy = -std::sin(a) * .5f;
                wall(i.x - ux, i.y - uy, i.x + ux, i.y + uy, 1.2f);
                return;
            }
            const bool tree = i.what == house::treePalm || i.what == house::treeOak;
            const float r = i.what == house::path ? .5f : tree ? .4f : .15f;
            floor(i.x - r, i.y - r, 2 * r, 2 * r);
            pen.line(spot(i.x, i.y), spot(i.x, i.y, tree ? 6.f : 1.5f), rgb | 0xFF, 3, 160);
        };
        char size[64];
        const float x1 = float(g.x1), y1 = float(g.y1), x2 = float(g.x2), y2 = float(g.y2);
        switch (g.kind) {
        case HouseGhost::room:
            wall(x1, y1, x2, y1), wall(x2, y1, x2, y2), wall(x2, y2, x1, y2), wall(x1, y2, x1, y1);
            std::snprintf(size, sizeof size, "%.0f x %.0f m", double(std::fabs(x2 - x1) * c), double(std::fabs(y2 - y1) * c));
            pen.word(spot((x1 + x2) / 2, (y1 + y2) / 2, 1), size, rgb >> 8);
            break;
        case HouseGhost::wall:
            wall(x1, y1, x2, y2);
            std::snprintf(size, sizeof size, "%.0f m", double(std::hypot(x2 - x1, y2 - y1) * c));
            pen.word(spot((x1 + x2) / 2, (y1 + y2) / 2, house::kClear + .4f), size, rgb >> 8);
            break;
        case HouseGhost::erase:
            if (g.x1 != g.x2 || g.y1 != g.y2) wall(x1, y1, x2, y2);
            for (std::uint32_t i = 0; i < g.edgeCount; ++i) edge(g.edges[i], 0, 1, 0, house::kClear);
            for (std::uint32_t i = 0; i < g.itemCount; ++i) item(g.items[i]);
            [[fallthrough]];
        case HouseGhost::cells:
            for (std::uint32_t i = 0; i < g.cellCount; ++i) pen.face(spot(g.marks[i][0], g.marks[i][1]), spot(float(g.marks[i][0] + 1), g.marks[i][1]), spot(float(g.marks[i][0] + 1), float(g.marks[i][1] + 1)), spot(g.marks[i][0], float(g.marks[i][1] + 1)), rgb | 0x55, 16);
            break;
        case HouseGhost::porch:
            floor(x1, y1, x2, y2);
            std::snprintf(size, sizeof size, "%.0f x %.0f m", double(x2 * c), double(y2 * c));
            pen.word(spot(x1 + x2 / 2, y1 + y2 / 2, .6f), size, rgb >> 8);
            break;
        case HouseGhost::stairs: {
            const float dx = float(house::kDx[g.x2 & 3]), dy = float(house::kDy[g.x2 & 3]), n = float(g.y2);
            floor(std::min(x1, x1 + dx * (n - 1)), std::min(y1, y1 + dy * (n - 1)), dx ? n : 1, dy ? n : 1);
            const float mx = x1 + .5f, my = y1 + .5f;
            pen.line(spot(mx, my), spot(mx + dx * (n - 1), my + dy * (n - 1), house::kStorey), rgb | 0xFF, 3, 160); // the way up
            break;
        }
        case HouseGhost::opening: {
            const bool full = g.what == house::doorDouble || g.what == house::doorFrench || g.what == house::doorSliding || g.what == house::doorGarage || g.what == house::windowPicture || g.what == house::windowSliding;
            const bool low = house::isDoor(std::uint8_t(g.what)) || g.what == house::windowPicture || g.what == house::windowTall || g.what == house::windowNarrow;
            for (std::uint32_t i = 0; i < g.edgeCount; ++i) edge(g.edges[i], full ? .03f : .55f, full ? .97f : .95f, low ? 0.f : 1.f, low && !house::isDoor(std::uint8_t(g.what)) ? 3.f : 2.25f);
            break;
        }
        case HouseGhost::closet: {
            const float in = (g.side ? .25f : -.25f), x = float(g.edge.x), y = float(g.edge.y);
            if (g.edge.v) floor(in > 0 ? x : x + in, y + .2f, .25f, .6f);
            else floor(x + .2f, in > 0 ? y : y + in, .6f, .25f);
            break;
        }
        case HouseGhost::item:
            for (std::uint32_t i = 0; i < g.itemCount; ++i) item(g.items[i]);
            break;
        case HouseGhost::plan: {
            const std::string_view text(ctl_.ghostText, ctl_.ghostBytes);
            if (text != ghostText_) {
                ghostText_ = text;
                ghostWalls_.clear();
                if (const auto plan = house::parse(text)) ghostWalls_ = plan->levels[0].walls;
            }
            for (const auto &w : ghostWalls_) wall(w.x1, w.y1, w.x2, w.y2);
            break;
        }
        default: break;
        }
    }
    /// Hurt or dead: the player needs their own eyes.
    bool hurt(const CharacterCapture &capture, std::uint64_t now) {
        const int health = ENTITY::GET_ENTITY_HEALTH(capture.last);
        if (!ok()) return now < hurtUntil_;
        if (building_ && health < health_) hurtUntil_ = now + kHurtMs;
        health_ = health;
        return now < hurtUntil_ || health <= 0;
    }

  public:
    /// Each callback tick: what the client says, which houses stand.
    void update(const CharacterCapture &capture) {
        if (!started_) {
            started_ = true;
            off_ = ownFlag(L"sixm-builder.off");
            if (off_) logLine("SixM builder: houses are switched off (sixm-builder.off)");
        }
        if (off_) return;
        const auto now = GetTickCount64();
        const bool was = live_, here = readIndex(now) && capture.available;
        if (here) aliveAt_ = now;
        // A moment without the player (a respawn, a loading screen) takes no house away from around them.
        live_ = here || (was && now - aliveAt_ < kGraceMs);
        if (!live_) {
            if (was) removeAll("left the server or the player is gone");
            return;
        }
        if (!here) return;
        if (!was) say("SixM builder: the server has houses here (%u near)", index_.count);
        if (index_.building && !sane(index_.edit)) {
            if (!building_ && textRev_ != ~0ull) say("SixM builder: this lot cannot be built on: cells of %.2f m, the pieces need %.2f", double(index_.edit.cell), double(house::kCell));
            textRev_ = ~0ull;
            index_.building = 0;
        }
        if (edit_ && (!index_.building || edit_->lot != index_.edit.lot)) {
            if (building_) stopBuilding("build mode is over");
            release();
        }
        follow(now);
    }
    /// Each frame while it returns true.
    bool frame(const CharacterCapture &capture, bool keysBlocked) {
        const auto now = GetTickCount64();
        sweep(24);
        if (off_ || !live_) return !trash_.empty();
        {
            DWORD pid{};
            const HWND fg = GetForegroundWindow();
            GetWindowThreadProcessId(fg, &pid);
            if (pid == GetCurrentProcessId()) window_ = fg;
            RECT r{};
            if (window_ && GetClientRect(window_, &r) && r.bottom > r.top) aspect_ = float(r.right - r.left) / float(r.bottom - r.top);
        }
        const bool page = index_.building && readControl(now) && capture.available, stop = page && hurt(capture, now);
        if (page && !stop && !building_) startBuilding(now);
        if (building_ && (!page || stop)) stopBuilding(stop ? "the player was hurt" : "the page closed");
        if (!capture.available) return true; // the moment of grace (update): everything stays as it is
        perf::Budget time(building_ ? 3.0 : 1.5);
        if (building_) {
            buildFrame(now);
            grow(*edit_, 16, now, time);
        }
        bool busy = building_ || !trash_.empty();
        const float dt = std::clamp(float(now - (swungAt_ ? swungAt_ : now)) / 1000.f, 0.f, .1f);
        swungAt_ = now;
        int most = building_ ? 1 : 4;
        for (auto &s : stands_) {
            if (s->text.empty()) continue;
            const bool room = objects_ < kMaxObjects;
            if (most > 0 && !time.spent()) most -= grow(*s, most, now, time);
            settle(*s);
            busy = busy || (room && !s->solid);
            const auto *l = entry(s->lot);
            if (s->solid && l && s->rev == l->rev) {
                swing(*s, *l, dt);
                busy = busy || s->away < 30;
            }
        }
        if (!building_) busy = doorPrompt(keysBlocked, now) || busy;
        return busy;
    }
};
