// The client's check of a far placement, as it ships: LiveAdapter and sixm-larp.dll, in one process with a stand-in for the
// game that writes the module's mailboxes (named by this process's id, so no running game is touched) and steps a placement
// in the module's own order (FarSteps). Real time: each scene takes a second or a few.
#include "adapters/larp/live_adapter.hpp"
#include "adapters/larp/place_readback.hpp"
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>

using namespace sixm;
using namespace sixm::larp;

namespace {
int failures = 0;
void check(bool ok, const std::string &what) {
    if (!ok) ++failures, std::cerr << "FAIL " << what << "\n";
}
constexpr Id frameId = 17, epochId = 5, sessionId = 7, selectionId = 3;
constexpr Pose placeAt{1960, 1569, 55, 4};  // x, y, heading, z

/// The game: a player who starts in the story, kilometres away, and the module's side of a placement.
struct Game {
    double x{-2352}, y{-5522}, z{12}, heading{-120};  // the game's frame: here the same as the server's
    double run{}, turnRate{};  ///< metres and degrees a second from the first setter on
    double walks{};            ///< the same all along, whatever the setters do
    unsigned ignored{};        ///< this many setters return and change nothing
    bool oldModule{};          ///< 0.2.46 and older: "done" when the setter returned
    double wrongBy{};          ///< a setter that gets the heading wrong

    unsigned requests{}, setters{};
    RecordChannel<ObservationRecord> seen;
    RecordChannel<GameplayObservation> gameplay;
    RecordChannel<SpawnPlacement> inbox;
    RecordChannel<SpawnReceipt> receipts;
    ObservationRecord record{};
    SpawnReceipt last{};
    SpawnPlacement request{};
    FarSteps steps;
    bool active{};
    Id movedAt{}, captureAt{};

    bool open(DWORD pid) {
        record.pid = pid, record.interval = 1, record.character = 4242, record.epoch = 99;
        return seen.open(pid, false) && gameplay.open(pid, true) && inbox.open(pid, false) && receipts.open(pid, false);
    }
    // FarSteps' game
    bool focus() { return true; }
    Collision ground() const { return Collision::ready; }
    bool hold() { return true; }
    void release() {}
    bool place() {
        ++setters;
        if (setters > ignored) x = request.target.x, y = request.target.y, z = request.target.z;
        return true;
    }
    bool turn() {
        if (setters > ignored) heading = std::remainder(-double(request.target.radians) * 180 / std::numbers::pi + wrongBy, 360.);
        return true;
    }
    void tried() {}
    void missed() {}

    void tick(Id now) {
        const double dt = movedAt ? double(now - movedAt) / 1000 : 0;
        movedAt = now;
        x += walks * dt;
        if (setters > ignored) x += run * dt, heading = std::remainder(heading + turnRate * dt, 360.);
        if (now < captureAt) return;
        captureAt = now + 50;
        record.captureMs = now, ++record.sequence;
        record.x = x, record.y = y, record.z = z, record.heading = heading;
        seen.transfer(record, true);
        GameplayObservation g{};
        g.version = 1, g.pid = record.pid, g.interval = 1, g.epoch = record.epoch, g.stamp = now;
        g.known = 1u << GameplayObservation::health, g.playerModel = 1;
        gameplay.transfer(g, true);
        step(now);
    }
    /// SharedSpawn::update.
    void step(Id now) {
        SpawnPlacement next{};
        if (!inbox.transfer(next, false)) return;
        if (active) {
            if (!next.armed(record.pid)) active = false;
        } else if (next.current(record, now) && next.armed(record.pid) && !last.matches(next)) {
            ++requests;
            request = next, steps = {}, active = true;
            last = {next.session, next.selection, next.epoch, record.sequence, next.interval, next.character, false, true, oldModule ? 0xCCCCCCCCu : 0u, next.timestamp};
            if (!next.farPlacement || oldModule) {
                place(), turn();
                last.pending = active = false, last.submitted = true;
            }
        }
        if (active) {
            const auto out = steps.step(*this, now, record.sequence, {x - request.target.x, y - request.target.y, z - request.target.z});
            if (out == FarSteps::Out::done) active = last.pending = false, last.submitted = true, last.seenThere = SpawnReceipt::seenMark;
            last.sequence = record.sequence;
        }
        receipts.transfer(last, true);
    }
};

struct Result {
    std::string report;
    Id tookMs{};
    Pose told{};
    bool admitted{};  ///< the server's rule for that report (gameplay.cpp, runtime-ready)
};
/// A join: `clientMs` between two looks of the client, given up after `limitMs`.
Result join(const std::string &pin, const std::string &config, Game &game, bool any, Id clientMs, Id limitMs) {
    const DWORD pid = GetCurrentProcessId();
    LiveAdapter client(pid, pin, true, config, 0, false, PeerModelPolicy::allowFallback, true);
    client.start();
    check(game.open(pid), "the stand-in game opens the client's mailboxes");
    client.checkFrame(frameId, epochId);
    client.onWorldSettings(R"({"t":"event","name":"world.state","script":false,"data":{"revision":2,"clock":{"hour":12,"minute":0,"second":0,"time_scale":1,"frozen":false},"density":{"traffic":0.5}}})");
    client.onOwnAppearance(R"({"t":"event","name":"player.appearance","script":false,"data":{"catalogue":")" + std::string(modelCatalogue) + R"(","model_activation":)" +
                           std::to_string(selectionId) + "}}");
    std::ostringstream offer;
    offer << R"({"t":"event","name":"session.spawn_target","script":false,"data":{"selection":")" << selectionId << R"(","frame":")" << frameId << R"(","epoch":")" << epochId
          << R"(","x":)" << placeAt.x << ",\"y\":" << placeAt.y << ",\"z\":" << placeAt.z << ",\"heading\":" << placeAt.heading
          << (any ? R"(,"placement":"any"}})" : "}}");
    client.onSpawnOffer(offer.str(), sessionId, frameId, epochId);
    const Id from = GetTickCount64();
    Result out;
    for (Id look = 0; GetTickCount64() - from < limitMs; Sleep(5)) {
        const Id now = GetTickCount64();
        game.tick(now);
        if (now < look) continue;
        look = now + clientMs;
        client.input(now);
        out.report = client.sourceModelCommand(true);
        if (out.report.empty()) continue;
        out.tookMs = now - from;
        std::istringstream words(out.report);
        std::string name, activation, model, frame, epoch;
        words >> name >> activation >> model >> frame >> epoch >> out.told.x >> out.told.y >> out.told.z >> out.told.heading;
        out.admitted = name == "runtime-ready" && words && matchesOfferedSpawn(out.told, placeAt, any);
        break;
    }
    return out;
}
}  // namespace

int main(int argc, char **argv) try {
    if (argc < 2) return 2;
    msix::rt::Sha256 digest{};
    const HANDLE file = CreateFileW(std::filesystem::path(argv[1]).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE || !msix::rt::detail::sha256_of(file, digest)) throw std::runtime_error("cannot read the extension");
    CloseHandle(file);
    std::string pin;
    for (const auto b : digest) {
        char hex[3];
        std::snprintf(hex, sizeof hex, "%02x", unsigned(b));
        pin += hex;
    }
    const auto path = std::filesystem::temp_directory_path() / ("sixm-placement-" + std::to_string(GetCurrentProcessId()) + ".txt");
    std::ofstream(path) << "SixM-C007-1 " << frameId << " 0 F00000000000000B 0 0 0 0 0 0 1 0";
    const auto config = path.string();
    const auto told = [](const Result &r, const Game &g) {
        return " (" + (r.report.empty() ? std::string("no report") : r.report + " after " + std::to_string(r.tookMs) + " ms") + ", " + std::to_string(g.requests) + " requests)";
    };
    {
        Game g;
        const auto r = join(pin, config, g, true, 10, 4000);
        check(r.admitted && r.tookMs < 1500 && g.requests == 1, "a player who stands still is let in" + told(r, g));
    }
    {   // The key held and the camera turned from the setter on: past the 0.5 m and the 5 degrees before "done" is said.
        Game g;
        g.run = 7, g.turnRate = 200;
        const auto r = join(pin, config, g, true, 10, 4000);
        check(r.admitted && r.tookMs < 1500 && g.requests == 1, "a player who runs and turns is let in, and not put back" + told(r, g));
    }
    {   // Only turning.
        Game g;
        g.turnRate = 90;
        const auto r = join(pin, config, g, true, 10, 4000);
        check(r.admitted && g.requests == 1, "a player who turns the camera is let in" + told(r, g));
    }
    {   // A client that looks once in 0.7 s reads the player further on.
        Game g;
        g.run = 7, g.turnRate = 200;
        const auto r = join(pin, config, g, true, 700, 6000);
        check(r.admitted && g.requests == 1, "...also on a slow computer" + told(r, g));
    }
    {   // An older module next to this client: its "done" for a setter that did not take is no placement; the second one is.
        Game g;
        g.oldModule = true, g.ignored = 1, g.run = 7, g.turnRate = 200;
        const auto r = join(pin, config, g, true, 10, 12000);
        check(r.admitted && g.requests == 2 && r.tookMs > 4000, "an older module's answer for a player still in the story is not taken" + told(r, g));
    }
    // The same with the player standing near the place all along, for longer than the allowance grows.
    for (const double away : {5., 30., 49.}) {
        for (const Id clientMs : {10, 700}) {
            Game g;
            g.x = placeAt.x - away, g.y = placeAt.y, g.z = placeAt.z, g.oldModule = true, g.ignored = ~0u;
            const auto r = join(pin, config, g, true, clientMs, 5000);
            check(r.report.empty() && g.requests == 1, "an older module's answer for a player who stands " + std::to_string(int(away)) + " m away is not taken" + told(r, g));
        }
    }
    {   // They walk towards the place on their own feet: still not put there, and not told to the server as there.
        Game g;
        g.x = placeAt.x - 30, g.y = placeAt.y, g.z = placeAt.z, g.oldModule = true, g.ignored = ~0u, g.walks = 7;
        const auto r = join(pin, config, g, true, 10, 3500);
        check(r.report.empty() && g.requests == 1, "an older module's answer for a player who walks up by themself is not taken" + told(r, g));
    }
    {   // An older module whose setter takes, from close by, and a player who runs on: taken as before.
        Game g;
        g.x = placeAt.x - 14, g.y = placeAt.y, g.z = placeAt.z, g.oldModule = true, g.run = 7, g.turnRate = 200;
        const auto r = join(pin, config, g, true, 10, 4000);
        check(r.admitted && g.requests == 1, "an older module puts a running player there from 14 m away" + told(r, g));
    }
    {   // This module read the player at the place; they run back to where they stood before a slow client looks.
        Game g;
        g.x = placeAt.x + 8, g.y = placeAt.y, g.z = placeAt.z, g.run = 7, g.turnRate = 200;
        const auto r = join(pin, config, g, true, 900, 6000);
        check(r.admitted && g.requests == 1, "the module's word counts for a player who runs back" + told(r, g));
    }
    {   // A near placement keeps its exact rule.
        Game g;
        g.x = placeAt.x + 1, g.y = placeAt.y, g.z = placeAt.z, g.wrongBy = 20;
        const auto r = join(pin, config, g, false, 10, 2500);
        check(r.report.empty() && g.requests == 1, "a near placement with a wrong heading is still not taken" + told(r, g));
    }
    std::filesystem::remove(path);
    if (failures) return std::cerr << failures << " failure(s)\n", 1;
    std::cout << "placement ok\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << "FAIL " << e.what() << "\n";
    return 1;
}
