#include "adapters/mock/marker.hpp"
#include "adapters/larp/native_health.hpp"
#include "adapters/larp/flight_bike.hpp"
#include "client/replicas.hpp"
#include "client/render_clock.hpp"
#include "client/vehicle_replicas.hpp"
#include "server/vehicle_world.hpp"
#include "shared/player_tag.hpp"
#include "shared/host_profile.hpp"
#include "shared/release.hpp"
#include "shared/server_notice.hpp"
#include "client/failure_text.hpp"
#include "shared/content_rules.hpp"
#include "shared/mod_policy.hpp"
#include "shared/ui_profile.hpp"
#include "client/discord_presence.hpp"
#include "adapters/larp/open_places.hpp"
#include "shared/spawn_pose.hpp"
#include "shared/relocation.hpp"
#include "shared/self_sync.hpp"
#include "client/rtt.hpp"
#include "networking/tcp.hpp"
#include "server/world.hpp"
#include "server/marina_spawn.hpp"
#include "server/home_spawn.hpp"
#include "server/join_spawn.hpp"
#include "shared/world_clock.hpp"
#include "adapters/larp/remote_lease.hpp"
#include "shared/vehicle_look.hpp"
#include "server/vehicle_looks.hpp"
#include "adapters/larp/vehicle_look_apply.hpp"
#include "client/vehicle_selection.hpp"
#include "client/early_pump.hpp"
#include "client/link_deadline.hpp"
#include "adapters/larp/resume_plan.hpp"
#include "adapters/larp/visibility_watch.hpp"
#include "networking/endpoint.hpp"
#ifdef SIXM_TEST_LARP_CHANNEL
void nativeFrontendContractTest();
void nativePausePageTest();
void nativePhoneTest();
void livePauseTest();
void bodyShapeTest();
void pedPersonalityTest();
void homeDoorTest();
void modelLooksTest();
void carPartsTest();
#include "adapters/larp/spawn_offer.hpp"
#include "adapters/larp/vehicle_client.hpp"
#include "adapters/larp/traffic_roles.hpp"
#include "adapters/larp/lifecycle_counts.hpp"
#include "client/vehicle_tracks.hpp"
#include "adapters/larp/peer_models.hpp"
#include "adapters/larp/gameplay_observation.hpp"
#include "adapters/larp/appearance_observation.hpp"
#include "client/session_status.hpp"
#include "shared/presentation.hpp"
#include "shared/text_markup.hpp"
#endif
#include <atomic>
#include <cstring>
#include <filesystem>
#include <functional>
#include <unordered_set>
#include <algorithm>
#include <memory>
#include <thread>
#include <bit>
#include <iostream>
#include <limits>
#include <set>
using namespace sixm;
namespace {
void check(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}
// 0.2.43 test: the client's hello leaves before its slow start steps (client/early_pump.hpp). A server on a
// thread waits for the hello the client only queued and pumped (never receive()d), answers it, and the client then
// reads the answer in its loop: nothing lost. Plain TCP and, with TLS, a pinned handshake.
void earlyHelloOver(bool tls) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("sixm-early-hello-" + std::to_string(millis()));
    net::Options so;
    so.address = "127.0.0.1";
    if (tls) so.tlsDir = dir.string();
    auto server = net::makeEndpoint(so);
    const unsigned port = server->listen(0);
    net::Options co;
    co.address = "127.0.0.1";
    if (tls) co.tlsPin = server->fingerprint(), co.tls = true;
    auto client = net::makeEndpoint(co);
    std::atomic<bool> heard{false}, answered{false};
    std::atomic<Id> heardAt{0};
    std::thread side([&] {
        std::unique_ptr<net::Connection> c;
        const Id end = millis() + 10000;
        while (!c && millis() < end) { server->poll(); c = server->accept(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        while (c && !heard && millis() < end) {
            server->poll();
            for (auto &b : c->receive())
                if (b == Bytes(reinterpret_cast<const unsigned char *>("hello"), 5)) heard = true, heardAt = millis();
            c->flush();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (!c || !heard) return;
        c->enqueue(Bytes(reinterpret_cast<const unsigned char *>("welcome"), 7));
        while (!c->drained() && millis() < end) { c->flush(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        answered = c->drained();
        while (millis() < end && !c->ended()) { c->receive(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    });
    auto link = client->connect(port);
    client::EarlyPump early;
    check(early.pump(*client, *link, 3000, tls) == client::EarlyPump::Result::sent, "early hello: the connect's pump completes the handshake");
    check(!tls || link->secure(), "early hello: TLS is up before the slow steps");
    link->enqueue(Bytes(reinterpret_cast<const unsigned char *>("hello"), 5));
    check(early.pump(*client, *link, 3000, tls) == client::EarlyPump::Result::sent && link->drained(),
          "early hello: the queued hello is written within the budget");
    const Id sentAt = millis();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));  // a slow start step: the client does not touch the socket
    check(heard && heardAt <= sentAt + 300, "early hello: the server has the hello while the client is still busy");
    std::vector<Bytes> got;
    for (Id end = millis() + 5000; got.empty() && millis() < end; std::this_thread::sleep_for(std::chrono::milliseconds(1))) {
        client->poll();
        for (auto &b : link->receive()) got.push_back(b);
    }
    check(answered && got.size() == 1 && got[0] == Bytes(reinterpret_cast<const unsigned char *>("welcome"), 7),
          "early hello: the server's answer is read by the loop afterwards (nothing lost)");
    link.reset();
    side.join();
    std::error_code ec;
    fs::remove_all(dir, ec);
}
void earlyHello() {
    earlyHelloOver(false);
#ifdef SIXM_WITH_TLS
    earlyHelloOver(true);
    // A server whose pin is not the expected one: the failure is kept for the loop, not thrown at the start.
    net::Options so;
    so.address = "127.0.0.1";
    so.tlsDir = (std::filesystem::temp_directory_path() / ("sixm-early-pin-" + std::to_string(millis()))).string();
    auto server = net::makeEndpoint(so);
    const unsigned port = server->listen(0);
    net::Options co;
    co.address = "127.0.0.1";
    co.tls = true;
    co.tlsPin = "sha256/AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=";
    auto client = net::makeEndpoint(co);
    std::atomic<bool> stop{false};
    std::thread side([&] {
        std::unique_ptr<net::Connection> c;
        while (!stop) {
            if (!c) c = server->accept();
            if (c) try { c->receive(); c->flush(); } catch (...) { c.reset(); }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    auto link = client->connect(port);
    client::EarlyPump early;
    const auto r = early.pump(*client, *link, 3000, true);
    stop = true;
    side.join();
    bool raised = false;
    try { early.rethrow(); } catch (const std::exception &) { raised = true; }
    check((r == client::EarlyPump::Result::failed && raised) || r == client::EarlyPump::Result::ended,
          "early hello: a pin mismatch is kept and raised later, never sent anything");
    std::error_code ec;
    std::filesystem::remove_all(so.tlsDir, ec);
#endif
}
// Owner's live test (invisible traffic drivers): nothing the game module shows stays hidden (adapters/larp/visibility_watch.hpp).
void visibilityWatch() {
    using W = larp::VisibilityWatch;
    W w;
    auto v = w.observe(1, true, false, 0, 1000);
    check(v.unhide && v.log && v.why == W::Why::notIntended, "a driver hidden though never meant hidden: shown at once, logged");
    v = w.observe(1, true, false, 0, 1200);
    check(!v.unhide, "not put back again before retryMs");
    v = w.observe(1, true, false, 0, 1500);
    check(v.unhide && !v.log && v.hiddenMs == 500, "still hidden: put back again, logged once per episode");
    v = w.observe(1, false, false, 0, 2000);
    check(!v.unhide && w.observe(1, true, false, 0, 2500).log, "visible again ends the episode; the next one is logged again");
    W siblings;
    siblings.observe({2, 4}, true, true, 5000, 1000);
    for (W::Key k : {W::Key{3, 4}, W::Key{2, 4 + (1ULL << 63)}, W::Key{4, 7}}) {
        check(siblings.due(k, 1000) && siblings.observe(k, true, false, 0, 1000).unhide,
              "a different hidden body is checked even during its neighbour's outfit hold");
    }
    check(siblings.size() == 4 && !siblings.due({2, 4}, 1001), "distinct full handles retain independent deadlines");
    W car;
    check(!car.observe(2, true, true, 5000, 0).unhide && !car.observe(2, true, true, 5000, 5000).unhide,
          "a car meant hidden while it waits for its paint: left alone up to its limit");
    v = car.observe(2, true, true, 5000, 5002);
    check(v.unhide && v.why == W::Why::tooLong && v.log, "past its limit: hidden too long, shown");
    check(!car.observe(3, false, true, 5000, 0).unhide && !car.observe(3, true, true, 5000, 4000).unhide &&
              car.observe(3, true, true, 5000, 9000).unhide,
          "the limit counts from when it was first meant hidden");
    W hold;
    check(!hold.observe(4, true, true, 0, 0).unhide && !hold.observe(4, true, true, 0, 60000).unhide, "no limit given: a meant hide is left");
    check(hold.observe(4, true, false, 0, 60001).unhide, "the hold released but the ped still hidden: shown");
    check(w.due(9, 0) && !w.due(1, 2600) && w.due(1, 2500 + W::readEveryMs), "read every readEveryMs");
    w.forget(2500 + W::forgetMs + 1);
    check(w.size() == 0, "entities not read for forgetMs are forgotten");
}
// test: a slow client start (adapter, voice, CEF at 6 fps) never counts against the server (client/link_deadline.hpp).
void linkDeadline() {
    using D = client::LinkDeadline;
    D d(1000);
    check(D::joinMs >= 60000 && D::liveMs >= 30000, "at least 60 s per join step and 30 s of silence once joined (the server allows 60 s)");
    check(!d.passed(1000 + 14000), "15 s of the client's own start: not timed out (it was at 5 s)");
    d.restart(16000, false);
    check(!d.passed(16000 + D::joinMs - 1) && d.passed(16000 + D::joinMs), "the join's wait starts at the loop");
    d.heard(20000, false);
    check(!d.passed(20000 + D::joinMs - 1), "joining: every server record (welcome, baseline) moves it");
    d.heard(21000, true);
    check(d.at() == 21000 + D::liveMs, "joined: as before, liveMs after a record that keeps the session alive");
    d.heard(22000, true, false);
    check(d.at() == 21000 + D::liveMs && !d.passed(26000) && d.passed(21000 + D::liveMs),
          "a record that does not count leaves it; a 5 s blip is survived, long silence still ends a joined session");
    D quiet(0);
    check(quiet.passed(D::joinMs), "a server that never answers still ends the join");
    // r3 review fix 5: joined and silent for problemMs: shown as a connection problem; the session still ends at liveMs.
    D t(1000);
    t.heard(2000, false);
    check(!t.troubled(2000 + D::problemMs + 1000) && t.silentMs(9000) == 0, "r3: joining: never a connection problem (the join card shows)");
    t.heard(10000, true);
    check(!t.troubled(10000 + D::problemMs - 1) && t.troubled(10000 + D::problemMs) && t.silentMs(10000 + D::problemMs) == D::problemMs,
          "r3: joined, 5 s of silence: a connection problem");
    t.heard(16000, true, false);
    check(t.troubled(16000), "r3: a record that does not keep the session alive does not end the problem");
    t.heard(17000, true);
    check(!t.troubled(17000) && !t.troubled(17000 + D::problemMs - 1), "r3: heard again: the problem is over");
    check(t.troubled(17000 + D::liveMs - 1) && !t.troubled(17000 + D::liveMs) && t.passed(17000 + D::liveMs),
          "r3: shown up to the drop; the drop itself still at liveMs");
    t.restart(30000, true);
    check(!t.troubled(30000 + D::problemMs - 1), "r3: the client's own pause (the loop restarting) is not the server's silence");
}
// Owner's live test (F8 Edit Appearance, another person: back at the marina): a refused resume never sends the player to the
// spawn target first (adapters/larp/resume_plan.hpp).
void resumePlanTest() {
    using R = larp::ResumePlan;
    R r;
    r.suspended(Pose{10, 20, 90, 3});
    for (unsigned i = 1; i < R::resumeTries; ++i) check(r.declined() == R::Next::resume && r.resuming(), "a refused resume is asked again");
    check(r.declined() == R::Next::anchor && r.anchoring() && !r.resuming() && r.anchor()->x == 10, "then back where the server had the player");
    check(r.declined() == R::Next::anchor, "the anchor is tried again");
    check(r.declined() == R::Next::spawn && !r.anchoring() && !r.anchor(), "only then the spawn target, as before");
    R n;
    n.suspended(std::nullopt);
    for (unsigned i = 1; i < R::resumeTries; ++i) (void)n.declined();
    check(n.declined() == R::Next::spawn, "no anchor known: the spawn target after the resume tries");
    R o;
    o.suspended(Pose{1, 2, 3, 4});
    for (unsigned i = 0; i < R::resumeTries; ++i) (void)o.declined();
    check(o.anchoring(), "anchoring");
    o.newOffer();
    check(!o.anchoring() && !o.anchor() && o.resuming(), "a new spawn offer (the server's decision) ends the plan");
    R a;
    a.suspended(Pose{1, 2, 3, 4});
    for (unsigned i = 0; i < R::resumeTries; ++i) (void)a.declined();
    a.admitted();
    check(!a.anchoring(), "admitted at the anchor: the plan is over");
    a.suspended(Pose{5, 6, 7, 8});
    check(a.resuming() && a.resumeDeclines() == 0 && a.anchor()->x == 5, "the next suspension starts afresh");
}
#ifdef SIXM_TEST_LARP_CHANNEL
void peerAppearance() {
    larp::PeerModels selections;
    using Policy = larp::PeerModelPolicy;
    auto shown = [&](Policy policy) { return selections.presentationModel(13,4,policy); };
    check(shown(Policy::allowFallback) == Id{} && !shown(Policy::requireDocument) && !shown(Policy::requireObservation),
          "only a legacy presentation may use its fallback before the document arrives");
    const std::string source=R"({"t":"event","name":"peer.appearance","script":false,"data":{"catalogue":"8a5a65a38008785d","session":"1","entity":"13","generation":"4","selection":1,"revision":3,"parts":1,"part":1,"appearance":{"schema":2,"model":"lucia","parameters":{},"items":{},"hidden":[]}}})";
    auto change=[&](std::string from,std::string to){auto text=source; text.replace(text.find(from),from.size(),to); return text;};
    check(selections.receive(source) && selections.get(13,4)==0x6B13B6B43F959856ull,"accept a checked base-model document");
    check(shown(Policy::requireDocument) == larp::modelKey("lucia") && !shown(Policy::requireObservation),
          "an exact-mirroring client waits for the source observation even when the saved model is known");
    check(!selections.receive(source) && !selections.receive(change("revision\":3","revision\":2")),"ignore repeated and stale revisions");
    auto next=change("selection\":1","selection\":2");
    next.replace(next.find("revision\":3"),11,"revision\":1");
    check(selections.receive(next) && !selections.receive(source),"character switch accepts a new revision sequence");
    selections.forget(13,4);
    check(!selections.receive(change("part\":1","part\":2")) && !selections.receive(change("8a5a65a3","00000000")),"reject invalid part numbers and unknown catalogue");
    check(!selections.receive(change("items\":{}","items\":7")) && !selections.receive(change("lucia","unknown")),"reject malformed clothes and unknown models");
    check(!selections.known(13,5),"a new visibility generation waits for its own document");
    check(selections.receive(change("schema\":2","schema\":1")) && selections.known(13,4) && !selections.get(13,4),"legacy identity explicitly releases the fallback model");
    check(shown(Policy::allowFallback) == Id{} && !shown(Policy::requireDocument) && !shown(Policy::requireObservation),
          "a legacy appearance without a model cannot present a substitute body under a strict policy");
    selections.forget(13,4);
    check(selections.receive(change("lucia","ambient_activewear")) && selections.get(13,4)==0x0323EA959DAF6D5Cull,"retirement clears the old selection");
    const auto reported=change("\"parts\":1","\"runtime_revision\":1,\"runtime_model\":\"lucia\",\"parts\":1");
    auto invalid=reported;
    invalid.replace(invalid.find("\"items\":{}"),10,"\"items\":true");
    check(!selections.receive(invalid),"observed base models cannot bypass document validation");
    check(selections.receive(reported) && selections.get(13,4)==0x6B13B6B43F959856ull,"observed model overrides the saved look for this activation");
    check(shown(Policy::requireObservation) == larp::modelKey("lucia"), "mirrored presentation uses the observed model");
    for (auto field : {std::pair{"\"hidden\":[]","\"hidden\":[\"jacket\"]"},
                       std::pair{"\"items\":{}","\"items\":{\"hat\":false}"},
                       std::pair{"\"parameters\":{}","\"parameters\":{\"hair.color\":2}"},
                       std::pair{"\"model\":\"lucia\"","\"model\":\"lucia\",\"preset\":\"casual\""},
                       std::pair{"\"parts\":1,\"part\":1","\"parts\":3,\"part\":2"}}) {
        auto copy=selections;
        auto rich=reported;
        rich.replace(rich.find(field.first),std::string_view(field.first).size(),field.second);
        rich.replace(rich.find("\"revision\":3"),12,"\"revision\":4");
        check(copy.receive(rich) && copy.presentationModel(13,4,Policy::requireObservation)==larp::modelKey("lucia") &&
              copy.presentationModel(13,4,Policy::allowFallback)==larp::modelKey("lucia") && !copy.receive(reported),
              "extra outfit details preserve the observed body and consume the new revision");
        auto switched=rich;
        switched.replace(switched.find("\"selection\":1"),13,"\"selection\":2");
        switched.erase(switched.find("\"runtime_revision\""),std::string("\"runtime_revision\":1,\"runtime_model\":\"lucia\",").size());
        auto changing=copy;
        check(changing.receive(switched) && !changing.presentationModel(13,4,Policy::allowFallback),
              "a new character cannot inherit the previous character's observed base");
        auto simpler=reported;
        simpler.replace(simpler.find("\"revision\":3"),12,"\"revision\":5");
        check(copy.receive(simpler) && copy.presentationModel(13,4,Policy::requireObservation)==larp::modelKey("lucia"),
              "a later renderable revision may restore the replica");
    }
    check(!selections.receive(source) && !selections.receive(reported),"late documents cannot erase newer observation");
    check(selections.receive(change("\"parts\":1","\"runtime_revision\":2,\"runtime_model\":\"unavailable\",\"parts\":1")) &&
          selections.get(13,4)==larp::RemotePlacement::awaitingModel,"unqualified model suspends remote presentation");
    check(!shown(Policy::allowFallback) && !shown(Policy::requireObservation), "explicit unavailable withdraws the owned body from membership");
    check(selections.receive(change("\"parts\":1","\"runtime_revision\":3,\"runtime_model\":\"ambient_activewear\",\"parts\":1")) &&
          shown(Policy::requireObservation) == larp::modelKey("ambient_activewear"), "a qualified replacement can return under the same generation");
    check(selections.receive(next) && !shown(Policy::requireObservation),
          "switching character withdraws the prior appearance until the new selection has been observed");
    {
        // 0.2.43 two-client test: a death, a respawn and a ragdoll reported the body
        // "unavailable", then a new selection without an observation, for 20-31 s; the replica was released and the
        // player vanished next to the viewer. The last drawn body is held through such a gap (PeerModels::holdMs).
        larp::PeerModels held;
        auto at = [&](Policy policy, Id now) { return held.presentationModel(13, 4, policy, now); };
        auto observed = [&](int selection, int runtimeRevision, const char *model) {
            auto text = source;
            text.replace(text.find("\"selection\":1"), 13, "\"selection\":" + std::to_string(selection));
            text.replace(text.find("\"parts\":1"), 9, "\"runtime_revision\":" + std::to_string(runtimeRevision) +
                                                      ",\"runtime_model\":\"" + model + "\",\"parts\":1");
            return text;
        };
        check(held.receive(observed(2, 4, "lucia"), 1000) && at(Policy::requireObservation, 1000) == larp::modelKey("lucia"),
              "hold: observed body shown");
        check(held.receive(observed(2, 5, "unavailable"), 2000) && at(Policy::requireObservation, 2100) == larp::modelKey("lucia") &&
                  at(Policy::allowFallback, 2100) == larp::modelKey("lucia"),
              "hold: a death reported unavailable keeps the body drawn (no release)");
        auto respawn = change("selection\":1", "selection\":3");
        respawn.replace(respawn.find("\"parameters\":{}"), 15, "\"parameters\":{\"hair.color\":2}");
        check(held.receive(respawn, 4000) && at(Policy::requireObservation, 30000) == larp::modelKey("lucia"),
              "hold: the respawn's new selection, not observed yet, keeps it too (from the first gap: 28 s)");
        check(!at(Policy::requireObservation, 2000 + larp::PeerModels::holdMs + 1) && !at(Policy::requireObservation, 0),
              "hold: no longer than holdMs (a character switched to a body nobody can draw is withdrawn)");
        check(held.receive(observed(3, 1, "lucia"), 31000) && at(Policy::requireObservation, 31000) == larp::modelKey("lucia") &&
                  at(Policy::requireObservation, 31000 + larp::PeerModels::holdMs * 2) == larp::modelKey("lucia"),
              "hold: observed again: shown as before, the hold ends");
        check(held.receive(observed(3, 2, "unavailable"), 40000) && held.receive(observed(3, 3, "ambient_activewear"), 41000) &&
                  at(Policy::requireObservation, 41000) == larp::modelKey("ambient_activewear"),
              "hold: a different body observed after a gap replaces the held one");
        held.forget(13, 4);
        check(!at(Policy::requireObservation, 41000), "hold: out of scope, nothing held");
    }
    // SixM Online character creator: the game's own people are base models of the catalogue that lists them (its own
    // etag); a player observed as one of them is drawn as that person.
    const auto *person = larp::creatorFaceById("a_m_y_aa_streetwear_casual_mixed_mid_00");
    check(person && larp::modelName(person->key) == person->id && larp::modelKey(person->id) == person->key &&
          larp::modelName(0x6B13B6B43F959856ull) == "lucia" && larp::modelName(0x1234ull) == "unavailable",
          "creator people have names and keys like the base models");
    check(larp::knownModelCatalogue(larp::creatorAppearanceEtag) && larp::knownModelCatalogue("8a5a65a38008785d") &&
          !larp::knownModelCatalogue("0000000000000000"), "both catalogues are accepted");
    check(larp::knownModelCatalogue("ecaccfbad0c8c812") && larp::knownModelCatalogue("9d40d88f7d11326f"),
          "the creator catalogues of 0.2.39-0.2.41.x servers are accepted (a 0.2.42 client on an older server)");
    larp::PeerModels creator;
    auto creatorDoc = change("8a5a65a38008785d", larp::creatorAppearanceEtag);
    creatorDoc.replace(creatorDoc.find("\"parts\":1"), 9, std::string("\"runtime_revision\":1,\"runtime_model\":\"") + person->id + "\",\"parts\":1");
    check(creator.receive(creatorDoc) && creator.presentationModel(13, 4, Policy::requireObservation) == person->key,
          "an observed creator person is the replica's model");
    auto unknown = creatorDoc;
    unknown.replace(unknown.find(person->id), std::strlen(person->id), "a_m_y_not_a_person_00");
    unknown.replace(unknown.find("\"revision\":3"), 12, "\"revision\":4");
    check(!creator.receive(unknown) && creator.presentationModel(13, 4, Policy::requireObservation) == person->key,
          "a model outside the catalogues is refused and the last person stays");
}
void vehicleInterpolation() {
    peerAppearance();
    VehicleTracks tracks;
    auto sample=[&](int gen, int x, int heading, Id now){
        auto wire=std::string(R"({"t":"event","name":"vehicle.state","script":false,"data":{"vehicle_id":"car","generation":")")
            +std::to_string(gen)+R"(","world":"main","y":0,"z":1,"stream_interval_ms":250,"x":)"
            +std::to_string(x)+",\"heading\":"+std::to_string(heading)+"}}";
        tracks.apply(wire,now);
    };
    sample(1,0,175,1000); sample(1,10,-175,1250);
    sample(1,10,-175,1300);
    const auto middle=tracks.visible().at("car").at(1375);
    check(middle.x==5 && std::abs(middle.heading)==180,"vehicle blends across north without restarting on seat-only updates");
    sample(2,20,0,1500); sample(1,99,15,1510);
    check(tracks.visible().at("car").at(1520).x==20,"new spawn never interpolates from the retired generation");
    sample(2,20,400,1600);
    check(tracks.visible().at("car").to.heading==40.f,"a heading past a full circle is taken, as (-180, 180] (it dropped the update)");
    sample(2,20,270,1700);
    check(tracks.visible().at("car").to.heading==-90.f,"270 is -90");
    tracks.apply(R"({"t":"event","name":"vehicle.removed","script":true,"data":{"vehicle_id":"car"}})",1550);
    check(tracks.visible().size()==1,"script cannot retire a server vehicle");
    tracks.apply(R"({"t":"event","name":"vehicle.removed","script":false,"data":{"vehicle_id":"car"}})",1600);
    check(tracks.visible().empty(),"scope exit clears the vehicle track");
}
void sharedSpawnChecks() {
    using namespace sixm::larp;
    PlacementConfig rotated{17,1,1, 200,-50,20, 10,20,30, 2,90};
    Pose requested{198,-48,179,21};
    auto native=rotated.native(requested);
    auto roundtrip=rotated.server(native.x,native.y,native.z,-native.radians*180/std::numbers::pi);
    check(matchesSpawn(roundtrip,requested),"inverse position, elevation and heading on rotated scaled frame");
    const Pose entrance{100, 200, 179, 10};
    const Pose settled{100, 200, -179, 10.6f};
    check(matchesOfferedSpawn(settled, entrance, true) && !matchesOfferedSpawn(settled, entrance, false),
          "a streamed-in apartment uses the offered home placement rules; a shared landmark remains precise");
    check(!matchesOfferedSpawn({100, 200, 179, 13}, entrance, true),
          "a different floor cannot acknowledge the home spawn");
    check(matchesSpawn({0,0,-179.5f,0},{0,0,180,0}) && !matchesSpawn({0,0,0,0},{0,0,0,1}),"spawn checks include elevation and wrapped heading");
    Motion stopped{};
    convergeStationary(stopped,{0,0,90,0},{-1,0,90,0});
    check(stopped.dx>0 && stopped.dx<=0.15f && !stopped.dy,"bounded stationary position correction");
    stopped={}; convergeStationary(stopped,{0.02f,0,0,0},{});
    check(stopped.dx==0,"stationary readback noise leaves remote idle");
    SpawnPlacement spawn{2,3,7,100,1,8,{10,20,30,0}};
    ObservationRecord read{1,123,1,8,7,9,100,10,20,30,0};
    check(spawn.current(read,101) && spawn.withinLoadedArea(read),"current spawn scope");
    OncePerSession arrival;
    check(!arrival.first(0) && arrival.first(2) && !arrival.first(2) && arrival.first(3), "the story action ends once for each session");
    SpawnReceipt declined{2,3,7,9,1,8,false,false,0,spawn.timestamp};
    check(declined.matches(spawn), "duplicate polls see the same placement receipt");
    auto retry = spawn;
    ++retry.timestamp;
    check(!declined.matches(retry), "a fresh placement retry cannot consume its predecessor's refusal");
    check(!spawn.replyExpired(5100) && spawn.replyExpired(5101), "local placement deadline");
    spawn.farPlacement = 1;
    {
        FarSpawnWatch watch;
        auto distant = read;
        distant.x = -2352; distant.y = -5522;
        check(!watch.stalled(spawn, distant, 100, 1), "first distant sample waits");
        distant.captureMs = 4100;
        check(!watch.stalled(spawn, distant, 4100, 1), "duplicate sequence cannot accelerate a retry");
        ++distant.sequence;
        check(!watch.stalled(spawn, distant, 4100, 1), "capture gap restarts the watch");
        for (unsigned ms = 4600; ms < 8100; ms += 500) {
            distant.captureMs = ms;
            ++distant.sequence;
            check(!watch.stalled(spawn, distant, ms, 1), "short misses wait");
        }
        distant.captureMs = 8100;
        ++distant.sequence;
        check(watch.stalled(spawn, distant, 8100, 1), "fresh sustained miss can retry before 35 seconds");
        check(!watch.stalled(spawn, distant, 8100, 2), "last attempt keeps full deadline");
        check(!watch.stalled(spawn, distant, 8800, 0), "stale sample cannot accelerate a retry");
        distant.captureMs = 8900;
        check(!watch.stalled(spawn, distant, 8900, 0), "new window after stale sample");
        read.captureMs = 9000; read.sequence = distant.sequence + 1;
        check(!watch.stalled(spawn, read, 9000, 0), "near destination never accelerates a retry");
        read.sequence = 9;
    }
    read.captureMs=3000;
    check(declined.canFinish(spawn,read,3300) && !declined.canFinish(retry,read,3300) &&
          !declined.canFinish(spawn,read,3601), "deferred movement needs the same request and a fresh character observation");
    const auto pid=GetCurrentProcessId();
    HANDLE permit=CreateEventW(nullptr,TRUE,TRUE,spawn.permitName(pid).c_str());
    check(permit && spawn.armed(pid) && !retry.armed(pid), "only the armed spawn attempt can move the character");
    ResetEvent(permit);
    check(!spawn.armed(pid), "withdrawing a pending placement blocks its late completion");
    CloseHandle(permit);
    read.captureMs=100;
    check(!spawn.replyExpired(35100) && spawn.replyExpired(35101) && spawn.replyExpired(99),
          "pending streaming receipts have a fixed deadline");
    check(spawn.farPlacement ? (!spawn.farExpired(180100) && spawn.farExpired(180101) && spawn.farExpired(99))
                             : (spawn.replyWindow() == 5000u),
          "a far placement the game keeps answering for ends after farLimitMs in all");
    ++read.character;
    check(!spawn.current(read,101),"stale character rejected"); --read.character;
    read.z+=0.3;
    check(!spawn.withinLoadedArea(read) && !spawn.current(read,1700),"cross-floor and expired placement blocked");
    const auto event=R"({"t":"event","name":"session.spawn_target","script":false,"data":{"selection":"1","frame":"17","epoch":"3","x":1,"y":2,"z":3,"heading":90}})";
    const auto grant=R"({"t":"event","name":"session.spawned","script":false,"data":{"selection":"1","entity":"2","movement_grant":"4"}})";
    check(readSpawnGrant(grant,2,1)==4 && !readSpawnGrant(grant,5,1) && !readSpawnGrant(grant,2,6),"only current owner's selection may rotate its input grant");
    check(readSpawnOffer(event,17,3).has_value() && !readSpawnOffer(event,17,4),"spawn offer must match current welcome");
    auto old=*readSpawnOffer(event,17,3), next=old;
    next.placeAnywhere=true;
    check(next.replaces(old),"a legacy offer can change placement mode without moving its target");
    next.serial=old.serial=4;
    next.target.x+=2;
    check(!next.replaces(old),"conflicting coordinates cannot reuse a marina reservation serial");
    ++next.serial;
    check(next.replaces(old) && !old.replaces(next),"only the new reservation can retarget a pending placement");
    // Test 2026-12-18: a home with heading 270 dropped the whole offer (stuck at "joining").
    auto withHeading=[](const std::string &heading) {
        return R"({"t":"event","name":"session.spawn_target","script":false,"data":{"selection":"1","frame":"17","epoch":"3","x":1,"y":2,"z":3,"heading":)" +
               heading + "}}";
    };
    auto headingOf=[&](const std::string &h) { auto o=readSpawnOffer(withHeading(h),17,3); return o ? o->target.heading : 999.f; };
    check(headingOf("270")==-90.f && headingOf("-270")==90.f && headingOf("360")==0.f && headingOf("540")==180.f &&
              headingOf("-180")==180.f && headingOf("180")==180.f && headingOf("90")==90.f && headingOf("-90.5")==-90.5f &&
              headingOf("7290")==90.f,
          "any finite heading is accepted, as (-180, 180]");
    std::string why;
    check(!readSpawnOffer(withHeading("\"north\""),17,3,&why) && why=="no finite heading", "a heading that is not a number is refused, with the reason");
    check(!readSpawnOffer(withHeading("1e999"),17,3,&why) && !why.empty(), "an infinite heading (or bad JSON) is refused, with a reason");
    check(!readSpawnOffer(event,17,4,&why) && why=="for another welcome (frame or epoch)", "another welcome's offer: refused, with the reason");
    check(!readSpawnOffer(R"({"t":"event","name":"session.spawn_target","script":false,"data":{"selection":"1","frame":"17","epoch":"3","x":1,"y":2e7,"z":3,"heading":0}})",17,3,&why) &&
              why=="a position missing, not finite or beyond 1e6",
          "a position out of range: refused, with the reason");
    check(!readSpawnOffer(grant,17,3,&why) && why.empty(), "another notice is not a refusal (nothing logged)");
    check(readSpawnOffer(event,17,3,&why) && why.empty(), "an accepted offer has no reason");
    check(normalizeHeading(std::nan("")) == 0.f && normalizeHeading(-179.f) == -179.f, "normalizeHeading: not finite is 0, in range unchanged");
}
void trialVehicleMailbox() {
    using namespace larp;
    const auto pid=GetCurrentProcessId();
    LiveVehicles live;
    live.start(pid);
    RecordChannel<VehicleIntent> requests;
    RecordChannel<VehicleFeedback> replies;
    check(requests.open(pid,false) && replies.open(pid,false),"vehicle mailboxes bound");
    const auto notice=R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"9","seat_entities":["11",false]}})";
    live.notice(notice,11);
    auto h=live.create(2,3,{27,trialCar,9},{1,2,3,0});
    check(h && !live.create(2,3,{29,0,10},{1,2,3,0}),"any vehicle model can be reserved; a missing model key cannot");
    live.control(h,true);
    live.publish(123,4);
    VehicleIntent wanted{};
    const auto now=GetTickCount64();
    check(requests.transfer(wanted,false) && wanted.validFor(123,4,now) && !wanted.validFor(123,5,now) &&
          !wanted.validFor(123,4,now+1001) && wanted.cars[0].riders[0]==11,"lease, generation and explicit driver");
    VehicleFeedback actual{123,now-90,4,1,true};
    actual.cars[0]={wanted.cars[0].key,{4,5,6,0},trialCar,-1};
    PlacementConfig frame{}; frame.scale=2;
    check(replies.transfer(actual,true) && live.occupancy(123,4).empty(),"already authorised native driver");
    auto sample=live.readDriver(h,123,4,frame);
    check(sample && sample->pose.x==8 && sample->pose.y==10 && sample->pose.z==12 && !live.readDriver(h,123,4,frame),
          "driver sampled from exact ticket and timestamp once, in the server frame");
    actual.stamp++; actual.cars[0].seat=-2; replies.transfer(actual,true);
    check(!live.readDriver(h,123,4,frame) && live.occupancy(123,4).empty(),"one missing seat stops samples but retains authority");
    Sleep(180); actual.stamp=GetTickCount64()-30; replies.transfer(actual,true);
    check(live.occupancy(123,4)=="getout car1 9" && live.occupancy(123,4).empty(),
          "leaving the physical car stops driver samples and releases precisely one seat");
    actual.stamp++; actual.cars[0].seat=0; replies.transfer(actual,true);
    check(live.occupancy(123,4).empty(),"passenger entry waits for the driver's outstanding exit");
    const auto empty=R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"9","seat_entities":[false,false]}})";
    live.notice(empty,11);
    actual.stamp++; replies.transfer(actual,true);
    check(live.occupancy(123,4)=="getin 1 car1 9","confirmed release allows the exact passenger seat");
    live.notice(R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"9","seat_entities":[false,"11"]}})",11);
    actual.stamp++; actual.cars[0].seat=-1; replies.transfer(actual,true);
    check(live.occupancy(123,4)=="getout car1 9","a direct passenger-to-driver change first releases the passenger seat");
    actual.stamp++; replies.transfer(actual,true);
    check(live.occupancy(123,4).empty(),"a pending handover cannot issue repeated exit requests");
    live.notice(empty,11); actual.stamp++; replies.transfer(actual,true);
    check(live.occupancy(123,4)=="getin 0 car1 9","observed driver entry follows the server's release acknowledgment");
    actual.stamp++; replies.transfer(actual,true);
    check(live.occupancy(123,4).empty(),"waiting for entry or a refused request does not generate further commands");
    actual.stamp++; actual.cars[0].seat=-1; actual.cars[0].key.incarnation++; replies.transfer(actual,true);
    check(!live.readDriver(h,123,4,frame),"a stale incarnation cannot publish movement");
    live.retire(h); live.publish(123,4);
    check(requests.transfer(wanted,false) && !wanted.count,"disconnect withdraws vehicle interest");
}
// 0.2.41.1: other players' cars moved in steps. The game now carries the
// client's pose on to each frame's time and steers the car there with velocity (vehicle_follow.hpp).
void vehicleFollow() {
    using namespace larp;
    for (const unsigned fps : {15,30,60,120}) {
        for (const bool integrates : {false,true}) {
            NativePose body{};
            VehicleFollow follow;
            unsigned assisted{};
            for (unsigned i=0; i<=fps*10; ++i) {
                const auto us = 1000000ull + i * 1000000ull / fps;
                const NativePose target{float(i) * 20.f / fps,0,0,0};
                const Vec3f velocity{20,0,0};
                if (integrates) body = target;
                const auto step = follow.step(body, target, velocity, 0, us);
                check(!step.snap, "ordinary forward motion never needs a hard correction");
                NativePose next{};
                if (follow.travel.advance(body,target,velocity,us,next)) {
                    ++assisted;
                    follow.travel.base = body = next;
                }
                check(std::abs(body.x-target.x)<.002f, "replica advances once per frame");
            }
            check(assisted == (integrates ? 0u : fps*10), "only assist stalled bodies");
        }
    }
    // A traffic body accepted velocity writes but stayed at 1829.2,1547.2
    // while the goal advanced another 21.2 m in 10 s. Replay with only
    // local collision available and a verified neighbouring lane.
    for (const unsigned fps : {15, 30, 60, 120}) {
        constexpr float west = std::numbers::pi_v<float>/2;
        NativePose body{1829.2f,1547.2f,1,west};
        const Vec3f v{-2.12f,0,0};
        VehicleFollow follow;
        traffic::RoadRecovery road;
        for (unsigned i=0; i<=fps*10; ++i) {
            const auto us = 1000000ull + i*1000000ull/fps;
            NativePose goal{1814.6f-2.12f*i/fps,1547.3f,1.12f,west};
            road.shorten(body,goal,v,us/1000);
            const auto step = follow.step(body,goal,v,0,us);
            check(!step.snap, "stalled traffic does not wait on distant terrain");
            NativePose move{};
            if (!follow.travel.advance(body,goal,v,us,move)) continue;
            const NativePose beside{body.x,1550.8f,1,west};
            check(traffic::parallelStep(body,move,beside) && move.x<=body.x && body.x-move.x<.6f &&
                  move.z==1, "short forward travel stays in lane on the road");
            follow.travel.base = body = move;
        }
        check(std::abs(body.x-1793.4f)<.1f, "stalled traffic recovers instead of remaining 35 metres behind");
    }
    ReplicaTravel idle;
    NativePose next{};
    ReplicaTravel low;
    low.advance({}, {}, {20,0,0}, 1000000, next);
    check(low.advance({}, {2.5f,0,-1,0}, {20,0,0}, 1125000, next) &&
          next.x >= 2.49f && next.z == 0, "8fps passenger catches up without sinking");
    VehicleFollow bump;
    bump.step({}, {}, {20,0,0}, 0, 1000000);
    auto bounce = bump.step({0,0,-.4f,0}, {12,0,0,0}, {20,0,0}, 0, 1020000);
    check(!bounce.snap && bounce.velocity.z >= -.36f, "suspension dip not replayed as a downward launch");
    check(!idle.advance({}, {3,0,0,0}, {20,0,0}, 10000, next) &&
          !idle.advance({}, {3,0,0,0}, {20,0,0}, 200000, next) &&
          !idle.advance({}, {3,0,0,0}, {}, 220000, next) &&
          !idle.advance({}, {-3,0,0,0}, {20,0,0}, 240000, next), "no advance on entry, stalls, stops or reversed correction");
    PassengerVelocity cabin;
    cabin.sample({10,0,0},10000);
    const auto corrected = cabin.sample({20,0,1},26000);
    check(corrected.x > 10 && corrected.x < 14 && corrected.z == 1, "passenger: bounded surge");
    check(cabin.sample({},42000).x == 0 && cabin.sample({20,0,0},442000).x == 20, "passenger: stop and resume");

    // Lead: carried on at the velocity for the time since the pose, never back, at most maxLeadUs.
    const NativePose at{10, 20, 1, 0};
    const auto led = leadPose(at, {20, 0, 0}, .5f, 1000000, 1050000);
    check(std::abs(led.x - 11) < 1e-4f && led.y == 20 && std::abs(led.radians - .025f) < 1e-5f, "pose led by 50 ms of motion");
    check(leadPose(at, {20, 0, 0}, 0, 1000000, 900000).x == 10 && leadPose(at, {20, 0, 0}, 0, 0, 2000000).x == 10,
          "a pose from the future or without a time is not led");
    check(std::abs(leadPose(at, {20, 0, 0}, 0, 1000000, 9000000).x - (10 + 20 * maxLeadUs / 1e6f)) < 1e-3f,
          "a late client stops the lead at maxLeadUs");
    check(std::abs(std::abs(leadPose({0, 0, 0, 3.1f}, {}, 1.f, 1, 100001).radians) - (twoPi - 3.2f)) < 1e-4f,
          "the led heading wraps across pi");

    // On target: exactly the target velocity, no correction; height from the physics (measured), not the client.
    VehicleFollow f;
    auto s = f.step({0, 0, 0, 0}, {0, 0, 0, 0}, {0, 10, 0}, 0, 1000000);
    check(!s.snap && std::abs(s.velocity.y - 10) < 1e-4f && s.velocity.x == 0, "on target: the target velocity");
    s = f.step({0, .16f, -.002f, 0}, {0, .16f, .2f, 0}, {0, 10, 0}, 0, 1016000);
    check(std::abs(s.velocity.z - (-.002f / .016f)) < 1e-3f, "within the dead band the car keeps its own vertical speed (sits on its wheels)");
    s = f.step({0, .32f, 0, 0}, {0, .32f, 2.f, 0}, {0, 10, 1}, 0, 1032000);
    check(s.velocity.z > 1 && s.velocity.z <= 1 + 6.f, "a height error over the dead band is closed with velocity");
    // Behind: a forward correction proportional to the error, bounded.
    VehicleFollow g;
    s = g.step({0, 0, 0, 0}, {0, 1, 0, 0}, {0, 10, 0}, 0, 1000000);
    check(!s.snap && std::abs(s.velocity.y - (10 + VehicleFollow::gain)) < 1e-3f, "1 m behind: 5 m/s more forward");
    s = g.step({0, 0, 0, 0}, {0, 3.5f, 0, 0}, {0, 0, 0}, 0, 1016000);
    check(!s.snap && std::abs(s.velocity.y - 4.f) < 1e-3f, "the correction is bounded (4 m/s + half the speed)");
    // Too far off, or turned round: snap.
    check(g.step({0, 0, 0, 0}, {0, 5, 0, 0}, {}, 0, 1032000).snap, "5 m off a parked target: snap");
    check(!g.step({0, 0, 0, 0}, {0, 8, 0, 0}, {0, 40, 0}, 0, 1048000).snap, "8 m behind a car at 40 m/s: steer, no snap");
    check(g.step({0, 0, 0, 0}, {0, 0, 0, 2.f}, {}, 0, 1064000).snap, "heading 115 degrees off: snap");
    check(g.step({0, 0, 0, 0}, {0, 0, 5, 0}, {}, 0, 1080000).snap, "5 m above: snap");
    // 0.2.43 fix ("after I get out of my car it sinks a bit into the road"): a car the client wants still, standing where
    // it should, is left to the game's physics: no velocity (not even its own measured sink), heading or rotation writes.
    VehicleFollow park;
    auto rest = park.step({0, 0, -.05f, 0}, {0, .3f, 0, 0}, {}, 0, 1000000);
    check(rest.rest && !rest.snap && rest.velocity.z == 0, "parked where it should be: left to the physics");
    rest = park.step({0, 0, -.12f, 0}, {0, .3f, 0, 0}, {}, 0, 1016000);
    check(rest.rest && rest.velocity.z == 0, "a settling car is not pushed on down (no measured vertical speed written back)");
    rest = park.step({0, 0, 0, 0}, {0, 1.f, 0, 0}, {}, 0, 1032000);
    check(rest.rest, "at rest it stays at rest within the wider band (no flicker)");
    rest = park.step({0, 0, 0, 0}, {0, 2.f, 0, 0}, {}, 0, 1048000);
    check(!rest.rest && rest.velocity.y > 0, "pushed 2 m off: steered back");
    check(!park.step({0, 0, 0, 0}, {0, 0, 0, 0}, {0, 3, 0}, 0, 1064000).rest, "wanted moving: steered, not resting");
    check(!park.step({0, 0, 0, 0}, {0, 0, 0, .3f}, {}, 0, 1080000).rest, "turned 17 degrees off: turned back");

    // Steering from the turn: left (positive native yaw rate) at speed gives positive steering, reversing flips it.
    VehicleFollow w;
    float steer = 0;
    for (int i = 0; i < 60; ++i) steer = w.step({}, {}, {0, 10, 0}, .5f, 1000000 + i * 16000).steer;
    const float expected = std::atan(VehicleFollow::wheelbase * .5f / 10.f) / VehicleFollow::steerLockRad;
    check(std::abs(steer - expected) < .01f && steer > 0, "steady turn: the bicycle-model steering angle");
    VehicleFollow r;
    for (int i = 0; i < 60; ++i) steer = r.step({}, {}, {0, -5, 0}, .5f, 1000000 + i * 16000).steer;
    check(steer < 0, "reversing while turning left: the wheels turn the other way");
    VehicleFollow first;
    check(first.step({}, {}, {0, 10, 0}, .5f, 1000000).steer > 0, "the first frame shows the steering at once");
    VehicleFollow smooth;
    smooth.step({}, {}, {0, 10, 0}, 0, 1000000);
    const float half = smooth.step({}, {}, {0, 10, 0}, 1.f, 1016000).steer;
    check(half > 0 && half < std::atan(VehicleFollow::wheelbase * .1f) / VehicleFollow::steerLockRad, "steering changes are smoothed");

    // Rotation units: three level readings decide; pitch and roll are kept when only the yaw is turned.
    RotationUnits rad, deg, flat;
    for (int i = 0; i < 3; ++i) { rad.observe({.01f, -.02f, 1.2f}, 1.2f); deg.observe({1.f, -.5f, 68.75494f}, 1.2f); flat.observe({0, 0, 0}, 0); }
    check(rad.scale == 1.f && std::abs(deg.scale - 57.29578f) < 1e-3f && flat.scale == 0, "rotation units learned; a zero heading proves nothing");
    RotationUnits tilted;
    for (int i = 0; i < 5; ++i) tilted.observe({.4f, 0, 1.2f}, 1.2f);
    check(tilted.scale == 0, "a pitched car is no evidence");
    const auto turned = deg.withHeading({3.f, -2.f, 68.75494f}, 1.2f, 1.3f);
    check(turned.x == 3.f && turned.y == -2.f && std::abs(turned.z - (68.75494f + 5.729578f)) < 1e-3f, "yaw turned, pitch and roll kept");
    check(std::abs(rad.withHeading({0, 0, 3.1f}, 3.1f, -3.1f).z - (3.1f + (twoPi - 6.2f))) < 1e-4f, "the yaw turns the short way across pi");

    // A whole drive: a car on a circle at 20 m/s, sampled by the client at an uneven ~64 Hz and drawn by the game at
    // 60 fps (the car ideally integrates the set velocity). Before 0.2.41.1 the game moved it 20 times a second.
    const float radius = 40.f, omega = 20.f / radius;
    auto truth = [&](double t) {
        const float a = float(omega * t);
        return NativePose{radius * std::sin(a), -radius * std::cos(a) + radius, 0.f, a};
    };
    auto truthVelocity = [&](double t) { const float a = float(omega * t); return Vec3f{20.f * std::cos(a), 20.f * std::sin(a), 0.f}; };
    NativePose car = truth(0);
    VehicleFollow follow;
    std::uint64_t publishedUs = 0;
    NativePose published{};
    Vec3f publishedVelocity{};
    float worst = 0, worstStep = 0, bestStep = 1e9f;
    std::uint64_t nextPublish = 0;
    unsigned jitter = 1;
    for (std::uint64_t us = 0; us <= 10000000; us += 16667) {
        while (nextPublish <= us) {  // the client: 9 to 22 ms between presentation passes
            published = truth(nextPublish / 1e6);
            publishedVelocity = truthVelocity(nextPublish / 1e6);
            publishedUs = nextPublish + 1;
            jitter = jitter * 1103515245u + 12345u;
            nextPublish += 9000 + (jitter >> 8) % 13000;
        }
        const auto target = leadPose(published, publishedVelocity, omega, publishedUs, us + 1);
        const auto step = follow.step(car, target, publishedVelocity, omega, us + 1);
        check(!step.snap || us == 0, "a smooth drive never snaps");
        const NativePose before = car;
        car.x += step.velocity.x * .016667f;
        car.y += step.velocity.y * .016667f;
        car.radians = step.heading;
        const float moved = std::hypot(car.x - before.x, car.y - before.y);
        if (us > 1000000) {
            worst = std::max(worst, std::hypot(car.x - truth((us + 16667) / 1e6).x, car.y - truth((us + 16667) / 1e6).y));
            worstStep = std::max(worstStep, moved);
            bestStep = std::min(bestStep, moved);
        }
    }
    check(worst < .15f, "the car stays within 15 cm of the true path");
    check(bestStep > .3f && worstStep < .37f, "every frame moves the car about speed/fps: no stops, no jumps");

    // The mailbox: a held reader lets go when the owner closes, so the next owner can create the name again.
    const auto pid = GetCurrentProcessId();
    {
        auto owner = std::make_unique<RecordChannel<VehicleFeedback>>();
        check(owner->openReceiver(pid, 0), "owner created");
        VehicleFeedback written{7, 8, 9}, read{};
        check(owner->transfer(written, true), "owner wrote");
        HeldChannel<VehicleFeedback> held;
        check(held.read(pid, read) && read.epoch == 7 && read.interval == 9, "held reader reads");
        RecordChannel<VehicleFeedback> second;
        check(!second.open(pid, true), "while held by both, the name cannot be created again");
        second.close();
        owner.reset();  // the client left
        check(!held.read(pid, read), "the owner closed: the holder lets go and reports no publisher");
        RecordChannel<VehicleFeedback> next;
        check(next.openReceiver(pid, 0), "a new owner creates the name at once");
        written.epoch = 11;
        check(next.transfer(written, true) && held.read(pid, read) && read.epoch == 11, "the holder follows the new owner");
    }
    {
        HeldChannel<VehicleFeedback> held;
        auto owner = std::make_unique<RecordChannel<VehicleFeedback>>();
        check(owner->openReceiver(pid, 0), "owner created again");
        VehicleFeedback any{};
        check(held.read(pid, any), "held");
        owner.reset();
        // The game has not looked since the client left: the new client waits for it (here: the holder's next read).
        // A failed create briefly holds a second handle. Reproduce that overlap,
        // then sweep on successive game ticks, just as the runtime does.
        RecordChannel<VehicleFeedback> probe;
        check(!probe.open(pid, true), "held mapping rejects a competing receiver");
        held.releaseIfOrphaned();
        check(probe.handleCount() == 2, "an overlapping probe defers orphan detection");
        probe.close();
        std::thread game([&] {
            for (int tick = 0; tick < 8; ++tick) {
                Sleep(33);
                held.releaseIfOrphaned();
            }
        });
        RecordChannel<VehicleFeedback> next;
        const auto t0 = GetTickCount64();
        const bool opened = next.openReceiver(pid, 3000);
        game.join();
        check(opened, "the next client's create waits for the game to let go");
        check(GetTickCount64() - t0 < 3000, "within the wait");
    }
}
// 0.2.41 incident: the player's car went away in the game (wrecked or removed locally) while the server still had the
// player driving it. No seat change was ever read for it, so no "get out" went out and the server kept a frozen driver.
// Smooth sync C (DESIGN-SMOOTH-SYNC 3C, step 8): aircraft mode in VehicleFollow. With the client's attitude, a car in the
// air or tilted past 10 degrees gets the whole rotation every frame, its height followed with no dead band, a wider snap
// and no heading snap; level on its wheels, or from an older client without an attitude, the ground presentation is kept.
void vehicleFollowAir() {
    using namespace larp;
    constexpr float deg = 3.14159265f / 180.f;
    // A jet banking 60 degrees at 100 m/s, 0.4 m below where it should be: rotation set, height closed, no dead band.
    VehicleFollow f;
    const FollowAttitude bank{5 * deg, 60 * deg};
    auto s = f.step({0, 0, 100, 0}, {0, 0, 100.4f, 0}, {0, 100, 0}, .3f, 1000000, &bank, true);
    check(s.air && !s.snap && std::abs(s.pitch - 5 * deg) < 1e-6f && std::abs(s.roll - 60 * deg) < 1e-6f, "airborne: the attitude is set");
    check(std::abs(s.velocity.z - .4f * VehicleFollow::airZGain) < 1e-4f && std::abs(s.velocity.y - 100) < 1e-3f,
          "airborne: 0.4 m of height error is closed (a car would leave it to physics)");
    // 8 m behind a 100 m/s jet: steer, no snap (a ground car snaps beyond 4 m + 0.35 s); 50 m off: snap.
    check(!f.step({0, 0, 100, 0}, {0, 8, 100, 0}, {0, 100, 0}, 0, 1016000, &bank, true).snap, "8 m behind at 100 m/s: followed");
    check(f.step({0, 0, 100, 0}, {0, 50, 100, 0}, {0, 100, 0}, 0, 1032000, &bank, true).snap, "50 m behind: snapped");
    // A loop: upside down at the top the heading turns over; never a heading snap in the air.
    const FollowAttitude top{170 * deg, 0};
    check(!f.step({0, 0, 300, 3.1f}, {0, 1, 300, 0}, {0, -80, 0}, 0, 1048000, &top, true).snap, "upside down, heading flipped: no snap");
    // A helicopter hovering: level, in the air, steady target; each frame the vertical velocity is the height error x 3.
    VehicleFollow heli;
    const FollowAttitude level{0, 0};
    float z = 50.f;
    for (int i = 0; i < 120; ++i) {
        const auto h = heli.step({0, 0, z, 0}, {0, 0, 52.f, 0}, {}, 0, 1000000 + std::uint64_t(i) * 16667, &level, true);
        check(h.air, "hovering in the air: aircraft mode");
        z += (h.velocity.z - 9.81f * .016667f / 2) * .016667f;  // the game's gravity acts within the frame
    }
    check(std::abs(z - 52.f) < .1f, "a hovering helicopter settles on its height (no 0.75 m bob)");
    // On its wheels and level: ground mode, the dead band and the physics' pitch and roll as before.
    VehicleFollow car;
    s = car.step({0, 0, 0, 0}, {0, 0, .3f, 0}, {0, 10, 0}, 0, 1000000, &level, false);
    check(!s.air, "a level car on its wheels: ground mode");
    // Tilted past 10 degrees (a ramp jump, a steep bank): aircraft mode, held 300 ms after it levels out.
    const FollowAttitude tilt{15 * deg, 0};
    check(car.step({0, 0, 0, 0}, {0, 0, 0, 0}, {0, 10, 0}, 0, 1016000, &tilt, false).air, "pitched 15 degrees: aircraft mode");
    check(car.step({0, 0, 0, 0}, {0, 0, 0, 0}, {0, 10, 0}, 0, 1216000, &level, false).air, "level again 200 ms later: still held");
    check(!car.step({0, 0, 0, 0}, {0, 0, 0, 0}, {0, 10, 0}, 0, 1400000, &level, false).air, "and back on the ground after 300 ms");
    // An older client (no attitude): never aircraft mode, even in the air.
    VehicleFollow old;
    check(!old.step({0, 0, 100, 0}, {0, 0, 100, 0}, {0, 100, 0}, 0, 1000000, nullptr, true).air, "no attitude: the 0.2.43 presentation");
    // An older client leaves the flag clear (the game keeps the ground presentation).
    DesiredCar want{};
    check(want.flags == 0 && carAttitude == 1, "DesiredCar: flags clear by default");
}
void vehicleExitWatch() {
    using namespace larp;
    const auto pid=GetCurrentProcessId();
    LiveVehicles live;
    live.start(pid);
    RecordChannel<VehicleIntent> requests;
    RecordChannel<VehicleFeedback> replies;
    check(requests.open(pid,false) && replies.open(pid,false),"vehicle mailboxes bound");
    const auto seated=R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"9","seat_entities":["11",false]}})";
    const auto empty=R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"9","seat_entities":[false,false]}})";
    live.notice(seated,11);
    auto h=live.create(2,3,{27,trialCar,9},{1,2,3,0});
    live.control(h,true);
    live.publish(123,4);
    VehicleIntent wanted{};
    check(requests.transfer(wanted,false) && wanted.count==1,"the driven car is leased");
    VehicleFeedback driving{123,GetTickCount64(),4,1,true};
    driving.cars[0]={wanted.cars[0].key,{4,5,6,0},trialCar,-1};
    replies.transfer(driving,true);
    PlacementConfig frame{}; frame.scale=1;
    check(live.occupancy(123,4).empty() && live.readDriver(h,123,4,frame),"driving: samples, no seat command");
    // Not yet seen in the car: a pending entry (car loading, seat warp waiting) never sends an exit.
    live.notice(R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car2","entity":"28","generation":"3","seat_entities":["11",false]}})",11);
    Sleep(1600);
    VehicleFeedback gone{123,GetTickCount64(),4,0,true};
    replies.transfer(gone,true);
    check(live.occupancy(123,4).empty(),"first missing reading after a pause cannot free the car");
    Sleep(1600);
    gone.stamp=GetTickCount64(); replies.transfer(gone,true);
    const auto first=live.occupancy(123,4);
    check(first=="getout car1 9","the car left the game while the server seats the player: get out is sent without a seat change");
    check(!live.readDriver(h,123,4,frame),"no samples from a car the game no longer has");
    check(live.occupancy(123,4).empty(),"one exit, then a pause");
    live.notice(R"({"t":"event","script":false,"name":"vehicle.removed","data":{"vehicle_id":"car2"}})",11);
    Sleep(3100);
    gone.stamp=GetTickCount64();
    replies.transfer(gone,true);
    check(live.occupancy(123,4)=="getout car1 9","retried while the server still seats the player (a lost or refused exit)");
    live.notice(empty,11);
    gone.stamp=GetTickCount64();
    replies.transfer(gone,true);
    check(live.occupancy(123,4).empty(),"the server freed the seat: nothing more");
    // The player gets out in the game: the seat change sends the exit at once (as before), and it is retried too.
    live.notice(seated,11);
    driving.stamp=GetTickCount64()-50; driving.cars[0].seat=-1;  // room for the next reading's later stamp
    replies.transfer(driving,true);
    check(live.occupancy(123,4).empty(),"seated again: confirmed");
    driving.stamp++; driving.cars[0].seat=-2;
    replies.transfer(driving,true);
    check(live.occupancy(123,4).empty(),"one false on-foot frame does not release the seat");
    driving.stamp++; driving.cars[0].seat=-1; replies.transfer(driving,true);
    check(live.occupancy(123,4).empty(),"driver recovered without a claim");
    driving.stamp++; driving.cars[0].seat=-2; replies.transfer(driving,true);
    check(live.occupancy(123,4).empty(),"fresh exit starts its own timer");
    Sleep(180); driving.stamp=GetTickCount64(); replies.transfer(driving,true);
    check(live.occupancy(123,4)=="getout car1 9","leaving the seat sends the exit");
    Sleep(1600);
    driving.stamp=GetTickCount64();
    replies.transfer(driving,true);
    check(live.occupancy(123,4)=="getout car1 9","an exit the server did not take is sent again");
    live.clear();
}
// 0.2.41: two players could not ride together (video wl425c: the passenger stood on the roof of the moving car, a
// player sat in the driver's seat of a car the server gave another driver). A player the game seats but the server
// does not asks again: for that seat when free, otherwise for the first free seat; a remote rider's ped is held.
void vehicleSeatClaim() {
    using namespace larp;
    const auto pid=GetCurrentProcessId();
    LiveVehicles live;
    live.start(pid);
    RecordChannel<VehicleIntent> requests;
    RecordChannel<VehicleFeedback> replies;
    check(requests.open(pid,false) && replies.open(pid,false),"vehicle mailboxes bound");
    // Player 11 (local) sits in the driver's seat of a car the server gives player 40.
    const auto others=R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"9","seat_entities":["40",false]}})";
    live.notice(others,11);
    auto h=live.create(2,3,{27,trialCar,9},{1,2,3,0});
    live.publish(123,4);
    VehicleIntent wanted{};
    check(requests.transfer(wanted,false) && wanted.count==1 && wanted.cars[0].riders[0]==40,"the remote driver is in the intent");
    {
        CarStreamGrace grace;
        check(!grace.wait(wanted,123,4,1000,true,true,true), "first valid vehicle intent runs");
        check(grace.wait(wanted,123,4,1060,true,false,false) && grace.wait(wanted,123,4,1096,true,false,false),
              "paired 60 and 96 ms gaps preserve both driver tickets");
        check(!grace.wait(wanted,123,4,1100,true,true,false) && !grace.holding, "fresh seats resume");
        for (int cause=0;cause<6;++cause) {
            auto next=wanted;
            if(cause==0) next.count=0;
            if(cause==1) next.self++;
            if(cause==2) next.interval++;
            if(cause==3) next.epoch++;
            auto probe=grace;
            check(!probe.wait(next,123,4,cause==4 ? 4101 : 1170,cause!=5,false,false),
                  "stream withdrawal, identity change, timeout and lost permit release");
        }
    }
    VehicleFeedback view{123,GetTickCount64()-100,4,1,true};
    view.cars[0]={wanted.cars[0].key,{4,5,6,0},trialCar,-1};
    replies.transfer(view,true);
    check(live.occupancy(123,4).empty(),"the driver's seat is another player's: the seat change itself asks for nothing");
    VehicleFeedback seen{123,GetTickCount64(),4,1,true};
    seen.cars[0]={wanted.cars[0].key,{4,5,6,0},trialCar,-1};
    replies.transfer(seen,true);
    check(live.occupancy(123,4).empty(),"no claim before claimAfterMs");
    Sleep(1600);
    seen.stamp=GetTickCount64(); replies.transfer(seen,true);
    check(live.occupancy(123,4)=="getin 1 car1 9","seated in another player's seat: the first free seat is asked for");
    seen.stamp=GetTickCount64(); replies.transfer(seen,true);
    check(live.occupancy(123,4).empty(),"one claim, then a pause");
    // The server seats the player as passenger: nothing more.
    live.notice(R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"9","seat_entities":["40","11"]}})",11);
    seen.cars[0].seat=0; seen.stamp=GetTickCount64(); replies.transfer(seen,true);
    check(live.occupancy(123,4).empty(),"seated where the server seats: no claim");
    Sleep(40);
    seen.cars[0].seat=0; seen.stamp=GetTickCount64(); replies.transfer(seen,true);
    check(live.occupancy(123,4).empty(),"passenger confirmed before native shuffle");
    for(int i=0;i<2;++i) {
        Sleep(i ? 1600 : 40);
        seen.cars[0].seat=-1; seen.stamp=GetTickCount64(); replies.transfer(seen,true);
        check(live.occupancy(123,4).empty(),"native shuffle does not abandon passenger seat or compete with driver");
    }
    // The driver was freed after a quiet spell (pause map): the game still shows the player driving -> getin 0 again.
    live.notice(R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"9","seat_entities":[false,false]}})",11);
    seen.cars[0].seat=-1; seen.stamp=GetTickCount64(); replies.transfer(seen,true);
    (void)live.occupancy(123,4);  // the seat change may itself ask once
    Sleep(1600);
    seen.stamp=GetTickCount64(); replies.transfer(seen,true);
    const auto again=live.occupancy(123,4);
    Sleep(3100);
    seen.stamp=GetTickCount64(); replies.transfer(seen,true);
    const auto retry=live.occupancy(123,4);
    check(again=="getin 0 car1 9" || retry=="getin 0 car1 9","a driver the server freed asks for the driver's seat again");
    // A full car: nothing to ask for (the game takes the player out, vehicle_host.inl).
    live.notice(R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"9","seat_entities":["40","41"]}})",11);
    Sleep(3100);
    seen.stamp=GetTickCount64(); replies.transfer(seen,true);
    check(live.occupancy(123,4).empty(),"a full car: no claim");
    live.retire(h);
    live.clear();
    {
        struct Binding { Id rider{}; };
        VehicleRecovery recovery;
        check(!recovery.retry(false,true,false,100) && !recovery.retry(false,true,false,599) &&
              recovery.retry(false,true,false,600),"absent remote ticket requires a delayed retry");
        check(!recovery.retry(false,false,true,700) && !recovery.retry(false,false,true,1600) &&
              recovery.retry(false,false,true,1700),"a refused empty reservation backs off before reuse");
        check(!recovery.retry(false,false,false,1800) && !recovery.retry(false,false,false,9000),
              "a pending, retiring or unreadable live car is never recreated");
        check(!recovery.retry(true,true,false,9100) && !recovery.retry(true,true,false,100000),
              "the local driver keeps the existing failure path");
        check(!recovery.retry(false,true,false,100100) && !recovery.retry(false,false,false,100300) &&
              !recovery.retry(false,true,false,102100),"a recovered ticket cancels the delayed retry");
        std::array<Binding,maxTrialSeats> bindings{};
        bindings[1].rider=40;
        check(boundElsewhere(bindings,0,40) && !boundElsewhere(bindings,1,40),
              "a passenger promoted to driver must finish leaving the old seat before binding the new one");
        bindings[1]={};
        check(!boundElsewhere(bindings,0,40),"the driver can bind once the passenger exit is confirmed");
        RemoteExit pending;
        for (unsigned ms=0; ms<2500; ms+=250)
            check(!pending.stuck(ms,false,false),"normal dismount keeps the replica");
        check(pending.stuck(2500,false,false),"abandoned passenger dismount has a deadline");
        check(!pending.stuck(3000,false,true) && !pending.stuck(6000,false,false) &&
              !pending.stuck(10000,false,false),"fresh assignment or lost frames cannot retire a rider");
        for (unsigned ms=11000; ms<22000; ms+=250)
            check(!pending.stuck(ms,true,false),"never retire the local player");
        DesiredCar entryCar{};
        entryCar.riders[0]=40;
        check(passengerRetryAllowed(entryCar,0),"passenger retry beside an occupied driver");
        check(!passengerRetryAllowed(entryCar,-1) && !passengerRetryAllowed(entryCar,maxTrialSeats-1),
              "never retry a driver seat or out-of-range passenger index");
        entryCar.riders[1]=41;
        check(!passengerRetryAllowed(entryCar,0),"a passenger seat claimed during entry cannot be retried");
        entryCar.flags|=carLocked;
        check(!passengerRetryAllowed(entryCar,1),"a lock during the entry delay cancels passenger retries");
    }
    // Remote riders are held whether or not their seat was confirmed; the local player never is.
    DesiredCar car{};
    car.riders[0]=40; car.riders[1]=11; car.riders[2]=41;
    std::set<uint64_t> held;
    holdRiders(car,11,[](Id rider)->uint64_t{return rider==40 ? 7 : rider==41 ? 0 : 99;},[&](uint64_t t){held.insert(t);});
    check(held==std::set<uint64_t>{7},"a remote rider's ped is held; the local player and a rider with no replica are not");
    // 0.2.43 fix (two-client test 2026-12-18: F at another player's car, the head shake): GTA Online style entry.
    {
        bool all[4]={true,true,true,true}, none[4]={}, onlyRear[4]={false,true,false,false};
        check(entrySeat(true,true,all,3,true)==-1,"F with the driver's seat free: the driver's seat");
        check(entrySeat(true,false,all,3,true)==0 && entrySeat(true,false,all,3,false)==1,
              "F with another player driving: the nearest passenger seat (front right from the right, rear left from the left)");
        check(entrySeat(false,true,all,3,true)==0,"G: a passenger seat even with the driver's seat free");
        check(entrySeat(false,false,onlyRear,3,true)==1,"the only free seat, whichever side");
        check(entrySeat(true,false,none,3,true)==-2 && entrySeat(false,true,all,0,true)==-2,"full, or a one-seater for G: nothing");
        // entry-start fix (in-game 12-18: the rear door by a planter, the player never moved)
        check(entryStep(200,false,0,1.5f)==EntryStep::wait && entryStep(1600,false,0,1.5f)==EntryStep::otherSeat &&
                  entryStep(1600,false,1,1.5f)==EntryStep::warp,
              "an entry that has not started: the other side's seat after 1.5 s, then seated directly");
        check(entryStep(5000,true,0,1.5f)==EntryStep::done && entryStep(5000,false,1,12.f)==EntryStep::cancel,
              "started: left alone; the player walked away: no seating");
        bool bus[8]={false,false,false,false,false,true,false,false};
        check(entrySeat(false,false,bus,7,false)==5,"a bus seat past the first three");
        check(onRightSide(1,0,0,0,0) && !onRightSide(-1,0,0,0,0),"north-facing car: east is its right");
        check(onRightSide(0,1,0,0,1.5707963f) && !onRightSide(0,-1,0,0,1.5707963f),"a car facing west (heading +90 degrees): north is its right");
        KeyEdge k;
        check(!k.pressed(true) && !k.pressed(true) && !k.pressed(false) && k.pressed(true) && !k.pressed(true),
              "a key already held is no press; one press per key-down");
    }
    // 0.2.43 fix 2 (two-client test 2026-12-18): the passenger's entry went for
    // the driver's seat and shuffled across to jack the replica driver. EntryGuard turns it into a passenger entry.
    {
        using A=EntryGuard::Action;
        EntryGuard g;
        check(g.step(true,false,false,-2,-2,1000)==A::none,"on foot, not entering: nothing");
        check(g.step(true,true,false,1,-2,1000)==A::none,"entering a passenger seat of a car another player drives: left alone");
        check(g.step(true,true,false,-1,-2,1100)==A::redirect,"the game's own entry for the driver's seat: redirected to a passenger seat");
        check(g.step(true,true,false,-1,-2,1300)==A::none,"one correction per gap (the new task needs a moment)");
        check(g.step(true,true,true,-1,-2,2000)==A::redirect && g.step(true,true,true,-1,-2,3000)==A::redirect,
              "a jack of the replica driver: redirected again");
        check(g.step(true,true,true,-1,-2,4000)==A::clear,"after three redirects the entry is cleared (F starts again)");
        EntryGuard seated;
        check(seated.step(true,true,true,-1,0,5000)==A::reseat,"in the front passenger seat and shuffling across to jack: put back in the seat");
        check(seated.step(true,true,true,-1,0,5900)==A::reseat,"again whenever it starts over");
        check(seated.step(true,true,false,-1,0,7000)==A::none,"seated, no jack: the closing door is left alone (PCF 51 stops the shuffle)");
        EntryGuard mine;
        check(mine.step(true,true,false,-1,-2,1000,true)==A::none,
              "SixM's own passenger entry: a -1 from GET_SEAT_PED_IS_TRYING_TO_ENTER (GTA V: not decided yet) is no reason");
        check(mine.step(true,true,true,-1,-2,1500,true)==A::redirect,"but a jack is, whoever started the entry");
        EntryGuard own;
        check(own.step(false,true,false,-1,-2,1000)==A::none && own.step(false,true,false,-1,-2,9000)==A::none,
              "the driver's seat of a car nobody else drives: the game's own entry");
        check(own.step(false,true,false,-1,-2,11000)==A::clear,"an entry that hangs for 10 s at the door is cleared");
        check(own.step(false,true,false,-1,-1,30000)==A::none,"seated: never cleared");
        check(own.step(false,false,false,-2,-1,31000)==A::none && own.since==0 && own.redirects==0,"the entry over: the guard starts afresh");
        EntryGuard ownJack;
        check(ownJack.step(false,true,true,-1,-2,1000)==A::none,"a jack without another player at the wheel (an NPC car): the game's");
        check(pcfPreventAutoShuffleToDriversSeat==51 && entryRetryMs<EntryGuard::stuckMs,"PCF 51 (VI numbering); F retries before the hang clear");
        // The owner's two-seat car read 5 passengers: seat 1 (rear left) was picked and the game fell back to the driver's seat.
        bool usable[maxTrialSeats]{}, twoDoor[4]={true,true,false,false}, fourDoor[4]={true,true,true,true}, bike[4]={};
        check(usableSeats(5,2,nullptr,usable)==1 && usable[0],"the model's seat count caps the passenger count (driver included)");
        check(usableSeats(5,0,twoDoor,usable)==5 && usable[0] && !usable[1] && !usable[2] && !usable[3] && !usable[4],
              "a two-door car with an unknown seat count: only the front passenger seat (audit 2: not seats 3 and 4 either)");
        bool van[4]={true,true,false,true};
        check(usableSeats(6,0,van,usable)==6 && usable[0] && !usable[1] && usable[2] && usable[3] && usable[5],
              "a van with one rear door: that seat and the seats behind");
        check(usableSeats(5,6,twoDoor,usable)==5 && usable[3] && usable[4],"a known seat count vouches for seats past 2");
        bool freeAll[maxTrialSeats]{}, freeUsable[maxTrialSeats]{};
        const int n=usableSeats(5,0,twoDoor,usable);
        for(int i=0;i<n;++i) { freeAll[i]=true; freeUsable[i]=usable[i]; }
        check(entrySeat(true,false,freeAll,n,false)==1 && entrySeat(true,false,freeUsable,n,false)==0,
              "from the driver's side of a two-door car: the front passenger seat, never the missing rear left");
        check(usableSeats(3,0,fourDoor,usable)==3 && usable[0] && usable[1] && usable[2],"a four-door car: every seat");
        check(usableSeats(1,0,bike,usable)==1 && usable[0],"no front doors (a bike): the seats as counted");
        check(usableSeats(-1,0,nullptr,usable)==0 && usableSeats(99,0,nullptr,usable)==int(maxTrialSeats)-1,"counts kept in range");
    }
    {
        auto &locks=live;  // the mailboxes are the first LiveVehicles' (one receiver per process)
        auto lh=locks.create(2,3,{27,trialCar,9},{1,2,3,0});
        locks.notice(R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"9","locked":true,"access":false,"seat_entities":["40",false]}})",11);
        locks.publish(123,4);
        VehicleIntent li{};
        check(requests.transfer(li,false) && li.count==1 && (li.cars[0].flags&carLocked),"locked without a key: the game locks the copy");
        locks.notice(R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"9","locked":true,"access":true,"seat_entities":["40",false]}})",11);
        locks.publish(123,4);
        check(requests.transfer(li,false) && !(li.cars[0].flags&carLocked),"locked, but the owner or a key holder: open for them");
        locks.notice(R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"9","locked":false,"seat_entities":["40",false]}})",11);
        locks.publish(123,4);
        check(requests.transfer(li,false) && !(li.cars[0].flags&carLocked),"unlocked (F8): open for everyone");
        locks.notice(R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"9","locked":true,"seat_entities":["40",false]}})",11);
        locks.publish(123,4);
        // Review fix 11: a 0.2.42 server sends "locked" but never "access": unknown, not locked here (the owner was locked
        // out of their own car); the server's getin still refuses a stranger.
        check(requests.transfer(li,false) && !(li.cars[0].flags&carLocked),"an older server's locked car (no access field): not locked here");
        locks.retire(lh);
        locks.clear();
    }
    check(seatedBy(car,11) && !seatedBy(car,12) && !seatedBy(car,0),"seatedBy names the server's riders only");
    {
        DesiredCar doors{};
        check(doorAccess(doors,11)==DoorAccess::open, "unoccupied driver door opens");
        doors.riders[0]=12;
        check(doorAccess(doors,11)==DoorAccess::passengerOnly && doorAccess(doors,12)==DoorAccess::open,
              "driver arrival alone protects the wheel on the other screen");
        doors.flags=carLocked;
        check(doorAccess(doors,11)==DoorAccess::locked, "full vehicle lock wins");
        doors.flags=0;
        doors.riders[0]=0;
        check(doorAccess(doors,11)==DoorAccess::open, "departing driver releases driver door");
    }
    StrayWatch stray;
    check(!stray.due(true,1000) && !stray.due(true,5999) && stray.due(true,6000) && !stray.due(true,6001) &&
          stray.due(true,9000) && !stray.due(false,9500) && !stray.due(true,9600),
          "a stray seat is removed after 5 s, then every 3 s, and the clock restarts once seated or out");
    {
        // Player reports of 2026-12-25: thrown out of a car nobody sat in, because the server had not listed them yet.
        DesiredCar empty{};
        check(!seatRefused(empty,-1,11) && !seatRefused(empty,0,11) && !seatRefused(empty,-2,11),"a free seat the server does not list yet is kept");
        empty.riders[1]=12;
        check(!seatRefused(empty,-1,11) && seatRefused(empty,0,11) && !seatRefused(empty,1,11),"only the seat another player holds is refused");
        empty.riders[0]=11;
        check(!seatRefused(empty,0,11),"a seat change in progress is no refusal");
        empty.riders={};
        empty.flags=carLocked;
        check(seatRefused(empty,-1,11) && !seatRefused(empty,-2,11),"a locked car still refuses");
    }
    // 0.2.41.1: riders are held only while this game has their car (read within 3 s): a car never created or never
    // readable held its riders hidden and frozen at their replica's birthplace ("players are invisible").
    check(!riderHoldable(0,5000),"a car never read holds nobody");
    check(riderHoldable(5000,5000) && riderHoldable(5000,8000),"a car read within 3 s holds its riders (entry animation)");
    check(!riderHoldable(5000,8001),"a car this game lost releases its riders to follow the server on foot");
    // 0.2.41.3 (live test 04:44: heat's sedan never appeared for dev, heat stood frozen where he got in): the game reads
    // a car's heading as 0 to 2 pi. A car facing 5.786 rad failed NativePose::valid() after a good read, every time.
    check(!NativePose{-29.3f,37.7f,2.8f,5.786f}.valid(),"the raw readback of a car facing west of north is out of range");
    const auto facing=readCarPose(-29.3f,37.7f,2.8f,5.786f);
    check(facing.valid() && std::abs(facing.radians-(5.786f-2.f*std::numbers::pi_v<float>))<1e-4f,
          "readCarPose turns 0..2 pi into the same direction within -pi..pi");
    for(float h=0.f;h<6.3f;h+=.05f) if(!readCarPose(1,2,3,h).valid()) {check(false,"every heading the game reads is a valid pose");break;}
    check(readCarPose(1,2,3,3.1f).radians==3.1f && readCarPose(1,2,3,-1.f).radians==-1.f,"headings already in range are kept");
    check(!readCarPose(1,2,3,std::nanf("")).valid(),"a heading that is not a number stays invalid");
}
void observationMailbox() {
    trialVehicleMailbox();
    vehicleInterpolation();
    sharedSpawnChecks();
    using namespace sixm::larp;
    check(captureActive(300000,3600000,true) && !captureActive(300000,300000,false) &&
          !captureActive(0,3600000,true),"only an armed session may extend a timed capture");
    check(!sampleLeaseExpired(3393,true) && !sampleLeaseExpired(23148,true) &&
          sampleLeaseExpired(3393,false) && sampleLeaseExpired(30001,true),
          "recorded callback pauses retain a pair interval within its lease");
    MarkerAdapter gaitMarker(false,false,true);
    gaitMarker.start();
    check(gaitMarker.input(1500).dx==0 && gaitMarker.input(2500).dx==0.15f &&
          gaitMarker.input(4500).dx==0.25f && gaitMarker.input(6500).dx==0.4f && gaitMarker.input(9500).dx==-0.4f &&
          gaitMarker.input(14000).dx==0 && gaitMarker.input(29900).dx==0,"trial requests idle walk run reversal and rest");
    gaitMarker.stop();
    WorldSettings env;
    const std::string notice=R"({"t":"event","name":"world.state","script":false,"data":{"revision":2,"clock":{"hour":23,"minute":59,"second":59,"time_scale":1,"frozen":false},"density":{"traffic":0.5}}})";
    check(acceptWorldSettings(notice,1000,env) && env.timeAt(3000)==1 && env.traffic==.5f && env.pedestrians==-1,
          "server environment clock wraps midnight and missing channels stay disabled");
    check(!acceptWorldSettings(notice,9000,env) && env.received==1000, "delayed duplicate world state ignored");
    auto forged=notice; forged.replace(forged.find("false"),5,"true");
    WorldSettings other;
    check(!acceptWorldSettings(forged,1,other),"script notice cannot drive the host");
    auto invalidDensity=notice; invalidDensity.replace(invalidDensity.find("0.5"),3,"2");
    check(!acceptWorldSettings(invalidDensity,1,other),"invalid density rejected atomically");
    auto wet=notice; wet.insert(wet.find("\"clock\""),"\"weather\":\"rain\",\"transition_s\":0,");
    check(acceptWorldSettings(wet,1,other) && other.weatherHash==WorldSettings::hashName("am_rain") && other.transitionS==0,"mapped instantaneous weather");
    // 0.2.43 weather cycle: every AM_ weather type by its server name, with the server's blend (it was dropped unless 0).
    auto storm=notice; storm.replace(storm.find("\"revision\":2"),12,"\"revision\":3");
    storm.insert(storm.find("\"clock\""),"\"weather\":\"thunder_storm\",\"transition_s\":90,");
    WorldSettings stormy;
    check(acceptWorldSettings(storm,1,stormy) && stormy.weatherHash==WorldSettings::hashName("am_thunder_storm") && stormy.transitionS==90,
          "a cycle's weather is taken with its blend");
    auto longBlend=storm; longBlend.replace(longBlend.find("\"transition_s\":90"),17,"\"transition_s\":3600");
    WorldSettings capped;
    check(acceptWorldSettings(longBlend,1,capped) && capped.transitionS==WorldSettings::maxTransitionS,"a long blend is capped, not refused");
    auto unknown=storm; unknown.replace(unknown.find("thunder_storm"),13,"sandstorm");
    WorldSettings dry;
    check(acceptWorldSettings(unknown,1,dry) && dry.weatherHash==0 && dry.rate==1.f,"a weather the game has none of leaves the game's own; the clock still applies");
    check(WorldSettings::weatherHashOf("clear")==WorldSettings::hashName("am_clear") &&
          WorldSettings::weatherHashOf("heavyrain")==WorldSettings::hashName("am_heavyrain") &&
          WorldSettings::weatherHashOf("am_clear")==0 && WorldSettings::weatherHashOf("")==0 &&
          WorldSettings::weatherNameOf(WorldSettings::hashName("am_scattered_clouds"))=="scattered_clouds" &&
          WorldSettings::weatherNameOf(WorldSettings::hashName("am_snow")).empty(),"weather names map to the game's AM_ types and back");
    // Winter weathers (snow.hpp): a snow weather is a weather type of the game plus the snow on top of it.
    auto winter=storm; winter.replace(winter.find("thunder_storm"),13,"snow_heavy");
    WorldSettings white;
    check(acceptWorldSettings(winter,1,white) && white.weatherHash==WorldSettings::hashName("am_overcast") &&
          white.snow==snow::find("snow_heavy") && white.transitionS==90,"a snow weather sets its base type and the snow");
    auto thaw=winter; thaw.replace(thaw.find("snow_heavy"),10,"heavyrain"); thaw.replace(thaw.find("\"revision\":3"),12,"\"revision\":4");
    check(acceptWorldSettings(thaw,2,white) && white.snow==0 && white.weatherHash==WorldSettings::hashName("am_heavyrain"),
          "the next weather without snow clears it");
    WorldSettings badSnow=white; badSnow.snow=uint16_t(snow::lookCount+1);
    check(!badSnow.valid(),"an unknown snow look is refused");
    for (const auto& l : snow::looks)
        check(WorldSettings::weatherHashOf(l.base)!=0 && WorldSettings::weatherHashOf(l.name)==0 && l.level>=0 && l.level<=1,
              ("snow look "+std::string(l.name)+" sits on a weather type of the game").c_str());
    for (auto n : weatherNames)
        check(WorldSettings::weatherHashOf(n)==WorldSettings::hashName(std::string("am_")+std::string(n)),("weather hash of "+std::string(n)).c_str());
    // 0.2.43 clock: corrected only when off by more than half a real second of game time (3 game seconds at least).
    WorldSettings clock12{}; clock12.rate=12;
    check(!clock12.clockOff(43205,43200) && clock12.clockOff(43207,43200) && clock12.clockOff(43193,43200) &&
          !clock12.clockOff(2,86398) && clock12.clockOff(10,86398),"clock tolerance follows time_scale and wraps midnight");
    WorldSettings clock1{}; clock1.rate=1;
    check(!clock1.clockOff(43203,43200) && clock1.clockOff(43204,43200),"real-time clock keeps the 3 s tolerance");
    {
        WorldSettings matched{}; matched.rate=12;
        check(matched.clockPollMs(5000)==2000 && matched.clockPollMs(2000)<250,"the game's own rate (5000 ms per game minute) needs no fast polling");
    }
    WeatherPresentation weather;
    std::vector<uint32_t> attempts;
    std::vector<float> blends;
    bool returned = false;
    auto writeWeather = [&](uint32_t hash, float seconds) { attempts.push_back(hash); blends.push_back(seconds); return returned; };
    const auto rain = WorldSettings::hashName("am_heavyrain");
    weather.update(rain,1,100,writeWeather);
    returned = true;
    weather.update(rain,1,2099,writeWeather);
    check(attempts.size()==1,"failed weather requests have a bounded retry rate");
    weather.update(rain,1,2100,writeWeather);
    weather.update(rain,1,6000,writeWeather);
    weather.update(rain,2,6100,writeWeather);
    returned = false;
    weather.update(0,2,6150,writeWeather);
    returned = true;
    weather.update(0,2,8150,writeWeather);
    weather.update(0,2,9000,writeWeather);
    check(attempts==std::vector<uint32_t>{rain,rain,rain,0,0},"retry failure, preserve a steady target, reapply on world change and confirm release");
    check(blends==std::vector<float>{0,0,0,0,0},"a first weather, a retry and a release are set at once");
    // 0.2.43: a change while a weather is shown blends over the server's transition_s; a new interval sets it at once.
    WeatherPresentation cycle;
    attempts.clear(); blends.clear(); returned = true;
    const auto clear = WorldSettings::hashName("am_clear"), clouds = WorldSettings::hashName("am_clouds");
    cycle.update(clear,1,100,writeWeather,90);
    cycle.update(clear,1,200,writeWeather,90);
    cycle.update(clouds,1,300,writeWeather,90);
    cycle.update(clouds,2,400,writeWeather,90);
    returned = false;
    cycle.update(rain,2,500,writeWeather,90);
    returned = true;
    cycle.update(rain,2,2600,writeWeather,90);
    check(attempts==std::vector<uint32_t>{clear,clouds,clouds,rain,rain} && blends==std::vector<float>{0,90,0,90,0} && cycle.holding(),
          "joiner at once, a change blends, a new interval at once, a failed blend retried at once");
    WeatherPresentation cancelled;
    returned = false;
    attempts.clear();
    cancelled.update(rain,1,100,writeWeather);
    cancelled.update(0,1,110,writeWeather);
    cancelled.update(0,1,2200,writeWeather);
    check(attempts==std::vector<uint32_t>{rain},"do not clear weather that the presenter never successfully set");
    check(env.clockPollMs(5000)<250 && env.clockPollMs(60000)==2000,"clock drift polling follows measured title rate");
    TravelPlan plan;
    NativePose still{1,1,1,3.13f};
    check(plan.update(still,still,100)==1,"stationary task");
    plan.accepted(1,100);
    check(plan.update(still,{1,1,1,-3.13f},350)==0,"wraparound noise preserves idle");
    auto idlePlan=plan;
    check(idlePlan.update(still,still,3000)==0,"holding idle does not restart the stand task");
    check(plan.update(still,{1.375f,1,1,3.13f},600)==3,"motion opens travel task");
    plan.accepted(3,600);
    auto starting=plan;
    check(starting.update(still,{2.f,1,1,3.13f},790)==3,"refresh a first walk target overtaken before the first step");
    starting.accepted(3,790);
    check(starting.update(still,{2.35f,1,1,3.13f},940)==0,"do not repeatedly restart travel after its initial refresh");
    check(plan.update(still,{1.75f,1,1,3.13f},850)==0,"avoid restarting active travel");
    auto braking=plan;
    check(braking.update(still,{1.75f,1,1,3.13f},900)==3 && braking.destination.x==1.75f,"stop cancels extrapolated native destination immediately");
    braking.accepted(3,900);
    check(braking.update({1.73f,1,1,3.13f},{1.75f,1,1,3.13f},1150)==1,"arrival selects stand");
    // Recorded B ticket 3. The title held this position 0.496 m from the endpoint.
    TravelPlan stuck;
    NativePose body{-35.01962f,46.75109f,2.79711f,1.35991f}, target{-34.53097f,46.83762f,2.79336f,-1.30778f};
    for (Id t=100;t<=2100;t+=100) {
        int command=stuck.update(body,target,t);
        stuck.accepted(command,t);
    }
    check(stuck.parked && stuck.lastCommand==2,"stalled arrival yields to heading");
    body.radians=target.radians;
    check(stuck.update(body,target,2200)==1,"confirmed heading selects idle without another walk");
    target.y+=.25f;
    check(stuck.update(body,target,2300)==3 && !stuck.parked,"new endpoint releases stationary latch");
    auto reversing = plan;
    check(reversing.update(still,{1.50f,1,1,0},950)==3 && reversing.destination.x < 1.50f,
          "reverse immediately replaces the old travel destination");
    check(plan.update(still,{5,1,1,3.13f},2002)==3 && plan.destination.x==5 && plan.corrections==1,"1152 ms stall requests bounded travel without extrapolation");
    check(plan.update({5,1,1,0},{5,1,1,3.13f},2252)==2,"idle orientation uses turn task");
    {
        // 0.2.41: the travel task's target is an offset from the viewer. A viewer that walks or turns moves it, so travel
        // is dispatched again once the implied target drifted 0.3 m, instead of waiting up to 1.15 s.
        TravelPlan walk;
        NativePose viewer{0,0,0,0};
        NativePose walker{10,0,0,0};
        Id t=100;
        int c=walk.update(walker,{10,0,0,0},t,&viewer); walk.accepted(c,t);
        t+=100; c=walk.update(walker,{10.5f,0,0,0},t,&viewer); walk.accepted(c,t);
        check(c==3 && walk.anchored,"travel remembers the viewer it is relative to");
        t+=100; c=walk.update(walker,{11.f,0,0,0},t,&viewer);
        check(c==0,"a still viewer keeps the running travel task");
        walk.accepted(c,t);
        NativePose turned=viewer; turned.radians=.2f;  // 11.5 degrees: a 10 m arm swings about 2 m
        t+=100; c=walk.update(walker,{11.5f,0,0,0},t,&turned);
        check(c==3 && walk.anchorRefreshes==1,"a viewer that turns re-aims the travel task at once");
        walk.accepted(c,t);
        NativePose moved=turned; moved.x+=.5f;
        t+=50; c=walk.update(walker,{11.7f,0,0,0},t,&moved);
        check(c==0,"at most one re-aim per 100 ms");
        walk.accepted(c,t);
        t+=60; c=walk.update(walker,{12.f,0,0,0},t,&moved);
        check(c==3 && walk.anchorRefreshes==2,"a viewer that walks re-aims the travel task");
        walk.accepted(c,t);
        check(TravelPlan::anchorDrift({0,0,0,0},{0,0,0,.01f},{1,0,0,0})<.02f,"a tiny turn near the viewer is slack");
        TravelPlan legacy;  // no viewer known: the old timing alone
        for (Id u=100; u<=1000; u+=100) { c=legacy.update(walker,{10.f+float(u)*.005f,0,0,0},u); legacy.accepted(c,u); }
        check(!legacy.anchored && legacy.anchorRefreshes==0,"without a viewer pose nothing changes");
    }
    const auto pid = GetCurrentProcessId();
    const auto name=L"Local\\SixM.Larp.PresentationPermit."+std::to_wstring(pid);
    check(!presentationPermitted(pid), "controller absent disallows creation");
    HANDLE permit=CreateEventW(nullptr,TRUE,FALSE,name.c_str());
    check(permit && !presentationPermitted(pid), "reload hold starts closed");
    SetEvent(permit);
    check(presentationPermitted(pid), "controller enables replica");
    ResetEvent(permit);
    check(!presentationPermitted(pid), "reload drains while peer stays connected");
    CloseHandle(permit);
    check(!presentationPermitted(pid), "controller exit revokes permit");
    RecordChannel<GameplayObservation> game;
    check(game.open(pid,true), "gameplay observation publisher");
    GameplayObservation sourceGame{1,pid,2,1u<<GameplayObservation::health,7,GetTickCount64()};
    sourceGame.values[GameplayObservation::health]=86;
    GameplayObservation seated{1,pid,2,1u<<GameplayObservation::inVehicle,7,100};
    seated.values[GameplayObservation::inVehicle]=1;
    seated.vehicleModel=0x65A46D35B8A9CFADull;
    check(localVehicleObservation(seated,7,2,80,150)==LocalVehicleObservation{true,seated.vehicleModel},
          "same-world vehicle observation preserves the full model key");
    check(!localVehicleObservation(seated,8,2,80,150) && !localVehicleObservation(seated,7,3,80,150) &&
          !localVehicleObservation(seated,7,2,101,150) && !localVehicleObservation(seated,7,2,80,99) &&
          !localVehicleObservation(seated,7,2,80,2101), "vehicle observation rejects other worlds and stale samples");
    seated.values[GameplayObservation::inVehicle]=0;
    check(localVehicleObservation(seated,7,2,80,150)==LocalVehicleObservation{false,0}, "on foot clears model");
    seated.known=0;
    check(!localVehicleObservation(seated,7,2,80,150), "unknown occupancy differs from on foot");
    using Seat=VehicleSeatObservation;
    RecordChannel<Seat> seatPublisher;
    check(seatPublisher.open(pid,true),"vehicle seat publisher");
    const auto seatTime=GetTickCount64();
    RecordChannel<AppearanceObservation> looks;
    check(looks.open(pid,true),"appearance publisher");
    AppearanceObservation look{1,pid,2,9,7,seatTime,0x6B13B6B43F959856ull,0,{0,0,0}}, sampled{};
    check(looks.transfer(look,true) && readAppearance(pid,7,2,seatTime,&sampled) &&
          sampled.known==9 && sampled.model==look.model && sampled.states[0]==0 && sampled.outfit==0,
          "checked zero outfit and kit survive IPC distinctly from two unread slots");
    check(!readAppearance(pid,7,3,seatTime,&sampled) && !readAppearance(pid,8,2,seatTime,&sampled) &&
          !look.current(pid+1,7,2,0,seatTime) && !look.current(pid,7,2,seatTime+1,seatTime) &&
          !look.current(pid,7,2,0,seatTime+2001),"appearance must belong to the current actor interval and session");
    RecordChannel<OwnedAppearanceList> ownedPublisher;
    check(ownedPublisher.open(pid,true),"owned wardrobe publisher");
    RemoteIdentity identity{1,23,4,5};
    OwnedAppearanceList owned{1,pid,2,2,7,seatTime}, received{};
    owned.entries[0]={{1,22,4,5},39,look};
    owned.entries[0].look.interval=1;
    owned.entries[1]={identity,40,look};
    check(ownedPublisher.transfer(owned,true) && readOwnedAppearances(pid,7,2,&received) && received.count==1 &&
          received.find(identity,40) && received.entries[0].look.known==9 &&
          !received.find(identity,39) && !received.find({1,23,4,6},40) && !readOwnedAppearances(pid,8,2,&received),
          "select only the current owner, replica generation, world and ticket");
    owned.entries[1].ticket=41;
    check(ownedPublisher.transfer(owned,true) && readOwnedAppearances(pid,7,2,&received) &&
          !received.find(identity,40) && received.find(identity,41),"recreation invalidates old wardrobe ticket");
    owned.count=0;
    check(ownedPublisher.transfer(owned,true) && readOwnedAppearances(pid,7,2,&received) && !received.find(identity,41),
          "retired replica has no wardrobe readback");
    look={};
    check(looks.transfer(look,true) && !readAppearance(pid,7,2,0,&sampled),"revocation clears appearance");
    Seat seat{1,pid,2,Seat::State::occupied,7,seatTime,0x65A46D35B8A9CFADull,-1,1}, readSeat{};
    check(seatPublisher.transfer(seat,true) && readVehicleSeat(pid,7,2,seatTime,&readSeat) &&
          readSeat.seat==-1 && readSeat.model==seat.model,"driver seat and full model survive IPC");
    seat.seat=0;
    check(seat.current(pid,7,2,seatTime,seatTime),"first passenger valid");
    seat.seat=1;
    check(!seat.current(pid,7,2,seatTime,seatTime),"out-of-range seat rejected");
    seat.seat=Seat::unknownSeat;
    check(seat.current(pid,7,2,seatTime,seatTime),"occupied with unknown seat");
    check(!readVehicleSeat(pid,8,2,seatTime,&readSeat) && !readVehicleSeat(pid,7,3,seatTime,&readSeat) &&
          !seat.current(pid,7,2,seatTime+1,seatTime) && !seat.current(pid,7,2,0,seatTime+2001),
          "seat sample bound to scope, session start and freshness");
    seat.state=Seat::State::onFoot;
    check(!seat.current(pid,7,2,0,seatTime),"exit cannot retain vehicle details");
    seat.model=0; seat.passengers=-1;
    check(seat.current(pid,7,2,0,seatTime),"explicit exit valid");
    seat.state=Seat::State::unknown;
    check(seat.current(pid,7,2,0,seatTime),"explicit unknown valid");
    seat={};
    check(seatPublisher.transfer(seat,true) && !readVehicleSeat(pid,7,2,0,&readSeat),"loss revokes seat");
    GameplayObservation observed{};
    check(game.transfer(sourceGame,true) && readGameplayObservation(pid,&observed) &&
          observed.known==sourceGame.known && observed.values[GameplayObservation::health]==86,"checked health retains availability mask");
    sourceGame.stamp-=3000;
    check(game.transfer(sourceGame,true) && !readGameplayObservation(pid,&observed),"expired gameplay rejected");
    sourceGame={};
    check(game.transfer(sourceGame,true) && !readGameplayObservation(pid,&observed),"world loss clears gameplay");
    MarkerAdapter walking(false,true);
    walking.start();
    check(walking.input(1000).dx==0.15f && walking.input(3000).dx==-0.15f,"visible peer uses walking pace");
    walking.stop();
    ObservationRecord source{};
    source.pid = pid;
    source.epoch = 13;
    source.interval = source.character = 1;
    source.sequence = 17;
    source.captureMs = GetTickCount64();
    source.x = 12.5;
    publish(source); // No receiver yet: never retain the sample for a later connection.
    ObservationRecord copy{};
    {
        ObservationChannel receiver, duplicate;
        check(receiver.open(pid, true) && !duplicate.open(pid, true), "exclusive runtime receiver");
        check(receiver.transfer(copy, false) && !copy.sequence, "replayed offline sample");
        publish(source);
        check(receiver.transfer(copy, false) && copy.sequence == 17 && copy.x == source.x &&
              copy.captureMs == source.captureMs && copy.epoch == source.epoch, "changed capture");
        source.interval = source.character = 0;
        ++source.sequence;
        publish(source);
        check(receiver.transfer(copy, false) && !copy.interval && copy.sequence == 18, "loss not delivered");
    }
    LifecycleCounts counts{}, read{};
    check(!readLifecycleCounts(pid, &read), "missing counters read as zero");
    RecordChannel<LifecycleCounts> publisher;
    counts.version = 1; counts.pid = pid; counts.stamp = GetTickCount64(); counts.running = 4;
    check(publisher.open(pid, true) && publisher.transfer(counts, true) &&
          readLifecycleCounts(pid, &read) && read.running == 4, "resident count readback");
    counts.stamp = 0;
    check(publisher.transfer(counts, true) && !readLifecycleCounts(pid, &read), "expired counters accepted");
    PlacementConfig transform{};
    transform.sx=1; transform.nx=10; transform.ny=20; transform.nz=3;
    transform.scale=2; transform.yaw=90;
    auto posed=transform.native({3,0,180,4});
    check(posed.valid() && std::abs(posed.x-10)<0.001 && std::abs(posed.y-21)<0.001 &&
        posed.z==5 && std::abs(posed.radians+1.57079633)<0.0001,"C007 inverse pose or heading sign");
    RemoteInterest interest{10, 100, 2, 1};
    interest.visible[0] = {3, 5, 6, 8};
    check(interest.validFor(10, 2, 1100) && !interest.validFor(10, 2, 1101) &&
          !interest.validFor(11, 2, 100) && !interest.validFor(10, 1, 100), "stale remote membership");
    interest.count = 2;
    interest.visible[1] = interest.visible[0];
    check(!interest.validFor(10, 2, 100), "duplicate remote membership");
    interest.count = 33;
    check(!interest.validFor(10, 2, 100), "invalid membership count");
    {  // Smooth sync (0.2.43): RemotePlacementV8, the per-pass record with velocity and pose time.
        static_assert(std::is_trivially_copyable_v<RemotePlacementV8> && std::is_standard_layout_v<Vec3f>);
        static_assert(sizeof(RemotePlacementV8) == sizeof(RemotePlacement) + 8 + 32 * 12 + 32 * 8);
        check(std::wstring_view(RemotePlacementV8::channelName) != RemotePlacement::channelName,
              "V8 has its own mailbox: a V7-only game sees no record rather than a different layout");
        RemotePlacementV8 v8{};
        v8.model = 7;
        v8.interest = {10, 100, 2, 1};
        v8.interest.visible[0] = {3, 5, 6, 8};
        v8.poses[0] = {1, 2, 3, 0};
        v8.velocities[0] = {4, 0, 0};
        v8.poseUs[0] = 123;
        check(v8.layout == sizeof(RemotePlacementV8) && v8.validFor(10, 2, 1000), "a current V8 record");
        auto batch = v8;
        check(!batch.appendPose(batch.interest, {3, 7, 6, 8}, {2e7f, 0, 0, 0}) &&
              batch.appendPose(batch.interest, {3, 9, 6, 8}, {5, 2, 3, 0}) &&
              batch.interest.count == 2 && batch.interest.visible[1].entity == 9 &&
              batch.poses[1].x == 5 && batch.poses[0].x == 1 &&
              batch.validFor(10, 2, 1000) && static_cast<RemotePlacement>(batch).validFor(10, 2, 1000),
              "invalid remote cannot freeze its neighbours or shift the next pose");
        batch.interest.count = 32;
        check(!batch.appendPose(batch.interest, {3, 11, 6, 8}, {}) && batch.interest.count == 32,
              "full placement batch cannot overrun");
        RecordChannel<RemotePlacementV8> out;
        HeldChannel<RemotePlacementV8> in;
        RemotePlacementV8 read{};
        check(out.open(pid, true) && out.transfer(v8, true) && in.read(pid, read) && read.validFor(10, 2, 1000) &&
              read.velocities[0].x == 4 && read.poseUs[0] == 123 && read.poses[0].y == 2, "V8 crosses the mailbox whole");
        auto older = v8;
        older.layout = sizeof(RemotePlacement);
        check(!older.validFor(10, 2, 1000), "another layout is refused (nothing shown, never misread)");
        auto wild = v8;
        wild.velocities[0] = {NAN, 0, 0};
        check(!wild.validFor(10, 2, 1000), "a non-finite velocity is refused");
        wild.velocities[0] = {RemotePlacementV8::maxSpeed + 1, 0, 0};
        check(!wild.validFor(10, 2, 1000), "an impossible velocity is refused");
        wild = v8;
        wild.velocities[1] = {NAN, 0, 0};  // beyond count: not read
        check(wild.validFor(10, 2, 1000), "only the listed remotes are checked");
        in.release();
    }
    // 0.2.41.1: the game keeps its side open between ticks (HeldChannel) and lets go on its next pass once the client
    // closed it (HeldChannels::sweep, every loop pass); a new client's create waits for that (openReceiver).
    HeldChannels::sweep();
    ObservationChannel fresh;
    check(fresh.open(pid, true) && fresh.transfer(copy, false) && !copy.epoch, "replayed after reconnect");
}
#endif
void invalid(const Bytes &bytes) {
    try {
        (void)decode(bytes);
    } catch (const std::runtime_error &) {
        return;
    }
    throw std::runtime_error("bad record passed");
}
void codec() {
    Message named{Kind::enter};
    named.playerName = "Player One";
    named.player = 179;
    named.frameId = 12;
    named.frameEpoch = 5;
    check(decode(encode(named)).player == 179 && decode(encode(named)).playerName == named.playerName, "name and spatial extensions coexist");
    auto duplicate = encode(named);
    duplicate.append({2,1,0,'X'});
    invalid(duplicate);
    auto malformed = encode(named);
    malformed.back() = 0;
    invalid(malformed);
    check(!usablePlayerName("bad\nname") && !usablePlayerName(std::string(33, 'a')), "tag boundaries");
    check(playerTagOpacity(.5f,.5f,5) == 1 && playerTagOpacity(.5f,.5f,26) == .5f &&
          playerTagOpacity(.5f,.5f,30) == 0 && playerTagOpacity(.02f,.5f,5) == 0 &&
          playerTagOpacity(NAN,.5f,5) == 0 && playerTagOpacity(.5f,.5f,2,0) == 0 &&
          playerTagOpacity(.5f,.5f,12,10) == 0, "nearby camera-facing tags only");
    Bytes golden(41, 0);
    golden[0] = 1;
    golden[1] = 1;
    golden[25] = 1;
    auto old = decode(golden);
    check(encode(old) == golden && incompatibility(old) == Reason{}, "minor zero fixture");
    old.major = 2;
    check(incompatibility(old) == Reason::version, "incompatible major");
    old.major = 1;
    old.caps = 0;
    check(incompatibility(old) == Reason::capability, "capability");
    old.caps = 1;
    old.inventory = 5;
    check(incompatibility(old) == Reason::inventory, "inventory");
    auto extended = golden;
    extended.append({88, 2, 0, 99, 99});
    check(decode(extended).major == 1, "optional extension");
    extended.pop_back();
    invalid(extended);
    invalid({});
    invalid({255});
    invalid(Bytes(65537, 0));
    for (size_t i = 0; i < golden.size(); ++i)
        invalid(golden.substr(0, i));
    Message pose{Kind::pose};
    pose.position.x = std::numeric_limits<float>::infinity();
    invalid(encode(pose));

    // Server content: fetch names a SHA-256, blob carries one piece that lies inside the file.
    Message fetch{Kind::fetch};
    fetch.session = 7;
    fetch.request = 41;
    fetch.offset = 120000;
    fetch.text = std::string(64, 'a');
    const auto f = decode(encode(fetch));
    check(f.kind == Kind::fetch && f.request == 41 && f.offset == 120000 && f.text == fetch.text, "fetch round trip");
    auto badHash = encode(fetch);
    badHash[badHash.size() - 1] = 'G';  // not lower-case hex
    invalid(badHash);
    Message blob{Kind::blob};
    blob.session = 7;
    blob.request = 41;
    blob.total = 200000;
    blob.offset = 180000;
    blob.blob = Bytes(20000, 0x5a);
    const auto b = decode(encode(blob));
    check(b.kind == Kind::blob && b.total == 200000 && b.offset == 180000 && b.blob == blob.blob, "blob round trip");
    auto past = encode(blob);
    past[past.size() - 20000 - 4 - 4] = 0xff;  // offset's low byte: the piece now ends past the file
    invalid(past);
    blob.blob = Bytes(maxBlobBytes + 1, 1);
    blob.total = maxContentFile;
    blob.offset = 0;
    bool refused = false;
    try {
        (void)encode(blob);
    } catch (const std::runtime_error &) {
        refused = true;
    }
    check(refused, "a blob larger than maxBlobBytes is never sent");
    Message busy{Kind::blob};
    busy.session = 7;
    busy.request = 42;
    busy.status = 2;  // a refusal: no piece, offset and total 0 (as the server answers)
    const auto bz = decode(encode(busy));
    check(bz.status == 2 && bz.offset == 0 && bz.total == 0 && bz.blob.empty(), "a refused fetch answer encodes and decodes");
    check(sixm::content::validComponent("main.js") && !sixm::content::validComponent("con.js") && !sixm::content::validComponent("AUX") &&
              !sixm::content::validComponent("com3.css") && !sixm::content::validComponent("page.") && sixm::content::validComponent("console.js"),
          "page file names refuse Windows device names and a trailing dot");
    check(compat::capabilityBit("sixm-0.2.39") == lookCapability && compat::describe(lookCapability) == "sixm-0.2.39", "the 0.2.39 capability has a name");
}
void sharedWorld() {
    Message m{Kind::intent};
    World world(20, {100, -40, 0, 7});
    auto a = world.reserve(), b = world.reserve();
    world.join(a);
    world.join(b);
    m.session = a.session;
    m.entity = a.entity;
    m.grant = a.version;
    m.sequence = 1;
    m.motion = {0, 0, 45, 1};
    m.frameId = 42;
    m.frameEpoch = 19;
    auto decoded = decode(encode(m));
    check(decoded.motion.dz == 1 && decoded.frameId == 42 && decoded.frameEpoch == 19, "3D intent codec");
    check(world.intent(a, decoded), "vertical intent");
    check(world.markers.at(a.entity).speedMps == 0, "unapplied intent counted as motion");
    world.step();
    auto p = world.markers.at(a.entity).pose;
    check(p.z == 7.5f && p.x == 100 && p.y == -40 && p.heading == 45, "authoritative absolute pose");
    m.sequence++;
    m.motion.dx = 1;
    check(!world.intent(a, m), "diagonal speed limit");
    m.kind = Kind::pose;
    m.position = p;
    auto bytes = encode(m);
    check(decode(bytes).position.z == 7.5f, "snapshot elevation");
    m.frameId = 0;
    auto legacy = encode(m);
    check(bytes.substr(0, legacy.size()) == legacy && decode(legacy).position.z == 0, "legacy projection");
    invalid(bytes + bytes.substr(legacy.size()));
    bytes.pop_back();
    invalid(bytes);
    View view;
    auto records = world.observe(b, view, false);
    check(view.visible.contains(a.entity), "nearby entity absent");
    world.markers.at(a.entity).pose.z += 61;
    records = world.observe(b, view, true);
    check(!view.visible.contains(a.entity), "vertical scope exit");
    world.markers.at(a.entity).pose.z -= 61;
    world.observe(b,view,false);
    check(view.visible.contains(a.entity), "vertical reentry");
    check(world.markers.at(a.entity).speedMps == 10, "missing applied vertical speed");
    for (unsigned i = 0; i < world.hz; ++i) world.step();
    check(world.markers.at(a.entity).speedMps == 0, "expired input still moving");
}
void jumpAuthority() {
    World world(20);
    const auto actor=world.reserve(), other=world.reserve();
    world.join(actor); world.join(other);
    world.step();
    Message intent{Kind::intent};
    intent.session=actor.session; intent.entity=actor.entity; intent.grant=actor.version;
    intent.sequence=1; intent.jump=1;
    auto decoded=decode(encode(intent));
    check(decoded.jump==1 && !world.intent(other,decoded),"foreign jump denied");
    check(world.intent(actor,decoded) && world.markers.at(actor.entity).lastJumpTick==1,"owned jump stamped by server");
    world.step(); ++decoded.sequence;
    check(world.intent(actor,decoded) && world.markers.at(actor.entity).lastJumpTick==1,"jump cooldown");
    for(int i=0;i<20;++i) world.step();
    ++decoded.sequence;
    check(world.intent(actor,decoded) && world.markers.at(actor.entity).lastJumpTick==world.tick,"later jump permitted");
    Message pose{Kind::pose}; pose.tick=world.tick; pose.jump=pose.tick;
    check(decode(encode(pose)).jump==world.tick,"replicated jump tick");
    struct JumpObserver : MarkerAdapter {
        unsigned calls{};
        void presentJump(Handle,Id) override { ++calls; }
    } observer;
    observer.start();
    Replicas replicas(observer,1);
    Message enter{Kind::enter}; enter.session=1; enter.entity=2; enter.generation=3; enter.tick=5;
    replicas.apply(enter);
    Message snapshot=enter; snapshot.kind=Kind::pose; snapshot.tick=6; snapshot.jump=4;
    replicas.apply(snapshot);
    check(observer.calls==0,"scope entry cannot replay earlier jump");
    snapshot.tick=8; snapshot.jump=7; replicas.apply(snapshot);
    ++snapshot.tick; replicas.apply(snapshot);
    replicas.render(9);
    check(observer.calls==1,"one animation per server event across duplicate snapshots");
    snapshot.generation++; snapshot.tick++; snapshot.jump=snapshot.tick; replicas.apply(snapshot);
    replicas.render(snapshot.tick);
    check(observer.calls==1,"stale identity cannot trigger animation");
    auto bytes=encode(intent);
    auto tail=bytes.substr(bytes.size()-11);
    invalid(bytes+tail);
    bytes.back()=1; invalid(bytes);
}
void authority() {
    jumpAuthority();
    World w(20);
    auto a = w.reserve(), b = w.reserve();
    w.join(a);
    w.join(b);
    Message m{Kind::intent};
    m.entity = a.entity;
    m.session = a.session;
    m.sequence = 1;
    m.grant = a.version;
    m.motion = {1, 0, 90};
    auto bad = m;
    bad.entity = b.entity;
    check(!w.intent(a, bad), "foreign marker");
    bad = m;
    bad.session = b.session;
    check(!w.intent(a, bad), "session");
    bad = m;
    bad.grant++;
    check(!w.intent(a, bad), "grant");
    bad = m;
    bad.motion.dx = std::numeric_limits<float>::quiet_NaN();
    check(!w.intent(a, decode(encode(bad))), "nonfinite intent");
    bad = m;
    bad.motion.dy = 1;
    check(!w.intent(a, bad), "speed");
    w.step();
    check(w.markers.at(a.entity).pose.x == 0 && w.markers.at(b.entity).pose.x == 0,
          "unauthorised mutation");
    check(w.intent(a, m), "valid intent");
    bad = m;
    bad.motion = {-1, 0, -90};
    check(!w.intent(a, bad), "duplicate");
    w.step();
    check(w.markers.at(a.entity).pose.x == 0.5f && w.markers.at(a.entity).pose.heading == 90 &&
              w.markers.at(b.entity).pose.x == 0,
          "bounded authoritative motion");
    for (int i = 0; i < 10; ++i)
        w.step();
    auto x = w.markers.at(a.entity).pose.x;
    w.step();
    check(w.markers.at(a.entity).pose.x == x, "stale intent");
}
void scope() {
    World w(20);
    auto a = w.reserve(), b = w.reserve();
    w.join(a);
    w.join(b);
    MarkerAdapter adapter;
    adapter.start();
    Replicas replica(adapter, a.session);
    View v;
    auto move = [&](float x) {
        w.markers.at(b.entity).pose.x = x;
        return w.observe(a, v, false);
    };
    auto first = move(49);
    check(first.size() == 2, "initial scope");
    for (auto m : first)
        replica.apply(m);
    auto stale = first.back();
    stale.kind = Kind::pose;
    stale.tick = 999;
    stale.position.x = -99;
    check(move(55).empty(), "hysteresis");
    auto leave = move(61);
    check(leave.size() == 1 && leave[0].kind == Kind::leaveScope, "scope exit");
    replica.apply(leave[0]);
    replica.apply(stale);
    check(replica.visible().size() == 1, "resurrection after exit");
    auto enter = move(49);
    check(enter.size() == 1 && enter[0].generation != stale.generation, "new visibility generation");
    replica.apply(enter[0]);
    replica.apply(stale);
    replica.render(1000);
    check(adapter.bindings().at(replica.visible().at(b.entity).handle).x == 49, "stale update");
    w.markers.at(b.entity).instance="private:1";
    auto isolated=move(49);
    check(isolated.size()==1 && isolated[0].kind==Kind::leaveScope,"room change retires nearby avatar");
    w.markers.at(b.entity).instance.clear();
    auto restored=move(49);
    check(restored.size()==1 && restored[0].generation>enter[0].generation,"room reentry creates a fresh generation");
    replica.apply(isolated[0]);
    replica.apply(restored[0]);
    w.depart(b);
    auto gone = w.observe(a, v, false);
    check(gone.size() == 1 && gone[0].kind == Kind::destroy, "destroy");
    replica.apply(gone[0]);
    replica.apply(stale);
    check(replica.visible().size() == 1, "destroy resurrection");
}
// Spectate (online.chat): a viewer's interest follows the spectated entity, its own entity stays in scope, and it falls
// back to its own surroundings when that entity leaves or is in another instance.
void spectateFocus() {
    World w(20);
    auto a = w.reserve(), b = w.reserve(), c = w.reserve();
    w.join(a);
    w.join(b);
    w.join(c);
    w.markers.at(b.entity).pose.x = 2000;  // far away
    w.markers.at(c.entity).pose.x = 10;    // beside the viewer
    View v;
    auto has = [&](Id e) { return v.visible.contains(e); };
    w.observe(a, v, false);
    check(has(a.entity) && has(c.entity) && !has(b.entity), "own surroundings first");
    v.focus = b.entity;
    check(w.following(a, v), "following the spectated entity");
    auto moved = w.observe(a, v, false);
    check(has(b.entity) && has(a.entity) && !has(c.entity), "the spectated player's surroundings; the viewer stays in scope");
    check(std::any_of(moved.begin(), moved.end(), [&](const Message &m) { return m.kind == Kind::enter && m.entity == b.entity; }) &&
              std::any_of(moved.begin(), moved.end(), [&](const Message &m) { return m.kind == Kind::leaveScope && m.entity == c.entity; }),
          "the far player enters, the near one leaves");
    check(w.interestOrigin(a, v).x == 2000, "the origin is the spectated player");
    w.markers.at(b.entity).instance = "private:1";
    check(!w.following(a, v) && w.interestOrigin(a, v).x == 0, "another instance: back to the viewer's own");
    w.markers.at(b.entity).instance.clear();
    w.depart(b);
    w.observe(a, v, false);
    check(!w.following(a, v) && has(c.entity) && has(a.entity), "the spectated player left: back to the viewer's own surroundings");
    v.focus = a.entity;
    check(!w.following(a, v), "spectating yourself is no focus");
}
// 0.2.41.1: between the 10 Hz snapshots, the viewer's own entity, the spectated one and the nearest others are sent
// too; a crowd beyond fullRateSlots and far or controlled vehicles keep the snapshot rate.
void replicationRate() {
    World w(20);
    auto a = w.reserve(), b = w.reserve(), c = w.reserve(), d = w.reserve();
    for (auto g : {a, b, c, d}) w.join(g);
    w.markers.at(b.entity).pose.x = 10;
    w.markers.at(c.entity).pose.x = 30;
    w.markers.at(d.entity).pose.x = 45;
    View v;
    auto poses = [](const std::vector<Message> &out) {
        std::set<Id> ids;
        for (const auto &m : out)
            if (m.kind == Kind::pose) ids.insert(m.entity);
        return ids;
    };
    check(w.observe(a, v, false).size() == 4, "all four enter");
    check(poses(w.observe(a, v, false)).empty(), "no full rate: nothing between snapshots (as before)");
    check(poses(w.observe(a, v, true)) == std::set<Id>{a.entity, b.entity, c.entity, d.entity}, "a snapshot carries everyone");
    check(poses(w.observe(a, v, false, 16)) == std::set<Id>{a.entity, b.entity, c.entity, d.entity}, "a small group: everyone at full rate");
    check(poses(w.observe(a, v, false, 1)) == std::set<Id>{a.entity, b.entity}, "a crowd: self and the nearest at full rate");
    v.focus = d.entity;  // spectating d: its surroundings are the origin, and d itself is always at full rate
    check(poses(w.observe(a, v, false, 1)).contains(d.entity) && poses(w.observe(a, v, false, 1)).contains(a.entity),
          "the spectated player and the viewer at full rate");

    VehicleWorld vw(400, 440);
    Id nextEntity = 100;
    auto allocate = [&] { return nextEntity++; };
    auto canControl = [](Id s) { return s == 7; };
    SpawnedVehicle nearCar{"near", 1, 0x1ull, {{100, 0, 0, 0}, {}}, "world", 0, {}};
    SpawnedVehicle farCar{"far", 2, 0x2ull, {{300, 0, 0, 0}, {}}, "world", 0, {}};
    SpawnedVehicle ownCar{"own", 3, 0x3ull, {{5, 0, 0, 0}, {}}, "world", 7, {7}};
    vw.sync({nearCar, farCar, ownCar}, allocate, canControl, 1);
    VehicleScope scope;
    check(vw.observe(7, {0, 0, 0, 0}, "world", scope, true, 1).size() == 3, "three vehicles enter");
    nearCar.sample.pose.x += 1;
    farCar.sample.pose.x += 1;
    ownCar.sample.pose.x += 1;
    vw.sync({nearCar, farCar, ownCar}, allocate, canControl, 2);
    auto moved = [&](const std::vector<Message> &out) {
        std::set<Id> ids;
        for (const auto &m : out)
            if (m.kind == Kind::pose) ids.insert(m.vehicleSpawn ? m.vehicleSpawn : m.entity);
        return ids;
    };
    check(moved(vw.observe(7, {0, 0, 0, 0}, "world", scope, false, 2)).empty(), "no full rate: vehicles wait for the snapshot (as before)");
    const auto fast = vw.observe(7, {0, 0, 0, 0}, "world", scope, false, 2, 150);
    check(fast.size() == 1 && fast[0].kind == Kind::pose && fast[0].entity == 100, "full rate: only the nearby car that moved");
    check(vw.observe(7, {0, 0, 0, 0}, "world", scope, false, 2, 150).empty(), "and only once per change");
    const auto snapshot = moved(vw.observe(7, {0, 0, 0, 0}, "world", scope, true, 2, 150));
    check(snapshot == std::set<Id>{101, 102}, "the snapshot brings the far car and the car the viewer drives");
}
// Smooth sync (0.2.43, step 2): every presentation pass hands each remote's pose on with the velocity of the drawn
// track there, in world units per second, then calls replicasPresented once.
struct MovingMarker final : MarkerAdapter {
    std::map<Handle, Velocity> velocity;
    unsigned passes{}, moved{};
    void presentMoving(Handle h, Pose p, Velocity v) override {
        ++moved;
        velocity[h] = v;
        MarkerAdapter::present(h, p);
    }
    void replicasPresented() override { ++passes; }
};
void interpolationVelocity() {
    MovingMarker a;
    a.start();
    Replicas r(a, 1, 20);  // 20 ticks a second
    Message m{Kind::enter};
    m.session = m.entity = m.generation = 1;
    m.tick = 10;
    m.position = {0, 0, 90, 0};
    r.apply(m);
    r.render(9);
    check(a.passes == 1 && a.moved == 1 && a.velocity.begin()->second.x == 0, "before the first snapshot: held, still");
    m.kind = Kind::pose;
    m.tick = 12; m.position = {1, -.5f, 90, .25f}; r.apply(m);  // 1 m in 2 ticks (100 ms): 10 m/s
    r.render(11);
    auto v = a.velocity.begin()->second;
    check(std::abs(v.x - 10) < 1e-4f && std::abs(v.y + 5) < 1e-4f && std::abs(v.z - 2.5f) < 1e-4f,
          "between snapshots: the segment's velocity per second (x, y and z)");
    check(a.passes == 2 && a.moved == 2, "one replicasPresented per pass, after the remotes");
    r.render(12);
    check(std::abs(a.velocity.begin()->second.x - 10) < 1e-4f,
          "render exactly on the newest snapshot keeps the last segment velocity");
    m.tick = 14; m.position = {1, -.5f, 90, .25f}; r.apply(m);  // stopped
    r.render(12);
    check(a.velocity.begin()->second.x == 0, "a buffered stop wins over the previous velocity at the boundary");
    r.render(13.5);
    v = a.velocity.begin()->second;
    check(v.x == 0 && v.y == 0 && v.z == 0, "a stop (two equal snapshots): zero velocity");
    m.tick = 16; m.position = {2, -.5f, 90, .25f}; r.apply(m);
    r.render(14);
    check(std::abs(a.velocity.begin()->second.x - 10) < 1e-4f,
          "render exactly on a buffered segment start gives the upcoming stride");
    r.render(17);  // late: dead reckoning at the last segment's velocity
    v = a.velocity.begin()->second;
    check(std::abs(v.x - 10) < 1e-4f && v.y == 0, "dead reckoning keeps the last velocity");
    r.render(16 + maxReckonTicks + .5);
    v = a.velocity.begin()->second;
    check(v.x == 0 && v.y == 0 && v.z == 0, "held past the reckoning limit: zero velocity");
    m.teleport = 1; m.tick = 30; m.position = {500, 0, 90, 0}; r.apply(m);
    r.render(31);
    v = a.velocity.begin()->second;
    check(a.bindings().begin()->second.x == 500 && v.x == 0, "a teleport: no velocity from the jump");

    m.teleport = 0; m.hasPlayerSample = true; m.tick = 32; m.position.x = 501;
    m.playerSample.velocity = {4, 0, 0}; r.apply(m);
    r.render(34, 2000);  // a short prediction before the world is lost
    a.loseWorld();
    a.loadWorld();
    m.tick = 35; m.position.x = 504; r.apply(m);
    r.render(35, 2050);
    const auto rebound = r.visible().at(m.entity).handle;
    check(std::abs(a.bindings().at(rebound).x - 504) < 1e-4f, "no stale prediction correction after a world reload");
    check(a.velocity.contains(rebound) && a.velocity.at(rebound).x == 4,
          "recreated player gets movement on its first presentation");
}
void interpolation() {
    MarkerAdapter a;
    a.start();
    Replicas r(a, 1);
    Message m{Kind::enter};
    m.session = m.entity = m.generation = 1;
    m.position.heading = 170;
    m.playerName = "Alex";
    r.apply(m);
    check(r.visible().at(1).playerName == "Alex", "name bound to replica");
    auto staleName = m;
    staleName.kind = Kind::pose;
    staleName.generation++;
    staleName.tick = 11;
    staleName.playerName = "Other";
    r.apply(staleName);
    check(r.visible().at(1).playerName == "Alex", "name isolated by generation");
    m.kind = Kind::pose;
    m.tick = 2;
    m.position = {2, 0, -170};
    r.apply(m);
    r.render(1);
    auto p = a.bindings().begin()->second;
    check(std::abs(p.x - 1) < 0.001f && std::abs(std::abs(p.heading) - 180) < 0.001f,
          "midpoint and shortest arc");
    m.teleport = 1;
    m.position.x = 100;
    m.tick = 4;
    r.apply(m);
    r.render(3);
    check(a.bindings().begin()->second.x == 100, "teleport");
    // 0.2.41: a late snapshot is a short dead reckoning, not a stop; a stop (two equal snapshots) does not drift.
    m.teleport = 0;
    m.tick = 6; m.position.x = 101; r.apply(m);
    r.render(6);
    r.render(7.5);
    check(std::abs(a.bindings().begin()->second.x - 101.75f) < 1e-3f, "late snapshot: carried on at the last velocity");
    r.render(20);
    check(std::abs(a.bindings().begin()->second.x - 102.5f) < 1e-3f, "dead reckoning ends after 150 ms");
    m.tick = 22; m.position.x = 101; r.apply(m);
    r.render(21);
    m.tick = 24; r.apply(m);
    r.render(26);
    check(a.bindings().begin()->second.x == 101, "a stopped player stays where it stopped");
    m.tick = 40; m.position.x = 200; r.apply(m);  // 16 ticks after the last: a gap, never reckoned from
    r.render(43);
    check(a.bindings().begin()->second.x == 200, "no dead reckoning across a gap");
    interpolationVelocity();
}
void renderClock() {
    // 20 Hz ticks, a snapshot every 2 ticks (100 ms), arrivals 150 ms late with +-40 ms of jitter.
    RenderClock c;
    const unsigned hz = 20;
    std::uint64_t seed = 7;
    auto noise = [&] { seed = seed * 6364136223846793005ull + 1442695040888963407ull; return int(seed >> 33) % 81 - 40; };
    std::vector<std::pair<std::uint64_t, Id>> arrivals;  // (arrival ms, tick)
    for (Id tick = 2; tick <= 400; tick += 2) arrivals.push_back({tick * 50 + 150 + noise(), tick});
    std::sort(arrivals.begin(), arrivals.end());
    std::size_t next = 0;
    Id newest = 0;
    double last = 0, minStep = 1e9, maxStep = 0, starved = 0, over = 0;
    for (std::uint64_t now = 200; now <= 20000; now += 40) {  // a 25 fps game
        while (next < arrivals.size() && arrivals[next].first <= now) {
            c.observe(arrivals[next].second, now, hz);
            newest = std::max(newest, arrivals[next].second);
            ++next;
        }
        if (!c.started) continue;
        const double t = c.advance(now, 100, hz);
        if (now > 3000) {
            minStep = std::min(minStep, t - last);
            maxStep = std::max(maxStep, t - last);
            if (t > double(newest)) ++starved;
            over = std::max(over, t - double(newest));
        }
        last = t;
    }
    // 40 ms = 0.8 ticks per frame: the drawn tick runs smoothly (within the 15% slew), never back, never past the data.
    check(minStep >= .8 * .85 - 1e-9 && maxStep <= .8 * 1.15 + 1e-9, "render tick advances smoothly at every frame");
    // 450 frames: the drawn tick passes the newest snapshot at most now and then, and then by less than the dead
    // reckoning covers (maxReckonTicks).
    check(starved <= 5 && over < maxReckonTicks, "the adaptive delay keeps the drawn tick inside the received snapshots");
    check(c.delayMs(100, hz) >= 100 && c.delayMs(100, hz) <= RenderClock::maxDelayMs, "the delay adapts within its bounds");
    check(c.snaps == 0, "no snaps in steady play");
    RenderClock quiet;
    for (Id tick = 2; tick <= 200; tick += 2) quiet.observe(tick, tick * 50 + 60, hz);
    check(quiet.delayMs(100, hz) <= 125, "a steady connection keeps the delay near one snapshot interval");
    const double before = quiet.advance(10060, 100, hz);
    const double after = quiet.advance(30060, 100, hz);  // a 20 s stall: snaps ahead, never back
    check(after > before && quiet.snaps == 1, "a long stall snaps forward");
}
void remoteLease() {
    using State = larp::ResidentPedState;
    // ViceHook sdk/inc/main.h: enum class VhPedState : uint32_t { absent, reserved, submitted, owned, retiring }.
    check(uint32_t(State::absent) == 0 && uint32_t(State::reserved) == 1 && uint32_t(State::submitted) == 2 &&
          uint32_t(State::owned) == 3 && uint32_t(State::retiring) == 4, "resident ped states match ViceHook's VhPedState");
    check(!larp::residentPedLost(uint32_t(State::submitted)), "a creation still in flight keeps its lease");
    check(!larp::residentPedLost(uint32_t(State::owned)), "an owned character keeps its lease");
    // VODKA 0.2.40: creation outlived the 600-tick timeout; the late ped was destroyed and the slot erased.
    check(larp::residentPedLost(uint32_t(State::retiring)), "a timed-out or vanished creation releases its lease");
    check(larp::residentPedLost(uint32_t(State::absent)), "an erased slot releases its lease");
    check(larp::residentPedLost(uint32_t(State::reserved)), "a submitted lease back at reserved is not trusted");
    check(larp::residentPedLost(99), "an unknown state releases its lease");
    // 0.2.41.1 ("players are invisible unless I spectate them"): the visibility repair was tried once per lease.
    larp::RemoteRepair repair;
    check(!repair.due(false, 100), "a visible replica needs no repair");
    check(repair.due(true, 200) && !repair.due(true, 1199) && repair.due(true, 1200), "a hidden replica is repaired again every second");
    for (uint64_t t = 2200; repair.count < larp::RemoteRepair::fastTries; t += 1000) repair.due(true, t);
    const uint64_t slow = repair.next;
    check(!repair.due(true, slow - 1) && repair.due(true, slow) && repair.next == slow + larp::RemoteRepair::slowEveryMs,
          "after ten tries it slows to every 5 s");
    // One refused drive command froze the replica for the rest of its lease.
    larp::DriveBackoff drive;
    check(drive.ready(0), "a fresh lease drives");
    check(drive.failed(1000) == 250 && !drive.ready(1249) && drive.ready(1250), "a refusal is retried after 250 ms");
    check(drive.failed(1250) == 500 && drive.failed(1750) == 1000 && drive.failed(2750) == 2000 && drive.failed(4750) == 4000 &&
          drive.failed(8750) == 4000, "the back-off doubles up to 4 s");
    drive.succeeded();
    check(drive.ready(8751) && drive.failed(9000) == 250, "an accepted command resets it");
    // 0.2.43 fix: a replica stays invisible until dressed (at most 3 s), never hidden again once shown.
    larp::DressHold hold;
    check(hold.hidden(false, 1000) && hold.hidden(false, 3999), "an undressed new replica stays hidden");
    check(!hold.hidden(false, 4000), "shown after 3 s even when not dressed (no outfit known, a slow dressing)");
    check(!hold.hidden(false, 4100), "and stays shown");
    larp::DressHold quick;
    check(quick.hidden(false, 50) && !quick.hidden(true, 500) && !quick.hidden(false, 600), "dressed: shown at once, never hidden again");
    quick.reset();
    check(quick.hidden(false, 9000), "a new body is held again");
    // Review fix 13: a replica unseen for a pass (rescan pause, no ped for a moment) keeps its hold (and stays shown).
    check(!larp::DressHold::forget(1000, 1500) && !larp::DressHold::forget(1000, 1000 + larp::DressHold::forgetMs),
          "an unresolved pass or a few seconds: the hold is kept (not hidden again for up to 3 s)");
    check(larp::DressHold::forget(1000, 1001 + larp::DressHold::forgetMs) && !larp::DressHold::forget(5000, 1000),
          "forgotten 10 s after it was last seen");
}
void remoteLifecycle() {
    MarkerAdapter adapter;
    adapter.start();
    Message enter{Kind::enter};
    enter.session = 4;
    enter.entity = 8;
    enter.generation = 1;
    enter.position = {14, 25, 170};
    {
        enter.tick = 1;
        Replicas replicas(adapter, enter.session);
        replicas.apply(enter);
        auto first = replicas.visible().at(8).handle;
        replicas.apply(enter);
        check(adapter.bindings().size() == 1 && replicas.visible().at(8).handle == first, "duplicate spawn");
        auto move = enter;
        move.kind = Kind::pose;
        move.tick = 3;
        move.position = {18, 19, -170, 6};
        replicas.apply(move);
        replicas.render(2);
        auto p = adapter.bindings().at(first);
        check(p.x == 16 && p.y == 22 && p.z == 3 && std::abs(p.heading) == 180, "remote XYZ and shortest heading arc");
        adapter.loseWorld();
        replicas.render(2);
        check(adapter.bindings().empty(), "expired world retained a remote");
        adapter.loadWorld();
        replicas.render(2);
        auto rebuilt = replicas.visible().at(8).handle;
        check(rebuilt.world != first.world && adapter.bindings().at(rebuilt).y == 19, "fresh world handle");
        auto leave = enter;
        leave.kind = Kind::leaveScope;
        replicas.apply(decode(encode(leave)));
        replicas.apply(enter);
        replicas.apply(move);
        check(replicas.visible().empty() && adapter.bindings().empty(), "retired generation resurrected");
        auto reentry = enter;
        ++reentry.generation;
        replicas.apply(reentry);
        leave.kind = Kind::destroy;
        replicas.apply(leave);
        check(replicas.visible().at(8).generation == 2, "stale removal affected new owner");
        leave.generation = 2;
        replicas.apply(leave);
        replicas.apply(reentry);
        check(adapter.bindings().empty(), "destroyed remote resurrected");
        ++reentry.generation;
        reentry.tick = 3;
        replicas.apply(reentry);
        enter.entity = 9;
        replicas.apply(enter);
        check(replicas.visible().size() == 1, "late entry survived lifecycle tick advance");
    }
    check(adapter.bindings().empty(), "disconnect leaked a remote");
}
void recovery() {
    World w(20);
    auto viewer = w.reserve(), mover = w.reserve();
    w.join(viewer);
    w.join(mover);
    MarkerAdapter adapter;
    adapter.start();
    Replicas r(adapter, viewer.session);
    View v;
    for (auto m : w.observe(viewer, v, false))
        r.apply(m);
    std::vector<std::pair<Id, Message>> delayed;
    unsigned sent = 0, survived = 0, dropped = 0, held = 0;
    Id elapsed = 999;
    for (Id t = 1; t <= 52; ++t) {
        Message input{Kind::intent};
        input.session = mover.session;
        input.entity = mover.entity;
        input.grant = 1;
        input.sequence = t;
        input.stamp = t * 50;
        input.motion = {t <= 40 ? 1.f : 0.f, 0, 90};
        check(w.intent(mover, input), "movement");
        w.step();
        for (auto m : w.observe(viewer, v, t % 2 == 0)) {
            if (m.entity != mover.entity)
                continue;
            if (t <= 40) {
                if (++sent % 10 == 0) {
                    ++dropped;
                    continue;
                }
                if (++survived % 7 == 0) {
                    delayed.emplace_back(t + 5, m);
                    ++held;
                    continue;
                }
            }
            r.apply(decode(encode(m)));
        }
        std::erase_if(delayed, [&](const auto &entry) {
            if (entry.first > t)
                return false;
            r.apply(entry.second);
            return true;
        });
        r.render(double(t) - 4);
        auto pose = adapter.bindings().at(r.visible().at(mover.entity).handle);
        if (t > 40 && std::abs(pose.x - w.markers.at(mover.entity).pose.x) < 0.001f)
            elapsed = std::min(elapsed, (t - 40) * 50);
    }
    check(dropped == 2 && held == 2 && delayed.empty() && elapsed <= 500, "recovery deadline");
    std::cout << "scenario=001 drops=" << dropped << " delays=" << held << " convergence_ms=" << elapsed
              << '\n';
}
void adapterTest() {
    for (bool limited : {false, true}) {
        MarkerAdapter a(limited);
        a.start();
        check(a.describe().major == adapterMajor, "adapter version");
        if (limited) {
            bool failed = false;
            try {
                a.create({});
            } catch (const std::runtime_error &) {
                failed = true;
            }
            check(failed && a.bindings().empty(), "limited adapter failure");
        } else {
            auto h = a.create({});
            a.retire(h);
            a.retire(h);
            auto fresh = a.create({});
            a.present(h, {99, 0, 0});
            check(a.bindings().at(fresh).x == 0, "retired handle");
        }
        a.stop();
        a.stop();
        check(a.bindings().empty(), "stop leaked handles");
    }
}
void framing() {
    net::Runtime runtime;
    auto listener = net::listen(0);
    auto client = net::connect(net::port(listener));
    auto accepted = net::accept(listener);
    check(accepted.has_value(), "loopback accept");
    net::Stream receiver(std::move(*accepted));
    auto sendBytes = [&](const Bytes &bytes) {
        check(::send(client.fd, reinterpret_cast<const char *>(bytes.data()),
                     static_cast<int>(bytes.size()), 0) == static_cast<int>(bytes.size()),
              "fixture send");
    };
    sendBytes({3, 0});
    check(receiver.receive().empty(), "partial prefix");
    sendBytes({0, 0, 42});
    check(receiver.receive().empty(), "partial payload");
    sendBytes({43, 44, 1, 0, 0, 0, 99});
    std::vector<Bytes> frames;
    auto end = millis() + 2000;
    while (frames.size() < 2 && millis() < end) {
        auto batch = receiver.receive();
        frames.insert(frames.end(), batch.begin(), batch.end());
    }
    check(frames == std::vector<Bytes>{{42, 43, 44}, {99}}, "fragmented/coalesced framing");
    sendBytes({2, 0, 0, 0, 66});
    shutdown(client.fd, SD_SEND);
    bool rejected = false;
    while (!rejected && millis() < end) {
        try {
            receiver.receive();
        } catch (const std::runtime_error &) {
            rejected = true;
        }
    }
    check(rejected, "truncated stream");
}
// 0.2.41.1: queued frames leave in one write; a pose still queued is replaced, one already in the write buffer is not.
void batchedFlush() {
    net::Runtime runtime;
    auto listener = net::listen(0);
    net::Stream sender(net::connect(net::port(listener)));
    auto accepted = net::accept(listener);
    check(accepted.has_value(), "loopback accept");
    net::Stream receiver(std::move(*accepted));
    net::RecordCounts counts;
    for (unsigned char i = 1; i <= 5; ++i)
        sender.enqueue(Bytes{i, i}, i == 3 ? 0 : 40);  // keyed frames 1, 2 then a barrier (3) then 4, 5
    check(sender.queuedRecords() == 3, "keyed frames before the barrier collapse; 4 replaces nothing past it, 5 replaces 4");
    sender.flush(&counts);
    check(sender.drained() && counts.messages == 3 && counts.writes == 1, "three frames in one write");
    sender.enqueue(Bytes(20000, 7));
    sender.enqueue(Bytes(20000, 8));
    std::vector<Bytes> frames;
    auto end = millis() + 2000;
    while (frames.size() < 5 && millis() < end) {
        sender.flush(&counts);
        auto batch = receiver.receive();
        frames.insert(frames.end(), batch.begin(), batch.end());
    }
    check(counts.messages == 5 && counts.writes >= 3, "a batch stays within 16 KiB: one large frame per write");
    check(frames.size() == 5 && frames[0] == Bytes{2, 2} && frames[1] == Bytes{3, 3} && frames[2] == Bytes{5, 5} &&
              frames[3] == Bytes(20000, 7) && frames[4] == Bytes(20000, 8),
          "frames arrive whole and in order");
}
// ---- C013 networked vehicles -------------------------------------------------------------------
Message vehicleEnter() {
    Message m{Kind::enter};
    m.session = 7;
    m.entity = 40;
    m.generation = 2;
    m.tick = 100;
    m.position = {10, 20, 90, 3};
    m.frameId = 12;
    m.frameEpoch = 5;
    m.hasVehicle = true;
    m.vehicle.motion = {4, -2, 15, 0, 0.5f, 30};
    m.vehicleModel = 0x65A46D35B8A9CFADull;
    m.vehicleSpawn = 1800000000000001ull;
    m.vehicleControl = 9;
    return m;
}
void vehicleCodec() {
    {
        using namespace sixm::larp;
        DesiredCar bike{};
        bike.model = flight::donor; bike.controlling = true; bike.riders[0] = 77;
        check(!flight::limit(bike, 77), "ordinary pulsebike");
        bike.flags = (45u << 8) | carAttitude;
        check(flight::limit(bike, 77) == 45 && !flight::limit(bike, 78), "driver only");
        bike.controlling = false;
        check(!flight::limit(bike, 77), "no flight without control");
        bike.controlling = true; bike.model = trialCar;
        check(!flight::limit(bike, 77), "wrong model never flies");
        for (int fps : {15, 30, 60, 144}) {
            flight::Pilot p;
            float z = 0, speed = 0;
            const float dt = 1.f / fps;
            auto advance = [&](flight::Controls in) {
                const auto move = p.step(dt, z, z, 0, 1, speed, 45, in);
                speed = std::hypot(move.x, move.y, move.z);
                check(std::isfinite(speed) && speed <= 45.001f, "bounded flight velocity");
                z += dt * move.z;
                return move;
            };
            check(!advance({1}).active, "flight only after explicit lift");
            flight::Pilot pilot;
            auto start = pilot.step(dt, 2, 2, 0, 1, 0, 45, {0,1,true});
            check(start.active && start.y>0 && start.pitch>0 && start.roll<0 && start.yaw>0 &&
                  start.yaw < .105f, "Ctrl accelerates and pitches up, turn ramps in");
            auto hitch = pilot.step(.32f, 6, 6, 0, 1, 0, 45, {0,1});
            check(hitch.active && hitch.z == 0 && hitch.yaw < .105f, "hover recovers after hitch without a stepped turn");
            auto brake = pilot.step(dt,6,6,0,1,0,45,{0,0,false,false,true});
            check(brake.active && brake.z==0, "braking does not land");
            for (int i = 0; i < fps; ++i) advance({1, 0, true});
            for (int i = 0; i < fps * 2; ++i) advance({1});
            const auto hover = z;
            check(hover > 5 && hover < 13, "lift and hold altitude");
            for (int i = 0; i < fps; ++i) advance({1, 0, false, false, false, true});
            check(speed > 43 && p.charge < .2f, "boost and cooldown");
            for (int i = 0; i < fps * 7; ++i) advance({0, 0, false, false, true, true});
            check(speed < .1f && std::abs(z - hover) < .1f && p.charge == 1, "brake and hover");
            check(advance({0, 1, false, false, false, true}).yaw > 0 && p.charge == 1, "held boost never retriggers");
            for (int i = 0; i < fps * 4; ++i) advance({0, 0, false, true});
            check(!p.flying && z > 0 && z <= .85f, "touchdown hands back physics");
            check(!p.step(10, z, 0, 0, 1, 0, 45, {1, 0, true}).active, "no catch-up after stall");
            check(!p.step(dt, z, NAN, 0, 1, 0, 45, {1, 0, true}).active, "no invalid ground sample");
        }
    }
    auto enter = vehicleEnter();
    {
        auto special = enter;
        special.flightSpeed = 45;
        check(decode(encode(special)).flightSpeed == 45, "flight speed follows the driver grant");
        auto invalid = [](Message m) {
            try { (void)encode(m); } catch (const ProtocolError &) { return true; }
            return false;
        };
        special.flightSpeed = 76;
        check(invalid(special), "flight cap enforced");
        special.flightSpeed = 45; special.vehicleControl = 0;
        check(invalid(special), "no assist without driver control");
    }
    auto back = decode(encode(enter));
    check(back.hasVehicle && back.vehicle.motion == enter.vehicle.motion && back.vehicleModel == enter.vehicleModel &&
              back.vehicleSpawn == enter.vehicleSpawn && back.vehicleControl == 9 && back.position.z == 3,
          "vehicle enter round trip");
    // Tag 5 on enter/pose is 24 bytes (orientation, velocity); on an intent 40 (a full sample).
    Message plain = enter;
    plain.hasVehicle = false;
    plain.vehicleModel = plain.vehicleSpawn = plain.vehicleControl = 0;
    check(encode(enter).size() == encode(plain).size() + 3 + 24 + 3 + 16 + 3 + 8, "enter extension sizes");
    Message intent{Kind::intent};
    intent.session = 7;
    intent.entity = 40;
    intent.grant = 9;
    intent.sequence = 3;
    intent.stamp = 400;
    intent.frameId = 12;
    intent.frameEpoch = 5;
    intent.hasVehicle = true;
    intent.vehicle = {{11, 21, 91, 3.5f}, {1, 2, 3, 4, 5, 6}};
    auto sample = decode(encode(intent));
    check(sample.hasVehicle && sample.vehicle.pose.x == 11 && sample.vehicle.pose.y == 21 && sample.vehicle.pose.z == 3.5f &&
              sample.vehicle.pose.heading == 91 && sample.vehicle.motion.yawRate == 6 && sample.grant == 9,
          "driver sample round trip");
    // Older peers skip what they do not know; this decoder refuses what it knows and finds wrong.
    auto bytes = encode(enter);
    auto duplicateTransform = bytes;
    duplicateTransform.append({5, 24, 0});
    duplicateTransform.append(Bytes(24, 0));
    invalid(duplicateTransform);
    auto wrongLength = encode(plain);
    wrongLength.append({5, 40, 0});
    wrongLength.append(Bytes(40, 0));
    invalid(wrongLength);  // 40 bytes only on an intent
    Message identityOnPose = enter;
    identityOnPose.kind = Kind::pose;
    identityOnPose.vehicleModel = identityOnPose.vehicleSpawn = 0;
    auto withIdentity = encode(identityOnPose);
    withIdentity.append({6, 16, 0});
    withIdentity.append(Bytes(15, 0));
    withIdentity.push_back(1);
    invalid(withIdentity);  // identity only on enter
    auto controlAlone = encode(plain);
    controlAlone.append({7, 8, 0, 1, 0, 0, 0, 0, 0, 0, 0});
    invalid(controlAlone);  // control without a vehicle transform
    auto zeroControl = encode(plain);
    zeroControl.append({7, 8, 0});
    zeroControl.append(Bytes(8, 0));
    invalid(zeroControl);
    Message spawnless = enter;
    spawnless.vehicleSpawn = 0;
    bool refused = false;
    try {
        (void)encode(spawnless);  // a model key without a spawn generation
    } catch (const std::runtime_error &) {
        refused = true;
    }
    check(refused, "identity needs a spawn generation");
    Message tilted = intent;
    tilted.vehicle.motion.pitch = 181;
    refused = false;
    try {
        (void)encode(tilted);
    } catch (const std::runtime_error &) {
        refused = true;
    }
    check(refused, "an out-of-range pitch is not encoded");
    auto rawTilted = encode(intent);
    const float bad = 500;  // pitch is the fifth float of the 40-byte payload
    const auto at = rawTilted.size() - 40 + 16;
    const auto bits = std::bit_cast<uint32_t>(bad);
    for (int i = 0; i < 4; ++i) rawTilted[at + i] = static_cast<unsigned char>(bits >> (8 * i));
    invalid(rawTilted);
    Message distant = intent;
    distant.vehicle.pose.x = std::numeric_limits<float>::infinity();
    refused = false;
    try {
        (void)encode(distant);
    } catch (const std::runtime_error &) {
        refused = true;
    }
    check(refused, "an infinite sample is not encoded");
    // A record without the vehicle tags is what it was before C013.
    check(!decode(encode(plain)).hasVehicle, "plain enter");
}
// A014: tag 8 (compatibility host on hello, failed requirement on reject) and its helpers.
/// 0.2.41.1: "update required" and "the server is restarting" reach players clearly, without breaking older peers.
// Same open places for every player ([world] open_places): adapters/larp/open_places.hpp, the table, and the client's
// world.places event.
void openPlaces() {
    namespace op = larp::open_places;
    // The table: vi-data's hash is the lower-case name's, there are 733 places, all different, none story-gated.
    check(op::hash("LOCATION_247_NAME") == 0x61D03EFEu, "a location's hash is joaat of its lower-case name");
    check(op::count == 733, "733 places");
    std::unordered_set<std::uint32_t> all;
    for (const char *n : op::names) all.insert(op::hash(n));
    check(all.size() == op::count, "every place hash is different");
    for (const char *n : op::storyGated) check(!all.count(op::hash(n)), "a story-gated place is never in the list");

    // A stand-in game: every third place starts closed.
    std::unordered_set<std::uint32_t> closed, initial;
    for (std::size_t i = 0; i < op::count; i += 3) closed.insert(op::hash(op::names[i]));
    initial = closed;
    long calls = 0;
    bool refuse = false;
    const auto isClosed = [&](std::uint32_t h) { ++calls; return refuse ? -1 : closed.count(h) ? 1 : 0; };
    const auto setClosed = [&](std::uint32_t h, bool c) {
        ++calls;
        if (c) closed.insert(h); else closed.erase(h);
        return true;
    };
    using In = larp::OpenPlaces::Input;
    const In on{true, true, true}, offServer{true, false, true}, lost{false, false, false}, outOfReach{true, true, false};
    check(op::hashes.value[0] == op::hash(op::names[0]) && op::hashes.value[op::count - 1] == op::hash(op::names[op::count - 1]),
          "the precomputed hashes match");
    larp::OpenPlaces p;
    std::uint64_t now = 1000;
    check(!p.update(on, now, isClosed, setClosed) && calls == 0, "nothing in the first 5 s in the world (spawn streaming)");
    now += larp::OpenPlaces::settleMs;
    int frames = 0;
    while (p.update(on, now, isClosed, setClosed)) {
        ++frames;
        now += 16;
    }
    check(frames == int((op::count + 39) / 40) - 1, "a pass spreads over frames, at most 40 places each");
    check(closed.empty() && p.holding() == initial.size() && p.passes() == 1, "every closed place on the list is open");
    calls = 0;
    check(!p.update(on, now + 1000, isClosed, setClosed) && calls == 0, "no work between passes");
    // The story closes a place again: the next pass (20 s later) opens it again.
    const auto again = op::hash(op::names[0]);
    closed.insert(again);
    now += 20'000;
    while (p.update(on, now, isClosed, setClosed)) now += 16;
    check(!closed.count(again) && p.passes() == 2 && p.openedTotal() == initial.size() + 1 && p.holding() == initial.size(),
          "a place the story closed again is opened on the next pass");
    // A loading screen or death: wait, give nothing back.
    calls = 0;
    check(!p.update(outOfReach, now + 30'000, isClosed, setClosed) && calls == 0 && p.holding() == initial.size(),
          "out of reach: nothing given back");
    // The client stalls (no live record) for 40 s: still nothing given back; it comes back and carries on.
    now += 30'000;
    for (int i = 0; i <= 40; ++i) (void)p.update(lost, now + i * 1000, isClosed, setClosed);
    check(closed.empty() && p.holding() == initial.size(), "a stall under 45 s gives nothing back");
    now += 41'000;
    (void)p.update(on, now, isClosed, setClosed);
    check(p.holding() == initial.size(), "after the stall the places are still held");
    // No record for 45 s: the player has left; give back exactly the places this module opened, 40 a frame.
    for (int i = 0; i < 45; ++i) (void)p.update(lost, now + i * 1000, isClosed, setClosed);
    now += 45'000;
    frames = 0;
    while (p.update(lost, now, isClosed, setClosed)) ++frames;
    check(closed == initial && p.holding() == 0 && frames == int((initial.size() + 39) / 40) - 1,
          "45 s without a record: only what was opened is closed again, 40 a frame");
    check(!closed.count(op::hash(op::names[1])), "a place that was open stays open");
    // The server turns it off in a live session: give back at once.
    larp::OpenPlaces s;
    now += 1000;
    (void)s.update(on, now, isClosed, setClosed);
    now += larp::OpenPlaces::settleMs;
    while (s.update(on, now, isClosed, setClosed)) now += 16;
    check(closed.empty(), "a new session opens them again");
    while (s.update(offServer, now, isClosed, setClosed)) now += 16;
    check(closed == initial && s.holding() == 0, "the server's open = false gives them back at once");
    // The game refuses the call: nothing more is tried until the places are given back; a later session tries again.
    larp::OpenPlaces q;
    refuse = true;
    (void)q.update(on, 100'000, isClosed, setClosed);
    check(!q.update(on, 105'000, isClosed, setClosed) && q.failed(), "a refused call stops the work");
    calls = 0;
    check(!q.update(on, 160'000, isClosed, setClosed) && calls == 0, "and nothing is tried again");
    refuse = false;
    (void)q.update(offServer, 160'016, isClosed, setClosed);
    (void)q.update(on, 160'032, isClosed, setClosed);
    check(!q.failed() && q.update(on, 166'000, isClosed, setClosed), "after a give-back it tries again");

#ifdef SIXM_TEST_LARP_CHANNEL  // the client's Presentation is in this test only with the game-module channel (Windows)
    // The client: world.places sets the record bit; player.combat keeps it; open = false clears it.
    Presentation pr;
    pr.setSession(9);
    const auto ev = [](const char *name, const char *data) {
        return std::string(R"({"t":"event","name":")") + name + R"(","script":false,"data":)" + data + "}";
    };
    check(pr.apply(ev("world.places", R"({"open":true})"), 100) && (pr.record().combatFlags & PresentationRecord::openPlaces),
          "world.places open sets the bit");
    check(pr.apply(ev("player.combat", R"({"regen":true,"pvp":true})"), 100) && (pr.record().combatFlags & PresentationRecord::openPlaces) &&
              (pr.record().combatFlags & PresentationRecord::combatOn),
          "the combat rules keep it");
    check(!pr.apply(ev("world.places", R"({"open":"yes"})"), 100) && (pr.record().combatFlags & PresentationRecord::openPlaces),
          "a malformed event changes nothing");
    check(pr.apply(ev("world.places", R"({"open":false})"), 100) && !(pr.record().combatFlags & PresentationRecord::openPlaces),
          "open = false clears it");
#endif
}

// Discord Rich Presence (client/discord_presence.hpp) and gameplay.toml [presence] (shared/ui_profile.hpp).
void discordPresence() {
    namespace pr = client::presence;
    // The server's [presence] rides on ui.profile only when it differs from the default.
    uiprofile::Profile def;
    check(uiprofile::eventText(def, "SixM Online").find("\"presence\"") == std::string::npos, "default presence: event unchanged");
    uiprofile::Profile off;
    off.presence.enabled = false;
    check(uiprofile::eventText(off, "X").find("\"presence\":{\"enabled\":false}") != std::string::npos, "a server can turn presence off");

    // What Discord shows.
    pr::View v;
    v.link = "connecting";
    v.server = "SixM Online";
    v.startUnixMs = 1700000000000;
    auto a = pr::activityJson(v);
    check(a.find("\"details\":\"Playing on SixM Online\"") != std::string::npos && a.find("\"state\":\"Joining\"") != std::string::npos,
          "joining: server name and Joining");
    check(a.find("\"timestamps\":{\"start\":1700000000000}") != std::string::npos && a.find("\"large_image\":\"sixm_logo\"") != std::string::npos &&
              (a.find("\"buttons\"") != std::string::npos) == (sizeof SIXM_SERVICE_WEBSITE > 1) &&
              (sizeof SIXM_SERVICE_WEBSITE == 1 || a.find("\"url\":\"" SIXM_SERVICE_WEBSITE "\"") != std::string::npos),
          "timer, SixM logo and, with a website, the Get SixM button");
    v.link = "connected";
    v.players = 7;
    v.capacity = 32;
    check(pr::activityJson(v).find("\"state\":\"7 of 32 players\"") != std::string::npos, "connected: the player count");
    v.players = -1;
    check(pr::activityJson(v).find("\"state\":\"In game\"") != std::string::npos, "connected without a count: In game");
    v.link = "reconnecting";
    check(pr::activityJson(v).find("\"state\":\"Reconnecting\"") != std::string::npos, "reconnecting is not Joining");
    v.link = "connected";
    // Discord counts characters: one 3-byte character is still too short.
    check(pr::field("\xE4\xB8\xAD", "fallback") == "fallback" && pr::field("\xE4\xB8\xAD\xE6\x96\x87", "f") == "\xE4\xB8\xAD\xE6\x96\x87",
          "the 2-character minimum counts characters, not bytes");
    check(pr::utf8Length("a\xE2\x82\xAC") == 2, "utf8Length");
    v.server = "Quote \" and \\ back";
    check(pr::activityJson(v).find("\"details\":\"Playing on Quote \\\" and \\\\ back\"") != std::string::npos, "server name escaped");
    v.server = "";
    check(pr::activityJson(v).find("\"details\":\"Playing SixM\"") != std::string::npos, "no server name yet: Playing SixM");
    v.allowed = false;
    check(pr::activityJson(v).empty(), "server turned it off: nothing shown");
    v.allowed = true;
    v.link = "disconnected";
    check(pr::activityJson(v).empty(), "left the server: cleared");
    v.link = "failed";
    check(pr::activityJson(v).empty(), "failed: cleared");

    // A long server name is cut on a character boundary, never inside one.
    const std::string euro = "\xE2\x82\xAC";  // 3 bytes
    std::string longName;
    for (int i = 0; i < 60; ++i) longName += euro;
    v.link = "connected";
    v.server = longName;
    a = pr::activityJson(v);
    const auto d0 = a.find("\"details\":\"") + 11, d1 = a.find('"', d0);
    const std::string shown = a.substr(d0, d1 - d0);
    check(shown.size() <= 128 && (shown.size() - std::string("Playing on ").size()) % 3 == 0, "cut at 128 bytes on a UTF-8 boundary");
    check(pr::utf8Prefix("ab" + euro, 4) == "ab", "utf8Prefix never splits a character");

    // Application ids and the player's own setting.
    check(pr::validAppId("123456789012345678") && !pr::validAppId("12345") && !pr::validAppId("12345678901234567a") &&
              !pr::validAppId(""),
          "a Discord application id is 17-20 digits");
    const auto dir = std::filesystem::temp_directory_path() / ("sixm-presence-test-" + std::to_string(pr::unixMillis()));
    std::filesystem::create_directories(dir);
    check(pr::playerAllows(dir / "missing.cfg"), "no file: on");
    const auto write = [&](const std::string &text) {
        std::ofstream(dir / "presence.cfg", std::ios::binary) << text;
        return pr::playerAllows(dir / "presence.cfg");
    };
    check(!write("enabled = false\n") && !write("Enabled=OFF") && !write("enabled = \"no\"\r\n") && !write("# note\nenabled=0"),
          "the player can turn it off");
    check(write("enabled = true") && write("something else"), "anything else: on");
    std::filesystem::remove_all(dir);

    // A DiscordPresence without a valid application id never starts a thread.
    pr::DiscordPresence none("");
    check(!none.running(), "no application id: nothing runs");

#ifdef _WIN32
    // The connection end to end, against a stand-in Discord on this test's own pipe (never the player's Discord).
    // Pipes 0-2 do not exist, so the client must try the next ones; the stand-in listens on 3.
    enum class Mode { normal, refuse, ping, silent, slow };
    struct StandIn {
        HANDLE pipe = INVALID_HANDLE_VALUE;
        std::mutex m;
        std::vector<std::pair<std::int32_t, std::string>> frames;
        std::thread t;
        std::size_t count() {
            std::lock_guard<std::mutex> lock(m);
            return frames.size();
        }
    };
    int round = 0;
    const auto start = [&](StandIn &s, Mode mode) {
        const std::string base = "\\\\.\\pipe\\sixm-presence-test-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(++round) + "-";
        s.pipe = CreateNamedPipeA((base + "3").c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1,
                                  65536, 65536, 0, nullptr);
        check(s.pipe != INVALID_HANDLE_VALUE, "the stand-in Discord pipe opens");
        s.t = std::thread([&s, mode] {
            // Overlapped, so a client that never comes fails the test instead of hanging it.
            OVERLAPPED ov{};
            ov.hEvent = CreateEventA(nullptr, TRUE, FALSE, nullptr);
            const auto io = [&](bool write, void *buf, DWORD size) {
                for (DWORD done = 0, n = 0; done < size; done += n) {
                    ResetEvent(ov.hEvent);
                    const BOOL ok = write ? WriteFile(s.pipe, static_cast<char *>(buf) + done, size - done, &n, &ov)
                                          : ReadFile(s.pipe, static_cast<char *>(buf) + done, size - done, &n, &ov);
                    if (!ok) {
                        if (GetLastError() != ERROR_IO_PENDING || WaitForSingleObject(ov.hEvent, 10000) != WAIT_OBJECT_0 ||
                            !GetOverlappedResult(s.pipe, &ov, &n, FALSE)) {
                            CancelIo(s.pipe);
                            return false;
                        }
                    }
                    if (!n) return false;
                }
                return true;
            };
            const auto reply = [&](std::int32_t op, const std::string &json) {
                std::string frame(8, '\0');
                const std::int32_t len = static_cast<std::int32_t>(json.size());
                std::memcpy(&frame[0], &op, 4);
                std::memcpy(&frame[4], &len, 4);
                frame += json;
                return io(true, frame.data(), static_cast<DWORD>(frame.size()));
            };
            const bool connected = ConnectNamedPipe(s.pipe, &ov) || GetLastError() == ERROR_PIPE_CONNECTED ||
                                   (GetLastError() == ERROR_IO_PENDING && WaitForSingleObject(ov.hEvent, 10000) == WAIT_OBJECT_0);
            for (bool handshaken = false; connected;) {
                std::int32_t header[2]{};
                if (!io(false, header, 8) || header[1] < 0 || header[1] > (1 << 20)) break;
                std::string body(static_cast<std::size_t>(header[1]), '\0');
                if (header[1] && !io(false, body.data(), static_cast<DWORD>(header[1]))) break;
                {
                    std::lock_guard<std::mutex> lock(s.m);
                    s.frames.emplace_back(header[0], body);
                }
                if (header[0] == 4) continue;  // the client's PONG
                if (!handshaken) {
                    handshaken = true;
                    if (mode == Mode::slow) std::this_thread::sleep_for(std::chrono::milliseconds(3500));
                    if (!reply(1, R"({"cmd":"DISPATCH","evt":"READY","data":{"v":1}})")) break;
                    continue;
                }
                if (mode == Mode::silent) continue;  // Discord stopped answering
                const auto at = body.find("\"nonce\":\"");
                const std::string nonce = at == std::string::npos ? "" : body.substr(at + 9, body.find('"', at + 9) - at - 9);
                if (mode == Mode::ping && !reply(3, R"({"ping":1})")) break;
                if (mode == Mode::ping && !reply(1, R"({"cmd":"DISPATCH","evt":"ACTIVITY_JOIN","data":{}})")) break;  // not the reply
                const std::string answer = mode == Mode::refuse
                                               ? R"({"cmd":"SET_ACTIVITY","evt":"ERROR","data":{"code":4000,"message":"refused"},"nonce":")" + nonce + "\"}"
                                               : R"({"cmd":"SET_ACTIVITY","evt":null,"data":{},"nonce":")" + nonce + "\"}";
                if (!reply(1, answer)) break;
            }
            CloseHandle(ov.hEvent);
        });
        return base;
    };
    const auto finish = [&](StandIn &s) {
        if (s.t.joinable()) s.t.join();
        CloseHandle(s.pipe);
    };
    const auto waitFor = [](const std::function<bool()> &done, int ms) {
        for (int i = 0; i < ms / 50 && !done(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        return done();
    };
    pr::View live;
    live.link = "connected";
    live.server = "Test \"Server\"";
    live.players = 1;
    live.capacity = 8;
    live.startUnixMs = 1700000000000;
    {   // Normal: handshake, activity, and a clear when SixM closes.
        StandIn s;
        const auto base = start(s, Mode::normal);
        {
            pr::DiscordPresence d("123456789012345678", base);
            check(d.running(), "a valid application id starts the worker");
            d.set(pr::activityJson(live));
            check(waitFor([&] { return s.count() >= 2; }, 5000), "handshake and activity reach Discord");
        }
        finish(s);
        check(s.frames.size() >= 3, "three frames: handshake, activity, clear");
        check(s.frames[0].first == 0 && s.frames[0].second == R"({"v":1,"client_id":"123456789012345678"})", "the handshake names the application");
        // Which frame: a worker that connects before set() clears the card first.
        check(std::any_of(s.frames.begin() + 1, s.frames.end(), [](const auto &f) {
                  return f.first == 1 && f.second.find("\"cmd\":\"SET_ACTIVITY\"") != std::string::npos &&
                         f.second.find("\"details\":\"Playing on Test \\\"Server\\\"\"") != std::string::npos &&
                         f.second.find("\"state\":\"1 of 8 players\"") != std::string::npos;
              }), "the activity carries the escaped server name and the count");
        check(s.frames.back().first == 1 && s.frames.back().second.find("SET_ACTIVITY") != std::string::npos &&
                  s.frames.back().second.find("\"activity\"") == std::string::npos,
              "closing clears the activity");
    }
    {   // Refused: Discord answers ERROR. The same activity is not sent again (no reconnect loop), the pipe stays open.
        StandIn s;
        const auto base = start(s, Mode::refuse);
        {
            pr::DiscordPresence d("123456789012345678", base);
            d.set(pr::activityJson(live));
            check(waitFor([&] { return d.refused() == 1; }, 5000), "a refusal is counted");
            std::this_thread::sleep_for(std::chrono::milliseconds(6000));  // longer than the 5 s reconnect delay
            check(s.count() == 2 && d.refused() == 1, "a refused activity is not sent again and the pipe is kept");
        }
        finish(s);
        check(s.frames.size() == 3 && s.frames[0].first == 0, "one connection only: handshake, activity, clear");
    }
    {   // Slow: a busy Discord answers the handshake after 3.5 s. The client waits instead of hanging up.
        StandIn s;
        const auto base = start(s, Mode::slow);
        {
            pr::DiscordPresence d("123456789012345678", base);
            d.set(pr::activityJson(live));
            check(waitFor([&] { return s.count() >= 2; }, 8000), "a slow Discord still gets the activity");
        }
        finish(s);
        check(s.frames.size() == 3 && s.frames[1].second.find("SET_ACTIVITY") != std::string::npos, "on the first connection");
    }
    {   // PING and an unrelated dispatch before the reply: the PING is answered, the dispatch skipped.
        StandIn s;
        const auto base = start(s, Mode::ping);
        {
            pr::DiscordPresence d("123456789012345678", base);
            d.set(pr::activityJson(live));
            check(waitFor([&] { return s.count() >= 3; }, 5000), "the PING is answered");
            check(d.refused() == 0, "the activity counts as accepted");
        }
        finish(s);
        bool pong = false;
        for (const auto &f : s.frames) pong = pong || (f.first == 4 && f.second == R"({"ping":1})");
        check(pong, "PONG carries the PING's body");
        int handshakes = 0;
        for (const auto &f : s.frames) handshakes += f.first == 0;
        check(handshakes == 1, "no reconnect after a PING");
    }
    {   // Discord stops answering after the handshake: the read in progress notices the stop, so closing SixM takes
        // well under a second, never a hang.
        StandIn s;
        const auto base = start(s, Mode::silent);
        auto closed = std::chrono::steady_clock::now();
        {
            pr::DiscordPresence d("123456789012345678", base);
            d.set(pr::activityJson(live));
            check(waitFor([&] { return s.count() >= 2; }, 5000), "the activity is sent");
            closed = std::chrono::steady_clock::now();
        }
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - closed).count();
        check(ms < 1000, ("closing with a silent Discord takes under 1 s (took " + std::to_string(ms) + " ms)").c_str());
        finish(s);
    }
#endif
}

void serverNotices() {
    auto throws = [](auto f) { try { f(); } catch (const ProtocolError &) { return true; } return false; };
    // Hello tag 10 carries the client's release; a hello without it (0.2.41 and older) still decodes.
    Message hello{Kind::hello};
    hello.major = majorVersion; hello.minor = minorVersion; hello.caps = markerCapability; hello.compat = "larp";
    check(decode(encode(hello)).release.empty(), "a hello without a release decodes as before");
    hello.release = release::clientRelease;
    auto back = decode(encode(hello));
    check(back.release == release::clientRelease && back.compat == "larp" && incompatibility(back) == Reason{}, "hello release round trip");
    for (const char *bad : {"", "0.2.41.1.", ".1", "0.2.x", "0.2.41 "})
        if (*bad) {
            Message m = hello; m.release = bad;
            check(throws([&] { (void)encode(m); }), "an invalid release is not sent");
        }
    Message status{Kind::reject}; status.reason = 1; status.release = "0.2.41.1";
    check(throws([&] { (void)encode(status); }), "only a hello carries a release");
    // A record of another kind with tag 10 (a future use) is skipped like any unknown tag, as older peers skip it on hello.
    {
        Message r{Kind::reject}; r.reason = 1;
        auto bytes = encode(r);
        const std::string v = "1.2";
        bytes.push_back(10); bytes.push_back(static_cast<unsigned char>(v.size())); bytes.push_back(0);
        bytes.insert(bytes.end(), v.begin(), v.end());
        auto d = decode(bytes);
        check(d.reason == 1 && d.release.empty(), "tag 10 on a reject is skipped");
    }
    // Release rule.
    check(release::valid("0.2.41.1") && release::valid("1") && !release::valid("1.2.3.4.5") && !release::valid("1..2") &&
              !release::valid("1234567890"), "release syntax");
    check(release::compare("0.2.41", "0.2.41.0") == 0 && release::compare("0.2.41", "0.2.41.1") < 0 &&
              release::compare("0.2.100", "0.2.41.9") > 0 && release::compare("0.3", "0.2.99") > 0, "release order");
    check(release::admitted("", "") && release::admitted("0.2.41.1", "") && release::admitted("0.2.41.1", "0.2.41.1") &&
              release::admitted("0.2.42", "0.2.41.1") && !release::admitted("", "0.2.41.1") && !release::admitted("0.2.41", "0.2.41.1"),
          "minimum client version");
    // The 0.2.42.1 hotfix joins SixM Online, whose min_client_version is 0.2.42.
    check(release::admitted(release::clientRelease, "0.2.42") && release::admitted("0.2.42.1", "0.2.42") &&
              !release::admitted("0.2.41.8", "0.2.42"),
          "the hotfix meets the 0.2.42 minimum");
    const std::string update = release::updateRequiredText("0.2.41.1");
    Message refusal{Kind::reject}; refusal.reason = Id(Reason::version); refusal.compat = update;
    auto r = decode(encode(refusal));
    check(r.compat == update && update.size() < 256, "the update sentence travels in tag 8");
    // What an older client (0.2.41) shows: compat::explain leaves the sentence alone, failureText shows it.
    check(compat::explain(update) == update, "explain keeps the update sentence");
    check(client::failureText("join rejected: " + compat::explain(update), false) == update, "the player reads the update sentence");
    // Closing: the sentence players get when the server shuts down.
    check(notice::closingText("") == notice::defaultClosing, "default closing sentence");
    check(notice::closingText("  SixM 0.2.41.1   update ") == "Server restarting: SixM 0.2.41.1 update. Reconnect in a minute.", "closing with a reason");
    check(notice::plainText("a;b=c\xe2\x82\xac\td") == "a,b:c d", "tag 8 text is printable ASCII without ';' or '='");
    check(notice::plainText(std::string(300, 'x')).size() == 200, "closing reason is bounded");
    const std::string closing = notice::closingText("missing=voice;host=larp");
    check(compat::explain(closing) == closing, "an operator reason never reads as an A014 detail");
    Message close{Kind::reject}; close.reason = Id(Reason::closing); close.compat = notice::closingText("update");
    auto c = decode(encode(close));
    check(c.reason == 10 && c.compat == close.compat, "closing reject round trip");
    check(client::failureText("join rejected: " + compat::explain(c.compat), true) == c.compat, "the player reads why the server closed");
    check(client::failureText("join rejected: 10", true) == "The server is restarting. Reconnect in a minute.", "reason 10 without a sentence");
    // Restart notice countdown: announced at the start, 1 minute and 10 seconds before, then "now".
    check(notice::parseDelay("5") == 300u && notice::parseDelay("5m") == 300u && notice::parseDelay("90s") == 90u &&
              !notice::parseDelay("0") && !notice::parseDelay("x") && !notice::parseDelay("1441") && !notice::parseDelay("m"),
          "restart notice delays");
    notice::RestartNotice n;
    check(n.start(0, 300, "update") == "Server restart in 5 minutes: update. Reconnect about a minute after it.", "first announcement");
    check(!n.tick(239'000) && n.remainingSeconds(239'000) == 61, "quiet until a minute before");
    check(n.tick(240'000) == std::optional<std::string>("Server restart in 1 minute: update. Reconnect about a minute after it."), "1 minute warning");
    check(!n.tick(241'000), "each warning once");
    check(n.tick(290'000) == std::optional<std::string>("Server restart in 10 seconds: update. Reconnect about a minute after it."), "10 s warning");
    check(n.tick(300'000) == std::optional<std::string>("Server restarting now: update. Reconnect in a minute.") && !n.active(), "now");
    check(!n.tick(400'000), "nothing after the countdown");
    check(n.start(0, 30, "").find("in 30 seconds.") != std::string::npos && n.tick(20'000)->find("10 seconds") != std::string::npos,
          "a short notice skips the 1 minute warning");
    n.start(0, 600, "");
    check(n.tick(595'000)->find("10 seconds") != std::string::npos && !n.tick(596'000), "a stalled tick announces only the latest warning");
    check(n.cancel() && !n.cancel() && !n.tick(600'000), "cancel");
}

void hostCompat() {
    modpolicy::Policy policy;
    policy.mode="approved"; policy.allowed.push_back({"car",{"1.0"},{std::string(64,'a')}});
    modpolicy::validate(policy);
    auto utf=policy;
    utf.note=std::string(199,'x')+"\xe2\x82\xac";
    modpolicy::validate(utf);
    check(utf.note==std::string(199,'x'),"shortening a server note preserves valid UTF-8 policy JSON");
    auto rejectPolicy=[](auto bad) { try { modpolicy::validate(bad); } catch(const std::invalid_argument&) { return true; } return false; };
    auto bad=policy; bad.allowed.front().sha256.clear();
    check(rejectPolicy(bad),"missing asset digest refused");
    bad=policy; bad.allowed.front().versions.clear();
    check(rejectPolicy(bad),"missing asset version refused");
    bad=policy; bad.allowed.push_back(policy.allowed.front());
    check(rejectPolicy(bad),"conflicting package identities refused");
    Message hello{Kind::hello};
    hello.major = majorVersion;
    hello.minor = minorVersion;
    hello.caps = markerCapability | gameplayCapability;
    const auto plain = encode(hello);
    hello.compat = "whiplash/2.0-nvidia";
    const auto tagged = encode(hello);
    check(tagged.size() == plain.size() + 3 + hello.compat.size(), "hello tag 8 size");
    check(decode(tagged).compat == "whiplash/2.0-nvidia", "hello tag 8 round trip");
    check(decode(plain).compat.empty(), "older hello has no host");
    Message reject{Kind::reject};
    reject.reason = Id(Reason::capability);
    reject.compat = "missing=vehicles,runtime-ready";
    check(decode(encode(reject)).compat == reject.compat, "reject detail round trip");
    // Only hello and reject may carry it; printable ASCII; 1..256 bytes; never twice.
    Message pose{Kind::pose};
    pose.session = pose.entity = pose.generation = pose.tick = 1;
    pose.compat = "larp";
    bool refused{};
    try { (void)encode(pose); } catch (const std::runtime_error &) { refused = true; }
    check(refused, "tag 8 on a pose is not encoded");
    auto withTag = [](Bytes b, std::string text) {
        b.push_back(8);
        b.push_back(static_cast<unsigned char>(text.size() & 0xff));
        b.push_back(static_cast<unsigned char>(text.size() >> 8));
        b.insert(b.end(), text.begin(), text.end());
        return b;
    };
    invalid(withTag(encode(pose = Message{Kind::ready}), "larp"));
    invalid(withTag(plain, std::string("la\nrp")));
    invalid(withTag(plain, std::string(257, 'a')));
    invalid(withTag(plain, ""));
    invalid(withTag(tagged, "larp"));
    check(decode(withTag(plain, "larp/1.3.0")).compat == "larp/1.3.0", "hand-built tag 8");
    // An unknown future tag is still skipped by this decoder (how older peers treat tag 8).
    Bytes future = plain;
    future.insert(future.end(), {9, 2, 0, 'x', 'y'});
    check(decode(future).compat.empty(), "unknown tags skipped");

    check(compat::parseCapabilities("vehicles,runtime-ready") == (vehicleCapability | runtimeReadyCapability), "parse caps");
    check(compat::describe(vehicleCapability | spatialCapability) == "spatial,vehicles", "describe caps");
    bool unknown{};
    try { (void)compat::parseCapabilities("vehicles,flying"); } catch (const std::runtime_error &) { unknown = true; }
    check(unknown, "unknown capability refused");
    check(compat::validToken("larp/1.3.0") && compat::validToken("whiplash/2.0-nvidia") && !compat::validToken("Larp") &&
              !compat::validToken("/x") && !compat::validToken("a b") && !compat::validToken(std::string(65, 'a')),
          "host tokens");
    for (auto list : {"", "larp,", ",larp"}) {
        bool refused = false;
        try { (void)compat::splitList(list); } catch (const std::runtime_error &) { refused = true; }
        check(refused, "empty list item must not disable policy");
    }
    const auto allowed = compat::splitList("larp,whiplash");
    check(compat::hostAllowed("larp/1.3.0", allowed) && compat::hostAllowed("whiplash", allowed) &&
              !compat::hostAllowed("vodka/1", allowed) && !compat::hostAllowed("", allowed) && compat::hostAllowed("", {}),
          "host allowlist by family");
    // SixM Online runs --allow-hosts larp,vodka: VODKA RDNA's reviewed release and the names the join gives an unreviewed
    // build (Freeroam-Join.ps1 Resolve-JoinHostBuild, 0.2.41.6) are admitted by family.
    const auto online = compat::splitList("larp,vodka");
    for (auto name : {"vodka/rdna-1.4.0", "vodka/rdna-build-c5764df12f19", "vodka/rdna-custom-build", "vodka/build-0123456789ab",
                      "vodka/custom-build", "larp/1.5.0", "larp/amd-4.7.3", "larp/amd-unreviewed-build"})
        check(compat::validToken(name) && compat::hostAllowed(name, online), (std::string("SixM Online admits ") + name).c_str());
    check(compat::explain("missing=vehicles").find("vehicles") != std::string::npos &&
              compat::explain("host=vodka;allowed=larp,whiplash").find("'vodka'") != std::string::npos,
          "explanations");
}
void vehicleExitKeepsScope() {
    // Report 2026-12-14: drive away from where you got in, get out, and the car was streamed out
    // (the avatar's position still at the start), deleted, and re-created at the server pose on re-entry.
    VehicleWorld vw(100, 120);
    Id nextEntity = 50;
    auto allocate = [&] { return nextEntity++; };
    auto canControl = [](Id s) { return s == 7; };
    SpawnedVehicle car{"car-1", 1000, 0x65A46D35B8A9CFADull, {{0, 0, 0, 0}, {}}, "world", 0, {}};
    car.driver = 7;
    car.occupants = {7};
    vw.sync({car}, allocate, canControl, 1);
    VehicleScope scope;
    auto out = vw.observe(7, {0, 0, 0, 0}, "world", scope, true, 1);
    check(out.size() == 1 && out[0].kind == Kind::enter, "the driver sees its car");
    const Id generation = out[0].generation;
    // It drives 1 km away while the avatar's own position stays at the start, then gets out.
    car.sample = {{1000, 0, 0, 0}, {}};
    car.driver = 0;
    car.occupants = {};
    vw.sync({car}, allocate, canControl, 2);
    for (Id tick = 2; tick < 2 + 20 * 25; tick += 20)
        for (const auto &m : vw.observe(7, {0, 0, 0, 0}, "world", scope, true, tick))
            check(m.kind != Kind::leaveScope && m.kind != Kind::destroy && m.kind != Kind::enter,
                  "the car just left stays in scope while the avatar's position catches up");
    for (const auto &m : vw.observe(7, {1000, 2, 0, 0}, "world", scope, true, 600))
        check(m.kind != Kind::enter && m.generation == generation, "back at the car: the same vehicle, not a new one");
    out = vw.observe(7, {-5000, 0, 0, 0}, "world", scope, true, 2000);
    check(out.size() == 1 && out[0].kind == Kind::leaveScope, "after the grace period distance applies again");
}
void vehicleLoan() {
    // Super strength: a car nobody sits in is run by the thrower's game until it has come to rest.
    VehicleWorld vw(400, 440);
    Id nextEntity = 50;
    bool may = true;
    SpawnedVehicle car{"car-1", 1000, 123, {{10, 0, 0, 0}, {}}, "", 0, {}};
    const auto sync = [&](Id tick) { vw.sync({car}, [&] { return nextEntity++; }, [&](Id) { return may; }, tick); };
    const auto sample = [&](Id grant, Id n, float x, float z, float vx) {
        Message m{Kind::intent};
        m.session = 7, m.entity = 50, m.grant = grant, m.sequence = n, m.stamp = n * 50, m.hasVehicle = true;
        m.vehicle.pose = {x, 0, 0, z};
        m.vehicle.motion.vx = vx;
        m.vehicle.motion.roll = 90;
        return m;
    };
    const auto drive = [&](Id grant, Id tick, float x, float z, float vx) {  // as Server::vehicleSample
        const auto m = sample(grant, tick, x, z, vx);
        if (!vw.propose(7, m)) return false;
        const bool ok = vw.lentAllows(50, m.vehicle, tick, 20);
        vw.settle(50, m, ok, tick);
        if (ok) car.sample.pose = m.vehicle.pose;  // the gameplay record
        return ok;
    };
    sync(1);
    check(!vw.lend(99, 7, 1, 20, 20) && vw.lend(50, 7, 1, 20, 20) && !vw.lend(50, 8, 1, 20, 20), "an unknown car is not lent, a lent one not to another player");
    VehicleScope mine, theirs;
    sync(2);
    const auto a = vw.observe(7, {}, "", mine, true, 2), b = vw.observe(8, {}, "", theirs, true, 2);
    check(a.size() == 1 && a[0].vehicleControl && b.size() == 1 && !b[0].vehicleControl, "only the borrower gets the control grant");
    const Id grant = a[0].vehicleControl;
    check(drive(grant, 3, 11, 2, 20) && !drive(grant, 4, 90, 2, 20), "its samples move the car, a jump does not");
    sync(5);
    check(vw.entities().at(50).sample.pose.x == 11 && vw.entities().at(50).sample.motion.vx == 20, "the gameplay record does not stop it in the air");
    for (Id t = 6; t < 40; ++t) check(drive(grant, t, 11 + float(t - 5), 2, 20), "it flies on"), sync(t);
    check(vw.entities().at(50).lentTo == 7, "the loan lasts while it moves, past its time");
    drive(grant, 40, 45, 0, 0);
    sync(41);
    const auto &e = vw.entities().at(50);
    check(!e.lentTo && !e.controller && e.sample.pose.x == 45 && e.sample.motion.vx == 0 && e.sample.motion.roll == 90, "at rest it is nobody's again, where and how it lies");
    const auto c = vw.observe(7, {}, "", mine, false, 41);
    check(c.size() == 1 && c[0].vehicleReleased && !c[0].vehicleControl && !drive(grant, 42, 46, 0, 0), "the borrower is told, and its old grant is worth nothing");
    check(vw.lend(50, 7, 42, 20, 20), "lent again");
    car.driver = 9, car.occupants = {9};
    sync(43);
    check(!vw.entities().at(50).lentTo && vw.entities().at(50).controller == 9 && vw.entities().at(50).sample.motion.roll == 0, "whoever gets in drives it, on its wheels");
    check(!vw.lend(50, 7, 44, 20, 20), "a car with a driver is never lent");
    car.driver = 0, car.occupants = {};
    sync(45);
    check(vw.lend(50, 7, 45, 200, 20), "lent once more");
    vw.carried(50, true, 45, 20);
    may = false;
    auto gone = vw.sync({car}, [&] { return nextEntity++; }, [&](Id) { return may; }, 46);
    check(!vw.entities().at(50).lentTo, "a borrower who left loses it");
    check(gone.back.size() == 1 && gone.back[0].vehicle == car.id && gone.back[0].pose.x == 45, "what it held goes back to where it was taken from");
    may = true;
    check(vw.lend(50, 7, 47, 20, 20), "and again");
    vw.carried(50, true, 47, 20), vw.carried(50, false, 48, 20);
    gone = vw.sync({car}, [&] { return nextEntity++; }, [&](Id) { return may; }, 100);
    check(!vw.entities().at(50).lentTo && gone.back.size() == 1, "a borrower who says nothing does not keep it, and what it never put down goes back");
    // Carried by somebody flying at 40 m/s: it reports no speed of its own, and half a second of silence is no jump.
    check(vw.lend(50, 7, 101, 200, 20), "and lent to a flyer");
    sync(102);
    const auto d = vw.observe(7, {}, "", mine, false, 102);
    check(d.size() == 1 && d[0].vehicleControl, "with a new grant");
    const Id up = d[0].vehicleControl;
    const float from = vw.entities().at(50).sample.pose.x;
    check(drive(up, 103, from + 2, 20, 0) && drive(up, 113, from + 22, 20, 0) && drive(up, 133, from + 80, 20, 0), "carried through the air");
    check(!drive(up, 134, from + 160, 20, 0) && drive(up, 140, from + 100, 20, 0), "a jump is refused, and what comes after it is not");
}
void vehicleWorld() {
    vehicleLoan();
    {
        VehicleWorld world(100, 120);
        VehicleScope driver, passenger;
        SpawnedVehicle bike{"bike", 1, 123, {}, "world", 7, {7, 8}, true, 45};
        auto sync = [&](Id tick) { world.sync({bike}, [] { return Id{33}; }, [](Id){ return true; }, tick); };
        sync(1);
        const auto a = world.observe(7, {}, "world", driver, true, 1);
        const auto b = world.observe(8, {}, "world", passenger, true, 1);
        check(a.size() == 1 && a.front().flightSpeed == 45 && b.size() == 1 && !b.front().flightSpeed,
              "only the driver gets flight controls");
        bike.flightSpeed = 0;
        sync(2);
        const auto c = world.observe(7, {}, "world", driver, false, 2);
        check(c.size() == 1 && c.front().vehicleControl && c.front().vehicleControl != a.front().vehicleControl &&
              !c.front().flightSpeed, "policy change rotates the grant immediately");
    }
    VehicleWorld vw(100, 120);
    Id nextEntity = 50;
    auto allocate = [&] { return nextEntity++; };
    std::set<Id> capable{7, 8};
    auto canControl = [&](Id s) { return capable.contains(s); };
    SpawnedVehicle car{"car-1", 1000, 0x65A46D35B8A9CFADull, {{0, 0, 0, 0}, {}}, "world", 0, {}};
    auto r = vw.sync({car}, allocate, canControl, 1);
    check(r.linked.size() == 1 && r.linked[0].second == 50 && vw.entities().at(50).control == 0, "a spawned vehicle becomes an entity with no controller");
    VehicleScope viewer, driver, distantScope;
    auto out = vw.observe(8, {10, 0, 0, 0}, "world", viewer, true, 1);
    check(out.size() == 1 && out[0].kind == Kind::enter && out[0].vehicleSpawn == 1000 && out[0].vehicleModel == car.modelKey &&
              !out[0].vehicleControl, "a nearby viewer is entered with the vehicle's identity");
    check(vw.observe(9, {500, 0, 0, 0}, "world", distantScope, true, 1).empty(), "a far viewer is not");
    check(vw.observe(9, {10, 0, 0, 0}, "arena", distantScope, true, 1).empty(), "nor one in another instance");
    // Session 7 takes the driver's seat: it controls the vehicle with a new grant.
    car.driver = 7;
    car.occupants = {7};
    vw.sync({car}, allocate, canControl, 2);
    const Id grant = vw.entities().at(50).control;
    check(grant && vw.entities().at(50).controller == 7, "the driver controls it");
    check(!vw.holds(7, 2, 40), "a driver whose client has not driven the car yet keeps its own avatar (the car may still be loading)");
    out = vw.observe(7, {500, 0, 0, 0}, "arena", driver, true, 2);
    check(out.empty(), "an old driver's seat cannot stream a vehicle or grant into another session");
    out = vw.observe(7, {500, 0, 0, 0}, "world", driver, true, 2);
    check(out.size() == 1 && out[0].kind == Kind::enter && out[0].vehicleControl == grant, "a same-instance occupant sees it beyond the radius, with the grant");
    out = vw.observe(7, {500, 0, 0, 0}, "arena", driver, false, 2);
    check(out.size() == 1 && out[0].kind == Kind::leaveScope, "a session switch retires the visible vehicle even before seat cleanup");
    out = vw.observe(7, {500, 0, 0, 0}, "world", driver, true, 2);
    check(out.size() == 1 && out[0].kind == Kind::enter && out[0].generation == 2, "returning starts a fresh vehicle visibility generation");
    out = vw.observe(8, {10, 0, 0, 0}, "world", viewer, false, 2);
    check(out.empty(), "others are not told the grant");
    Message sample{Kind::intent};
    sample.session = 7;
    sample.entity = 50;
    sample.grant = grant;
    sample.sequence = 1;
    sample.stamp = 10;
    sample.hasVehicle = true;
    sample.vehicle = {{5, 0, 90, 0}, {0, 0, 10, 0, 0, 0}};
    check(vw.propose(7, sample) != nullptr, "the controller's sample is proposed");
    vw.settle(50, sample, true, 3);
    check(vw.entities().at(50).sample.pose.x == 5, "an accepted sample moves the entity");
    check(vw.holds(7, 3, 40) && vw.holds(7, 43, 40), "a driving controller's avatar is held at its car");
    check(!vw.holds(7, 44, 40), "no accepted sample for two seconds: the client no longer drives it; its avatar moves on its own (0.2.40 race start)");
    check(!vw.holds(8, 3, 40), "a bystander is never held");
    check(vw.propose(7, sample) == nullptr, "a repeated sequence is refused");
    auto other = sample;
    other.sequence = 9;
    other.session = 8;
    check(vw.propose(8, other) == nullptr, "a passenger or bystander cannot drive");
    other.session = 7;
    other.grant = grant + 1;
    check(vw.propose(7, other) == nullptr, "a wrong grant is refused");
    other.grant = grant;
    other.stamp = 5;
    check(vw.propose(7, other) == nullptr, "an older stamp is refused");
    other.stamp = 20;
    other.vehicle.pose.x = 900;
    vw.settle(50, other, false, 4);  // the gameplay service refused it (too fast)
    check(vw.entities().at(50).sample.pose.x == 5 && vw.entities().at(50).correction, "a refused sample changes nothing and asks for a correction");
    out = vw.observe(7, {0, 0, 0, 0}, "world", driver, true, 4);
    check(out.size() == 1 && out[0].kind == Kind::pose && out[0].teleport == 1 && out[0].vehicleControl == grant, "the controller is corrected");
    out = vw.observe(8, {10, 0, 0, 0}, "world", viewer, true, 4);
    check(out.size() == 1 && out[0].kind == Kind::pose && out[0].vehicle.motion.vx == 10 && !out[0].teleport, "viewers get the accepted motion");
    check(vw.observe(8, {10, 0, 0, 0}, "world", viewer, true, 5).empty(), "an unchanged vehicle is not resent");
    check(vw.observe(8, {10, 0, 0, 0}, "world", viewer, true, 24).size() == 1, "but is resent as a heartbeat");
    // A session without vehicle support in the seat controls nothing; control moves on.
    capable.erase(7);
    vw.sync({car}, allocate, canControl, 25);
    check(vw.entities().at(50).control == 0, "an incapable driver does not control");
    check(!vw.rides(7), "a driver without vehicle support keeps its own avatar (track_driver_pose moves the car)");
    out = vw.observe(7, {0, 0, 0, 0}, "world", driver, false, 25);
    check(out.size() == 1 && out[0].kind == Kind::pose && !out[0].vehicleControl, "the old controller is told at once");
    capable.insert(7);
    vw.sync({car}, allocate, canControl, 26);
    check(vw.entities().at(50).control > grant, "a new control grant is never an old one");
    check(vw.rides(7), "a controlling driver rides with the vehicle");
    sample.sequence = 1;
    sample.grant = vw.entities().at(50).control;
    check(vw.propose(7, sample) != nullptr, "sequences restart with the new grant");
    sample.grant = grant;
    sample.sequence = 2;
    check(vw.propose(7, sample) == nullptr, "the old grant no longer works");
    check(vw.seatOf(7) && vw.seatOf(7)->entity == 50 && !vw.seatOf(8), "occupants ride with the vehicle");
    // A viewer that moves away loses it; a new spawn is a new entity; a despawn destroys it.
    out = vw.observe(8, {200, 0, 0, 0}, "world", viewer, true, 27);
    check(out.size() == 1 && out[0].kind == Kind::leaveScope, "out of range: leave scope");
    out = vw.observe(8, {0, 0, 0, 0}, "world", viewer, true, 28);
    check(out.size() == 1 && out[0].kind == Kind::enter && out[0].generation == 2, "back in range: a new visibility generation");
    car.spawn = 2000;
    r = vw.sync({car}, allocate, canControl, 29);
    check(r.unlinked.size() == 1 && r.linked.size() == 1 && r.linked[0].second == 51, "a respawn is a new entity");
    out = vw.observe(8, {0, 0, 0, 0}, "world", viewer, true, 29);
    check(out.size() == 2 && out[0].kind == Kind::destroy && out[0].entity == 50 && out[1].kind == Kind::enter && out[1].entity == 51,
          "the old entity is destroyed, the new one entered");
    r = vw.sync({}, allocate, canControl, 30);
    check(r.unlinked.size() == 1 && vw.entities().empty(), "a despawned vehicle leaves the world");
    out = vw.observe(8, {0, 0, 0, 0}, "world", viewer, true, 30);
    check(out.size() == 1 && out[0].kind == Kind::destroy && out[0].entity == 51, "viewers are told");
    check(vw.counters().accepted == 1 && vw.counters().refusedGameplay == 1 && vw.counters().refusedGrant >= 2, "counters");

    // Aircraft: seen from further, every tick they move, with a second of history for hit checks.
    VehicleWorld air(100, 120);
    air.setAirRadius(3000, 3300);
    SpawnedVehicle jet{"jet-1", 2000, 0x1234ull, {{0, 0, 0, 500}, {0, 0, 0, 150, 0, 0}}, "", 0, {}, true};
    SpawnedVehicle truck{"truck-1", 2001, 0x5678ull, {{0, 0, 0, 0}, {}}, "", 0, {}, false};
    air.sync({jet, truck}, allocate, canControl, 1);
    VehicleScope distant;
    out = air.observe(9, {0, 2500, 0, 500}, "", distant, true, 1);
    check(out.size() == 1 && out[0].kind == Kind::enter && out[0].vehicleSpawn == 2000, "an aircraft 2.5 km away is seen; a truck there is not");
    for (Id t = 2; t <= 5; ++t) {
        jet.sample.pose.y = 7.5f * float(t - 1);  // 150 m/s at 20 Hz
        air.sync({jet, truck}, allocate, canControl, t);
        out = air.observe(9, {0, 2500, 0, 500}, "", distant, t % 2 == 0, t);
        check(out.size() == 1 && out[0].kind == Kind::pose && out[0].vehicle.pose.y == jet.sample.pose.y,
              "a moving aircraft is sent every tick, snapshot or not");
    }
    check(air.observe(9, {0, 2500, 0, 500}, "", distant, false, 6).empty(), "an aircraft that did not move waits for the heartbeat");
    // MSix can keep the last driver velocity on the record after exit.
    VehicleWorld parked;
    SpawnedVehicle slope{"slope", 3000, 0x1234ull, {{1, 2, 90, 3}, {5, -8, 10, 1, 2, 20}}, "world", 7, {7}};
    VehicleScope bystander;
    parked.sync({slope}, allocate, canControl, 1);
    parked.observe(8, slope.sample.pose, "world", bystander, true, 1);
    slope.driver = 0;
    slope.occupants.clear();
    parked.sync({slope}, allocate, canControl, 2);
    auto stopped = parked.observe(8, slope.sample.pose, "world", bystander, true, 2);
    check(stopped.size() == 1 && stopped.front().vehicle.motion == VehicleMotion{5,-8,0,0,0,0},
          "passengers and spectators receive a parked transform when the driver leaves");
    parked.sync({slope}, allocate, canControl, 3);
    check(parked.observe(8, slope.sample.pose, "world", bystander, true, 3).empty(),
          "a stale motion readback cannot restart an unoccupied vehicle or dirty every snapshot");
    const Id jetEntity = distant.visible.begin()->first;
    auto then = air.sampleAt(jetEntity, 2.5);
    check(then && std::abs(then->pose.y - 11.25f) < 1e-3f, "the transform between two ticks is blended");
    check(air.sampleAt(jetEntity, 0.5) == std::nullopt && air.sampleAt(999, 3) == std::nullopt, "outside the history: unknown");
    for (Id t = 6; t <= 60; ++t) {
        jet.sample.pose.y = 7.5f * float(t - 1);
        air.sync({jet, truck}, allocate, canControl, t);
    }
    check(!air.sampleAt(jetEntity, 2) && air.sampleAt(jetEntity, 60), "history keeps about two seconds");
    out = air.observe(9, {0, 4000, 0, 500}, "", distant, true, 61);
    check(out.size() == 1 && out[0].kind == Kind::leaveScope, "an aircraft beyond the air leave radius leaves scope");
}
void vehicleReplicas() {
    // The motion model: Hermite between samples, dead reckoning past the last one.
    VehicleSample a{{0, 0, 0, 0}, {0, 0, 0, 10, 0, 0}}, b{{0, 10, 0, 0}, {0, 0, 0, 10, 0, 0}};
    auto mid = interpolate(a, b, 1, .5f);
    check(std::abs(mid.pose.y - 5) < 1e-4f && interpolate(a, b, 1, 0).pose.y == 0 && interpolate(a, b, 1, 1).pose.y == 10,
          "constant velocity stays on the line");
    VehicleSample turnA{{0, 0, 350, 0}, {10, 0, 0, 0, 0, 0}}, turnB{{0, 0, 10, 0}, {-10, 0, 0, 0, 0, 0}};
    auto turned = interpolate(turnA, turnB, 1, .5f);
    check(std::abs(turned.pose.heading) < 1e-3f && std::abs(turned.motion.pitch) < 1e-3f, "angles take the shortest arc");
    auto ahead = extrapolate(b, .5f);
    check(std::abs(ahead.pose.y - 15) < 1e-4f, "dead reckoning follows the velocity");
    // Aircraft (SixM Online): orientation round trip and a loop over the top.
    for (float h : {0.f, 37.f, -120.f, 179.f})
        for (float p : {0.f, 30.f, -60.f, 85.f})
            for (float r : {0.f, 45.f, -170.f}) {
                float h2{}, p2{}, r2{};
                angles(orientation(h, p, r), h2, p2, r2);
                check(std::abs(angleDelta(h, h2)) < 1e-2f && std::abs(p - p2) < 1e-2f && std::abs(angleDelta(r, r2)) < 1e-2f,
                      "heading, pitch and roll survive the quaternion round trip");
            }
    {
        float h{}, p{}, r{};
        angles(orientation(30, 90, 0), h, p, r);
        check(std::abs(p - 90) < 1e-2f && std::abs(angleDelta(30, h)) < 1e-2f, "straight up keeps its heading");
    }
    VehicleSample climb{{0, 0, 0, 500}, {80, 0, 0, 20, 110, 0}}, over{{0, 40, 180, 640}, {80, 180, 0, -20, 110, 0}};
    auto top = interpolate(climb, over, 1, .5f);
    check(top.motion.pitch > 89.f, "a loop passes nose straight up instead of spinning the heading");
    VehicleSample rollA{{0, 0, 0, 500}, {0, 170, 0, 150, 0, 0}}, rollB{{0, 15, 0, 500}, {0, -170, 0, 150, 0, 0}};
    auto rolled = interpolate(rollA, rollB, .1f, .5f);
    check(std::abs(std::abs(rolled.motion.roll) - 180) < 1e-2f && std::abs(rolled.motion.pitch) < 1e-2f, "a roll through inverted takes the short way");
    {
        // 0.2.41.1: after each presentation pass the adapter hears it once (LiveAdapter hands the cars to the game then).
        struct Counting final : MarkerAdapter {
            int passes{};
            void vehiclesPresented() override { ++passes; }
        } counting;
        counting.start();
        VehicleReplicas replicas(counting, 7, 10);
        auto enter = vehicleEnter();
        enter.vehicleControl = 0;
        replicas.apply(enter);
        replicas.render(100, 1000);
        replicas.render(101, 1016);
        check(counting.passes == 2, "one hand-over per presentation pass");
        counting.stop();
    }
    // Replicas: presented by the adapter unless this client controls the vehicle.
    MarkerAdapter adapter;
    adapter.start();
    adapter.driveVehicles(10);
    {
        VehicleReplicas replicas(adapter, 7, 10);
        auto enter = vehicleEnter();
        enter.vehicleControl = 0;
        replicas.apply(enter);
        check(replicas.handles(enter) && replicas.visible().size() == 1, "a vehicle enter makes a replica");
        replicas.render(100, 1000);
        check(adapter.vehicleBindings().size() == 1, "the adapter presents it");
        auto pose = enter;
        pose.kind = Kind::pose;
        pose.tick = 110;
        pose.position = {10, 30, 90, 3};
        pose.vehicleModel = pose.vehicleSpawn = 0;
        replicas.apply(pose);
        replicas.render(105, 1250);
        const auto shown = adapter.vehicleBindings().begin()->second;
        check(shown.pose.y > 20 && shown.pose.y < 30, "between samples");
        auto correction = pose;
        correction.teleport = true;
        correction.position.y = 50;
        replicas.apply(correction);
        replicas.render(106, 1350);
        check(adapter.vehicleBindings().begin()->second.pose.y == 50, "same-tick correction discards the path from the old vehicle location");
        pose.tick++;
        pose.teleport = true;
        replicas.apply(pose);
        pose.teleport = false;
        replicas.render(200, 6250);
        check(std::abs(adapter.vehicleBindings().begin()->second.pose.y - 30) < 1e-3f, "late samples: at most half a second of dead reckoning, then hold");
        {
            const auto &held = adapter.vehicleBindings().begin()->second.motion;
            check(held.vx == 0 && held.vy == 0 && held.vz == 0 && held.yawRate == 0,
                  "a held car is presented without motion (0.2.41.1: the game leads poses by their velocity)");
        }
        // Control: the grant arrives with a pose; the adapter drives the same vehicle.
        pose.tick = 210;
        pose.vehicleControl = 9;
        pose.position.y = 37;
        replicas.apply(pose);
        replicas.render(210, 6750);
        check(replicas.controlled() == 40 && replicas.visible().at(40).controlling, "the grant hands the vehicle to the local game");
        check(adapter.vehicleBindings().begin()->second.pose.y == 37,
              "handover aligns the driven handle to the latest server pose before the first local sample");
        Message welcome{Kind::welcome};
        welcome.session = 7;
        welcome.frameId = 12;
        welcome.frameEpoch = 5;
        auto sample = replicas.driverSample(welcome, 1, 50);
        check(sample && sample->grant == 9 && sample->entity == 40 && sample->hasVehicle && decode(encode(*sample)).hasVehicle,
              "the controller sends the local transform as a vehicle intent");
        check(replicas.conditionReport(millis()).starts_with("vehicle-model 40 0x65A46D35B8A9CFAD"), "the model readback is reported once");
        pose.tick = 220;
        pose.vehicleControl = 0;
        pose.position.y = 42;
        replicas.apply(pose);
        check(!replicas.driverSample(welcome, 2, 60) && replicas.conditionReport(millis()).empty(),
              "revoke suppresses samples and readback immediately, before render");
        replicas.render(211, 6800);
        check(adapter.vehicleBindings().begin()->second.pose.y == 42,
              "a render clock behind the authority handover cannot replay the previous driver's path");
        replicas.render(220, 7250);
        check(!replicas.controlled() && !replicas.driverSample(welcome, 2, 60), "losing the grant stops the samples");
        pose.tick++;
        pose.vehicleControl = 10;
        replicas.apply(pose);
        replicas.render(221, 7350);
        check(replicas.conditionReport(millis()).starts_with("vehicle-model 40 "), "reacquired control requests fresh model evidence");
        adapter.loseWorld();
        check(!replicas.driverSample(welcome, 3, 70) && replicas.conditionReport(millis()).empty(), "expired handle cannot provide telemetry");
        adapter.loadWorld();
        replicas.render(222, 7450);
        check(replicas.conditionReport(millis()).starts_with("vehicle-model 40 "), "recreated handle requests fresh model evidence");
        auto destroy = Message{Kind::destroy};
        destroy.session = 7;
        destroy.entity = 40;
        destroy.generation = 2;
        check(replicas.handles(destroy), "removal records of vehicle entities go to the vehicle replicas");
        replicas.apply(destroy);
        check(replicas.visible().empty() && adapter.vehicleBindings().empty(), "destroy retires the replica");
    }
    {
        VehicleReplicas replicas(adapter, 7, 20);
        auto enter = vehicleEnter();
        enter.vehicleControl = 0;
        enter.position = {};
        enter.vehicle.motion = {0, 0, 12, 0, 0, 0};
        replicas.apply(enter);
        replicas.render(100, 1000);
        replicas.render(109, 1450);
        const float predictedX = replicas.visible().at(40).shown.pose.x;
        check(predictedX > 5.f, "remote driver was extrapolated during the gap");
        auto stop = enter;
        stop.kind = Kind::pose;
        stop.tick = 115;
        stop.position.x = 1.f;
        stop.vehicle.motion = {};
        replicas.apply(stop);
        replicas.render(111, 1550);
        check(std::abs(replicas.visible().at(40).shown.pose.x - predictedX) < 3.f,
              "a delayed stop corrects the extrapolated car without jumping backwards");
        replicas.render(150, 3500);
        check(std::abs(replicas.visible().at(40).shown.pose.x - 1.f) < .01f,
              "the spectator converges to the exact stopped position");
        stop.teleport = true;
        stop.tick = 151;
        stop.position.x = 40;
        replicas.apply(stop);
        replicas.render(151, 3550);
        check(replicas.visible().at(40).shown.pose.x == 40, "explicit relocation never carries a visual offset");
    }
    {
        VehicleReplicas replicas(adapter, 7, 20);
        auto moving = vehicleEnter();
        moving.vehicleControl = 0;
        moving.position = {};
        moving.vehicle.motion = {0, 0, 60, 0, 0, 0};
        replicas.apply(moving);
        replicas.render(100, 1000);
        replicas.render(111, 1550);
        const float before = replicas.visible().at(40).shown.pose.x;
        auto parked = moving;
        parked.kind = Kind::pose;
        parked.tick = 111;
        parked.vehicle.motion = {};
        replicas.apply(parked);
        replicas.render(113, 1650);
        const float after = replicas.visible().at(40).shown.pose.x;
        check(before > 29.f && before - after > .7f && before - after < .81f,
              "a stale first snapshot cannot move a stopped spectator replica several metres in 100 ms");
    }
    adapter.stop();
}

// 0.2.41 incident: after a run of too-fast refusals the car never caught up, the client went quiet and the server kept a
// stale driver. The client resyncs (relocation flag) and the server frees silent drivers; since 0.2.41.6 a jump is always
// taken as a relocation (no speed refusals) and shown to viewers as a teleport.
class LiveLikeDriver : public MarkerAdapter {
  public:
    VehicleSample car{};
    int corrections = 0;
    // As the live game: the local game drives the car; a server correction never moves it.
    std::optional<VehicleSample> controlledVehicle(Id, Handle, const VehicleSample &) override { return car; }
    void correctVehicle(Id, Handle, const VehicleSample &) override { ++corrections; }
};
// 0.2.41.6 (tester):
// fast vehicles go out every tick, a sample settled after a tick's poses
// is still news on the next tick, and the players riding a vehicle a viewer sees stay in that viewer's player view.
void vehicleSpeedSync() {
    VehicleWorld vw(400, 440);
    Id nextEntity = 50;
    auto allocate = [&] { return nextEntity++; };
    auto canControl = [](Id s) { return s == 7; };
    SpawnedVehicle jet{"jet-1", 1000, 0x1234ull, {{0, 0, 90, 300}, {}}, "world", 7, {7}};  // a jet whose model is no "plane"
    vw.sync({jet}, allocate, canControl, 1);
    const Id grant = vw.entities().at(50).control;
    VehicleScope viewer;
    check(vw.observe(8, {300, 0, 0, 300}, "world", viewer, true, 1).size() == 1, "a viewer 300 m away sees the jet");
    Message m{Kind::intent};
    m.session = 7;
    m.entity = 50;
    m.grant = grant;
    m.hasVehicle = true;
    int poses = 0, jumps = 0;
    for (Id t = 2; t < 42; ++t) {  // 250 m/s for two seconds, a sample every tick (12.5 m apart)
        m.sequence = t;
        m.stamp = 50 * t;
        m.vehicle = {{12.5f * float(t), 0, 90, 300}, {0, 0, 250, 0, 0, 0}};
        check(vw.propose(7, m) != nullptr, "every sample reaches the gameplay side");
        if (vw.isJump(50, m.vehicle, t, 20)) ++jumps;
        // The order of the live loop: this tick's poses went out, then the sample arrives (same tick number).
        vw.settle(50, m, true, t);
        const bool snapshot = t % 2 == 0;
        for (const auto &r : vw.observe(8, {12.5f * float(t), 0, 0, 300}, "world", viewer, snapshot, t + 1))
            if (r.kind == Kind::pose) ++poses;
    }
    check(jumps == 0, "250 m/s, 12.5 m a tick, is driving, not a jump");
    check(poses == 40, ("a fast vehicle goes to its viewer on every tick, snapshot or not (" + std::to_string(poses) + " poses in 40 ticks)").c_str());
    check(vw.counters().accepted == 40 && vw.counters().refusedGameplay == 0, "nothing refused");
    // The same car at walking pace: snapshot rate only, as before.
    VehicleWorld slow(400, 440);
    nextEntity = 50;
    SpawnedVehicle car{"car-1", 1000, 0x1234ull, {{0, 0, 90, 0}, {}}, "world", 7, {7}};
    slow.sync({car}, allocate, canControl, 1);
    m.grant = slow.entities().at(50).control;
    VehicleScope watcher;
    (void)slow.observe(8, {100, 0, 0, 0}, "world", watcher, true, 1);
    poses = 0;
    for (Id t = 2; t < 42; ++t) {
        m.sequence = 100 + t;
        m.stamp = 5000 + 50 * t;
        m.vehicle = {{0.5f * float(t), 0, 90, 0}, {0, 0, 10, 0, 0, 0}};
        check(slow.propose(7, m) != nullptr, "slow sample proposed");
        slow.settle(50, m, true, t);
        for (const auto &r : slow.observe(8, {100, 0, 0, 0}, "world", watcher, t % 2 == 0, t + 1))
            if (r.kind == Kind::pose) ++poses;
    }
    check(poses == 20, ("a slow car far from the viewer keeps the 10 Hz snapshots (" + std::to_string(poses) + ")").c_str());

    // The players riding a vehicle a viewer sees stay in its player view at any distance.
    World w(20);
    const Grant viewerGrant{1, 2, 3, 1}, pilot{4, 5, 6, 1};
    w.join(viewerGrant, Pose{0, 0, 0, 0});
    w.join(pilot, Pose{300, 0, 0, 300});
    View view;
    std::set<Id> riders{pilot.entity};
    auto out = w.observe(viewerGrant, view, true, 0, &riders);
    check(std::any_of(out.begin(), out.end(), [&](const Message &r) { return r.kind == Kind::enter && r.entity == pilot.entity; }),
          "a pilot 300 m away in a jet the viewer sees is entered");
    out = w.observe(viewerGrant, view, true, 0, &riders);
    check(std::any_of(out.begin(), out.end(), [&](const Message &r) { return r.kind == Kind::pose && r.entity == pilot.entity; }),
          "and kept in view with poses");
    out = w.observe(viewerGrant, view, true, 0, nullptr);
    check(std::any_of(out.begin(), out.end(), [&](const Message &r) { return r.kind == Kind::leaveScope && r.entity == pilot.entity; }),
          "out of the jet (or the jet out of sight) the 60 m rule applies again");
}

void vehicleResync() {
    // Wire: the relocation flag rides on a driver's vehicle intent only.
    Message intent{Kind::intent};
    intent.session = 7;
    intent.entity = 40;
    intent.grant = 9;
    intent.sequence = 3;
    intent.stamp = 4;
    intent.hasVehicle = true;
    intent.vehicle = {{1, 2, 3, 4}, {}};
    check(!decode(encode(intent)).teleport, "a plain sample is no relocation");
    intent.teleport = 1;
    auto back = decode(encode(intent));
    check(back.teleport == 1 && back.hasVehicle && back.vehicle.pose.x == 1, "the relocation flag round-trips");
    auto bare = intent;
    bare.hasVehicle = false;
    bool refused = false;
    try { (void)encode(bare); } catch (const ProtocolError &) { refused = true; }
    check(refused, "no relocation without a vehicle transform");

    // Server: the movement envelope can be restarted once per interval; silent drivers are reported once.
    VehicleWorld vw(100, 120);
    Id nextEntity = 50;
    auto allocate = [&] { return nextEntity++; };
    std::set<Id> capable{7};
    auto canControl = [&](Id s) { return capable.contains(s); };
    SpawnedVehicle car{"car-1", 1000, 0x65A46D35B8A9CFADull, {{0, 0, 0, 0}, {}}, "world", 7, {7}};
    vw.sync({car}, allocate, canControl, 1);
    const Id grant = vw.entities().at(50).control;
    Message sample{Kind::intent};
    sample.session = 7;
    sample.entity = 50;
    sample.grant = grant;
    sample.sequence = 1;
    sample.stamp = 10;
    sample.hasVehicle = true;
    sample.vehicle = {{5, 0, 90, 0}, {0, 0, 10, 0, 0, 0}};
    check(vw.propose(7, sample), "driving");
    vw.settle(50, sample, true, 2);
    for (Id t = 3; t < 60; ++t) {  // the incident: every sample refused (too fast)
        sample.sequence = t;
        sample.stamp = 10 * t;
        sample.vehicle.pose.x = 400 + float(t);
        check(vw.propose(7, sample) != nullptr, "refused samples still reach the gameplay service");
        vw.settle(50, sample, false, t);
    }
    VehicleScope driver;
    auto out = vw.observe(7, {0, 0, 0, 0}, "world", driver, true, 60);
    check(out.size() == 1 && out[0].teleport == 1 && vw.entities().at(50).correction, "the controller is corrected");
    check(vw.staleDrivers(60, 40, 1200).empty(), "refused samples are not silence: the driver is not stale");
    // 0.2.41.6: speed is no reason to refuse; the gameplay side takes a jump as a relocation, every time (no interval).
    // A viewer that saw the car where it was gets the relocated pose as a teleport.
    VehicleScope watcher;
    out = vw.observe(8, {5, 0, 0, 0}, "world", watcher, true, 60);
    check(out.size() == 1 && out[0].kind == Kind::enter, "a bystander sees the car where it was last accepted");
    sample.sequence = 61;
    sample.teleport = 1;
    check(vw.propose(7, sample) != nullptr, "a flagged sample is proposed like any other");
    check(vw.isJump(50, sample.vehicle, 61, 20), "454 m from the last accepted pose at 10 m/s is a jump");
    vw.noteRelocated(50, 61);
    vw.settle(50, sample, true, 61);  // the server relocated the car where the client has it
    check(!vw.entities().at(50).correction && vw.entities().at(50).sample.pose.x == sample.vehicle.pose.x, "relocated: accepted, no correction");
    out = vw.observe(7, {0, 0, 0, 0}, "world", driver, true, 62);
    check(out.size() == 1 && out[0].teleport == 0, "the controller hears it was accepted (no teleport: its own game moved the car)");
    out = vw.observe(8, {459, 0, 0, 0}, "world", watcher, false, 62);
    check(out.size() == 1 && out[0].kind == Kind::pose && out[0].teleport == 1 && out[0].position.x == sample.vehicle.pose.x,
          "the bystander gets the relocated pose at once, as a teleport (placed there, no drive across)");
    sample.sequence = 62;
    sample.teleport = 0;
    sample.vehicle.pose.x += 0.5f;
    check(!vw.isJump(50, sample.vehicle, 62, 20), "half a metre a tick later is driving");
    vw.settle(50, sample, true, 62);
    out = vw.observe(8, {459, 0, 0, 0}, "world", watcher, true, 63);
    check(out.size() == 1 && out[0].teleport == 0, "the next pose is plain driving again");
    check(!vw.isJump(999, sample.vehicle, 63, 20), "an unknown vehicle is no jump");
    // The client goes quiet (a real incident): no sample at all for the silent period.
    check(vw.staleDrivers(62 + 300, 300, 1200).empty(), "quiet up to the limit: still the driver");
    auto stale = vw.staleDrivers(62 + 301, 300, 1200);
    check(stale.size() == 1 && stale[0].first == 7 && stale[0].second == "car-1", "a silent driver is reported for release");
    check(vw.staleDrivers(62 + 400, 300, 1200).empty(), "once per grant");
    // The seat freed, the player drives again later: a new grant, and a client that never sends is released too.
    car.driver = 0;
    car.occupants.clear();
    vw.sync({car}, allocate, canControl, 500);
    check(vw.staleDrivers(2000, 300, 1200).empty(), "no driver, nobody to release");
    car.driver = 7;
    car.occupants = {7};
    vw.sync({car}, allocate, canControl, 600);
    check(vw.staleDrivers(1800, 300, 1200).empty(), "a car may take a while to load before the first sample");
    stale = vw.staleDrivers(1801, 300, 1200);
    check(stale.size() == 1 && stale[0].first == 7, "no sample at all since the grant: released after the long limit");

    // Client: it keeps sending through the corrections and resyncs when the run lasts.
    LiveLikeDriver adapter;
    adapter.start();
    {
        VehicleReplicas replicas(adapter, 7, 20);
        auto enter = vehicleEnter();
        replicas.apply(enter);
        replicas.render(100, 1000);
        check(replicas.controlled() == 40, "the client drives the car");
        Message welcome{Kind::welcome};
        welcome.session = 7;
        welcome.frameId = 12;
        welcome.frameEpoch = 5;
        adapter.car = {{10, 20, 90, 3}, {0, 0, 0, 20, 0, 0}};
        Id seq = 1, stamp = 1000;
        auto s = replicas.driverSample(welcome, seq++, stamp);
        check(s && !s->teleport, "an ordinary sample");
        bool flagged = false;
        for (Id t = 102; t <= 142; t += 2) {  // 10 Hz teleport corrections: the server refuses every sample
            auto c = enter;
            c.kind = Kind::pose;
            c.tick = t;
            c.vehicleModel = c.vehicleSpawn = 0;
            c.teleport = 1;
            replicas.apply(c);
            adapter.car.pose.y += 2;  // 20 m/s on, 100 ms per correction
            stamp += 100;
            s = replicas.driverSample(welcome, seq++, stamp);
            check(s.has_value(), "the client keeps sending the car through the corrections");
            check(t >= 142 || !s->teleport, "a short run: plain samples (the service may catch up by itself)");
            flagged = flagged || (s->teleport == 1);
        }
        check(flagged && adapter.corrections > 0, "two seconds of corrections: the samples ask the server to take the car where it is");
        check(decode(encode(*s)).teleport == 1, "the request goes on the wire");
        stamp += 50;
        adapter.car.pose.y += 1;
        check(replicas.driverSample(welcome, seq++, stamp)->teleport == 1, "for a second, in case one sample is lost");
        auto accepted = enter;
        accepted.kind = Kind::pose;
        accepted.tick = 150;
        accepted.vehicleModel = accepted.vehicleSpawn = 0;
        accepted.teleport = 0;
        replicas.apply(accepted);
        stamp += 1100;
        adapter.car.pose.y += 20;
        s = replicas.driverSample(welcome, seq++, stamp);
        check(s && !s->teleport, "accepted again: plain samples");
        // A teleport of the local car (menu teleport, respawn, flip): flagged at once, without its fake velocity.
        adapter.car.pose.x += 800;
        stamp += 50;
        s = replicas.driverSample(welcome, seq++, stamp);
        check(s && s->teleport == 1 && s->vehicle.motion.vy == 0, "a jump no driving explains is a relocation");
        stamp += 1050;
        adapter.car.pose.y += 21;
        s = replicas.driverSample(welcome, seq++, stamp);
        check(s && !s->teleport, "fast ordinary driving is never flagged");
    }
    adapter.stop();
}

// C016: in-session latency (client/rtt.hpp) and the server's UI profile (shared/ui_profile.hpp).
void sessionLatency() {
    client::RttTracker rtt;
    check(std::string(rtt.state(0)) == "unavailable" && rtt.smoothedMs() == -1, "no latency before the first reply");
    check(rtt.due(1000), "first probe due at once");
    rtt.sent(7, 1000);
    check(!rtt.due(1500), "one probe every 2 s");
    check(!rtt.reply(8, 1040), "another request's reply is not a probe");
    check(rtt.reply(7, 1040) && rtt.lastMs() == 40 && rtt.smoothedMs() == 40, "first sample taken as is");
    check(!rtt.reply(7, 1050), "a duplicate reply is ignored");
    check(rtt.due(3000), "next probe after the interval");
    rtt.sent(9, 3000);
    check(rtt.reply(9, 3120) && rtt.lastMs() == 120 && rtt.smoothedMs() == 60, "smoothed: 40 + 0.25 * (120 - 40)");
    check(std::string(rtt.state(4000)) == "live", "live while replies arrive");
    check(std::string(rtt.state(3119)) == "live", "a clock read just before the reply is not a lost connection");
    rtt.sent(11, 5000);
    check(rtt.expire(9999) == 0 && rtt.expire(10000) == 1 && rtt.lost() == 1, "an unanswered probe is lost after 5 s");
    check(std::string(rtt.state(3120 + 7001)) == "stale", "stale when no reply for interval + timeout");
    check(rtt.samples() == 2, "lost probes are not samples");
    // Reserve three simultaneous starts, wait while full, then reuse the one released.
    std::vector<Pose> occupied;
    const auto clear = [&](Pose candidate) {
        return std::none_of(occupied.begin(), occupied.end(), [&](Pose p) { return marina::overlaps(p, candidate, 2); });
    };
    for (const Pose &expected : marina::starts) {
        auto point = marina::available(42, clear);
        check(point && point->x == expected.x && point->heading == 42, "distinct marina reservation");
        occupied.push_back(*point);
    }
    check(!marina::available(42, clear), "full marina cannot stack a fourth character");
    occupied.erase(occupied.begin()+1);
    check(marina::available(42, clear)->x == marina::starts[1].x, "a disconnect frees its particular slot");
    check(marina::overlaps(marina::starts[0], marina::starts[1], 6), "vehicle clearance covers adjacent marina slots");
    // 0.2.43 real-PC audit: one car parked by the middle slot blocked all three; joiners without a home waited on "world".
    {
        const Pose parked{marina::starts[1].x + 3.f, marina::starts[1].y, 0, marina::starts[1].z};
        int blocked = 0;
        for (const Pose &slot : marina::starts) blocked += marina::vehicleBlocks(parked, slot, false);
        check(blocked == 0, "an empty car parked 3 m from the middle slot blocks none of the three");
        for (const Pose &slot : marina::starts) blocked += marina::vehicleBlocks(parked, slot, true);
        check(blocked >= 2, "an occupied one there still keeps the near slots free (it may move off)");
        check(marina::vehicleBlocks(marina::starts[0], marina::starts[0], false), "an empty car on the spot itself blocks it");
        // Every slot taken by players: wait, then after crowdedAfterMs a slot only vehicles must leave free.
        const auto none = [](Pose) { return false; };
        const auto noCars = [&](Pose p) { return !marina::vehicleBlocks(Pose{marina::starts[0].x, marina::starts[0].y, 0, marina::starts[0].z}, p, false); };
        bool crowded = false;
        check(!marina::choose(42, none, noCars, marina::crowdedAfterMs - 1, crowded) && !crowded, "every slot taken: wait a moment");
        const auto late = marina::choose(42, none, noCars, marina::crowdedAfterMs, crowded);
        check(late && crowded && late->x == marina::starts[1].x && late->heading == 42,
              "then the first slot no car stands on (never a join that waits until the loading timeout)");
        const auto free = marina::choose(42, [](Pose) { return true; }, noCars, 0, crowded);
        check(free && !crowded && free->x == marina::starts[0].x, "a clear slot first, as before");
    }
    // SixM Online: the home spawn wins over the marina slots; the marina stays the fallback (server/home_spawn.hpp).
    {
        occupied.clear();
        const Pose home{-569.5f, -613.9f, 6.f, 2.4f};
        auto first = homespawn::destination(home, true, 42, clear);
        check(first && first->x == home.x && first->y == home.y && first->z == home.z, "a home beats the marina slots");
        occupied.push_back(*first);
        auto second = homespawn::destination(home, true, 42, clear);
        check(second && std::hypot(second->x - home.x, second->y - home.y) > 2.4f &&
              std::hypot(second->x - home.x, second->y - home.y) < 2.6f && second->z == home.z, "a shared building: beside the doorstep");
        occupied.push_back(*second);
        for (int i = 0; i < 3; ++i) occupied.push_back(*homespawn::destination(home, true, 42, clear));
        auto spill = homespawn::destination(home, true, 42, clear);
        check(spill && spill->x == marina::starts[0].x && spill->heading == 42, "every point at the home taken: a marina slot");
        check(homespawn::destination(std::nullopt, true, 42, clear)->x == marina::starts[0].x, "no home: a marina slot");
        check(!homespawn::destination(std::nullopt, false, 42, clear), "no home and no marina: the server spawn");
        check(homespawn::destination(home, false, 42, [](Pose) { return false; })->x == home.x,
              "community realms keep the unchecked home placement");
        check(!homespawn::atHome(Pose{NAN, 0, 0, 0}, clear), "a non-finite home is ignored");
        occupied.clear();
        // The owner's [[vitals.spawn_points]] with join = true are the join points (server/join_spawn.hpp).
        const Pose city{812.5f, -240.f, 90.f, 21.f}, airport{-900.f, 1200.f, 0.f, 14.f};
        check(joinspawn::configured({{city, false}, {airport, false}}).empty(), "points without join = true (hospitals) are for respawns only");
        check(joinspawn::configured({{city, false}, {airport, true}}).size() == 1, "only the marked ones are join points");
        check(joinspawn::own({{city, false}}) && !joinspawn::own({{marina::starts[0], false}, {{0, 0, 0, 0}, false}}), "the stock points need no hint");
        check(joinspawn::configured({{city, true}, {{NAN, 0, 0, 0}, true}, {{5e6f, 0, 0, 0}, true}}).size() == 1, "a point no game takes is left out");
        const std::vector<Pose> points{city, airport};
        const auto never = [](Pose) { return false; };
        auto joined = joinspawn::choose(points, clear, clear, 0);
        check(joined && joined->at.x == city.x && joined->kind == joinspawn::Kind::clear, "the first point in the file");
        for (int i = 0; i < 5; ++i) occupied.push_back(joinspawn::choose(points, clear, clear, 0)->at);
        joined = joinspawn::choose(points, clear, clear, 0);
        check(joined && joined->at.x == airport.x, "a full point: the next one");
        occupied.clear();
        const auto always = [](Pose) { return true; };
        check(!joinspawn::choose(points, never, always, 14999), "every point full: wait for a spot");
        joined = joinspawn::choose(points, never, always, 15000);
        check(joined && joined->kind == joinspawn::Kind::crowded, "then beside other players");
        check(!joinspawn::choose(points, never, never, 29999), "a car on every spot: wait");
        joined = joinspawn::choose(points, never, never, 30000);
        check(joined && joined->kind == joinspawn::Kind::any && joined->at.x == city.x, "but never for ever");
        // 0.2.43: a home entrance at heading 270 (the Y Hotel) made an offer the game refused: the join stayed at "world".
        // The offer's heading is always in (-180, 180], so the game takes it (adapters/larp/spawn_offer.hpp).
        const Pose yHotel{-1210.5f, -1569.f, 270.f, 4.6f};
        const auto atDoor = homespawn::destination(yHotel, true, 42, clear);
        check(atDoor.has_value(), "a 270 degree home is a destination");
        const auto doorText = homespawn::offerText(5, 1, 17, 3, *atDoor, 0, true);
        check(doorText.find("\"heading\":" + std::to_string(-90.f) + ",\"placement\":\"any\"") != std::string::npos &&
              doorText.find("\"x\":" + std::to_string(yHotel.x) + ",") != std::string::npos,
              "the server emits the Y Hotel coordinates and normalized placement without a client SDK");
#ifdef SIXM_TEST_LARP_CHANNEL
        const auto offer = larp::readSpawnOffer(doorText, 17, 3);
        check(offer && offer->target.heading == -90.f && offer->placeAnywhere && offer->target.x == yHotel.x,
              "a 270 degree home spawns: the game takes the offer, facing -90 (the same direction)");
#endif
        for (double h = -1080; h <= 1080; h += 7.5) {
            const float n = normalHeading(h);
            check(n > -180.f && n <= 180.f && std::abs(std::remainder(double(n) - h, 360.0)) < 1e-3, "every heading lands in (-180, 180]");
            const auto currentText = homespawn::offerText(5, 2, 17, 3, Pose{1, 2, float(h), 3}, 30, false);
            check(currentText.find("\"heading\":" + std::to_string(n) + ",\"admission\":\"current\"") != std::string::npos,
                  "the server emits the normalized heading for every current-location offer");
#ifdef SIXM_TEST_LARP_CHANNEL
            check(larp::readSpawnOffer(currentText, 17, 3).has_value(),
                  "no heading makes an offer the game refuses");
#endif
        }
        check(normalHeading(180) == 180.f && normalHeading(-180) == 180.f && normalHeading(540) == 180.f && normalHeading(NAN) == 0.f,
              "180 and -180 are 180; not finite is 0");
        // 0.2.43 real-PC audit: a clock rate above 120 made the game drop the whole world state (world_settings.hpp).
        check(clampTimeScale(500) == 120 && clampTimeScale(120) == 120 && clampTimeScale(30) == 30 && clampTimeScale(0) == 0 &&
                  clampTimeScale(-2) == 1 && clampTimeScale(NAN) == 1 && maxTimeScale == 120,
              "the world clock's rate is sent within 0-120");
    }
    // Re-admission after a mid-session pause (shared/spawn_pose.hpp withinResume).
    const Pose last{100, 200, 10, 0};
    check(withinResume({104, 200, 90, 0}, last, 40000), "a pause: back 4 m away (any heading) is accepted");
    check(withinResume(last, last, 0) && !withinResume({101, 200, 10, 0}, last, 0), "suspending gives no free displacement");
    check(withinResume({100, 205, 10, 0}, last, 500) && !withinResume({100, 206, 10, 0}, last, 500), "server elapsed on-foot budget");
    check(withinResume({100, 230, 10, 0}, last, 3600000) && !withinResume({100, 231, 10, 0}, last, 3600000), "long pause has a bounded recovery radius");
    check(!withinResume({NAN, 200, 10, 0}, last, 1000), "non-finite refused");
    // SixM Online current-location admission (shared/spawn_pose.hpp withinAdmission).
    const Pose spawnPoint{0, 0, 0, 2};
    check(withinAdmission({600, 0, 90, 5}, spawnPoint, 3000) && !withinAdmission({3001, 0, 0, 2}, spawnPoint, 3000), "within the radius, any heading");
    check(!withinAdmission({10, 0, 0, 400}, spawnPoint, 3000) && !withinAdmission({10, 0, 0, 2}, spawnPoint, 0), "not 300 m above, and off when the radius is 0");
    check(!withinAdmission({NAN, 0, 0, 2}, spawnPoint, 3000) && !withinAdmission({0, 0, 0, INFINITY}, spawnPoint, 3000), "non-finite refused");
    // [ui] profile
    const auto def = uiprofile::make("", nullptr, nullptr);
    check(def.name == "freeroam", "default profile is freeroam");
    check(std::find(def.resources.begin(), def.resources.end(), "bank") == def.resources.end() &&
              std::find(def.resources.begin(), def.resources.end(), "inventory") == def.resources.end(),
          "freeroam enables no bank or inventory page");
    check(std::find(def.modules.begin(), def.modules.end(), "economy") == def.modules.end(), "freeroam HUD has no economy block");
    const std::vector<std::string> rpRes{"notifications", "bank", "inventory", "bank"}, rpMods{"vitals", "economy", "needs"};
    const auto rp = uiprofile::make("roleplay", &rpRes, &rpMods);
    check(rp.resources.front() == "hud" && rp.resources.size() == 4, "the core HUD is always enabled; duplicates dropped");
    check(rp.modules.size() == 3, "a roleplay server enables economy and needs");
    const std::vector<std::string> onRes{"hud", "notifications", "character"},
        onMods{"vitals", "vehicle", "economy", "rank", "objective", "race"};
    const auto online = uiprofile::make("online", &onRes, &onMods);
    check(online.name == "online" && online.modules == onMods, "SixM Online: the online profile with rank, objective and race");
    bool threw = false;
    const std::vector<std::string> bad{"vitals", "x-ray"};
    try { (void)uiprofile::make("", nullptr, &bad); } catch (const std::invalid_argument &) { threw = true; }
    check(threw, "an unknown module stops the server");
    threw = false;
    const std::vector<std::string> badRes{"Bank!"};
    try { (void)uiprofile::make("", &badRes, nullptr); } catch (const std::invalid_argument &) { threw = true; }
    check(threw, "an invalid resource id stops the server");
    const auto ev = uiprofile::eventText(def, "SixM \"Freeroam\" Alpha");
    check(ev.find("\"name\":\"ui.profile\",\"script\":false") != std::string::npos && ev.find("\\\"Freeroam\\\"") != std::string::npos,
          "ui.profile event escapes the server name");
}
#ifdef SIXM_TEST_LARP_CHANNEL
// C016: the in-game session status follows only this connection's own lifecycle.
// SixM Online native-first presentation (shared/presentation.hpp).
void presentation() {
    {
        // The character creator's look (online.look): the person's 64-bit key, or the story character.
        Presentation look;
        look.setSession(3);
        check(!look.record().lookRevision, "no look until the server says one");
        check(look.apply(R"({"t":"event","name":"online.look","script":true,"data":{"model":"a","model_key":"FAAFCB17DB4446FE","outfit":"6b1a931d"}})", 10) &&
              look.record().lookModel == 0xFAAFCB17DB4446FEull && look.record().lookOutfit == 0x6B1A931Du && look.record().lookRevision == 1,
              "a person: key and outfit");
        check(look.apply(R"({"t":"event","name":"online.look","script":true,"data":{"model":"","model_key":""}})", 20) &&
              !look.record().lookModel && look.record().lookRevision == 2, "the story character is a look too");
        check(!look.apply(R"({"t":"event","name":"online.look","script":true,"data":{"model_key":"12345"}})", 30) &&
              !look.apply(R"({"t":"event","name":"online.look","script":true,"data":{"model_key":"000000000000000Z"}})", 30) &&
              look.record().lookRevision == 2, "a key that is not 16 hex digits changes nothing");
        // Body shape: online.look {shape} for this player, online.bodies for everyone else.
        check(look.apply(R"({"t":"event","name":"online.look","script":true,"data":{"model":"a","model_key":"FAAFCB17DB4446FE","shape":{"fat":-35,"muscle":80}}})", 40) &&
              look.record().lookFat == -35 && look.record().lookMuscle == 80, "the look carries its body shape");
        check(look.apply(R"({"t":"event","name":"online.look","script":true,"data":{"model":"a","model_key":"FAAFCB17DB4446FE","shape":{"fat":400,"muscle":-90}}})", 41) &&
              !look.record().lookFat && !look.record().lookMuscle, "a shape outside the ranges is the person's own body");
        check(look.apply(R"({"t":"event","name":"online.bodies","script":true,"data":{"full":true,"bodies":[{"session":"7","fat":60,"muscle":0},{"session":"3","fat":10,"muscle":10},{"session":"8","fat":0,"muscle":-40},{"session":"x9","fat":5,"muscle":5},{"session":"9","fat":101,"muscle":0}]}})", 50),
              "the whole list");
        auto peer = [&](std::uint64_t s) -> const PresentationRecord::PeerBody * {
            for (const auto &b : look.record().peerBodies) if (b.session == s) return &b;
            return nullptr;
        };
        check(peer(7) && peer(7)->fat == 60 && peer(8) && peer(8)->muscle == -40 && !peer(3) && !peer(9),
              "other players' bodies; never this player's own, never a value out of range or a bad session");
        const auto rev = look.record().peerBodiesRevision;
        check(look.apply(R"({"t":"event","name":"online.bodies","script":true,"data":{"full":false,"bodies":[{"session":"7","fat":0,"muscle":0},{"session":"12","fat":-100,"muscle":100}]}})", 60) &&
              !peer(7) && peer(8) && peer(12) && peer(12)->fat == -100 && look.record().peerBodiesRevision == rev + 1,
              "a change: 0, 0 removes a body, another is added, the rest stay");
        check(look.apply(R"({"t":"event","name":"online.bodies","script":true,"data":{"full":true,"bodies":{}}})", 70) &&
              !peer(8) && !peer(12), "an empty whole list (a Lua {}) clears them");
        check(!look.apply(R"({"t":"event","name":"online.bodies","script":true,"data":{"full":true}})", 80), "no list: nothing");
        look.apply(R"({"t":"event","name":"online.bodies","script":true,"data":{"full":true,"bodies":[{"session":"7","fat":60,"muscle":0}]}})", 90);
        look.setSession(4);
        check(!look.record().lookRevision && !look.record().lookModel, "another session starts without a look");
        check(!look.record().lookFat && !peer(7), "and without anyone's body");
    }
    {
        // Audit 0.2.40 B1: two clients, A (session 3) and B (session 4). The game finds a body for a replica by the
        // replica's network entity: every replica carries the viewer's own session, so a lookup by session never matched.
        Presentation a, b;
        a.setSession(3);
        b.setSession(4);
        const char *body = R"({"t":"event","name":"online.bodies","script":true,"data":{"full":false,"bodies":[{"session":"3","entity":"9001","fat":60,"muscle":0}]}})";
        a.apply(body, 10);
        b.apply(body, 10);
        int fat = 0, muscle = 0;
        check(peerBodyOf(b.record(), 9001, fat, muscle) && fat == 60 && !muscle, "B finds A's body on A's replica (entity 9001)");
        check(!peerBodyOf(b.record(), 4, fat, muscle) && !fat, "the replica's own session (B's) is not a lookup key");
        check(!peerBodyOf(b.record(), 3, fat, muscle), "nor is A's session");
        check(!peerBodyOf(a.record(), 9001, fat, muscle), "A never gets its own body as someone else's");
        b.apply(R"({"t":"event","name":"online.bodies","script":true,"data":{"full":false,"bodies":[{"session":"3","fat":20,"muscle":5}]}})", 20);
        check(peerBodyOf(b.record(), 9001, fat, muscle) && fat == 20 && muscle == 5, "a change without an entity keeps the one known");
        b.apply(R"({"t":"event","name":"online.bodies","script":true,"data":{"full":false,"bodies":[{"session":"3","entity":"9002","fat":20,"muscle":5}]}})", 30);
        check(!peerBodyOf(b.record(), 9001, fat, muscle) && peerBodyOf(b.record(), 9002, fat, muscle) && fat == 20,
              "A respawned: the body follows the new entity");
        b.apply(R"({"t":"event","name":"online.bodies","script":true,"data":{"full":false,"bodies":[{"session":"3","entity":"x1","fat":90,"muscle":0}]}})", 40);
        check(peerBodyOf(b.record(), 9002, fat, muscle) && fat == 20, "a bad entity drops that entry");
        b.apply(R"({"t":"event","name":"online.bodies","script":true,"data":{"full":false,"bodies":[{"session":"5","fat":40,"muscle":0}]}})", 50);
        check(!peerBodyOf(b.record(), 0, fat, muscle), "a player not in the world yet (no entity) matches no replica");
        b.apply(R"({"t":"event","name":"online.bodies","script":true,"data":{"full":false,"bodies":[{"session":"3","entity":"9002","fat":0,"muscle":0}]}})", 60);
        check(!peerBodyOf(b.record(), 9002, fat, muscle) && !fat, "0, 0: A's replica gets A's own body back");
    }
    {
        // 0.2.40: body type, per-part body and face (shared/body_look.hpp) with online.look and online.bodies.
        Presentation p;
        p.setSession(4);
        check(p.apply(R"({"t":"event","name":"online.look","script":true,"data":{"model":"a","model_key":"FAAFCB17DB4446FE","shape":{"fat":10,"muscle":0,"v":2,"type":"athletic","parts":{"chest_muscle":45,"belly_fat":-50,"wings":9},"face":{"jaw_width":-30,"chin_size":101,"eye_size":2.5}}}})", 10),
              "a look with a detail");
        const auto &d = p.record().lookDetail;
        check(d.type == look::athletic && d.parts[look::chestMuscle] == 45 && d.parts[look::bellyFat] == -50 &&
                  d.face[look::jawWidth] == -30 && !d.face[look::chinSize] && !d.face[look::eyeSize],
              "type, parts and face read by key; out of range, not whole and unknown keys left out");
        check(lookShapeOf(p.record()).fat == 10 && lookShapeOf(p.record()).d.parts[look::chestMuscle] == 45, "lookShapeOf");
        check(p.apply(R"({"t":"event","name":"online.look","script":true,"data":{"model":"a","model_key":"FAAFCB17DB4446FE","shape":{"fat":0,"muscle":0}}})", 20) &&
                  !p.record().lookDetail.any() && p.record().lookDetail.type == look::own,
              "a look without a detail is the person's own face and body");
        check(p.apply(R"({"t":"event","name":"online.bodies","script":true,"data":{"full":true,"bodies":[{"session":"3","entity":"9001","fat":0,"muscle":0,"face":{"cheeks_out":40}},{"session":"5","entity":"9005","fat":0,"muscle":0,"parts":{"hip_width":60},"type":"curvy"}]}})", 30),
              "bodies with a detail");
        look::Shape s;
        check(peerBodyOf(p.record(), 9001, s) && !s.fat && s.d.face[look::cheeksOut] == 40 && !s.d.anyParts(),
              "a body with only a face shape is kept (fat and muscle 0)");
        check(peerBodyOf(p.record(), 9005, s) && s.d.parts[look::hipWidth] == 60, "parts travel too");
        check(p.apply(R"({"t":"event","name":"online.bodies","script":true,"data":{"full":false,"bodies":[{"session":"3","entity":"9001","fat":0,"muscle":0}]}})", 40) &&
                  !peerBodyOf(p.record(), 9001, s) && peerBodyOf(p.record(), 9005, s),
              "all 0 and no detail removes one");
        // The detail writer the menu's requests and the look file use: sparse, in table order, parseable back.
        look::ShapeDetail w{};
        look::applyType(w, look::curvy);
        w.face[look::jawWidth] = -30;
        char text[600];
        check(look::writeDetailJson(w, text, sizeof text) &&
                  std::string(text).find(R"("type":"curvy","parts":{"chest_fat":30,"belly_fat":-20,)") == 0 &&
                  std::string(text).find(R"("face":{"jaw_width":-30})") != std::string::npos,
              "writeDetailJson");
        msix::rt::json::Value parsed;
        msix::rt::json::ParseError perr;
        const bool parsedOk = msix::rt::json::parse(std::string("{") + text + "}", parsed, perr);
        look::ShapeDetail back{};
        if (parsedOk) look::readDetail(parsed, back);
        check(parsedOk && back.sameAs(w), "what is written reads back the same");
        char small[20];
        check(!look::writeDetailJson(w, small, sizeof small), "a buffer too small says so");
        look::ShapeDetail own{};
        check(look::writeDetailJson(own, text, sizeof text) && std::string(text) == R"("type":"own","parts":{},"face":{})",
              "own: empty objects");
        check(look::typeOfParts(w) == look::curvy && (w.parts[look::chestFat] = 31, look::typeOfParts(w)) == look::custom,
              "a part changed from the preset is custom");
    }
    {
        // Outfits (0.2.40): online.look {outfit} for this player, online.outfits for everyone else, by network entity.
        Presentation a, b;
        a.setSession(3);
        b.setSession(4);
        check(b.apply(R"({"t":"event","name":"online.look","script":true,"data":{"model":"a","model_key":"2D0764B63AE0CB7E","outfit":"BF8C5F40"}})", 5) &&
              b.record().lookOutfit == 0xBF8C5F40u, "the look carries its outfit");
        const char *wear = R"({"t":"event","name":"online.outfits","script":true,"data":{"full":true,"outfits":[{"session":"3","entity":"9001","model_key":"2D0764B63AE0CB7E","outfit":"F55B4ADD"},{"session":"4","entity":"77","model_key":"2D0764B63AE0CB7E","outfit":"F55B4ADD"},{"session":"6","entity":"55","model_key":"zz","outfit":"F55B4ADD"},{"session":"8","entity":"56","model_key":"2D0764B63AE0CB7E","outfit":"F55B4ADDX"}]}})";
        check(a.apply(wear, 10) && b.apply(wear, 10), "the whole list");
        std::uint64_t model = 0;
        std::uint32_t outfit = 0;
        check(peerOutfitOf(b.record(), 9001, model, outfit) && model == 0x2D0764B63AE0CB7Eull && outfit == 0xF55B4ADDu,
              "B finds A's outfit and person on A's replica (entity 9001)");
        check(!peerOutfitOf(a.record(), 9001, model, outfit) && !outfit, "A never gets its own outfit as someone else's");
        check(!peerOutfitOf(b.record(), 77, model, outfit) && !peerOutfitOf(b.record(), 55, model, outfit) &&
              !peerOutfitOf(b.record(), 56, model, outfit), "never this player's own, a bad person or a bad outfit");
        const auto rev = b.record().peerOutfitsRevision;
        b.apply(R"({"t":"event","name":"online.outfits","script":true,"data":{"full":false,"outfits":[{"session":"3","model_key":"2D0764B63AE0CB7E","outfit":"BF8C5F40"}]}})", 20);
        check(peerOutfitOf(b.record(), 9001, model, outfit) && outfit == 0xBF8C5F40u && b.record().peerOutfitsRevision == rev + 1,
              "a change without an entity keeps the one known");
        b.apply(R"({"t":"event","name":"online.outfits","script":true,"data":{"full":false,"outfits":[{"session":"3","entity":"9002","model_key":"2D0764B63AE0CB7E","outfit":"BF8C5F40"}]}})", 30);
        check(!peerOutfitOf(b.record(), 9001, model, outfit) && peerOutfitOf(b.record(), 9002, model, outfit),
              "A respawned: the outfit follows the new entity");
        b.apply(R"({"t":"event","name":"online.outfits","script":true,"data":{"full":false,"outfits":[{"session":"3","entity":"9002","model_key":"2D0764B63AE0CB7E","outfit":""}]}})", 40);
        check(!peerOutfitOf(b.record(), 9002, model, outfit) && !outfit, "\"\": A has no outfit any more");
        b.apply(R"({"t":"event","name":"online.outfits","script":true,"data":{"full":false,"outfits":[{"session":"3","entity":"9002","outfit":"","pieces":{"coveralls":"0CAF03B6"}}]}})", 45);
        check(b.record().peerPieces[0].session == 3 && b.record().peerPieces[0].entity == 9002 && b.record().peerPieces[0].pieces.count == 1 &&
                  b.record().peerOutfits[0].outfit == 0, "pieces without an outfit (a hero's costume): over the body they have");
        b.apply(R"({"t":"event","name":"online.outfits","script":true,"data":{"full":false,"outfits":[{"session":"3","entity":"9002","outfit":""}]}})", 46);
        check(!b.record().peerPieces[0].session, "neither: forgotten");
        check(b.apply(R"({"t":"event","name":"online.outfits","script":true,"data":{"full":true,"outfits":{}}})", 50) &&
              !b.apply(R"({"t":"event","name":"online.outfits","script":true,"data":{"full":true}})", 60), "an empty list clears; no list: nothing");
        b.apply(wear, 70);
        b.setSession(5);
        check(!peerOutfitOf(b.record(), 9001, model, outfit), "another session starts without anyone's outfit");
    }
    {
        Presentation early;  // events right after login can come before the client binds the session
        early.apply("{\"t\":\"event\",\"name\":\"online.objective\",\"script\":true,\"data\":{\"text\":\"Go\",\"x\":1,\"y\":2,\"z\":3}}", 5);
        early.setSession(9);
        check(std::string(early.record().objective) == "Go" && early.record().destination.set && early.record().session == 9,
              "binding the first session keeps what arrived before it");
        early.clear();
        check(!early.record().objective[0] && !early.record().destination.set && !early.record().session, "clear() empties it");
    }
    Presentation p;
    p.setFlags(PresentationRecord::gameText | PresentationRecord::gameWaypoint | PresentationRecord::gameHealth);
    p.setSession(5);
    auto ev = [](const char *name, const std::string &data, bool script = true) {
        return std::string("{\"t\":\"event\",\"name\":\"") + name + "\",\"script\":" + (script ? "true" : "false") + ",\"data\":" + data + "}";
    };
    check(!p.apply(ev("online.objective", R"({"text":"x"})", false), 1), "an online.* event that is not a resource event is ignored");
    check(!p.apply(ev("bank.opened", "{}"), 1), "other resource events are ignored");
    check(!p.apply("not json", 1) && !p.apply(ev("online.race.position", R"({"position":"1"})"), 1), "bad input is ignored");
    check(p.apply(ev("online.objective", R"({"text":"Go to the trial start","x":10,"y":20,"z":3})"), 100), "objective");
    auto r = p.record();
    check(std::string(r.objective) == "Go to the trial start" && r.destination.set && r.destination.x == 10 && r.destinationRevision == 1,
          "an objective with a position becomes the GPS destination");
    p.apply(ev("online.objective", R"({"text":"Go to the trial start","x":10,"y":20,"z":3})"), 150);
    check(p.record().destinationRevision == 1, "the same destination is not set again");
    p.apply(ev("online.race.lobby", R"({"race_id":"t1","name":"Marina Sprint","mode":"foot","players":2,"max_players":8,"starts_in_ms":5000})"), 200);
    check(p.record().racers == 2 && p.record().maxRacers == 8 && p.record().lobbyEndsAt == 5200 && p.record().raceTimeMs == -1,
          "the lobby: players, capacity and when it starts");
    p.apply(ev("online.race.countdown", R"({"seconds":0})"), 1000);
    check(p.record().lobbyEndsAt == 0, "the countdown replaces the lobby timer");
    p.apply(ev("online.race.checkpoint", R"({"index":1,"total":6,"lap":1,"laps":1,"next":{"x":50,"y":60,"z":2,"radius":6},"after":{"x":90,"y":60,"z":2,"radius":6}})"), 1000);
    r = p.record();
    check(r.raceActive && r.raceFoot && std::string(r.raceName) == "Marina Sprint" && r.raceStart == 1000 && r.next.set && r.after.set,
          "lobby, go and the first checkpoint");
    check(r.destination.x == 50 && r.destinationRevision == 2, "during a race the GPS leads to the next checkpoint");
    check(r.checkpoint == 0 && r.checkpoints == 6, "the HUD counts checkpoints passed: 0/6 at the start");
    {
        // The next two checkpoints as the game's own blips: objective, then minor objective.
        int next = 0, after = 0;
        for (const auto &b : r.blips) {
            next += b.id && b.style == 0x1857A152u && b.x == 50;
            after += b.id && b.style == 0x0C19DA63u && b.x == 90;
        }
        check(next == 1 && after == 1, "next checkpoint and the one after as objective and minor objective blips");
        const auto revision = r.blipsRevision;
        p.apply(ev("online.race.checkpoint", R"({"index":5,"total":6,"lap":1,"laps":1,"next":{"x":150,"y":60,"z":2,"radius":6},"after":{"x":190,"y":60,"z":2,"radius":6},"best_lap_ms":null})"), 1500);
        int finish = 0, objective = 0;
        for (const auto &b : p.record().blips) { finish += b.id && b.style == 0xEF260B80u && b.x == 190; objective += b.id && b.style == 0x1857A152u && b.x == 150; }
        check(finish == 1 && objective == 1 && p.record().blipsRevision > revision && p.record().checkpoint == 4,
              "the finish line is a race finish blip; CHECKPOINT 4/6 once four are passed");
        p.apply(ev("online.race.checkpoint", R"({"index":5,"total":6,"lap":1,"laps":1,"next":{"x":150,"y":60,"z":2,"radius":6},"after":{"x":190,"y":60,"z":2,"radius":6}})"), 1600);
        check(p.record().blipsRevision == revision + 1, "the same checkpoints do not touch the blips again");
        p.apply(ev("online.race.checkpoint", R"({"index":1,"total":6,"lap":1,"laps":1,"next":{"x":50,"y":60,"z":2,"radius":6},"after":{"x":90,"y":60,"z":2,"radius":6}})"), 1700);
    }
    p.apply(ev("online.race.missed", R"({"index":2,"total":6})"), 1800);
    check(p.record().missedAt == 1800, "a missed checkpoint hint");
    p.apply(ev("online.race.respawn", R"({"race_id":"t1","x":20,"y":60,"z":2,"heading":90,"checkpoint":0,"lap":1})"), 1900);
    check(p.record().respawnAt.set && p.record().respawnAt.x == 20 && p.record().respawnHeading == 90 && p.record().respawnSerial == 1 &&
              p.record().respawnStamp == 1900, "respawn: where the game places the racer, once per serial");
    check(!p.apply(ev("online.race.respawn", R"({"x":20,"y":60,"z":2})"), 1950) && p.record().respawnSerial == 1, "a respawn needs a heading");
    check(p.record().respawnKind == 0, "a checkpoint respawn");
    {
        // 0.2.42 (record 19): the start gate, its aim down the road, checkpoint 1, the leg into `next`, the finish flag, and
        // the grid slot as a placement of its own kind. A side record, so the race above is not disturbed.
        Presentation q;
        q.setFlags(PresentationRecord::gameText);
        q.setSession(5);
        q.apply(ev("online.race.lobby", R"({"race_id":"t2","name":"Dash","mode":"vehicle","players":1,"max_players":8,"starts_in_ms":5000,)"
                                        R"("start":{"x":1,"y":2,"z":3,"radius":30},"start_aim":{"x":11,"y":2,"z":3},"first":{"x":200,"y":2,"z":3,"radius":16}})"), 100);
        auto s = q.record();
        check(s.raceStartAt.set && s.raceStartAt.x == 1 && s.raceStartAt.radius == 30 && s.raceStartAim.set && s.raceStartAim.x == 11 &&
                  s.raceFirstAt.set && s.raceFirstAt.x == 200,
              "the lobby: the start gate, its aim and checkpoint 1");
        q.apply(ev("online.race.grid", R"({"race_id":"t2","slot":2,"x":-4,"y":0.1,"z":3,"heading":90})"), 150);
        s = q.record();
        check(s.respawnKind == 1 && s.respawnSerial == 1 && s.respawnAt.x == -4 && s.respawnHeading == 90 && s.respawnStamp == 150,
              "the grid slot: a placement like a respawn, of its own kind");
        q.apply(ev("online.race.checkpoint", R"({"index":1,"total":2,"lap":1,"laps":1,"next":{"x":200,"y":2,"z":3,"radius":16},)"
                                             R"("after":{"x":400,"y":2,"z":3,"radius":16},"from":{"x":1,"y":2,"z":3},"finish":false})"), 1000);
        s = q.record();
        check(s.raceNextFrom.set && s.raceNextFrom.x == 1 && !s.raceNextFinish, "checkpoint 1: the leg from the start");
        q.apply(ev("online.race.checkpoint", R"({"index":2,"total":2,"lap":1,"laps":1,"next":{"x":400,"y":2,"z":3,"radius":16},)"
                                             R"("from":{"x":200,"y":2,"z":3},"finish":true})"), 2000);
        s = q.record();
        check(s.raceNextFrom.x == 200 && s.raceNextFinish == 1 && !s.after.set, "the finish line: flagged, the leg from checkpoint 1");
        q.apply(ev("online.race.ended", R"({"race_id":"t2","reason":"finished"})"), 3000);
        s = q.record();
        check(!s.raceStartAt.set && !s.raceStartAim.set && !s.raceFirstAt.set && !s.raceNextFrom.set && !s.raceNextFinish,
              "the race's end clears the start and the finish");
    }
    {
        // The race start circles (21, online.race.areas, 0.2.43 [auto_join]): the list replaces the last, bad entries dropped.
        Presentation q;
        q.setFlags(PresentationRecord::gameText);
        q.setSession(6);
        check(q.apply(ev("online.race.areas", R"({"areas":[{"id":"marina-dash","name":"Marina Dash","x":-57.4,"y":-16.7,"z":2.2,"radius":10},)"
                                              R"({"id":"bad","name":"No point"},{"id":"big","name":"Too big","x":1,"y":1,"z":1,"radius":500},)"
                                              R"({"id":"north","name":"North Highway Sprint","x":100,"y":200,"z":3,"radius":10}]})"), 100),
              "the circles change the record");
        auto s = q.record();
        check(s.raceAreaCount == 2 && s.raceAreas[0].at.set && s.raceAreas[0].at.radius == 10 && s.raceAreas[0].at.x == -57.4f &&
                  std::string(s.raceAreas[0].name) == "Marina Dash" && std::string(s.raceAreas[1].name) == "North Highway Sprint",
              "two circles; one without a position and one 500 m wide are dropped");
        check(q.apply(ev("online.race.areas", R"({"areas":[]})"), 200) && q.record().raceAreaCount == 0 && !q.record().raceAreas[0].at.set,
              "[] clears them");
        check(!q.apply(ev("online.race.areas", R"({"areas":"none"})"), 300), "not a list: nothing");
        // 0.2.49: a second resource with races of its own.
        const auto areas = [&](const char *layer, const char *list) {
            return q.apply(ev("online.race.areas", std::string("{\"layer\":\"") + layer + "\",\"areas\":" + list + "}"), 310);
        };
        check(areas("", R"([{"name":"A","x":1,"y":1,"z":1,"radius":10}])") && areas("mine", R"([{"name":"B","x":9,"y":9,"z":1,"radius":10}])") &&
                  q.record().raceAreaCount == 2, "each layer keeps its circles");
        check(areas("mine", "{}") && q.record().raceAreaCount == 1 && std::string(q.record().raceAreas[0].name) == "A", "an empty Lua table clears its own layer only");
        check(areas("", "[]") && q.record().raceAreaCount == 0, "and the first one goes as before");
    }
    p.apply(ev("online.race.position", R"({"position":1,"racers":2,"elapsed_ms":4000})"), 5100);
    check(p.record().position == 1 && p.record().raceStart == 1100, "position and the race clock");
    p.apply(ev("online.race.position", R"({"position":2,"racers":3,"elapsed_ms":7000})"), 8100);
    p.apply(ev("online.race.finished", R"({"position":1,"racers":2,"time_ms":61234,"cash":250,"rp":120})"), 9000);
    r = p.record();
    check(std::string(r.result) == "~y~1st~s~ of 2   01:01.23   ~g~+$250~s~   ~b~+120 RP~s~" && std::string(r.resultTitle) == "WINNER",
          "the result card, colour-coded, as the WINNER");
    check(r.raceTimeMs == 61234 && r.position == 1 && r.racers == 2 && r.checkpoint == r.checkpoints, "time and position frozen at the finish");
    check(r.destination.x == 10, "after the finish the GPS returns to the objective");
    {
        int left = 0;
        for (const auto &b : r.blips) left += b.id && (b.style == 0x1857A152u || b.style == 0x0C19DA63u || b.style == 0xEF260B80u);
        check(left == 0, "no checkpoint blips after the finish");
        char clock[16];
        formatRaceTime(clock, 83450);
        check(std::string(clock) == "01:23.45", "race times as 01:23.45");
    }
    p.apply(ev("online.objective", R"({"text":""})"), 9100);
    check(!p.record().destination.set, "finished, waiting for the others: no GPS (not the home route)");
    p.apply(ev("online.race.results", R"({"race_id":"t1","final":false,"rows":[{"position":1,"name":"Ada","time_ms":61234}]})"), 9200);
    check(p.record().resultRowCount == 1 && p.record().resultsAt == 0, "results so far: the table, not the final card");
    p.apply(ev("online.race.results", R"({"race_id":"t1","final":true,"rows":[{"position":1,"name":"Ada","time_ms":61234},{"position":2,"name":"Bob","dnf":true},{"name":"no position"}]})"), 9400);
    r = p.record();
    check(r.resultRowCount == 2 && std::string(r.resultRows[1].name) == "Bob" && r.resultRows[1].timeMs == -1 && r.resultRows[0].timeMs == 61234 &&
              r.resultsAt == 9400, "final results: finishers with times, DNF without; rows without a position skipped");
    p.apply(ev("online.race.ended", R"({"race_id":"t1","reason":"finished"})"), 9500);
    check(!p.record().raceActive && !p.record().next.set && p.record().countdown == -1 && p.record().raceTimeMs == -1,
          "race end clears the race");
    check(p.record().resultsAt == 9400 && p.record().resultRowCount == 2, "the final card stays after the race ends");
    p.apply(ev("online.rank.changed", R"({"rank":1,"rp":0,"rank_rp":0,"next_rank_rp":800,"gained":0,"reason":"login"})"), 9600);
    p.apply(ev("online.rank.changed", R"({"rank":2,"rp":900,"rank_rp":800,"next_rank_rp":2100,"gained":900,"reason":"activity"})"), 9700);
    check(!p.record().notes[0].at, "RP and rank-ups are announced by the server, not duplicated here");
    check(parseMarkup("Go to the ~y~trial start~s~.").size() == 3 && parseMarkup("Go to the ~y~trial start~s~.")[1].colour == 'y' &&
              stripMarkup("~g~+$5~s~ ~q~x") == "+$5 x", "colour markup: spans and stripping");
    p.apply(ev("online.objective", R"({"text":""})"), 9800);
    check(!p.record().destination.set && !p.record().objective[0], "an empty objective clears the waypoint");
    p.apply(ev("online.objective", R"({"source":"home","text":"Home","x":12,"y":3,"z":0})"), 9801);
    p.apply(ev("online.race.lobby", R"({"name":"Marina","mode":"foot"})"), 9802);
    p.apply(ev("online.objective", R"({"text":"Start","x":23,"y":4,"z":0})"), 9803);
    check(p.record().destination.x == 23, "the race lobby routes to its start before checkpoint one");
    p.apply(ev("online.race.ended", R"({"reason":"left"})"), 9804);
    p.apply(ev("online.objective", R"({"text":""})"), 9805);
    check(p.record().destination.x == 12 && std::string(p.record().objective) == "Home", "leaving the race restores the home route");
    p.apply(ev("online.objective", R"({"source":"home","text":""})"), 9806);
    check(!p.record().destination.set, "arriving home clears its waypoint");
    p.apply(ev("player.vitals", R"({"character_id":"c","health":50,"max_health":200,"armor":0,"max_armor":100,"state":"alive"})", false), 9900);
    check(p.record().health == .25f && p.record().armor == 0 && p.record().healthRevision == 1, "server health as a fraction");
    larp::NativeHealthDelivery delivery;
    larp::NativeHealthDelivery::Reading vitals{};
    int reads = 0, writes = 0, lastTarget = 0;
    const auto sample = [&] { ++reads; return vitals; };
    const auto apply = [&](int target) { ++writes; lastTarget = target; return true; };
    delivery.update(1, 1.f, 0, sample, apply);
    vitals = {1, 200};
    delivery.update(1, 1.f, 499, sample, apply);
    check(reads == 1 && writes == 0, "unready character keeps the server's health revision pending");
    delivery.update(2, .75f, 500, sample, apply);
    delivery.update(2, .75f, 1000, sample, apply);
    check(reads == 2 && writes == 1 && lastTarget == 150, "only the latest pending health is applied, once");
    delivery.update(3, .5f, 1100, sample, [&](int) { ++writes; return false; });
    delivery.update(4, .5f, 1600, sample, apply);
    check(writes == 2, "a refused health write disables further writes for this session");
    larp::NativeHealthDelivery fresh;
    int zeroWrites = 0;
    fresh.update(1, 0.f, 0, [] { return larp::NativeHealthDelivery::Reading{200, 200}; }, [&](int) { ++zeroWrites; return true; });
    check(zeroWrites == 0, "a server health of 0 is never written into the game (no 1 HP after joining)");
    const std::string longText = std::string(10, 'a') + "\\u0007" + std::string(390, 'a');
    p.apply(ev("online.notify", "{\"text\":\"" + longText + "\"}"), 10000);
    check(std::string_view(p.record().notes[0].text).ends_with("a...") && std::strlen(p.record().notes[0].text) > 80 && !std::strchr(p.record().notes[0].text, '\x07'), "notes are bounded and controls dropped");
    // 0.2.41.2: a chat line's online.notify copy is dropped (the chat feed shows it); other notices still show.
    p.apply(ev("online.chat", R"({"from":"heat","text":"hi test"})"), 11000);
    p.apply(ev("online.notify", R"({"text":"heat: hi test"})"), 11010);
    check(std::string(p.record().notes[0].text) != "heat: hi test", "the notify copy of a chat line is not shown twice");
    p.apply(ev("online.notify", R"({"text":"Race starting"})"), 11020);
    check(std::string(p.record().notes[0].text) == "Race starting", "other notices still show");
    p.apply(ev("online.notify", R"({"text":"heat: hi test"})"), 15000);
    check(std::string(p.record().notes[0].text) == "heat: hi test", "the same text later (not a chat copy) shows");
    // 12-17: a Japanese line whose notify copy an older server cut at 120 bytes inside a character is still a copy.
    {
        std::string jp;
        for (int i = 0; i < 50; ++i) jp += "\xE3\x81\x93";  // こ x 50 = 150 bytes
        p.apply(ev("online.chat", "{\"from\":\"aki\",\"text\":\"" + jp + "\"}"), 20000);
        const std::string copy = ("aki: " + jp).substr(0, 120);  // ends inside a character
        const std::string before = p.record().notes[0].text;
        p.apply(ev("online.notify", "{\"text\":\"" + copy + "\"}"), 20010);
        check(std::string(p.record().notes[0].text) == before, "a chat copy cut inside a UTF-8 character is not shown twice");
        p.apply(ev("online.notify", R"({"text":"Race starting soon"})"), 20020);
        check(std::string(p.record().notes[0].text) == "Race starting soon", "other notices still show after it");
    }
    char cut[8];
    boundedText(cut, "abcd\xC3\xA9\xC3\xA9");
    check(std::string(cut) == "abcd\xC3\xA9", "text is cut between UTF-8 characters");
    char sentence[32];
    clippedText(sentence, "A short one.");
    check(std::string(sentence) == "A short one.", "a sentence that fits stays");
    clippedText(sentence, "Split up, collect them all and bring them back.");
    check(std::string(sentence) == "Split up, collect them...", "a long one ends after a whole word");
    clippedText(sentence, "Joined ~y~Package Sweep and more~s~: go");
    check(std::string(sentence) == "Joined ~y~Package Sweep~s~...", "its colour is closed");
    clippedText(sentence, "Joined the long mission ~y~Pack~s~ now");
    check(std::string(sentence).find('~') == std::string::npos, "never inside a colour code");
    check(partedText("~y~Sweep~s~  1/4 players  0:57") == "~y~Sweep~s~ \xC2\xB7 1/4 players \xC2\xB7 0:57" && partedText("plain text") == "plain text" &&
              partedText("  a  ") == "  a  ", "the parts of a status line stand apart");
    // Map blips: one layer per resource, replaced as a whole; unknown kinds are skipped.
    check(p.apply(ev("online.blips", R"({"layer":"home","blips":[{"id":"rico","kind":"home","x":1,"y":2,"z":3}]})"), 10100), "home blip");
    p.apply(ev("online.blips", R"({"layer":"races","blips":[{"id":"a","kind":"race","x":4,"y":5,"z":6},{"id":"b","kind":"spaceship","x":0,"y":0,"z":0}]})"), 10200);
    {
        int n = 0, homes = 0;
        for (const auto &b : p.record().blips) if (b.id) { ++n; homes += b.style == 0xFA79D23Fu; }
        check(n == 2 && homes == 1, "blip layers combine; an unknown kind is skipped");
        const auto rev = p.record().blipsRevision;
        p.apply(ev("online.blips", R"({"layer":"home","blips":[]})"), 10300);
        n = 0;
        for (const auto &b : p.record().blips) n += b.id != 0;
        check(n == 1 && p.record().blipsRevision > rev, "an empty layer removes its blips");
        // Co-op mission starts (online.missions layer "missions") use the game's side-mission style.
        p.apply(ev("online.blips", R"({"layer":"missions","blips":[{"id":"package-sweep","kind":"mission","x":7,"y":8,"z":9}]})"), 10400);
        int missions = 0;
        for (const auto &b : p.record().blips) missions += b.id && b.style == 0x7D01D3FBu;
        check(missions == 1 && blipStyle("mission") == 0x7D01D3FBu, "a mission start blip in BLIP_STYLE_MISSION_SIDE");
        check(p.apply(ev("online.blips", R"({"layer":"missions","blips":{}})"), 10500), "an empty Lua table ({}) clears a layer");
        missions = 0;
        for (const auto &b : p.record().blips) missions += b.id && b.style == 0x7D01D3FBu;
        check(missions == 0, "the mission layer is empty again");
        // The session's other players (online.social layer "players"): the game's friend blip, one per player, moving
        // in place (same id), all of them beside 40 pool tables.
        std::string pool = R"({"layer":"pool","blips":[)";
        for (int i = 0; i < 40; ++i) pool += (i ? "," : "") + std::string(R"({"id":"t)") + std::to_string(i) + R"(","kind":"pool","x":1,"y":1,"z":1})";
        p.apply(ev("online.blips", pool + "]}"), 10600);
        std::string players = R"({"layer":"players","blips":[)";
        for (int i = 0; i < 16; ++i) players += (i ? "," : "") + std::string(R"({"id":"p)") + std::to_string(i) + R"(","kind":"player","x":)" + std::to_string(i) + R"(,"y":2,"z":3})";
        p.apply(ev("online.blips", players + "]}"), 10700);
        auto friends = [&] { int f = 0; for (const auto &b : p.record().blips) f += b.id && b.style == 0xFAAB68A9u; return f; };
        check(friends() == 16, "16 players fit beside 40 pool tables and the other places");
        check(!sixm::map_legend::sixmColour(blipStyle("player")) && !sixm::map_legend::icon(blipStyle("player")),
              "players keep the game's friend look (blue, not the places' lavender)");
        std::uint32_t idBefore = 0;
        for (const auto &b : p.record().blips) if (b.style == 0xFAAB68A9u && b.x == 3) idBefore = b.id;
        p.apply(ev("online.blips", R"({"layer":"players","blips":[{"id":"p3","kind":"player","x":50,"y":60,"z":3}]})"), 10800);
        std::uint32_t idAfter = 0;
        for (const auto &b : p.record().blips) if (b.style == 0xFAAB68A9u && b.x == 50 && b.y == 60) idAfter = b.id;
        check(friends() == 1 && idBefore && idAfter == idBefore, "a player who moved keeps the blip id (moved, not re-made); the ones who left are gone");
        p.apply(ev("online.blips", R"({"layer":"players","blips":{}})"), 10900);
        check(friends() == 0, "nobody else in the session: no player blips");
        p.apply(ev("online.blips", R"({"layer":"pool","blips":[]})"), 11000);
        // 0.2.47: "as" is the kind for a game that knows it, "kind" what an older one shows instead.
        auto only = [&](std::string_view kind) { int k = 0, all = 0; for (const auto &b : p.record().blips) { all += b.id != 0; k += b.id && b.style == blipStyle(kind); } return k == 1 ? all : -1; };
        const int others = [&] { int k = 0; for (const auto &b : p.record().blips) k += b.id != 0; return k; }();
        p.apply(ev("online.blips", R"({"layer":"street","blips":[{"id":"d","kind":"mission","as":"dealer","x":1,"y":1,"z":1}]})"), 11100);
        check(only("dealer") == others + 1 && only("mission") == -1, "the newer kind is used");
        p.apply(ev("online.blips", R"({"layer":"street","blips":[{"id":"d","kind":"mission","as":"from_2030","x":1,"y":1,"z":1}]})"), 11200);
        check(only("mission") == others + 1, "a newer server's unknown kind falls back");
        const auto same = p.record().blipsRevision;
        check(p.apply(ev("online.blips", R"({"layer":"street","blips":[{"id":"d","kind":"mission","as":"from_2030","x":1,"y":1,"z":1}]})"), 11300) &&
              p.record().blipsRevision == same, "a layer sent again unchanged costs the game nothing");
        // A full server: 63 others in two layers, and more places than fit. The players and homes stay, robberies go first.
        auto many = [](const char *layer, const char *kind, int from, int to) {
            std::string out = std::string(R"({"layer":")") + layer + R"(","blips":[)";
            for (int i = from; i < to; ++i) out += (i > from ? "," : "") + std::string(R"({"id":"p)") + std::to_string(i) + R"(","kind":")" + kind +
                R"(","entity":")" + std::to_string(5000 + i) + R"(","x":)" + std::to_string(i) + R"(,"y":2,"z":3})";
            return out + "]}";
        };
        auto count = [&](std::string_view kind) { int k = 0; for (const auto &b : p.record().blips) k += b.id && b.style == blipStyle(kind); return k; };
        for (const char *layer : {"a_robberies", "b_robberies", "c_robberies", "d_robberies"}) p.apply(ev("online.blips", many(layer, "robbery", 0, 50)), 11400);
        p.apply(ev("online.blips", many("dealers", "dealer", 0, 100)), 11500);
        p.apply(ev("online.blips", many("players", "player", 0, 40)), 11600);
        p.apply(ev("online.blips", many("players_2", "player", 40, 63)), 11700);
        p.apply(ev("online.blips", many("z_home", "home", 0, 1)), 11800);
        check(count("player") == 63 && count("home") >= 1 && count("dealer") == 100, "63 players, the home and the dealers are all there");
        check(count("robbery") > 0 && count("robbery") < 200, "what does not fit is robberies");
        int followed = 0;
        p.followPlayerBlips([&](std::uint64_t entity, float &x, float &y, float &z) { ++followed; x = float(entity); y = z = 0; return true; });
        check(followed == 63, "the second layer's players follow their cars and bodies too");
        p.apply(ev("online.blips", many("players_2", "player", 40, 41)), 11900);
        followed = 0;
        p.followPlayerBlips([&](std::uint64_t, float &, float &, float &) { ++followed; return false; });
        check(followed == 41, "replacing one layer leaves the other's players bound");
        for (const char *layer : {"a_robberies", "b_robberies", "c_robberies", "d_robberies", "dealers", "players", "players_2", "z_home", "street"})
            p.apply(ev("online.blips", std::string(R"({"layer":")") + layer + R"(","blips":[]})"), 12000);
    }
    // The map's Online section (shared/map_legend.hpp, tools/freeroam/map-legend.json): one style per kind, and the
    // name labels the section's filters match.
    {
        namespace ml = sixm::map_legend;
        check(ml::joaat("PersonalTabBlips") == 0x1C2B877Du && ml::joaat("Story000") == 0x5B5EEFFEu &&
              ml::joaat("BLIP_STYLE_ACTIVITY_GOLF") == 0x1418C1FFu && ml::joaat("blip_modifier_mission_side") == 0xC45132D4u,
              "joaat matches the game's hashes (a filter key, the mode Story000, the golf style, SixM's modifier)");
        bool unique = true;
        for (std::size_t i = 0; i < ml::kinds.size(); ++i)
            for (std::size_t j = i + 1; j < ml::kinds.size(); ++j)
                unique = unique && ml::kinds[i].style != ml::kinds[j].style && ml::kinds[i].kind != ml::kinds[j].kind;
        check(unique, "every kind has its own style, so a style names its kind");
        check(blipStyle("race") == 0xF6D28198u && blipStyle("home") == 0xFA79D23Fu && blipStyle("pool") == 0xC277C3A0u &&
              blipStyle("golf") == 0x1418C1FFu && blipStyle("mission") == 0x7D01D3FBu && blipStyle("player") == 0xFAAB68A9u &&
              blipStyle("vehicle") == 0xD5287ECCu && blipStyle("objective") == 0x1857A152u &&
              blipStyle("objective_minor") == 0x0C19DA63u && blipStyle("race_finish") == 0xEF260B80u && blipStyle("spaceship") == 0,
              "the styles each kind had before the table, unchanged");
        check(ml::nameLabel(blipStyle("race")) == 0xB12B5F7Au && ml::nameLabel(blipStyle("home")) == 0x166E0173u &&
              ml::nameLabel(blipStyle("pool")) == 0x0EBCF185u && ml::nameLabel(blipStyle("golf")) == 0xA499347Du &&
              ml::nameLabel(blipStyle("mission")) == 0x2A3D5DC9u && ml::nameLabel(blipStyle("player")) == 0x448D4E37u &&
              ml::nameLabel(blipStyle("vehicle")) == ml::joaat("BLIP_STYLE_PERSONAL_VEHICLE"),
              "races, apartments, pool, minigolf, missions, players and the personal vehicle carry the game labels Races, "
              "Apartment, Pool, Mini Golf, Work, Player, Personal Vehicle");
        bool named = true;  // 0.2.41 report: an unnamed blip cannot be hovered on the pause map
        for (const auto &k : ml::kinds)
            named = named && (ml::nameLabel(k.style) != 0 || k.kind.starts_with("objective") || k.kind.starts_with("area_") || k.kind == "race_finish");  // an area is ground, not an icon
        check(named, "every SixM place and player blip has a name (hoverable); only race checkpoints keep the game's own");
        check(!ml::sixmColour(blipStyle("objective")) && !ml::sixmColour(blipStyle("objective_minor")) &&
              !ml::sixmColour(blipStyle("race_finish")) && ml::sixmColour(blipStyle("race")) && ml::sixmColour(0x12345678u),
              "race checkpoints keep the game's objective look; SixM places (and any other style) get SixM's");
        // Icons (0.2.40 report: blank dark circles): every SixM place gets the game's icon by SET_BLIP_SPRITE, the
        // linkage names hashed as the game does; players and checkpoints keep their style's own look.
        check(ml::icon(blipStyle("race")) == ml::joaat("blip_activity_racing") && ml::icon(blipStyle("pool")) == ml::joaat("blip_activity_pool") &&
              ml::icon(blipStyle("golf")) == ml::joaat("blip_activity_golf") &&
              ml::icon(blipStyle("mission")) == ml::joaat("blip_mission_partner") &&  // 0.2.43: not the "$" (cash) icon
              ml::icon(blipStyle("home")) == ml::joaat("blip_house") && ml::icon(blipStyle("vehicle")) == ml::joaat("blip_car"),
              "race, pool, golf, mission, home and vehicle blips get the game's own icons");
        check(!ml::icon(blipStyle("player")) && !ml::icon(blipStyle("objective")) && !ml::icon(blipStyle("objective_minor")) &&
              !ml::icon(blipStyle("race_finish")) && !ml::icon(0) && !ml::icon(0x12345678u),
              "players, checkpoints and unknown styles get no sprite");
        bool iconned = true;
        for (const auto &k : ml::kinds) iconned = iconned && (!k.sixmColour || k.kind == "player" || ml::icon(k.style) != 0);
        check(iconned, "every SixM-coloured place (players aside) has an icon: no blank blip");
        // blip_data: these have no background, so on another style they are drawn all black (robberies, seen 12-24).
        bool backed = true;
        for (const auto name : {"blip_car", "blip_taxi", "blip_van", "blip_robbery_safe", "blip_robbery_atm", "blip_robbery_alarm", "blip_robbery_burglary",
                                "blip_robbery_cash_till", "blip_ambient_safe", "blip_ambient_vault"})
            for (const auto &i : ml::icons)
                if (i.icon == ml::joaat(name))
                    backed = backed && std::any_of(ml::bare.begin(), ml::bare.end(), [&](const auto &b) { return b.style == i.style && b.icon == i.icon; });
        check(backed, "an icon without a background is only on the style whose own icon it is");
        int listed = 0;
        for (const auto &k : ml::kinds) listed += !k.entry.empty();
        check(listed == 18 && ml::find("race")->entry == "races" && ml::find("pool")->entry == "pool" &&
              ml::find("golf")->entry == "minigolf" && ml::find("mission")->entry == "missions" &&
              ml::find("player")->entry == "players" && ml::find("home")->entry == "apartments" && ml::find("vehicle")->entry.empty(),
              "the Online section lists races, pool, minigolf, missions, players and apartments (the vehicle is the game's Personal)");
        // 0.2.47: every place that pays has a kind of its own. Style, name and icon are the game's, by their own names.
        const struct { const char *kind, *style, *icon; } added[] = {
            {"home_sale", "BLIP_STYLE_LOCK_UP", "blip_house"}, {"car_meet", "BLIP_STYLE_STORE_MOD_CAR_STREET", "blip_activity_racing_street"},
            {"mission_start", "BLIP_STYLE_STORE_BAR_TANKARD", "blip_mission_partner"}, {"business", "BLIP_STYLE_STORE_FINANCE_LOANS", "blip_store_kiosk"},
            {"business_sale", "BLIP_STYLE_STORE_FOOD_TAKEAWAY", "blip_store_kiosk"}, {"supplier", "BLIP_STYLE_STORE_ELECTRONICS", "blip_drugs_pack"},
            {"dealer", "BLIP_STYLE_STORE_BAR", "blip_location_drugs"}, {"pawn", "BLIP_STYLE_STORE_FINANCE_PAWN", nullptr},
            {"yard", "BLIP_STYLE_STORE_MOD_VEHICLE", nullptr}, {"robbery", "BLIP_STYLE_STORE_FINANCE_JEWELRY", "blip_location_bank"},
            {"courier", "BLIP_STYLE_FENCE_VEHICLE", "blip_tips_security_van"}, {"taxi", "BLIP_STYLE_TAXI", "blip_taxi"}};
        for (const auto &a : added) {
            const auto style = blipStyle(a.kind);
            check(style == ml::joaat(a.style), (std::string(a.kind) + " has the style " + a.style).c_str());
            check(a.icon ? ml::icon(style) == ml::joaat(a.icon) : ml::icon(style) != 0, (std::string(a.kind) + " has its icon").c_str());
            const bool now = std::string_view(a.kind) == "courier" || std::string_view(a.kind) == "taxi";
            check(ml::sixmColour(style) == now, (std::string(a.kind) + ": SixM's colour would pin a far place to the minimap's edge").c_str());
        }
    }
    // Shared world words: with and without a driver; bad shapes refused.
    {
        AmbientItem v;
        check(AmbientItem::parse("v3C.323EA959DAF6D5C.6B13B6B43F959856,510.00,0.00,0.00,180.0,22.0", v) && v.kind == 'v' && v.id == 0x3C &&
                  v.model == 0x323EA959DAF6D5Cull && v.driver == 0x6B13B6B43F959856ull && v.speed == 22.f, "ambient vehicle with its driver");
        check(v.word() == "v3C.323EA959DAF6D5C.6B13B6B43F959856,510.00,0.00,0.00,180.0,22.0", "ambient word round trip");
        AmbientItem p;
        check(AmbientItem::parse("p1A.6B13B6B43F959856,500.00,1.00,0.00,90.0,1.2", p) && p.kind == 'p' && !p.driver, "ambient pedestrian");
        check(!AmbientItem::parse("x1.2,1,2,3,4,5", p) && !AmbientItem::parse("p0.12,1,2,3,4,5", p), "bad ambient words refused");
        for (const auto word : {"p1z.12,0,0,0,1,1", "p1.12z,0,0,0,1,1", "p1.0,0,0,0,1,1", "p1.12,0,,0,1,1",
                                "v1.12.0,0,0,0,1,1", "p1.12.14,0,0,0,1,1", "p1.12,nan,0,0,1,1",
                                "p1.12,0,0,0,1,1,", "p1.12,0,0,0,1,200", "v1.12,0,0,0,361,0"})
            check(!AmbientItem::parse(word, p), "incomplete, non-finite and out-of-range ambient fields refused");
    }
    {
        auto snapshot = [&](int host, int generation, int sequence, std::string items, bool ended = false, bool script = false) {
            return ev("online.world_ambient", "{\"host\":\"" + std::to_string(host) + "\",\"generation\":\"" +
                std::to_string(generation) + "\",\"sequence\":\"" + std::to_string(sequence) + "\",\"ended\":" +
                (ended ? "true" : "false") + ",\"part\":\"" + (items.empty() ? "0/0" : "1/1") + "\",\"items\":[" + items + "]}", script);
        };
        const std::string pedestrian = R"("pA.12,1,2,3,4,0")", vehicle = R"("vB.34,3,4,5,6,0")";
        const auto both = pedestrian + "," + vehicle;
        check(!p.apply(snapshot(8,1,1,both,false,true), 1), "scripts cannot impersonate the ambient relay");
        check(p.apply(snapshot(8,1,1,both), 10), "first complete host snapshot");
        const auto localId = p.record().ambient[0].id, revision = p.record().ambientRevision;
        check(!p.apply(snapshot(9,1,2,vehicle), 20) && !p.apply(snapshot(8,1,1,vehicle), 20) &&
              !p.apply(snapshot(8,1,2,vehicle + "," + vehicle), 20) &&
              p.record().ambientRevision == revision, "wrong host in same lease, replay and duplicate rejected atomically");
        check(p.apply(snapshot(8,1,2,pedestrian), 30) && p.record().ambient[0].id == localId && !p.record().ambient[1].id,
              "same replica retained and missing entity retired immediately");
        check(p.apply(snapshot(9,2,1,pedestrian), 40) && p.record().ambient[0].id != localId &&
              !p.apply(snapshot(8,1,3,pedestrian), 50), "host migration scopes a reused handle and rejects the old lease");
        check(!p.expireAmbient(3039) && p.expireAmbient(3040) && !p.record().ambient[0].id &&
              !p.expireAmbient(8000) && !p.apply(snapshot(9,2,1,pedestrian), 9000),
              "lease expires without another event, even while unrelated presentation is still active");
        check(p.apply(snapshot(9,2,2,"",true), 9010) && !p.apply(snapshot(9,2,3,pedestrian), 9020),
              "withdrawal prevents delayed same-lease revival");
    }
    // Home door: entrance and inside both needed; a new session forgets it.
    p.apply(ev("online.home_door", R"({"entrance":{"x":1,"y":2,"z":3,"heading":90},"inside":{"x":4,"y":5,"z":186}})"), 10400);
    check(p.record().doorEntrance.set && p.record().doorInside.set && p.record().doorInside.z == 186.f && p.record().doorEntranceHeading == 90.f, "home door");
    p.apply(ev("online.home_door", R"({"entrance":{"x":1,"y":2,"z":3}})"), 10500);
    check(!p.record().doorEntrance.set && !p.record().doorInside.set, "a door without an inside is no door");
    p.apply(ev("online.home_door", R"({"entrance":{"x":1,"y":2,"z":3},"inside":{"x":4,"y":5,"z":6}})"), 10600);
    p.setSession(6);
    check(!p.record().blips[0].id, "a new session has no blips");
    check(!p.record().doorEntrance.set, "a new session has no door");
    check(!p.record().objective[0] && !p.record().notes[0].at && p.record().flags == 7 && p.record().session == 6, "a new session starts clean");
    check(Presentation::nativeFlags(PresentationRecord::gameText) ==
              R"({"objective":true,"race":true,"notifications":true,"health":false,"gps":false,"blips":false,"panel":false,"session":false})", "native flags for the HUD");
    check(Presentation::nativeFlags(PresentationRecord::gameHud).find(R"("panel":true,"session":true)") != std::string::npos,
          "the game draws the panel and the session card: the CEF HUD hides its own");
    // Player actions (online.chat): the waypoint, the teleport and the spectate camera, from the server's positions.
    check(p.apply(ev("online.player.waypoint", R"({"x":900,"y":-40,"z":12,"name":"Lucia"})"), 11000) && p.record().waypointAt.set &&
              p.record().waypointAt.x == 900 && p.record().waypointSerial == 1 && p.record().waypointStamp == 11000,
          "a waypoint to a player, once per serial");
    check(!p.apply(ev("online.player.waypoint", R"({"x":900})"), 11010) && p.record().waypointSerial == 1, "a waypoint needs x, y and z");
    check(p.apply(ev("online.player.teleport", R"({"x":1,"y":2,"z":3,"heading":90,"name":"Lucia"})"), 11100) &&
              p.record().teleportAt.set && p.record().teleportHeading == 90.f && p.record().teleportSerial == 1, "a teleport target");
    check(p.apply(ev("online.player.teleport", R"({"x":5,"y":2,"z":3})"), 11200) && p.record().teleportSerial == 2 &&
              p.record().teleportAt.x == 5, "a second teleport is a new serial");
    check(p.apply(ev("online.player.teleport", R"({"x":5,"y":2,"z":3,"heading":270})"), 11250) && p.record().teleportHeading == -90.f &&
              p.apply(ev("online.player.teleport", R"({"x":5,"y":2,"z":3,"heading":1170})"), 11260) && p.record().teleportHeading == 90.f,
          "final review: any finite heading, as (-180, 180]");
    check(!p.record().teleportExact && p.apply(ev("online.player.teleport", R"({"x":5,"y":2,"z":3,"exact":true})"), 11270) && p.record().teleportExact == 1 &&
              p.apply(ev("online.player.teleport", R"({"x":5,"y":2,"z":3})"), 11280) && !p.record().teleportExact,
          "exact: only the teleport that says so");
    check(!p.apply(ev("online.player.spectate", R"({"active":false})"), 11300), "stopping when not spectating changes nothing");
    check(!p.apply(ev("online.player.spectate", R"({"active":true,"session":"12a","entity":"9"})"), 11300) && !p.record().spectateActive,
          "a session that is not digits is refused");
    check(p.apply(ev("online.player.spectate", R"({"active":true,"session":"12","entity":"9","name":"Lucia","x":7,"y":8,"z":9,"heading":45})"), 11400) &&
              p.record().spectateActive && p.record().spectateEntity == 9 && p.record().spectateSerial == 1 &&
              std::string(p.record().spectateName) == "Lucia" && std::string(p.record().spectateSession) == "12" &&
              p.record().spectateAt.x == 7 && p.record().spectateHeading == 45.f && p.record().spectateAtStamp == 11400,
          "spectating a player");
    check(p.apply(ev("online.player.spectate", R"({"active":true,"session":"12","entity":"9","name":"Lucia","x":70,"y":8,"z":9})"), 11900) &&
              p.record().spectateSerial == 1 && p.record().spectateAt.x == 70 && p.record().spectateHeading == 45.f,
          "an update moves the point, the same spectate");
    check(p.apply(ev("online.player.spectate", R"({"active":true,"session":"13","entity":"11","name":"Jason"})"), 12000) &&
              p.record().spectateSerial == 2 && !p.record().spectateAt.set && p.record().spectateEntity == 11, "another player: a new spectate");
    check(p.apply(ev("online.player.spectate", R"({"active":false,"reason":"left"})"), 12100) && !p.record().spectateActive &&
              !p.record().spectateSession[0] && !p.record().spectateEntity, "it ended");
    p.apply(ev("online.player.spectate", R"({"active":true,"session":"12","entity":"9","x":1,"y":1,"z":1})"), 12200);
    p.setSession(7);
    check(!p.record().spectateActive && !p.record().waypointSerial && !p.record().teleportSerial, "a new session ends spectating");
}
void sessionStatus() {
    client::RttTracker rtt;
    const auto notice = [](std::string name, std::string data, bool script = false) {
        return "{\"t\":\"event\",\"name\":\"" + name + "\",\"script\":" + (script ? "true" : "false") + ",\"data\":" + data + "}";
    };
    client::SessionStatus s;
    check(s.state() == client::Link::connecting, "starts connecting");
    check(s.joined(42, true) && s.state() == client::Link::authenticating, "welcome: signing in");
    check(s.notice(notice("session.loading", R"({"server":"SixM Freeroam Alpha","message":"","phase":"character"})")) &&
              s.state() == client::Link::loading_character, "loading phase character");
    {
        client::SessionStatus picker;
        picker.joined(42, true);
        picker.notice(notice("session.loading", R"({"phase":"character"})"));
        check(!picker.message().empty(), "explain character loading before the UI profile arrives");
        picker.notice(notice("ui.profile", R"({"profile":"online","resources":["hud","character"],"hud_modules":[]})"));
        check(picker.message().find("F2") != std::string::npos && !picker.needsCharacterPicker(), "other modes can offer a manual picker");
        picker.notice(notice("ui.profile", R"({"profile":"online","mode":"roleplay","resources":["hud","character"],"hud_modules":[]})"));
        check(picker.needsCharacterPicker(), "Roleplay opens the picker even with an Online HUD");
        picker.notice(notice("ui.profile", R"({"profile":"online","resources":["hud"],"hud_modules":[]})"));
        check(!picker.needsCharacterPicker() && picker.message().find("F2") == std::string::npos, "no unavailable picker suggested");
        picker.notice(notice("session.loading", R"({"phase":"world"})"));
        check(picker.message().empty(), "clear character prompt while joining the world");
    }
    {
        namespace rules = sixm::rules;
        client::SessionStatus w;
        w.joined(42, true);
        check(w.rules() == 0, "no profile yet: the game as it is");
        w.notice(notice("ui.profile", R"({"profile":"x","resources":["hud"],"hud_modules":[]})"));
        check(w.rules() == 0, "a server without the options changes nothing");
        w.notice(notice("ui.profile", R"({"profile":"x","resources":["hud"],"hud_modules":[],"options":{"world":{"wanted_level":false,
            "police_dispatch":true,"ambient_peds":false,"ambient_vehicles":false,"lock_on":"no","later":false},"hud":{"hide":["money","minimap","online_map","status","health","later",3]}}})"));
        check(w.rules() == (rules::noWanted | rules::noAmbientPeds | rules::noAmbientVehicles | rules::hideMoney | rules::hideMinimap | rules::hideMapTab | rules::hideStatus | rules::hideGameParts),
              "[client.world] and [client.hud] reach the game module; unknown keys and wrong types do nothing");
        const auto before = w.generation();
        check(w.notice(notice("client.options", R"({"world":{"wanted_level":true,"police_dispatch":false}})")) && w.generation() == before + 1 &&
                  !(w.rules() & rules::noWanted) && (w.rules() & rules::noDispatch) && (w.rules() & rules::noAmbientPeds) && (w.rules() & rules::hideMoney),
              "client.options changes the named options for this player and keeps the rest");
        check(!w.notice(notice("client.options", R"({"world":{"police_dispatch":false}})")), "the same options again: nothing changed");
        check(!w.notice(notice("client.options", R"({"world":{"wanted_level":false}})", true)) && !(w.rules() & rules::noWanted), "a script event cannot set them");
        check(w.notice(notice("client.options", R"({"hud":{"hide":[]}})")) && !(w.rules() & (rules::hideMoney | rules::hideMinimap | rules::hideStatus)), "an empty hide list shows them again");
        w.notice(notice("ui.profile", R"({"profile":"x","resources":["hud"],"hud_modules":[]})"));
        check(w.rules() == 0, "a new profile starts from the server's own options");
        check(rules::describe(rules::noWanted | rules::hideMoney) == "no wanted level, money hidden", "one readable log line");

        rules::IdleCamera idle;
        check(!idle.due(false, 1000) && idle.due(true, 1000) && !idle.due(true, 1100) && idle.due(true, 1250), "the idle camera is asked four times a second");
        unsigned ended = 0;
        for (std::uint64_t t = 2000; t < 6000 && !idle.gaveUp(); t += 250) ended += idle.end(t);
        check(ended == rules::IdleCamera::maxEnds && idle.gaveUp() && !idle.due(true, 60000), "a camera that keeps coming back is left alone");
        check(!idle.due(false, 61000) && idle.due(true, 62000), "until the rule is set again");
        rules::IdleCamera calm;
        for (std::uint64_t t = 0; t < 600000; t += 40000) check(calm.end(t), "one idle camera now and then is always ended");
        // 2026-12-24: the idle query was true once, then only the cinematic camera said so.
        using Idle = rules::IdleCamera;
        Idle cam;
        Idle::Seen first{true, true, true, false, false}, then{false, true, true, false, false}, off{};
        std::uint64_t took = 0;
        check(!cam.rendering(then), "a cinematic camera on foot without a page is not ours to end");
        check(cam.step(cam.rendering(first), 1000, took) == Idle::Do::exit && cam.began(1000), "the idle camera");
        check(cam.rendering(then) && cam.step(true, 1500, took) == Idle::Do::exit && !cam.began(1500), "still that one, though the query says no");
        check(cam.step(true, 2250, took) == Idle::Do::look && cam.step(true, 4000, took) == Idle::Do::exit && cam.step(true, 4250, took) == Idle::Do::nothing &&
                  cam.step(true, 9000, took) == Idle::Do::exit, "asked again, then rarely");
        check(cam.step(cam.rendering(off), 9250, took) == Idle::Do::nothing && took == 8250 && !cam.rendering(then), "gone");
        then.page = true;
        check(cam.rendering(then), "with a page open the cinematic camera alone is enough");
        then.cutscene = true;
        check(!cam.rendering(then), "never a cutscene");
        then.cutscene = false, then.onFoot = false;
        check(!cam.rendering(then), "nor a car's own camera");
        for (std::uint64_t t = 20000; t < 24000 && !cam.gaveUp(); t += 500) (void)cam.step(true, t, took), (void)cam.step(false, t + 250, took);
        check(cam.gaveUp(), "one that keeps coming back is left alone");
    }
    check(!s.notice(notice("session.spawned", R"({"entity":"42","selection":"1"})")), "no connected before a successful login");
    check(!s.login(true) && s.state() == client::Link::loading_character, "login alone does not admit a spawn-gated session");
    check(s.notice(notice("session.loading", R"({"server":"SixM Freeroam Alpha","phase":"world"})")) &&
              s.state() == client::Link::synchronising_world, "synchronising world");
    check(s.notice(notice("session.spawn_target", R"({"selection":"1"})")) && s.state() == client::Link::spawning, "spawning");
    check(!s.notice(notice("session.spawned", R"({"entity":"42","selection":"1"})", true)), "a script event cannot claim the spawn");
    check(!s.notice(notice("session.spawned", R"({"entity":"41","selection":"1"})")), "another entity's spawn is not ours");
    check(s.notice(notice("session.spawned", R"({"entity":"42","selection":"1"})")) && s.state() == client::Link::connected, "connected on our spawn");
    const auto g = s.generation();
    check(!s.notice(notice("session.spawned", R"({"entity":"42","selection":"1"})")) && s.generation() == g, "a duplicate spawn changes nothing");
    check(s.notice(notice("session.loading", R"({"phase":"character"})")) && s.state() == client::Link::loading_character,
          "a character switch returns to loading");
    check(s.notice(notice("session.spawned", R"({"entity":"42","selection":"2"})")) && s.json(0, rtt).find("\"selection\":\"2\"") != std::string::npos,
          "the next spawn names the new selection");
    check(s.json(0, rtt).find("\"rtt\":{\"state\":\"unavailable\",\"ms\":null") != std::string::npos, "no latency shown before a sample");
    check(s.json(0, rtt).find("\"players\":null") != std::string::npos, "no player count before the server sent one");
    {   // gameplay.toml [presence] arrives with ui.profile (client/discord_presence.hpp).
        client::SessionStatus p;
        check(p.profile().presence.enabled, "presence on by default");
        check(p.notice(notice("ui.profile", R"({"profile":"freeroam","server":"Vice RP","resources":["hud"],"hud_modules":["vitals"],)"
                                            R"("presence":{"enabled":false}})")) &&
                  !p.profile().presence.enabled,
              "a server turns presence off");
        check(p.notice(notice("ui.profile", R"({"profile":"freeroam","server":"Vice RP","resources":["hud"],"hud_modules":["vitals"]})")) &&
                  p.profile().presence.enabled,
              "a later profile without presence goes back to on");
        check(p.notice(notice("ui.profile", R"({"profile":"freeroam","server":"X","resources":["hud"],"hud_modules":["vitals"],)"
                                            R"("presence":{"enabled":"no"}})")) &&
                  p.profile().presence.enabled,
              "a malformed switch keeps it on as the server's default");
    }
    check(s.pong(R"({"pong":true,"players":2,"capacity":8})") && s.json(0, rtt).find("\"players\":2,\"capacity\":8") != std::string::npos,
          "player count from the server");
    check(!s.pong("unknown command: ping"), "an older server's reply carries no count");
    check(s.json(0, rtt).find("\"hud_modules\":[\"vitals\",\"vehicle\"]") != std::string::npos, "freeroam modules until the server says otherwise");
    check(s.notice(notice("ui.profile", R"({"profile":"rp","server":"RP City","resources":["bank"],"hud_modules":["vitals","economy","telepathy"]})")) &&
              s.profileKnown() && s.profile().resources.front() == "hud" && s.profile().modules.size() == 2,
          "ui.profile: unknown modules left out, the core HUD kept");
    check(!s.notice(notice("ui.profile", R"({"profile":"x","resources":"bank","hud_modules":[]})")), "a malformed profile is ignored");
    check(s.end(true, "The connection to the server was lost.") && s.state() == client::Link::failed, "lost: connection failed");
    check(!s.notice(notice("session.spawned", R"({"entity":"42","selection":"3"})")) && s.state() == client::Link::failed,
          "nothing from the ended connection moves the state");
    check(s.json(0, rtt).find("\"rtt\":{\"state\":\"unavailable\"") != std::string::npos, "no latency after the end");
    client::SessionStatus refused;
    refused.joined(5, true);
    check(refused.login(false) && refused.state() == client::Link::failed, "refused login: connection failed");
    // 0.2.43 (community server whose account check could not reach the account service): the card says what the server
    // said, not that the account was refused. The texts are the ones tools/diagnostics/errors.json maps.
    check(refused.json(0, rtt).find("The server refused the account login.") != std::string::npos, "no reason: the old sentence");
    for (const char *server : {"unavailable: account status could not be confirmed",
                               "unavailable: this server could not check your SixM account with the account service (cannot connect to accounts.example.com:443). It is a problem on the server",
                               "unavailable: secure account admission unavailable"}) {
        client::SessionStatus s2;
        s2.joined(8, true);
        check(s2.login(false, server) && s2.state() == client::Link::failed &&
                  s2.message().find("could not check your SixM account") != std::string::npos &&
                  s2.message().find("Your account is fine") != std::string::npos,
              "account check unavailable is the server's problem, not the account");
    }
    check(client::loginRefusal("character_unavailable: test").find("Try joining again") != std::string::npos,
          "automatic character selection failure offers a rejoin instead of reinstall");
    check(client::loginRefusal("expired: the join token has expired; get a new one").find("clock on this PC or on the server") != std::string::npos,
          "an expired pass points at the clocks");
    check(client::loginRefusal("not_accepted: credential is no longer active").find("The server refused the account login: your sign-in is no longer active") == 0,
          "an inactive sign-in is a refusal of the login");
    check(client::loginRefusal("unknown_key: the server does not know this signing key yet").find("could not check your SixM account") != std::string::npos,
          "a server without the signing key cannot check the account");
    check(client::loginRefusal("rate-limited: too many login attempts") == "The server refused the account login: rate-limited: too many login attempts",
          "any other reason is shown after the old sentence");
    check(client::loginRefusal("rate-limited: too many login attempts in a short time. Wait 12 seconds, then press Join once. Your account is fine.") ==
              "Too many login attempts in a short time. Wait 12 seconds, then press Join once. Your account is fine.",
          "a server that asks to wait says how long, without \"refused\"");
    check(client::loginRefusal("bad\nline") == "The server refused the account login: bad line", "control characters never reach the card");
    client::SessionStatus plain;
    plain.joined(6, false);
    check(plain.login(true) && plain.state() == client::Link::connected, "without spawn gating the login is the admission");
    client::SessionStatus left;
    left.joined(7, false);
    left.login(true);
    check(left.end(false, "You left the server.") && left.state() == client::Link::disconnected, "left: disconnected");
    // 0.2.41.1 (dying looked like leaving the server): the live server's death and respawn, in the order the
    // client logged them. The character is re-admitted with a new selection; the session stays connected throughout.
    client::SessionStatus dead;
    dead.joined(94, true);
    dead.login(true);
    const std::string world = R"({"server":"SixM Online","message":"","phase":"world"})";
    dead.notice(notice("session.loading", world));
    dead.notice(notice("session.spawn_target", R"({"selection":"31"})"));
    check(dead.notice(notice("session.spawned", R"({"entity":"94","selection":"31"})")) && dead.state() == client::Link::connected,
          "in the world");
    const auto before = dead.generation();
    check(!dead.notice(notice("player.died", R"({"cause":"game","deaths":1,"killer":""})")) && dead.respawning(), "died: respawning");
    check(!dead.notice(notice("player.vitals", R"({"health":0,"state":"dead"})")), "vitals move nothing");
    for (int i = 0; i < 3; ++i)
        check(!dead.notice(notice("session.loading", world)) && dead.state() == client::Link::connected, "dead: still connected");
    check(!dead.notice(notice("player.respawned", R"({"location":{},"health":100,"armor":0,"protected_ms":5000})")), "respawned");
    check(!dead.notice(notice("session.spawn_target", R"({"selection":"35","placement":"any"})")) && dead.state() == client::Link::connected,
          "the respawn's spawn target: still connected");
    check(!dead.notice(notice("session.loading", world)) && dead.state() == client::Link::connected && dead.generation() == before,
          "placing the respawned body: still connected, nothing to redraw");
    check(!dead.notice(notice("session.spawned", R"({"entity":"94","selection":"35"})")) && dead.state() == client::Link::connected &&
              !dead.respawning() && dead.json(0, rtt).find("\"selection\":\"35\"") != std::string::npos,
          "re-admitted: connected, the new selection, the respawn over");
    check(dead.notice(notice("session.loading", world)) && dead.state() == client::Link::synchronising_world,
          "a world reload with no death before it is shown as before");
    dead.notice(notice("session.spawned", R"({"entity":"94","selection":"36"})"));
    check(!dead.notice(notice("player.died", "{}", true)) && !dead.respawning(), "a script event is not a death");
    dead.notice(notice("player.died", "{}"));
    check(dead.notice(notice("session.loading", R"({"phase":"character"})")) && dead.state() == client::Link::loading_character &&
              !dead.respawning(),
          "a character switch while dead is a real reload");
    client::SessionStatus early;
    early.joined(3, true);
    early.login(true);
    check(!early.notice(notice("player.died", "{}")) && !early.respawning(), "a death before the first admission holds nothing");
}
#endif
} // namespace
void voiceCodecTest();
void voiceRelayTest();
void voiceChannelsTest();
void voiceSettingsTest();
void voicePsMicTest();
#ifdef SIXM_WITH_VOICE
void voiceEngineTest();
#endif
// 0.2.41.3 (tester, live 0.2.41.2: "teleporting in new version causes desync and the ability to see other players
// vanish"): the server moved a player only by bounded intents (10 m/s), so after a teleport it kept the player where they
// had been, and their 50 m interest with it. Now the client asks for a relocation and the server takes the avatar there.
void avatarRelocation() {
    using namespace relocation;
    // The bug: a 2 km jump seen through unit intents. After a second the server's position has moved 10 m.
    {
        World w(20);
        auto a = w.reserve(), b = w.reserve();
        w.join(a);
        w.join(b);
        w.markers.at(b.entity).pose.x = 2000;  // the player a teleports to
        Message m{Kind::intent};
        m.entity = a.entity;
        m.session = a.session;
        m.grant = a.version;
        m.motion = {1, 0, 90};  // what LiveAdapter::accept sends for the jump: one unit vector towards it
        for (Id s = 1; s <= 20; ++s) {
            m.sequence = s;
            m.stamp = s;
            check(w.intent(a, m), "intent accepted");
            w.step();
        }
        View v;
        w.observe(a, v, true);
        check(w.markers.at(a.entity).pose.x <= 10.01f && !v.visible.contains(b.entity),
              "bounded movement cannot follow a teleport: the player stays behind and the target stays unseen");
        // The fix: the server takes it there; the target is in the player's interest and the player in the target's.
        check(w.relocate(a, {1998, 0, 90, 0}) && w.markers.at(a.entity).pose.x == 1998, "relocated");
        check(w.markers.at(a.entity).motion.dx == 0, "at rest until the next intent");
        View vb;
        w.observe(a, v, true);
        w.observe(b, vb, true);
        check(v.visible.contains(b.entity) && vb.visible.contains(a.entity), "both see each other after the relocation");
        check(!w.relocate(Grant{99, 0, 999, 1}, {}), "no marker: nothing to relocate");
    }
    // Viewers: a far one loses the player, one near the destination gets it entered, one near both gets the pose flagged
    // as a teleport (its replica is placed, not walked across), and only for relocationTicks().
    {
        World w(20);
        auto a = w.reserve(), nearby = w.reserve(), distant = w.reserve();
        w.join(a);
        w.join(nearby);
        w.join(distant);
        w.markers.at(nearby.entity).pose.x = 30;
        w.markers.at(distant.entity).pose.x = -45;
        View vn, vf;
        MarkerAdapter adapter;
        adapter.start();
        Replicas replica(adapter, nearby.session);
        for (auto &m : w.observe(nearby, vn, true)) replica.apply(m);
        w.observe(distant, vf, true);
        check(vn.visible.contains(a.entity) && vf.visible.contains(a.entity), "both see the player before");
        w.step();
        w.relocate(a, {60, 0, 0, 0});  // 30 m past the nearby viewer, 105 m from the distant one
        auto seen = w.observe(nearby, vn, true);
        auto lost = w.observe(distant, vf, true);
        const auto pose = std::find_if(seen.begin(), seen.end(), [&](const Message &m) { return m.entity == a.entity; });
        check(pose != seen.end() && pose->kind == Kind::pose && pose->teleport == 1 && pose->position.x == 60,
              "a viewer near both places gets the pose flagged as a teleport");
        check(std::any_of(lost.begin(), lost.end(), [&](const Message &m) { return m.entity == a.entity && m.kind == Kind::leaveScope; }),
              "a viewer far from the destination loses the player");
        for (auto &m : seen) replica.apply(m);
        replica.render(double(w.tick) - 0.5);
        check(adapter.bindings().at(replica.visible().at(a.entity).handle).x == 60, "the replica is placed at once");
        for (Id t = 0; t <= w.relocationTicks(); ++t) w.step();
        auto later = w.observe(nearby, vn, true);
        const auto after = std::find_if(later.begin(), later.end(), [&](const Message &m) { return m.entity == a.entity; });
        check(after != later.end() && after->teleport == 0, "later poses are ordinary again");
    }
    // The command and the server's rules.
    {
        const Pose to{-543.31f, -537.02f, 179.5f, 67.15f};
        const auto line = command(7001, 1234567890123ull, to);
        const auto r = parse(line);
        check(isCommand(line) && r && r->frame == 7001 && r->epoch == 1234567890123ull && std::abs(r->to.x - to.x) < 1e-3f &&
                  std::abs(r->to.z - to.z) < 1e-3f && std::abs(r->to.heading - to.heading) < 1e-3f,
              "the command round-trips");
        check(!isCommand("relocated 1") && !isCommand("where"), "other commands are not relocations");
        for (const char *bad : {"relocate", "relocate 1 2 3 4 5", "relocate 1 2 3 4 5 6 7", "relocate x 2 3 4 5 6",
                                "relocate 1 2 nan 4 5 6", "relocate 1 2 3 4 5 721", "relocate 1 2 3e7 4 5 6", "relocate -1 2 3 4 5 6"})
            check(!parse(bad), "a malformed relocation is refused");
        // 0.2.43: a game heading of 0-360 is the same direction (written in (-180, 180]), never a refusal.
        const auto wide = parse("relocate 1 2 3 4 5 270");
        check(wide && wide->to.heading == -90.f, "a 270 degree relocation is taken, facing -90");
        Subject s{true, false, false, {0, 0, 0, 0}, 0};
        const auto ok = parse(command(7001, 9, {2000, 0, 0, 3}));
        check(judge(ok, 7001, 9, s, 100000) == Verdict::accepted, "a distant jump in the world is taken");
        check(judge(std::nullopt, 7001, 9, s, 100000) == Verdict::invalid, "malformed");
        check(judge(ok, 7001, 8, s, 100000) == Verdict::frame && judge(ok, 7002, 9, s, 100000) == Verdict::frame &&
                  judge(ok, 0, 0, s, 100000) == Verdict::frame,
              "only this server's shared frame");
        auto t = s;
        t.inWorld = false;
        check(judge(ok, 7001, 9, t, 100000) == Verdict::notInWorld, "not while loading");
        t = s;
        t.dead = true;
        check(judge(ok, 7001, 9, t, 100000) == Verdict::dead, "not while dead (the respawn places the player)");
        t = s;
        t.seated = true;
        check(judge(ok, 7001, 9, t, 100000) == Verdict::seated, "not in a server vehicle (the car's relocation carries it)");
        check(judge(parse(command(7001, 9, {15, 0, 0, 0})), 7001, 9, s, 100000) == Verdict::shortGap, "a short gap is ordinary movement");
        t = s;
        t.lastAcceptedMs = 100000 - cooldownMs + 1;
        check(judge(ok, 7001, 9, t, 100000) == Verdict::tooSoon, "at most one relocation per cooldown");
        t.lastAcceptedMs = 100000 - cooldownMs;
        check(judge(ok, 7001, 9, t, 100000) == Verdict::accepted, "the next one after it");
    }
    // The client's watch: asks only when the game is distant from the server's position, for two observations, then
    // again every retryMs while still apart; never while they agree.
    {
        Watch watch;
        const Pose server{0, 0, 0, 0};
        check(!watch.due({divergedM - 1, 0, 0, 0}, server, 1000), "walking ahead of the server is not a teleport");
        check(!watch.due({2000, 0, 0, 0}, server, 2000), "one reading is not enough");
        check(!watch.due({2000, 0, 0, 0}, server, 2000 + holdMs - 1), "held for holdMs");
        check(watch.due({2000, 0, 0, 0}, server, 2000 + holdMs), "then asked");
        check(!watch.due({2000, 0, 0, 0}, server, 2000 + holdMs + retryMs - 1), "not asked again at once");
        check(watch.due({2000, 0, 0, 0}, server, 2000 + holdMs + retryMs), "asked again while still apart");
        check(!watch.due({2000, 0, 0, 0}, {1999, 0, 0, 0}, 9000), "the server took it: nothing more");
        check(!watch.due({std::numeric_limits<float>::quiet_NaN(), 0, 0, 0}, server, 9500), "no number, no request");
        watch.idle();
        check(!watch.due({0, 3000, 0, 0}, server, 20000) && watch.due({0, 3000, 0, 0}, server, 20000 + holdMs),
              "a new gap is held again");
    }
    check(compat::capabilityBit("relocation") == relocationCapability && compat::describe(relocationCapability) == "relocation",
          "the relocation capability has a name");
}
// 0.2.42 desync: the server's position of a moving player kept on the game's (shared/self_sync.hpp), against the same
// World::step the server runs. The game hitches for 700 ms every 3 s while the player runs on: no observation, so
// LiveAdapter::input sends no movement after 600 ms and the next observation (over 600 ms on) carries none either. The
// owner's pair log has such gaps (observation interval p99 140-670 ms, max 4 s).
void selfSync() {
    using namespace selfsync;
    // History: interpolated, nothing before it, the newest after it.
    {
        History h;
        check(!h.at(100), "empty history: nothing");
        h.observed({0, 0, 0, 0}, 1000);
        h.observed({10, 0, 0, 0}, 1100);
        check(!h.at(999), "before the history: nothing");
        check(std::abs(h.at(1050)->x - 5) < 1e-4f, "between two readings: interpolated");
        check(h.at(5000)->x == 10, "after the newest: the newest");
        const auto e = lagMatched(h, {2, 0, 0, 0}, 1150, 100);  // the pose at 1150 reflects the game at 1050
        check(e && std::abs(e->x - 3) < 1e-4f, "lag-matched: the game one round trip earlier minus the server");
        check(!lagMatched(h, {}, 1150, 500), "no reading that old: nothing");
        const auto flat = lagMatched(h, {2, 0, 0, 7}, 1150, 100, false);
        check(flat && flat->z == 0, "no spatial frame: height not compared");
    }
    // convergeMoving: deadband, jumps, standing intents and the unit (or granted) budget.
    {
        Motion m{.6f, 0, 0, 0};
        check(!convergeMoving(m, {.3f, 0, 0}) && m.dx == .6f, "within the deadband: unchanged");
        check(!convergeMoving(m, {20, 0, 0}) && m.dx == .6f, "a teleport-sized error: left to the relocation");
        Motion standing{};
        check(!convergeMoving(standing, {3, 0, 0}) && standing.dx == 0, "standing: convergeStationary's");
        check(convergeMoving(m, {2, 0, 0}) && std::abs(m.dx - .8f) < 1e-4f, "2 m behind: 2 m/s more");
        Motion across{.6f, 0, 0, 0};
        check(convergeMoving(across, {0, 10, 0}) && std::abs(across.dy - .5f) < 1e-4f, "at most maxCorrection");
        Motion full{1, 0, 0, 0};
        check(convergeMoving(full, {3, 0, 0}) && std::abs(std::hypot(full.dx, full.dy, full.dz) - 1) < 1e-4f,
              "never over unit length");
        Motion fast{2.5f, 0, 0, 0};
        check(convergeMoving(fast, {3, 0, 0}, fastMotionLimit) && std::abs(fast.dx - 2.8f) < 1e-4f,
              "granted fast motion: the larger budget");
    }
    // The loop: 30 s of running with 50 ms round trip, observations every 60 ms but none for 700 ms every 3 s.
    auto run = [](bool correct, float speed, float limit) {
        World w(20);
        auto a = w.reserve();
        w.join(a);
        History h;
        Pose authority{};
        Id authorityAt{}, seq{};
        Motion movement{};
        Pose previous{}, game{};
        Id previousAt{};
        float maxError{}, sum{};
        unsigned samples{};
        std::deque<std::pair<Id, Pose>> inFlight;  // server poses on the way back (25 ms)
        std::deque<std::pair<Id, Motion>> toServer; // intents on the way (25 ms)
        for (Id now = 1000; now < 31000; now += 5) {
            game.x = speed * float(now - 1000) / 1000.f;
            if (now % 60 == 0 && (now % 3000) >= 700) {  // an observation, outside the hitches
                if (previousAt && now - previousAt <= 600) {
                    const float dt = float(now - previousAt);
                    float dx = (game.x - previous.x) * 100.f / dt;
                    const float length = std::max(1.f, std::abs(dx) / limit);
                    movement = {dx / length, 0, 90, 0};
                } else
                    movement = {0, 0, 90, 0};
                previous = game;
                previousAt = now;
                h.observed(game, now);
                if (authorityAt && now - authorityAt <= 350) {
                    if (std::hypot(movement.dx, movement.dy) <= .005f) convergeStationary(movement, game, authority);
                    else if (correct)
                        if (auto e = lagMatched(h, authority, authorityAt, 50)) convergeMoving(movement, *e, limit);
                }
            }
            if (now % 50 == 0) {  // the client's intent tick
                if (now - previousAt > 600) movement = {0, 0, 90, 0};  // LiveAdapter::input: no fresh observation
                Message m{Kind::intent};
                m.entity = a.entity;
                m.session = a.session;
                m.grant = a.version;
                m.sequence = ++seq;
                m.stamp = seq;
                m.motion = movement;
                toServer.push_back({now + 25, m.motion});
            }
            while (!toServer.empty() && toServer.front().first <= now) {
                Message m{Kind::intent};
                m.entity = a.entity;
                m.session = a.session;
                m.grant = a.version;
                m.sequence = ++seq + 1000000;
                m.stamp = m.sequence;
                m.motion = toServer.front().second;
                check(w.intent(a, m, limit), "intent accepted");
                toServer.pop_front();
            }
            if (now % 50 == 25) {  // the server tick
                w.step();
                inFlight.push_back({now + 25, w.markers.at(a.entity).pose});
                // The error viewers see: the server's position against the game's when it was taken.
                const float error = std::abs(w.markers.at(a.entity).pose.x - speed * float(now - 1000 - 60) / 1000.f);
                if (now > 6000) {
                    maxError = std::max(maxError, error);
                    sum += error;
                    ++samples;
                }
            }
            while (!inFlight.empty() && inFlight.front().first <= now) {
                authority = inFlight.front().second;
                authorityAt = now;
                inFlight.pop_front();
            }
        }
        return std::pair{sum / float(samples), maxError};
    };
    const auto [before, beforeMax] = run(false, 6, 1);
    const auto [after, afterMax] = run(true, 6, 1);
    std::cout << "self-sync running 6 m/s: mean error " << before << " m -> " << after << " m, max " << beforeMax << " -> "
              << afterMax << "\n";
    check(before > 5, "the bug: lost observations leave the running player's server position further and further behind");
    // What is left is the hitch itself (the game sent nothing for 700 ms), caught up within about a second.
    check(after < 1.f && afterMax < 2.f, "corrected while moving: within a metre on average, 2 m right after a hitch");
    // A car the server does not know about at 25 m/s: unit intents fall behind at 15 m/s; the granted budget follows.
    const auto [slow, slowMax] = run(true, 25, 1);
    const auto [fast, fastMax] = run(true, 25, fastMotionLimit);
    std::cout << "self-sync driving 25 m/s: unit intents mean " << slow << " m, fast motion mean " << fast << " m (max "
              << fastMax << ")\n";
    check(slow > 100, "unit intents: the server's position falls behind a 25 m/s car");
    check(fast < 2.f && fastMax < 8.f, "fast motion: the server follows the car (the peak is a hitch at 25 m/s)");
    // Stats: one line per reportMs, a fresh window after it.
    {
        Stats st;
        check(st.take(1000, 40).empty(), "the first call starts the window");
        st.sample(2, true);
        st.sample(4, true);
        st.sample(.5f, false);
        ++st.corrected;
        ++st.saturated;
        check(st.take(5000, 40).empty(), "not before reportMs");
        const auto line = st.take(11000, 40);
        check(line.find("\"event\":\"self_sync\"") != std::string::npos && line.find("\"moving_err_mean_m\":3") != std::string::npos &&
                  line.find("\"moving_err_max_m\":4") != std::string::npos && line.find("\"corrected\":1") != std::string::npos &&
                  line.find("\"saturated\":1") != std::string::npos && line.find("\"rtt_ms\":40") != std::string::npos,
              "the self_sync line");
        check(st.moving == 0 && st.take(21000, 40).empty(), "a fresh window; nothing measured: no line");
    }
}
// 0.2.42: fastMotionCapability. World::intent takes intents up to the granted limit and never more; unit by default.
void fastMotion() {
    World w(20);
    auto a = w.reserve();
    w.join(a);
    Message m{Kind::intent};
    m.entity = a.entity;
    m.session = a.session;
    m.grant = a.version;
    m.sequence = 1;
    m.stamp = 1;
    m.motion = {2.5f, 0, 90, 0};
    check(!w.intent(a, m), "unit intents only without the capability");
    check(w.intent(a, m, fastMotionLimit), "granted: 25 m/s taken");
    w.step();
    check(std::abs(w.markers.at(a.entity).pose.x - 1.25f) < 1e-4f && std::abs(w.markers.at(a.entity).speedMps - 25) < 1e-3f,
          "integrated at 25 m/s (speedMps follows for combat's teleport watch)");
    m.sequence = 2;
    m.stamp = 2;
    m.motion = {fastMotionLimit * 1.01f, 0, 90, 0};
    check(!w.intent(a, m, fastMotionLimit), "over the granted limit: refused");
    m.motion = {.5f, 0, 90, 0};
    check(w.intent(a, m, .2f), "a limit under 1 is never stricter than unit intents");
    check(compat::capabilityBit("fast-motion") == fastMotionCapability, "capability name");
}
// 0.2.42: the replica_stats counters: late and held frames, buffer lead, teleports, late-guess corrections.
void replicaStats() {
    MarkerAdapter a;
    a.start();
    Replicas r(a, 1);
    Message m{Kind::enter};
    m.session = m.entity = m.generation = 1;
    r.apply(m);
    m.kind = Kind::pose;
    for (Id t = 1; t <= 4; ++t) {  // walking 0.5 m a tick
        m.tick = t;
        m.position.x = 0.5f * float(t);
        r.apply(m);
    }
    r.render(2);    // interpolating, 2 ticks of lead
    r.render(5);    // late: dead reckoning one tick past the newest (x = 2.5)
    r.render(9);    // past the reckoning limit: held
    m.tick = 6;
    m.position.x = 2.0f;  // the player had stopped at 2 m: the guess (3.5 at tick 7, held) was off
    r.apply(m);
    m.tick = 8;
    m.teleport = 1;
    m.position.x = 50;
    r.apply(m);
    check(r.report(1000, 20, 100, 5, 0).empty(), "the first call starts the window");
    const auto line = r.report(11000, 20, 100, 5, 0);
    check(line.find("\"event\":\"replica_stats\"") != std::string::npos && line.find("\"frames\":3") != std::string::npos,
          "three frames counted");
    check(line.find("\"teleports\":1") != std::string::npos && line.find("\"corrections\":1") != std::string::npos,
          "the teleport and one late-guess correction");
    // Drawn at x = 3.5 (held at 4 + maxReckonTicks); the next snapshot puts the player at 2 m: 1.5 m off.
    check(line.find("\"correction_mean_m\":1.5") != std::string::npos, "the correction is the guess's error in metres");
    check(line.find("\"late_pct\":66.67") != std::string::npos && line.find("\"held_pct\":33.33") != std::string::npos,
          "late and held shares");
    check(r.report(12000, 20, 100, 5, 0).empty(), "once per reportMs");
}

// ---- 0.2.43: one look per SixM car for every player ----------------
// The shared text form (shared/vehicle_look.hpp): canonical strings, refusals, bounds. The same strings are in
// server/examples/online.garage/test.lua (the garage's parse_slots must agree).
void vehicleLookCodec() {
    using namespace vlook;
    auto canon = [](std::string_view t) { return canonical(t).value_or("<refused>"); };
    check(canon("FDB508CB:1A2B,96853611:00000000,5a3d8325:ff") == "FDB508CB:00001A2B,5A3D8325:000000FF",
          "normalised: 8 upper-case digits, empty items dropped, order kept (the garage's own golden string)");
    check(canon("6a3f00c1;fdb508cb:2") == "6A3F00C1;FDB508CB:00000002", "a preset before ';'");
    check(canon("0;FDB508CB:2") == "FDB508CB:00000002", "a zero preset is no preset");
    check(canon("1;") == "00000001;", "a preset alone");
    check(canon("8C570222:5,FDB508CB:1") == "FDB508CB:00000001", "the tracker slot is dropped (ViceHook removes trackers)");
    check(canon("FDB508CB:1,fdb508cb:2") == "FDB508CB:00000001", "a slot named twice keeps its first item");
    check(canon("").empty() && parse("")->empty(), "the empty look");
    for (const char *bad : {"FDB508CB", "FDB508CB:XYZ", "FDB508CB:1,,2:3", "123456789:1", ",FDB508CB:1", "FDB508CB:1,", "x;FDB508CB:1",
                            "1;2;FDB508CB:1", "123456789;", ":1", "FDB508CB:", " FDB508CB:1", "FDB508CB:1 ", ";", "FDB508CB:+1"})
        check(!parse(bad), "a malformed look is refused, never repaired");
    // Bounds: 64 slots kept, the 65th refused; skipped slots do not count; the longest canonical text is maxText.
    std::string full = "ABCDEF01;";
    for (int i = 1; i <= 64; ++i) full += (i > 1 ? "," : "") + std::to_string(1000 + i) + ":7";
    const auto big = parse(full);
    check(big && big->count == 64 && format(*big).size() == vlook::maxText, "64 slots and a preset: the longest canonical text");
    check(!parse(full + ",2000:7"), "a 65th slot is refused");
    check(parse(full + ",2000:0,1001:9,8C570222:1").has_value(), "empty, repeated and tracker slots do not count");
    check(!parse(std::string(maxInput + 1, '1')), "text longer than maxInput is refused");
    // Golden bytes: the record crosses the client <-> game mailboxes as is.
    static_assert(sizeof(Look) == 8 + maxSlots * 8 && std::is_trivially_copyable_v<Look>);
    Look l{};
    check(add(l, 0xFDB508CB, 0x1A2B) && add(l, trackerSlot, 1) && add(l, 0xFDB508CB, 5) && add(l, 0x96853611, 0) && l.count == 1,
          "add() skips the tracker, a repeated slot and an empty item");
    unsigned char bytes[16]{};
    std::memcpy(bytes, &l, sizeof bytes);
    const unsigned char golden[16] = {0, 0, 0, 0, 1, 0, 0, 0, 0xCB, 0x08, 0xB5, 0xFD, 0x2B, 0x1A, 0, 0};
    check(std::memcmp(bytes, golden, sizeof golden) == 0, "the record's bytes: preset, count, then slot and item (little endian)");
    check(parse(format(*big)) == big && l.itemIn(0xFDB508CB) == 0x1A2B && l.itemIn(0x96853611) == 0, "round trip; itemIn");
    std::set<std::uint32_t> seen;
    for (auto slot : lookSlots) check(slot != trackerSlot && seen.insert(slot).second, "the read slots: no tracker, no repeats");
    check(lookSlots[0] == 0xFDB508CBu, "paint is read first, so a full look never cuts it off");
    // 0.2.43 fix 3: condition slots.
    for (auto slot : lookSlots) check(!stateSlot(slot), "no mod slot is a state slot");
    check(stateSlot(radioSlot) && stateSlot(sirenSlot) && !conditionSlot(radioSlot) && !conditionSlot(sirenSlot) &&
              conditionSlot(bodySlot) && conditionSlot(radioStartSlot) && stateSlot(dirtSlot),
          "radio and siren are state an older client knows; the condition slots are new");
    check(healthOf(health(1000)) == 1000 && healthOf(health(-4000)) == -4000 && healthOf(health(352)) == 350 &&
              healthOf(health(-1e9f)) == -4000 && healthOf(health(5000)) == 1000 && health(0) != 0 && health(-4000) != 0,
          "healths in steps of 10, clamped, never item 0");
    check(health(355.f) == health(351.f) || health(355.f) == health(359.f), "a slowly burning engine is not news on every read");
    check(flags(0) != 0 && flagsOf(flags(0x13)) == 0x13, "flags are never item 0");
    Look car{};
    add(car, 0xFDB508CB, 5);
    add(car, radioSlot, 0x1234);
    add(car, bodySlot, health(700));
    add(car, radioStartSlot, 1000);
    const auto [paintPart, statePart] = split(car);
    check(paintPart.count == 2 && statePart.count == 2 && paintPart.itemIn(radioSlot) == 0x1234 && statePart.itemIn(bodySlot) == health(700),
          "split: paint and radio station / condition");
    check(merge(paintPart, statePart) == car && merge(paintPart, paintPart) == paintPart, "merge puts them back (condition slots only)");
    Look later = car;
    put(later, radioStartSlot, 2400);
    Look farOff = car;
    put(farOff, radioStartSlot, 3000);
    Look wrapped = car;
    put(wrapped, radioStartSlot, 0xFFFFFFF0u);
    check(sameCar(car, later) && !sameCar(car, farOff) && !(car == later), "a track start read again 1.4 s off is the same car; 2 s is not");
    Look nearWrap = wrapped;
    put(nearWrap, radioStartSlot, 0x00000100u);
    check(sameCar(wrapped, nearWrap), "across the clock's wrap");
    Look damaged = car;
    put(damaged, bodySlot, health(600));
    check(!sameCar(car, damaged), "any other difference is a change");
}
// The server's rules (server/vehicle_looks.hpp): one look per spawn, first report wins, only the driver changes it, one
// change every 2 s, notices on stream enter and on change only, nothing for a client without vehicleLookCapability.
void vehicleLookServer() {
    using V = VehicleLookBook::Verdict;
    VehicleLookBook b;
    b.setClient("s1", true);
    b.setClient("s2", true);  // s3: an older client (no capability)
    check(b.observe("v1", 1, "", 0) == VehicleLookBook::Seed::none && b.rev("v1") == 0, "a car without metadata.look has no look yet");
    check(!b.deliver("s1", "v1"), "no look, no notice");
    auto report = [&](std::string_view session, std::string_view car, std::uint64_t gen, std::string_view text, bool controller,
                      bool driverReports, bool nearby, std::uint64_t now) {
        return b.report({session, car, gen, text, controller, driverReports, nearby, now});
    };
    check(report("s3", "v1", 1, "FDB508CB:1", true, false, true, 900).verdict == V::unsupported, "an older client's report is refused");
    check(report("s2", "v1", 1, "FDB508CB:1", false, true, true, 900).verdict == V::notAllowed, "a viewer waits for the driver's first look");
    check(report("s2", "v1", 1, "FDB508CB:1", false, false, false, 900).verdict == V::notAllowed, "a viewer outside the stream is refused");
    check(report("s1", "v1", 1, "zz", true, true, true, 900).verdict == V::invalid && report("s1", "v1", 1, "", true, true, true, 900).verdict == V::invalid,
          "a malformed or empty look is refused");
    check(report("s1", "v1", 2, "FDB508CB:1", true, true, true, 900).verdict == V::stale && report("s1", "v9", 1, "FDB508CB:1", true, true, true, 900).verdict == V::stale,
          "another generation or an unknown car is stale");
    const auto first = report("s1", "v1", 1, "fdb508cb:1", true, true, true, 1000);
    check(first.verdict == V::accepted && first.first && b.find("v1")->look == "FDB508CB:00000001" && b.rev("v1") > 0, "the driver's first look");
    const auto rev1 = b.rev("v1");
    auto n = b.deliver("s1", "v1");
    check(n && n->rev == rev1 && n->look == "FDB508CB:00000001" && n->generation == 1, "the look goes to a viewer once");
    check(b.observe("v1", 1, "", 1200) == VehicleLookBook::Seed::unchanged && !b.deliver("s1", "v1"), "not again on the next pass (a pose change)");
    check(!b.deliver("s3", "v1"), "an older client gets no look");
    check(report("s2", "v1", 1, "FDB508CB:2", false, false, true, 1500).verdict == V::notAllowed, "once a car has a look only the driver changes it");
    check(report("s1", "v1", 1, "FDB508CB:2", true, true, true, 2500).verdict == V::rateLimited, "one change every 2 s");
    check(report("s1", "v1", 1, "FDB508CB:1", true, true, true, 2500).verdict == V::unchanged, "the same look is no change");
    check(report("s1", "v1", 1, "FDB508CB:2", true, true, true, 3000).verdict == V::accepted && b.rev("v1") > rev1, "the driver's change");
    n = b.deliver("s1", "v1");
    check(n && n->look == "FDB508CB:00000002" && n->rev == b.rev("v1"), "a change goes out again");
    n = b.deliver("s2", "v1");
    check(n && n->look == "FDB508CB:00000002", "a viewer that sees the car for the first time gets its current look");
    b.left("s1", "v1");
    check(b.deliver("s1", "v1").has_value(), "after leaving the stream, the look is sent again on the next enter");
    // Nobody drives (or the driver's client cannot report): the first player near the car sets it.
    b.observe("v2", 4, "", 0);
    check(report("s2", "v2", 4, "FDB508CB:3", false, false, true, 100).first, "with no reporting driver a nearby viewer's look is first");
    check(report("s1", "v2", 4, "FDB508CB:4", false, false, true, 5000).verdict == V::notAllowed, "and the next viewer's is refused");
    // metadata.look (a personal vehicle's saved paint) seeds the spawn and follows the resource's changes.
    check(b.observe("v3", 1, "fdb508cb:7", 0) == VehicleLookBook::Seed::seeded && b.find("v3")->look == "FDB508CB:00000007", "seeded from metadata.look");
    const auto seeded = b.rev("v3");
    check(b.observe("v3", 1, "fdb508cb:7", 10) == VehicleLookBook::Seed::unchanged && b.rev("v3") == seeded, "the same metadata: no change");
    check(b.observe("v3", 1, "FDB508CB:8", 20) == VehicleLookBook::Seed::changed && b.rev("v3") > seeded, "the resource saved a new look");
    check(b.observe("v4", 1, "zz", 0) == VehicleLookBook::Seed::invalid && b.rev("v4") == 0, "an invalid metadata.look is ignored");
    // A new spawn starts again.
    check(b.observe("v1", 2, "", 4000) == VehicleLookBook::Seed::none && b.rev("v1") == 0 && !b.deliver("s1", "v1"), "a new generation has no look");
    check(report("s1", "v1", 1, "FDB508CB:2", true, true, true, 9000).verdict == V::stale, "a report for the old spawn is stale");
    b.retain({"v1", "v3"});
    check(!b.find("v2") && !b.find("v4") && b.find("v3"), "despawned cars are forgotten");
    b.setClient("s1", false);
    check(!b.client("s1") && !b.deliver("s1", "v3"), "a closed connection loses its capability and deliveries");
    // A notice with the longest look still fits one record (protocol maxText).
    std::string longest = "ABCDEF01;";
    for (int i = 1; i <= 64; ++i) longest += (i > 1 ? "," : "") + std::to_string(1000 + i) + ":7";
    const std::string notice = R"({"t":"event","name":"vehicle.look","data":{"vehicle_id":")" + std::string(36, 'f') +
                               R"(","generation":"18446744073709551615","rev":"18446744073709551615","entity":"18446744073709551615","look":")" +
                               *vlook::canonical(longest) + R"("},"script":false})";
    check(notice.size() < maxText, "the largest vehicle.look notice fits one record");
    // 0.2.43 fix 3: the condition (damage, engine, lights, radio track) travels apart ("state"): an older 0.2.43 client
    // would fit those slots as parts. Only the driver gives a car's condition.
    {
        VehicleLookBook c;
        c.setClient("d", true);
        c.setClient("v", true);
        c.observe("car", 1, "", 0);
        const std::string paint = "FDB508CB:00000005,5AD10001:1234ABCD";
        const std::string state = "5AD10010:800011F8,5AD10012:80000003,5AD10020:0000BEEF,5AD10021:00010000";
        check(c.report({"v", "car", 1, paint + "," + state, false, false, true, 100}).verdict == V::accepted &&
                  c.find("car")->look == paint, "a nearby player's first look: the paint, never a condition");
        check(c.report({"d", "car", 1, paint + "," + state, true, true, true, 3000}).verdict == V::accepted &&
                  c.find("car")->look == paint + "," + state, "the driver's condition");
        const auto out = c.deliver("v", "car");
        check(out && out->look == paint && out->state == state, "delivered as look (paint, radio) and state (condition, track)");
        c.report({"d", "car", 1, "FDB508CB:00000006", true, true, true, 6000});
        const auto plain = c.deliver("v", "car");
        check(plain && plain->look == "FDB508CB:00000006" && plain->state.empty(), "no condition: no state");
        check(c.report({"v", "car", 1, "5AD10010:800011F8", false, false, true, 9000}).verdict == V::invalid,
              "a viewer's condition alone is no look");
        // Audit 2: another driver drops the last driver's condition; the same driver or nobody keeps it.
        check(c.report({"d", "car", 1, paint + "," + state, true, true, true, 12000}).verdict == V::accepted, "the condition again");
        const auto withCondition = c.rev("car");
        check(!c.driver("car", "d") && !c.driver("car", "") && c.rev("car") == withCondition, "the same driver, or nobody: kept");
        check(c.driver("car", "x") && c.find("car")->look == paint && c.rev("car") > withCondition, "a new driver: the paint stays, the condition goes");
        check(!c.driver("car", "y"), "once");
        const auto handed = c.deliver("v", "car");
        check(handed && handed->look == paint && handed->state.empty(), "viewers get the look without it");
    }
}
// Which cars the game shows (client/vehicle_selection.hpp): the nearest 32, the driven car always, 20 m of hysteresis.
void vehicleSelection() {
    std::vector<VehicleCandidate> cars;
    for (std::uint64_t i = 0; i < 40; ++i) cars.push_back({100 + i, float(i) * 10, 0, 0, false, false});
    auto chosen = nearestVehicles(cars, std::tuple{0.f, 0.f, 0.f}, 32);
    check(chosen.size() == 32 && chosen.front() == 100 && *std::max_element(chosen.begin(), chosen.end()) == 131, "the nearest 32");
    cars[39].pinned = true;
    chosen = nearestVehicles(cars, std::tuple{0.f, 0.f, 0.f}, 32);
    check(chosen.front() == 139 && std::count(chosen.begin(), chosen.end(), 131) == 0, "the car this client drives is always shown");
    std::vector<VehicleCandidate> edge = {{1, 100, 0, 0, true, false}, {2, 85, 0, 0, false, false}};
    check(nearestVehicles(edge, std::tuple{0.f, 0.f, 0.f}, 1) == std::vector<std::uint64_t>{1}, "a shown car is not swapped for one 15 m nearer");
    edge[1].x = 79;
    check(nearestVehicles(edge, std::tuple{0.f, 0.f, 0.f}, 1) == std::vector<std::uint64_t>{2}, "but is for one more than 20 m nearer");
    check(nearestVehicles(edge, std::nullopt, 1) == std::vector<std::uint64_t>{1}, "no viewer known: the shown cars stay");
    // Through VehicleReplicas and the mock game: 40 cars in the stream, the viewer walks along them.
    MarkerAdapter game;
    game.start();
    VehicleReplicas replicas(game, 7, 10);
    for (Id i = 0; i < 40; ++i) {
        Message m{Kind::enter};
        m.session = 7;
        m.entity = 100 + i;
        m.generation = 1;
        m.tick = 10;
        m.position = {float(i) * 10, 0, 0, 0};
        m.hasVehicle = true;
        m.vehicleModel = 0x65A46D35B8A9CFADull;
        m.vehicleSpawn = 1 + i;
        replicas.apply(m);
    }
    replicas.setViewer({0, 0, 0, 0});
    replicas.render(10, 1000);
    auto xs = [&] {
        std::vector<float> out;
        for (const auto &[h, v] : game.vehicleBindings()) out.push_back(v.pose.x);
        std::sort(out.begin(), out.end());
        return out;
    };
    auto shown = xs();
    check(shown.size() == 32 && shown.back() == 310, "at most 32 cars, the nearest (0.2.42: the first 16 to arrive)");
    replicas.setViewer({400, 0, 0, 0});
    replicas.render(10, 1100);
    check(xs() == shown, "chosen again only every selectMs");
    replicas.render(10, 1300);
    shown = xs();
    check(shown.size() == 32 && shown.front() == 80 && shown.back() == 390, "the viewer moved: the far cars go, the near ones come");
}
// 0.2.43 car colour fix (two-client test 2026-12-18, build 94d8a55): a car red on its driver's screen, silver on
// the other player's, while that copy held all 11 slots of the look. Each game builds its copy from a factory preset it
// picks at random, and no native reads the preset back: the slots agreed, the cars did not. A fake car whose colour is its
// preset's whatever its slots say: before the fix the two copies hold the same slots in two colours; now both are put on
// the preset the look names or its paint picks, and show one colour.
void vehicleLookPreset() {
    using namespace larp;
    using E = LookApplier::Event;
    // The pure parts.
    // 0.2.48: a car that arrives beside a player is seen in its own paint, not in the game's pick first.
    {
        FirstPaint p;
        check(p.alpha(true, true, false, 1000) == 0 && p.busy() && p.alpha(true, true, false, 2400) == 0, "a new copy stays unseen while its paint goes on");
        const int first = p.alpha(true, false, false, 2450);
        check(first > 0 && first < 255 && p.alpha(true, false, false, 2600) > first && p.alpha(true, false, false, 2800) == 255 && !p.busy() &&
                  p.alpha(true, true, false, 9000) == -1, "...fades in once the paint holds, and is never hidden again");
        FirstPaint slow;
        check(slow.alpha(true, true, false, 1) == 0 && slow.alpha(true, true, false, 2100) > 0 && slow.alpha(true, true, false, 2500) == 255,
              "a paint that never holds hides a car for two seconds at most");
        FirstPaint seat;
        check(seat.alpha(true, true, false, 1) == 0 && seat.alpha(true, true, true, 60) == 255 && seat.alpha(true, true, false, 90) == -1,
              "a car the player gets into is there at once");
        FirstPaint taken, seen;
        check(taken.alpha(true, true, false, 1, true) == 0 && taken.alpha(true, true, false, 1100, true) == 0 && taken.alpha(true, true, false, 1250, true) > 0,
              "with another player in it, unseen for little more than a second");
        seen.born = 100;
        check(seen.alpha(true, true, false, 900) == -1 && !seen.busy(), "a car made far away and seen since is not hidden when its handle is found");
        FirstPaint plain, late, gone;
        check(plain.alpha(false, false, false, 1) == -1 && plain.alpha(true, false, false, 100) == -1 && !plain.busy(), "a car without a look, or with it on already, is left alone");
        check(late.alpha(false, false, false, 1) == -1 && late.alpha(true, true, false, 900) == -1, "a car already seen is not hidden for a look that comes late");
        check(gone.alpha(true, true, false, 1) == 0 && gone.alpha(false, false, false, 100) > 0 && gone.alpha(false, false, false, 500) == 255, "a look taken back shows the car");
    }
    check(pickPreset({0x30, 0x10, 0x20}, 4) == pickPreset({0x20, 0x30, 0x10}, 4) && pickPreset({0x10, 0x20, 0x30}, 4) == 0x20 &&
              pickPreset({0x10, 0x20, 0x30}, 3) == 0x10,
          "the pick is the same whatever order the game lists the presets in (sorted, seed % count)");
    check(pickPreset({0x526BC3A0u, 0x10}, 0) == 0x10 && pickPreset({0x526BC3A0u, 0x6459677Bu, 0x691E2C3Bu}, 5) == 0 &&
              pickPreset({}, 7) == 0 && pickPreset({0, 0x10, 0x10}, 1) == 0x10,
          "never a preset the game draws without a body; none to pick: none; repeats and 0 dropped");
    check(std::is_sorted(std::begin(incompletePresets), std::end(incompletePresets)) && pickPreset({0xFE194DC7u, 0x10}, 1) == 0x10 &&
              pickPreset({0xFE194DC7u}, 3) == 0xFE194DC7u,
          "a preset without tyres is picked only when the kit has no other");
    vlook::Look red{};
    vlook::add(red, 0xFDB508CBu, 0x31CF6D0Fu);  // read back in a test: Paint 109 ...
    vlook::add(red, 0x805D8F10u, 0x99519785u);  // ... and the livery
    vlook::Look redPlus = red;
    vlook::add(redPlus, vlook::radioSlot, 0x077E9145u);
    vlook::add(redPlus, vlook::bodySlot, vlook::health(990));
    redPlus.preset = 0x1234u;
    vlook::Look other = red;
    vlook::put(other, 0xFDB508CBu, 0xE99C8FA2u);  // the friend's own copy: Paint 39
    check(vlook::paintSeed(red) == vlook::paintSeed(redPlus) && vlook::paintSeed(red) != vlook::paintSeed(other) &&
              vlook::format(vlook::paintPart(redPlus)) == "FDB508CB:31CF6D0F,805D8F10:99519785",
          "the seed is the paint and parts alone: the radio, the condition and the preset never move the car to another preset");
    {
        std::uint8_t head[presetArrayHead]{};
        const auto set = [&](std::size_t at, std::uint32_t v) { std::memcpy(head + at, &v, 4); };
        set(0x08, 17), set(0x0C, 17), set(0x10, 4);
        check(presetArrayCount(head) == 17, "the Animus's 17 presets: count +0x08, capacity +0x0C, element size 4 at +0x10 (VISE)");
        set(0x08, 6), set(0x0C, 8);
        check(presetArrayCount(head) == 6, "a capacity above the count");
        set(0x08, 9);
        check(presetArrayCount(head) == 0, "a count above the capacity: not an array");
        set(0x08, 4), set(0x10, 8);
        check(presetArrayCount(head) == 0, "elements that are not 4-byte hashes: not this array");
        set(0x10, 4), set(0x08, 0);
        check(presetArrayCount(head) == 0, "no presets");
    }
    // The fake car: built from a preset (the game's random pick at create, or one put on); its parts are that preset's,
    // and a fitted item changes the slot read but not the colour on screen (the in-game evidence).
    struct Car {
        std::map<std::uint32_t, std::map<std::uint32_t, std::uint32_t>> presetParts;  // preset -> slot -> item
        std::map<std::uint32_t, const char *> colourOf;
        std::map<std::uint32_t, std::uint32_t> itemSlot;
        std::vector<std::uint32_t> possible;
        std::set<std::uint32_t> police;
        std::map<std::uint32_t, std::int64_t> slots;
        std::uint32_t built{}, put{}, swapTo{};
        unsigned applies{}, trackerDrops{};
        bool presets = true;
        void build(std::uint32_t p) {
            built = p;
            slots.clear();
            for (const auto &[s, i] : presetParts[p]) slots[s] = i;
        }
        const char *colour() const { return colourOf.at(built); }
        void settle() {  // the frames after a preset: its parts swap in
            if (swapTo) build(swapTo), swapTo = 0;
        }
        std::int64_t read(std::uint32_t slot) { auto it = slots.find(slot); return it == slots.end() ? 0 : it->second; }
        void remove(std::uint32_t item) { for (auto &[s, i] : slots) if (i == std::int64_t(item)) i = 0; }
        void fit(std::uint32_t item) { slots[itemSlot.at(item)] = item; }
        void setState(std::uint32_t, std::uint32_t) {}
        void beginStates(const vlook::Look &) {}
    };
    struct PresetCar : Car {
        std::uint32_t presetOn() { return put; }
        std::vector<std::uint32_t> presetChoices() { return presets ? possible : std::vector<std::uint32_t>{}; }
        bool presetPlain(std::uint32_t p) { return !police.contains(p); }
        bool applyPreset(std::uint32_t p) {
            put = swapTo = p;
            ++applies;
            return true;
        }
        void dropTracker() { ++trackerDrops; }
    };
    Car animus;
    animus.possible = {0xA1, 0xB2, 0xC3, 0xD4};
    animus.presetParts = {{0xA1, {{0xFDB508CBu, 0x31CF6D0Fu}, {0x805D8F10u, 0x99519785u}}},
                          {0xB2, {{0xFDB508CBu, 0xE99C8FA2u}, {0x805D8F10u, 0x0D191472u}}},
                          {0xC3, {{0xFDB508CBu, 0x11111111u}, {0x805D8F10u, 0x22222222u}}},
                          {0xD4, {{0xFDB508CBu, 0x33333333u}, {0x805D8F10u, 0x44444444u}}}};
    animus.colourOf = {{0xA1, "red"}, {0xB2, "silver"}, {0xC3, "blue"}, {0xD4, "white"}};
    for (const auto &[p, parts] : animus.presetParts)
        for (const auto &[s, i] : parts) animus.itemSlot[i] = s;
    // Before: a game that fits slots only (what 94d8a55 did).
    {
        Car owner = animus, friendCopy = animus;
        owner.build(0xA1);       // red on the owner's screen
        friendCopy.build(0xB2);  // silver on the friend's
        LookApplier a;
        a.tick(3, red, 0, friendCopy);
        const auto held = a.tick(3, red, 400, friendCopy);
        check(held.event == E::held && held.held == 2 && std::string(friendCopy.colour()) == "silver" && std::string(owner.colour()) == "red",
              "the bug as seen in game: look_held 2/2 (11/11 in game), red on one screen and silver on the other");
    }
    // After: every copy is put on the look's preset, the owner's own included.
    PresetCar base;
    static_cast<Car &>(base) = animus;
    PresetCar owner = base, friendCopy = base, late = base;
    owner.build(0xA1);
    friendCopy.build(0xB2);
    late.build(0xD4);
    const std::uint32_t chosen = pickPreset(animus.possible, vlook::paintSeed(red));
    // The owner drives the car he spawned: the server's first look is his own read, echoed back.
    LookApplier own;
    auto r = own.tick(3, red, 0, owner, false, true);
    check(r.event == E::applied && r.presetPut && r.preset == chosen && owner.put == chosen && r.fitted == 0 && r.asked == 2,
          "the driver's own copy goes on the look's preset first; no slot is fitted in that pass");
    check(own.tick(3, red, 999, owner, false, true).event == E::none, "nothing checked before the preset had 1 s to settle");
    owner.settle();
    r = own.tick(3, red, 1000, owner, false, true);
    check(r.event == E::refitted && r.fitted == 2 && owner.trackerDrops == 1 && owner.read(0xFDB508CBu) == 0x31CF6D0F,
          "then his paint and parts go back on (as any copy, the radio left to him) and a preset's tracker comes off");
    check(own.tick(3, red, 1600, owner, false, true).event == E::held && own.holds(3), "and hold");
    // The friend's copy: the same preset, then the same slots.
    LookApplier fr;
    r = fr.tick(3, red, 50, friendCopy);
    check(r.presetPut && friendCopy.put == chosen, "the friend's copy goes on the same preset");
    friendCopy.settle();
    fr.tick(3, red, 1050, friendCopy);
    check(fr.tick(3, red, 1650, friendCopy).event == E::held, "its slots hold");
    owner.settle();
    check(std::string(owner.colour()) == friendCopy.colour() && owner.built == friendCopy.built && owner.slots == friendCopy.slots,
          "one car on both screens: the same preset (colour) and the same slots");
    check(sixm::larp::presetOfModel(0xBF0A70C52349C98Full, 0x2CA274DE) && !sixm::larp::presetOfModel(0xBF0A70C52349C98Full, 0xFA358EC9) && !sixm::larp::presetOfModel(0, 0x2CA274DE) &&
              !sixm::larp::presetOfModel(0xBF0A70C52349C98Full, 1), "a police Stanier's preset is a Stanier's, an ambulance's is not");
    // A server names a police or ambulance version: another kit's preset of the same car goes on, one
    // of another car, or one that leaves no body, does not.
    struct KitCar : PresetCar {
        std::set<std::uint32_t> ofCar;
        bool presetKnown(std::uint32_t p) { return ofCar.contains(p); }
    };
    for (const auto &[wanted, on] : {std::pair{0xE5u, true}, std::pair{0xF6u, false}, std::pair{0x526BC3A0u, false}}) {
        KitCar kit;
        static_cast<PresetCar &>(kit) = base;
        kit.build(0xB2);
        kit.presetParts[0xE5] = kit.presetParts[0xA1];
        kit.ofCar = {0xA1, 0xB2, 0xC3, 0xD4, 0xE5, 0x526BC3A0};
        vlook::Look version;
        version.preset = wanted;
        LookApplier k;
        const auto first = k.tick(1, version, 0, kit);
        check(first.presetPut && (kit.put == wanted) == on && first.presetMissing == !on, "a look's preset of another kit: only one of this car, with a body");
    }
    // The driver's next read names the preset; every copy keeps it (the seed ignores it, and an explicit one wins).
    vlook::Look named = red;
    named.preset = chosen;
    const unsigned applies = friendCopy.applies;
    r = fr.tick(4, named, 3000, friendCopy);
    check(r.preset == chosen && !r.presetPut && friendCopy.applies == applies && r.fitted == 0, "a look naming the preset it has: nothing to redo");
    check(fr.tick(4, named, 3400, friendCopy).event == E::held, "and it holds");
    LookApplier lj;
    r = lj.tick(4, named, 0, late);
    check(r.presetPut && late.put == chosen, "a late joiner's copy (built white) goes on the named preset");
    late.settle();
    lj.tick(4, named, 1000, late);
    check(std::string(late.colour()) == owner.colour(), "and shows the owner's car");
    // A preset of another kit (a police version's look on a plain copy) is never put on; the paint's pick is.
    {
        PresetCar plain = base;
        plain.build(0xB2);
        vlook::Look police = red;
        police.preset = 0x99;
        LookApplier p;
        r = p.tick(1, police, 0, plain);
        check(r.presetMissing && r.preset == pickPreset(animus.possible, vlook::paintSeed(police)) && plain.put == r.preset,
              "another kit's preset: the paint's pick instead, the same on every plain copy");
    }
    // A look that names none never makes a plain car a police one; a police kit keeps its police presets.
    {
        PresetCar car = base;
        car.police = {0xA1, 0xB2, 0xC3};
        car.build(0xD4);
        LookApplier p;
        check(p.tick(1, red, 0, car).preset == 0xD4, "only the kit's plain presets are picked from");
        PresetCar policeKit = base;
        policeKit.police = {0xA1, 0xB2, 0xC3, 0xD4};
        LookApplier q;
        check(q.tick(1, red, 0, policeKit).preset == chosen, "a kit of police presets only: picked from all of them");
    }
    // Nothing to pick from (the native missing, a model without presets) or no paint: the slots alone, as before.
    {
        PresetCar none = base;
        none.presets = false;
        none.build(0xB2);
        LookApplier p;
        r = p.tick(1, red, 0, none);
        check(!r.presetPut && !r.preset && r.fitted == 2 && none.applies == 0, "no presets readable: the slots are fitted at once");
        PresetCar siren = base;
        siren.build(0xB2);
        vlook::Look onlySiren{};
        vlook::add(onlySiren, vlook::sirenSlot, 1);
        LookApplier s;
        r = s.tick(1, onlySiren, 0, siren);
        check(!r.presetPut && siren.applies == 0, "a look without paint (a police car's siren) puts no preset on");
    }
    // A later drift of a slot puts the slot back, never the preset again.
    {
        friendCopy.slots[0x805D8F10u] = 0x0D191472u;
        const unsigned before = friendCopy.applies;
        r = fr.tick(4, named, 9000, friendCopy);
        check(r.event == E::drifted && !r.presetPut && friendCopy.applies == before && friendCopy.slots[0x805D8F10u] == 0x99519785u,
              "a drifted slot is fitted again at once; the preset stays");
    }
}
// The game module's look schedule without a ViceHook export (adapters/larp/vehicle_look_apply.hpp), and its create rules.
void vehicleLookApply() {
    using namespace larp;
    struct FakeGame {
        std::map<std::uint32_t, std::int64_t> slots;  // absent: unknown
        std::set<std::uint32_t> stubborn;             // slots whose fit does nothing
        std::vector<std::uint32_t> removed;
        std::map<std::uint32_t, std::uint32_t> itemSlot;  // which slot an item goes in
        std::int64_t read(std::uint32_t slot) { auto it = slots.find(slot); return it == slots.end() ? -1 : it->second; }
        void remove(std::uint32_t item) {
            removed.push_back(item);
            for (auto &[s, i] : slots) if (i == std::int64_t(item)) i = 0;
        }
        void fit(std::uint32_t item) {
            const auto slot = itemSlot.at(item);
            if (!stubborn.contains(slot)) slots[slot] = item;
        }
        std::vector<std::pair<std::uint32_t, std::uint32_t>> states;
        void setState(std::uint32_t slot, std::uint32_t item) {
            states.push_back({slot, item});
            slots[slot] = item;
        }
        unsigned began{};
        void beginStates(const vlook::Look &) { ++began; }
    } game;
    game.itemSlot = {{1, 0xA}, {2, 0xB}, {3, 0xC}, {4, 0xA}};
    game.slots = {{0xA, 9}};  // 0xB unknown to the game until fitted
    vlook::Look look{};
    vlook::add(look, 0xA, 1);
    vlook::add(look, 0xB, 2);
    LookApplier a;
    using E = LookApplier::Event;
    check(a.tick(0, look, 0, game).event == E::none && !a.pending(0), "no server look: nothing to do");
    auto r = a.tick(5, look, 1000, game);
    check(r.event == E::applied && r.asked == 2 && r.fitted == 2 && r.unknown == 1 && game.removed == std::vector<std::uint32_t>{9},
          "the first pass removes what is in a slot, then fits the look's item");
    check(a.pending(5) && a.tick(5, look, 1399, game).event == E::none, "checked 0.4 s later, not before");
    r = a.tick(5, look, 1400, game);
    check(r.event == E::held && r.held == 2 && a.appliedRev == 5 && !a.pending(5), "every slot holds: the look is on");
    check(a.tick(5, look, 9000, game).event == E::none, "then nothing until a new revision");
    // A slot that does not take: fitted again at 0.4 s and 1 s, given up at 4 s (no loop), until the next revision.
    vlook::add(look, 0xC, 3);
    game.stubborn = {0xC};
    game.slots[0xC] = 0;
    check(a.tick(6, look, 10000, game).event == E::applied, "a new revision is put on");
    check(a.tick(6, look, 10400, game).event == E::refitted && a.tick(6, look, 11000, game).event == E::refitted, "fitted again at each check");
    r = a.tick(6, look, 14000, game);
    check(r.mismatchSlot == 0xC && r.expectedItem == 3 && r.actualItem == 0,
          "paint verification identifies the rejected slot and distinguishes empty from unreadable");
    check(r.event == E::gaveUp && r.held == 2 && r.asked == 3 && a.gaveUpRev == 6 && a.appliedRev == 5 && !a.pending(6),
          "given up after the 4 s check; the last held look stays the applied one");
    check(a.tick(6, look, 20000, game).event == E::none, "no further tries for that revision for 10 s");
    check(a.tick(6, look, 24000, game).event == E::applied, "0.2.43 fix: tried again from the start after 10 s (never left in another paint)");
    check(a.tick(7, look, 25000, game).event == E::applied, "a newer revision is tried again");
    // 0.2.43 fix (two-client test: a shared car in another paint on one screen): a held look is checked every 5 s
    // and put back when the game changed it; never on the car the local player drives.
    {
        LookApplier v;
        vlook::Look paint{};
        vlook::add(paint, 0xA, 1);
        game.stubborn.clear();
        game.slots[0xA] = 0;
        v.tick(9, paint, 0, game);
        check(v.tick(9, paint, 400, game).event == E::held && v.holds(9), "held");
        game.slots[0xA] = 4;  // the game re-rolled the paint
        check(v.tick(9, paint, 5399, game).event == E::none, "checked again only after 5 s");
        const auto d = v.tick(9, paint, 5400, game);
        check(d.event == E::drifted && d.fitted == 1 && game.slots[0xA] == 1 && !v.holds(9), "a changed paint is put back");
        check(v.tick(9, paint, 5800, game).event == E::held && v.holds(9), "and holds again");
        game.slots[0xA] = 4;
        check(v.tick(9, paint, 20000, game, false).event == E::none && game.slots[0xA] == 4, "the driven car's change is left alone");
    }
    // Radio and siren (vlook::stateSlot): set when they read otherwise, never counted for the paint.
    {
        LookApplier st;
        vlook::Look withRadio{};
        vlook::add(withRadio, 0xA, 1);
        vlook::add(withRadio, vlook::radioSlot, 0x1234ABCDu);
        vlook::add(withRadio, vlook::sirenSlot, 1);
        game.slots[0xA] = 1;
        game.states.clear();
        const auto r0 = st.tick(3, withRadio, 0, game);
        check(r0.asked == 1 && r0.fitted == 0 && game.states.size() == 2 && game.slots[vlook::radioSlot] == 0x1234ABCD &&
                  game.slots[vlook::sirenSlot] == 1, "the station and the siren are set, the paint already held");
        check(st.tick(3, withRadio, 400, game).event == E::held, "held on the paint alone");
        game.slots[vlook::radioSlot] = 0x55;  // tuned elsewhere on this copy
        game.states.clear();
        check(st.tick(3, withRadio, 5400, game).event == E::none && game.states.size() == 1 && game.slots[vlook::radioSlot] == 0x1234ABCD,
              "the check every 5 s tunes the station back without refitting the paint");
        check(withRadio.hasPaint(), "a look with paint has paint");
        vlook::Look onlySiren{};
        vlook::add(onlySiren, vlook::sirenSlot, 1);
        check(!onlySiren.hasPaint(), "a siren alone is no paint (the owner still reports the car's paint)");
        vlook::put(onlySiren, vlook::sirenSlot, 0);
        check(onlySiren.empty(), "put 0 takes a slot out");
        vlook::put(withRadio, vlook::radioSlot, vlook::radioOff);
        check(withRadio.itemIn(vlook::radioSlot) == vlook::radioOff && withRadio.count == 3, "put replaces in place");
        check(vlook::format(withRadio) == "0000000A:00000001,5AD10001:077E9145,5AD10002:00000001" &&
                  vlook::canonical("0000000A:1,5ad10001:77e9145,5AD10002:1") == vlook::format(withRadio),
              "state slots travel in the canonical text like any slot (server, garage and old clients keep them)");
    }
    // 0.2.43 review fix 10: the car the local player drives: the server's echo of the driver's own report (often an older
    // revision) never retunes its radio or refits a part; only the very first look a copy ever gets is put on (paint only).
    {
        LookApplier d;
        vlook::Look mine{};
        vlook::add(mine, 0xA, 1);
        vlook::add(mine, vlook::radioSlot, 0x1111u);
        game.slots[0xA] = 4;
        game.slots[vlook::radioSlot] = 0x2222;  // the driver tuned to another station since
        game.states.clear();
        const auto first = d.tick(1, mine, 0, game, false, true);
        check(first.event == E::applied && game.slots[0xA] == 1 && game.states.empty() && game.slots[vlook::radioSlot] == 0x2222,
              "the first look of a car spawned under the driver: paint put on, the radio left to the driver");
        game.slots[0xA] = 3;  // the driver changes the paint in a Mod Shop
        check(d.tick(2, mine, 1000, game, false, true).event == E::none && game.slots[0xA] == 3 && game.states.empty() &&
                  game.slots[vlook::radioSlot] == 0x2222 && d.holds(2),
              "a later revision (the echo) while driving: nothing written, the driver's car stays as the driver has it");
        check(d.tick(3, mine, 9000, game, false, true).event == E::none && game.states.empty(), "never, however many revisions");
    }
    check(hideUntilPainted(true, false, 2999) && !hideUntilPainted(true, false, 3000) && !hideUntilPainted(true, true, 10) &&
              !hideUntilPainted(false, false, 10),
          "a shared car is hidden until its server look holds, at most 3 s");
    // The tracker is never fitted even if a look named it.
    vlook::Look tracker{};
    tracker.count = 1;
    tracker.slots[0] = {vlook::trackerSlot, 4};
    check(LookApplier::fitAll(game, tracker).asked == 0, "the tracker stays off");
    // Creating other players' cars: collision give-up near the player, model retries.
    check(!createWithoutCollision(false, 7999, 10) && createWithoutCollision(false, 8000, 150) && !createWithoutCollision(false, 8000, 151) &&
              !createWithoutCollision(false, 60000, -1) && createWithoutCollision(true, 8000, -1),
          "after 8 s a car within 150 m is created without the collision check; the own car always was");
    check(modelWait(false, 19999) == ModelWait::wait && modelWait(false, 20000) == ModelWait::retryLater && modelWait(true, 20000) == ModelWait::fail,
          "another player's model is asked for again; the own car fails (the F8 menu brings another)");
    // 0.2.43 fix 3: the driver's car damaged and smoking, fine on the friend's screen. Condition slots are state: set when
    // they read otherwise (the game's own natives), never fitted or counted for the paint, and a repair comes first.
    {
        LookApplier c;
        vlook::Look damaged{};
        vlook::add(damaged, 0xA, 1);
        vlook::add(damaged, vlook::bodySlot, vlook::health(420));
        vlook::add(damaged, vlook::engineSlot, vlook::health(250));  // below 400: the game smokes it
        vlook::add(damaged, vlook::windowsSlot, vlook::flags(0b11));
        game.slots[0xA] = 1;
        game.slots[vlook::bodySlot] = vlook::health(1000);
        game.slots.erase(vlook::engineSlot);  // unknown to the game: still set
        game.states.clear();
        game.began = 0;
        const auto r = c.tick(7, damaged, 0, game);
        check(game.began == 1 && r.asked == 1 && r.fitted == 0 && game.states.size() == 3 && game.slots[vlook::engineSlot] == vlook::health(250),
              "the viewer's copy gets the driver's damage (body, engine, windows); a repair check first; the paint is held");
        check(c.tick(7, damaged, 400, game).event == E::held, "held on the paint alone (damage is state)");
        game.slots[vlook::bodySlot] = vlook::health(800);  // this copy was knocked about by local traffic
        game.states.clear();
        c.tick(7, damaged, 5400, game);
        check(game.states.size() == 1 && game.slots[vlook::bodySlot] == vlook::health(420), "every 5 s the copy is put back to the driver's");
        LookApplier own;
        game.states.clear();
        own.tick(1, damaged, 0, game, false, true);
        check(game.states.empty(), "the driver's own car: its damage is its own, never written");
        // The repair rule (SET_VEHICLE_FIXED before the condition). Audit 2: a repair is the driver's car getting better.
        CarCondition fresh{1000, 0, 0, 0}, dented{600, 0, 0, 0}, glass{1000, 0, 0b100, 0}, dentedGlass{600, 0, 0b100, 0};
        check(needsRepair(fresh, dented, &dented) && !needsRepair(dented, fresh, &fresh) && !needsRepair(dented, dentedGlass, &dented),
              "repaired on the driver's screen: mended here; more damage never needs a repair");
        check(!needsRepair(fresh, dented, &fresh) && !needsRepair(fresh, dented, nullptr),
              "this copy shot up here while the driver's stays whole: never wiped (and nothing known before: no repair)");
        check(needsRepair(fresh, glass, &dentedGlass) && !needsRepair(CarCondition{980, 0, 0, 0}, glass, &dented),
              "a broken window is mended only with a whole car");
        check(needsRepair(fresh, CarCondition{1000, 0b1, 0, 0}, &dented) && needsRepair(fresh, CarCondition{1000, 0, 0, 0b10}, &dented) &&
                  !needsRepair(fresh, CarCondition{1000, 0, 0, 0b1u << 12}, &dented),
              "a burst tyre or a door off: mended; the trunk open is no damage");
        check(!needsRepair(CarCondition{1000, 0b1, 0b1, 0b1}, CarCondition{1000, 0b1, 0b1, 0b1}, &dented), "the same damage: nothing");
        // 0.2.43 fix 6 (in-game test 12:54): the driver's windows went 0x31 -> 0x71 in the crash (body 810 -> 750); window 6 is
        // the windscreen, which never rolls: rolling it down left the copy at 0x31.
        {
            using W = WindowStep;
            const CarCondition seated{1000, 0, 0x31, 0}, beforeCrash{810, 0, 0x31, 0}, crashed{750, 0, 0x71, 0};
            const auto mask = smashMask(windscreens, crashed, &beforeCrash);
            check(windowStep(6, true, false, (mask >> 6) & 1) == W::smash && (mask & 0x31u) == 0,
                  "the crash's windscreen is smashed; the windows already open before stay rolled down");
            const auto side = smashMask(windscreens, CarCondition{700, 0, 0x72, 0}, &crashed);
            check(windowStep(1, true, false, (side >> 1) & 1) == W::smash, "a side window gone in a crash: smashed");
            const CarCondition closed{1000, 0, 0x30, 0};
            const auto entry = smashMask(windscreens, seated, &closed);
            check(windowStep(0, true, false, entry & 1) == W::rollDown, "the driver's own window as he sits in (no damage): rolled down");
            check(windowStep(0, false, true, false) == W::rollUp && windowStep(6, false, true, true) == W::none &&
                      windowStep(6, true, true, true) == W::none,
                  "a window intact again is rolled up; broken glass is mended only by a repair; the same state: nothing");
            const auto again = smashMask(mask, crashed, &crashed);
            check((again >> 6) & 1, "the next check of the same report still smashes the windscreen (a smash that did not take)");
            check(smashMask(again, seated, &crashed) == 0, "a repaired car: nothing left to smash");
            const auto late = smashMask(windscreens, CarCondition{600, 0, 0x05, 0}, nullptr);
            check(late == 0x05 && smashMask(windscreens, CarCondition{1000, 0, 0x05, 0}, nullptr) == 0,
                  "a late joiner: a damaged car's broken windows are smashed, a whole car's rolled");
            check(CopyCondition{}.smash == windscreens, "a copy's windscreens are smashed from the start");
        }
        // Audit 2: the 5 s check puts the condition back only while another player drives (enforce).
        LookApplier parked;
        game.slots[vlook::bodySlot] = vlook::health(1000);  // another copy of the car, still whole
        game.states.clear();
        parked.tick(9, damaged, 0, game, true, false, false);  // a new revision: always put on
        check(!game.states.empty() && game.slots[vlook::bodySlot] == vlook::health(420), "a parked car's new revision: its condition goes on");
        parked.tick(9, damaged, 400, game, true, false, false);
        game.slots[vlook::bodySlot] = vlook::health(100);  // shot up on this screen
        game.states.clear();
        game.began = 0;
        parked.tick(9, damaged, 5400, game, true, false, false);
        check(game.states.empty() && game.began == 0 && game.slots[vlook::bodySlot] == vlook::health(100),
              "nobody drives it: damage done here stays (no reset, no repair)");
    }
    // 0.2.43 fix 3: the same station but another song. The passenger's game plays the driver's track at the driver's point.
    {
        PassengerStation cabinStation;
        check(cabinStation.retune(0xAA, 0xBB, 100) && !cabinStation.retune(0xAA, 0xBB, 200) &&
              cabinStation.retune(vlook::radioOff, 0xAA, 201) && cabinStation.retune(0xCC, vlook::radioOff, 202) &&
              !cabinStation.retune(0xCC, 0xCC, 1202) && cabinStation.retune(0xCC, 0xAA, 2202),
              "passenger follows station and power, rate-limits repeats and repairs drift");
        check(radioStep(0xAA, 30, 200, 0xBB, 31) == RadioStep::force, "another track: the driver's is forced");
        check(radioStep(0xAA, 5, 200, 0xBB, 181, 180) == RadioStep::none && radioStep(0xAA, 5, 200, 0xBB, 700) == RadioStep::none,
              "audit 2: the driver's track has ended (its length known, or over 10 min): never forced again");
        check(radioStep(0xBB, 10, 200, 0xBB, 31) == RadioStep::skip && radioStep(0xBB, 50, 200, 0xBB, 31) == RadioStep::skip,
              "the same track elsewhere: skipped to the driver's point");
        check(radioStep(0xBB, 30.5f, 200, 0xBB, 31) == RadioStep::none, "within 2 s: the same moment");
        check(radioStep(0xBB, 10, 200, 0xBB, 199.5f) == RadioStep::none, "the driver's track ends: the next one is waited for");
        check(radioStep(0xBB, 10, 200, 0, 31) == RadioStep::none && radioStep(0xBB, 10, 200, 0xBB, -3) == RadioStep::none &&
                  radioStep(0xBB, 10, 200, 0xBB, 5000) == RadioStep::none,
              "no track, or a start that makes no sense: left alone");
        check(radioStep(0xBB, std::numeric_limits<float>::quiet_NaN(), 0, 0xBB, 31) == RadioStep::skip, "an unreadable position: skipped");
        check(std::abs(radioPosition(1000, 31000) - 30.f) < .001f && std::abs(radioPosition(0xFFFFF000u, std::uint64_t(1) << 32) - 4.096f) < .001f,
              "seconds since the start, across the 32-bit wrap");
    }
    // 0.2.43 fix 4 (live test 2026-12-18): the passenger's game forced the driver's track 48 times 0.7 s apart and the station
    // never played it. A track is forced at most 3 times with a longer wait each time, then given up; two tracks given up
    // with no force ever taking turn forcing off for the game; a force that takes late is still seen.
    {
        using N = RadioFollow::Note;
        check(std::abs(radioQueueAdvance(2, 0xAE594350, 0xAE594350, 0x3B4FEECF, 111.3f, 203.1f)-91.85f)<.01f,
              "passenger moves across one boundary after the native queue stalled");
        check(!radioQueueAdvance(1,1,1,2,5,10) && !radioQueueAdvance(3,1,1,2,5,10) &&
              !radioQueueAdvance(2,1,3,2,5,10) && !radioQueueAdvance(2,1,1,1,5,10) &&
              !radioQueueAdvance(2,1,1,2,NAN,10) && !radioQueueAdvance(2,1,1,2,5,9999),
              "no repeated, stale, matched or unbounded radio advances");
        RadioFollow::Game shared;
        RadioFollow f;
        auto p = f.next(0x82E0C959, 113.7f, 0, 0xF73D19E9, 5.7f, 0, shared);
        check(p.step == RadioStep::force && p.note == N::forced && p.waitMs == 1000 && p.tries == 1, "the first force is logged, checked 1 s later");
        p = f.next(0x82E0C959, 114.7f, 0, 0xF73D19E9, 6.7f, 0, shared);
        check(p.step == RadioStep::force && p.note == N::none && p.waitMs == 3000, "a second force, silent, 3 s later");
        p = f.next(0x82E0C959, 117.7f, 0, 0xF73D19E9, 9.7f, 0, shared);
        check(p.step == RadioStep::force && p.waitMs == 6000 && p.tries == 3, "a third, 6 s later");
        p = f.next(0x82E0C959, 123.7f, 0, 0xF73D19E9, 15.7f, 0, shared);
        check(p.step == RadioStep::none && p.note == N::gaveUp && p.tries == 3 && !shared.off, "then given up on that track, once");
        unsigned forces = 0;
        for (int i = 0; i < 50; ++i) forces += f.next(0x82E0C959, 125.f + i, 0, 0xF73D19E9, 17.f + i, 0, shared).step != RadioStep::none;
        check(forces == 0, "never forced again while the driver plays that track");
        p = f.next(0x82E0C959, 180.f, 0, 0xBE396DCC, 1.f, 0, shared);
        check(p.step == RadioStep::force && p.note == N::forced, "the driver's next track is tried afresh");
        f.next(0x82E0C959, 181.f, 0, 0xBE396DCC, 2.f, 0, shared);
        f.next(0x82E0C959, 184.f, 0, 0xBE396DCC, 5.f, 0, shared);
        p = f.next(0x82E0C959, 190.f, 0, 0xBE396DCC, 11.f, 0, shared);
        check(p.note == N::off && shared.off, "a second track given up with no force ever taking: forcing is off for this game");
        RadioFollow g;
        check(g.next(0x82E0C959, 10.f, 0, 0x11111111, 3.f, 0, shared).step == RadioStep::none, "off: another car's track is not forced either");
        RadioFollow::Game works;
        RadioFollow h;
        h.next(0xAA, 10, 200, 0xBB, 31, 0, works);
        p = h.next(0xBB, 0.5f, 200, 0xBB, 32, 0, works);
        check(p.step == RadioStep::skip && p.note == N::took && p.tries == 1 && works.worked, "the force took: logged, then skipped to the driver's point");
        check(h.next(0xBB, 33.f, 200, 0xBB, 34, 0, works).step == RadioStep::none, "in step: nothing more");
        RadioFollow late;
        for (int i = 0; i < 4; ++i) late.next(0xAA, 10.f + i, 200, 0xCC, 31.f + i, 0, works);
        check(late.gaveUp && !works.off, "a game where a force once took never turns forcing off");
        p = late.next(0xCC, 1.f, 200, 0xCC, 40.f, 0, works);
        check(p.note == N::took && p.step == RadioStep::skip, "a force that took when the playing track ended is seen, and the skip follows");
        RadioFollow skips;
        unsigned skipped = 0;
        for (int i = 0; i < 10; ++i) skipped += skips.next(0xDD, 10.f, 200, 0xDD, 60.f, 0, works).step == RadioStep::skip;
        check(skipped == 3 && skips.gaveUp, "a skip that never takes: 3 tries, then given up");
    }
    // 0.2.43 fix 4 (live test 2026-12-18): every health read 0 (the item 0x80000FA0 on every car, a fresh one too): the getters'
    // cells are no float on this build. A cell's number whatever its form, and setters found by readback.
    {
        auto cell = [](auto v) {
            std::uint64_t raw = 0;
            std::memcpy(&raw, &v, sizeof v);
            return raw;
        };
        auto about = [](std::optional<float> v, float want) { return v && std::abs(*v - want) < .01f; };
        check(about(cellNumber(cell(1000.f), -4000, 100000), 1000) && about(cellNumber(cell(-250.5f), -4000, 100000), -250.5f),
              "a float cell: as it is");
        check(about(cellNumber(cell(std::int32_t(1000)), -4000, 100000), 1000) && about(cellNumber(cell(std::int32_t(-120)), -4000, 100000), -120) &&
                  about(cellNumber(std::uint64_t(std::int64_t(-120)), -4000, 100000), -120),
              "an integer cell (what read as 0 as a float): its integer, negative ones too");
        check(about(cellNumber(cell(1000.0), -4000, 100000), 1000) && about(cellNumber(cell(-3999.0), -4000, 100000), -3999), "a double cell");
        check(!cellNumber(0, -4000, 100000) && about(cellNumber(0, 0, 15, 0.f), 0), "an all-zero cell: unknown for a health, 0 for dirt");
        {  // fix 5: the in-game read of a fresh car, raw 0x3F800000 (1.0): a fraction of full health
            HealthScale hs;
            const auto fresh = cellNumber(0x3F800000ull, -4000, 100000);
            check(fresh && std::abs(hs.toUnits(*fresh) - 1000.f) < .01f && vlook::health(hs.toUnits(*fresh)) != vlook::health(hs.toUnits(.6f)),
                  "a fraction health: 1.0 is a whole car (1000), 0.6 a dented one, and they differ on the wire");
            check(std::abs(hs.toCell(600.f) - .6f) < 1e-4f && std::abs(hs.toUnits(-.5f) + 500.f) < .01f, "the setter gets the fraction back");
            HealthScale units;
            check(std::abs(units.toUnits(1000.f) - 1000.f) < .01f && units.units && std::abs(units.toUnits(.5f) - .5f) < 1e-4f &&
                      std::abs(units.toCell(600.f) - 600.f) < .01f,
                  "a build in game units stays in them once a number beyond 1 is seen");
        }
        check(!cellNumber(cell(5000000.f), -4000, 100000) && !cellNumber(cell(std::numeric_limits<float>::quiet_NaN()), -4000, 100000) &&
                  !cellNumber(cell(std::int32_t(-5000)), -4000, 100000),
              "out of range or not a number: unknown");
        check(about(cellNumber(cell(std::int32_t(7)), 0, 15, 0.f), 7) && about(cellNumber(cell(3.6f), 0, 15, 0.f), 3.6f), "dirt in either form");
        check(vlook::health(0.f) == 0x80000FA0u && unreadHealth(vlook::engineSlot, 0x80000FA0u) && unreadHealth(vlook::bodySlot, 0x80000FA0u) &&
                  !unreadHealth(vlook::engineSlot, vlook::health(10.f)) && !unreadHealth(vlook::dirtSlot, 0x80000FA0u),
              "the item every older driver reported (health 0) is never put on a viewer's copy");
        {
            struct OldDriver {
                std::vector<std::uint32_t> set;
                std::int64_t read(std::uint32_t slot) { return slot == vlook::dirtSlot ? vlook::flags(0) : vlook::health(1000); }
                void remove(std::uint32_t) {}
                void fit(std::uint32_t) {}
                void setState(std::uint32_t slot, std::uint32_t) { set.push_back(slot); }
                void beginStates(const vlook::Look &) {}
            } copy;
            vlook::Look old{};
            vlook::add(old, vlook::bodySlot, vlook::health(0.f));
            vlook::add(old, vlook::engineSlot, vlook::health(0.f));
            vlook::add(old, vlook::dirtSlot, vlook::flags(3));
            LookApplier::fitAll(copy, old);
            check(copy.set == std::vector<std::uint32_t>{vlook::dirtSlot}, "an older driver's look: its dirt goes on, its zero healths do not");
        }
        // 0.2.43 fix 6 (in-game test 12:54, the passenger's game): the setters take a float fraction; one is read back on a
        // later frame, and only the driver's value is ever pushed.
        {
            HealthScale hs;
            check(std::abs(hs.toCell(750.f) - .75f) < 1e-4f && hs.toCell(1000.f) == 1.f && hs.toCell(-500.f) == 0.f && hs.toCell(1200.f) == 1.f,
                  "the health setter gets a fraction in [0, 1] (above 1 the car would carry negative damage)");
            check(std::abs(hs.toUnits(1.2f) - 1200.f) < .01f && !hs.units && std::abs(hs.toUnits(.81f) - 810.f) < .01f,
                  "an armoured car's body a little above 1 is still a fraction, and the next car's 0.81 is 810, not a wreck");
            HealthScale units;
            check(std::abs(units.toUnits(870.f) - 870.f) < .01f && units.units && units.toCell(640.f) == 640.f, "a build in game units");
            // The live log: body 0x3F4F7607 and engine 0x3F5E58E6 read 810 and 870; the setter pushes them back as 0.81, 0.87.
            const auto body = cellNumber(0x3F4F7607ull, -4000, 100000), engine = cellNumber(0x3F5E58E6ull, -4000, 100000);
            HealthScale live;
            check(body && engine && vlook::health(live.toUnits(*body)) == vlook::health(810.f) &&
                      vlook::health(live.toUnits(*engine)) == vlook::health(870.f) &&
                      std::abs(live.toCell(vlook::healthOf(vlook::health(810.f))) - .81f) < 1e-4f,
                  "the driver's 810 goes back on the copy as the float 0.81");
        }
        {
            check(std::abs(dirtLevel(.344f) - 5.16f) < .01f && dirtLevel(7.f) == 7.f && std::abs(dirtCell(5.f) - 1.f / 3.f) < 1e-4f &&
                      dirtCell(15.f) == 1.f && dirtCell(-1.f) == 0.f,
                  "dirt: the driver's 0.34 is level 5 on the wire (not 0, which washed every copy), and goes back as a fraction");
        }
        {
            SetterCheck c;
            check(c.push(750, 1000.f, 100) && !c.due(599) && c.due(600), "a push is read back 500 ms later, on another frame");
            const auto took = c.settle(750.f, 15.f);
            check(took.outcome == SetterCheck::Outcome::took && took.log && c.took && !c.pending, "it read as pushed: took, logged");
            check(!c.push(640, 750.f, 700) && c.settle(640.f, 15.f).outcome == SetterCheck::Outcome::took && !c.settle(640.f, 15.f).log,
                  "after the first take: pushes go on, nothing more is logged");
            SetterCheck moved;
            moved.push(750, 1000.f, 0);
            check(moved.settle(780.f, 15.f).outcome == SetterCheck::Outcome::took, "moved from the read before towards the push: took");
            SetterCheck overshoot;
            overshoot.push(580, 1000.f, 0);
            check(overshoot.settle(0.f,15.f).outcome==SetterCheck::Outcome::missed,"a destroyed engine did not confirm 580 health");
            SetterCheck floor;
            floor.push(150, 1000.f, 0);
            check(floor.settle(200.f, 15.f).outcome == SetterCheck::Outcome::took, "the body getter's 0.2 floor under a lower push: took");
            SetterCheck never;
            unsigned logged = 0;
            for (int i = 0; i < 6; ++i) {
                logged += never.push(750, 1000.f, std::uint64_t(i) * 1000);
                const auto s = never.settle(1000.f, 15.f);
                logged += s.log;
                check(s.outcome == SetterCheck::Outcome::missed, "a setter that never takes: missed");
            }
            check(logged == 6 && never.misses == 6 && !never.took && never.pushes == 6,
                  "never given up (fix 4's form=none stopped every set for the session): 3 pushes and their misses logged");
            SetterCheck replaced;
            replaced.push(750, 1000.f, 0);
            replaced.push(640, 1000.f, 200);
            check(!replaced.due(600) && replaced.due(700) && replaced.settle(640.f, 15.f).outcome == SetterCheck::Outcome::took,
                  "a newer push replaces the pending one");
            SetterCheck unread;
            unread.push(750, std::nullopt, 0);
            check(unread.settle(std::nullopt, 15.f).outcome == SetterCheck::Outcome::missed, "no read: not taken");
        }
    }
    vehicleLookPreset();
}
#ifdef SIXM_TEST_LARP_CHANNEL
// The client's part (LiveVehicles, vehicle_look_records.hpp): vehicle.look and look_rev in, VehicleLook1 to the game,
// the game's reads (VehicleLookReport1) out as "vehicle-look" commands only when they are a first look or a driver's change.
void vehicleLookClient() {
    using namespace larp;
    static_assert(sizeof(DesiredCar) * maxTrialCars < 10000, "the intent stays small at 32 cars");
    static_assert(std::is_trivially_copyable_v<VehicleIntent> && std::is_trivially_copyable_v<VehicleFeedback>);
    check(maxTrialCars == 32 && std::wstring_view(VehicleIntent::channelName) == L"OwnedVehicleIntent3" &&
              std::wstring_view(VehicleFeedback::channelName) == L"OwnedVehicleReadback2",
          "32 cars on new channel names (a game of another release sees no cars rather than a wrong layout)");
    const auto pid = GetCurrentProcessId();
    LiveVehicles live;
    live.start(pid);
    RecordChannel<VehicleIntent> requests;
    RecordChannel<VehicleLooks> looksIn;
    RecordChannel<VehicleLookReadback> readsOut;
    check(requests.open(pid, false) && looksIn.open(pid, false) && readsOut.open(pid, false), "look mailboxes bound");
    // An older server: no look_rev, no reports even when the game reads a look.
    live.notice(R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"9","seat_entities":["11",false]}})", 11);
    auto h = live.create(2, 3, {27, trialCar, 9}, {1, 2, 3, 0});
    live.publish(123, 4);
    VehicleIntent wanted{};
    check(requests.transfer(wanted, false) && wanted.count == 1, "the car is in the intent");
    const auto key = wanted.cars[0].key;
    auto read = [&](std::string_view text, Id applied, bool driving) {
        VehicleLookReadback rb{123, GetTickCount64(), 4, 1};
        rb.cars[0] = {key, GetTickCount64(), applied, 0, driving ? 1u : 0u, *vlook::parse(text)};
        readsOut.transfer(rb, true);
    };
    read("FDB508CB:5", 0, true);
    check(live.lookReport(123, 4, 1000).empty(), "without the capability nothing is reported");
    live.enableLooks(true);
    check(live.lookReport(123, 4, 1000).empty(), "nor while the server has not said whether the car has a look");
    live.notice(R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"9","seat_entities":["11",false],"look_rev":"0"}})", 11);
    check(live.lookReport(123, 4, 1000) == "vehicle-look 27 9 FDB508CB:00000005", "no look on the server: this game's read is the first");
    check(live.lookReport(123, 4, 2000).empty(), "once");
    check(live.lookReport(123, 4, 6000) == "vehicle-look 27 9 FDB508CB:00000005", "again after 5 s while the server still has none");
    live.publishLooks(123, 4);
    VehicleLooks given{};
    check(looksIn.transfer(given, false) && given.count == 0, "no server look yet: none for the game");
    // The server's look arrives (another game's colours won).
    live.notice(R"({"t":"event","script":false,"name":"vehicle.look","data":{"vehicle_id":"car1","generation":"9","rev":"3","look":"FDB508CB:7"}})", 11);
    live.notice(R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"9","seat_entities":["11",false],"look_rev":"3"}})", 11);
    live.publishLooks(123, 4);
    check(looksIn.transfer(given, false) && given.count == 1 && given.cars[0].key == key && given.cars[0].rev == 3 &&
              given.cars[0].look == *vlook::parse("FDB508CB:7"),
          "the server's look goes to the game for its copy");
    given.serial = 0;
    looksIn.transfer(given, true);
    live.publishLooks(123, 4);
    check(looksIn.transfer(given, false) && given.serial == 0, "written only when something changed");
    read("FDB508CB:5", 0, true);
    check(live.lookReport(123, 4, 20000).empty(), "the game still shows its own pick: never reported over the server's look");
    read("FDB508CB:7", 3, true);
    check(live.lookReport(123, 4, 20000).empty(), "the server's look is on: nothing to report");
    read("FDB508CB:A", 3, false);
    check(live.lookReport(123, 4, 20000).empty(), "a passenger's or viewer's read never changes a car");
    read("FDB508CB:A", 3, true);
    check(live.lookReport(123, 4, 20000) == "vehicle-look 27 9 FDB508CB:0000000A", "the driver repainted: the change is reported");
    read("FDB508CB:B", 3, true);
    check(live.lookReport(123, 4, 22000).empty() && live.lookReport(123, 4, 22500) == "vehicle-look 27 9 FDB508CB:0000000B",
          "at most one change every 2.5 s (over the server's 2 s limit, jitter included)");
    // Untrusted notices: a malformed look or an older revision is ignored; a new spawn drops the look.
    live.notice(R"({"t":"event","script":false,"name":"vehicle.look","data":{"vehicle_id":"car1","generation":"9","rev":"4","look":"zz"}})", 11);
    live.notice(R"({"t":"event","script":false,"name":"vehicle.look","data":{"vehicle_id":"car1","generation":"9","rev":"2","look":"FDB508CB:1"}})", 11);
    live.publishLooks(123, 4);
    check(looksIn.transfer(given, false) && given.count == 1 && given.cars[0].rev == 3, "a bad or older look changes nothing");
    live.notice(R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"10","seat_entities":["11",false],"look_rev":"0"}})", 11);
    live.publishLooks(123, 4);
    check(looksIn.transfer(given, false) && given.count == 0, "a new spawn of the car: the old look is gone");
    // 0.2.43 fix 3: the condition and the radio track. The server sends them as "state"; the track's start is server time
    // on the wire and this game's GetTickCount64 in the mailboxes.
    live.setServerClock(std::int64_t(500000));  // the server's clock is GetTickCount64 + 500 s
    live.notice(R"({"t":"event","script":false,"name":"vehicle.look","data":{"vehicle_id":"car1","generation":"10","rev":"8","look":"FDB508CB:7,5AD10001:1234","state":"5AD10010:80000FA0,5AD10020:BEEF,5AD10021:0007A120"}})", 11);
    live.notice(R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"10","seat_entities":["11",false],"look_rev":"8"}})", 11);
    live.retire(h);
    h = live.create(2, 3, {27, trialCar, 10}, {1, 2, 3, 0});
    live.publish(123, 4);
    check(requests.transfer(wanted, false) && wanted.count == 1, "the new spawn is in the intent");
    const auto key10 = wanted.cars[0].key;
    live.publishLooks(123, 4);
    check(looksIn.transfer(given, false) && given.count == 1 && given.cars[0].look.itemIn(vlook::bodySlot) == 0x80000FA0u &&
              given.cars[0].look.itemIn(vlook::radioTrackSlot) == 0xBEEF && given.cars[0].look.itemIn(vlook::radioStartSlot) == 1u,
          "look and state merged for the game; the track's start (server ms 500000) moved to this game's clock: 0, sent as 1");
    auto readCar = [&](const vlook::Look &look, Id applied) {
        VehicleLookReadback rb{123, GetTickCount64(), 4, 1};
        rb.cars[0] = {key10, GetTickCount64(), applied, 0, 1u, look};
        readsOut.transfer(rb, true);
    };
    vlook::Look same = *vlook::parse("FDB508CB:7,5AD10001:1234,5AD10010:80000FA0,5AD10020:BEEF,5AD10021:00000200");  // 512 ms local
    readCar(same, 8);
    check(live.lookReport(123, 4, 40000).empty(), "the driver's read: the same car (the track's start 0.5 s off once converted)");
    vlook::Look smoking = same;
    vlook::put(smoking, vlook::engineSlot, vlook::health(250));
    readCar(smoking, 8);
    const auto sent = live.lookReport(123, 4, 41000);
    check(sent.find("5AD10014:") != std::string::npos && sent.find("5AD10021:0007A320") != std::string::npos,
          "the driver's engine smokes: reported, with the track's start in server time (512 + 500000 ms)");
    live.setServerClock(std::nullopt);
    readCar(smoking, 8);
    vlook::Look other = smoking;
    vlook::put(other, vlook::bodySlot, vlook::health(300));
    readCar(other, 8);
    const auto noClock = live.lookReport(123, 4, 60000);
    check(!noClock.empty() && noClock.find("5AD10020") == std::string::npos && noClock.find("5AD10021") == std::string::npos,
          "no server clock yet: the track and its start stay out, the damage still goes");
    live.notice(R"({"t":"event","script":false,"name":"vehicle.look","data":{"vehicle_id":"car1","generation":"10","rev":"9","look":"FDB508CB:7","state":"zz"}})", 11);
    live.notice(R"({"t":"event","script":false,"name":"vehicle.state","data":{"vehicle_id":"car1","entity":"27","generation":"10","seat_entities":["11",false],"look_rev":"9"}})", 11);
    live.publishLooks(123, 4);
    check(looksIn.transfer(given, false) && given.count == 1 && given.cars[0].rev == 9 && given.cars[0].look == *vlook::parse("FDB508CB:7"),
          "a malformed state is dropped, the paint still goes on");
    live.retire(h);
    live.clear();
}
#endif
int main(int argc, char **argv) try {
    if (argc != 2)
        return 2;
    const std::map<std::string, void (*)()> suites = {
        {"codec", codec},       {"authority", authority}, {"shared-world", sharedWorld},
        {"scope", scope},       {"interpolation", interpolation}, {"render-clock", renderClock}, {"spectate-focus", spectateFocus},
        {"recovery", recovery}, {"adapter", adapterTest}, {"replication-rate", replicationRate}, {"batched-flush", batchedFlush},
        {"avatar-relocation", avatarRelocation}, {"early-hello", earlyHello}, {"visibility-watch", visibilityWatch}, {"link-deadline", linkDeadline}, {"resume-plan", resumePlanTest},
        {"self-sync", selfSync}, {"fast-motion", fastMotion}, {"replica-stats", replicaStats},
        {"vehicle-look", vehicleLookCodec}, {"vehicle-look-server", vehicleLookServer}, {"vehicle-selection", vehicleSelection},
        {"vehicle-look-apply", vehicleLookApply},
#ifdef SIXM_TEST_LARP_CHANNEL
        {"larp-mailbox", observationMailbox},
        {"vehicle-exit-watch", vehicleExitWatch},
        {"vehicle-seat-claim", vehicleSeatClaim},
        {"vehicle-follow", vehicleFollow},
        {"vehicle-follow-air", vehicleFollowAir},
        {"native-frontend-contract", nativeFrontendContractTest},
        {"native-pause-page", nativePausePageTest},
        {"native-phone", nativePhoneTest},
        {"live-pause", livePauseTest},
        {"body-shape", bodyShapeTest},
        {"ped-personality", pedPersonalityTest},
        {"home-door", homeDoorTest},
        {"model-looks", modelLooksTest},
        {"car-parts", carPartsTest},
        {"session-status", sessionStatus},
        {"presentation", presentation},
        {"vehicle-look-client", vehicleLookClient},
#endif
        {"remote-lifecycle", remoteLifecycle}, {"remote-lease", remoteLease}, {"framing", framing},
        {"vehicle-codec", vehicleCodec}, {"host-compat", hostCompat}, {"vehicle-world", vehicleWorld}, {"vehicle-exit-scope", vehicleExitKeepsScope}, {"vehicle-replicas", vehicleReplicas},
        {"vehicle-resync", vehicleResync}, {"vehicle-speed-sync", vehicleSpeedSync}, {"server-notices", serverNotices},
        {"session-latency", sessionLatency}, {"discord-presence", discordPresence}, {"open-places", openPlaces},
        {"voice-codec", voiceCodecTest}, {"voice-relay", voiceRelayTest}, {"voice-channels", voiceChannelsTest}, {"voice-settings", voiceSettingsTest}, {"voice-ps-mic", voicePsMicTest},
#ifdef SIXM_WITH_VOICE
        {"voice-engine", voiceEngineTest},
#endif
    };
    suites.at(argv[1])();
    std::cout << "passed " << argv[1] << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
