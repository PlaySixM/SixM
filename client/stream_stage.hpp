#pragma once
// Server-sent game content, last step on the client (docs/developers/STREAM_CONTENT.md): turns the checked files the
// player kept (client/stream_fetch.hpp) into game files for this game process and lists them for the game module's
// stream seam (adapters/larp/stream_session.hpp, stream_seam.cpp).
//
//   textures (add)  -> one texture dictionary per [[texture]] dictionary: the PNGs decoded here (shared/png_image.hpp),
//                      handed as raw RGBA to sixm-compile (tools/content-compiler), which writes <dictionary>.ztd
//   models (add)    -> <name>.zdr + <name>.ztyp: the .sxm put into a donor from the player's own game (stream_donors.hpp),
//                      by sixm-compile donor + prop; needs the game folder (--stream-game)
//   models (replace)-> <donor>.zdr standing in for the stock model (only when the server allows replacing)
//   texture replacements -> not built yet (reported, never guessed)
//
// Built files are kept by what they were built from in <cache>/built/, so a second visit builds nothing. The session
// folder (%LOCALAPPDATA%\SixM\Launcher\stream\<game pid>) gets a copy of each and session.txt, written last and whole.
// sixm-compile runs as a separate process, on a worker thread: the client keeps talking to the server meanwhile.
#include "adapters/larp/stream_session.hpp"
#include "client/stream_compiler.hpp"
#include "client/stream_donors.hpp"
#include "client/stream_fetch.hpp"
#include "shared/png_image.hpp"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace sixm::client {

class StreamStage : StreamCompiler {
  public:
    /// `session`: the session folder the game module reads; `compiler`: sixm-compile's path.
    StreamStage(std::filesystem::path cache, std::filesystem::path session, std::filesystem::path compiler, std::filesystem::path game = {})
        : StreamCompiler(std::move(cache), std::move(compiler), std::move(game)), session_(std::move(session)) {}
    ~StreamStage() {
        if (worker_.joinable()) worker_.join();
    }

    /// The fetcher's ready files changed: plan the game files again (a worker builds what is missing).
    void update(const std::vector<StreamFetcher::Ready> &ready) {
        if (worker_.joinable()) {
            if (busy_) {
                again_ = ready;
                pending_ = true;
                return;
            }
            worker_.join();
        }
        busy_ = true;
        worker_ = std::thread([this, ready] {
            try {
                build(ready);
            } catch (const std::exception &e) {
                say("{\"event\":\"stream_build\",\"state\":\"failed\",\"error\":\"" + jsonEscape(e.what()) + "\"}");
            }
            busy_ = false;
        });
    }
    /// Lines for the client's log (events), from the worker.
    void tick() {
        std::vector<std::string> lines;
        {
            std::lock_guard lock(mutex_);
            lines.swap(lines_);
        }
        for (const auto &l : lines) std::cout << l << "\n";
        if (!busy_ && pending_) {
            pending_ = false;
            update(again_);
        }
    }
    [[nodiscard]] bool busy() const { return busy_; }

  private:
    void say(const std::string &line) {
        std::lock_guard lock(mutex_);
        lines_.push_back(line);
    }

    // One texture dictionary: built (or taken from the cache) into <cache>/built/<key>.ztd.
    // A replacement starts from the stock dictionary of the player's game (`stock`): its other textures stay.
    std::filesystem::path dictionary(const std::string &name, const std::vector<StreamFetcher::Ready> &textures, std::string &why,
                                     const StockDictionary *stock = nullptr) {
        std::string keyText = std::string(compilerGeneration) + "\n" + name + "\n";
        std::filesystem::path base;
        std::string baseWords;
        if (stock) {
            if (game_.empty()) {
                why = "no game folder to take the stock dictionary from";
                return {};
            }
            if (!donor(std::string(stock->body), base, baseWords, why)) return {};
            keyText += "base " + base.filename().string() + "\n";
        }
        for (const auto &t : textures) keyText += t.entry.name + " " + t.entry.hash + "\n";
        const auto key = content::sha256Hex(keyText);
        const auto built = cache_ / "built" / (key + ".ztd");
        std::error_code ec;
        const auto receipt = std::filesystem::path(built).concat(".ok");
        std::string expected;
        if ((std::ifstream(receipt) >> expected) && content::validHash(expected) && sha256File(built) == expected) return built;
        const auto work = cache_ / "built" / ("work-" + key);
        std::filesystem::remove_all(work, ec);
        std::filesystem::create_directories(work, ec);
        auto wide = [](const std::string &ascii) { return std::wstring(ascii.begin(), ascii.end()); };  // names: a-z 0-9 _
        std::vector<std::wstring> args{L"ztd", L"--out", built.wstring()};
        if (stock) args.insert(args.end(), {L"--base", base.wstring(), L"--base-words", wide(baseWords)});
        for (const auto &t : textures) {
            std::ifstream in(t.file, std::ios::binary);
            const std::string png((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            stream::Image img;
            std::string err;
            if (content::sha256Hex(png) != t.entry.hash || !stream::decodePng(png, img, err)) {
                why = t.entry.path + ": the cached file does not decode (" + err + ")";
                std::filesystem::remove_all(work, ec);
                return {};
            }
            const auto raw = work / (t.entry.name + ".rgba");
            std::ofstream(raw, std::ios::binary).write(reinterpret_cast<const char *>(img.rgba.data()), static_cast<std::streamsize>(img.rgba.size()));
            args.push_back(wide(t.entry.name + "=" + std::to_string(img.width) + "x" + std::to_string(img.height) + ":") + raw.wstring());
        }
        std::string out;
        const bool ok = run(args, out);
        std::filesystem::remove_all(work, ec);
        if (!ok || !std::filesystem::exists(built, ec)) {
            why = "sixm-compile: " + out.substr(0, 300);
            std::filesystem::remove(built, ec);
            return {};
        }
        std::ofstream(receipt) << sha256File(built) << "\n";
        return built;
    }

    // One model: <name>.zdr (+ <name>.ztyp for a new name) in <cache>/built/<key>/.
    std::vector<std::filesystem::path> model(const StreamFetcher::Ready &m, std::string &why) {
        const auto *d = findDonor(m.entry.donor);
        if (!d) {
            why = "this SixM does not build on the donor " + m.entry.donor + " yet";
            return {};
        }
        if (game_.empty()) {
            why = "no game folder to take the donor from";
            return {};
        }
        const bool replace = m.entry.mode == stream::Mode::replace;
        if (!replace && d->types.empty()) {
            why = "this SixM cannot name new models after the donor " + m.entry.donor + " yet (its archetype file is not known)";
            return {};
        }
        const auto key = content::sha256Hex(std::string(propGeneration) + "\n" + m.entry.target + "\n" + m.entry.donor + "\n" + m.entry.hash + "\n" +
                                            (replace ? "replace" : "add") + "\n" + game_.generic_string());
        const auto dir = cache_ / "built" / ("prop-" + key);
        const std::string name = replace ? m.entry.donor : m.entry.target;
        std::vector<std::filesystem::path> files{dir / (name + ".zdr")};
        if (!replace) files.push_back(dir / (name + ".ztyp"));
        std::error_code ec;
        if (sha256File(m.file) != m.entry.hash) {
            why = "the cached mesh changed after validation";
            return {};
        }
        if (std::ifstream receipt(dir / ".ok"); receipt) {
            std::string expected;
            if (std::all_of(files.begin(), files.end(), [&](const auto &f) {
                    return (receipt >> expected) && content::validHash(expected) && sha256File(f) == expected;
                })) return files;
        }
        std::filesystem::path dr, typ;
        std::string drWords, typWords;
        if (!donor(std::string(d->drawable), dr, drWords, why) || (!replace && !donor(std::string(d->types), typ, typWords, why))) return {};
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
        auto wide = [](const std::string &ascii) { return std::wstring(ascii.begin(), ascii.end()); };
        std::vector<std::wstring> args{L"prop", L"--sxm", m.file.wstring(), L"--donor-dr", dr.wstring(), L"--dr-flags", wide(drWords),
                                       L"--donor-model", wide(m.entry.donor), L"--out-dir", dir.wstring()};
        if (replace) args.push_back(L"--replace");
        else args.insert(args.end(), {L"--name", wide(m.entry.target), L"--donor-typ", typ.wstring(), L"--typ-flags", wide(typWords)});
        std::string out;
        if (!run(args, out)) {
            why = "sixm-compile: " + out.substr(0, 300);
            std::filesystem::remove_all(dir, ec);
            return {};
        }
        std::ofstream receipt(dir / ".ok");
        for (const auto &f : files) receipt << sha256File(f) << "\n";
        return files;
    }

    // Puts a built file into the session folder under `name`. A file the game was already given (listed in the session
    // folder's list) is never written over: the game may stream from it at any time. If its bytes differ, the old one
    // stays listed and the new version waits for a game restart ("sticky"). Returns the hash listed, or "".
    std::string place(const std::filesystem::path &built, const std::string &name, std::string &why, bool &sticky) {
        sticky = false;
        const auto have = sha256File(built);
        if (have.empty()) {
            why = "the built file cannot be read";
            return {};
        }
        if (const auto it = given_.find(name); it != given_.end()) {
            if (sha256File(session_ / name) != it->second) {
                why = "the staged file changed, restart the game";
                return {};
            }
            if (it->second == have) return have;
            sticky = true;
            return it->second;
        }
        std::error_code ec;
        const auto to = session_ / name;
        if (std::filesystem::exists(to, ec)) {
            if (sha256File(to) == have) return have;
            why = "another version is still registered, restart the game";
            return {};
        }
        const auto tmp = session_ / (name + ".part");
        std::filesystem::copy_file(built, tmp, std::filesystem::copy_options::overwrite_existing, ec);
        if (!ec) std::filesystem::rename(tmp, to, ec);
        if (ec || sha256File(to) != have) {
            why = "the session folder could not be written";
            return {};
        }
        return have;
    }

    void build(std::vector<StreamFetcher::Ready> ready) {
        // What this game was already given (an earlier visit of this run, or a client started again).
        given_.clear();
        if (std::ifstream in(session_ / "session.txt", std::ios::binary); in) {
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            std::string err;
            if (const auto old = larp::stream::parseSession(text, err))
                for (const auto &f : *old) given_[f.name] = f.hash;
        }
        std::map<std::string, std::vector<StreamFetcher::Ready>> dictionaries, replacements;
        std::vector<StreamFetcher::Ready> models;
        std::size_t later = 0;  // kinds this SixM does not build (none at present)
        for (auto &r : ready) {
            if (r.entry.target.starts_with(ownModelPrefix)) {
                say("{\"event\":\"stream_build\",\"target\":\"" + jsonEscape(r.entry.target) + "\",\"state\":\"failed\",\"error\":\"this name is SixM's own\"}");
                continue;
            }
            if (r.entry.kind == stream::Kind::texture && r.entry.mode == stream::Mode::add) dictionaries[r.entry.target].push_back(r);
            else if (r.entry.kind == stream::Kind::texture) replacements[r.entry.target].push_back(r);
            else if (r.entry.kind == stream::Kind::model) models.push_back(r);
            else if (r.entry.kind != stream::Kind::sound && r.entry.kind != stream::Kind::texture) ++later;
        }
        std::vector<larp::stream::SessionFile> list;
        // SixM's own models (client/own_models.hpp) were there before the server's files and stay, whatever it offers.
        // No server can offer such a name (stream::protectedName; refused here too).
        for (const auto &[name, hash] : given_)
            if (name.starts_with(ownModelPrefix)) list.push_back({hash, false, name});
        std::error_code ec;
        std::filesystem::create_directories(session_, ec);
        for (auto &[name, textures] : replacements)  // stock dictionaries: listed after new ones, built the same way
            dictionaries["\x01" + name] = std::move(textures);
        for (auto &[listed, textures] : dictionaries) {
            const bool replace = listed[0] == '\x01';
            const std::string name = replace ? listed.substr(1) : listed;
            std::sort(textures.begin(), textures.end(), [](const auto &a, const auto &b) { return a.entry.name < b.entry.name; });
            std::string why;
            const StockDictionary *stock = replace ? findStockDictionary(name) : nullptr;
            if (replace && !stock) {
                say("{\"event\":\"stream_build\",\"target\":\"" + jsonEscape(name) + "\",\"kind\":\"texture\",\"state\":\"failed\",\"error\":\"this SixM "
                    "does not replace textures of " + jsonEscape(name) + " yet\"}");
                continue;
            }
            const auto built = dictionary(name, textures, why, stock);
            if (built.empty()) {
                say("{\"event\":\"stream_build\",\"target\":\"" + jsonEscape(name) + "\",\"kind\":\"texture\",\"state\":\"failed\",\"error\":\"" +
                    jsonEscape(why) + "\"}");
                continue;
            }
            const auto file = name + ".ztd";
            bool sticky = false;
            const auto hash = place(built, file, why, sticky);
            if (hash.empty()) {
                say("{\"event\":\"stream_build\",\"target\":\"" + jsonEscape(name) + "\",\"kind\":\"texture\",\"state\":\"failed\",\"error\":\"" +
                    jsonEscape(why) + "\"}");
                continue;
            }
            list.push_back({hash, replace, file});
            say("{\"event\":\"stream_build\",\"target\":\"" + jsonEscape(name) + "\",\"kind\":\"texture\",\"mode\":\"" + (replace ? "replace" : "add") + "\",\"state\":\"" +
                (sticky ? "sticky\",\"error\":\"the game already has the old version: a new one shows after a game restart" : "ready") +
                "\",\"textures\":" + std::to_string(textures.size()) + ",\"file\":\"" + jsonEscape(file) + "\"}");
        }
        for (const auto &m : models) {
            std::string why;
            const auto built = model(m, why);
            if (built.empty()) {
                say("{\"event\":\"stream_build\",\"target\":\"" + jsonEscape(m.entry.target) + "\",\"kind\":\"model\",\"state\":\"failed\",\"error\":\"" +
                    jsonEscape(why) + "\"}");
                continue;
            }
            bool ok = true, sticky = false;
            std::vector<larp::stream::SessionFile> files;
            for (const auto &b : built) {
                bool s = false;
                const auto hash = place(b, b.filename().string(), why, s);
                ok = ok && !hash.empty();
                sticky = sticky || s;
                files.push_back({hash, m.entry.mode == stream::Mode::replace, b.filename().string()});
            }
            if (!ok) {
                say("{\"event\":\"stream_build\",\"target\":\"" + jsonEscape(m.entry.target) + "\",\"kind\":\"model\",\"state\":\"failed\",\"error\":\"" +
                    jsonEscape(why) + "\"}");
                continue;
            }
            list.insert(list.end(), files.begin(), files.end());
            say("{\"event\":\"stream_build\",\"target\":\"" + jsonEscape(m.entry.target) + "\",\"kind\":\"model\",\"state\":\"" +
                (sticky ? "sticky\",\"error\":\"the game already has the old version: a new one shows after a game restart" : "ready") +
                "\",\"donor\":\"" + jsonEscape(m.entry.donor) + "\",\"files\":" + std::to_string(files.size()) + "}");
        }
        if (later)
            say("{\"event\":\"stream_build\",\"kind\":\"later\",\"files\":" + std::to_string(later) +
                ",\"state\":\"not_built\",\"error\":\"this kind of file needs a newer SixM\"}");
        // Files the game was given that the new offer no longer has stay in the folder (never deleted while the game runs)
        // but leave the list: the game keeps what it registered until it restarts.
        // session.txt last, whole: the game module reads it when it changes.
        const auto tmp = session_ / "session.txt.part";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            out << larp::stream::writeSession(list);
            out.close();
            if (!out) throw std::runtime_error("Cannot write stream session");
        }
        std::filesystem::rename(tmp, session_ / "session.txt", ec);
        if (ec) throw std::runtime_error("Cannot publish stream session");
        say("{\"event\":\"stream_session\",\"files\":" + std::to_string(list.size()) + ",\"folder\":\"" + jsonEscape(session_.generic_string()) + "\"}");
    }

    std::filesystem::path session_;
    std::map<std::string, std::string> given_;  // file name -> hash the game was given (worker thread only)
    std::thread worker_;
    std::atomic<bool> busy_{false};
    bool pending_ = false;
    std::vector<StreamFetcher::Ready> again_;
    std::mutex mutex_;
    std::vector<std::string> lines_;
};

} // namespace sixm::client
