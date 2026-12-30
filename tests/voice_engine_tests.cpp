// Proximity voice in the client: the Opus engine end to end with synthetic audio and a virtual
// clock (no device, no network). A speaks a tone; its records go to B as the server would relay
// them; B's speakers measure what is played.
#include "adapters/mock/audio.hpp"
#include "client/voice/engine.hpp"

#include <cmath>
#include <functional>
#include <stdexcept>

using namespace sixm;
using namespace sixm::voice;
namespace {
void check(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}

Message relayed(Message up, float distance, float pan, float range = 25) {
    up.kind = Kind::voiceRelay;
    up.session = 2;
    up.player = 1001;
    up.entity = 101;
    up.voiceDistance = static_cast<std::uint16_t>(distance * 10);
    up.voicePan = static_cast<std::int8_t>(pan * 100);
    up.voiceRange = static_cast<std::uint16_t>(range * 10);
    return up;
}

struct Pair {
    Engine a, b;
    MockAudio mic, speakers;
    std::function<void(Message &, Id)> deliver;  // the "server" between A and B
    explicit Pair(double tone = 450) : mic(tone, 0.3f), speakers(0, 0, {450, 650}) {
        Settings open;
        open.mode = Mode::open;
        a.configure(open);
        a.setNetwork(true, 1001);
        a.setMicrophone(true);
        b.setNetwork(true, 1002);
        mic.start("", "", [this](const float *p, size_t n) { a.captured(p, n); }, [this](float *s, size_t n) { a.render(s, n); });
        speakers.start("", "", {}, [this](float *s, size_t n) { b.render(s, n); });
        mic.pump(0);
        speakers.pump(0);
    }
    /// Runs `ms` of virtual time in 20 ms steps from `from`.
    Id run(Id from, Id ms, float distance, float pan) {
        for (Id t = from + 20; t <= from + ms; t += 20) {
            mic.pump(t);
            for (auto &m : a.takeOutgoing()) {
                auto r = relayed(m, distance, pan);
                if (deliver) deliver(r, t);
                else b.received(r, t);
            }
            speakers.pump(t);
        }
        return from + ms;
    }
};
}  // namespace

void voiceEngineTest() {
    check(distanceGain(1, 25) == 1 && distanceGain(25, 25) == 0 && distanceGain(30, 25) == 0, "gain: full up close, none at the range");
    float last = 2;
    for (float d = 0; d <= 25; d += 0.5f) {
        const float g = distanceGain(d, 25);
        check(g <= last && g >= 0 && g <= 1, "gain falls monotonically with distance");
        last = g;
    }

    // A tone at 5 m, a little to the right: B hears 450 Hz, not 650 Hz, louder on the right.
    Pair near;
    near.run(0, 2000, 5, 0.5f);
    const auto n = near.speakers.analysis();
    check(n.toneRms[0] > 0.08, "the speaker's 450 Hz tone arrives through Opus");
    check(n.toneRms[1] < n.toneRms[0] * 0.05, "and nothing at 650 Hz");
    check(n.loudSeconds > 1.7, "about two seconds of audio are played");
    check(n.pan > 0.1, "a speaker on the right is louder on the right");
    const auto ns = near.b.snapshot(2000);
    check(ns.stats.decoded > 90 && ns.stats.concealed <= 2 && ns.stats.invalid == 0, "frames are decoded, hardly any concealed");
    check(ns.players.size() == 1 && ns.players[0].player == 1001 && (ns.players[0].flags & talking) && ns.players[0].inRange,
          "B shows A talking");
    const auto as = near.a.snapshot(2000);
    check(as.transmitting && (as.selfFlags & talking) && as.inputLevel > 70, "A shows itself talking with a high input level");

    // The same at 20 m is much quieter.
    Pair far;
    far.run(0, 2000, 20, 0.5f);
    check(far.speakers.analysis().toneRms[0] < n.toneRms[0] * 0.2, "20 m away is much quieter than 5 m");

    // By radio: as loud as somebody close by, in the middle, whatever the record says about distance; low sounds are cut.
    Pair radioPair, rumble(100), beside(100);
    for (auto *p : {&radioPair, &rumble})
        p->deliver = [p](Message &m, Id t) {
            m.voiceFlags |= voiceRadio;
            m.voiceDistance = m.voiceRange = 0;
            p->b.received(m, t);
        };
    radioPair.run(0, 2000, 0, 0.5f);
    const auto r = radioPair.speakers.analysis();
    check(r.toneRms[0] > n.toneRms[0] * 0.7, "a radio voice is heard at normal volume");
    check(radioPair.b.snapshot(2000).players[0].flags & heard, "and its speaker is shown as heard");
    rumble.run(0, 2000, 0, 0);
    beside.run(0, 2000, 1, 0);
    check(rumble.speakers.analysis().rms < beside.speakers.analysis().rms * 0.6, "a radio cuts the low sounds");

    // Push-to-talk: nothing while released; frames while held; a 100 ms tail and an end flag after.
    Pair ptt;
    Settings s;
    s.mode = Mode::pushToTalk;
    ptt.a.configure(s);
    ptt.mic.pump(200);
    check(ptt.a.takeOutgoing().empty(), "push-to-talk released: nothing is sent");
    ptt.a.setPushToTalk(true);
    ptt.mic.pump(400);
    auto held = ptt.a.takeOutgoing();
    size_t frames = 0;
    for (auto &m : held) frames += m.voiceFrames.size();
    check(frames == 10 && !(held.back().voiceFlags & voiceEnd), "held for 200 ms: 10 frames");
    ptt.a.setPushToTalk(false);
    ptt.mic.pump(600);
    auto released = ptt.a.takeOutgoing();
    frames = 0;
    for (auto &m : released) frames += m.voiceFrames.size();
    check(frames == 5 && (released.back().voiceFlags & voiceEnd), "released: 100 ms tail, then the end of the talk spurt");
    check(released.front().sequence == held.back().sequence + held.back().voiceFrames.size(), "sequences continue without holes");

    // The radio key: nothing without a channel; with one, records of their own that say so.
    {
        const auto radioFrames = [&](Id until, size_t &plain) {
            size_t radioed = plain = 0;
            ptt.mic.pump(until);
            for (auto &m : ptt.a.takeOutgoing()) ((m.voiceFlags & voiceRadio) ? radioed : plain) += m.voiceFrames.size();
            return radioed;
        };
        size_t plain{};
        ptt.a.setRadio(true);
        check(!radioFrames(620, plain) && !plain, "no channel: the radio key sends nothing");
        Message member{Kind::voiceState};
        member.player = 1001;
        member.entity = 101;
        member.voiceFlags = radio;
        ptt.a.received(member, 620);
        check(radioFrames(680, plain) == 3 && !plain && ptt.a.snapshot(680).onRadio, "in a channel: radio records");
        ptt.a.setPushToTalk(true);
        check(radioFrames(720, plain) == 2 && !plain, "with both keys the radio has the voice");
        ptt.a.setRadio(false);
        check(radioFrames(860, plain) == 5 && plain == 2, "released: its 100 ms tail stays on the radio, then the voice key speaks");
        ptt.a.setPushToTalk(false);
        ptt.a.setRadio(true);
        member.voiceFlags = 0;
        ptt.a.received(member, 860);
        ptt.mic.pump(1000);
        (void)ptt.a.takeOutgoing();
        check(!radioFrames(1100, plain) && !plain, "out of the channel: silent");
        ptt.a.setRadio(false);
    }

    // Voice off and no server voice: nothing is sent.
    s.mode = Mode::off;
    ptt.a.configure(s);
    ptt.a.setPushToTalk(true);
    ptt.mic.pump(1200);
    check(ptt.a.takeOutgoing().empty(), "voice off: nothing is sent");
    s.mode = Mode::pushToTalk;
    ptt.a.configure(s);
    ptt.a.setNetwork(false, 1001);
    ptt.mic.pump(1400);
    check(ptt.a.takeOutgoing().empty(), "a server without voice: nothing is sent");

    // Network jitter: frames arrive in bursts of 140 ms; an underrun stretches, nothing is skipped.
    Pair bursty;
    std::vector<Message> held2;
    bursty.deliver = [&](Message &m, Id t) {
        held2.push_back(m);
        if (t % 140 == 0) {
            for (auto &h : held2) bursty.b.received(h, t);
            held2.clear();
        }
    };
    bursty.run(0, 2000, 5, 0);
    const auto bs = bursty.b.snapshot(2000);
    check(bs.stats.decoded > 85 && bs.stats.late == 0 && bursty.speakers.analysis().toneRms[0] > 0.06, "bursts of 140 ms still play, no frame is skipped");

    // A lost frame is concealed; garbage frames are concealed too, never crash.
    Pair lossy;
    Id count = 0;
    lossy.deliver = [&](Message &m, Id t) {
        if (++count == 20) return;  // one record lost
        if (count == 30) m.voiceFrames = {Bytes(37, 0xff)};
        lossy.b.received(m, t);
    };
    lossy.run(0, 1500, 5, 0);
    const auto ls = lossy.b.snapshot(1500);
    check(ls.stats.concealed >= 1 && ls.stats.decoded > 60, "a hole is concealed and playback continues");

    // Heard (the name tag's microphone): held 300 ms after the last frame, never before audio arrived, never from the
    // server's talking flag alone (that reaches listeners out of earshot too).
    check(!heardNow(false, 0, 0) && !heardNow(false, 0, 5000), "nothing arrived: not heard");
    check(heardNow(false, 1000, 1000) && heardNow(false, 1000, 1299) && !heardNow(false, 1000, 1300), "held for 300 ms after a frame");
    check(heardNow(true, 1000, 9000), "still playing (buffered or concealed): heard");
    check(!heardNow(false, 1000, 999), "a clock behind the last frame is not a wrap to heard");
    check((ns.players[0].flags & heard) != 0, "B hears A: the heard flag is set while A's audio plays");
    near.speakers.pump(3000);  // a second more of playback with nothing arriving: the buffer runs dry, playing stops
    const auto quiet = near.b.snapshot(3000);
    check(quiet.players.size() == 1 && !(quiet.players[0].flags & heard) && !(quiet.players[0].flags & talking),
          "a second after A's last frame: neither heard nor talking");
    {
        Engine far2;
        far2.setNetwork(true, 1002);
        Message st{Kind::voiceState};
        st.player = 1001;
        st.entity = 101;
        st.voiceFlags = talking | microphone;  // talking, but beyond this listener's range: no relay records here
        far2.received(st, 0);
        const auto fs = far2.snapshot(100);
        check(fs.players.size() == 1 && (fs.players[0].flags & talking) && !(fs.players[0].flags & heard),
              "the server's talking flag alone does not make a speaker heard");
    }

    // Server state: flags for another player; a player who left is forgotten; mute of self.
    Engine e;
    e.setNetwork(true, 7);
    Message st{Kind::voiceState};
    st.player = 9;
    st.entity = 90;
    st.voiceFlags = microphone;
    e.received(st, 0);
    check(e.snapshot(0).players.size() == 1 && e.snapshot(0).players[0].flags == microphone, "another player's state");
    st.voiceFlags = 0;
    st.entity = 0;
    e.received(st, 0);
    check(e.snapshot(0).players.empty(), "a player who left is forgotten");
    st.player = 7;
    st.voiceFlags = operatorMuted;
    st.voiceRange = 300;
    e.received(st, 0);
    check((e.snapshot(0).selfFlags & operatorMuted) && e.snapshot(0).rangeM == 30, "an operator's mute and the range reach the player");
    Message self;
    check(e.selfStateChanged(self) && self.voiceFlags == selfMuted && !e.selfStateChanged(self), "self state: no microphone yet");
    e.setMicrophone(true);
    check(e.selfStateChanged(self) && self.voiceFlags == microphone, "self state: a microphone");
}
