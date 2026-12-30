#pragma once
// SixM Heroes: which movement a hero's body makes now, and the pose of this frame. One Animator per shown body, on the
// player's own game and on every viewer's: it needs nothing but what they all have already (the power state and its age, the
// velocity, the heading, the aim, the strength move that was told), so everybody sees the same and nothing new is sent.
//
//   hero::Animator a;                                    // one per body
//   const hero::Pose &p = a.step(input, dt, retarget.body());   // every frame
//   // each bone: slerp(the game's, retarget.local(bone, p), p.weight[bone]); the root: p.root, p.offset, p.rootWeight
//
// The body's flight attitude is in Pose::root; the ped itself stays upright at its heading. The movements are in
// shared/hero_moves.hpp, the bones and the game's skeleton in shared/hero_rig.hpp. Pure, no game calls, no allocation after
// the first pose. Tests: tests/hero_pose_tests.cpp. To look at it: tools/hero-preview.
#include "hero_moves.hpp"

namespace sixm::hero {

/// What a player does with a power, once, with a moment when it lands.
enum class Act : std::uint8_t {
    none,
    launch,        ///< the crouch before take-off or a great jump, feet still on the ground
    lift, hurl, drop,
    punch,         ///< right and left in turn, by the act's id
    chargedPunch, slam, clap,
    reach,         ///< telekinesis takes hold; Input::reaching keeps the arm up after it
    push,          ///< telekinesis throws
    hit,           ///< something struck the player in the air
    pose,          ///< fists on the hips; lasts until another act or a step
    cast, ward, cage, gate, storm,  ///< spells
};
enum class Held : std::uint8_t { none, car, person };
enum class Style : std::uint8_t {
    fist,   ///< cruises with one fist ahead, boosts with both
    swept,  ///< arms back, chest first
    upright,  ///< never lies down: straight as a pillar, arms low, whatever the speed
};

struct Input {
    // The power state (shared/power_state.hpp).
    bool flying{}, jumping{}, holding{}, beam{}, reaching{};
    std::uint32_t elapsedMs{};   ///< since the active state began: somebody who comes into view late sees no take-off
    std::uint8_t serial{};       ///< of that state: which fist leads
    Style style{};
    // The body, as shown this frame.
    V3 velocity{};               ///< world, metres a second: x east, y north, z up
    float headingDeg{};          ///< clockwise from north, as on the wire
    bool onGround{true};         ///< it stands or walks (false: its feet are nailed to nothing)
    float groundM{-1};           ///< how far the feet are above the ground; below 0: not known. Turns a dive over in time
    bool proud{true};            ///< stand like a hero when standing still; false leaves standing to the game
    // Where the player looks, degrees clockwise from north and up. Not known: the way the body faces or flies.
    bool aimKnown{};
    float aimYawDeg{}, aimPitchDeg{};
    // The last act that was told.
    Act act{};
    std::uint32_t actId{};       ///< a new number begins it again
    float actAge{};              ///< seconds since it began
    float actLands{};            ///< seconds from its beginning until it lands; below 0: as it was drawn. 0: at once
    Held held{};
};

/// One movement at one moment, for a body standing upright: the same whatever came before it.
inline Pose evaluate(Move m, float t, const Aim &aim = {}, const Body &b = {}) {
    Pose p = solve(play(clip(m), t), b, aim);
    p.weight.fill(1), p.rootWeight = 1;
    return p;
}

class Animator {
  public:
    /// No joint turns faster than this (degrees a second); in a blow a trained man's shoulder and elbow
    /// pass 2000.
    static constexpr float fastest = 1500.f, fastestBlow = 2300.f;
    static constexpr float fastestShift = 9.f;  ///< the body against the ped's origin, m/s
    static constexpr float gravity = 9.81f;

    const Pose &step(const Input &in, float dtS, const Body &b = {}) {
        const float dt = std::clamp(std::isfinite(dtS) ? dtS : 0.f, 0.f, .1f);
        clock_ += dt;
        baseT_ += dt;
        sense(in, dt);
        choose(in, dt);
        const Move act = acting(in);
        const Move over = act != Move::none ? act : in.reaching ? Move::reachHold : in.beam ? Move::heat : Move::none;
        const bool carries = in.holding && act != Move::hurlCar && act != Move::hurlPerson && act != Move::lift && act != Move::drop;

        // The body's own shape.
        const bool swap = (in.serial & 1) != 0;
        Ctl c = play(clip(base_), baseT_);
        if (swap && handed(base_)) c = mirrored(c);
        const Quat own = c.root;
        attitude(in, dt);
        std::uint8_t parts = base_ == Move::none ? 0 : allParts, loaded = 0, laid = 0;
        if (carries) {
            const std::uint8_t p = air_ ? std::uint8_t(upperPart) : still(in) ? std::uint8_t(allParts) : std::uint8_t(upperPart);
            c = mixed(c, play(clip(air_ ? Move::holdFly : Move::hold), 0), p);
            parts |= p, loaded = p;
        }
        if (over != Move::none) {
            if (over != over_) overT_ = 0;
            overT_ += dt;
            Ctl o = play(clip(over), act != Move::none ? actT_ : overT_);
            if (act != Move::none && left_) o = mirrored(o);
            std::uint8_t p = std::uint8_t(upperPart);
            if (carries) p = over == Move::heat ? std::uint8_t(headPart) : p;
            else if (air_) p = act == Move::hit || act == Move::punch || act == Move::airPunch ? std::uint8_t(allParts) : p;
            else if (still(in) || wholeBody(act)) p = std::uint8_t(allParts);
            c = mixed(c, o, p);
            parts |= p, laid = p;
        }
        over_ = over;
        const Mix mix{base_, over, loaded, laid, air_, swap && handed(base_), left_ && act != Move::none};
        if (!(mix == mix_)) cut_ = true, mix_ = mix;
        layers(c, in, own);
        Aim aim;
        aim.dir = look_;
        Pose target = solve(c, b, aim);
        weigh(target, parts, dt);
        blend(target, dt, act);
        stand(b, in.onGround && !air_ && out_.rootWeight > .01f, dt);
        return out_;
    }
    void reset() { *this = Animator{}; }

    const Pose &now() const { return out_; }
    Move base() const { return base_; }     ///< the body's movement, for logs and tests
    Move over() const { return over_; }     ///< what is laid over it
    /// Where the palms are, model space (from the ped's origin, unturned by its heading): what is held belongs between them.
    V3 hands(const Body &b = {}) const {
        const Joints j = joints(out_, b);
        return (palmAt(j, b, L) + palmAt(j, b, R)) * .5f;
    }
    /// Each palm by itself, left then right.
    std::array<V3, 2> palms(const Body &b = {}) const {
        const Joints j = joints(out_, b);
        return {palmAt(j, b, L), palmAt(j, b, R)};
    }
    int limited() const { return limited_; }  ///< how often a joint had to be held back to `fastest`

  private:
    // ---- what the body is doing ----------------------------------------------------------------------------------------
    static float ease(float dt, float s) { return 1.f - std::exp(-dt / s); }
    static float ramp(float v, float from, float to) { const float t = std::clamp((v - from) / (to - from), 0.f, 1.f); return t * t * (3 - 2 * t); }
    static bool handed(Move m) { return m == Move::cruise || m == Move::climb || m == Move::dive || m == Move::takeoff || m == Move::hover || m == Move::slow; }
    static bool wholeBody(Move m) { return m == Move::slam || m == Move::lift || m == Move::chargedPunch || m == Move::launch; }
    static bool fast(Move m) { return m == Move::cruise || m == Move::cruiseSwept || m == Move::boost || m == Move::boostSwept || m == Move::glide; }
    bool still(const Input &in) const { return in.onGround && !air_ && flat_ < .6f; }

    void sense(const Input &in, float dt) {
        const float h = (std::isfinite(in.headingDeg) ? in.headingDeg : 0.f) * degree, s = std::sin(h), co = std::cos(h);
        V3 v = in.velocity;
        if (!std::isfinite(v.x + v.y + v.z)) v = {};
        const V3 own{co * v.x - s * v.y, s * v.x + co * v.y, v.z};
        if (!known_) v_ = own;
        const V3 before = v_;
        v_ = v_ + (own - v_) * ease(dt, .05f);  // samples step a little
        const float was = length(before);
        speed_ = length(v_), flat_ = std::hypot(v_.x, v_.y);
        if (dt > 0) {
            push_ += ((speed_ - was) / dt - push_) * ease(dt, .06f);
            const float turn = known_ ? std::clamp(std::remainder(in.headingDeg - heading_, 360.f) / dt, -360.f, 360.f) : 0.f;
            turn_ += (turn - turn_) * ease(dt, .12f);
        }
        // How hard it came down, remembered for a moment: the sample that lands is often already at rest.
        fall_ = std::max(-own.z, fall_ - 60.f * dt);
        heading_ = in.headingDeg;
        V3 dir{0, 1, 0};
        if (in.aimKnown && std::isfinite(in.aimYawDeg) && std::isfinite(in.aimPitchDeg)) {
            const float y = std::remainder(in.aimYawDeg - in.headingDeg, 360.f) * degree, p = std::clamp(in.aimPitchDeg, -89.f, 89.f) * degree;
            dir = {std::sin(y) * std::cos(p), std::cos(y) * std::cos(p), std::sin(p)};
        } else if (air_ && speed_ > 6) dir = unit(v_);
        // Eyes lead: the look is ahead of the turn.
        look_ = known_ ? unit(look_ + (dir - look_) * ease(dt, .07f), dir) : dir;
    }

    void go(Move m) {
        if (m == base_) return;
        base_ = m, baseT_ = 0;
    }
    void choose(const Input &in, float dt) {
        const bool wasFlying = flying_, wasJumping = jumping_;
        flying_ = in.flying, jumping_ = in.jumping && !in.flying;
        air_ = flying_ || jumping_;
        dwell_ += dt;
        if (flying_) {
            if (!wasFlying) {
                peak_ = speed_;
                if (in.elapsedMs < 600 && !wasJumping) return go(Move::takeoff);
            }
            peak_ = std::max(speed_, peak_ - 12.f * dt);
            if (base_ == Move::takeoff && baseT_ < (flat_ > 9 ? .30f : .52f)) return;
            const float down = -v_.z;
            if (in.style == Style::upright && down < 20.f) {
                if (base_ != Move::upright) dwell_ = 0, go(Move::upright);
                return;
            }
            const bool swept = in.style == Style::swept;
            Move want;
            const bool diving = down > (base_ == Move::dive ? 20.f : 27.f) && flat_ < down * .6f;
            if (diving && in.groundM >= 0 && in.groundM < down * .20f) want = Move::jumpFall;  // over onto its feet
            else if (diving) want = Move::dive;
            else if (down > 3.5f && flat_ < std::max(4.f, down * .5f)) want = Move::descend;
            else if (v_.z > (base_ == Move::climb ? 3.5f : 5.f) && flat_ < v_.z * .8f) want = Move::climb;
            else if (speed_ > (base_ == Move::boost || base_ == Move::boostSwept ? 27.f : 31.f)) want = swept ? Move::boostSwept : Move::boost;
            else if (speed_ > (fast(base_) ? 9.f : 13.f)) want = down > speed_ * (base_ == Move::glide ? .2f : .3f) ? Move::glide : swept ? Move::cruiseSwept : Move::cruise;
            else if (speed_ > (base_ == Move::hover ? 2.5f : 1.5f)) want = Move::slow;
            else want = Move::hover;
            // Pulling up is a movement of its own.
            if (fast(base_) && push_ < -28 && speed_ < peak_ * .8f && want != Move::boost && want != Move::boostSwept) return go(Move::brake), void(peak_ = speed_);
            if (base_ == Move::brake && baseT_ < 1.0f && push_ < 6) return;
            if (want == Move::cruise && base_ == Move::boost && push_ < -28) return;
            if (want != base_ && (dwell_ > .14f || base_ == Move::takeoff)) dwell_ = 0, go(want);
            return;
        }
        if (jumping_) {
            if (base_ == Move::jumpFall ? v_.z > 6 : v_.z > 1.5f || (!wasJumping && in.elapsedMs < 300)) go(Move::jumpUp);
            else go(Move::jumpFall);
            return;
        }
        if (wasFlying || wasJumping) {
            if (in.act == Act::slam && in.actAge < .5f) return go(Move::landHero);
            if (fall_ > 17) return go(Move::landHero);
            if (fall_ > 2 || in.onGround) return go(Move::landSoft);
            return go(Move::none);
        }
        if (base_ == Move::landHero || base_ == Move::landSoft) {
            const bool hero = base_ == Move::landHero;
            if (baseT_ < (hero ? .55f : .18f)) return;                      // the ground has it for a moment
            if (flat_ < 1.2f && baseT_ < clip(base_).length() + .05f) return;  // running on ends it
        }
        go(in.proud && still(in) && !in.holding ? Move::stand : Move::none);
    }
    /// The movement of the act that is on, and its own clock.
    Move acting(const Input &in) {
        Move m = Move::none;
        switch (in.act) {
        case Act::none: break;
        case Act::launch: m = Move::launch; break;
        case Act::lift: m = Move::lift; break;
        case Act::hurl: m = in.held == Held::person ? Move::hurlPerson : Move::hurlCar; break;
        case Act::drop: m = Move::drop; break;
        case Act::punch: m = air_ ? Move::airPunch : Move::punch; break;
        case Act::chargedPunch: m = Move::chargedPunch; break;
        case Act::slam: m = Move::slam; break;
        case Act::clap: m = Move::clap; break;
        case Act::reach: m = Move::reach; break;
        case Act::push: m = Move::push; break;
        case Act::hit: m = Move::hit; break;
        case Act::pose: m = Move::pose; break;
        case Act::cast: m = Move::cast; break;
        case Act::ward: m = Move::ward; break;
        case Act::cage: m = Move::cage; break;
        case Act::gate: m = Move::gate; break;
        case Act::storm: m = Move::storm; break;
        }
        const bool fresh = in.act != lastAct_ || in.actId != lastId_;
        if (fresh) {
            lastAct_ = in.act, lastId_ = in.actId, actOver_ = false;
            left_ = in.act == Act::punch && (in.actId & 1);
        }
        if (m == Move::none || actOver_) return Move::none;
        const Clip &c = clip(m);
        const float age = std::max(0.f, std::isfinite(in.actAge) ? in.actAge : 0.f), lands = in.actLands;
        // The blow lands when it was told to: the part before it is played faster or slower, the rest as drawn. With hardly any time
        // it begins somewhere on the way there, not at ten times the speed.
        actT_ = c.contact <= 0 || lands < 0 ? age : age < lands ? c.contact - (lands - age) * std::min(c.contact / lands, 2.5f) : c.contact + age - lands;
        // Landing from a dive with both fists is the landing itself.
        if (m == Move::slam && (base_ == Move::landHero || air_)) m = Move::none;
        const bool forever = m == Move::pose && flat_ < .4f && !air_;
        if (actT_ > c.length() + .05f && !forever) actOver_ = true;
        if (m == Move::launch && air_) actOver_ = true;
        if (!air_ && flat_ > 1.5f && actT_ > c.contact + .25f && !wholeBody(m)) actOver_ = true;
        const Move now = actOver_ ? Move::none : m;
        if (fresh && now != Move::none) cut_ = true;
        return now;
    }

    // ---- how it lies in the air -----------------------------------------------------------------------------------------
    /// Pitch is measured in the plane of the heading from upright over forward: 90 lies flat, 180 is head down.
    void attitude(const Input &in, float dt) {
        float pitch = 0, roll = 0;
        if (flying_ || (jumping_ && base_ != Move::jumpFall)) {
            const float ahead = v_.y, up = v_.z;
            const float lean = std::clamp(ahead * 2.4f, -20.f, 34.f);
            float lying = 0;
            switch (base_) {
            case Move::cruise: case Move::cruiseSwept: case Move::glide: lying = ramp(speed_, 7.f, 19.f); break;
            case Move::boost: case Move::boostSwept: case Move::dive: lying = 1; break;
            case Move::climb: lying = .75f; break;
            default: break;
            }
            // Along the way it flies, the chest a little above it.
            const float path = speed_ > .5f ? std::acos(std::clamp(up / speed_, -1.f, 1.f)) / degree : 0.f;
            const float proudBy = base_ == Move::boost || base_ == Move::boostSwept ? 5.f : base_ == Move::dive ? 0.f : 10.f;
            const float along = std::clamp(path - proudBy, 0.f, 178.f);
            pitch = base_ == Move::descend ? std::clamp(ahead, -6.f, 10.f) : base_ == Move::upright ? lean * .45f : jumping_ ? lean * .5f : lean + (along - lean) * lying;
            // A turn is flown, not steered: the bank a real turn at this speed needs, up to a knife edge.
            const float bank = std::atan(speed_ * turn_ * degree / gravity) / degree;
            roll = std::clamp(bank * (.35f + .65f * lying), -68.f, 68.f) + std::clamp(v_.x * 2.2f, -24.f, 24.f) * (1 - lying);
            if (in.holding) pitch = std::clamp(pitch, -10.f, 24.f), roll = std::clamp(roll, -14.f, 14.f);
        }
        // Heavy things do not follow at once; they come smoothly and settle.
        const auto toward = [dt](float &x, float &v, float to, float w) {
            const float e = std::exp(-w * dt), d = x - to, t = (v + w * d) * dt;
            x = to + (d + t) * e, v = (v - w * t) * e;
        };
        if (!known_) pitch_ = pitch, roll_ = roll, trailPitch_ = pitch, trailRoll_ = roll;
        const float quick = !air_ ? 26.f : base_ == Move::jumpFall ? 22.f : base_ == Move::brake ? 17.f : 10.5f;
        toward(pitch_, pitchV_, pitch, quick);
        toward(roll_, rollV_, roll, 9.f);
        toward(trailPitch_, trailPitchV_, pitch_, 9.f);
        toward(trailRoll_, trailRollV_, roll_, 8.f);
        toward(sway_, swayV_, turn_, 7.f);
        known_ = true;
    }

    /// What no key pose holds: breath, drift, wind, the legs left behind, the look into a turn.
    void layers(Ctl &c, const Input &in, const Quat &own) {
        const auto wave = [this](float hz, float phase) { return std::sin((clock_ * hz + phase) * 6.2831853f); };
        const float breath = wave(.27f, 0);
        const bool acts = over_ != Move::none;
        c.spine.x -= breath * 1.3f;
        for (float &u : c.clavUp) u += breath * 1.2f;
        if (!air_) {
            if (base_ == Move::stand && !acts) {  // the weight goes from one foot to the other and back
                const float to = wave(.09f, .1f);
                c.offset.x += .012f * to, c.hips.y += 1.4f * to, c.spine.y -= 1.8f * to, c.head.z += 3.f * wave(.07f, .4f);
            }
            return;
        }
        if (base_ == Move::hover) {  // now and then the legs change places
            const float cycle = std::fmod(baseT_, 13.f), w = ramp(cycle, 5.5f, 7.1f) - ramp(cycle, 11.4f, 13.f);
            if (w > 0) c = mixed(c, mirrored(c), legsPart, w);
        }
        const float lying = std::clamp(pitch_ / 80.f, 0.f, 1.f);
        const float calm = base_ == Move::hover ? 1.f : base_ == Move::upright ? .7f * (1.f - ramp(speed_, 4.f, 20.f)) : base_ == Move::slow || base_ == Move::brake ? .5f : 0.f;
        // In place it is never still, and no two parts move together.
        c.offset.z += calm * (.055f * wave(.31f, .1f) + .02f * wave(.53f, .4f));
        c.offset.x += calm * .03f * wave(.17f, .2f);
        const float ride = fast(base_) || base_ == Move::climb || base_ == Move::dive ? 1.f : 0.f;  // carried by the air, not on rails
        const Quat drift = turnX(calm * 1.8f * wave(.23f, .3f) + ride * 1.4f * wave(.29f, .1f)) * turnY(calm * 2.2f * wave(.17f, .33f)) * turnZ(ride * 3.2f * wave(.13f, .5f));
        c.offset.z += ride * .035f * wave(.21f, 0), c.offset.x += ride * .04f * wave(.12f, .7f);
        for (std::size_t i = 0; i < 2; ++i) {
            const float m = i ? 1.f : -1.f, ph = i ? .0f : .37f;
            if (!acts && !in.holding) c.arm[i] = turnY(-m * calm * 3.f * (1 + wave(.27f, .75f + ph * .2f))) * turnX(calm * 3.f * wave(.21f, ph)) * c.arm[i];
            c.leg[i] = turnX(calm * 4.f * wave(.24f, .15f + ph)) * c.leg[i];
            c.knee[i] += calm * 5.f * (1 + wave(.24f, .02f + ph));
        }
        // The legs weigh something: they come after the body and swing wide in a turn.
        const float lagPitch = std::clamp((pitch_ - trailPitch_) * (base_ == Move::brake ? .45f : .9f), -38.f, 38.f), lagRoll = std::clamp((roll_ - trailRoll_) * .55f, -16.f, 16.f);
        const float swing = std::clamp((turn_ * .6f + (turn_ - sway_) * .5f) * .16f, -16.f, 16.f) * lying;
        for (std::size_t i = 0; i < 2; ++i) {
            const Quat late = turnY(-lagRoll + swing) * turnX(lagPitch * (i ? .8f : 1.f));
            c.leg[i] = late * c.leg[i];
            c.knee[i] += std::max(0.f, -lagPitch) * .5f + std::max(0.f, lagPitch) * .35f;
        }
        c.spine.x -= std::clamp(pitchV_ * .03f, -10.f, 10.f);
        // Into the turn: the chest bends, the eyes are there first.
        const float into = std::clamp(turn_ * .16f, -20.f, 20.f);
        c.spine.y += into * lying + into * .25f, c.spine.z -= into * .5f * (1 - lying);
        c.head.y += into * .5f;
        if (!acts && !in.holding && lying > .3f) {
            const float hard = std::clamp((std::abs(turn_) - 45.f) / 60.f, 0.f, 1.f) * lying;
            const std::size_t outer = turn_ > 0 ? 0 : 1;  // the outer leg folds in a hard turn
            c.knee[outer] += 34.f * hard;
            c.leg[outer] = turnX(16.f * hard) * c.leg[outer];
        }
        // The wind at speed: small, quick, more toward the ends.
        const float wind = ramp(speed_, 14.f, 45.f) * (base_ == Move::brake ? .5f : 1.f);
        if (wind > 0) {
            const float a = wind * (.55f * wave(9.1f, 0) + .45f * wave(13.7f, .3f)), d = wind * (.6f * wave(7.7f, .6f) + .4f * wave(11.9f, .1f));
            c.spine.y += a * .5f, c.head.y += d * .6f;
            for (std::size_t i = 0; i < 2; ++i) {
                const float o = i ? a : d;
                if (c.nailed[i] < .5f) c.arm[i] = turnX(o * .9f) * turnY(d * .7f) * c.arm[i];
                c.leg[i] = turnX((i ? d : a) * 1.3f) * turnY(o * .8f) * c.leg[i];
                c.ankle[i] += o * 1.6f;
            }
        }
        // All of it hangs on the way the body lies.
        const Quat lies = turnX(-pitch_);
        c.root = unit(turnY(roll_ * lying) * lies * turnY(roll_ * (1 - lying)) * drift * (jumping_ || base_ == Move::brake || base_ == Move::takeoff ? own : c.root));
    }

    // ---- one movement into the next --------------------------------------------------------------------------------------
    void weigh(Pose &p, std::uint8_t parts, float dt) {
        const auto want = [&](Part a) { return parts & a ? 1.f : 0.f; };
        const float up = dt / .10f, down = dt / .28f;
        const auto closer = [&](float &w, float to) { w = to > w ? std::min(to, w + up) : std::max(to, w - down); };
        closer(share_[0], want(bodyPart)), closer(share_[1], want(spinePart)), closer(share_[2], want(headPart));
        closer(share_[3], want(armLPart)), closer(share_[4], want(armRPart)), closer(share_[5], want(legsPart));
        const auto soft = [](float w) { return w * w * (3 - 2 * w); };
        p.rootWeight = soft(share_[0]);
        for (std::size_t i = 0; i < bones; ++i) p.weight[i] = soft(share_[group(i)]);
        // Walking with a load, the back follows the game's steps a little.
        if (!(parts & legsPart)) for (std::size_t i = at(Bone::spine0); i <= at(Bone::spine3); ++i) p.weight[i] *= .8f;
    }
    static std::size_t group(std::size_t bone) {
        const Bone b = Bone(bone);
        if (b == Bone::pelvis) return 0;
        if (b <= Bone::spine3) return 1;
        if (b <= Bone::head) return 2;
        if (b <= Bone::handR) return (bone & 1) ? 3 : 4;  // clavicleL is 7: the left ones are odd
        return 5;
    }
    /// How soon a bone gives up where it came from: the hips first, hands and feet last.
    static float quickness(std::size_t bone) {
        switch (Bone(bone)) {
        case Bone::pelvis: case Bone::spine0: case Bone::spine1: return 1.15f;
        case Bone::spine2: case Bone::spine3: case Bone::clavicleL: case Bone::clavicleR: case Bone::thighL: case Bone::thighR: return 1.f;
        case Bone::upperArmL: case Bone::upperArmR: case Bone::calfL: case Bone::calfR: case Bone::neck: return .92f;
        case Bone::head: case Bone::forearmL: case Bone::forearmR: return .84f;
        default: return .74f;
        }
    }
    /// A change of movement never cuts: what the old one had and the new one has not, place and speed, dies away on top of the
    /// new one (inertialisation; no two movements are ever mixed, so nothing goes mushy).
    void blend(Pose &target, float dt, Move act) {
        if (!begun_) {
            out_ = before_ = target;
            begun_ = true, cut_ = false;
            return;
        }
        blow_ = act == Move::punch || act == Move::chargedPunch || act == Move::airPunch || act == Move::hit || act == Move::push || act == Move::clap ||
                act == Move::slam || act == Move::hurlCar || act == Move::hurlPerson || act == Move::cast || act == Move::gate;
        if (cut_) {
            const float per = lastDt_ > 0 ? 1.f / lastDt_ : 0.f;
            for (std::size_t i = 0; i <= bones; ++i) {
                const Quat &now = i < bones ? out_.local[i] : out_.root, &was = i < bones ? before_.local[i] : before_.root, &to = i < bones ? target.local[i] : target.root;
                V3 v = toVector(now * inverse(was)) * per;
                const float s = length(v);
                if (s > 9.f) v = v * (9.f / s);  // about 500 degrees a second go over
                off_[i] = toVector(now * inverse(to)), offV_[i] = v;
            }
            slide_ = out_.offset - V3{0, 0, raise_} - target.offset;
            slideV_ = (out_.offset - before_.offset) * per;
            for (std::size_t i = 0; i < 2; ++i) curl_[i] = out_.curl[i] - target.curl[i];
            soon_ = blow_ ? 34.f : base_ == Move::landHero || base_ == Move::landSoft ? 26.f : base_ == Move::takeoff || base_ == Move::jumpUp ? 24.f
                    : act != Move::none ? 18.f : base_ == Move::hover || base_ == Move::upright || base_ == Move::stand || base_ == Move::none ? 8.f : 12.f;
            cut_ = false;
        }
        before_ = out_;
        const auto fade = [dt](V3 &x, V3 &v, float w) {
            const float e = std::exp(-w * dt);
            const V3 t = (v + x * w) * dt;
            x = (x + t) * e, v = (v - t * w) * e;
        };
        for (std::size_t i = 0; i <= bones; ++i) {
            Quat &to = i < bones ? target.local[i] : target.root;
            fade(off_[i], offV_[i], soon_ * (i < bones ? quickness(i) : 1.f));
            if (dot(off_[i], off_[i]) > 1e-9f) to = unit(fromVector(off_[i]) * to);
            const Quat &was = i < bones ? out_.local[i] : out_.root;
            const float turn = degreesBetween(was, to), most = (blow_ ? fastestBlow : fastest) * dt;
            if (turn > most) to = slerp(was, to, turn > 0 ? most / turn : 1.f), ++limited_;
        }
        fade(slide_, slideV_, soon_);
        target.offset = target.offset + slide_;
        for (std::size_t i = 0; i < 2; ++i) curl_[i] *= std::exp(-dt * soon_), target.curl[i] = std::clamp(target.curl[i] + curl_[i], 0.f, 1.f);
        out_ = target;
        if (dt > 0) lastDt_ = dt;
    }
    /// Between two standing poses a foot may come out a little low: the body is raised by as much, never lowered, and never at once.
    void stand(const Body &b, bool onGround, float dt) {
        float need = 0;
        if (onGround) {
            const Joints j = joints(out_, b);
            need = std::max(0.f, -b.floor - std::min(lowestOfFoot(j, b, L), lowestOfFoot(j, b, R)));
        }
        raise_ += std::clamp(need - raise_, -3.f * dt, 5.f * dt);
        out_.offset.z += raise_;
        const V3 went = out_.offset - before_.offset;
        const float shift = length(went), most = fastestShift * dt;
        if (shift > most) out_.offset = before_.offset + went * (most / shift);
    }

    /// What this frame's pose is put together from: when any of it changes, blend() bridges the gap.
    struct Mix {
        Move base{}, over{};
        std::uint8_t loaded{}, laid{};  ///< the parts that carry, and those the act has
        bool air{}, swapped{}, left{};
        bool operator==(const Mix &) const = default;
    };
    Mix mix_{};
    Pose out_{}, before_{};
    std::array<V3, bones + 1> off_{}, offV_{};
    V3 slide_{}, slideV_{};
    std::array<float, 2> curl_{};
    std::array<float, 6> share_{};
    float soon_{12}, lastDt_{}, raise_{};
    bool begun_{}, cut_{}, known_{}, blow_{};
    Move base_{Move::none}, over_{Move::none};
    float clock_{}, baseT_{}, overT_{}, actT_{}, dwell_{1};
    Act lastAct_{Act::none};
    std::uint32_t lastId_{};
    bool actOver_{}, left_{}, flying_{}, jumping_{}, air_{};
    V3 v_{}, look_{0, 1, 0};
    float speed_{}, flat_{}, push_{}, turn_{}, heading_{}, fall_{}, peak_{};
    float pitch_{}, pitchV_{}, roll_{}, rollV_{}, trailPitch_{}, trailPitchV_{}, trailRoll_{}, trailRollV_{}, sway_{}, swayV_{};
    int limited_{};
};
}  // namespace sixm::hero
