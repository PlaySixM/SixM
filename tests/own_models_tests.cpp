// SixM's own models on a player's PC (client/own_models.hpp): built once, kept, checked, rebuilt when our files or the game
// change, never in the way of a start. No game is needed: this program is also its own stand-in for sixm-compile (its first
// argument is then "donor" or "prop"). Usage: own-models-tests <content/own-models folder>
#include "client/stream_stage.hpp"
#include "adapters/larp/own_fate.hpp"
#include "client/own_models.hpp"

#include <cstdlib>
#include <iostream>

namespace fs = std::filesystem;
using namespace sixm;
using namespace sixm::client;

namespace {
int checks = 0, failed = 0;
void check(bool ok, const std::string &what) {
    ++checks;
    if (!ok) ++failed, std::cout << "[FAIL] " << what << "\n";
}
void write(const fs::path &p, std::string_view text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary).write(text.data(), std::streamsize(text.size()));
}
std::string read(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return {(std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()};
}

// ---- the stand-in for sixm-compile: writes what was asked into the files the real one writes, and every call into a log ----
int compiler(int argc, wchar_t **argv) {
    std::map<std::wstring, std::wstring> opt;
    std::wstring all;
    for (int i = 1; i < argc; ++i) all += (i > 1 ? L" " : L"") + std::wstring(argv[i]);
    for (int i = 2; i + 1 < argc; i += 2) opt[argv[i]] = argv[i + 1];
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const auto home = fs::path(self).parent_path();
    const std::wstring verb = argv[1];
    std::ofstream(home / "calls.txt", std::ios::app) << (verb == L"donor" ? "donor" : "prop") << " "
        << (opt.contains(L"--name") ? fs::path(opt[L"--name"]).string() : "") << " " << (opt.contains(L"--fit") ? fs::path(opt[L"--fit"]).string() : "")
        << " " << (opt.contains(L"--plain") ? fs::path(opt[L"--plain"]).string() : "") << " "
        << (opt.contains(L"--surface") ? fs::path(opt[L"--surface"]).string() : "") << " "
        << (opt.contains(L"--dr-flags") ? fs::path(opt[L"--dr-flags"]).string() : "") << "\n";
    if (fs::exists(home / "stuck")) Sleep(20000);
    if (fs::exists(home / "broken")) return std::cout << "error: the donor has no such shader\n", 2;
    if (verb == L"donor") {
        write(opt[L"--out"], "donor");
        std::cout << "ok 5 bytes 0x1:0x2\n";
        return 0;
    }
    const fs::path out = opt[L"--out-dir"];
    const auto picture = opt[L"--colour"];
    const auto raw = picture.substr(picture.find(L':') + 1);
    if (fs::file_size(raw) != 37 * 23 * 4 || picture.rfind(L"37x23:", 0) != 0) return std::cout << "error: picture\n", 2;
    write(out / (opt[L"--name"] + L".zdr"), "drawable " + read(opt[L"--sxm"]) + read(raw));
    write(out / (opt[L"--name"] + L".ztyp"), "types " + fs::path(opt[L"--name"]).string());
    std::cout << "ok\n";
    return 0;
}
std::size_t calls(const fs::path &home) {
    const auto text = read(home / "calls.txt");
    return std::size_t(std::count(text.begin(), text.end(), '\n'));
}
} // namespace

int wmain(int argc, wchar_t **argv) {
    if (argc > 1 && (std::wstring_view(argv[1]) == L"donor" || std::wstring_view(argv[1]) == L"prop")) return compiler(argc, argv);
    if (argc < 3) return std::cout << "own-models-tests <content/own-models> <a 37x23 PNG>\n", 2;
    const fs::path content = argv[1], png = argv[2];
    // A folder name with a space and letters no single code page has.
    const auto base = fs::temp_directory_path() / (L"sixm own \u0416\u00f6 " + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(base, ec);
    try {
        // The lists SixM ships.
        const auto shipped = parseOwnModels(read(content / "models.txt"));
        check(shipped.size() == 4 && shipped[0].name == "sixm_skyhook_shell" && shipped[3].name == "sixm_skyhook_blade_r", "the shipped list names the bike's four props");
        const auto pieces = parseOwnModels(read(content / "arena.txt"), "arena.txt");
        check(pieces.size() == 64 && std::all_of(pieces.begin(), pieces.end(), [&](const OwnModel &m) {
                  return m.name.starts_with("sixm_arena_") && m.chart() && m.plain == 3 && fs::exists(content / (m.file + ".sxm"));
              }), "and the arena's list its 64 pieces, each with its files");
        const std::string head = "sixm.own-models.v1\n";
        auto refused = [&](const std::string &text, const char *what) {
            try {
                (void)parseOwnModels(text);
                check(false, what);
            } catch (const std::runtime_error &) { check(true, what); }
        };
        refused("other\nsixm_a skyhook_a 300 3 -\n", "another file is not a list");
        refused(head, "an empty list");
        refused(head + "prop_bench a_file 300 3 -\n", "a name that is not SixM's own");
        refused(head + "sixm_a ../a_file 300 3 -\n", "a file outside the folder");
        refused(head + "sixm_a a_file 300 3 nokey\n", "a surface that is no key");
        refused(head + "sixm_a a_file 300 3 - more\n", "a word too many");
        refused(head + "sixm_a a_file 300 3 charts\n", "nearly the word for the chart");
        refused(head + "sixm_a a_file 300 3 -\nsixm_a b_file 300 3 -\n", "a name twice");

        const auto files = base / "own-models", root = base / "stream", game = base / "game", tool = base / "tool";
        fs::create_directories(tool);
        wchar_t self[MAX_PATH]{};
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        for (const auto &e : fs::directory_iterator(fs::path(self).parent_path()))  // the program and the DLLs beside it
            if (e.path() == fs::path(self) || (e.path().extension() == ".dll" && e.path().filename().wstring().rfind(L"lib", 0) == 0)) fs::copy_file(e.path(), tool / e.path().filename());
        const auto compile = tool / fs::path(self).filename();
        write(game / "game_scarlett_master.exe", "game 1");
        write(files / "models.txt", head + "# a comment\r\nsixm_one one_file 300 3 F6468C467A836102\r\nsixm_two two_file 200 4 -\n");
        for (const char *f : {"one_file", "two_file"}) write(files / (std::string(f) + ".sxm"), std::string("mesh of ") + f), fs::copy_file(png, files / (std::string(f) + ".png"));
        auto start = [&](unsigned long long limit = 30000) { return OwnModels(files, root, compile, game, limit).prepare(); };
        auto played = [&] { fs::remove(root / "own/tries.txt"); };  // what the game module does after a minute
        auto good = [&] {
            std::string err;
            const auto list = larp::stream::parseSession(read(root / "prelaunch/session.txt"), err);
            if (!list || list->size() != 4) return false;
            for (const auto &f : *list)
                if (f.replace || content::sha256Hex(read(root / "prelaunch" / f.name)) != f.hash) return false;
            return (*list)[0].name == "sixm_one.zdr" && (*list)[3].name == "sixm_two.ztyp";
        };

        auto r = start();
        check(r.ready && r.built && r.files == 4 && good(), "the first start builds and hands them to the game: " + r.why);
        check(calls(tool) == 4, "two stock files and two props");
        const auto log = read(tool / "calls.txt");
        check(log.find("prop sixm_one 300 3 F6468C467A836102 0x1:0x2") != std::string::npos && log.find("prop sixm_two 200 4  0x1:0x2") != std::string::npos, "each with its own size, shader and surface: " + log);
        played();
        r = start();
        check(r.ready && !r.built && good() && calls(tool) == 4, "the second start builds nothing");
        played();

        // The game takes the folder by renaming it: the kept files stay.
        fs::rename(root / "prelaunch", root / "claimed");
        r = start();
        check(r.ready && !r.built && good(), "the kept files outlive the game that took them");
        played();

        auto rebuilt = [&](const char *what) {
            const auto before = calls(tool);
            r = start();
            check(r.ready && r.built && good() && calls(tool) > before, std::string("built again: ") + what + ": " + r.why);
            played();
            std::size_t kept = 0;
            for (const auto &e : fs::directory_iterator(root / "own")) kept += e.is_directory();
            check(kept == 1, std::string("only this build is kept: ") + what);
        };
        write(files / "one_file.sxm", "another mesh");
        rebuilt("our mesh changed");
        write(files / "models.txt", head + "sixm_one one_file 310 3 F6468C467A836102\nsixm_two two_file 200 4 -\n");
        rebuilt("how it is built changed");
        write(game / "game_scarlett_master.exe", "game 2 is longer");
        rebuilt("the game changed");
        for (const auto &e : fs::recursive_directory_iterator(root / "own"))
            if (e.path().filename() == "sixm_one.zdr") write(e.path(), "damaged");
        rebuilt("a kept file is damaged");

        // A game that ends because of them starts without them.
        for (int i = 0; i < 3; ++i) check(start().ready, "start " + std::to_string(i + 1) + " still has them");
        r = start();
        check(!r.ready && r.why.find("3 times") != std::string::npos && !fs::exists(root / "prelaunch"), "after three starts that ended early: left out: " + r.why);
        fs::last_write_time(root / "own/tries.txt", fs::file_time_type::clock::now() - std::chrono::hours(25));
        check(start().ready, "tried again after a day");
        for (int i = 0; i < 3; ++i) (void)start();
        write(files / "two_file.sxm", "a repaired mesh");
        r = start();
        check(r.ready && r.built, "new files are tried at once");
        played();

        write(root / "own-models.off", "");
        write(root / "prelaunch/session.txt", "by hand");
        r = start();
        check(!r.ready && read(root / "prelaunch/session.txt") == "by hand", "switched off: nothing is touched");
        fs::remove(root / "own-models.off");

        // Failures cost the look, not the start, and the next start is clean again.
        auto fails = [&](const char *what) {
            r = start(3000);
            check(!r.ready && !r.why.empty() && r.why.find('\n') == std::string::npos && !fs::exists(root / "prelaunch"), std::string(what) + ": " + r.why);
        };
        write(files / "two_file.sxm", "one more mesh");
        write(tool / "broken", "");
        fails("sixm-compile fails");
        fs::remove(tool / "broken");
        write(tool / "stuck", "");
        const auto began = std::chrono::steady_clock::now();
        fails("sixm-compile hangs");
        check(std::chrono::steady_clock::now() - began < std::chrono::seconds(8), "a compiler that hangs does not hold the start");
        fs::remove(tool / "stuck");
        fs::rename(files / "two_file.png", files / "away.png");
        fails("a picture is missing");
        write(files / "two_file.png", "no picture");
        fails("a picture is damaged");
        fs::remove(files / "two_file.png"), fs::rename(files / "away.png", files / "two_file.png");
        fs::rename(game, base / "elsewhere");
        fails("the game folder is gone");
        fs::rename(base / "elsewhere", game);
        r = start();
        check(r.ready && good(), "and then it works again: " + r.why);

        // Folders of games that ended go; this process's and everything else stays.
        SetEnvironmentVariableW(L"SIXM_STREAM_DIR", root.c_str());
        const auto mine = stream::processFolder(GetCurrentProcessId());
        check(mine.parent_path() == root, "SIXM_STREAM_DIR names the folder for both sides");
        const auto reused = root / (std::to_wstring(GetCurrentProcessId()) + L"-1"), gone = root / L"4294967292-133000000000000000";
        for (const auto &d : {mine, reused, gone, root / "late", root / "notes-1"}) write(d / "session.txt", "x");
        (void)start();
        check(fs::exists(mine) && fs::exists(root / "late") && fs::exists(root / "notes-1"), "a running game's folder stays");
        check(!fs::exists(reused) && !fs::exists(gone), "folders of ended games are removed");

        // Two lists: each is built when it is asked for, and each has its own fate.
        {
            using larp::stream::OwnFate;
            const auto two = base / "two", made = two / "own";
            write(files / "arena.txt", head + "sixm_arena_a arena_a 500 3 -\n");
            write(files / "arena_a.sxm", "mesh of a piece"), fs::copy_file(png, files / "arena_a.png");
            auto ask = [&](std::vector<std::string> lists) {
                fs::remove_all(tool / "calls.txt");
                return OwnModels(files, two, compile, game, 30000).prepare(lists);
            };
            auto names = [&] {
                std::string err, out;
                if (const auto l = larp::stream::parseSession(read(two / "prelaunch/session.txt"), err))
                    for (const auto &f : *l) out += f.name + " ";
                return out;
            };
            auto built = [&] { return fs::exists(tool / "calls.txt") ? read(tool / "calls.txt") : std::string(); };
            // The game module: takes the folder, and says after a minute that it was fine.
            auto game1 = [&](std::uint64_t ms, std::string_view uses = {}) {
                fs::remove_all(two / "taken"), fs::rename(two / "prelaunch", two / "taken");
                OwnFate fate;
                fate.claim(two / "taken", made);
                fate.tick(1000), fate.tick(1000 + OwnFate::fineMs);
                if (!uses.empty()) fate.watch(200000, 30000, uses);
                fate.tick(200000 + ms);
                return fate.any();
            };
            auto r2 = ask({"arena"});
            check(r2.size() == 1 && r2[0].ready && r2[0].files == 2 && names() == "sixm_arena_a.zdr sixm_arena_a.ztyp " && built().find("sixm_one") == std::string::npos,
                  "a server with arenas only: the bike is not built: " + r2[0].why);
            check(game1(0) && !fs::exists(made / "tries-arena.txt"), "a game that ran a minute: fine");
            r2 = ask({"models"});
            check(r2[0].ready && r2[0].built && r2[0].files == 4 && built().find("sixm_arena") == std::string::npos && names().find("arena") == std::string::npos,
                  "a server with hoverbikes only: the pieces are not built");
            check(game1(0), "and fine");
            r2 = ask({"models", "arena"});
            check(r2[0].ready && r2[1].ready && !r2[0].built && !r2[1].built && built().empty() && names() == "sixm_one.zdr sixm_two.zdr sixm_arena_a.zdr sixm_one.ztyp sixm_two.ztyp sixm_arena_a.ztyp ",
                  "a server with both: both kept from before, one list for the game");
            check(fs::exists(made / "tries.txt") && fs::exists(made / "tries-arena.txt") && game1(0) && !fs::exists(made / "tries.txt") && !fs::exists(made / "tries-arena.txt"), "both are fine after a minute");
            // The game ends while the pieces are used for the first time: only they count it.
            for (int i = 0; i < 3; ++i) ask({"models", "arena"}), game1(5000, OwnFate::arena);
            r2 = ask({"models", "arena"});
            check(r2[0].ready && !r2[1].ready && r2[1].why.find("3 times") != std::string::npos && names().find("arena") == std::string::npos && names().find("sixm_two") != std::string::npos,
                  "the pieces are left out after three of those, the bike is not: " + r2[1].why);
            check(game1(0) && fs::exists(made / "tries-arena.txt"), "a game without the pieces does not clear them");
            r2 = ask({"arena"});
            check(!r2[0].ready && !fs::exists(two / "prelaunch"), "nothing to hand over: no list at all");
            fs::remove(made / "tries-arena.txt");
            for (int i = 0; i < 3; ++i) ask({"models"}), game1(5000, OwnFate::hoverbike);
            r2 = ask({"models", "arena"});
            check(!r2[0].ready && r2[1].ready && names() == "sixm_arena_a.zdr sixm_arena_a.ztyp ", "and the other way round");
            check(game1(0) && fs::exists(made / "tries.txt"), "a game without the bike does not clear it");
            // One that cannot be built does not cost the other, whichever comes first.
            fs::remove(made / "tries.txt");
            write(files / "arena_a.png", "no picture");
            r2 = ask({"arena", "models"});
            check(!r2[0].ready && r2[1].ready && names().starts_with("sixm_one.zdr"), "a damaged piece: the bike still comes: " + r2[0].why);
            check(!OwnModels(files, two, compile, game, 30000).prepare({"nothing"})[0].ready, "a list that is not there");
            fs::remove(files / "arena_a.png"), fs::copy_file(png, files / "arena_a.png");
            // One of ours changed: only that list's old files go.
            write(files / "arena_a.sxm", "another piece");
            r2 = ask({"arena"});
            std::size_t kept = 0;
            for (const auto &e : fs::directory_iterator(made)) kept += e.is_directory();
            check(r2[0].built && kept == 2, "each list keeps one build");
            // What an older client left (no lists.txt, no .list) is the bike's.
            for (const auto &e : fs::recursive_directory_iterator(made))
                if (e.path().filename() == ".list" && read(e.path()).starts_with("models")) { fs::remove(e.path()); break; }
            r2 = ask({"models"});
            check(r2[0].ready && !r2[0].built, "files built before there were two lists are still good");
            fs::remove(two / "prelaunch/lists.txt");
            check(game1(0) && !fs::exists(made / "tries.txt"), "and a list without names is the bike's");
        }

        // A server's files later in the session: ours stay in the list, and no server takes such a name.
        const auto session = root / "7-7";
        fs::rename(root / "prelaunch", session);
        const auto before = larp::stream::parseSession(read(session / "session.txt"), r.why);
        {
            StreamStage stage(base / "cache", session, compile, game);
            StreamFetcher::Ready theirs{};
            theirs.entry.kind = stream::Kind::model;
            theirs.entry.target = "sixm_one";
            theirs.entry.donor = "prop_am_camera_action_01a";
            stage.update({theirs});
        }
        const auto after = larp::stream::parseSession(read(session / "session.txt"), r.why);
        check(before && after && *before == *after, "a server's offer leaves our own models alone: " + r.why);
    } catch (const std::exception &e) { check(false, std::string("threw: ") + e.what()); }
    fs::remove_all(base, ec);
    std::cout << "own models: " << checks - failed << " of " << checks << " checks passed\n";
    return failed ? 1 : 0;
}
