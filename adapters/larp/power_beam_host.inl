// Heat vision, the game side (shared/power_beam.hpp, docs/developers/POWERS.md). Included by vicehook_callback.cpp on the
// ViceHook script fiber, after powers_host.inl and power_moves_host.inl.
//   * the local player, only with the power "heat_vision", on foot or in the air: H held (IN-GAME CHECK, keyboard only so
//     far). The beam goes from the eyes to what the middle of the screen is on; a bar shows what is left of its three seconds.
//   * other players: the same beam, along the aim the server sent with that player's body.
//   * a car the server says burns: fire on it for as long as the server said, the same in every game. No explosion. Also
//     what a rocket's blast set on fire, cars and people (hover_host.inl), on a server without powers too.
// The game has no line a script can draw, so the beam is a row of soft spots of light on the overlay (made here in code,
// hud_icons.hpp), left out where something or the player's own body stands before it (power_beam_view.hpp), with the game's
// own light at the eyes and where it ends. Nothing starts and nothing is drawn while a curtain or a fade covers the screen.
// UNPROVEN (docs/TECHNICAL_UNKNOWNS.md): the sparks at its end follow it (SET_PARTICLE_FX_LOOPED_OFFSETS); how the light looks.
// Nothing here decides that somebody was hit. A native that does not return is off for the session with one line.
class PowerBeamHost {
    static constexpr uint64_t kPtfxLoaded = 0x6EC70A299A448D0Dull;  // HAS_NAMED_PTFX_ASSET_LOADED(Hash)
    static constexpr uint64_t kUsePtfx = 0x3DCB22ED5EF24F80ull;     // USE_PARTICLE_FX_ASSET(Hash)
    static constexpr uint64_t kLoopOn = 0x5841BD5608DDAE5Full;      // looped particle on an entity
    static constexpr uint64_t kStopLoop = 0xF774ECC4DD68F0C5ull;    // STOP_PARTICLE_FX_LOOPED(int, BOOL)
    static constexpr uint64_t kLoopOffsets = 0x36B017C42C5B56A0ull; // SET_PARTICLE_FX_LOOPED_OFFSETS(int, Vector3, Vector3)
    static constexpr uint64_t kToLocal = 0xD3651963B68394E5ull;     // GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS
    static constexpr uint64_t kLight = 0xF206D80B2D261FB3ull;       // DRAW_LIGHT_WITH_RANGE
    static constexpr uint32_t kCore = 0xC27BFEA1u;                  // the particle asset that is always loaded
    static constexpr int kHead = 31086;                             // SKEL_Head
    static constexpr std::size_t maxDrawn = 6, maxSparks = 4, maxFires = 10;
    static constexpr float drawnWithin = 150.f;
    static constexpr float pi = std::numbers::pi_v<float>;

    std::set<uint64_t> off_;
    static void say(const std::string &s) { logLine(("SixM powers: " + s).c_str()); }
    static bool yes(BOOL v) { return (uint32_t(v) & 0xFF) != 0; }
    static bool finite(const Vector3 &v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
    bool usable(uint64_t hash) const { return !off_.contains(hash); }
    bool worked(uint64_t hash, const char *name) {
        if (returned()) return true;
        if (off_.insert(hash).second) say(std::string(name) + " did not return; not used again this session");
        return false;
    }

    // ---- loops: sparks and fires ----------------------------------------------------------------------------------------
    int loop(const char *effect, const Entity &on, const Vector3 &offset, float scale) {
        if (!usable(kPtfxLoaded) || !usable(kUsePtfx) || !usable(kLoopOn)) return 0;
        const BOOL loaded = vh::invoke<BOOL>(kPtfxLoaded, kCore);
        if (!worked(kPtfxLoaded, "HAS_NAMED_PTFX_ASSET_LOADED") || !yes(loaded)) return 0;
        vh::invoke<void>(kUsePtfx, kCore);
        if (!worked(kUsePtfx, "USE_PARTICLE_FX_ASSET")) return 0;
        const int handle = vh::invoke<int>(kLoopOn, uint32_t(anim::joaat(effect)), on, offset, Vector3{}, scale, FALSE, FALSE, FALSE, FALSE, 0);
        return worked(kLoopOn, "START_PARTICLE_FX_LOOPED_ON_ENTITY") ? handle : 0;
    }
    void unloop(int &handle) {
        if (handle && usable(kStopLoop)) {
            vh::invoke<void>(kStopLoop, handle, FALSE);
            (void)worked(kStopLoop, "STOP_PARTICLE_FX_LOOPED");
        }
        handle = 0;
    }

    // ---- one beam -------------------------------------------------------------------------------------------------------
    struct Beam {
        Ped ped{};
        power::BeamView view;     ///< degrees as on the wire, over the game's own axes
        ULONGLONG since{}, sparksAt{};
        Vec3f eyes{}, end{};
        BodyAxes body;
        float reach{};
        int sparks{};
        bool seen{};
        std::array<bool, 5> hidden{};  ///< behind something, at 0, 1/4 ... 1 of its length
        unsigned look{};
    };
    std::map<uint64_t, Beam> beams_;  ///< by player entity; 0: the local player
    void drop(Beam &b) { unloop(b.sparks); }
    static Vec3f along(float heading, float pitch) {  // the game's: radians, counter-clockwise from north
        return {-std::sin(heading) * std::cos(pitch), std::cos(heading) * std::cos(pitch), std::sin(pitch)};
    }
    // Which way of asking for the head bone answers on this build is found out once and said in the log: a way that gives
    // the body's own place is no answer (larp::eyesOf).
    enum class Head : uint8_t { unknown, coords, index, name, none } head_{Head::unknown};
    unsigned headTries_{};
    static std::optional<Vec3f> headBy(const Ped &ped, Head way) {
        Vector3 v{};
        if (way == Head::coords) v = PED::GET_PED_BONE_COORDS(ped, kHead, Vector3{0.f, 0.f, 0.f});
        else {
            const int bone = way == Head::index ? PED::GET_PED_BONE_INDEX(ped, kHead) : ENTITY::GET_ENTITY_BONE_INDEX_BY_NAME(ped, int(anim::joaat("skel_head")));
            if (!returned() || bone < 0) return std::nullopt;
            v = ENTITY::GET_WORLD_POSITION_OF_ENTITY_BONE(ped, bone);
        }
        if (!returned() || !finite(v)) return std::nullopt;
        return Vec3f{v.x, v.y, v.z};
    }
    void findHead(const Ped &ped, const BodyAxes &body) {
        const bool last = ++headTries_ >= 30;
        std::string said;
        for (const Head way : {Head::coords, Head::index, Head::name}) {
            const auto h = headBy(ped, way);
            const bool good = h && usableHead(body.at.x, body.at.y, body.at.z, h->x, h->y, h->z);
            if (good && head_ == Head::unknown) head_ = way;
            char part[96];
            if (h) std::snprintf(part, sizeof part, " %s %.2f %.2f %.2f%s", way == Head::coords ? "coords" : way == Head::index ? "index" : "name", h->x - body.at.x, h->y - body.at.y, h->z - body.at.z, good ? "" : " (no)");
            else std::snprintf(part, sizeof part, " %s none", way == Head::coords ? "coords" : way == Head::index ? "index" : "name");
            said += part;
        }
        if (head_ == Head::unknown && last) head_ = Head::none;
        if (headTries_ == 1 || head_ != Head::unknown) say("head bone, from the body's place:" + said + (head_ == Head::none ? "; the eyes come from the body's axes" : ""));
    }
    std::optional<Vec3f> eyesOf(const Ped &ped, const PowersHost &powers, BodyAxes &body) {
        const auto axes = powers.axes(ped);
        if (!axes) return std::nullopt;
        body = *axes;
        if (head_ == Head::unknown) findHead(ped, body);
        return larp::eyesOf(body, head_ == Head::unknown || head_ == Head::none ? std::nullopt : headBy(ped, head_));
    }

    // ---- its look -------------------------------------------------------------------------------------------------------
    int core_{-1}, glow_{-1};
    bool spotsTried_{};
    /// Made once in %LOCALAPPDATA%\SixM\hud, as the race ring. Without them: squares.
    void loadSpots() {
        if (std::exchange(spotsTried_, true)) return;
        const char *local = std::getenv("LOCALAPPDATA");
        if (!local || !*local) return;
        std::error_code ec;
        const auto dir = std::filesystem::path(local) / SIXM_SERVICE_FOLDER / "hud";
        std::filesystem::create_directories(dir, ec);
        const auto load = [&](const char *name, const hud::Image &img) {
            const auto path = dir / name;
            if (!std::filesystem::exists(path, ec)) {
                const auto bytes = hud::encodePng(img);
                std::ofstream out(path, std::ios::binary);
                out.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
                if (!out) return -1;
            }
            const auto utf8 = path.u8string();
            return createTexture(reinterpret_cast<const char *>(utf8.c_str()));
        };
        core_ = load("heat-core-v1.png", hud::softSpot(0xFFF6E8, 0xFF7A4A, .62f));
        glow_ = load("heat-glow-v1.png", hud::softSpot(0xFF4A22, 0xE01208, .5f));
        if (core_ < 0 || glow_ < 0) say("the beam's images did not load; it is drawn with squares");
    }
    void spot(bool core, float x, float y, float px, const Vec3f &screen, float opacity) const {
        const float w = px / screen.x, h = px / screen.y;
        const int texture = core ? core_ : glow_;
        if (texture >= 0) drawImage(texture, x - w / 2, y - h / 2, w, h, opacity);
        else drawRect(x - w / 6, y - h / 6, w / 3, h / 3, (core ? 0xFFB07000u : 0xFF241000u) | uint32_t(opacity * 255.f));
    }
    void light(const Vec3f &at, float range, float intensity) {
        if (!usable(kLight)) return;
        GRAPHICS::DRAW_LIGHT_WITH_RANGE({at.x, at.y, at.z}, 255, 60, 24, range, intensity);
        (void)worked(kLight, "DRAW_LIGHT_WITH_RANGE");
    }
    static bool onScreen(const Vec3f &p, float &x, float &y) {
        const bool on = yes(GRAPHICS::GET_SCREEN_COORD_FROM_WORLD_COORD({p.x, p.y, p.z}, reinterpret_cast<Any>(&x), reinterpret_cast<Any>(&y)));
        return returned() && on && std::isfinite(x) && std::isfinite(y);
    }
    /// `screen`: the window in pixels. `lit`: 0 only the eyes glow, 1 the whole beam.
    void draw(Beam &b, PowersHost &powers, const Vec3f &cam, const Vec3f &screen, bool glowOnly) {
        const Vec3f d{b.end.x - b.eyes.x, b.end.y - b.eyes.y, b.end.z - b.eyes.z};
        const auto point = [&](float t) { return Vec3f{b.eyes.x + d.x * t, b.eyes.y + d.y * t, b.eyes.z + d.z * t}; };
        const auto away = [&](const Vec3f &p) { return std::hypot(p.x - cam.x, p.y - cam.y, p.z - cam.z); };
        // One look at one of its five places a frame: all of them within a tenth of a second.
        const unsigned k = b.look++ % unsigned(b.hidden.size());
        const Vec3f target = point(float(k) / float(b.hidden.size() - 1));
        const auto wall = powers.see(cam, target, b.ped);
        b.hidden[k] = wall && *wall < away(target) - .6f;

        const float px = screen.y / 1080.f;
        const auto size = [&](const Vec3f &p) { return std::clamp(40.f / std::max(away(p), 1.f), 1.4f, 9.f) * px; };
        float ex{}, ey{};
        if (!b.hidden[0] && !bodyHides(b.body, cam, b.eyes) && onScreen(b.eyes, ex, ey)) {
            spot(false, ex, ey, size(b.eyes) * 6.f, screen, .7f);
            spot(true, ex, ey, size(b.eyes) * 2.6f, screen, .95f);
        }
        light(b.eyes, 1.4f, 2.f);
        if (glowOnly) return;
        // A little before what it meets: a light inside the wall lights nothing.
        const float back = std::min(.4f, b.reach * .5f) / std::max(b.reach, .01f);
        light(point(1.f - back), 7.f, 14.f);
        constexpr int pieces = 32;
        struct At { float x{}, y{}, thick{}; bool on{}; };
        std::array<At, pieces + 1> at{};
        float lengthPx = 0, thick = 0;
        int seen = 0;
        for (int i = 0; i <= pieces; ++i) {
            // Short pieces at the eyes: one that begins behind the head is left out whole, and 2.5 m of the beam were missing.
            const float t = float(i * i) / float(pieces * pieces);
            const Vec3f p = point(t);
            At &a = at[std::size_t(i)];
            a.on = !b.hidden[std::size_t(std::lround(t * float(b.hidden.size() - 1)))] && !bodyHides(b.body, cam, p) && onScreen(p, a.x, a.y);
            a.thick = size(p);
            if (a.on) thick += a.thick, ++seen;
            if (i && a.on && at[std::size_t(i - 1)].on) lengthPx += std::hypot((a.x - at[std::size_t(i - 1)].x) * screen.x, (a.y - at[std::size_t(i - 1)].y) * screen.y);
        }
        const float mean = seen ? thick / float(seen) : 1.f;
        const BeamStroke stroke = BeamStroke::of(lengthPx, mean);
        for (const bool core : {false, true}) {
            const float step = core ? stroke.coreStep : stroke.glowStep, wide = (core ? stroke.coreWide : stroke.glowWide) / mean;
            float due = 0;  // pixels to the next spot
            for (int i = 1; i <= pieces; ++i) {
                const At &l = at[std::size_t(i - 1)], &r = at[std::size_t(i)];
                if (!l.on || !r.on) { due = 0; continue; }
                const float len = std::hypot((r.x - l.x) * screen.x, (r.y - l.y) * screen.y);
                for (; due < len; due += step) {
                    const float f = due / len;
                    spot(core, l.x + (r.x - l.x) * f, l.y + (r.y - l.y) * f, std::max((l.thick + (r.thick - l.thick) * f) * wide, step * 1.9f), screen, core ? .85f : .22f);
                }
                due -= len;
            }
        }
        if (const At &e = at[pieces]; e.on && b.reach < power::beamRangeM - .5f) {
            const float bloom = std::clamp(700.f / std::max(away(b.end), 1.f), 16.f, 150.f) * px;
            spot(false, e.x, e.y, bloom, screen, .8f);
            spot(true, e.x, e.y, bloom * .4f, screen, .95f);
        }
    }
    void sparks(Beam &b, bool wanted, ULONGLONG now) {
        if (!wanted || !usable(kLoopOffsets) || !usable(kToLocal)) { unloop(b.sparks); return; }
        const Vector3 at = vh::invoke<Vector3>(kToLocal, b.ped, Vector3{b.end.x, b.end.y, b.end.z});
        if (!worked(kToLocal, "GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS") || !finite(at)) { unloop(b.sparks); return; }
        if (!b.sparks) {
            if (now < b.sparksAt || std::size_t(std::count_if(beams_.begin(), beams_.end(), [](const auto &o) { return o.second.sparks != 0; })) >= maxSparks) return;
            b.sparksAt = now + 1000;
            b.sparks = loop("ent_amb_scrape_sparks_loop", b.ped, at, .8f);
            return;
        }
        vh::invoke<void>(kLoopOffsets, b.sparks, at, Vector3{});
        if (!worked(kLoopOffsets, "SET_PARTICLE_FX_LOOPED_OFFSETS")) unloop(b.sparks);
    }

    // ---- the local player -----------------------------------------------------------------------------------------------
    power::BeamEnergy energy_;
    Vector3 stood_{};
    /// Where the beam goes and how far; false: it cannot be on.
    bool aim(Beam &b, PowersHost &powers, float &heading, float &pitch) {
        const auto seen = powers.viewedFrom();
        if (!seen) return false;
        const Vector3 cam = *seen;
        const Vector3 rot = CAM::GET_GAMEPLAY_CAM_ROT(2);
        if (!returned() || !finite(rot)) return false;
        const auto eyes = eyesOf(b.ped, powers, b.body);
        if (!eyes) return false;
        b.eyes = *eyes;
        // What the middle of the screen is on, from the camera; then from the eyes to there.
        const Vec3f look = along(rot.z, rot.x), from{cam.x, cam.y, cam.z};
        const float behind = std::max(0.f, (eyes->x - cam.x) * look.x + (eyes->y - cam.y) * look.y + (eyes->z - cam.z) * look.z);
        const Vec3f start{from.x + look.x * behind, from.y + look.y * behind, from.z + look.z * behind};
        const Vec3f far_{start.x + look.x * power::beamRangeM, start.y + look.y * power::beamRangeM, start.z + look.z * power::beamRangeM};
        const float d = powers.see(start, far_, b.ped).value_or(power::beamRangeM);
        Vec3f to{start.x + look.x * d - eyes->x, start.y + look.y * d - eyes->y, start.z + look.z * d - eyes->z};
        if (d < 1.f || std::hypot(to.x, to.y, to.z) < 1.f) to = look;
        heading = std::atan2(-to.x, to.y);
        pitch = std::atan2(to.z, std::hypot(to.x, to.y));
        const Vec3f dir = along(heading, pitch);
        const Vec3f end{eyes->x + dir.x * power::beamRangeM, eyes->y + dir.y * power::beamRangeM, eyes->z + dir.z * power::beamRangeM};
        b.reach = std::clamp(powers.see(*eyes, end, b.ped).value_or(power::beamRangeM), .5f, power::beamRangeM);
        b.end = {eyes->x + dir.x * b.reach, eyes->y + dir.y * b.reach, eyes->z + dir.z * b.reach};
        return true;
    }
    void face(const Ped &ped, float heading, float dt) {
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
        if (!returned() || !finite(at) || dt <= 0.f) return;
        const float speed = std::hypot(at.x - stood_.x, at.y - stood_.y) / dt;
        stood_ = at;
        if (speed > .8f) return;  // walking: the game turns it
        const float is = ENTITY::GET_ENTITY_HEADING(ped);
        if (!returned() || !std::isfinite(is)) return;
        const float off = std::remainder(heading - is, 2.f * pi);
        if (std::abs(off) < .12f) return;
        ENTITY::SET_ENTITY_HEADING(ped, is + off * (1.f - std::exp(-dt / .08f)));
        (void)returned();
    }
    void local(const CharacterCapture &capture, const RemotePowersV1 &grant, PowersHost &powers, const PowerBlock &block, float dt, ULONGLONG now) {
        DWORD foreground{};
        GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
        bool want = !block && foreground == GetCurrentProcessId() && (GetAsyncKeyState('H') & 0x8000) != 0;
        want = (want || (powers.beamAsked(now) && !block.dark)) && (grant.powers & power::heat) && powers.canSee() && !powers.holding();
        Ped ped{};
        if (want) {
            ped = PLAYER::PLAYER_PED_ID();
            const auto is = [](BOOL v) { return yes(v) && returned(); };
            want = returned() && ped.valid() && ped == capture.last && !is(ENTITY::IS_ENTITY_DEAD(ped)) && !is(PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE)) &&
                   !is(PED::IS_PED_RAGDOLL(ped)) && !is(PED::IS_PED_SWIMMING(ped));
        }
        const bool was = energy_.on(), on = energy_.step(now, want);
        const auto it = beams_.find(0);
        if (!on) {
            if (was) say("heat vision off, " + std::to_string(int(energy_.share() * 100)) + "% left");
            if (it != beams_.end()) drop(it->second), beams_.erase(it);
            powers.setBeam(false, 0, 0, 0, now);
            return;
        }
        Beam &b = beams_[0];
        if (!b.since) b.since = now;
        b.ped = ped;
        b.seen = true;
        float heading{}, pitch{};
        if (!aim(b, powers, heading, pitch)) { b.seen = false; powers.setBeam(false, 0, 0, 0, now); return; }
        if (!was) {
            char line[160];
            std::snprintf(line, sizeof line, "heat vision on: heading %.0f pitch %.0f, %.1f m to what it meets", heading * 180.f / pi, pitch * 180.f / pi, b.reach);
            say(line);
        }
        powers.setBeam(true, heading, pitch, b.reach, now);
        powerGate.used(now);
        if (!powerGate.local) face(ped, heading, dt);
    }

    // ---- burning cars and people ---------------------------------------------------------------------------------------------------
    struct Fire { uint64_t car{}; ULONGLONG until{}, tried{}; Entity on{}; int fx{}; bool person{}; };
    std::vector<Fire> fires_;
    void burn(NpcHost &npcs, StrongCars &cars, ULONGLONG now) {
        for (auto &f : fires_) {
            Vehicle vehicle{};
            Ped person{};
            const bool there = f.person ? npcs.shownPed(f.car, person) : cars.shownCar(f.car, vehicle);
            const Entity car = f.person ? Entity(person) : Entity(vehicle);
            if (f.fx && (!there || !(car == f.on))) unloop(f.fx);
            if (now >= f.until) { unloop(f.fx); continue; }
            if (!there) continue;
            if (!f.fx && now >= f.tried) {
                f.tried = now + 1000;
                f.on = car;
                f.fx = f.person ? loop("veh_engine_fire_wrecked_plume", car, Vector3{0.f, 0.f, .1f}, .35f)
                                : loop("veh_engine_fire_wrecked_plume", car, Vector3{0.f, 1.3f, .5f}, 1.f);
            }
            const Vector3 at = ENTITY::GET_ENTITY_COORDS(car, FALSE);
            if (returned() && finite(at)) light({at.x, at.y, at.z + 1.f}, f.person ? 3.f : 6.f, 3.f + std::sin(float(now % 6283) / 90.f));
        }
        std::erase_if(fires_, [&](const Fire &f) { return now >= f.until; });
    }
    void clear() {
        for (auto &[who, b] : beams_) drop(b);
        beams_.clear();
        for (auto &f : fires_) unloop(f.fx);
        fires_.clear();
    }
    uint64_t lastUs_{};

  public:
    /// The server: this car or person burns until then (GetTickCount64).
    void burns(uint64_t car, ULONGLONG until, ULONGLONG now, bool person = false) {
        if (now >= until) return;
        std::erase_if(fires_, [&](Fire &f) { return f.car == car && (unloop(f.fx), true); });
        if (fires_.size() >= maxFires) unloop(fires_.front().fx), fires_.erase(fires_.begin());
        fires_.push_back({car, until, 0, {}, 0, person});
        say(std::string(person ? "person" : "car") + " burns entity=" + std::to_string(car) + " for " + std::to_string(until - now) + " ms");
    }
    /// Every frame, after PowersHost and PowerMovesHost. True: call again next frame.
    bool frame(const CharacterCapture &capture, RemoteReservations &remotes, NpcHost &npcs, StrongCars &cars, PowersHost &powers, const PowerBlock &block) {
        const auto now = GetTickCount64();
        const auto us = presentationMicros();
        const float dt = lastUs_ && us > lastUs_ ? std::min(float(us - lastUs_) / 1e6f, .1f) : 0.f;
        lastUs_ = us;
        const auto *grant = powers.granted();
        if (!grant || !capture.available) {
            if (!beams_.empty() || !fires_.empty()) clear();
            (void)energy_.step(now, false);
            powers.setBeam(false, 0, 0, 0, now);
            return false;
        }
        for (auto &[who, b] : beams_) b.seen = false;
        if (permittedNow()) local(capture, *grant, powers, block, dt, now);
        for (uint32_t i = 0; i < grant->count; ++i) {
            const auto &slot = grant->slots[i];
            if (!(slot.active & PowerState::beam) || !slot.aims) continue;
            uint64_t ticket{}, model{};
            Vector3 at{};
            Ped ped{};
            if (!remotes.replicaOf(slot.entity, ticket, at, model) || !ticket || RemoteReservations::replicaHandle(ticket, ped) != 1) continue;
            BodyAxes body;
            const auto eyes = eyesOf(ped, powers, body);
            if (!eyes) continue;
            Beam &b = beams_[slot.entity];
            if (!b.since) {
                b.since = now;
                say("heat vision of another player: entity=" + std::to_string(slot.entity));
            }
            if (!(b.ped == ped)) drop(b), b.ped = ped;
            b.view.step(PowerAim::of(-slot.aimHeading * 180.f / pi, slot.aimPitch * 180.f / pi, slot.aimReach), dt);
            b.reach = slot.aimReach;
            b.eyes = *eyes;
            b.body = body;
            const Vec3f dir = along(-b.view.yaw() * pi / 180.f, b.view.pitch() * pi / 180.f);
            b.end = {eyes->x + dir.x * b.reach, eyes->y + dir.y * b.reach, eyes->z + dir.z * b.reach};
            b.seen = true;
        }
        std::erase_if(beams_, [&](auto &e) { return !e.second.seen && (drop(e.second), true); });
        burn(npcs, cars, now);
        if (beams_.empty()) return !fires_.empty() || (grant->powers & power::heat) != 0;
        if (block.dark) {  // the beams go on, but nothing shows through a curtain
            for (auto &[who, b] : beams_) unloop(b.sparks);
            return true;
        }
        loadSpots();

        const auto seen = powers.viewedFrom();
        RECT window{};
        if (!seen || !GetClientRect(GetForegroundWindow(), &window) || window.right < 100 || window.bottom < 100) return true;
        const Vec3f cam{seen->x, seen->y, seen->z}, screen{float(window.right), float(window.bottom), 0};
        std::vector<std::pair<float, Beam *>> order;
        for (auto &[who, b] : beams_) {
            const float d = std::min(std::hypot(b.eyes.x - cam.x, b.eyes.y - cam.y, b.eyes.z - cam.z), std::hypot(b.end.x - cam.x, b.end.y - cam.y, b.end.z - cam.z));
            order.emplace_back(who ? d : 0.f, &b);
        }
        std::sort(order.begin(), order.end(), [](const auto &l, const auto &r) { return l.first < r.first; });
        for (std::size_t i = 0; i < order.size(); ++i) {
            Beam &b = *order[i].second;
            const bool shown = i < maxDrawn && order[i].first <= drawnWithin, glow = now - b.since < power::beamGlowMs;
            if (shown) draw(b, powers, cam, screen, glow);
            sparks(b, shown && !glow && b.reach < power::beamRangeM - .5f, now);
        }
        if (beams_.contains(0)) {  // what is left
            drawRect(.46f, .93f, .08f, .006f, 0x110718B0u);
            drawRect(.46f, .93f, .08f * energy_.share(), .006f, 0xFF3D8BE0u);
        }
        return true;
    }
};
