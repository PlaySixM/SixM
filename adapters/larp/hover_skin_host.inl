// Skyhook hoverbike, the look in the game (docs/developers/HOVERBIKE_LOOK.md).
// Included by hover_host.inl; the rules are in hover_fx.hpp (included at the top of vicehook_callback.cpp).
//
// Two looks, chosen by what this game has:
//   - our own model: when the player's SixM has registered the four props sixm_skyhook_* (built on the player's PC from
//     our mesh, docs/developers/HOVERBIKE_LOOK.md). They are attached to the Pulsebike, which is then faded out; the
//     rider sits on it as before. Four props a bike: shell, works and the fins of each side.
//   - without them, or after anything unexpected: the stock Pulsebike with the same light, jet, dust, spray and flares.
//
// The bike's place, turn, speed, gravity and collision are never written here. What is put on it (its alpha) is taken
// off again when it is let go of. A native that does not return is not used again this session, with one log line.
//
// IN-GAME CHECK (nothing here was seen yet): the props are drawn; the Pulsebike at alpha 0 leaves rider and props
// visible; the attachment's angles; each effect's name, direction and size (hover_fx.hpp has the names tried in turn).
struct HoverSkin {
    /// Once per frame per visible bike. False: nothing could be shown, the caller draws its simple exhaust.
    bool frame(const HoverLook &look, Vehicle car) {
        const uint64_t now = GetTickCount64();
        if (off_ || !car.valid()) return false;
        if (const auto it = bikes_.find(look.entity); bikes_.empty() || (it != bikes_.end() && it->second.pass == pass_)) step(now);
        const Vector3 at = ENTITY::GET_ENTITY_COORDS(car, FALSE);
        if (!returned() || !std::isfinite(at.x + at.y + at.z)) return false;
        auto &b = bikes_[look.entity];
        if (b.spawn != look.spawn || !(b.car == car)) {  // a new bike, or the same one made again by the game
            release(b);
            b = {};
            b.spawn = look.spawn, b.car = car;
        }
        b.seen = now, b.pass = pass_;
        b.heat = fx::eased(b.heat, fx::demand(look), dt_);
        const float metres = haveEye_ ? std::hypot(at.x - eye_.x, at.y - eye_.y, at.z - eye_.z) : 0.f;
        const auto share = crowd_.see(look.entity, metres, now);
        const bool own = dress(b, car, at, look, share, now);
        const auto spots = fx::places(own);
        const Frame f = axes(car, at);
        const auto burn = fx::burn(look, b.heat);
        const bool full = share == fx::Share::full && f.ok;
        loops(b, car, look, burn, spots, f, full, now);
        if (f.ok && metres < 220.f && burn.lightStrength > 0.f) {
            const float beat = 1.f + .06f * std::sin(float(now % 100000) * .021f + float(look.entity % 7));
            const auto nozzle = spots.nozzles == 1 ? spots.nozzle[0] : HoverPoint{0.f, spots.nozzle[0].y, spots.nozzle[0].z};
            light(f.out({nozzle.x, nozzle.y - .22f, nozzle.z}), burn.jet, burn.lightRange, burn.lightStrength * beat);
            if (full && look.height >= 0.f && look.height < 4.f) light(f.out(spots.under), fx::idleGlow, 2.2f, 1.6f * beat);
        }
        const unsigned shots = b.rockets.fresh(look.rocketSerial), drops = b.flares.fresh(look.flareSerial);
        if (shots && f.ok) b.flashUntil = now + 130, b.flashPod = look.rocketPod & 1, muzzle(f, spots.pod[b.flashPod], metres, own);
        if (now < b.flashUntil && f.ok) light(f.out(spots.pod[b.flashPod]), {1.f, .72f, .38f}, 9.f, 12.f * float(b.flashUntil - now) / 130.f);
        if (drops && f.ok && metres < 400.f) drop(f, f.out(spots.flares), b.going, now);
        if (now - b.wasAt >= 60) {  // its speed, for the flares it throws
            if (const float t = float(now - b.wasAt) / 1000.f; b.wasAt && t < .5f) b.going = Vector3{(at.x - b.was.x) / t, (at.y - b.was.y) / t, (at.z - b.was.z) / t};
            b.was = at, b.wasAt = now;
        }
        return own || started_;
    }
    /// The bike is no longer shown.
    void gone(Id entity, Id spawn) {
        const auto it = bikes_.find(entity);
        if (it == bikes_.end() || it->second.spawn != spawn) return;
        release(it->second);
        bikes_.erase(it);
        crowd_.drop(entity);
        if (!bikes_.empty()) return;
        for (auto &f : burning_) stop(f.fx);  // nobody calls every frame any more
        burning_.clear();
    }

  private:
    using Hashes = std::array<uint64_t, 4>;
    struct Fx { int handle{}; uint64_t again{}; const sixm::larp::hoverfx::Effect *what{}; };
    struct Bike {
        Id spawn{};
        Vehicle car{};
        unsigned pass{};
        uint64_t seen{}, fadedAt{}, checkedAt{}, flashUntil{}, wasAt{};
        float heat{}, blades{-1.f}, lift{HoverPoints::standsUp}, liftShown{};
        Vector3 was{}, going{};
        Object body[2]{}, blade[2]{};  ///< blade: right, left
        bool shown{};
        unsigned lost{}, flashPod{};
        Fx jet[2]{}, boost{}, wash{};
        bool water{};
        uint64_t checkedFx{}, puffAt{};
        unsigned nozzles{};
        sixm::larp::hoverfx::Serial rockets{}, flares{};
    };
    struct Frame {
        Vector3 at{}, right{}, ahead{}, up{};
        bool ok{};
        Vector3 out(const HoverPoint &p) const {
            return Vector3{at.x + right.x * p.x + ahead.x * p.y + up.x * p.z, at.y + right.y * p.x + ahead.y * p.y + up.y * p.z,
                           at.z + right.z * p.x + ahead.z * p.y + up.z * p.z};
        }
    };
    struct Burning { sixm::larp::hoverfx::Flare flare; Fx fx{}; uint64_t nextFx{}; };
    struct fx {  // hover_fx.hpp by a short name (a namespace alias cannot stand in a class)
        using Share = sixm::larp::hoverfx::Share;
        using Effect = sixm::larp::hoverfx::Effect;
        using Colour = sixm::larp::hoverfx::Colour;
        using Burn = sixm::larp::hoverfx::Burn;
        using Places = sixm::larp::hoverfx::Places;
        static constexpr auto idleGlow = sixm::larp::hoverfx::idleGlow;
        static float eased(float a, float b, float t) { return sixm::larp::hoverfx::eased(a, b, t); }
        static float demand(const HoverLook &l) { return sixm::larp::hoverfx::demand(l); }
        static Burn burn(const HoverLook &l, float h) { return sixm::larp::hoverfx::burn(l, h); }
        static Places places(bool own) { return sixm::larp::hoverfx::places(own); }
    };
    static constexpr uint64_t kInImage = 0x8E930071290C4928ull, kRequestModel = 0x9DB903CF05D701C5ull, kModelLoaded = 0x622A2E49ED7C4747ull,
                              kAttach = 0x54F86920946442C7ull, kAttachedTo = 0x6B68FAC1EAB5C3ADull, kLight = 0xF206D80B2D261FB3ull,
                              kFxLoaded = 0x6EC70A299A448D0Dull, kFxRequest = 0x43F2B1700D4DCAC4ull, kFxUse = 0x3DCB22ED5EF24F80ull,
                              kFxOnEntity = 0x5841BD5608DDAE5Full, kFxAt = 0x98DF1D7AC33CD18Cull, kFxOnce = 0xAEF262DAD70A4BA1ull,
                              kFxStop = 0xF774ECC4DD68F0C5ull, kFxExists = 0x9E1770D5622A500Aull, kFxScale = 0x672F6C48E561E3F2ull,
                              kFxColour = 0x9E39EF33DC678603ull, kFxEvolve = 0x4F05327FC98B0C76ull, kFxMove = 0x36B017C42C5B56A0ull;

    bool off_{}, started_{};  ///< started_: an effect or a light works, so the caller's simple exhaust is not needed
    uint64_t tick_{}, us_{};
    unsigned pass_{1};  ///< frames: a new one begins when a bike comes round again
    float dt_{};
    Vector3 eye_{};
    bool haveEye_{};
    std::map<Id, Bike> bikes_;
    sixm::larp::hoverfx::Crowd crowd_;
    std::vector<Burning> burning_;
    std::map<uint64_t, bool> natives_;
    std::map<const void *, int> chosen_;  ///< a list of effect names: the one that starts; -1 none of them
    // our model
    enum class Model : uint8_t { unknown, asked, ready, none } model_{};
    uint64_t modelAt_{}, modelNext_{};
    unsigned made_{}, looked_{};
    static const Hashes &keys() {
        static const Hashes k{sixm::rage::key64("sixm_skyhook_shell"), sixm::rage::key64("sixm_skyhook_works"), sixm::rage::key64("sixm_skyhook_blade_r"),
                              sixm::rage::key64("sixm_skyhook_blade_l")};
        return k;
    }

    static void say(const std::string &what) { logLine(("SixM Skyhook look: " + what).c_str()); }
    bool usable(uint64_t hash) {
        const auto it = natives_.find(hash);
        return it != natives_.end() ? it->second : natives_[hash] = nativeExists(hash) != FALSE;
    }
    bool ok(uint64_t hash, const char *name) {
        if (returned()) return true;
        natives_[hash] = false;
        say(std::string(name) + " failed; not used again this session");
        return false;
    }
    /// Once a frame, before the first bike: the clock, the camera, the flares in the air, bikes nobody told about any more.
    void step(uint64_t now) {
        const auto us = uint64_t(presentationMicros());  // GetTickCount64 stands still for 15 ms at a time
        dt_ = us_ && us > us_ && us - us_ < 1000000 ? float(us - us_) * 1e-6f : 0.f;
        us_ = us, tick_ = now;
        ++pass_;
        made_ = 0;
        const auto eye = CAM::GET_FINAL_RENDERED_CAM_COORD();
        haveEye_ = returned() && std::isfinite(eye.x + eye.y + eye.z);
        if (haveEye_) eye_ = eye;
        for (auto it = bikes_.begin(); it != bikes_.end();) {
            if (now - it->second.seen < 3000) { ++it; continue; }
            release(it->second);
            crowd_.drop(it->first);
            it = bikes_.erase(it);
        }
        burnFlares(now);
        look(now);
    }

    // ---- our own model ----
    /// Whether this game has our props, asked again for a while: the player's SixM may still be building them.
    void look(uint64_t now) {
        if (now < modelNext_) return;
        if (model_ == Model::unknown) {
            modelNext_ = now + 10000;
            if (!usable(kInImage) || !usable(kRequestModel) || !usable(kModelLoaded) || !usable(kAttach)) { model_ = Model::none; return; }
            for (const auto k : keys()) {
                const auto there = vh::invoke<uint64_t>(kInImage, k);
                if (!ok(kInImage, "IS_MODEL_IN_CDIMAGE")) { model_ = Model::none; return; }
                if (!(there & 0xFF)) {
                    if (++looked_ == 1) say("our own model is not in this game; the Pulsebike with effects is shown");
                    if (looked_ >= 30) model_ = Model::none;
                    return;
                }
            }
            say("our own model found, loading");
            ownFilesWatch(30000);  // a game that ends over it starts without it (stream_seam.hpp watch)
            model_ = Model::asked, modelAt_ = now;
        }
        if (model_ != Model::asked) return;
        modelNext_ = now + 250;
        bool all = true;
        for (const auto k : keys()) {
            vh::invoke<void>(kRequestModel, k, FALSE);
            if (!ok(kRequestModel, "REQUEST_MODEL")) return fail("a prop could not be asked for");
            const auto there = vh::invoke<uint64_t>(kModelLoaded, k);
            if (!ok(kModelLoaded, "HAS_MODEL_LOADED")) return fail("a prop could not be asked for");
            all = all && (there & 0xFF);
        }
        if (all) model_ = Model::ready, say("our own model loaded after " + std::to_string(now - modelAt_) + " ms");
        else if (now - modelAt_ > 30000) fail("our own model did not load in 30 s");
    }
    /// The Pulsebike again, everywhere, for the rest of the session.
    void fail(const char *why) {
        model_ = Model::none;
        say(std::string(why) + "; the Pulsebike with effects is shown instead");
        for (auto &[id, b] : bikes_) undress(b);
    }
    static bool there(const Entity &e) {
        if (!e.valid()) return false;
        const BOOL is = ENTITY::DOES_ENTITY_EXIST(e);
        return returned() && (uint32_t(is) & 0xFF);
    }
    static void remove(Object &o) {
        if (there(o)) {
            ENTITY::SET_ENTITY_AS_MISSION_ENTITY(o, TRUE, TRUE);
            Entity ref = o;
            ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&ref));
            (void)returned();
        }
        o = Object{};
    }
    void undress(Bike &b) {
        for (auto &o : b.blade) remove(o);
        for (auto &o : b.body) remove(o);
        if (b.fadedAt && there(b.car)) {
            ENTITY::RESET_ENTITY_ALPHA(b.car);
            if (!returned()) say("the Pulsebike's alpha could not be put back");
        }
        b.fadedAt = 0, b.blades = -1.f, b.shown = false;
    }
    bool attach(const Object &o, Vehicle car, const HoverPoint &at, const HoverPoint &turn) {
        const Vector3 offset{at.x, at.y, at.z}, rotation{turn.x, turn.y, turn.z};  // radians (player_state_host.inl)
        vh::invoke<void>(kAttach, o, car, 0, offset, rotation, FALSE, FALSE, FALSE, FALSE, 2);
        return ok(kAttach, "ATTACH_ENTITY_TO_ENTITY");
    }
    /// One prop, hidden and without collision until the whole bike is there. At most two new ones a frame.
    bool make(Object &o, uint64_t key, Vehicle car, const Vector3 &at, const HoverPoint &place, const HoverPoint &turn) {
        if (o.valid()) return true;
        if (made_ >= 2) return false;
        ++made_;
        if (!spawnObject(key, at, &o) || !o.valid()) { o = Object{}; fail("a prop of our own model was not created"); return false; }
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(o, TRUE, TRUE);
        ENTITY::SET_ENTITY_VISIBLE(o, FALSE);
        ENTITY::SET_ENTITY_COLLISION(o, FALSE, FALSE, FALSE);  // the flight side's line tests must not meet it
        if (!attach(o, car, place, turn)) { fail("a prop of our own model could not be attached"); return false; }
        return true;
    }
    /// Our model on this bike. True: it is there and the Pulsebike under it is faded out.
    bool dress(Bike &b, Vehicle car, const Vector3 &at, const HoverLook &l, sixm::larp::hoverfx::Share share, uint64_t now) {
        namespace hf = sixm::larp::hoverfx;
        if (model_ != Model::ready) return false;
        if (share == hf::Share::none) {
            if (b.shown || b.body[0].valid()) undress(b);
            return false;
        }
        if (!dressedOnce_ && !b.body[0].valid()) ownFilesWatch(15000);
        b.lift = hf::standing(b.lift, l.engaged, b.shown ? dt_ : 1.f);
        if (!b.body[0].valid()) b.liftShown = b.lift;
        for (unsigned i = 0; i < 2; ++i)
            if (!make(b.body[i], keys()[i], car, at, {0.f, 0.f, b.liftShown}, {})) return false;
        for (unsigned i = 0; i < 2; ++i) {
            const auto p = hf::finPose(i, l.blades, b.liftShown);
            if (!make(b.blade[i], keys()[2 + i], car, at, p.at, p.turn)) return false;
        }
        if (!b.shown) {
            const BOOL on = vh::invoke<BOOL>(kAttachedTo, b.body[0], car);
            if (!returned() || !(uint32_t(on) & 0xFF)) { fail("our own model does not stay on the bike"); return false; }
            for (auto &o : b.body) ENTITY::SET_ENTITY_VISIBLE(o, TRUE);
            for (auto &o : b.blade) ENTITY::SET_ENTITY_VISIBLE(o, TRUE);
            b.shown = true, b.checkedAt = now;
            if (!dressedOnce_) dressedOnce_ = true, say("our own model is on a bike");
        }
        const bool risen = b.lift != b.liftShown;
        if (risen) {
            b.liftShown = b.lift;
            for (auto &o : b.body)
                if (!attach(o, car, {0.f, 0.f, b.lift}, {})) { fail("our own model could not be moved"); return false; }
        }
        if (risen || hf::bladeMoved(b.blades, l.blades)) {
            for (unsigned i = 0; i < 2; ++i) {
                const auto p = hf::finPose(i, l.blades, b.lift);
                if (!attach(b.blade[i], car, p.at, p.turn)) { fail("the fins could not be moved"); return false; }
            }
            b.blades = l.blades;
        }
        if (!b.fadedAt || now - b.fadedAt > 500) {  // the game's own fading must not bring it back
            ENTITY::SET_ENTITY_ALPHA(car, 0, FALSE);
            if (!returned()) { fail("the Pulsebike could not be faded out"); return false; }
            b.fadedAt = now;
        }
        if (now - b.checkedAt > 1000) {
            b.checkedAt = now;
            const bool all = there(b.body[0]) && there(b.body[1]) && there(b.blade[0]) && there(b.blade[1]);
            if (!all) {  // the game took one: all made again, three times at most
                undress(b);
                if (++b.lost > 3) fail("the game keeps removing our own model");
                return false;
            }
        }
        return true;
    }
    bool dressedOnce_{};

    // ---- light and particles ----
    Frame axes(Vehicle car, const Vector3 &at) {
        Frame f;
        f.at = at;
        const auto ahead = ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(car, Vector3{0.f, 1.f, 0.f});
        const bool a = returned();
        const auto up = ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(car, Vector3{0.f, 0.f, 1.f});
        if (!a || !returned()) return f;
        f.ahead = Vector3{ahead.x - at.x, ahead.y - at.y, ahead.z - at.z}, f.up = Vector3{up.x - at.x, up.y - at.y, up.z - at.z};
        const auto one = [](const Vector3 &v) { const float n = std::hypot(v.x, v.y, v.z); return std::isfinite(n) && std::abs(n - 1.f) < .1f; };
        f.right = Vector3{f.ahead.y * f.up.z - f.ahead.z * f.up.y, f.ahead.z * f.up.x - f.ahead.x * f.up.z, f.ahead.x * f.up.y - f.ahead.y * f.up.x};
        f.ok = one(f.ahead) && one(f.up) && one(f.right);
        return f;
    }
    void light(const Vector3 &at, const fx::Colour &c, float range, float strength) {
        if (!usable(kLight) || !(strength > .01f)) return;
        const auto byte = [](float v) { return int(std::clamp(v, 0.f, 1.f) * 255.f); };
        GRAPHICS::DRAW_LIGHT_WITH_RANGE(at, byte(c.r), byte(c.g), byte(c.b), range, strength);
        if (ok(kLight, "DRAW_LIGHT_WITH_RANGE")) started_ = true;
    }
    static int hash(std::string_view s) { return int(rworld::joaat(std::string(s).c_str())); }
    /// The asset is in memory and chosen for the next effect. 0 not yet, 1 yes, -1 it cannot be used.
    int use(std::string_view asset, uint64_t now) {
        if (!usable(kFxLoaded) || !usable(kFxRequest) || !usable(kFxUse)) return -1;
        const Hash a = Hash(hash(asset));
        const BOOL is = vh::invoke<BOOL>(kFxLoaded, a);
        if (!ok(kFxLoaded, "HAS_NAMED_PTFX_ASSET_LOADED")) return -1;
        if (!(uint32_t(is) & 0xFF)) {
            auto &since = assets_[a];
            if (!since) since = now;
            if (now - since > 15000) return -1;
            vh::invoke<void>(kFxRequest, a);
            return ok(kFxRequest, "REQUEST_NAMED_PTFX_ASSET") ? 0 : -1;
        }
        vh::invoke<void>(kFxUse, a);
        return ok(kFxUse, "USE_PARTICLE_FX_ASSET") ? 1 : -1;
    }
    std::map<Hash, uint64_t> assets_;
    /// Starts the first name of the list that starts, on the bike or (car invalid) in the world.
    template <std::size_t N>
    bool start(Fx &f, const std::array<sixm::larp::hoverfx::Effect, N> &names, const Entity &on, const Vector3 &at, float scale, uint64_t now) {
        const uint64_t native = on.valid() ? kFxOnEntity : kFxAt;
        if (f.handle) return true;
        if (now < f.again || !usable(native)) return false;
        f.again = now + 400;
        const auto pick = chosen_.try_emplace(&names, 0).first;
        if (pick->second < 0) return false;
        for (; pick->second < int(N); ++pick->second) {
            const auto &e = names[std::size_t(pick->second)];
            const int ready = use(e.asset, now);
            if (!ready) return false;
            if (ready > 0) {
                const Vector3 rotation{0.f, 0.f, e.turn ? 180.f : 0.f};
                const int h = on.valid() ? vh::invoke<int>(kFxOnEntity, hash(e.name), on, at, rotation, scale * e.scale, FALSE, FALSE, FALSE, FALSE, 0)
                                         : vh::invoke<int>(kFxAt, hash(e.name), at, rotation, scale * e.scale, FALSE, FALSE, FALSE, FALSE, 0);
                if (!ok(native, "START_PARTICLE_FX_LOOPED")) return false;
                if (h) {
                    f.handle = h, f.what = &e;
                    if (said_.insert(std::string(e.name)).second) say("effect " + std::string(e.asset) + "/" + std::string(e.name) + " starts");
                    return true;
                }
            }
            say("effect " + std::string(e.asset) + "/" + std::string(e.name) + " does not start");
        }
        pick->second = -1;
        return false;
    }
    std::set<std::string> said_;
    void stop(Fx &f) {
        if (f.handle && usable(kFxStop)) {
            vh::invoke<void>(kFxStop, f.handle, FALSE);
            (void)ok(kFxStop, "STOP_PARTICLE_FX_LOOPED");
        }
        f.handle = 0;
    }
    void shape(Fx &f, float scale, const fx::Colour &c, float throttle) {
        if (!f.handle) return;
        if (usable(kFxScale)) GRAPHICS::SET_PARTICLE_FX_LOOPED_SCALE(f.handle, scale * f.what->scale), (void)ok(kFxScale, "SET_PARTICLE_FX_LOOPED_SCALE");
        if (usable(kFxColour)) GRAPHICS::SET_PARTICLE_FX_LOOPED_COLOUR(f.handle, c.r, c.g, c.b, FALSE), (void)ok(kFxColour, "SET_PARTICLE_FX_LOOPED_COLOUR");
        if (throttle >= 0.f && usable(kFxEvolve)) 
            GRAPHICS::SET_PARTICLE_FX_LOOPED_EVOLUTION(f.handle, hash("throttle"), throttle, FALSE), (void)ok(kFxEvolve, "SET_PARTICLE_FX_LOOPED_EVOLUTION");
    }
    void loops(Bike &b, Vehicle car, const HoverLook &l, const fx::Burn &burn, const fx::Places &p, const Frame &axis, bool full, uint64_t now) {
        namespace hf = sixm::larp::hoverfx;
        if (!full || !(burn.scale > 0.f)) {
            for (auto *f : {&b.jet[0], &b.jet[1], &b.boost, &b.wash}) stop(*f);
            return;
        }
        if (b.checkedFx + 2000 < now) {  // the game ended some (a cutscene, a load): made again
            b.checkedFx = now;
            for (auto *f : {&b.jet[0], &b.jet[1], &b.boost, &b.wash})
                if (f->handle && usable(kFxExists)) {
                    const BOOL is = GRAPHICS::DOES_PARTICLE_FX_LOOPED_EXIST(f->handle);
                    if (ok(kFxExists, "DOES_PARTICLE_FX_LOOPED_EXIST") && !(uint32_t(is) & 0xFF)) f->handle = 0;
                }
        }
        if (b.nozzles != p.nozzles) {  // the other look now: the flame moves
            for (auto *f : {&b.jet[0], &b.jet[1], &b.boost}) stop(*f);
            b.nozzles = p.nozzles;
        }
        const auto spot = [](const HoverPoint &q) { return Vector3{q.x, q.y, q.z}; };
        const float share = p.nozzles == 2 ? .72f : 1.f;  // two small flames for one
        bool flame = false;
        for (unsigned i = 0; i < p.nozzles; ++i)
            if (start(b.jet[i], hf::jetNames, car, spot(p.nozzle[i]), burn.scale * share, now)) shape(b.jet[i], burn.scale * share, burn.jet, std::max(burn.heat, burn.boost)), flame = true;
        if (burn.boost > .05f) {
            const HoverPoint middle{0.f, p.nozzle[0].y, p.nozzle[0].z};
            if (start(b.boost, hf::boostNames, car, spot(middle), .5f, now)) shape(b.boost, .30f + .30f * burn.boost, {.62f, .55f, 1.f}, -1.f);
        } else stop(b.boost);
        // Dust or spray: at the surface, wherever the bike hangs above it.
        if (b.wash.handle && b.water != l.overWater) stop(b.wash);
        if (burn.wash > .04f) {
            const Vector3 ground{0.f, -.1f, -std::max(.05f, l.height - .06f)};
            b.water = l.overWater;
            if (l.overWater ? start(b.wash, hf::sprayNames, car, ground, .3f, now) : start(b.wash, hf::dustNames, car, ground, .3f, now)) {
                shape(b.wash, .15f + .38f * burn.wash, {1.f, 1.f, 1.f}, -1.f);
                if (usable(kFxMove)) GRAPHICS::SET_PARTICLE_FX_LOOPED_OFFSETS(b.wash.handle, ground, Vector3{}), (void)ok(kFxMove, "SET_PARTICLE_FX_LOOPED_OFFSETS");
            }
        } else stop(b.wash);
        if (!flame && now >= b.puffAt) {  // none of the loops: the flame the garage bikes already have, puff by puff
            b.puffAt = now + (burn.boost > .3f ? 48 : 110);
            if (axis.ok) puff(axis.out(p.nozzle[0]), axis.ahead, .4f + 1.3f * std::max(burn.heat * .6f, burn.boost), now);
        }
    }
    /// The one flame known to play in the game, out of the back of `ahead`.
    void puff(const Vector3 &at, const Vector3 &ahead, float scale, uint64_t now) {
        if (!usable(kFxOnce) || use("core", now) <= 0) return;
        constexpr float deg = 180.f / std::numbers::pi_v<float>;
        const Vector3 rotation{-std::asin(std::clamp(ahead.z, -1.f, 1.f)) * deg, 0.f, std::atan2(ahead.x, -ahead.y) * deg};
        (void)vh::invoke<int>(kFxOnce, hash("veh_exhaust_flame"), at, rotation, scale, FALSE, FALSE, FALSE, FALSE, 0);
        if (ok(kFxOnce, "START_PARTICLE_FX_NON_LOOPED_AT_COORD")) started_ = true;
    }
    /// A rocket leaves a pod: a flame forwards, and one back out of the tube where there is no nose behind it.
    void muzzle(const Frame &f, const HoverPoint &pod, float metres, bool nose) {
        if (metres > 200.f) return;
        const Vector3 back{-f.ahead.x, -f.ahead.y, -f.ahead.z};
        puff(f.out(pod), back, 1.5f, tick_);
        if (!nose) puff(f.out({pod.x, pod.y - .75f, pod.z}), f.ahead, 1.1f, tick_);
    }
    void drop(const Frame &f, const Vector3 &at, const Vector3 &going, uint64_t now) {
        namespace hf = sixm::larp::hoverfx;
        const float yaw = std::atan2(-f.ahead.x, f.ahead.y);
        for (unsigned i = 0; i < hf::flaresAtOnce && burning_.size() < 48; ++i)
            burning_.push_back({hf::thrown(i, at.x, at.y, at.z, yaw, going.x, going.y, going.z), {}, now + 40 * i});
    }
    void burnFlares(uint64_t now) {
        namespace hf = sixm::larp::hoverfx;
        unsigned i = 0;
        for (auto it = burning_.begin(); it != burning_.end(); ++i) {
            if (!hf::fly(it->flare, dt_)) { stop(it->fx); it = burning_.erase(it); continue; }
            const Vector3 at{float(it->flare.x), float(it->flare.y), float(it->flare.z)};
            if (i < 24) light(at, {1.f, .93f, .80f}, 7.f, hf::flareLight(it->flare, now, i));
            if (start(it->fx, hf::flareNames, Entity{}, at, .8f, now)) {
                if (usable(kFxMove)) GRAPHICS::SET_PARTICLE_FX_LOOPED_OFFSETS(it->fx.handle, at, Vector3{}), (void)ok(kFxMove, "SET_PARTICLE_FX_LOOPED_OFFSETS");
            } else if (now >= it->nextFx) it->nextFx = now + 70, puff(at, Vector3{0.f, 0.f, 1.f}, .75f, now);
            ++it;
        }
    }
    void release(Bike &b) {
        for (auto *f : {&b.jet[0], &b.jet[1], &b.boost, &b.wash}) stop(*f);
        undress(b);
    }
};
