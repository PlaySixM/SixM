#pragma once
// SixM's own models in the player's game (docs/developers/HOVERBIKE_LOOK.md): our meshes and pictures travel with SixM
// (own-models\ beside sixm-client.exe), and this builds the game's files from them on the player's PC, with a small stock
// prop of the player's own game as the container. Start-VisibleGame.ps1 runs it before every start of the game:
//
//   sixm-client --own-models <own-models folder> --game <game folder> [--stream <folder>] [--compiler <sixm-compile>]
//               [--seconds <limit>] [--lists <models,arena>]
//
// A list is <name>.txt in the folder: models (the hoverbike; the only one without --lists) and arena (SixM Arcade's
// pieces). Each is built when it is first asked for, and each has its own fate: one that fails leaves the other alone.
//
//   <stream>\own\<key>\            the built files, kept: the next start only checks them. The key covers our files, the
//                                  compiler, the game's program and how the models are built; the list's other keys are removed.
//                                  .list in it names the list (none: models, as before there were two)
//   <stream>\prelaunch\            what the next game takes at its start (adapters/larp/stream_seam.cpp); lists.txt names the lists
//   <stream>\own\tries.txt         "<key> <n>": starts with these files that the game module has not yet found to be
//                                  fine. After three in a row they are left out for a day: a game that ends because of
//                                  them must start without them. tries-<list>.txt for any list but models
//   <stream>\own-models.off        exists: nothing is built or touched (tools/hoverbike/prepare.ps1 then puts test files there)
//
// The built files hold parts of the player's game: they never leave this PC. A failure costs the player the look and
// nothing else: one line says why, and the game starts as always.
#include "adapters/larp/stream_session.hpp"
#include "client/stream_compiler.hpp"
#include "client/stream_donors.hpp"
#include "shared/png_image.hpp"
#include "shared/stream_manifest.hpp"
#include "shared/stream_process.hpp"

#ifdef _WIN32
#include <shellapi.h>
#endif

#include <chrono>
#include <cstdint>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace sixm::client {

struct OwnModel {
    std::string name;     ///< the prop's name in the game
    std::string file;     ///< <file>.sxm and <file>.png in the folder
    unsigned fit = 0;     ///< --fit: the size in metres the nearest level is seen from
    unsigned plain = 0;   ///< --plain: the donor's shader that carries our picture
    std::string surface;  ///< --surface: the stock surface's key, "-" for the donor's own, "chart": no picture of ours, that shader's colours
    bool chart() const { return surface == "chart"; }
};
inline constexpr std::string_view ownModelsMagic = "sixm.own-models.v1";

/// A list: the magic, then "<game name> <file> <fit> <plain> <surface|-|chart>" a line; # starts a comment line.
inline std::vector<OwnModel> parseOwnModels(std::string_view text, const std::string &file = "models.txt") {
    std::istringstream in{std::string(text)};
    std::string line;
    std::vector<OwnModel> out;
    auto next = [&] {
        if (!std::getline(in, line)) return false;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return true;
    };
    if (!next() || line != ownModelsMagic) throw std::runtime_error(file + " is not a list of SixM's own models");
    while (next()) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream words(line);
        OwnModel m;
        std::string rest;
        const bool read = bool(words >> m.name >> m.file >> m.fit >> m.plain >> m.surface) && !(words >> rest);
        const bool key = m.surface == "-" || m.chart() || (m.surface.size() == 16 && m.surface.find_first_not_of("0123456789ABCDEF") == std::string::npos);
        if (!read || !stream::validGameName(m.name) || !m.name.starts_with(ownModelPrefix) || !stream::validGameName(m.file) || m.fit < 10 ||
            m.fit > 2000 || m.plain > 63 || !key ||
            std::any_of(out.begin(), out.end(), [&](const OwnModel &o) { return o.name == m.name; }) || out.size() >= 64)
            throw std::runtime_error(file + ": a line that is not a model: " + line.substr(0, 80));
        out.push_back(std::move(m));
    }
    if (out.empty()) throw std::runtime_error(file + " lists no model");
    return out;
}

class OwnModels : StreamCompiler {
  public:
    struct Result {
        bool ready = false;       ///< the next game finds the models
        bool built = false;       ///< built just now (false: the kept files were good)
        std::size_t files = 0;
        std::string why;          ///< why not, one line
        std::string list;
    };
    static constexpr std::string_view mainList = "models";
    /// `files`: our meshes and pictures; `root`: the stream folder; `limitMs`: for everything together.
    OwnModels(std::filesystem::path files, std::filesystem::path root, std::filesystem::path compiler, std::filesystem::path game,
              unsigned long long limitMs = 45000)
        : StreamCompiler(root / "own", std::move(compiler), std::move(game)), files_(std::move(files)), root_(std::move(root)),
          until_(std::chrono::steady_clock::now() + std::chrono::milliseconds(limitMs)) {}

    Result prepare() { return prepare(std::vector<std::string>{std::string(mainList)}).front(); }
    /// One result for each list asked for.
    std::vector<Result> prepare(const std::vector<std::string> &lists) {
        std::error_code ec;
        std::vector<Result> all;
        for (const auto &l : lists) all.emplace_back().list = l;
        if (std::filesystem::exists(root_ / "own-models.off", ec)) {
            for (auto &r : all) r.why = "switched off (own-models.off)";
            return all;
        }
        // What an earlier start left behind: nothing from there may reach the next game by itself.
        std::filesystem::remove_all(root_ / "prelaunch", ec);
        sweep();
        handed_.clear(), handedLists_.clear();
        for (auto &r : all) one(r);
        if (handed_.empty()) std::filesystem::remove_all(root_ / "prelaunch", ec);
        return all;
    }

    static constexpr int maxTries = 3;
    /// Beside the built files. The game module (adapters/larp/stream_seam.cpp) has the same names.
    static std::string triesName(std::string_view list) { return list == mainList ? "tries.txt" : "tries-" + std::string(list) + ".txt"; }

  private:
    void one(Result &r) {
        try {
            const auto file = r.list + ".txt";
            const auto models = parseOwnModels(slurp(files_ / file), file);
            const auto key = keyOf(models);
            const int tries = triesOf(r.list, key);
            if (tries >= maxTries) {
                r.why = "the game ended early " + std::to_string(tries) + " times in a row with them; left out for a day";
                return;
            }
            const auto dir = cache_ / key;
            if (!whole(dir, models)) build(dir, models, r.list), r.built = true;
            clean(r.list, key);
            r.files = hand(dir, models, r.list);
            std::ofstream(cache_ / triesName(r.list), std::ios::trunc) << key << " " << tries + 1 << "\n";
            r.ready = true;
        } catch (const std::exception &e) { r.why = e.what(); }
    }
    static std::string slurp(const std::filesystem::path &p) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(p, ec);
        if (ec || size > (64ull << 20)) throw std::runtime_error(p.filename().string() + " is missing");
        std::ifstream in(p, std::ios::binary);
        std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (data.size() != size) throw std::runtime_error(p.filename().string() + " cannot be read");
        return data;
    }
    unsigned long long left() const {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(until_ - std::chrono::steady_clock::now()).count();
        if (ms <= 0) throw std::runtime_error("no time left before the game starts; the next start goes on");
        return static_cast<unsigned long long>(ms);
    }
    static std::vector<std::string> names(const std::vector<OwnModel> &models) {
        std::vector<std::string> out;
        for (const auto &m : models) out.push_back(m.name + ".zdr"), out.push_back(m.name + ".ztyp");
        return out;
    }

    std::string keyOf(const std::vector<OwnModel> &models) const {
        std::error_code ec;
        const auto exe = game_ / "game_scarlett_master.exe";
        const auto time = std::filesystem::last_write_time(exe, ec);
        if (ec) throw std::runtime_error("the game folder has no game_scarlett_master.exe");
        std::string text = "own-1\n" + std::string(propGeneration) + "\n" + utf8(game_) + "\n" +
                           std::to_string(time.time_since_epoch().count()) + "\n" + std::to_string(std::filesystem::file_size(exe, ec)) + "\n" +
                           content::sha256Hex(slurp(compiler_)) + "\n";
        for (const auto &m : models)
            text += m.name + " " + std::to_string(m.fit) + " " + std::to_string(m.plain) + " " + m.surface + " " +
                    content::sha256Hex(slurp(files_ / (m.file + ".sxm"))) + " " + (m.chart() ? std::string("-") : content::sha256Hex(slurp(files_ / (m.file + ".png")))) + "\n";
        return content::sha256Hex(text).substr(0, 32);
    }
    /// The starts with these files the game has not got through; older than a day: forgotten.
    int triesOf(const std::string &list, const std::string &key) const {
        const auto file = cache_ / triesName(list);
        std::error_code ec;
        const auto time = std::filesystem::last_write_time(file, ec);
        if (ec || std::filesystem::file_time_type::clock::now() - time > std::chrono::hours(24)) return 0;
        std::ifstream in(file);
        std::string of;
        int n = 0;
        return in >> of >> n && of == key && n > 0 ? n : 0;
    }

    /// Every file is there and is what was built.
    static bool whole(const std::filesystem::path &dir, const std::vector<OwnModel> &models) {
        std::ifstream receipt(dir / ".ok");
        std::string expected;
        for (const auto &n : names(models))
            if (!(receipt >> expected) || !content::validHash(expected) || sha256File(dir / n) != expected) return false;
        return true;
    }
    void build(const std::filesystem::path &dir, const std::vector<OwnModel> &models, const std::string &list) const {
        constexpr std::string_view donorName = "prop_am_camera_action_01a";
        const auto *d = findDonor(donorName);
        std::error_code ec;
        std::filesystem::path body, types;
        std::string bodyWords, typeWords, why;
        if (!d || !donor(std::string(d->drawable), body, bodyWords, why, left()) || !donor(std::string(d->types), types, typeWords, why, left()))
            throw std::runtime_error(why.empty() ? "no stock prop to build on" : why);
        // Built aside and moved when whole: a start that was cut off leaves nothing that looks finished.
        const auto work = cache_ / "work";
        std::filesystem::remove_all(work, ec);
        std::filesystem::create_directories(work, ec);
        auto wide = [](std::string_view ascii) { return std::wstring(ascii.begin(), ascii.end()); };
        for (const auto &m : models) {
            stream::Image img;
            std::string err, out;
            if (!m.chart() && !stream::decodePng(slurp(files_ / (m.file + ".png")), img, err)) throw std::runtime_error(m.file + ".png does not decode (" + err + ")");
            const auto raw = work / (m.file + ".rgba");
            if (!m.chart()) std::ofstream(raw, std::ios::binary).write(reinterpret_cast<const char *>(img.rgba.data()), static_cast<std::streamsize>(img.rgba.size()));
            std::vector<std::wstring> args{L"prop", L"--sxm", (files_ / (m.file + ".sxm")).wstring(), L"--donor-dr", body.wstring(), L"--dr-flags",
                                           wide(bodyWords), L"--donor-model", wide(donorName), L"--out-dir", work.wstring(), L"--name", wide(m.name),
                                           L"--donor-typ", types.wstring(), L"--typ-flags", wide(typeWords), L"--fit", std::to_wstring(m.fit),
                                           m.chart() ? L"--chart" : L"--plain", std::to_wstring(m.plain)};
            if (!m.chart()) args.insert(args.end(), {L"--colour", std::to_wstring(img.width) + L"x" + std::to_wstring(img.height) + L":" + raw.wstring()});
            if (!m.chart() && m.surface != "-") args.insert(args.end(), {L"--surface", wide(m.surface)});
            if (!run(args, out, left())) throw std::runtime_error("sixm-compile, " + m.name + ": " + out.substr(0, 300));
            std::filesystem::remove(raw, ec);
        }
        std::ofstream(work / ".list") << list << "\n";
        {
            std::ofstream receipt(work / ".ok");
            for (const auto &n : names(models)) {
                const auto hash = sha256File(work / n);
                if (hash.empty()) throw std::runtime_error("sixm-compile did not write " + n);
                receipt << hash << "\n";
            }
        }
        std::filesystem::remove_all(dir, ec);
        std::filesystem::rename(work, dir, ec);
        if (ec || !whole(dir, models)) throw std::runtime_error("the built files could not be kept (" + ec.message() + ")");
    }
    /// Built files of older SixM, compiler or game versions. Another list's stay: nobody asked for them this time.
    void clean(const std::string &list, const std::string &key) const {
        std::error_code ec;
        for (std::filesystem::directory_iterator it(cache_, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e;
            const auto name = utf8(it->path().filename());
            if (name == key || name.starts_with("tries")) continue;
            std::string of(mainList);
            if (it->is_directory(e)) std::ifstream(it->path() / ".list") >> of;
            if (of != list && name != "work" && name != "built" && std::filesystem::exists(files_ / (of + ".txt"), e)) continue;
            std::filesystem::remove_all(it->path(), e);
        }
    }
    /// The next game's list. Links where the disk can: every start would copy the files otherwise.
    std::size_t hand(const std::filesystem::path &dir, const std::vector<OwnModel> &models, const std::string &name) {
        std::error_code ec;
        const auto to = root_ / "prelaunch";
        std::filesystem::create_directories(to, ec);
        auto list = handed_;
        auto lists = handedLists_;
        lists += name + "\n";
        std::ifstream receipt(dir / ".ok");
        for (const auto &n : names(models)) {
            std::string hash;
            receipt >> hash;
            std::filesystem::create_hard_link(dir / n, to / n, ec);
            if (ec) std::filesystem::copy_file(dir / n, to / n, std::filesystem::copy_options::overwrite_existing, ec);
            if (ec) throw std::runtime_error("the stream folder could not be written (" + ec.message() + ")");
            list.push_back({hash, false, n});
        }
        // The names first: a list the module does not know the name of would never count as fine.
        std::ofstream(to / "lists.txt", std::ios::trunc) << lists;
        const auto part = to / "session.txt.part";
        {
            std::ofstream out(part, std::ios::binary | std::ios::trunc);
            out << larp::stream::writeSession(list);
            if (!out.flush()) throw std::runtime_error("the stream folder could not be written");
        }
        std::filesystem::rename(part, to / "session.txt", ec);
        if (ec) throw std::runtime_error("the stream folder could not be written (" + ec.message() + ")");
        handed_ = std::move(list), handedLists_ = std::move(lists);
        return models.size() * 2;
    }
#ifdef _WIN32
    /// The process that owned this folder is gone. One that cannot be asked counts as running.
    static bool ended(DWORD pid, const std::wstring &folder) {
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) return GetLastError() == ERROR_INVALID_PARAMETER;
        CloseHandle(process);
        const auto now = stream::processFolder(pid);
        return !now.empty() && now.filename().wstring() != folder;
    }
#endif
    /// Session folders of games that ended ("<pid>-<start>"): nobody reads them again.
    void sweep() const {
#ifdef _WIN32
        std::error_code ec;
        for (std::filesystem::directory_iterator it(root_, ec), end; !ec && it != end; it.increment(ec)) {
            const auto name = it->path().filename().wstring();
            const auto dash = name.find(L'-');
            if (dash == std::wstring::npos || dash == 0 || dash > 10 || dash + 1 == name.size()) continue;
            if (name.find_first_not_of(L"0123456789-") != std::wstring::npos || name.find(L'-', dash + 1) != std::wstring::npos) continue;
            if (!ended(std::wcstoul(name.c_str(), nullptr, 10), name)) continue;
            std::error_code e;
            std::filesystem::remove_all(it->path(), e);
        }
#endif
    }

    std::filesystem::path files_, root_;
    std::vector<larp::stream::SessionFile> handed_;  ///< what the next game's list has so far
    std::string handedLists_;
    std::chrono::steady_clock::time_point until_;
};

#ifdef _WIN32
/// The command line above. 0: the next game has the models; 1: not all of them, and the line of each list says why.
inline int prepareOwnModels() {
    const auto began = std::chrono::steady_clock::now();
    std::filesystem::path files, game, root = stream::streamRoot(), compiler;
    unsigned long long seconds = 45;
    std::vector<std::string> lists;
    int count = 0;
    wchar_t **words = CommandLineToArgvW(GetCommandLineW(), &count);  // folder names the code page cannot write
    for (int i = 1; words && i + 1 < count; i += 2) {
        const std::wstring_view key = words[i];
        if (key == L"--own-models") files = words[i + 1];
        else if (key == L"--game") game = words[i + 1];
        else if (key == L"--stream") root = words[i + 1];
        else if (key == L"--compiler") compiler = words[i + 1];
        else if (key == L"--lists") {
            std::string name;
            for (const wchar_t *c = words[i + 1];; ++c) {
                if (*c >= L'a' && *c <= L'z') name += static_cast<char>(*c);
                else {
                    if (!name.empty() && std::find(lists.begin(), lists.end(), name) == lists.end()) lists.push_back(name);
                    name.clear();
                }
                if (!*c) break;
            }
        } else if (key == L"--seconds") seconds = std::wcstoul(words[i + 1], nullptr, 10);
    }
    if (words) LocalFree(words);
    if (compiler.empty()) {
        wchar_t self[MAX_PATH]{};
        if (GetModuleFileNameW(nullptr, self, MAX_PATH)) compiler = std::filesystem::path(self).parent_path() / L"sixm-compile.exe";
    }
    const bool named = !lists.empty();
    if (!named) lists.emplace_back(OwnModels::mainList);
    std::vector<OwnModels::Result> all;
    if (root.empty() || files.empty())
        for (const auto &l : lists) all.push_back({false, false, 0, "no folder to work in", l});
    else all = OwnModels(files, root, compiler, game, seconds * 1000).prepare(lists);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
    bool ready = true;
    for (const auto &r : all) {
        ready = ready && r.ready;
        std::cout << "{\"event\":\"own_models\",\"state\":\"" << (r.ready ? "ready" : "left_out") << "\"";
        if (named) std::cout << ",\"list\":\"" << r.list << "\"";
        if (r.ready) std::cout << ",\"built\":" << (r.built ? "true" : "false") << ",\"files\":" << r.files;
        else std::cout << ",\"error\":\"" << jsonEscape(r.why) << "\"";
        std::cout << ",\"ms\":" << ms << "}\n";
    }
    return ready ? 0 : 1;
}
#endif

} // namespace sixm::client
