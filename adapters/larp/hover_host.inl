// Skyhook hoverbike in the game (docs/developers/HOVERBIKE.md): the part of the game module that asks the game about the
// world round the bike, reads the rider's keys, writes what the pure model (shared/hoverbike.hpp) decided, and draws the
// rockets, blasts, flares and the HUD line. Used by vehicle_host.inl, which owns the vehicles and has checked the handle.
//
// Rules: nothing here runs without the server's grant (DesiredCar carHoverGrant), except showing what the server told.
// Nothing persistent is put on the bike or the rider: no gravity, collision or config flag, so there is nothing to put back
// when anything ends. One exception: the bike is frozen while it flies and put at its place every frame, because the game's
// motorcycle physics fight a velocity (measured, see shared/hover_hold.hpp); vehicle_host.inl (hoverThaw) lets it go in the same frame that no longer flies it, whatever ended the flight. A native that does not return is not used again this session, with one log line; without
// the shape test the bike still hovers on the game's own height reading, without the particle it still flies.
//
// IN-GAME CHECK (none of this was seen yet): the shape test's normal; GET_WATER_HEIGHT; KNOCK_PED_OFF_VEHICLE;
// DISABLE_PLAYER_FIRING; the exhaust particle as a rocket's flame; how the keys go with the game's own on a motorcycle.
//
// The look's part (hover_skin_host.inl) joins by itself when its file is in this folder.
// hover_look.hpp, hover_records.hpp and shared/hoverbike.hpp are included at the top of vicehook_callback.cpp.
void ownFilesWatch(unsigned ms, bool arena = false);  // vicehook_callback.cpp, further down (stream_seam.hpp, watch)
#if __has_include("hover_skin_host.inl")
#include "hover_skin_host.inl"
#define SIXM_HOVER_SKIN 1
#endif

bool ownFlag(const std::wstring &name);  // vicehook_callback.cpp, further down

class HoverHost {
  public:
    using Pt = sixm::hover::Vec;
    static constexpr uint64_t kShapeResult = 0xAEF704E212175383ull, kWaterHeight = 0xD77EC09603574DC0ull, kKnockOff = 0x83D657BEBA443458ull,
                              kNoFiring = 0x2A060376D68F6D60ull, kShake = 0xAFADFAD6264CE4B9ull, kLight = 0xF206D80B2D261FB3ull,
                              kFxLoaded = 0x6EC70A299A448D0Dull, kFxRequest = 0x43F2B1700D4DCAC4ull, kFxUse = 0x3DCB22ED5EF24F80ull,
                              kFxOnce = 0xAEF262DAD70A4BA1ull, kArrested = 0xBA0129776F5F60C5ull, kProbe = 1;  // kProbe: the shape test pair, not a hash
    /// A vehicle as this screen shows it now; a street car (the server's traffic) has no `want`.
    struct Car {
        Id entity{}, spawn{};
        Vehicle handle{};
        Pt at{}, going{};
        const DesiredCar *want{};
    };

    // ---- once a frame, before anything else ----
    /// The mailboxes. `cars`: every vehicle of the server this game shows. `mine`: the one the local player drives (0: none).
    void begin(Id epoch, std::vector<Car> cars, Id mine, uint64_t now) {
        cars_ = std::move(cars);
        const auto pid = GetCurrentProcessId();
        if (!outTried_) outTried_ = true, outOpen_ = out_.open(pid, true);
        if (epoch && asks_.epoch != epoch) {
            asks_.epoch = epoch;
            view_.clear();
            flares_.clear();
            seen_.clear();
            send();
        }
        if (!epoch || !in_.read(pid, events_) || events_.epoch != epoch) return;
        reader_.read(events_, [&](const HoverEvent &e) { heard(e, mine, now); });
    }
    bool idle() const { return view_.list().empty() && flares_.empty() && blasts_.empty(); }

    // ---- the rider ----
    struct Ride {
        sixm::hover::Output move{};
        bool ok{};
        std::optional<Pt> back;  ///< it is under the map: put it there, at rest
    };
    /// The bike's attitude as read now (radians); nothing: the unit of the rotation is not known yet.
    void attitude(const std::optional<std::pair<double, double>> &pitchBank) { attitude_ = pitchBank; }
    using Way = sixm::hover::HoldWatch::Way;
    Way way() const { return hold_.way(); }
    /// It cannot be placed here: by its velocity, or an ordinary bike.
    void cannotPlace(const char *why) {
        hold_.cannotPlace();
        stop();
        logLine((std::string("SixM Skyhook: ") + why + "; " + goesOn()).c_str());
    }
    /// What was just set on the bike: placed, it stays at `at`; by its velocity it moves on from there.
    void wrote(const Pt &at, const sixm::hover::Output &m, bool placed) {
        sixm::hover::HoldWatch::Put p{at.x, at.y, at.z, m.vx, m.vy, m.vz, m.yaw, m.pitch, m.bank};
        if (placed) p.vx = p.vy = p.vz = 0;
        hold_.put(p);
    }
    /// Placed: where the bike goes this frame, which is where the model has it (never read back and led on: its steps are as
    /// even as the frames). The game no longer stops it at anything, so this does, and tells the model.
    Pt place(const Pt &at, sixm::hover::Output &m, Entity self, Ped player, uint64_t now) {
        const Pt step = Pt{m.x, m.y, m.z} - at;
        const double len = step.length();
        if (!(len > 1e-4)) return at;
        const Pt way = step * (1 / len), from = at + Pt{0, 0, .35};
        const auto probe = [&](const Vec3f &a, const Vec3f &b) -> std::optional<ProbeHit> {
            Hit h;
            const Pt start{a.x, a.y, a.z};
            if (!line(start, {b.x, b.y, b.z}, 1 | 2 | 16, self, h)) return std::nullopt;
            return ProbeHit{float((h.at - start).length()), {float(h.normal.x), float(h.normal.y), float(h.normal.z)}};
        };
        const auto flt = [](const Pt &p) { return Vec3f{float(p.x), float(p.y), float(p.z)}; };
        sixm::hover::Flight::Normal met[3]{};
        std::size_t count = 0;
        bool hit = false;
        const Vec3f to = sweep(flt(from), flt(step), BodySize{float(.4 + .9 * std::hypot(way.x, way.y)), .9f, .25f, .35f}, probe,
                               [&](const Vec3f *n) {
                                   touching_ = touching_ || !n || n->z < .55f;  // the ground is no contact: it slides up a slope
                                   hit = true;
                                   if (n && count < 3) met[count++] = {n->x, n->y, n->z};
                                   else if (!n) count = 0;
                               });
        if (!hit) return {m.x, m.y, m.z};
        const Pt end{to.x, to.y, to.z - .35};
        if (flight_.stopped(m, end.x, end.y, end.z, met, count) && !m.knocked) m.knocked = true, knock(player, now, "a hard hit");
        const auto &b = flight_.body();
        m.x = end.x, m.y = end.y, m.z = end.z, m.vx = b.vx, m.vy = b.vy, m.vz = b.vz;
        m.speed = std::hypot(m.vx, m.vy, m.vz);
        last_ = m;
        return end;
    }
    /// One frame on the hoverbike: what to write on it. The caller has checked the handle, the driver and the grant.
    Ride ride(const Car &car, Ped player, const Vector3 &nose, float heading, float speed, float height, unsigned top, uint8_t flags, bool blocked,
              double dt, uint64_t now) {
        if (bike_ != car.entity || spawn_ != car.spawn) {
            stop();
            bike_ = car.entity, spawn_ = car.spawn;
            helpUntil_ = now + 14000;
            if (!std::exchange(wayRead_, true) && ownFlag(L"sixm-hover-velocity.on")) hold_.velocityFirst(), logLine("SixM Skyhook: flown by its velocity first (sixm-hover-velocity.on)");
            logLine("SixM Skyhook: riding (hover flight on the stock Pulsebike)");
        }
        const Pt at = car.at;
        // Its velocity from where it was: the native for it is not proven on this build (vicehook_callback.cpp VelocityCheck).
        if (was_ && (at - wasAt_).length() > 40) safe_ = {};  // placed somewhere else
        const Pt told{last_.vx, last_.vy, last_.vz};
        if (!was_ || !(dt > 0) || dt > .25 || (at - wasAt_).length() > 40) going_ = Pt{-std::sin(heading), std::cos(heading), 0} * speed;
        else if (last_.active && way() == Way::placed && (at - Pt{last_.x, last_.y, last_.z}).length() < .05) going_ = told;  // it is where it was put
        else {
            // The game moved it by the step of this frame or of the one before: the one that fits what it was told.
            const Pt a = (at - wasAt_) * (1 / dt), b = wasDt_ > 0 ? (at - wasAt_) * (1 / wasDt_) : a;
            going_ = going_ + ((last_.active && (b - told).length() < (a - told).length() ? b : a) - going_) * (1 - std::exp(-dt * 25));
        }
        was_ = true, wasAt_ = at, wasDt_ = dt;
        // Does the game leave it where it was put?
        sixm::hover::HoldWatch::Read seen{at.x, at.y, at.z, heading, 0, 0, attitude_.has_value()};
        if (attitude_) seen.pitch = attitude_->first, seen.bank = attitude_->second;
        if (last_.active && hold_.look(dt, seen, touching_))
            logLine(("SixM Skyhook: the game moves the bike elsewhere (" + hold_.why() + "); " + goesOn()).c_str());
        if (const auto line = hold_.report(); !line.empty()) logLine(("SixM Skyhook: " + line).c_str());
        if (hold_.way() == Way::off) {
            flight_.stop();
            last_ = {};
            return {};
        }
        const sixm::hover::Grant grant{flags, float(top)};
        hoverKeys.wanted = true;
        const auto pressed = read(now);  // read also while blocked: what is typed into the chat is no key of the bike's later
        const auto keys = blocked ? Keys{} : pressed;
        lookX_ = keys.lookX, lookY_ = keys.lookY;
        const auto floor = below(at, height, car.handle);
        const auto wall = ahead(at, nose, keys.move.throttle, car.handle);
        Ride out;
        std::optional<float> ground;
        Hit deep;
        if (floor.known) ground = float(floor.z);
        else if (line(at, {at.x, at.y, at.z - SafePlace::farM}, 1 | 16, car.handle, deep)) ground = float(deep.at.z);
        const auto covered = [&] { return line({at.x, at.y, at.z + SafePlace::overM}, {at.x, at.y, at.z + 1.5}, 1 | 16, car.handle, deep) && !(deep.normal.z < -.3); };
        if (usable(kProbe) && safe_.lost(float(std::clamp(dt, 0., .1)), {float(at.x), float(at.y), float(at.z)}, ground, covered)) {
            const auto &safe = safe_.at();
            out.back = Pt{safe.x, safe.y, safe.z + .3};
            safe_ = {};
            flight_.stop();
            hold_.rest();
            last_ = {};
            going_ = {};
            was_ = false;
            logLine("SixM Skyhook: under the map; back at the last safe place");
            return out;
        }
        out.move = flight_.frame(dt, {at.x, at.y, at.z, heading, float(going_.x), float(going_.y), float(going_.z)}, floor, wall, keys.move, grant,
                                 way() == Way::placed);
        out.ok = true;
        last_ = out.move;
        touching_ = out.move.knocked || (wall.known && wall.distance < 3) || (out.move.height >= 0 && out.move.height < .3f);
        if (!out.move.active) hold_.rest();
        if (out.move.knocked) knock(player, now, "a hard hit");
        if (grant.may(sixm::hover::Grant::rockets) && usable(kNoFiring)) {  // the fire key is the rockets', not a drive-by's
            vh::invoke<void>(kNoFiring, PLAYER::GET_PLAYER_INDEX(), TRUE);
            (void)ok(kNoFiring, "DISABLE_PLAYER_FIRING");
        }
        weapons(car, heading, grant, keys, now);
        return out;
    }
    /// The local player is not on one (any more).
    void stop() {
        if (bike_) flight_.stop(), hoverKeys.wanted = false, evenLine();
        hold_.rest();
        attitude_.reset();
        touching_ = false;
        bike_ = spawn_ = 0;
        safe_ = {};
        was_ = false;
        going_ = {};
        lock_ = 0, lockS_ = 0;
        last_ = {};
    }
    /// How evenly the bike and the camera went from picture to picture, for the log: every ten seconds of flight.
    void even(const Pt &shown, uint64_t now) {
        if (evenHave_) evenBike_.step((shown - evenAt_).length()), cam_.shown() ? evenEye_.step((eye_ - evenEyeAt_).length()) : evenEye_.gap();
        evenAt_ = shown, evenEyeAt_ = eye_, evenHave_ = true;
        if (!evenSince_) evenSince_ = now;
        if (now - evenSince_ >= 10000) evenLine();
    }
    /// A frame in which the game's time stood still: nothing is written, and the camera stays.
    void still() { followed_ = cam_.shown(); }
    Id riding() const { return bike_; }
    bool engaged() const { return bike_ && last_.active; }
    /// The bike the local player left in the air lies here now.
    void landed(Id bike, const Vector3 &at, float heading) {
        HoverAskRecord a;
        a.kind = sixm::hover::Ask::down, a.serial = next(), a.bike = bike;
        a.x = at.x, a.y = at.y, a.z = at.z, a.yaw = heading;
        ask(a);
    }

    // ---- the camera ----
    /// What else has the picture. `away`: a menu, the map, a page, the creator, a death. `dark`: a black screen, where nothing is eased.
    struct Screen { bool away{}, dark{}; };
    /// The camera behind the bike, once its place for this frame is known (follow_camera.hpp). `blocked`: the keys and the mouse are not the bike's.
    void follow(const Pt &at, const sixm::hover::Output &m, double dt, bool blocked, const Screen &screen, Ped player, Entity self, uint64_t now) {
        if (!m.active) return cameraAway(now, 700, "hover is off");
        if (screen.away || screen.dark) return cameraAway(now, screen.dark ? 0 : 300, "the picture is needed");
        if (m.knocked) return cameraAway(now, 300, "a fall");
        if (usable(kArrested)) {
            const int held = vh::invoke<int>(kArrested, player);
            if (ok(kArrested, "IS_PED_BEING_ARRESTED") && held) return cameraAway(now, 300, "an arrest");
        }
        const Vec3f head{float(at.x), float(at.y), float(at.z) + .95f};
        const auto look = ScriptCamera::looking();
        const auto eye = ScriptCamera::gameEye();
        if (!look || !eye) return cameraAway(now, 300, "the game's camera cannot be read");
        // Some builds may answer with the script camera itself, which a wall can push up to the rider: that is no first person.
        const bool ours = cam_.shown() && std::hypot(eye->x - float(eye_.x), eye->y - float(eye_.y), eye->z - float(eye_.z)) < .05f;
        const bool inside = !ours && std::hypot(eye->x - head.x, eye->y - head.y, eye->z - head.z) < FollowCamera::firstPersonM;
        if (inside != inside_) inside_ = inside, insideAt_ = now;
        const uint64_t since = insideAt_ ? now - insideAt_ : ~0ull;
        if (cam_.shown() && inside && since > 250) return cameraAway(now, 0, "first person");
        const bool starts = !cam_.shown();
        if (starts) {
            if (inside || since < 500 || cam_.off() || !ScriptCamera::gameShows() || !follow_.begin(head, *eye, look->yaw, look->pitch)) return;
            if (!cam_.make(now)) {
                if (cam_.off()) logLine("SixM Skyhook: no script camera; the game's own stays");
                return;
            }
        }
        FollowCamera::In in;
        in.head = head, in.yaw = m.yaw, in.pitch = m.pitch, in.turn = -m.yawSpeed, in.boosting = m.boosting;
        in.speed = float(std::hypot(m.vx, m.vy, m.vz));
        in.gameYaw = look->yaw, in.gamePitch = look->pitch;
        in.mayLook = !blocked;
        const auto more = [](float a, float b) { return std::abs(a) > std::abs(b) ? a : b; };
        in.lookX = more(ScriptCamera::control(rworld::joaat("INPUT_LOOK_LR")), lookX_);
        in.lookY = more(ScriptCamera::control(rworld::joaat("INPUT_LOOK_UD")), lookY_);
        const bool itself = follow_.turnsItself();
        const auto out = follow_.step(in, starts ? 0.f : float(dt), [&](const Vec3f &a, const Vec3f &b) -> std::optional<ProbeHit> {
            Hit h;
            const Pt from{a.x, a.y, a.z};
            if (!line(from, {b.x, b.y, b.z}, 1 | 16, self, h, 6)) return std::nullopt;  // glass counts: a house front is made of it
            return ProbeHit{float((h.at - from).length()), {float(h.normal.x), float(h.normal.y), float(h.normal.z)}};
        });
        if (!itself && follow_.turnsItself()) logLine("SixM Skyhook: the game's camera stands still under the bike's; the look control turns it");
        eye_ = {out.eye.x, out.eye.y, out.eye.z};
        const bool set = cam_.set(out.eye, out.pitch, out.roll, out.yaw, out.wide, now) && (!starts || cam_.show(now));
        if (!set) return logLine("SixM Skyhook: the script camera failed; the game's own is used for the rest of the session");
        followed_ = true;
        if (starts) camAt_ = now, freeS_ = 0, logLine("SixM Skyhook: the camera follows the bike");
        else if (follow_.free()) freeS_ += std::clamp(dt, 0., .1);
    }
    /// Every frame, also when nobody rides: whatever ended the ride, the game's camera comes back. True: still needed.
    bool cameraRest(const Screen &screen, uint64_t now) {
        if (!std::exchange(followed_, false)) cameraAway(now, screen.dark ? 0 : 300, "the ride is over");
        cam_.drop(now);
        return cam_.held();
    }

    // ---- everything to be seen ----
    /// One frame: rockets, blasts, flares, every bike's look, the rider's line. `me`: where the local player is.
    void show(const Vector3 &me, bool draw, double dt, uint64_t now) {
        std::vector<RocketView::Boom> booms;
        std::vector<RocketView::Met> met;
        view_.frame(dt, [&](Id entity) -> std::optional<RocketView::Target> {
                const Car *c = car(entity);
                return c ? std::optional(RocketView::Target{c->at, c->going}) : std::nullopt;
            }, [&](const RocketView::Shown &s, const Pt &from, const Pt &to) -> std::optional<Pt> {
                const Car *own = car(s.bike);
                Hit h;
                if (!own || !line(from, to, 1 | 2 | 16, own->handle, h)) return std::nullopt;
                return h.at;
            }, booms, met);
        for (const auto &m : met) {
            HoverAskRecord a;
            a.kind = sixm::hover::Ask::wall, a.serial = m.serial, a.ageMs = m.ageMs, a.bike = bike_;
            a.x = m.at.x, a.y = m.at.y, a.z = m.at.z;
            ask(a);
        }
        for (const auto &b : booms) blasts_.push_back({b.at, now});
        for (const auto &r : view_.list())
            if (RocketView::visible(r)) rocket(r, cam_.shown() ? eye_ : Pt{me.x, me.y, me.z}, now);
        for (std::size_t i = 0; i < blasts_.size();) {
            if (now - blasts_[i].at > 1500 || blast(blasts_[i], me, now)) blasts_.erase(blasts_.begin() + std::ptrdiff_t(i));
            else ++i;
        }
        burn(dt, now);
        looks(dt, now);
        if (draw && bike_) hud(now);
    }
    /// The look side draws the exhaust itself (LOOK merged and working).
    bool skinned() const { return skinned_; }
    /// The byte for the others, as DriverAttitude carries it; 0 when hover is off.
    unsigned attitudeBits() const {
        return last_.active ? DriverAttitude::hoverValid | unsigned(last_.state.pack()) << DriverAttitude::hoverShift : 0u;
    }

  private:
    struct Keys {
        sixm::hover::Input move{};
        bool fire{}, mode{}, flares{};
        float lookX{}, lookY{};  ///< right and down +
    };
    struct Hit { Pt at{}, normal{}; };
    struct Blast { Pt where; uint64_t at{}; };
    struct Flare { Pt at, going; double left{}; uint64_t nextFx{}; };
    /// What is remembered of each bike this screen shows.
    struct Seen {
        Id spawn{};
        sixm::hover::Blades blades{};
        float boost{}, height{-1.f};
        bool water{}, alive{};
        uint64_t heightAt{};
        uint32_t rockets{}, flares{};
        uint8_t pod{};
    };

    sixm::hover::Flight flight_{};
    sixm::hover::Output last_{};
    Id bike_{}, spawn_{};
    bool was_{}, wayRead_{};
    Pt wasAt_{}, going_{};
    double wasDt_{};
    sixm::Evenness evenBike_, evenEye_;
    Pt evenAt_{}, evenEyeAt_{};
    bool evenHave_{};
    uint64_t evenSince_{};
    void evenLine() {
        const auto b = evenBike_.take(), e = evenEye_.take();
        evenBike_.gap(), evenEye_.gap(), evenHave_ = false, evenSince_ = 0;
        if (b.frames < 60) return;
        char s[260];
        std::snprintf(s, sizeof s, "SixM Skyhook even: %zu frames at speed, the bike's step is off its neighbours' by %.1f %% (9 of 10 under %.1f %%), the camera's by %.1f %% (%.1f %%); %s, time from %s",
                      b.frames, b.median * 100, b.most * 100, e.median * 100, e.most * 100, way() == Way::placed ? "placed" : "by its velocity", frameClock.game() ? "the game" : "the evened wall clock");
        logLine(s);
    }
    const char *goesOn() const {
        return hold_.way() == Way::placed ? "from now on it is frozen in flight and placed every frame"
             : hold_.way() == Way::velocity ? "from now on it flies by its velocity" : "hover is off, an ordinary motorcycle";
    }
    SafePlace safe_;
    sixm::hover::HoldWatch hold_{};  ///< what it found out holds for the whole session
    std::optional<std::pair<double, double>> attitude_{};
    bool touching_{};
    uint64_t helpUntil_{}, knockedAt_{};
    // rockets
    uint32_t serial_{};
    uint8_t pod_{};
    uint64_t fireDue_{}, flareDue_{}, reloadAt_{}, losAt_{};
    uint32_t rockets_{}, flaresLeft_{}, cooldownMs_{1000}, lockM_{300};
    bool homing_{true}, modeHeld_{}, flareHeld_{}, los_{};
    Id lock_{};
    double lockS_{};
    uint64_t lockAt_{};
    RocketView view_;
    std::vector<Blast> blasts_;
    std::vector<Flare> flares_;
    std::map<uint64_t, uint64_t> trail_;  ///< a rocket's next flame
    std::map<Id, Seen> seen_;
    std::vector<Car> cars_;
#ifdef SIXM_HOVER_SKIN
    HoverSkin skin_;
#endif
    bool skinned_{};
    // mailboxes
    RecordChannel<HoverAsksV1> out_;
    bool outTried_{}, outOpen_{};
    HoverAsksV1 asks_{};
    HeldChannel<HoverEventsV1> in_;
    HoverEventsV1 events_{};
    HoverRingReader<HoverEventsV1> reader_;
    // the camera
    ScriptCamera cam_;
    FollowCamera follow_;
    Pt eye_{};
    float lookX_{}, lookY_{};  ///< the right stick
    bool followed_{}, inside_{};
    uint64_t insideAt_{}, camAt_{};
    double freeS_{};
    void cameraAway(uint64_t now, int easeMs, const char *why) {
        if (!cam_.shown()) return;
        cam_.away(now, easeMs);
        char line[160];
        std::snprintf(line, sizeof line, "SixM Skyhook: the game's camera is back (%s) after %.1f s; the player turned it for %.1f s", why,
                      double(now - camAt_) / 1000, freeS_);
        logLine(line);
    }
    // natives
    std::map<uint64_t, bool> natives_;

    bool usable(uint64_t hash) {
        const auto it = natives_.find(hash);
        if (it != natives_.end()) return it->second;
        return natives_[hash] = nativeExists(hash == kProbe ? kShapeResult : hash) != FALSE;
    }
    /// After a call: false and never again when it did not return.
    bool ok(uint64_t hash, const char *name) {
        if (returned()) return true;
        natives_[hash] = false;
        logLine((std::string("SixM Skyhook: ") + name + " failed; not used again this session").c_str());
        return false;
    }
    static Vector3 vec(const Pt &p) { return Vector3{float(p.x), float(p.y), float(p.z)}; }
    const Car *car(Id entity) const {
        for (const auto &c : cars_)
            if (c.entity == entity) return &c;
        return nullptr;
    }
    void send() {
        if (outOpen_) (void)out_.transfer(asks_, true);
    }
    void ask(const HoverAskRecord &a) {
        asks_.add(a);
        send();
    }

    // ---- the world ----
    /// The first thing between two points. Flags: 1 the map, 2 vehicles, 16 props.
    /// `leaveOut`: 4 what nothing collides with; 7 also glass and what one can see through, for a look.
    bool line(const Pt &from, const Pt &to, int what, Entity ignore, Hit &hit, int leaveOut = 4) {
        if (!usable(kProbe)) return false;
        const int h = SHAPETEST::START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE(vec(from), vec(to), what, ignore, leaveOut);
        if (!ok(kProbe, "START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE")) return false;
        alignas(16) uint64_t got[2] = {}, end[2] = {}, normal[2] = {}, entity[2] = {};
        const auto status = vh::invoke<uint32_t>(kShapeResult, h, got, end, normal, entity, FALSE);
        if (!ok(kProbe, "GET_SHAPE_TEST_RESULT") || status != 2 || !(got[0] & 0xFF)) return false;
        float p[4]{}, n[4]{};
        std::memcpy(p, end, sizeof p);
        std::memcpy(n, normal, sizeof n);
        hit.at = {p[0], p[1], p[2]};
        hit.normal = {n[0], n[1], n[2]};
        if (!hit.at.finite() || (hit.at - from).length() > (to - from).length() + 1) return false;
        const double size = hit.normal.length();
        if (!hit.normal.finite() || size < .5 || size > 1.5) hit.normal = {};  // not a normal on this build: the caller does without
        return true;
    }
    std::optional<float> water(const Pt &at) {
        if (!usable(kWaterHeight)) return std::nullopt;
        alignas(16) float h[4]{};
        const BOOL there = vh::invoke<BOOL>(kWaterHeight, Vector3{float(at.x), float(at.y), float(at.z) + 1.f}, h);
        if (!ok(kWaterHeight, "GET_WATER_HEIGHT") || !(uint32_t(there) & 0xFF) || !std::isfinite(h[0])) return std::nullopt;
        return h[0];
    }
    sixm::hover::Surface below(const Pt &at, float height, Entity self) {
        sixm::hover::Surface s;
        s.x = at.x, s.y = at.y;
        Hit h;
        if (line({at.x, at.y, at.z + 1}, {at.x, at.y, at.z - 80}, 1 | 2 | 16, self, h)) {
            s.known = true;
            s.z = h.at.z;
            if (h.normal.z > .35) s.nx = float(h.normal.x), s.ny = float(h.normal.y), s.nz = float(h.normal.z);
        } else if (!usable(kProbe) && std::isfinite(height) && height >= 0 && height < 80) {
            s.known = true;
            s.z = at.z - height;
        }
        if (const auto w = water(at); w && *w < at.z + 3 && *w > at.z - 80 && (!s.known || *w > s.z + .05)) {
            s.known = s.water = true;
            s.z = *w;
            s.nx = s.ny = 0, s.nz = 1;
        }
        return s;
    }
    sixm::hover::Wall ahead(const Pt &at, const Vector3 &nose, float throttle, Entity self) {
        const double flat = std::hypot(going_.x, going_.y), len = std::hypot(nose.x, nose.y);
        Pt way = flat > 3 ? Pt{going_.x / flat, going_.y / flat, 0} : len > .1 ? Pt{nose.x / len, nose.y / len, 0} * (throttle < 0 ? -1. : 1.) : Pt{};
        if (way.length() < .5) return {};
        Hit h;
        const Pt from{at.x, at.y, at.z + .35};
        if (!line(from, from + way * std::clamp(2.8 + flat * .2, 2.8, 14.), 1 | 2 | 16, self, h) || h.normal.z > .55) return {};
        const double n = std::hypot(h.normal.x, h.normal.y);
        if (n < .3) return {};
        return {true, float((h.at - from).length()), float(h.normal.x / n), float(h.normal.y / n)};
    }
    void knock(Ped player, uint64_t now, const char *why) {
        if (now - knockedAt_ < 3000 || !usable(kKnockOff)) return;
        knockedAt_ = now;
        vh::invoke<void>(kKnockOff, player);
        if (ok(kKnockOff, "KNOCK_PED_OFF_VEHICLE")) logLine((std::string("SixM Skyhook: the rider falls off (") + why + ")").c_str());
    }

    // ---- the keys ----
    static Keys read(uint64_t now) {
        using larp_input::HoverKeys;
        Keys k;
        const auto key = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
        // Also a press shorter than a frame (tested in the game 2026-12-25: a quick click fired nothing).
        const auto tap = [now](HoverKeys::Name n) { return hoverKeys.key[n].pressed(now); };
        k.move.throttle = float(key('W')) - float(key('S'));
        k.move.steer = float(key('D')) - float(key('A'));
        k.move.climb = float(key(VK_LSHIFT)) - float(key(VK_LCONTROL));
        k.move.airbrake = key(VK_SPACE);
        k.move.boost = key('Q');  // not E: held, it opens the game's character wheel (seen 2026-12-25)
        k.move.toggle = tap(HoverKeys::toggle) || key('X');
        k.fire = tap(HoverKeys::fire) || key(VK_LBUTTON) || key(VK_RCONTROL);
        k.mode = tap(HoverKeys::mode) || key(VK_MBUTTON) || key('R');
        k.flares = tap(HoverKeys::flares) || key('G');
        using Pad = DWORD(WINAPI *)(DWORD, void *);
        static const auto padRead = []() -> Pad {
            const auto mod = LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            return mod ? reinterpret_cast<Pad>(GetProcAddress(mod, "XInputGetState")) : nullptr;
        }();
        struct { DWORD packet; WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; } pad{};
        // An unplugged pad costs the system call a device search: asked again every two seconds only.
        static uint64_t padAgain = 0;
        if (!padRead || now < padAgain) return k;
        if (padRead(0, &pad) != ERROR_SUCCESS) {
            padAgain = now + 2000;
            return k;
        }
        const auto stick = [](int axis) { return std::copysign(std::clamp((std::abs(axis) - 9000.f) / 23767.f, 0.f, 1.f), float(axis)); };
        if (!k.move.throttle) k.move.throttle = (pad.rt > 30 ? pad.rt / 255.f : 0.f) - (pad.lt > 30 ? pad.lt / 255.f : 0.f);
        if (!k.move.steer) k.move.steer = stick(pad.lx);
        if (!k.move.climb) k.move.climb = -stick(pad.ly);  // pulled back: up
        k.lookX = stick(pad.rx), k.lookY = -stick(pad.ry);
        k.move.airbrake |= (pad.buttons & 0x1000) != 0;    // A
        k.move.boost |= (pad.buttons & 0x0040) != 0;       // L3
        k.move.toggle |= (pad.buttons & 0x0008) != 0;      // D-pad right
        k.fire |= (pad.buttons & 0x0200) != 0;             // RB
        k.mode |= (pad.buttons & 0x0080) != 0;             // R3
        k.flares |= (pad.buttons & 0x2000) != 0;           // B
        return k;
    }

    // ---- rockets and flares ----
    /// A point of the bike in the world.
    static Pt out(const Pt &at, float yaw, float pitch, float bank, const HoverPoint &p, Pt *forward = nullptr) {
        const double cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch), cb = std::cos(bank), sb = std::sin(bank);
        const Pt f{-sy * cp, cy * cp, sp}, r0{cy, sy, 0}, u0{sy * sp, -cy * sp, cp};
        const Pt r = r0 * cb - u0 * sb, u = u0 * cb + r0 * sb;
        if (forward) *forward = f;
        return at + r * p.x + f * p.y + u * p.z;
    }
    void weapons(const Car &bike, float yaw, const sixm::hover::Grant &grant, const Keys &k, uint64_t now) {
        using sixm::hover::Grant;
        using Rule = sixm::hover::RocketRule;
        const bool armed = grant.may(Grant::rockets) && last_.active, homes = armed && grant.may(Grant::homing);
        if (k.mode && !modeHeld_ && homes) homing_ = !homing_;
        modeHeld_ = k.mode;
        Pt ahead;
        const float pitch = last_.active ? last_.pitch : 0.f, bank = last_.active ? last_.bank : 0.f, turn = last_.active ? last_.yaw : yaw;
        const Pt pod = out(bike.at, turn, pitch, bank, pod_ ? HoverPoints::podRight : HoverPoints::podLeft, &ahead);
        // The lock: the best one ahead, in sight, held long enough.
        const double dt = lockAt_ && now > lockAt_ ? std::min(.25, double(now - lockAt_) / 1000) : 0;
        lockAt_ = now;
        if (homes && homing_ && rockets_) {
            std::vector<sixm::hover::Lockable> list;
            for (const auto &c : cars_)
                if (c.entity != bike.entity) list.push_back({c.entity, c.at, true});
            const Id best = sixm::hover::pickLock(bike.at, ahead, list, lock_, lockM_);
            if (best != lock_) lock_ = best, lockS_ = 0, losAt_ = 0, los_ = false;
            if (lock_ && now >= losAt_) {
                losAt_ = now + 150;
                const Car *t = car(lock_);
                Hit h;
                los_ = t && (!line(pod, t->at + Pt{0, 0, .5}, 1, bike.handle, h, 7) || (h.at - t->at).length() < 6);
            }
            lockS_ = lock_ && los_ ? std::min(lockS_ + dt, Rule::lockS) : std::max(0., lockS_ - 2 * dt);
        } else lock_ = 0, lockS_ = 0;
        if (k.fire && armed && rockets_ && now >= fireDue_) {
            fireDue_ = now + cooldownMs_ + 60;
            --rockets_;  // until the server says what is left
            const Id target = lock_ && lockS_ >= Rule::lockS ? lock_ : 0;
            HoverAskRecord a;
            a.kind = sixm::hover::Ask::fire, a.serial = next(), a.pod = pod_, a.bike = bike.entity, a.target = target;
            a.x = pod.x, a.y = pod.y, a.z = pod.z, a.yaw = turn, a.pitch = pitch;
            ask(a);
            view_.fired(a.serial, bike.entity, pod, ahead, std::min(Rule::maxSpeed, Rule::speed + std::max(0., going_.dot(ahead)) * Rule::bikeShare), target);
            auto &s = seen_[bike.entity];
            ++s.rockets, s.pod = pod_;
            pod_ ^= 1;
        }
        if (k.flares && !flareHeld_ && grant.may(Grant::flares) && flaresLeft_ && now >= flareDue_) {
            flareDue_ = now + 500;
            HoverAskRecord a;
            a.kind = sixm::hover::Ask::flares, a.serial = next(), a.bike = bike.entity;
            a.x = bike.at.x, a.y = bike.at.y, a.z = bike.at.z;
            ask(a);
        }
        flareHeld_ = k.flares;
    }
    /// Numbers of this ride's asks: never one an earlier session of this process used a moment ago.
    uint32_t next() {
        if (!serial_) serial_ = uint32_t(GetTickCount64() / 10) & 0x3FFFFFFF;
        return ++serial_;
    }
    void heard(const HoverEvent &e, Id mine, uint64_t now) {
        const Pt at{e.x, e.y, e.z};
        switch (e.type) {
        case HoverEvent::launch: {
            bool own = false;
            for (const auto &r : view_.list()) own = own || (r.own && !r.id && r.serial == e.serial && r.bike == e.bike);
            Pt way;
            (void)out({}, e.yaw, e.pitch, 0, {}, &way);
            const Car *c = car(e.bike);
            std::optional<Pt> pod;
            if (c && c->want) pod = out(c->at, c->want->pose.radians, c->want->pitch * rad, c->want->roll * rad, e.pod ? HoverPoints::podRight : HoverPoints::podLeft);
            view_.launched(e.id, e.serial, own, e.bike, e.target, at, way, e.speed, pod ? &*pod : nullptr);
            if (!own && c) {
                auto &s = seen_[e.bike];
                ++s.rockets, s.pod = e.pod;
            }
            break;
        }
        case HoverEvent::flares: {
            const auto n = std::min<unsigned>(e.count, unsigned(e.ids.size()));
            for (unsigned i = 0; i < n; ++i) view_.fooled(e.ids[i], at);
            if (const Car *c = car(e.bike)) {
                ++seen_[e.bike].flares;
                if (!skinned_ && flares_.size() < 48)
                    for (int i = 0; i < 6; ++i) {
                        const double a = i * 1.0472;
                        flares_.push_back({c->at + Pt{0, 0, -.2}, c->going * .6 + Pt{std::cos(a) * 6, std::sin(a) * 6, -2.}, 2.2 + .1 * i});
                    }
            }
            break;
        }
        case HoverEvent::end: {
            view_.ended(e.id, e.target, at);
            const auto n = std::min<unsigned>(e.count, unsigned(e.damage.size()));
            for (unsigned i = 0; i < n; ++i)
                if (mine && e.ids[i] == mine) hurt(e.damage[i], now);
            break;
        }
        case HoverEvent::ammo:
            rockets_ = e.rockets, flaresLeft_ = e.left;
            reloadAt_ = e.reloadMs ? now + e.reloadMs : 0;
            if (e.cooldownMs) cooldownMs_ = std::min(e.cooldownMs, 60000u);
            if (e.lockM) lockM_ = e.lockM;
            break;
        case HoverEvent::refused: view_.refused(e.serial); break;
        default: break;
        }
    }
    /// A rocket hit the vehicle the local player drives: its engine loses that much here, and the vehicle's ordinary
    /// condition report takes it to everybody. Never below 0: no fire and no explosion of the game's own on top.
    void hurt(uint32_t damage, uint64_t now) {
        const auto player = PLAYER::PLAYER_PED_ID();
        if (!returned() || !player.valid()) return;
        for (const auto &c : cars_) {
            if (!c.want || !c.want->controlling || !c.handle.valid()) continue;
            if (const auto health = vehiclelook::readValue(c.handle, vehiclelook::engineNumber))
                vehiclelook::setNumber(c.handle, vehiclelook::engineNumber, std::clamp(*health - float(damage), 0.f, 1000.f));
            if (bike_ && c.entity == bike_ && damage >= 200) knock(player, now, "a rocket");
        }
    }

    // ---- drawing ----
    static constexpr float rad = std::numbers::pi_v<float> / 180.f;
    /// One burst of a core effect. false: still loading, ask again.
    bool burst(const char *effect, const Pt &at, const Vector3 &rotation, float scale) {
        if (!usable(kFxLoaded) || !usable(kFxRequest) || !usable(kFxUse) || !usable(kFxOnce)) return true;
        const BOOL loaded = vh::invoke<BOOL>(kFxLoaded, Hash(ChargeFx::asset));
        if (!ok(kFxLoaded, "HAS_NAMED_PTFX_ASSET_LOADED")) return true;
        if (!(uint32_t(loaded) & 0xFF)) {
            vh::invoke<void>(kFxRequest, Hash(ChargeFx::asset));
            (void)ok(kFxRequest, "REQUEST_NAMED_PTFX_ASSET");
            return false;
        }
        vh::invoke<void>(kFxUse, Hash(ChargeFx::asset));
        if (!ok(kFxUse, "USE_PARTICLE_FX_ASSET")) return true;
        (void)vh::invoke<int>(kFxOnce, int(rworld::joaat(effect)), vec(at), rotation, scale, FALSE, FALSE, FALSE, FALSE, 0);
        (void)ok(kFxOnce, "START_PARTICLE_FX_NON_LOOPED_AT_COORD");
        return true;
    }
    void glow(const Pt &at, int r, int g, int b, float range, float strength) {
        if (!usable(kLight)) return;
        GRAPHICS::DRAW_LIGHT_WITH_RANGE(vec(at), r, g, b, range, strength);
        (void)ok(kLight, "DRAW_LIGHT_WITH_RANGE");
    }
    /// `eye`: who looks. The flame grows with the distance: from behind, at 115 m/s, it would soon be a dot.
    void rocket(const RocketView::Shown &r, const Pt &eye, uint64_t now) {
        const Pt at = r.at();
        const float more = seenFrom(float((at - eye).length()), 20.f, 5.f);
        glow(at, 255, 150, 60, 7.f * std::sqrt(more), 6.f * more);
        const uint64_t key = r.id ? r.id : uint64_t(r.serial) << 32 | 1;
        auto &due = trail_[key];
        if (now < due) return;
        due = now + 30;
        const Pt w = r.fly.way;
        const Vector3 rotation{float(-std::asin(std::clamp(w.z, -1., 1.)) / rad), 0.f, float(std::atan2(w.x, -w.y) / rad)};  // as exhaust(): out of the back
        (void)burst("veh_exhaust_flame", at - w * .4, rotation, 2.2f * more);
        if (trail_.size() > 200) trail_.clear();
    }
    bool blast(const Blast &b, const Vector3 &me, uint64_t now) {
        const float more = seenFrom(std::hypot(float(b.where.x) - me.x, float(b.where.y) - me.y, float(b.where.z) - me.z), 40.f, 3.f);
        glow(b.where, 255, 170, 80, 18.f * more, (now - b.at < 200 ? 14.f : 3.f) * more);
        if (!burst(ChargeFx::effect, b.where, {}, ChargeFx::scale * more)) return false;
        const float jolt = ChargeFx::shakeAt(1.2f, std::hypot(float(b.where.x) - me.x, float(b.where.y) - me.y, float(b.where.z) - me.z));
        if (jolt > 0.f && usable(kShake)) {
            vh::invoke<void>(kShake, Hash(rworld::joaat(ChargeFx::shakeName)), jolt);
            (void)ok(kShake, "SHAKE_GAMEPLAY_CAM");
        }
        return true;
    }
    /// The simple flares, until LOOK's are there.
    void burn(double dt, uint64_t now) {
        dt = std::clamp(dt, 0., .1);
        for (auto &f : flares_) {
            f.left -= dt;
            f.going = f.going * std::exp(-dt * .8) + Pt{0, 0, -4 * dt};
            f.at = f.at + f.going * dt;
            glow(f.at, 255, 200, 140, 5.f, 5.f);
            if (now >= f.nextFx) f.nextFx = now + 60, (void)burst("veh_exhaust_flame", f.at, {90.f, 0.f, 0.f}, .8f);
        }
        std::erase_if(flares_, [](const Flare &f) { return f.left <= 0; });
    }
    /// Every hoverbike this screen shows, for LOOK.
    void looks(double dt, uint64_t now) {
        for (auto &[entity, s] : seen_) s.alive = false;
        skinned_ = false;
        for (const auto &c : cars_) {
            if (!c.want || !c.handle.valid() || c.want->model != flight::donor) continue;
            const bool own = c.entity == bike_;
            const uint32_t flags = c.want->flags;
            const bool hovers = own ? last_.active : flight::observerHovering(*c.want, c.want->model);
            if (!own && !hovers && !seen_.contains(c.entity)) continue;  // an ordinary Pulsebike so far, flying the older way or not
            Seen &s = seen_[c.entity];
            if (s.spawn != c.spawn) {
                const auto rockets = s.rockets, flares = s.flares;
                s = {};
                s.spawn = c.spawn, s.rockets = rockets, s.flares = flares;
            }
            s.alive = true;
            HoverLook look;
            look.entity = c.entity, look.spawn = c.spawn, look.own = own;
            look.rocketSerial = s.rockets, look.rocketPod = s.pod, look.flareSerial = s.flares;
            look.speed = float(c.going.length());
            if (own) {
                look.engaged = hovers;
                look.airborne = last_.state.flags & sixm::hover::State::airborne, look.airbrake = last_.state.flags & sixm::hover::State::airbrake;
                look.wall = last_.state.flags & sixm::hover::State::wall;
                look.overWater = last_.overWater, look.height = last_.height, look.throttle = last_.throttle;
                look.boost = last_.boost, look.boostCharge = last_.charge, look.blades = last_.blades;
                look.pitch = last_.pitch, look.bank = last_.bank, look.rockets = rockets_;
            } else {
                look.engaged = hovers;
                const auto state = flags & carHover ? sixm::hover::State::unpack(uint8_t((flags & carHoverState) >> carHoverStateShift)) : sixm::hover::State{};
                look.airborne = state.flags & sixm::hover::State::airborne, look.airbrake = state.flags & sixm::hover::State::airbrake;
                look.wall = state.flags & sixm::hover::State::wall, look.throttle = state.push();
                look.blades = s.blades.step(state.flags & sixm::hover::State::blades, float(dt));
                s.boost = sixm::hover::eased(s.boost, flags & carBoosting ? 1.f : 0.f, flags & carBoosting ? 14.f : 5.f, float(std::clamp(dt, 0., .25)));
                look.boost = s.boost, look.pitch = c.want->pitch * rad, look.bank = c.want->roll * rad;
                if (look.engaged && now >= s.heightAt) {
                    s.heightAt = now + 200 + c.entity % 50;
                    const auto h = ENTITY::GET_ENTITY_HEIGHT_ABOVE_GROUND(c.handle, TRUE);
                    s.height = returned() && std::isfinite(h) && h >= 0 ? h : -1.f;
                    const auto w = water(c.at);
                    s.water = w && *w < c.at.z + 3 && (s.height < 0 || c.at.z - *w < s.height);
                    if (s.water) s.height = std::max(0.f, float(c.at.z) - *w);
                }
                look.height = s.height, look.overWater = s.water;
            }
            if (!look.engaged) look.blades = own ? last_.blades : look.blades, look.boost = 0;
#ifdef SIXM_HOVER_SKIN
            skinned_ = skin_.frame(look, c.handle) || skinned_;
#endif
        }
        for (auto it = seen_.begin(); it != seen_.end();) {
            if (it->second.alive) { ++it; continue; }
#ifdef SIXM_HOVER_SKIN
            skin_.gone(it->first, it->second.spawn);
#endif
            it = seen_.erase(it);
        }
    }
    void hud(uint64_t now) {
        const bool armed = rockets_ || flaresLeft_ || reloadAt_;
        char text[160];
        int n = std::snprintf(text, sizeof text, "%s  %d km/h", !last_.active ? "RIDE" : last_.state.flags & sixm::hover::State::airborne ? "FLIGHT" : "HOVER",
                              int((last_.active ? double(last_.speed) : going_.length()) * 3.6));
        if (armed && n > 0 && n < int(sizeof text)) {
            if (!rockets_ && reloadAt_ > now) n += std::snprintf(text + n, sizeof text - n, "   RELOAD %d s", int((reloadAt_ - now) / 1000) + 1);
            else n += std::snprintf(text + n, sizeof text - n, "   ROCKETS %u %s", rockets_, homing_ ? "HOMING" : "STRAIGHT");
            if (n < int(sizeof text)) std::snprintf(text + n, sizeof text - n, "   FLARES %u", flaresLeft_);
        }
        drawRect(.62f, .866f, .33f, .044f, 0x110718D8u);
        drawRect(.62f, .906f, .33f * std::clamp(last_.charge, 0.f, 1.f), .005f, last_.boosting ? 0xFFB03DFFu : 0xFF3D8BFFu);
        drawText(text, .63f, .874f, .018f, 0xFFFFFFFFu, 0);
        if (now < helpUntil_) {
            drawRect(.62f, .913f, .33f, .035f, 0x110718D8u);
            drawText(armed ? "Shift up  Ctrl down  Space brake  Q boost  X down  Click fire  R lock on/off  G flares"
                           : "Shift up   Ctrl down   Space brake   Q boost   X down", .63f, .918f, .0125f, 0xFFFFFFFFu, 0);
        }
        const Car *t = lock_ && lockS_ > 0 ? car(lock_) : nullptr;
        if (!t) return;
        float x = -1, y = -1;
        const bool on = GRAPHICS::GET_SCREEN_COORD_FROM_WORLD_COORD(vec(t->at + Pt{0, 0, .4}), reinterpret_cast<Any>(&x), reinterpret_cast<Any>(&y));
        if (!returned() || !on || !(x > 0 && x < 1 && y > 0 && y < 1)) return;
        const bool locked = lockS_ >= sixm::hover::RocketRule::lockS;
        const uint32_t colour = locked ? 0xFF3030FFu : 0xFFFFFFC0u;
        const float w = locked ? .016f : .034f - .018f * float(lockS_ / sixm::hover::RocketRule::lockS), h = w * 1.78f, t1 = .0016f, t2 = t1 * 1.78f;
        for (const float sx : {-1.f, 1.f})
            for (const float sy : {-1.f, 1.f}) {  // four corners closing in
                const float cx = x + sx * w, cy = y + sy * h;
                drawRect(sx < 0 ? cx : cx - w * .5f, cy, w * .5f, t2, colour);
                drawRect(cx, sy < 0 ? cy : cy - h * .5f, t1, h * .5f, colour);
            }
    }
};
