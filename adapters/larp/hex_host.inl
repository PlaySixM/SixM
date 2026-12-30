// The hexlord, the game side (shared/hex_power.hpp, hex_records.hpp, docs/developers/POWERS.md). Included by
// vicehook_callback.cpp on the ViceHook script fiber, after the other powers' hosts and arena_host.inl.
//   * the local player's keys: Q held is the power wheel, R uses the chosen power, Q with a number uses that one at once
//     (hex_wheel.hpp; IN-GAME CHECK, keyboard and mouse only so far).
//   * everybody near who is one: glowing hands and the circle under them, bolts, wards, cages, gates, storms, banishings
//     (hex_draw.hpp), all from the server's word (HexShownV1, HexEventsV1). Nobody sees more or less than the others.
//   * what only one game can do: this player steps through its own gate and is safe in its own ward; people and cars this
//     game runs are kept in a cage and pushed by a bolt.
// Nothing here decides that somebody was hit. Drawn on the overlay, which has no depth: what stands before a thing is found
// with a few looks a frame, and the player's own body is left free (power_beam_view.hpp).
// UNPROVEN (docs/TECHNICAL_UNKNOWNS.md): IS_BULLET_IN_AREA for what street people shoot at a ward; the mouse read from the
// look controls while they are taken from the camera. A native that does not return is off for the session with one line.
class HexHost {
    using V3 = hexdraw::V3;
    static constexpr uint64_t kPtfxLoaded = 0x6EC70A299A448D0Dull;  // HAS_NAMED_PTFX_ASSET_LOADED(Hash)
    static constexpr uint64_t kUsePtfx = 0x3DCB22ED5EF24F80ull;     // USE_PARTICLE_FX_ASSET(Hash)
    static constexpr uint64_t kLoopOn = 0x5841BD5608DDAE5Full;      // looped particle on an entity
    static constexpr uint64_t kStopLoop = 0xF774ECC4DD68F0C5ull;    // STOP_PARTICLE_FX_LOOPED(int, BOOL)
    static constexpr uint64_t kLight = 0xF206D80B2D261FB3ull;       // DRAW_LIGHT_WITH_RANGE
    static constexpr uint64_t kShake = 0xAFADFAD6264CE4B9ull;       // SHAKE_GAMEPLAY_CAM(Hash, float)
    static constexpr uint64_t kSetCoords = 0x53E25C7ADC65CCAEull;   // SET_ENTITY_COORDS_NO_OFFSET
    static constexpr uint64_t kSetVelocity = 0x91692E90E3664484ull; // SET_ENTITY_VELOCITY(E, Vector3)
    static constexpr uint64_t kBullet = 0x788D286139AD02CFull;      // IS_BULLET_IN_AREA(Vector3, float, BOOL)
    static constexpr uint32_t kCore = 0xC27BFEA1u;                  // the particle asset that is always loaded
    static constexpr float pi = std::numbers::pi_v<float>;
    static constexpr std::size_t maxBolts = 24, maxSparks = 6, looksAFrame = 4;
    static constexpr ULONGLONG lateMs = 1500;  ///< an effect older than this is not shown; what it did still is

    std::set<uint64_t> off_;
    static void say(const std::string &s) { logLine(("SixM powers: " + s).c_str()); }
    static bool yes(BOOL v) { return (uint32_t(v) & 0xFF) != 0; }
    static bool finite(const Vector3 &v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
    static bool gameInFront() {
        DWORD pid{};
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        return pid == GetCurrentProcessId();
    }
    static Vector3 vec(V3 p) { return Vector3{p.x, p.y, p.z}; }
    static Vec3f v3f(V3 p) { return {p.x, p.y, p.z}; }
    bool usable(uint64_t hash) const { return !off_.contains(hash); }
    bool worked(uint64_t hash, const char *name) {
        if (returned()) return true;
        if (off_.insert(hash).second) say(std::string(name) + " did not return; not used again this session");
        return false;
    }
    static std::optional<V3> coords(const Entity &e) {
        const Vector3 v = ENTITY::GET_ENTITY_COORDS(e, FALSE);
        if (!returned() || !finite(v)) return std::nullopt;
        return V3{v.x, v.y, v.z};
    }
    static V3 along(float heading, float pitch) { return {-std::sin(heading) * std::cos(pitch), std::cos(heading) * std::cos(pitch), std::sin(pitch)}; }

    // ---- the channels ---------------------------------------------------------------------------------------------------
    HeldChannel<HexShownV1> shownIn_;
    HeldChannel<HexEventsV1> eventsIn_;
    RecordChannel<HexAsksV1> out_;
    bool outTried_{}, outOpen_{};
    HexShownV1 r_{};
    HexEventsV1 e_{};
    HexAsksV1 asks_{};
    HexEventReader reader_;
    std::vector<HexThing> made_;  ///< test builds: shown here without a server

    // ---- pictures -------------------------------------------------------------------------------------------------------
    struct Paint {
        std::uint32_t rgb{};
        int core{-1}, glow{-1}, shell{-1}, next{};
        std::array<int, hexpaint::spiralFrames> spiral{};
        bool failed{};
        static constexpr int pictures = 3 + hexpaint::spiralFrames;
    };
    std::vector<Paint> paints_;
    static int picture(const std::string &name, const std::function<hud::Image()> &make) {
        const char *local = std::getenv("LOCALAPPDATA");
        if (!local || !*local) return -1;
        std::error_code ec;
        const auto dir = std::filesystem::path(local) / "SixM" / "hud";
        std::filesystem::create_directories(dir, ec);
        const auto path = dir / name;
        if (!std::filesystem::exists(path, ec)) {
            const auto bytes = hud::encodePng(make());
            std::ofstream out(path, std::ios::binary);
            out.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
            if (!out) return -1;
        }
        const auto utf8 = path.u8string();
        return createTexture(reinterpret_cast<const char *>(utf8.c_str()));
    }
    /// The set of that colour, or the nearest: a picture is never given back, so there are four sets at most. One picture is
    /// made a frame; a set whose pictures are not there yet draws with rectangles.
    int paintFor(std::uint32_t rgb) {
        const auto off = [rgb](const Paint &p) {
            int d = 0;
            for (const int s : {16, 8, 0}) d += std::abs(int(p.rgb >> s & 0xFF) - int(rgb >> s & 0xFF));
            return d;
        };
        int best = -1;
        for (std::size_t i = 0; i < paints_.size(); ++i) if (best < 0 || off(paints_[i]) < off(paints_[std::size_t(best)])) best = int(i);
        if (paints_.size() < 4 && (best < 0 || off(paints_[std::size_t(best)]) > 0)) {
            Paint p;
            p.rgb = rgb;
            p.spiral.fill(-1);
            paints_.push_back(p);
            return int(paints_.size()) - 1;
        }
        return best;
    }
    void paintNext() {
        for (auto &p : paints_) {
            if (p.next >= Paint::pictures || p.failed) continue;
            const std::string end = "-v1-" + hex::glowText(p.rgb) + ".png";
            const std::uint32_t bright = hexdraw::coreOf(p.rgb);
            int id = -1;
            if (p.next == 0) id = p.core = picture("hex-core" + end, [&] { return hud::softSpot(0xFFFFFF, bright, .55f); });
            else if (p.next == 1) id = p.glow = picture("hex-glow" + end, [&] { return hud::softSpot(hexdraw::mix(p.rgb, 0xFFFFFF, .25f), p.rgb, .5f); });
            else if (p.next == 2) id = p.shell = picture("hex-ward" + end, [&] { return hexpaint::shell(p.rgb); });
            else {
                const int f = p.next - 3;
                id = p.spiral[std::size_t(f)] = picture("hex-gate" + std::to_string(f) + end, [&] { return hexpaint::spiral(p.rgb, f); });
            }
            if (id < 0) p.failed = true, say("the pictures of the spells did not load; they are drawn with squares");
            ++p.next;
            return;
        }
    }

    // ---- the pen of hex_draw.hpp ------------------------------------------------------------------------------------------
    struct Pen {
        ArenaHost::Pen &p;
        HexHost &host;
        const std::vector<BodyAxes> &bodies;
        float focal{};           ///< pixels a metre takes at one metre, on a screen 1080 high
        const Paint *paint{};
        std::uint32_t rgb{hex::defaultGlow};
        int lights{hexdraw::frameLights};
        int left() const { return p.left; }
        V3 eye() const { return p.eye(); }
        float px(V3 at, float metres) const { return metres * focal / std::max(hexdraw::length(at - eye()), .5f); }
        bool hides(V3 q) const {
            const V3 e = eye();
            for (const auto &b : bodies) if (bodyHides(b, {e.x, e.y, e.z}, {q.x, q.y, q.z})) return true;
            return false;
        }
        void colour(std::uint32_t c) { rgb = c; const int i = host.paintFor(c); paint = i < 0 ? nullptr : &host.paints_[std::size_t(i)]; }
        void line(V3 a, V3 b, std::uint32_t c, float pixels, int most) { p.line(a, b, c, pixels, most); }
        void image(int id, float x, float y, float w, float h, float opacity, std::uint32_t c) {
            if (p.left <= 0 || opacity < .02f || x + w / 2 < 0 || y + h / 2 < 0 || x - w / 2 > p.w || y - h / 2 > p.h) return;
            --p.left;
            opacity = std::min(opacity, 1.f);
            if (id >= 0) drawImage(id, (x - w / 2) / p.w, (y - h / 2) / p.h, w / p.w, h / p.h, opacity);
            else drawRect((x - w / 8) / p.w, (y - h / 8) / p.h, w / 4 / p.w, h / 4 / p.h, hexdraw::rgba(c, opacity * .3f));
        }
        void glow(V3 at, float metres, float opacity, bool core) {
            float x, y;
            if (!p.at(at, x, y)) return;
            const float size = std::clamp(px(at, metres) * p.h / 1080, 2.f, p.h * .9f);
            image(paint ? core ? paint->core : paint->glow : -1, x, y, size, size, opacity, core ? hexdraw::coreOf(rgb) : rgb);
        }
        void shell(V3 at, float radius, float opacity) {
            float x, y;
            const float d = hexdraw::length(at - eye());
            if (d < radius * 1.08f || !p.at(at, x, y)) return;  // from inside there is nothing to see
            const float size = 2 * radius * focal / std::sqrt(d * d - radius * radius) * p.h / 1080;
            if (paint && paint->shell >= 0) image(paint->shell, x, y, size, size, opacity, rgb);
        }
        void spiral(V3 at, float heading, float halfWide, float halfHigh, float turn, float opacity) {
            const V3 side{std::cos(heading) * halfWide, std::sin(heading) * halfWide, 0};
            float x, y, x0, y0, x1, y1;
            if (!p.at(at, x, y) || !p.at(at - side, x0, y0) || !p.at(at + side, x1, y1)) return;
            const float h = 2 * px(at, halfHigh) * p.h / 1080, w = std::max(std::abs(x1 - x0), h * .05f);
            const int f = int(turn * 3 * hexpaint::spiralFrames) % hexpaint::spiralFrames;
            image(paint ? paint->spiral[std::size_t(f)] : -1, x, y, w, std::min(h, p.h * 3), opacity, rgb);
        }
        void light(V3 at, std::uint32_t c, float range, float strength) {
            if (lights <= 0 || strength < .05f || !host.usable(kLight)) return;
            --lights;
            GRAPHICS::DRAW_LIGHT_WITH_RANGE(vec(at), int(c >> 16 & 0xFF), int(c >> 8 & 0xFF), int(c & 0xFF), range, strength);
            (void)host.worked(kLight, "DRAW_LIGHT_WITH_RANGE");
        }
    };

    // ---- what stands before a thing ------------------------------------------------------------------------------------------
    struct Look { V3 at; bool *hidden; Ped through; float slack; };
    std::vector<Look> looks_;
    std::size_t lookNext_{};
    static bool looksHidden(PowersHost &powers, V3 cam, V3 at, const Ped &through, float slack) {
        const auto wall = powers.see(v3f(cam), v3f(at), through);
        return wall && *wall < hexdraw::length(at - cam) - slack;
    }

    // ---- the heroes near -----------------------------------------------------------------------------------------------------
    struct Hero {
        Ped ped{};
        V3 at{};
        float heading{}, ground{}, circle{}, power{};
        ULONGLONG groundAt{}, actUntil{};
        int bone[2]{-1, -1};
        bool here{}, hidden{}, bonesAsked{};
        std::uint32_t glow{hex::defaultGlow};
        hexdraw::Ward ward;
        bool warded{};
        ULONGLONG handsSaid{};
    };
    std::map<uint64_t, Hero> heroes_;  ///< by player entity; 0: the local player
    bool pedOf(uint64_t who, const RemoteReservations &remotes, Ped &ped) const {
        if (!who) {
            ped = PLAYER::PLAYER_PED_ID();
            return returned() && ped.valid();
        }
        uint64_t ticket{}, model{};
        Vector3 at{};
        return remotes.replicaOf(who, ticket, at, model) && ticket && RemoteReservations::replicaHandle(ticket, ped) == 1;
    }
    bool bonesSaid_{};
    /// Both hands: from our own pose while it is shown, else the game's bones, else beside the body.
    std::array<V3, 2> handsOf(uint64_t who, Hero &h, const PowersHost &powers, bool near_) {
        const float c = std::cos(h.heading), s = std::sin(h.heading);
        const auto out = [&](float x, float y, float z) { return V3{h.at.x + x * c - y * s, h.at.y + x * s + y * c, h.at.z + z}; };
        if (near_ && powers.bones(who))
            if (const auto p = powers.palms(who)) return {out((*p)[0].x, (*p)[0].y, (*p)[0].z), out((*p)[1].x, (*p)[1].y, (*p)[1].z)};
        if (near_) {
            if (!std::exchange(h.bonesAsked, true)) {
                static constexpr const char *names[]{"skel_l_hand", "skel_r_hand"};
                for (int i = 0; i < 2; ++i) {
                    h.bone[i] = ENTITY::GET_ENTITY_BONE_INDEX_BY_NAME(h.ped, int(anim::joaat(names[i])));
                    if (!returned()) h.bone[i] = -1;
                }
            }
            std::array<V3, 2> got{};
            bool good = h.bone[0] >= 0 && h.bone[1] >= 0;
            for (int i = 0; good && i < 2; ++i) {
                const Vector3 v = ENTITY::GET_WORLD_POSITION_OF_ENTITY_BONE(h.ped, h.bone[i]);
                got[std::size_t(i)] = {v.x, v.y, v.z};
                const float d = hexdraw::length(got[std::size_t(i)] - h.at);
                good = returned() && finite(v) && d > .12f && d < 1.6f;  // a bone the game does not find reads as the body's place
            }
            if (!std::exchange(bonesSaid_, true)) say(good ? "hand bones found" : "no hand bones; the hands glow beside the body");
            if (good) return got;
        }
        return {out(-.33f, .06f, -.02f), out(.33f, .06f, -.02f)};
    }

    // ---- things that stand ----------------------------------------------------------------------------------------------------
    struct Standing {
        HexThing t{};
        ULONGLONG ended{};       ///< 0: it stands
        bool listed{}, broken{}, stepped{};
        hexdraw::Cage cage;
        int measured{};          ///< of the cage's foot
        std::array<bool, 2> hidden{};
        float floor[2]{};        ///< of a gate's two ends
        bool floorKnown{};
    };
    std::map<uint64_t, Standing> things_;
    struct LiveBolt {
        HexEvent e{};
        ULONGLONG at{};          ///< it leaves the hand
        hexdraw::Bolt b;
        bool looked{}, did{};
    };
    std::vector<LiveBolt> bolts_;
    struct Sparks { int fx{}; ULONGLONG until{}; };
    std::vector<Sparks> sparks_;
    void sparkle(const Entity &on, ULONGLONG until) {
        if (sparks_.size() >= maxSparks || !usable(kPtfxLoaded) || !usable(kUsePtfx) || !usable(kLoopOn) || !usable(kStopLoop)) return;
        const BOOL loaded = vh::invoke<BOOL>(kPtfxLoaded, kCore);
        if (!worked(kPtfxLoaded, "HAS_NAMED_PTFX_ASSET_LOADED") || !yes(loaded)) return;
        vh::invoke<void>(kUsePtfx, kCore);
        if (!worked(kUsePtfx, "USE_PARTICLE_FX_ASSET")) return;
        const int fx = vh::invoke<int>(kLoopOn, uint32_t(anim::joaat("ent_amb_electric_crackle")), on, Vector3{}, Vector3{}, .8f, FALSE, FALSE, FALSE, FALSE, 0);
        if (worked(kLoopOn, "START_PARTICLE_FX_LOOPED_ON_ENTITY") && fx) sparks_.push_back({fx, until});
    }
    void stopSparks(ULONGLONG now, bool all = false) {
        std::erase_if(sparks_, [&](const Sparks &s) {
            if (!all && now < s.until) return false;
            if (usable(kStopLoop)) {
                vh::invoke<void>(kStopLoop, s.fx, FALSE);
                (void)worked(kStopLoop, "STOP_PARTICLE_FX_LOOPED");
            }
            return true;
        });
    }
    /// Where a body named by the server is now, on this screen.
    std::optional<V3> bodyAt(uint64_t entity, power::BodyKind kind, bool mine, const RemoteReservations &remotes, NpcHost &npcs, StrongCars &cars, Entity *out = nullptr) {
        Entity body{};
        Ped ped{};
        Vehicle car{};
        if (kind == power::BodyKind::car) { if (cars.shownCar(entity, car)) body = car; }
        else if (kind == power::BodyKind::player) { if (pedOf(mine ? 0 : entity, remotes, ped)) body = ped; }
        else if (npcs.shownPed(entity, ped)) body = ped;
        if (!body.valid()) return std::nullopt;
        if (out) *out = body;
        return coords(body);
    }

    // ---- the local player ----------------------------------------------------------------------------------------------------
    HexWheel wheel_;
    hex::Energy energy_;
    std::uint64_t energyAt_{};
    std::array<ULONGLONG, hex::spells> asked_{};  ///< until the server's word: not again before then
    ULONGLONG faceUntil_{}, keysAt_{}, wheelTest_{}, usedAt_{};
    float faceTo_{};
    V3 stood_{};
    POINT cursor_{};
    bool cursorKnown_{}, mouseSaid_{};
    std::string wheelKey_{"Q"}, useKey_{"R"};
    static const char *nameOf(hex::Spell s) {
        constexpr const char *names[]{"", "Bolt", "Ward", "Cage", "Gate", "Storm", "Banish"};
        return std::size_t(s) < std::size(names) ? names[std::size_t(s)] : "";
    }
    static const char *lineOf(hex::Spell s) {
        constexpr const char *lines[]{"", "Lightning from your hand. Jumps to two more", "A ball of light around you takes the hits", "A ring of light holds people and cars",
                                      "Step through to where you look", "Lightning from the sky where you look", "Sends a person of the street away"};
        return std::size_t(s) < std::size(lines) ? lines[std::size_t(s)] : "";
    }
    static power::Act actOf(hex::Spell s) {
        constexpr power::Act acts[]{power::Act::none, power::Act::cast, power::Act::ward, power::Act::cage, power::Act::gate, power::Act::storm, power::Act::gate};
        return std::size_t(s) < std::size(acts) ? acts[std::size_t(s)] : power::Act::none;
    }
    static float contactOf(hex::Spell s) {  // as the movements are drawn (shared/hero_moves.hpp)
        constexpr float at[]{0, .16f, .30f, .40f, .35f, .55f, .35f};
        return std::size_t(s) < std::size(at) ? at[std::size_t(s)] : 0;
    }
    ULONGLONG readyAt(hex::Spell s) const {
        const auto i = hex::slotOf(s);
        return std::max<ULONGLONG>(r_.readyAt[i], asked_[i]);
    }
    std::uint32_t ask(hex::Spell s, V3 at, float heading, float pitch, V3 to, float amount = 0) {
        HexAsk a{};
        a.spell = uint8_t(s);
        a.x = at.x, a.y = at.y, a.z = at.z, a.heading = heading, a.pitch = pitch;
        a.tx = to.x, a.ty = to.y, a.tz = to.z, a.amount = amount;
        asks_.add(a);
        return asks_.last;
    }
    /// What the middle of the screen is on, within `range` of the player.
    std::optional<V3> aimedAt(PowersHost &powers, const Ped &me, V3 at, float range, float &heading, float &pitch) {
        const auto cam = powers.viewedFrom();
        const Vector3 rot = CAM::GET_GAMEPLAY_CAM_ROT(2);
        if (!cam || !returned() || !finite(rot)) return std::nullopt;
        const V3 look = along(rot.z, rot.x), from{cam->x, cam->y, cam->z}, chest = at + V3{0, 0, hex::handM};
        const V3 start = from + look * std::max(0.f, hexdraw::dot(chest - from, look));
        const float reach = std::max(1.f, range - hexdraw::length(start - chest) - .5f);
        const V3 to = start + look * powers.see(v3f(start), v3f(start + look * reach), me).value_or(reach);
        const V3 way = to - chest;
        heading = hexdraw::length(way) > .5f ? std::atan2(-way.x, way.y) : rot.z;
        pitch = std::atan2(way.z, std::hypot(way.x, way.y));
        return to;
    }
    /// The floor at or under an aimed point, a step back from the wall it may be on.
    std::optional<V3> floorAt(PowersHost &powers, const Ped &me, V3 from, V3 to, float back, float down) {
        const V3 flat{to.x - from.x, to.y - from.y, 0};
        const float d = hexdraw::length(flat);
        if (d > back + .5f) to = to - flat * (back / d);
        const V3 above = to + V3{0, 0, 1.2f};
        const auto below = powers.ground(v3f(above), down, me);
        if (!below) return std::nullopt;
        return above - V3{0, 0, *below};
    }
    static std::string secondsLeft(ULONGLONG until, ULONGLONG now) { return std::to_string((until > now ? until - now + 999 : 0) / 1000) + " s"; }
    void refuse(hex::Spell s, const std::string &why, const std::string &hint, PowersHost &powers, ULONGLONG now) {
        say(std::string(nameOf(s)) + " refused: " + why);
        if (!hint.empty()) powers.hint(hint, now);
    }
    void use(hex::Spell s, const CharacterCapture &capture, PowersHost &powers, ULONGLONG now) {
        if (s == hex::Spell::none || !(r_.powers & hex::bitOf(s))) return;
        const Ped me = PLAYER::PLAYER_PED_ID();
        const auto is = [](BOOL v) { return yes(v) && returned(); };
        if (!returned() || !(me == capture.last)) return refuse(s, "the player's body is changing", "", powers, now);
        const char *cannot = is(ENTITY::IS_ENTITY_DEAD(me)) ? "dead" : is(PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) ? "in a vehicle" : is(PED::IS_PED_RAGDOLL(me)) ? "knocked over" : nullptr;
        if (cannot) return refuse(s, cannot, "", powers, now);
        if (is(PED::IS_PED_SWIMMING(me))) return refuse(s, "swimming", "Not in the water", powers, now);
        if (powers.holding()) return refuse(s, "the hands are full", "Throw it or put it down first", powers, now);
        const auto at = coords(me);
        if (!at) return refuse(s, "the game gave no place", "", powers, now);
        const auto mine = heroes_.find(0);
        const bool away = s == hex::Spell::ward && mine != heroes_.end() && mine->second.warded && mine->second.ward.endMs < 0;  // put away: always
        if (!away) {
            if (const auto ready = readyAt(s); now < ready) return refuse(s, "too soon", std::string(nameOf(s)) + " again in " + secondsLeft(ready, now), powers, now);
            if (energy_.at(now) < hex::costOf(s)) return refuse(s, "no energy", "Not enough energy", powers, now);
        }
        constexpr float ranges[]{0, hex::boltRangeM, hex::boltRangeM, hex::cageRangeM, hex::gateRangeM, hex::stormRangeM, hex::banishRangeM};
        float heading{}, pitch{};
        auto to = aimedAt(powers, me, *at, ranges[std::size_t(s)], heading, pitch);
        if (!to) return refuse(s, "no aim", "", powers, now);
        if (s == hex::Spell::gate) {
            to = floorAt(powers, me, *at, *to, .9f, 60.f);
            if (!to) return refuse(s, "no ground there", "Nothing to stand on there", powers, now);
            if (powers.see(v3f(*to + V3{0, 0, .3f}), v3f(*to + V3{0, 0, 1.9f}), me)) return refuse(s, "no room there", "No room there", powers, now);
            if (hexdraw::length(*to - *at) < hex::gateLeastM) return refuse(s, "too near", "Look farther away", powers, now);
        } else if (s == hex::Spell::cage || s == hex::Spell::storm) {
            to = floorAt(powers, me, *at, *to, .3f, 60.f);
            if (!to) return refuse(s, "no ground there", "No ground there", powers, now);
        }
        if (!away) powers.begins(actOf(s), contactOf(s)), powers.aimAct(0, heading, pitch);
        const auto serial = ask(s, *at, heading, pitch, *to);
        asked_[hex::slotOf(s)] = now + 600;
        usedAt_ = now, faceUntil_ = away ? 0 : now + 450, faceTo_ = heading;
        powerGate.used(now);
        char line[200];
        std::snprintf(line, sizeof line, "%s%s asked=%u at %.1f %.1f %.1f, %.1f m away", nameOf(s), away ? " put away" : "", serial, to->x, to->y, to->z, hexdraw::length(*to - *at));
        say(line);
    }
    /// Standing, the player turns to where the spell goes.
    void face(const Ped &ped, V3 at, float dt, ULONGLONG now) {
        const float speed = dt > 0 ? std::hypot(at.x - stood_.x, at.y - stood_.y) / dt : 0;
        stood_ = at;
        if (now >= faceUntil_ || powerGate.local || speed > .8f || dt <= 0) return;
        const float is = ENTITY::GET_ENTITY_HEADING(ped);
        if (!returned() || !std::isfinite(is)) return;
        ENTITY::SET_ENTITY_HEADING(ped, is + std::remainder(faceTo_ - is, 2 * pi) * (1 - std::exp(-dt / .06f)));
        (void)returned();
    }
    static void take(const char *control) { PAD::DISABLE_CONTROL_ACTION(0, Hash(anim::joaat(control)), TRUE); }
    /// The mouse since the last frame, in shares of the way to a tile. The controls are read before they are taken: what this
    /// frame gives them is still there. Should that ever be nothing, the pointer's own way counts.
    std::pair<float, float> mouse(float dt) {
        const float x = ScriptCamera::control(anim::joaat("INPUT_LOOK_LR")), y = ScriptCamera::control(anim::joaat("INPUT_LOOK_UD"));
        POINT p{};
        const bool known = GetCursorPos(&p) != 0;
        const LONG px = known && cursorKnown_ ? p.x - cursor_.x : 0, py = known && cursorKnown_ ? p.y - cursor_.y : 0;
        cursor_ = p, cursorKnown_ = known;
        if (x != 0.f || y != 0.f) {
            if (!std::exchange(mouseSaid_, true)) say("the wheel follows the look controls");
            const float k = std::min(dt * 60.f, 3.f) * .35f;
            return {x * k, y * k};
        }
        if (std::abs(px) + std::abs(py) > 0 && std::abs(px) + std::abs(py) < 400) {
            if (!std::exchange(mouseSaid_, true)) say("the wheel follows the pointer");
            return {float(px) / 160.f, float(py) / 160.f};
        }
        return {};
    }
    void avoidKeys(ULONGLONG now) {
        if (now < keysAt_) return;
        keysAt_ = now + 1000;
        const auto pid = GetCurrentProcessId();
        std::uint32_t talk{}, radio{}, chat{}, players{};
        RecordChannel<voice::StatusRecord> voice;  // the client owns them; opened for this read only
        if (auto s = std::make_unique<voice::StatusRecord>(); voice.open(pid, false) && voice.transfer(*s, false) && s->version == voice::StatusRecord::currentVersion &&
            s->serverVoice) {
            radio = s->settings.radioKey;
            if (s->settings.mode == voice::Mode::pushToTalk) talk = s->settings.pttKey;
        }
        RecordChannel<keys::KeyStatusRecord> bound;
        if (keys::KeyStatusRecord k{}; bound.open(pid, false) && bound.transfer(k, false) && k.version == keys::KeyStatusRecord::currentVersion) chat = k.keys.chat, players = k.keys.players;
        hexKeys.avoid({talk, radio, chat, players});
        wheelKey_ = keys::name(std::uint32_t(HexKeys::codes[hexKeys.wheelNow])), useKey_ = keys::name(std::uint32_t(HexKeys::codes[hexKeys.useNow]));
    }
    void localKeys(const CharacterCapture &capture, PowersHost &powers, const PowerBlock &block, float dt, ULONGLONG now) {
        avoidKeys(now);
        wheel_.powers(r_.powers & power::hexPowers);
        if (r_.energyAt != energyAt_) energyAt_ = r_.energyAt, energy_.set(r_.energy, r_.energyAt);
        bool down = false, up = false;
        const auto fresh = [&](const larp_input::KeyTrace::Event &e) { return now < e.at + larp_input::KeyTrace::staleMs; };
        for (const unsigned k : {unsigned(HexKeys::wheel), unsigned(HexKeys::wheelSpare)})
            hexKeys.key[k].read([&](const larp_input::KeyTrace::Event &e) {
                if (k != hexKeys.wheelNow) return;
                if (e.down) down = down || fresh(e);
                else up = true;
            });
        bool useIt = false;
        for (const unsigned k : {unsigned(HexKeys::use), unsigned(HexKeys::useSpare)}) useIt = (hexKeys.key[k].pressed(now) && k == hexKeys.useNow) || useIt;
        int number = 0;
        for (unsigned i = 0; i < HexKeys::digits; ++i) if (hexKeys.key[HexKeys::digit + i].pressed(now)) number = int(i) + 1;
        const std::string asked = powers.takeHexAsked();
        if (block) {
            if (wheel_.open()) wheel_.shut();
            if (useIt && !block.typing) say(std::string("the power key: not now, ") + (block.by ? block.by : "the screen is dark"));
            return;
        }
        if (wheel_.count()) take("INPUT_COVER");  // the wheel's key is the game's cover
        if (down) wheel_.press(now), cursorKnown_ = false;
        auto cast = hex::Spell::none;
#ifdef SIXM_ANIM_TEST
        if (!asked.empty()) cast = test(asked, capture, powers, now);
        if (wheelTest_ && now >= wheelTest_) wheelTest_ = 0, up = true;
#endif
        if (wheel_.open()) {
            const auto [dx, dy] = mouse(dt);
            wheel_.move(dx, dy);
            for (const char *c : {"INPUT_LOOK_LR", "INPUT_LOOK_UD", "INPUT_ATTACK", "INPUT_AIM", "INPUT_SELECT_WEAPON", "INPUT_MELEE_ATTACK_LIGHT", "INPUT_MELEE_ATTACK_HEAVY"}) take(c);
            const auto player = PLAYER::GET_PLAYER_INDEX();
            if (returned() && player >= 0) PLAYER::DISABLE_PLAYER_FIRING(Any(player), TRUE);
            (void)returned();
            if (number) cast = wheel_.number(number);
            else if (up) (void)wheel_.release(now);
        } else if (useIt) cast = wheel_.chosen();
        if (cast != hex::Spell::none) use(cast, capture, powers, now);
    }

    // ---- this player's ward: what the street does to it --------------------------------------------------------------------------
    // The server knows of players' hits itself. What this game's people do is known here only, and the ward has to feel it.
    float took_{};
    ULONGLONG tookAt_{}, bulletAt_{}, shotAt_{};
    V3 tookFrom_{};
    void wardTakes(Hero &me, const RemoteReservations &remotes, NpcHost &npcs, ULONGLONG now) {
        powerGate.protectUntil = std::max<uint64_t>(powerGate.protectUntil, now + 300);
        const auto shoots = [](const Ped &p) { const BOOL s = PED::IS_PED_SHOOTING(p); return returned() && yes(s); };
        if (shoots(me.ped)) shotAt_ = now;
        if (now >= bulletAt_ && usable(kBullet)) {
            const BOOL in = vh::invoke<BOOL>(kBullet, vec(me.at), hex::wardRadiusM + .6f, FALSE);
            if (worked(kBullet, "IS_BULLET_IN_AREA") && yes(in) && now > shotAt_ + 300) {
                bulletAt_ = now + 90;
                float best = 90.f;
                std::optional<V3> from;
                npcs.forEachStanding([&](uint64_t, const Ped &p) {
                    const auto at = coords(p);
                    if (!at) return;
                    if (const float d = hexdraw::length(*at - me.at); d < best && shoots(p)) best = d, from = *at;
                });
                bool player = false;  // another player's shot: the server's business
                if (!from) remotes.forEachReplica([&](uint64_t, uint64_t ticket, const Vector3 &, uint64_t) {
                    if (Ped p{}; !player && RemoteReservations::replicaHandle(ticket, p) == 1) player = shoots(p);
                });
                if (!player) took(me, 10.f, from.value_or(me.at + along(me.heading, 0) * 5.f));
            }
        }
        const BOOL hurt = ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ANY_PED(me.ped);
        if (returned() && yes(hurt)) {
            ENTITY::CLEAR_ENTITY_LAST_DAMAGE_ENTITY(me.ped);
            (void)returned();
            if (now > bulletAt_ + 200) took(me, 12.f, me.at + along(me.heading, 0) * 2.f);
        }
        if (took_ > 0 && now - tookAt_ >= 220) {
            tookAt_ = now;
            (void)ask(hex::Spell::struck, me.at, me.heading, 0, tookFrom_, std::min(took_, hex::amountMost));
            took_ = 0;
        }
    }
    void took(Hero &me, float points, V3 from) { took_ += points, tookFrom_ = from, strike(me.ward, from - me.at); }
    static void strike(hexdraw::Ward &w, V3 way) {
        auto &h = *std::max_element(w.hits.begin(), w.hits.end(), [](const auto &a, const auto &b) { return a.ageMs < b.ageMs; });
        h = {hexdraw::unit(way), 0};
    }

    // ---- what the server told --------------------------------------------------------------------------------------------------
    static std::string words(const HexEvent &e, const char *name, ULONGLONG now) {
        const std::string_view why{e.why, strnlen(e.why, sizeof e.why)};
        if (why == "too-soon") return std::string(name) + " again in " + secondsLeft(now + e.leftMs, now);
        for (const auto &[is, says] : {std::pair{"no-energy", "Not enough energy"}, {"too-far", "Too far away"}, {"too-near", "Look farther away"}, {"nobody-there", "Nobody there"},
                                       {"safe-zone", "Not in a safe zone"}, {"hands-full", "Throw it or put it down first"}, {"in-a-car", ""}, {"no-power", ""}})
            if (why == is) return says;
        return "Not possible now";
    }
    void heard(const HexEvent &e, PowersHost &powers, ULONGLONG now) {
        const uint64_t who = e.mine ? 0 : e.actor;
        const bool fresh = now < e.received + lateMs;  // it may have come after this frame began
        if (e.type == HexEvent::refused) {
            hex::Spell s{};
            for (const auto &a : asks_.asks) if (a.serial == e.ask) s = hex::Spell(a.spell);
            say("the server refused ask=" + std::to_string(e.ask) + ": " + std::string(e.why, strnlen(e.why, sizeof e.why)));
            if (s == hex::Spell::none || s == hex::Spell::struck) return;
            asked_[hex::slotOf(s)] = e.leftMs ? now + e.leftMs : 0;
            if (const auto w = words(e, nameOf(s), now); !w.empty()) powers.hint(w, now);
        } else if (e.type == HexEvent::struck) {
            if (const auto h = heroes_.find(who); h != heroes_.end() && fresh && h->second.warded) {
                float youngest = 1e9f;
                for (const auto &hit : h->second.ward.hits) youngest = std::min(youngest, hit.ageMs);
                h->second.ward.share = std::clamp(e.share, 0.f, 1.f);
                if (who || youngest > 400) strike(h->second.ward, V3{e.x, e.y, e.z} - h->second.at);  // one's own street shot is shown already
            }
        } else if (e.type == HexEvent::ended) {
            if (const auto it = things_.find(e.id); it != things_.end()) {
                if (e.how == hex::Ended::gone) it->second.ended = 1;
                else if (!it->second.ended) it->second.ended = now;
                it->second.broken = e.how == hex::Ended::broken;
            }
        } else if (e.type == HexEvent::bolt) {
            LiveBolt l;
            l.e = e;
            l.at = e.received;
            if (!e.storm) {
                if (e.mine) l.at = std::max<ULONGLONG>(l.at, usedAt_ + ULONGLONG(contactOf(hex::Spell::bolt) * 1000));  // when the arm is out
                else if (fresh) {
                    powers.act(who, power::Act::cast, since(e.received, now) / 1000.f, .1f);
                    if (const auto h = heroes_.find(who); h != heroes_.end()) {
                        const V3 to = (e.count ? V3{e.hits[0].x, e.hits[0].y, e.hits[0].z} : V3{e.x, e.y, e.z}) - h->second.at;
                        powers.aimAct(who, std::atan2(-to.x, to.y), std::atan2(to.z, std::hypot(to.x, to.y)));
                    }
                    l.at += 80;
                }
            }
            if (const auto h = heroes_.find(who); h != heroes_.end()) h->second.actUntil = now + 900;
            if (bolts_.size() >= maxBolts) bolts_.erase(bolts_.begin());
            l.b.seed = e.seed, l.b.glow = e.glow & 0xFFFFFF;
            bolts_.push_back(l);
            char line[200];
            std::snprintf(line, sizeof line, "bolt id=%llu by=%llu hits=%u%s at %.1f %.1f %.1f", (unsigned long long)e.id, (unsigned long long)e.actor, unsigned(e.count), e.storm ? " out of the storm" : "", e.x, e.y, e.z);
            say(line);
        }
    }
    void begun(const Standing &s, PowersHost &powers, ULONGLONG now) {
        const auto &t = s.t;
        const uint64_t who = t.mine ? 0 : t.actor;
        constexpr hex::Spell spells[]{hex::Spell::none, hex::Spell::none, hex::Spell::ward, hex::Spell::cage, hex::Spell::gate, hex::Spell::storm, hex::Spell::banish};
        const auto spell = t.kind < std::size(spells) ? spells[t.kind] : hex::Spell::none;
        if (spell == hex::Spell::none) return;
        if (t.mine) asked_[hex::slotOf(spell)] = 0;
        const auto old = now > t.since ? now - t.since : 0;
        if (old < 900) {
            powers.act(who, actOf(spell), float(old) / 1000.f, t.mine ? contactOf(spell) : contactOf(spell) * .5f);
            if (const auto h = heroes_.find(who); h != heroes_.end()) {
                h->second.actUntil = now + 1600;
                if (who && spell != hex::Spell::ward) {
                    const V3 to = (spell == hex::Spell::gate ? V3{t.tx, t.ty, t.tz} : V3{t.x, t.y, t.z}) - h->second.at;
                    powers.aimAct(who, std::atan2(-to.x, to.y), std::atan2(to.z, std::hypot(to.x, to.y)));
                }
            }
        }
        char line[200];
        std::snprintf(line, sizeof line, "%s id=%llu by=%llu at %.1f %.1f %.1f for %llu ms, members=%u", nameOf(spell), (unsigned long long)t.id, (unsigned long long)t.actor, t.x, t.y, t.z,
                      (unsigned long long)(t.until > t.since ? t.until - t.since : 0), unsigned(t.members));
        say(line);
    }

    // ---- what only this game can do ----------------------------------------------------------------------------------------------
    struct Last { V3 at{}; ULONGLONG when{}; };
    std::map<uint64_t, Last> kept_;  ///< the members of cages this game runs, for how fast they go
    void keep(const HexThing &t, NpcHost &npcs, StrongCars &cars, ULONGLONG now) {
        for (std::uint32_t i = 0; i < t.members && t.first + i < r_.memberCount && t.first + i < r_.members.size(); ++i) {
            const uint64_t entity = r_.members[t.first + i];
            Ped ped{};
            Vehicle car{};
            const bool isCar = cars.ownedCar(entity, car);
            if (!isCar && !npcs.ownedPed(entity, ped)) continue;
            const Entity body = isCar ? Entity(car) : Entity(ped);
            const auto at = coords(body);
            if (!at) continue;
            Last &last = kept_[entity];
            const float dt = last.when && now > last.when ? float(now - last.when) / 1000.f : 0.f;
            const V3 v = dt > 0 && dt < .3f ? (*at - last.at) * (1 / dt) : V3{};
            last = {*at, now};
            hexdraw::Kept k;
            if (!hexdraw::keepInside({t.x, t.y, t.z}, t.radius > 1 ? t.radius : hex::cageRadiusM, isCar ? 1.9f : .45f, *at, v, k)) continue;
            if (usable(kSetCoords)) {
                vh::invoke<void>(kSetCoords, body, vec(k.at), FALSE, FALSE, FALSE, -1.f);
                (void)worked(kSetCoords, "SET_ENTITY_COORDS_NO_OFFSET");
            }
            if (isCar && usable(kSetVelocity)) {
                vh::invoke<void>(kSetVelocity, body, vec(k.velocity));
                (void)worked(kSetVelocity, "SET_ENTITY_VELOCITY");
            }
            last.at = k.at;
        }
    }
    /// The player goes through its own gate, once, when it has stood open for a moment.
    void step(Standing &s, PowersHost &powers, const CharacterCapture &capture, ULONGLONG now) {
        const auto &t = s.t;
        if (s.stepped || now < t.since + hex::gateStepMs) return;
        s.stepped = true;
        const Ped me = PLAYER::PLAYER_PED_ID();
        const auto is = [](BOOL v) { return yes(v) && returned(); };
        if (!returned() || !(me == capture.last) || now > t.since + 2000 || is(ENTITY::IS_ENTITY_DEAD(me)) || is(PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE))) return say("the gate closes unused");
        const auto at = coords(me);
        if (!at || hexdraw::length(*at - V3{t.x, t.y, t.z}) > 25.f) return say("the gate closes unused: the player is somewhere else");
        const auto below = powers.ground({t.tx, t.ty, t.tz + 1.2f}, 4.f, me);
        const V3 to{t.tx, t.ty, (below ? t.tz + 1.2f - *below : t.tz) + PowerPilot::rootM};
        const float heading = hexdraw::length(V3{to.x - at->x, to.y - at->y, 0}) > .5f ? std::atan2(-(to.x - at->x), to.y - at->y) : t.heading;
        powerGate.protectUntil = std::max<uint64_t>(powerGate.protectUntil, now + 1500);
        powerGate.steppedUntil = now + 1500;
        const bool ok = powers.stepTo(me, v3f(to), heading);
        char line[160];
        std::snprintf(line, sizeof line, "through the gate%s: %.1f m, to %.1f %.1f %.1f%s", ok ? "" : " (the game refused)", hexdraw::length(to - *at), to.x, to.y, to.z, below ? "" : ", no ground seen there");
        say(line);
    }

    // ---- one frame of the picture ------------------------------------------------------------------------------------------------
    hexdraw::Scene scene_;
    std::vector<BodyAxes> bodies_;
    float clock_{};
    ULONGLONG costAt_{};
    int costMost_{};
    static float since(ULONGLONG then, ULONGLONG now) { return now > then ? float(now - then) : 0.f; }
    void build(RemoteReservations &remotes, NpcHost &npcs, StrongCars &cars, PowerMovesHost &moves, PowersHost &powers, V3 cam, float dt, ULONGLONG now) {
        scene_.clear(), looks_.clear(), bodies_.clear();
        for (auto &[who, h] : heroes_) {
            if (!h.here) continue;
            const float d = hexdraw::length(h.at - cam);
            if (d > hex::viewM) continue;
            const bool near_ = d < 60;
            if (now >= h.groundAt && near_) {
                h.groundAt = now + 120;
                const auto below = powers.ground(v3f(h.at), 5.f, h.ped);
                h.ground = below ? h.at.z - *below : -1e6f;
            }
            const auto *m = powers.motion(who);
            const bool casts = m && m->act >= power::Act::cast && m->actS < m->contactS + .5f;
            h.power += ((casts ? 1.f : h.warded || moves.lifted(who) ? .45f : 0.f) - h.power) * (1 - std::exp(-dt / .07f));
            const bool circle = near_ && h.ground > h.at.z - 5.f && (now < h.actUntil || h.warded);
            h.circle += ((circle ? 1.f : 0.f) - h.circle) * (1 - std::exp(-dt / (circle ? .12f : .3f)));
            hexdraw::Hero out;
            out.who = who, out.at = h.at, out.ground = h.ground, out.circle = h.circle, out.power = h.power, out.glow = h.glow, out.seed = std::uint32_t(who * 2654435761u);
            out.hands = handsOf(who, h, powers, near_), out.handsKnown = true, out.hidden = h.hidden;
            looks_.push_back({h.at + V3{0, 0, .3f}, &h.hidden, h.ped, .6f});
            if (scene_.heroes.size() < hexdraw::mostHeroes) scene_.heroes.push_back(out);
            if (d < 12 && bodies_.size() < 4) if (const auto axes = powers.axes(h.ped)) bodies_.push_back(*axes);
            if (h.warded) {
                h.ward.at = h.at + V3{0, 0, -.05f}, h.ward.hidden = h.hidden;
                scene_.wards.push_back(h.ward);
            }
            if (const auto l = moves.lifted(who)) scene_.held.push_back({{l->first.x, l->first.y, l->first.z}, l->second, h.glow, h.hidden});
        }
        for (auto &[id, s] : things_) {
            const auto &t = s.t;
            const std::uint32_t glow = t.glow & 0xFFFFFF, seed = hex::seedOf(t.id);
            const float age = since(t.since, now), end = s.ended ? since(s.ended, now) : -1.f;
            if (t.kind == hex::Shown::cage) {
                auto &c = s.cage;
                if (!s.measured) c.ground.fill(t.z);
                c.id = t.id, c.at = {t.x, t.y, t.z}, c.radius = t.radius > 1 ? t.radius : hex::cageRadiusM, c.ageMs = age, c.endMs = end, c.glow = glow, c.seed = seed;
                for (int k = 0; k < 2 && s.measured < hexdraw::Cage::sides && hexdraw::length(c.at - cam) < 80; ++k, ++s.measured) {
                    const float a = 2 * pi * float(s.measured) / hexdraw::Cage::sides;
                    const Vec3f from{t.x - std::sin(a) * c.radius, t.y + std::cos(a) * c.radius, t.z + 2.5f};
                    if (const auto below = powers.ground(from, 6.f, Ped{})) c.ground[std::size_t(s.measured)] = from.z - *below;
                }
                for (int k = 0; k < 8; ++k) {
                    const float turn = (float(k) + .5f) / 8, a = 2 * pi * turn;
                    looks_.push_back({V3{t.x - std::sin(a) * c.radius, t.y + std::cos(a) * c.radius, c.floorAt(turn) + 1.6f}, &c.hidden[std::size_t(k)], Ped{}, 1.2f});
                }
                scene_.cages.push_back(c);
            } else if (t.kind == hex::Shown::gate || t.kind == hex::Shown::banish) {
                if (s.ended == 1) continue;
                const bool both = t.kind == hex::Shown::gate;
                const V3 in{t.x, t.y, t.z}, out{t.tx, t.ty, t.tz};
                if (!s.floorKnown) {
                    s.floorKnown = true;
                    const auto a = powers.ground(v3f(in), 2.5f, Ped{});
                    s.floor[0] = a ? in.z - *a : in.z - PowerPilot::rootM;
                    const auto b = both ? powers.ground(v3f(out + V3{0, 0, 1.2f}), 4.f, Ped{}) : std::nullopt;
                    s.floor[1] = b ? out.z + 1.2f - *b : out.z;
                }
                const V3 way = both ? hexdraw::unit(V3{out.x - in.x, out.y - in.y, 0}, along(t.heading, 0)) : along(t.heading, 0);
                hexdraw::Portal g;
                g.heading = std::atan2(-way.x, way.y), g.glow = glow, g.ageMs = age, g.lastsMs = float(t.until > t.since ? t.until - t.since : hex::gateMs), g.seed = seed;
                g.at = both ? in + way * .9f : in;
                g.at.z = s.floor[0], g.hidden = s.hidden[0];
                looks_.push_back({g.at + V3{0, 0, 1.2f}, &s.hidden[0], Ped{}, 1.f});
                scene_.portals.push_back(g);
                if (both) {
                    g.at = {out.x - way.x * .9f, out.y - way.y * .9f, s.floor[1]}, g.hidden = s.hidden[1];
                    looks_.push_back({g.at + V3{0, 0, 1.2f}, &s.hidden[1], Ped{}, 1.f});
                    scene_.portals.push_back(g);
                }
            } else if (t.kind == hex::Shown::storm) {
                hexdraw::Storm w;
                w.at = {t.x, t.y, t.z}, w.radius = t.radius > 1 ? t.radius : hex::stormRadiusM, w.ageMs = age, w.endMs = end, w.glow = glow, w.seed = seed, w.hidden = s.hidden[0];
                looks_.push_back({w.at + V3{0, 0, 1.5f}, &s.hidden[0], Ped{}, 1.2f});
                scene_.storms.push_back(w);
            }
        }
        for (auto &l : bolts_) {
            if (now < l.at) continue;
            auto &b = l.b;
            b.ageMs = since(l.at, now);
            const uint64_t who = l.e.mine ? 0 : l.e.actor;
            const auto h = heroes_.find(who);
            b.count = 1;
            if (l.e.storm) {
                const V3 to = l.e.count ? V3{l.e.hits[0].x, l.e.hits[0].y, l.e.hits[0].z} : V3{l.e.x, l.e.y, l.e.z};
                hexdraw::Dice d{l.e.seed ^ 0x51u};
                b.at[0] = to + V3{d.both() * 9, d.both() * 9, hexdraw::skyM};
            } else if (h != heroes_.end() && h->second.here) {
                const auto hands = handsOf(who, h->second, powers, true);
                b.at[0] = hands[1];
            } else if (!l.looked) b.at[0] = l.e.count ? V3{l.e.hits[0].x, l.e.hits[0].y, l.e.hits[0].z + 6} : V3{l.e.x, l.e.y, l.e.z + 6};  // whoever threw it is not here
            if (!l.e.count) b.at[1] = {l.e.x, l.e.y, l.e.z}, b.count = 2;
            for (unsigned i = 0; i < l.e.count && i < l.e.hits.size(); ++i) {
                const auto &hit = l.e.hits[i];
                const auto is = bodyAt(hit.entity, power::BodyKind(hit.kind), hit.mine != 0, remotes, npcs, cars);
                b.at[std::size_t(b.count++)] = (is ? *is : V3{hit.x, hit.y, hit.z}) + V3{0, 0, .25f};
            }
            if (!std::exchange(l.looked, true))
                for (int i = 0; i < b.count; ++i) b.hidden[std::size_t(i)] = looksHidden(powers, cam, b.at[std::size_t(i)], i || h == heroes_.end() ? Ped{} : h->second.ped, 1.5f);
            scene_.bolts.push_back(b);
        }
        for (std::size_t k = 0; k < looksAFrame && k < looks_.size(); ++k) {
            const auto &l = looks_[lookNext_++ % looks_.size()];
            *l.hidden = looksHidden(powers, cam, l.at, l.through, l.slack);
        }
    }

    // ---- the wheel and the line under it --------------------------------------------------------------------------------------------
    static constexpr std::uint32_t box = 0x0B0B0DC8u, light = 0xF2F2F2u;
    /// Our own signs, thick strokes in a square of -1 to 1, y down.
    static std::span<const ArenaStroke> sign(hex::Spell s) {
        static constexpr std::array bolt{ArenaStroke{.3f, -.95f, -.4f, .08f}, ArenaStroke{-.4f, .08f, .4f, -.08f}, ArenaStroke{.4f, -.08f, -.3f, .95f}};
        static constexpr std::array ward{ArenaStroke{-.38f, -.9f, .38f, -.9f}, ArenaStroke{.38f, -.9f, .9f, -.38f}, ArenaStroke{.9f, -.38f, .9f, .38f}, ArenaStroke{.9f, .38f, .38f, .9f},
                                         ArenaStroke{.38f, .9f, -.38f, .9f}, ArenaStroke{-.38f, .9f, -.9f, .38f}, ArenaStroke{-.9f, .38f, -.9f, -.38f}, ArenaStroke{-.9f, -.38f, -.38f, -.9f}, ArenaStroke{0, -.35f, 0, .35f}};
        static constexpr std::array cage{ArenaStroke{-.9f, -.8f, .9f, -.8f}, ArenaStroke{-.9f, .8f, .9f, .8f}, ArenaStroke{-.75f, -.8f, -.75f, .8f}, ArenaStroke{-.25f, -.8f, -.25f, .8f},
                                         ArenaStroke{.25f, -.8f, .25f, .8f}, ArenaStroke{.75f, -.8f, .75f, .8f}};
        static constexpr std::array gate{ArenaStroke{-.7f, .95f, -.7f, -.5f}, ArenaStroke{-.7f, -.5f, 0, -.95f}, ArenaStroke{0, -.95f, .7f, -.5f}, ArenaStroke{.7f, -.5f, .7f, .95f},
                                         ArenaStroke{-.3f, .3f, .3f, .3f}, ArenaStroke{.3f, .3f, 0, 0}, ArenaStroke{.3f, .3f, 0, .6f}};
        static constexpr std::array storm{ArenaStroke{-.9f, -.6f, .9f, -.6f}, ArenaStroke{-.6f, -.95f, .6f, -.95f}, ArenaStroke{-.5f, -.4f, -.7f, .5f}, ArenaStroke{.15f, -.4f, -.1f, .2f},
                                          ArenaStroke{-.1f, .2f, .15f, .2f}, ArenaStroke{.15f, .2f, -.05f, .95f}, ArenaStroke{.7f, -.4f, .5f, .5f}};
        static constexpr std::array banish{ArenaStroke{0, -.95f, 0, -.55f}, ArenaStroke{0, -.3f, 0, .3f}, ArenaStroke{-.4f, 0, .4f, 0}, ArenaStroke{-.9f, .7f, .9f, .7f}, ArenaStroke{-.55f, .95f, .55f, .95f}};
        switch (s) {
        case hex::Spell::bolt: return bolt;
        case hex::Spell::ward: return ward;
        case hex::Spell::cage: return cage;
        case hex::Spell::gate: return gate;
        case hex::Spell::storm: return storm;
        case hex::Spell::banish: return banish;
        default: return {};
        }
    }
    static void strokes(const HudText &hud, hex::Spell s, float cx, float cy, float half, std::uint32_t rgba) {  // centre and half in window heights
        const float w = 1 / hud.pixelW(), h = 1 / hud.pixelH(), size = half * h, thick = std::max(2.f, std::round(size * .16f));
        for (const auto &l : sign(s))
            houseLine(cx * w + l.x0 * size, cy * h + l.y0 * size, cx * w + l.x1 * size, cy * h + l.y1 * size, w, h, thick, 24,
                      [&](float x, float y, float rw, float rh) { drawRect(std::round(x) / w, std::round(y) / h, std::max(1.f, std::round(rw)) / w, std::max(1.f, std::round(rh)) / h, rgba); });
    }
    void hud(ULONGLONG now) {
        if (!wheel_.count()) return;
        HudText &t = overlayText();
        const std::uint32_t glow = r_.glow & 0xFFFFFF;
        const auto can = [&](hex::Spell s) { return now >= readyAt(s) && energy_.at(now) >= hex::costOf(s); };
        // What is chosen, its key and what is left: always there, so R never surprises.
        const auto chosen = wheel_.pointed();
        const float high = .034f, wide = t.wide(.112f), x = .5f - wide / 2, y = .905f, key = t.wide(.018f);
        fillBox(t, x, y, wide, high, box);
        keyCap(t, useKey_.c_str(), x + t.wide(.004f), y + .006f, key, high - .012f, .0145f);
        strokes(t, chosen, x + t.wide(.034f), y + high / 2, .0095f, hexdraw::rgba(can(chosen) ? glow : 0x8A8A90, 1));
        shadowed(t, nameOf(chosen), x + t.wide(.045f), t.capsIn(y, high, .0165f), .0165f, can(chosen) ? light : 0x9A9AA0);
        if (const auto ready = readyAt(chosen); ready > now) shadowed(t, secondsLeft(ready, now).c_str(), x + wide - t.wide(.006f), t.capsIn(y, high, .0145f), .0145f, 0xC8C8CC, 1, 2);
        fillBox(t, x, y + high, wide, .007f, 0x0B0B0DE0u);
        fillBox(t, x, y + high, wide * energy_.at(now) / hex::energyMost, .007f, hexdraw::rgba(glow, .95f));
        if (!wheel_.open()) return;

        const float in = hexdraw::smooth(float(wheel_.openMs(now)) / 110.f);
        drawRect(0, 0, 1, 1, 0x05060700u | alphaByte(.42f * in));
        const float cx = .5f, cy = .46f, ring = .215f * (.8f + .2f * in), tw = t.wide(.082f), th = .125f;
        for (int i = 0; i < wheel_.count(); ++i) {
            const auto s = wheel_.at(i);
            const float a = wheel_.angleOf(i), px = cx + t.wide(std::sin(a) * ring * 9.f / 16.f) * 1.25f, py = cy - std::cos(a) * ring;
            const bool on = s == chosen, ready = can(s);
            const float bx = px - tw / 2, by = py - th / 2;
            fillBox(t, bx, by, tw, th, on ? 0x16181CF0u : box);
            if (on) {  // a thick bar round the one pointed at
                const float b = .006f, bw = b * t.pixelW() / t.pixelH();
                for (const auto &[ex, ey, ew, eh] : {std::array{bx - bw, by - b, tw + 2 * bw, b}, std::array{bx - bw, by + th, tw + 2 * bw, b}, std::array{bx - bw, by, bw, th}, std::array{bx + tw, by, bw, th}})
                    fillBox(t, ex, ey, ew, eh, hexdraw::rgba(glow, 1));
            }
            strokes(t, s, px, py - .014f, .029f, hexdraw::rgba(ready ? on ? hexdraw::coreOf(glow) : glow : 0x707078, in));
            const std::string number = std::to_string(i + 1);
            keyCap(t, number.c_str(), bx + t.wide(.003f), by + .005f, t.wide(.0115f), .0205f, .0125f, .9f * in);
            const std::string name = readyAt(s) > now ? std::string(nameOf(s)) + "  " + secondsLeft(readyAt(s), now) : nameOf(s);
            shadowed(t, name.c_str(), px, t.capsIn(by + th - .032f, .026f, .0165f), .0165f, ready ? light : 0x9A9AA0, in, 1);
            const float cost = hex::costOf(s) / hex::energyMost;
            fillBox(t, bx, by + th - .005f, tw * cost, .005f, hexdraw::rgba(ready ? glow : 0x707078, .9f * in));
        }
        readable(t, nameOf(chosen), cx, t.capsAt(cy - .012f, .03f), .03f, light, in, 1);
        const float lw = t.width(lineOf(chosen), .0165f) + t.wide(.014f), ly = cy + ring + th / 2 + .024f;
        fillBox(t, cx - lw / 2, ly, lw, .032f, box);
        shadowed(t, lineOf(chosen), cx, t.capsIn(ly, .032f, .0165f), .0165f, light, in, 1);
    }

#ifdef SIXM_ANIM_TEST
    std::uint64_t madeId_{0xF000000000000000ull};
    /// sixm-power-test.txt: "hex bolt" and the like ask the server as the key would; "hex wheel" opens the wheel for four
    /// seconds; "hex show <spell>" draws it here without a server; "hex crowd" sixteen heroes with everything on, for the cost.
    hex::Spell test(const std::string &words, const CharacterCapture &capture, PowersHost &powers, ULONGLONG now) {
        std::istringstream in(words);
        std::string what, which;
        in >> what >> which;
        const auto spell = [](const std::string &s) {
            for (std::size_t i = 1; i <= hex::spells; ++i) if (hex::spellNames[i] == s) return hex::Spell(i);
            return hex::Spell::none;
        };
        if (what == "wheel") return wheel_.press(now), cursorKnown_ = false, wheelTest_ = now + 4000, hex::Spell::none;
        if (what == "crowd") return crowdUntil_ = now + 15000, hex::Spell::none;
        if (what != "show") return spell(what);
        const auto at = coords(capture.last);
        float heading{}, pitch{};
        const auto to = at ? aimedAt(powers, capture.last, *at, 40.f, heading, pitch) : std::nullopt;
        if (!to) return hex::Spell::none;
        const auto s = spell(which);
        HexThing t{};
        t.id = ++madeId_, t.since = now, t.glow = r_.glow ? r_.glow : hex::defaultGlow, t.x = at->x, t.y = at->y, t.z = at->z, t.heading = heading, t.share = 1;
        t.tx = to->x, t.ty = to->y, t.tz = to->z;
        HexThing aura = t;
        aura.id = ++madeId_, aura.kind = hex::Shown::aura, aura.mine = 1, aura.until = now + 20000;
        made_.push_back(aura);
        if (s == hex::Spell::bolt) {
            usedAt_ = now;
            powers.begins(power::Act::cast, contactOf(s)), powers.aimAct(0, heading, pitch);
            HexEvent e{};
            e.type = HexEvent::bolt, e.id = madeId_, e.mine = 1, e.received = now, e.glow = t.glow, e.seed = std::uint32_t(now), e.x = to->x, e.y = to->y, e.z = to->z;
            heard(e, powers, now);
            return hex::Spell::none;
        }
        if (s == hex::Spell::none) return s;
        constexpr std::uint8_t kinds[]{0, 0, hex::Shown::ward, hex::Shown::cage, 0, hex::Shown::storm, hex::Shown::banish};
        if (s == hex::Spell::gate) t.kind = hex::Shown::gate;  // drawn only: `mine` stays off, so nobody steps
        else t.kind = kinds[std::size_t(s)];
        if (s != hex::Spell::ward && s != hex::Spell::gate) t.x = to->x, t.y = to->y, t.z = s == hex::Spell::banish ? to->z + 1 : to->z;
        if (s == hex::Spell::ward) t.mine = 1;
        t.radius = s == hex::Spell::cage ? hex::cageRadiusM : s == hex::Spell::storm ? hex::stormRadiusM : hex::wardRadiusM;
        t.until = now + (s == hex::Spell::gate ? hex::gateMs : s == hex::Spell::banish ? hex::banishMs : 8000u);
        made_.push_back(t);
        return hex::Spell::none;
    }
    ULONGLONG crowdUntil_{};
    void crowd(V3 at, ULONGLONG now) {
        for (int i = 0; i < 16; ++i) {
            const float a = 2 * pi * float(i) / 16;
            hexdraw::Hero h;
            h.at = at + V3{-std::sin(a) * 9, std::cos(a) * 9, 0}, h.ground = at.z - 1, h.circle = 1, h.power = 1, h.handsKnown = true, h.seed = std::uint32_t(i);
            h.hands = {h.at + V3{.3f, 0, 0}, h.at + V3{-.3f, 0, 0}};
            scene_.heroes.push_back(h);
            hexdraw::Ward w;
            w.at = h.at, w.ageMs = 1000;
            w.hits[0] = {{0, 0, 1}, float((now + ULONGLONG(i) * 77) % 480)};
            scene_.wards.push_back(w);
            hexdraw::Bolt b;
            b.at[0] = h.hands[0], b.at[1] = at + V3{-std::sin(a + 2) * 9, std::cos(a + 2) * 9, 0}, b.count = 2, b.seed = std::uint32_t(i + now / 500 * 16), b.ageMs = float((now + ULONGLONG(i) * 50) % 500);
            scene_.bolts.push_back(b);
        }
    }
#endif
    void clear() {
        heroes_.clear(), things_.clear(), bolts_.clear(), kept_.clear(), made_.clear();
        stopSparks(0, true);
        wheel_.powers(0);
        took_ = 0;
    }
    uint64_t lastUs_{};

  public:
    /// The mouse is the wheel's: nothing else may take it for a blow.
    bool wheelOpen() const { return wheel_.open(); }
    /// Every frame, after the other powers' hosts and before PowersHost::motions. True: call again next frame.
    bool frame(const CharacterCapture &capture, RemoteReservations &remotes, NpcHost &npcs, StrongCars &cars, PowersHost &powers, PowerMovesHost &moves, ArenaHost &arenas, const PowerBlock &block) {
        const auto now = GetTickCount64();
        const auto us = presentationMicros();
        const float dt = lastUs_ && us > lastUs_ ? std::min(float(us - lastUs_) / 1e6f, .1f) : 0.f;
        lastUs_ = us, clock_ += dt;
        if (clock_ > 3600) clock_ = 0;
        const auto pid = GetCurrentProcessId();
        const auto *grant = powers.granted();
        const bool told = grant && capture.available && shownIn_.available(pid);
        if (!told) r_ = {};
        else (void)shownIn_.read(pid, r_);  // on contention the last one serves until it is old
        const bool live = told && r_.validFor(capture.record.epoch, now);
        hexKeys.wanted = live && (r_.powers & power::hexPowers) != 0;
        if (!keyTapsRun) hexKeys.sample([front = !block.by && gameInFront()](int vk) { return front && (GetAsyncKeyState(vk) & 0x8000) != 0; }, now);
        if (!grant || !capture.available || (!live && made_.empty() && things_.empty() && heroes_.empty())) {
            if (!things_.empty() || !heroes_.empty() || !bolts_.empty() || !sparks_.empty() || !made_.empty()) clear(), powers.uprights({});
#ifdef SIXM_ANIM_TEST
            if (grant && capture.available)
                if (const auto asked = powers.takeHexAsked(); !asked.empty()) (void)test(asked, capture, powers, now);
            return !made_.empty() || crowdUntil_ > now;
#else
            return false;
#endif
        }
        if (!live) r_.count = 0, r_.powers = 0, r_.memberCount = 0;
        if (!outTried_ && live) outTried_ = true, outOpen_ = out_.open(pid, true);
        const std::uint32_t before = asks_.last;
        const bool begins = asks_.epoch != capture.record.epoch;
        asks_.epoch = capture.record.epoch;

        // Who is there, and what stands.
        for (auto &[who, h] : heroes_) h.here = false;
        for (auto &[id, s] : things_) s.listed = false;
        std::vector<uint64_t> uprights;
        std::erase_if(made_, [&](const HexThing &t) { return now >= t.until; });
        const auto each = [&](auto &&f) {
            for (std::uint32_t i = 0; i < r_.count; ++i) f(r_.things[i]);
            for (const auto &t : made_) f(t);
        };
        each([&](const HexThing &t) {
            if (t.kind != hex::Shown::aura) return;
            const uint64_t who = t.mine ? 0 : t.actor;
            uprights.push_back(who);
            Ped ped{};
            if (!pedOf(who, remotes, ped)) return;
            const auto at = coords(ped);
            const float heading = ENTITY::GET_ENTITY_HEADING(ped);
            if (!at || !returned() || !std::isfinite(heading)) return;
            Hero &h = heroes_[who];
            if (!(h.ped == ped)) h.ped = ped, h.bonesAsked = false;
            h.here = true, h.at = *at, h.heading = heading, h.glow = t.glow & 0xFFFFFF;
        });
        powers.uprights(std::move(uprights));
        each([&](const HexThing &t) {
            if (t.kind == hex::Shown::aura || !t.kind || t.kind > hex::Shown::lastKind) return;
            const auto [it, fresh] = things_.try_emplace(t.id);
            Standing &s = it->second;
            const bool ended = s.ended != 0;
            s.t = t, s.listed = true;
            if (fresh) begun(s, powers, now);
            if (!ended && t.kind == hex::Shown::cage) keep(t, npcs, cars, now);
            if (!ended && t.kind == hex::Shown::gate && t.mine && permittedNow()) step(s, powers, capture, now);
        });
        if (live && eventsIn_.read(pid, e_) && e_.layout == sizeof(HexEventsV1) && e_.epoch == capture.record.epoch)
            reader_.read(e_, e_.events, [&](const HexEvent &e) { heard(e, powers, now); });
        for (auto it = things_.begin(); it != things_.end();) {  // ended without a word, or its light has gone out
            auto &s = it->second;
            if (!s.listed && !s.ended) s.ended = now;
            if (s.ended && !s.listed && now - s.ended > 900) it = things_.erase(it);
            else ++it;
        }
        // A ward goes with its hero.
        for (auto &[who, h] : heroes_) {
            for (auto &hit : h.ward.hits) hit.ageMs = std::min(hit.ageMs + dt * 1000, 1e9f);
            const Standing *of = nullptr;
            for (const auto &[id, s] : things_) if (s.t.kind == hex::Shown::ward && (s.t.mine ? 0 : s.t.actor) == who && (!of || s.t.since >= of->t.since)) of = &s;
            if (!of || of->ended == 1) { h.warded = false; continue; }
            if (!h.warded) h.ward = {};
            h.warded = true;
            h.ward.radius = of->t.radius > .5f ? of->t.radius : hex::wardRadiusM, h.ward.glow = of->t.glow & 0xFFFFFF, h.ward.seed = hex::seedOf(of->t.id);
            h.ward.share = std::clamp(of->t.share, 0.f, 1.f), h.ward.ageMs = since(of->t.since, now);
            h.ward.endMs = of->ended ? since(of->ended, now) : -1.f, h.ward.broken = of->broken;
        }
        std::erase_if(heroes_, [](const auto &h) { return !h.second.here; });
        if (kept_.size() > 64) kept_.clear();

        // Bolts: what they do to the bodies this game runs, once, when they arrive.
        for (auto &l : bolts_) {
            if (now < l.at || std::exchange(l.did, true)) continue;
            const auto me = heroes_.find(0);
            for (unsigned i = 0; i < l.e.count && i < l.e.hits.size(); ++i) {
                const auto &hit = l.e.hits[i];
                moves.struck(hit, l.e.actor, now, cars);
                Entity body{};
                if (const auto at = bodyAt(hit.entity, power::BodyKind(hit.kind), hit.mine != 0, remotes, npcs, cars, &body); at && !block.dark) sparkle(body, now + 900);
            }
            const V3 end = l.e.count ? V3{l.e.hits[0].x, l.e.hits[0].y, l.e.hits[0].z} : V3{l.e.x, l.e.y, l.e.z};
            const auto mine = coords(capture.last);
            const float d = mine ? hexdraw::length(end - *mine) : 1e9f, jolt = std::max(l.e.mine && me != heroes_.end() ? .12f : 0.f, (l.e.storm ? .35f : .2f) * (1 - d / 30));
            if (jolt > .03f && !block.dark && usable(kShake)) {
                vh::invoke<void>(kShake, Hash(anim::joaat("JOLT_SHAKE")), jolt);
                (void)worked(kShake, "SHAKE_GAMEPLAY_CAM");
            }
        }
        std::erase_if(bolts_, [&](const LiveBolt &l) { return now > l.at + 1200; });
        stopSparks(now, block.dark);

        // The local player.
        if (live && (r_.powers & power::hexPowers) && permittedNow()) localKeys(capture, powers, block, dt, now);
        else wheel_.shut();
        if (const auto me = heroes_.find(0); me != heroes_.end()) {
            face(me->second.ped, me->second.at, dt, now);
            if (me->second.warded && me->second.ward.endMs < 0 && live && permittedNow()) wardTakes(me->second, remotes, npcs, now);
            else took_ = 0;
        }
        if (outOpen_ && (begins || asks_.last != before)) out_.transfer(asks_, true);

        if (!block.dark) {
            if (auto view = arenas.pen(now)) {
                view->left = hexdraw::framePieces;
                build(remotes, npcs, cars, moves, powers, view->eye(), dt, now);
#ifdef SIXM_ANIM_TEST
                if (crowdUntil_ > now) if (const auto at = coords(capture.last)) crowd(*at, now);
#endif
                if (!scene_.empty()) {
                    Pen pen{*view, *this, bodies_, 540.f / std::tan(std::clamp(view->view.fov, 5.f, 150.f) * pi / 360.f)};
                    hexdraw::drawScene(scene_, pen, clock_);
                    paintNext();
                    costMost_ = std::max(costMost_, hexdraw::framePieces - view->left);
                }
            }
            if (now >= costAt_) {
                costAt_ = now + 20000;
                if (costMost_ > 400) say("spells: at most " + std::to_string(costMost_) + " pieces a frame of " + std::to_string(hexdraw::framePieces));
                costMost_ = 0;
            }
            if (live && !block.by) hud(now);
        }
        return true;
    }
};
