// Proximity voice: the wire records, the server relay's rules, the shared settings record and the
// DualSense mic button's reports (docs/VOICE.md). No audio and no Opus here: frames are opaque bytes to the server.
#include "client/voice/audio.hpp"
#include "client/voice/ps_mic.hpp"
#include "protocol/codec.hpp"
#include "server/voice_relay.hpp"
#include "shared/voice_settings.hpp"

#include <array>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>

using namespace sixm;
namespace {
void check(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}
template <class F> bool refuses(F f) {
    try {
        f();
    } catch (const ProtocolError &) {
        return true;
    }
    return false;
}
Bytes frame(size_t n, unsigned char fill = 0x5a) { return Bytes(n, fill); }
}  // namespace

void voiceCodecTest() {
    Message up{Kind::voice};
    up.session = 7;
    up.sequence = 41;
    up.voiceFrames = {frame(61), frame(58, 1)};
    auto d = decode(encode(up));
    check(d.kind == Kind::voice && d.session == 7 && d.sequence == 41 && d.voiceFrames.size() == 2 && d.voiceFrames[1] == frame(58, 1) &&
              !d.voiceFlags, "voice record round trip");
    check(encode(up).size() == 1 + 8 + 4 + 1 + 1 + 2 + 61 + 2 + 58, "voice record is compact (no padding, no tags)");

    Message relay{Kind::voiceRelay};
    relay.session = 9;
    relay.player = 1234;
    relay.entity = 1235;
    relay.sequence = 0xfffffffe;
    relay.voiceFlags = voiceEnd;
    relay.voiceDistance = 125;
    relay.voicePan = -73;
    relay.voiceRange = 250;
    relay.voiceFrames = {frame(maxVoiceFrameBytes)};
    d = decode(encode(relay));
    check(d.player == 1234 && d.entity == 1235 && d.sequence == 0xfffffffe && d.voiceFlags == voiceEnd && d.voiceDistance == 125 &&
              d.voicePan == -73 && d.voiceRange == 250 && d.voiceFrames.front().size() == maxVoiceFrameBytes,
          "relay record round trip, negative pan");

    Message end{Kind::voice};
    end.session = 7;
    end.sequence = 43;
    end.voiceFlags = voiceEnd;
    d = decode(encode(end));
    check(d.voiceFrames.empty() && d.voiceFlags == voiceEnd, "an end marker may carry no audio");

    Message state{Kind::voiceState};
    state.session = 9;
    state.player = 1234;
    state.entity = 1235;
    state.voiceFlags = voice::talking | voice::microphone;
    state.voiceRange = 250;
    d = decode(encode(state));
    check(d.player == 1234 && d.entity == 1235 && d.voiceFlags == (voice::talking | voice::microphone) && d.voiceRange == 250,
          "state record round trip");

    Message bad = up;
    bad.voiceFrames.assign(maxVoiceFrames + 1, frame(10));
    check(refuses([&] { (void)encode(bad); }), "more than three frames refused when sending");
    bad.voiceFrames = {frame(maxVoiceFrameBytes + 1)};
    check(refuses([&] { (void)encode(bad); }), "an oversized frame refused when sending");
    bad.voiceFrames.clear();
    check(refuses([&] { (void)encode(bad); }), "no audio without the end flag refused");
    // Hostile input on the wire.
    auto bytes = encode(up);
    auto count = 1 + 8 + 4 + 1;
    auto forged = bytes;
    forged[count] = 4;
    check(refuses([&] { (void)decode(forged); }), "a frame count over three refused");
    forged = bytes;
    forged[count + 1] = 0;
    forged[count + 2] = 0;
    check(refuses([&] { (void)decode(forged); }), "an empty frame refused");
    forged = bytes;
    forged[count + 1] = 0xff;
    forged[count + 2] = 0x01;
    check(refuses([&] { (void)decode(forged); }), "a frame longer than the limit refused");
    check(refuses([&] { (void)decode(bytes.substr(0, bytes.size() - 1)); }), "a truncated frame refused");
    forged = bytes;
    forged[count] = 0;
    check(refuses([&] { (void)decode(forged.substr(0, count + 1)); }), "an empty record without the end flag refused");
}

void voiceRelayTest() {
    VoiceConfig config;
    config.enabled = true;
    VoiceRelay relay(config);
    // A at the origin facing +y; B 10 m east (A's right), C 30 m east (in scope, out of range),
    // D 5 m north but A is not in D's scope, E in another instance, F without voice.
    std::map<Id, Id> sees{{101, 1}, {102, 1}, {103, 1}, {104, 1}, {105, 1}, {106, 1}};
    std::map<Id, Id> blind{};
    auto peer = [&](Id n, float x, float y, std::string instance = {}, const std::map<Id, Id> *visible = nullptr) {
        VoicePeer p{n, 1000 + n, 100 + n, true, true, Pose{x, y, 0, 0}, std::move(instance)};
        p.visible = visible ? visible : &sees;
        return p;
    };
    std::vector<VoicePeer> peers{peer(1, 0, 0), peer(2, 10, 0), peer(3, 30, 0), peer(4, 0, 5, {}, &blind), peer(5, 3, 0, "garage"),
                                 peer(6, 2, 0)};
    peers[5].voice = false;
    Message m{Kind::voice};
    m.session = 1;
    m.sequence = 1;
    m.voiceFrames = {frame(60)};
    Id now = 10000;
    auto out = relay.relay(now, peers[0], m, peers);
    check(out.size() == 1 && out[0].session == 2, "only the listener in range, in scope, in the same instance and with voice hears");
    const auto &r = out[0].message;
    check(r.kind == Kind::voiceRelay && r.player == 1001 && r.entity == 101 && r.voiceDistance == 100 && r.voiceRange == 250,
          "the relay names the speaker, the distance (dm) and the range");
    check(r.voicePan == -100, "B faces north with A to the west: A is heard on the left");
    float distance{}, pan{};
    VoiceRelay::geometry(Pose{0, 0, 90, 0}, Pose{0, 10, 0, 0}, distance, pan);
    check(distance == 10 && pan < -0.99f, "facing east (heading 90), a speaker to the north is on the left");
    VoiceRelay::geometry(Pose{0, 0, 0, 0}, Pose{0, 10, 0, 0}, distance, pan);
    check(std::abs(pan) < 0.01f, "straight ahead is centred");
    check(relay.talking(1, now + 100) && !relay.talking(1, now + 500), "talking until 400 ms without frames");

    // Order: an old sequence within a talk spurt is dropped.
    m.sequence = 0;
    check(relay.relay(now, peers[0], m, peers).empty() && relay.counters().droppedOrder == 1, "an old sequence is dropped");
    // End of a talk spurt, then a new one may start numbering again.
    m.sequence = 2;
    m.voiceFlags = voiceEnd;
    check(relay.relay(now, peers[0], m, peers).size() == 1 && !relay.talking(1, now + 1), "an end flag ends talking at once");
    m.voiceFlags = 0;
    m.sequence = 1;
    check(relay.relay(now, peers[0], m, peers).size() == 1, "a new talk spurt may restart its numbering");

    // Range: an operator raises A's range to 40 m: C hears too.
    check(!relay.setRange(1, 80) && !relay.setRange(1, 0.5f), "ranges outside 1..50 m refused");
    check(relay.setRange(1, 40) && relay.range(1) == 40, "per-player range");
    m.sequence = 2;
    out = relay.relay(now, peers[0], m, peers);
    check(out.size() == 2 && out[1].session == 3 && out[1].message.voiceRange == 400, "the larger range reaches C at 30 m");
    relay.setRange(1, 0);
    check(relay.range(1) == 25, "0 restores the server default");

    // A listener whose connection is behind misses frames instead of queueing more.
    peers[1].queuedRecords = 200;
    m.sequence = 3;
    check(relay.relay(now, peers[0], m, peers).empty() && relay.counters().droppedBacklog == 1, "a backlogged listener is skipped");
    peers[1].queuedRecords = 0;

    // Operator mute.
    check(relay.mute(1, true) && relay.muted(1), "mute");
    m.sequence = 4;
    check(relay.relay(now, peers[0], m, peers).empty() && relay.counters().droppedMuted == 1, "a muted speaker is not relayed");
    check(relay.flags(1, now) & voice::operatorMuted, "mute is published as a flag");
    check(!(relay.flags(1, now) & voice::talking), "a muted player is never shown talking");
    relay.mute(1, false);

    // A speaker without a character in the world is not heard.
    peers[0].inWorld = false;
    m.sequence = 5;
    check(relay.relay(now, peers[0], m, peers).empty() && relay.counters().droppedNoWorld == 1, "no character, no voice");
    peers[0].inWorld = true;

    // Rate limit: 30 frames of burst, 60 per second sustained.
    VoiceRelay limited(config);
    Message three = m;
    three.voiceFrames = {frame(60), frame(60), frame(60)};
    size_t relayed = 0;
    for (std::uint32_t i = 0; i < 12; ++i) {
        three.sequence = 1 + 3 * i;
        relayed += limited.relay(now, peers[0], three, peers).size();
    }
    check(relayed == 10 && limited.counters().droppedRate == 2, "the burst allows 30 frames at once");
    three.sequence = 100;
    check(limited.relay(now + 50, peers[0], three, peers).size() == 1, "60 frames per second refill (3 frames after 50 ms)");
    Message big = m;
    big.voiceFrames = {frame(400), frame(400), frame(400)};
    VoiceRelay bytes(config);
    relayed = 0;
    for (std::uint32_t i = 0; i < 8; ++i) {
        big.sequence = 1 + 3 * i;
        relayed += bytes.relay(now, peers[0], big, peers).size();
    }
    check(relayed == 6 && bytes.counters().droppedRate == 2, "the byte budget (8000 bytes of burst) limits large frames");

    // State: every voice listener learns every voice player's flags once, then only changes.
    VoiceRelay states(config);
    std::vector<VoicePeer> two{peer(1, 0, 0), peer(2, 10, 0)};
    auto first = states.tick(now, two);
    check(first.size() == 4, "first tick: each of two listeners hears of both players");
    check(states.tick(now, two).empty(), "no change, no records");
    states.selfState(2, voice::microphone | voice::talking);
    auto changed = states.tick(now, two);
    check(changed.size() == 2 && changed[0].message.player == 1002 && changed[0].message.voiceFlags == voice::microphone,
          "a client's own state: only the microphone and self-mute bits are taken");
    m.sequence = 1;
    states.relay(now, two[0], m, two);
    changed = states.tick(now, two);
    check(changed.size() == 2 && (changed[0].message.voiceFlags & voice::talking), "talking is published to everyone");
    check(states.tick(now + 1000, two).size() == 2, "and so is the end of talking");
    states.remove(1);
    two.erase(two.begin());
    changed = states.tick(now + 1000, two);
    check(changed.size() == 1 && changed[0].session == 2 && changed[0].message.player == 1001 && !changed[0].message.voiceFlags &&
              !changed[0].message.entity,
          "a player who left is cleared once");

    // The player list's voice word (players.status "voice", F8 > Online > Players) from the published flags.
    check(std::string(VoiceRelay::listState(false, voice::microphone)).empty(), "no negotiated voice: no word (the list says no voice)");
    check(std::string(VoiceRelay::listState(true, 0)) == "on", "voice before the client's first state: on");
    check(std::string(VoiceRelay::listState(true, voice::microphone)) == "on", "microphone open, not talking: on");
    check(std::string(VoiceRelay::listState(true, voice::microphone | voice::talking)) == "talking", "talking");
    check(std::string(VoiceRelay::listState(true, voice::selfMuted)) == "off", "voice off or no microphone: off");
    check(std::string(VoiceRelay::listState(true, voice::microphone | voice::operatorMuted)) == "off", "muted by an operator: off");
    VoiceRelay listed(config);
    std::vector<VoicePeer> pair{peer(1, 0, 0), peer(2, 10, 0)};
    listed.selfState(1, voice::microphone);
    listed.selfState(2, voice::selfMuted);
    m.sequence = 1;
    listed.relay(now, pair[0], m, pair);
    check(std::string(VoiceRelay::listState(true, listed.flags(1, now))) == "talking" &&
              std::string(VoiceRelay::listState(true, listed.flags(2, now))) == "off",
          "the relay's own flags give talking for a speaker and off for a player with voice off");
    check(std::string(VoiceRelay::listState(true, listed.flags(1, now + 1000))) == "on", "talking ends: on");
}

// Radio channels and calls for scripts (server/voice_channels.hpp).
void voiceChannelsTest() {
    using Event = VoiceChannels::Event;
    using Joined = VoiceChannels::Joined;
    VoiceConfig config;
    config.enabled = true;
    std::map<Id, Id> sees{{101, 1}, {102, 1}, {103, 1}, {104, 1}, {105, 1}};
    // 1 speaks. 2 is a kilometre away in another instance, 3 stands beside 1, 4 beside 1 with an older client, 5 beside 1.
    std::vector<VoicePeer> peers;
    for (Id n = 1; n <= 5; ++n) {
        VoicePeer p{n, 1000 + n, 100 + n, true, true, Pose{n == 2 ? 1000.f : float(n), 0, 0, 0}, n == 2 ? "house" : ""};
        p.visible = &sees;
        peers.push_back(std::move(p));
    }
    Id now = 10000;
    std::uint32_t sequence = 0;
    const auto say = [&](VoiceRelay &relay, size_t who, std::uint8_t flags) {
        Message m{Kind::voice};
        m.session = peers[who].session;
        m.sequence = ++sequence;
        m.voiceFlags = flags;
        m.voiceFrames = {frame(60)};
        std::vector<Id> heard;
        for (const auto &o : relay.relay(now, peers[who], m, peers)) {
            heard.push_back(o.session);
            const bool radio = (o.message.voiceFlags & voiceRadio) != 0;
            check(!radio || (!o.message.voiceDistance && !o.message.voicePan), "a radio voice has no distance and no side");
            check(radio || o.message.voiceRange == 250, "a voice nearby has its range");
        }
        now += 20;
        return heard;
    };
    using Ids = std::vector<Id>;

    VoiceRelay relay(config);
    auto &ch = relay.channels();
    for (Id n : {1, 2, 3, 5}) ch.setClient(n);
    check(say(relay, 0, 0) == Ids{3, 4, 5}, "without a script: people nearby, as always");
    check(say(relay, 0, voiceRadio).empty() && relay.counters().droppedRadio == 1, "the radio key without a channel reaches nobody, not even nearby");
    check(ch.take().empty(), "and nothing is told to scripts");
    check(say(relay, 3, voiceRadio) == Ids{1, 3, 5}, "an older client has no radio key: the bit means nothing from it");

    check(ch.join("jobs", 1, "police", 4) == Joined::noClient, "an older client is in no channel");
    check(ch.join("jobs", 1, "police", 1) == Joined::yes && ch.join("jobs", 1, "police", 2) == Joined::yes, "two members");
    check(ch.join("jobs", 1, "police", 1) == Joined::yes && ch.of("jobs", 1).first.size() == 1, "joining twice is one membership");
    check(say(relay, 0, voiceRadio) == Ids{2}, "the member far away in another instance hears it, the players beside the speaker do not");
    check(say(relay, 0, 0) == Ids{3, 4, 5}, "the voice key stays for the people nearby alone");
    check(say(relay, 2, voiceRadio).empty(), "somebody outside cannot speak into it by saying so");
    auto events = ch.take();
    check(events.size() == 1 && events[0].kind == Event::Kind::talkStart && events[0].session == 1 && events[0].resource == "jobs" &&
              events[0].channel == "police", "talking is told once");
    now += 1000;
    relay.tick(now, peers);
    events = ch.take();
    check(events.size() == 1 && events[0].kind == Event::Kind::talkStop && events[0].session == 1, "and its end");

    // Mute, backlog, the world: the same for the radio.
    relay.mute(1, true);
    check(say(relay, 0, voiceRadio).empty() && ch.take().empty(), "muted by an operator: silent on the radio too, and not talking");
    relay.mute(1, false);
    peers[1].queuedRecords = 1000;
    check(say(relay, 0, voiceRadio).empty() && relay.counters().droppedBacklog == 1, "a member whose connection is behind is skipped");
    peers[1].queuedRecords = 0;
    peers[1].inWorld = false;
    check(say(relay, 0, voiceRadio).empty(), "a member without a character hears nothing");
    peers[1].inWorld = true;

    // The same name of another resource is another channel.
    check(ch.join("gang", 1, "police", 3) == Joined::yes && say(relay, 0, voiceRadio) == Ids{2} && say(relay, 2, voiceRadio).empty(),
          "channels belong to the resource that made them");
    check(!ch.leave("gang", "police", 1) && !ch.talkTo("gang", "police", 1), "and another resource can neither end nor use a membership");
    ch.leaveAll(3);

    // Several channels: which one the key speaks into.
    check(ch.join("jobs", 1, "dispatch", 1) == Joined::yes && ch.join("jobs", 1, "dispatch", 5) == Joined::yes, "a second channel");
    check(say(relay, 0, voiceRadio) == Ids{2} && say(relay, 4, voiceRadio) == Ids{1}, "the key keeps the first; 1 hears both");
    check(ch.talkTo("jobs", "dispatch", 1) && say(relay, 0, voiceRadio) == Ids{5}, "until the script says another");
    check(!ch.talkTo("jobs", "nowhere", 1), "not one the player is not in");
    check(ch.talkTo("gang", "", 1) && ch.hasRadio(1), "another resource's word about none leaves it");
    check(ch.talkTo("jobs", "", 1) && !ch.hasRadio(1) && say(relay, 0, voiceRadio).empty() && ch.hasRadio(5), "none: the key does nothing");
    ch.talkTo("jobs", "dispatch", 1);
    ch.leave("jobs", "dispatch", 1);
    check(!ch.hasRadio(1) && say(relay, 0, voiceRadio).empty(), "leaving the channel does not move the key into another by itself");
    ch.talkTo("jobs", "police", 1);

    // The player's own flags say whether the key does something; nobody else learns it.
    {
        VoiceRelay states(config);
        for (Id n : {1, 2}) states.channels().setClient(n);
        (void)states.channels().join("jobs", 1, "police", 1);
        int own = 0, others = 0;
        for (const auto &o : states.tick(now, peers))
            if (o.message.voiceFlags & voice::radio) ++(o.message.player == 1000 + o.session ? own : others);
        check(own == 1 && !others, "the radio flag goes to the member alone");
        states.channels().leaveAll(1);
        const auto after = states.tick(now, peers);
        check(after.size() == 1 && after[0].session == 1 && !(after[0].message.voiceFlags & voice::radio), "and is taken back");
    }

    // A call: the voice key also reaches the other one, once, until one leaves.
    check(ch.call("phone", 1, 3, 2) && !ch.call("phone", 1, 3, 5) && !ch.call("phone", 1, 5, 5) && !ch.call("phone", 1, 5, 4),
          "one call per player, between two players, with games that can");
    check(say(relay, 2, 0) == Ids{1, 2, 4, 5} && say(relay, 1, 0) == Ids{3}, "each hears the other, and people nearby hear them as before");
    check(say(relay, 1, voiceRadio) == Ids{1}, "the radio key stays the channel's during a call");
    check(!ch.hangUp("jobs", 3), "another resource does not end it");
    ch.take();
    ch.forget(2);
    events = ch.take();
    check(events.size() == 2 && events[1].kind == Event::Kind::talkStop && events[0].kind == Event::Kind::callEnded && events[0].resource == "phone" && !events[0].hungUp &&
              events[0].session + events[0].other == 5 && !ch.partner(3), "it ends when one leaves");
    check(say(relay, 0, voiceRadio).empty() && say(relay, 2, 0) == Ids{1, 4, 5}, "who left is out of every channel");
    ch.setClient(2);
    ch.take();
    check(ch.call("phone", 1, 3, 2) && ch.hangUp("phone", 2) && ch.take().at(0).hungUp && !ch.partner(3), "a script ends one");

    // A channel only for one instance.
    check(ch.join("jobs", 1, "room", 5, std::string()) == Joined::yes && ch.join("jobs", 1, "room", 3) == Joined::yes, "joined for an instance");
    peers[4].instance = peers[2].instance = "house";
    relay.tick(now, peers);
    check(ch.of("jobs", 5).first == std::vector<std::string>{"dispatch"} && ch.of("jobs", 3).first.size() == 1,
          "in another instance: out of it, and only who joined that way");
    peers[4].instance = peers[2].instance = "";

    // Resources that stopped or started again.
    (void)ch.join("jobs", 1, "police", 2);
    ch.call("phone", 1, 1, 5);
    ch.take();
    ch.sweep([](const std::string &) { return 1u; });
    check(ch.channelCount() == 3 && ch.partner(1) == 5, "running: nothing changes");
    ch.sweep([](const std::string &r) { return r == "jobs" ? 1u : 0u; });
    check(ch.channelCount() == 3 && !ch.partner(1) && ch.take().size() == 1, "a stopped resource's call ends");
    check(ch.join("jobs", 2, "police", 3) == Joined::yes && ch.of("jobs", 1).first.empty(), "started again: its channel begins with nobody");
    ch.sweep([](const std::string &) { return 0u; });
    check(!ch.channelCount() && !ch.hasRadio(3), "stopped: no channel is left");

    // Limits: channels of a player, members, channels of a resource, talkers, and the server's budget.
    VoiceChannelLimits few;
    few.perPlayer = 2, few.members = 3, few.perResource = 2, few.talkers = 1, few.relaysPerSecond = 10, few.burst = 6;
    VoiceChannels small(few);
    for (Id n = 1; n <= 4; ++n) small.setClient(n);
    for (Id n = 1; n <= 3; ++n) check(small.join("r", 1, "a", n) == Joined::yes, "room for three");
    check(small.join("r", 1, "a", 4) == Joined::full && small.join("r", 1, "a", 3) == Joined::yes, "a full channel; a member of it is in already");
    check(small.join("r", 1, "b", 1) == Joined::yes && small.join("r", 1, "c", 1) == Joined::tooMany && small.join("r", 1, "c", 4) == Joined::tooManyChannels,
          "a player's and a resource's limit");
    check(small.radio(1000, 1, true) && !small.radio(1000, 2, true) && small.radio(1300, 1, true) && !small.radio(1500, 2, true),
          "one talker at a time here: the first keeps the channel");
    check(small.radio(1900, 2, true) && !small.radio(1900, 1, true), "until they are silent");
    // Each record costs two (the other members); the budget was full, six, before the last voice.
    check(small.radio(1900, 2, true) && small.radio(1900, 2, true) && !small.radio(1900, 2, true) && small.radio(2200, 2, true),
          "the server's budget for all channels together");
}

void voiceSettingsTest() {
    for (const bool enabled : {false, true}) {
        const auto silent = voice::devicePlan(false, false, enabled);
        check(!silent.playback && !silent.capture, "changing settings without voice or sounds opens no devices");
        const auto music = voice::devicePlan(false, true, enabled);
        check(music.playback && !music.capture, "streamed sounds alone never open the microphone");
        for (const bool sounds : {false, true}) {
            const auto talk = voice::devicePlan(true, sounds, enabled);
            check(talk.playback && talk.capture == enabled, "voice capture requires both negotiation and an enabled microphone");
        }
    }
    voice::Settings s;
    check(s.mode == voice::Mode::pushToTalk && s.pttKey == 0x4E, "push-to-talk on N by default");
    s.mode = voice::Mode::open;
    s.pttKey = 0x56;
    s.pttPad = 0x0300;  // both shoulder buttons
    s.inputVolume = 150;
    s.outputVolume = 80;
    s.openThresholdDb = -35;
    s.radioKey = 0x42;
    const char id[] = "{0.0.1.00000000}.{6c2c3e48-0000-4c4e-9a2f-000000000001}";
    std::memcpy(s.inputDevice, id, sizeof id);
    const auto back = voice::parse(voice::serialize(s));
    check(back == s, "the settings file round-trips");
    s.radioKey = voice::noRadioKey;
    check(voice::parse(voice::serialize(s)) == s && voice::serialize(s).find("radio_key=0\n") != std::string::npos, "no radio key");
    check(voice::parse("mode=open\n").radioKey == voice::defaultRadioKey && voice::parse("radio_key=255\n").radioKey == voice::defaultRadioKey,
          "a file from before the radio key, and a bad one: the default");
    s.radioKey = 0x42;
    voice::Settings older = s;  // what an F8 menu from before it writes
    older.radioKey = 0;
    older = voice::keepExtras(older, s);
    check(older.radioKey == 0x42, "an older menu's change keeps the radio key");
    const auto hostile = voice::parse("mode=loud\nptt_key=999\ninput_volume=-5\noutput_volume=900\nopen_threshold_db=3\n"
                                      "input_device=bad\x01id\nunknown=1\n");
    check(hostile.mode == voice::Mode::pushToTalk && hostile.pttKey == 0x4E && hostile.inputVolume == 100 && hostile.outputVolume == 100 &&
              hostile.openThresholdDb == -40 && hostile.inputDevice[0] == 0,
          "bad values fall back to defaults");
    voice::Settings raw;
    std::memset(static_cast<void *>(&raw), 0xff, sizeof raw);  // a garbage record from another process
    const auto clean = voice::sanitize(raw);
    check(clean.mode == voice::Mode::pushToTalk && clean.inputVolume == 200 && clean.openThresholdDb == -10 && clean.inputDevice[0] == 0 &&
              clean.outputDevice[0] == 0 && clean.pttPad == voice::padButtons,
          "sanitize brings a garbage record into range");
    voice::Inbox box;
    std::uint64_t seen = 0;
    voice::Settings got;
    check(!box.take(seen, got), "nothing proposed");
    box.propose(s);
    check(box.take(seen, got) && got == s && !box.take(seen, got), "a proposal is taken once");
    static_assert(std::is_trivially_copyable_v<voice::SettingsRecord> && std::is_trivially_copyable_v<voice::StatusRecord>,
                  "records cross process boundaries by copy");
}

// Push to talk on the DualSense / DualSense Edge mic button (client/voice/ps_mic.hpp, voice.cfg ptt_ps_mic).
#ifdef _WIN32
// 0.2.43 review fix: a pad's OVERLAPPED and buffer are the kernel's while its read is pending. Before the fix the pads
// lived in a std::vector<Pad>: a new pad (or a removed one) moved the others, the pending read completed into the old
// memory and the moved copy never saw it end. A real overlapped read on a pipe stands in for the pad's HID read here.
void psMicPadLifetime() {
    using Reader = ps_mic::Reader;
    static unsigned serial = 0;
    wchar_t name[96];
    std::swprintf(name, 96, L"\\\\.\\pipe\\sixm-psmic-test-%lu-%u", GetCurrentProcessId(), ++serial);
    auto openPair = [&](HANDLE &reader, HANDLE &writer) {
        reader = CreateNamedPipeW(name, PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_BYTE | PIPE_WAIT,
                                  1, 0, 4096, 0, nullptr);
        check(reader != INVALID_HANDLE_VALUE, "test pipe created");
        writer = CreateFileW(name, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        check(writer != INVALID_HANDLE_VALUE, "test pipe opened");
    };
    Reader::Pads pads;
    HANDLE writer = INVALID_HANDLE_VALUE;
    {
        auto first = std::make_unique<Reader::Pad>();
        openPair(first->handle, writer);
        first->event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        first->buf.assign(16, 0);
        first->ov.hEvent = first->event;
        const BOOL done = ReadFile(first->handle, first->buf.data(), 16, nullptr, &first->ov);
        check(!done && GetLastError() == ERROR_IO_PENDING, "the read is in flight");
        first->pending = true;
        pads.push_back(std::move(first));
    }
    Reader::Pad *const watched = pads.front().get();
    const OVERLAPPED *const ov = &watched->ov;
    // Pads come and go while the read is in flight (a second pad plugged in, a dead one dropped).
    for (int i = 0; i < 40; ++i) pads.push_back(std::make_unique<Reader::Pad>());  // never opened: handle invalid
    pads.insert(pads.begin(), std::make_unique<Reader::Pad>());
    Reader::prune(pads);
    check(pads.size() == 1 && pads.front().get() == watched && &pads.front()->ov == ov, "the pad and its OVERLAPPED never moved");
    const char bytes[3] = {1, 2, 3};
    DWORD wrote = 0;
    check(WriteFile(writer, bytes, 3, &wrote, nullptr) && wrote == 3, "test bytes written");
    check(WaitForSingleObject(watched->event, 2000) == WAIT_OBJECT_0, "the read completes");
    DWORD got = 0;
    check(GetOverlappedResult(watched->handle, &watched->ov, &got, FALSE) && got == 3 && watched->buf[0] == 1 && watched->buf[2] == 3,
          "the read completed into the pad's own OVERLAPPED and buffer");
    watched->pending = false;
    // A pad with a read still in flight: closing (and destroying) it cancels the read and waits for it first.
    ResetEvent(watched->event);
    watched->ov = OVERLAPPED{};
    watched->ov.hEvent = watched->event;
    check(!ReadFile(watched->handle, watched->buf.data(), 16, nullptr, &watched->ov) && GetLastError() == ERROR_IO_PENDING, "a second read in flight");
    watched->pending = true;
    const auto start = GetTickCount64();
    pads.clear();  // the destructor cancels and waits; it must not hang
    check(GetTickCount64() - start < 2000, "a pending read is cancelled, not waited out");
    CloseHandle(writer);
}
#endif

void voicePsMicTest() {
    using ps_mic::Report;
    // USB: report 0x01, 64 bytes. Sticks centred, hat neutral (8), nothing pressed.
    std::array<std::uint8_t, 64> usb{};
    usb[0] = 0x01, usb[1] = usb[2] = usb[3] = usb[4] = 0x80, usb[8] = 0x08;
    check(ps_mic::parse(usb.data(), usb.size(), 64) == Report::released, "USB: nothing pressed");
    usb[10] = 0x04;
    check(ps_mic::parse(usb.data(), usb.size(), 64) == Report::held, "USB: the mic button");
    usb[10] = 0x01 | 0x02 | 0x10 | 0x20 | 0x40 | 0x80;  // PS, touchpad click, the Edge's Fn and back buttons
    usb[8] = 0xF0 | 0x08, usb[9] = 0xFF;                // every face button, shoulder, trigger, Create, Options, sticks
    usb[5] = usb[6] = 0xFF;                             // both triggers fully in
    check(ps_mic::parse(usb.data(), usb.size(), 64) == Report::released, "USB: every other button is ignored");
    usb[10] |= 0x04;
    check(ps_mic::parse(usb.data(), usb.size(), 64) == Report::held, "USB: the mic button among the others");
    check(ps_mic::parse(usb.data(), 10, 64) == Report::other, "USB: a short read changes nothing");

    // Bluetooth full report 0x31, 78 bytes: one header byte more, so the buttons sit one byte later.
    std::array<std::uint8_t, 78> bt{};
    bt[0] = 0x31, bt[1] = 0x10, bt[2] = bt[3] = bt[4] = bt[5] = 0x80, bt[9] = 0x08;
    check(ps_mic::parse(bt.data(), bt.size(), 78) == Report::released, "Bluetooth: nothing pressed");
    bt[11] = 0x04;
    check(ps_mic::parse(bt.data(), bt.size(), 78) == Report::held, "Bluetooth: the mic button");
    bt[11] = 0x01 | 0x02;
    bt[10] = 0x04;  // L2's bit of the byte before (where USB has the mic button): not the mic button here
    check(ps_mic::parse(bt.data(), bt.size(), 78) == Report::released, "Bluetooth: PS, touchpad and L2 are ignored");
    check(ps_mic::parse(bt.data(), 11, 78) == Report::other, "Bluetooth: a short read changes nothing");

    // Bluetooth simple report 0x01 (until something switches the pad to full reports), padded to 78 bytes: no mic bit,
    // whatever its bytes hold.
    std::array<std::uint8_t, 78> simple{};
    simple[0] = 0x01, simple[5] = 0x08, simple[7] = 0x04, simple[10] = 0x04, simple[11] = 0x04;
    check(ps_mic::parse(simple.data(), simple.size(), 78) == Report::simple, "Bluetooth simple report: no mic button");
    std::array<std::uint8_t, 78> other = bt;
    other[0] = 0x05;
    check(ps_mic::parse(other.data(), other.size(), 78) == Report::other && ps_mic::parse(nullptr, 64, 64) == Report::other &&
              ps_mic::parse(usb.data(), 0, 64) == Report::other,
          "other reports and empty reads change nothing");

    check(ps_mic::isDualSense(0x054C, 0x0CE6) && ps_mic::isDualSense(0x054C, 0x0DF2), "DualSense and DualSense Edge");
    check(!ps_mic::isDualSense(0x054C, 0x05C4) && !ps_mic::isDualSense(0x054C, 0x09CC) && !ps_mic::isDualSense(0x045E, 0x0CE6),
          "a DualShock 4 (its touchpad button is not wanted) and other vendors are never read");

    // The setting: off by default, round-trips through voice.cfg, bad values are off.
    voice::Settings s;
    check(!s.psMic() && (s.pttExtras & voice::pttExtrasKnown), "the PS mic button is off by default");
    s.setPsMic(true);
    s.pttPad = 0x0300;
    const auto text = voice::serialize(s);
    check(text.find("\nptt_ps_mic=1\n") != std::string::npos, "voice.cfg says ptt_ps_mic=1");
    const auto back = voice::parse(text);
    check(back == s && back.psMic() && back.pttPad == 0x0300, "ptt_ps_mic round-trips beside the key and the pad combination");
    s.setPsMic(false);
    check(!(back == s), "the mic button counts in a settings comparison");
    check(!voice::parse("ptt_key=78\nptt_pad=0\n").psMic(), "a voice.cfg from before 0.2.43 has it off");
    check(!voice::parse("ptt_ps_mic=2\n").psMic() && !voice::parse("ptt_ps_mic=yes\n").psMic() && voice::parse("ptt_ps_mic=1\r\n").psMic(),
          "only ptt_ps_mic=1 turns it on");
    check(voice::parse("ptt_ps_mic=1\nptt_ps_mic=0\n").psMic() == false, "the last line wins");

    // A record from an older F8 menu has the byte zeroed (it was reserved): the mic button stays as it is.
    voice::Settings inEffect;
    inEffect.setPsMic(true);
    voice::Settings oldMenu;
    oldMenu.pttExtras = 0;
    oldMenu.pttKey = 0x56;
    oldMenu = voice::sanitize(oldMenu);
    check(oldMenu.pttExtras == 0, "sanitize keeps an older writer's record as 'not known'");
    const auto merged = voice::keepExtras(oldMenu, inEffect);
    check(merged.psMic() && merged.pttKey == 0x56, "an older menu's change keeps the mic button on");
    voice::Settings newMenu = inEffect;
    newMenu.setPsMic(false);
    check(!voice::keepExtras(voice::sanitize(newMenu), inEffect).psMic(), "a menu that knows the bit turns it off");
    voice::Settings garbage;
    std::memset(static_cast<void *>(&garbage), 0xff, sizeof garbage);
    check(voice::sanitize(garbage).pttExtras == (voice::pttPsMic | voice::pttExtrasKnown), "sanitize keeps only the known bits");
    static_assert(sizeof(voice::Settings) == 12 + 2 * voice::deviceIdBytes, "the record layout is unchanged");
#ifdef _WIN32
    psMicPadLifetime();
#endif
}
