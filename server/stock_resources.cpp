#include "server/stock_resources.hpp"
#include "shared/content_rules.hpp"

#include <msix/scripting/scripting.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace sixm::stock {
namespace fs = std::filesystem;
namespace scr = msix::script;

namespace {
constexpr std::size_t maxFiles = 2000, backupsKept = 5;
constexpr std::uintmax_t maxFile = 64u << 20;

fs::path &packageFolder() {
    static fs::path p;
    return p;
}

std::string read(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + file.string());
    return {std::istreambuf_iterator<char>(in), {}};
}

/// Every regular file of a folder: relative path with '/', and its hash. Throws on a link or anything it cannot read, so
/// an unusual folder is never replaced.
std::map<std::string, std::string> files(const fs::path &dir) {
    std::map<std::string, std::string> out;
    for (const auto &e : fs::recursive_directory_iterator(dir)) {
        if (e.is_symlink()) throw std::runtime_error(e.path().string() + " is a link");
        if (e.is_directory()) continue;
        if (!e.is_regular_file() || e.file_size() > maxFile || out.size() >= maxFiles)
            throw std::runtime_error(e.path().string() + " is not an ordinary resource file");
        const auto rel = fs::relative(e.path(), dir).generic_u8string();
        out[std::string(rel.begin(), rel.end())] = digest(read(e.path()));
    }
    return out;
}

fs::path relativePath(const std::string &p) { return fs::path(std::u8string(p.begin(), p.end())); }

std::string stamp() {
    return std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

/// backups/resources/state.txt: what an interrupted or failed update needs to know at the next start.
struct State {
    struct Pending {
        std::string folder;  ///< backups/resources/<folder>/<id> is the old version
        int starts = 0;      ///< starts since the replacement that did not get as far as finish()
    };
    std::map<std::string, Pending> pending;     ///< replaced, and has not started once yet
    std::map<std::string, std::string> failed;  ///< id: the version and gameplay.toml it did not start with
    std::map<std::string, std::string> base;    ///< id: the package's version the installed files are, or were edited from
    std::set<std::string> ran;                  ///< ran at the end of the last start
    bool known = false;                         ///< a start with this list was here before
};
fs::path backupsOf(const Rules &r) { return r.dataDir / "backups" / "resources"; }

State readState(const Rules &r) {
    State s;
    std::ifstream in(backupsOf(r) / "state.txt", std::ios::binary);
    s.known = bool(in);
    for (std::string line; std::getline(in, line);) {
        std::istringstream words(line);
        std::string kind, id, value;
        int n = 0;
        words >> kind >> id >> value >> n;
        if (id.empty()) continue;
        if (kind == "pending" && !value.empty()) s.pending[id] = {value, n};
        else if (kind == "failed") s.failed[id] = value;
        else if (kind == "base") s.base[id] = value;
        else if (kind == "ran") s.ran.insert(id);
    }
    return s;
}

void writeState(const Rules &r, const State &s) {
    fs::create_directories(backupsOf(r));
    const fs::path file = backupsOf(r) / "state.txt", next = backupsOf(r) / "state.new";
    {
        std::ofstream out(next, std::ios::binary | std::ios::trunc);
        for (const auto &[id, p] : s.pending) out << "pending " << id << ' ' << p.folder << ' ' << p.starts << '\n';
        for (const auto &[id, key] : s.failed) out << "failed " << id << ' ' << key << '\n';
        for (const auto &[id, hash] : s.base) out << "base " << id << ' ' << hash << '\n';
        for (const auto &id : s.ran) out << "ran " << id << '\n';
        if (!out.flush()) throw std::runtime_error("cannot write " + next.string());
    }
    fs::rename(next, file);
}

fs::path stagedOf(const Rules &r, const std::string &id) { return r.dataDir / "backups" / (".next-" + id); }

std::string hashOf(const std::map<std::string, std::string> &files) {
    std::string all;
    for (const auto &[path, hash] : files) all += hash + ' ' + path + '\n';
    return content::sha256Hex(all);
}
std::string triedKey(const Rules &r, const std::string &packageHash) { return content::sha256Hex(packageHash + r.settings); }

/// Puts the staged folders in the place of the installed ones, all or none. The old ones go to one folder of
/// backups/resources, so one update is undone by copying one folder back; the newest five are kept.
void swapIn(const Rules &r, State &state, const std::vector<std::string> &ids) {
    const std::string folder = stamp();
    const fs::path old = backupsOf(r) / folder;
    fs::create_directories(old);
    const State before = state;
    for (const auto &id : ids) state.pending[id] = {folder, 0};
    writeState(r, state);
    std::vector<std::string> done;
    try {
        for (const auto &id : ids) {
            fs::rename(r.resources / id, old / id);
            done.push_back(id);
            fs::rename(stagedOf(r, id), r.resources / id);
        }
    } catch (const std::exception &) {
        std::error_code ec;
        const State during = std::exchange(state, before);
        for (const auto &id : done) {
            if (fs::exists(r.resources / id, ec)) fs::rename(r.resources / id, stagedOf(r, id), ec);
            fs::rename(old / id, r.resources / id, ec);
            if (ec) state.pending[id] = during.pending.at(id);  // still in the backups: recover() brings it back at the next start
        }
        for (const auto &id : ids) fs::remove_all(stagedOf(r, id), ec);
        fs::remove(old, ec);  // only when it is empty
        writeState(r, state);
        throw;
    }
    std::error_code ec;
    std::vector<fs::path> mine;
    for (const auto &e : fs::directory_iterator(backupsOf(r), ec))
        if (e.is_directory() && e.path().filename().string().find_first_not_of("0123456789") == std::string::npos) mine.push_back(e.path());
    std::sort(mine.begin(), mine.end());
    for (std::size_t i = 0; i + backupsKept < mine.size(); ++i) fs::remove_all(mine[i], ec);
}

/// The old folder of one resource back in its place. The replaced one goes away. When somebody edited it, it is kept in
/// backups/resources/edited-<time>, which is never deleted, and the answer is the sentence that says so.
std::string swapBack(const Rules &r, const std::string &id, const fs::path &old) {
    std::error_code ec;
    if (!fs::is_directory(old, ec)) throw std::runtime_error(old.string() + " is gone");
    std::string note;
    if (fs::exists(r.resources / id, ec)) {
        const fs::path from = packaged(r.package, id);
        const bool edited = from.empty() || !compare(r.resources / id, from, id, readKnown(r.package)).edited.empty();
        fs::path aside = stagedOf(r, id);
        if (edited) {
            fs::create_directories(aside = backupsOf(r) / ("edited-" + stamp()));
            aside /= id;
            note = id + ": the version from before the update is back. The folder you edited after the update is in " + aside.string();
        }
        fs::remove_all(aside);
        fs::rename(r.resources / id, aside);
    }
    fs::rename(old, r.resources / id);
    fs::remove(old.parent_path(), ec);
    fs::remove_all(stagedOf(r, id), ec);
    return note;
}

/// What a killed server left: a resource between two folders gets its old one back, half-made folders go.
void recover(const Rules &r, State &state) {
    std::error_code ec;
    bool changed = false;
    for (auto it = state.pending.begin(); it != state.pending.end();) {
        const fs::path old = backupsOf(r) / it->second.folder / it->first;
        if (!fs::exists(r.resources / it->first, ec) && fs::is_directory(old, ec)) fs::rename(old, r.resources / it->first);
        if (fs::is_directory(old, ec)) ++it;
        else it = state.pending.erase(it), changed = true;
    }
    for (const auto &e : fs::directory_iterator(r.dataDir / "backups", ec))
        if (e.path().filename().string().starts_with(".next-")) fs::remove_all(e.path(), ec);
    if (changed) writeState(r, state);
}

/// A new folder next to the backups: the package's files, with the owner's edited ones over them.
void stage(const Rules &r, const fs::path &from, const std::string &id, const std::vector<std::string> &edited) {
    const fs::path next = stagedOf(r, id), installed = r.resources / id;
    fs::remove_all(next);
    fs::create_directories(next.parent_path());
    fs::copy(from, next, fs::copy_options::recursive);
    for (const auto &f : edited) {
        fs::create_directories((next / relativePath(f)).parent_path());
        fs::copy_file(installed / relativePath(f), next / relativePath(f), fs::copy_options::overwrite_existing);
    }
    // The package may belong to root and be read-only; the server's own copy is the server's to change.
    for (const auto &e : fs::recursive_directory_iterator(next)) fs::permissions(e.path(), fs::perms::owner_write, fs::perm_options::add);
    fs::permissions(next, fs::perms::owner_write, fs::perm_options::add);
}

bool plainId(const std::string &id) {
    return !id.empty() && id.size() <= 64 && id.front() != '.' && id.find("..") == std::string::npos &&
           id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789._-") == std::string::npos;
}

/// The permissions a resource asks for and gameplay.toml does not grant.
std::vector<std::string> notGranted(const Rules &r, const scr::ResourceManifest &m) {
    std::vector<std::string> out;
    const auto &base = scr::baseline_permissions();
    const auto mine = r.grants.find(m.id);
    for (const auto &p : m.permissions)
        if (std::find(base.begin(), base.end(), p) == base.end() &&
            (mine == r.grants.end() || std::find(mine->second.begin(), mine->second.end(), p) == mine->second.end()))
            out.push_back(p);
    return out;
}

std::string grantText(const std::string &id, const std::vector<std::string> &missing) {
    std::string names;
    for (const auto &p : missing) names += (names.empty() ? "\"" : ", \"") + p + "\"";
    return "it needs " + std::string(missing.size() == 1 ? "a permission" : "permissions") + " your gameplay.toml does not grant. Under [grants], add " + names +
           " to the list \"" + id + "\" = [...], then restart the server";
}

std::optional<scr::ResourceManifest> manifest(const fs::path &dir) {
    if (auto m = scr::load_manifest(dir)) return std::move(m).value();
    return {};
}

std::string joined(const std::vector<std::string> &v) {
    std::string s;
    for (std::size_t i = 0; i < v.size() && i < 8; ++i) s += (i ? ", " : "") + v[i];
    return v.size() > 8 ? s + " and " + std::to_string(v.size() - 8) + " more" : s;
}
} // namespace

void setPackage(fs::path folder) { packageFolder() = std::move(folder); }
const fs::path &package() { return packageFolder(); }

std::string digest(const std::string &bytes) {
    std::string plain;
    plain.reserve(bytes.size());
    for (std::size_t i = 0; i < bytes.size(); ++i)
        if (bytes[i] != '\r' || i + 1 == bytes.size() || bytes[i + 1] != '\n') plain += bytes[i];
    return content::sha256Hex(plain);
}

Known readKnown(const fs::path &package) {
    Known known;
    std::ifstream in(package / "presets" / "stock-resources.txt", std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() > 65 && line[64] == ' ') known.emplace(line.substr(0, 64), line.substr(65));
    }
    return known;
}

fs::path packaged(const fs::path &package, const std::string &id) {
    if (package.empty() || !plainId(id)) return {};
    std::error_code ec;
    for (const fs::path &p : {package / "presets" / "freeroam" / "resources" / id, package / "optional" / "roleplay" / id})
        if (fs::is_regular_file(p / "resource.toml", ec)) return p;
    return {};
}

std::string shown(const fs::path &path) {
    const auto s = path.u8string();
    return {s.begin(), s.end()};
}

std::vector<std::string> addMissing(const Rules &r, const std::vector<std::string> &start, std::vector<std::string> &problems) {
    std::error_code ec;
    std::vector<std::string> added;
    if (r.package.empty()) return added;
    for (const auto &id : start) {
        if (!plainId(id) || !fs::is_regular_file(r.package / "optional" / "roleplay" / id / "resource.toml", ec)) continue;
        // One of them is there: this server was set up for the mode before, and what is missing its owner took out.
        if (fs::exists(fs::symlink_status(r.resources / id, ec))) return {};
        added.push_back(id);
    }
    try {
        for (const auto &id : added) stage(r, r.package / "optional" / "roleplay" / id, id, {});
        fs::create_directories(r.resources);
        for (const auto &id : added) fs::rename(stagedOf(r, id), r.resources / id);
    } catch (const std::exception &e) {
        problems.push_back(e.what());
        for (const auto &id : added) {  // all or nothing: the next start tries again
            fs::remove_all(stagedOf(r, id), ec);
            fs::remove_all(r.resources / id, ec);
        }
        added.clear();
    }
    return added;
}

namespace {
/// Every resource the packages before 0.2.46 had. A server without one of these had it and took it out (or is older still:
/// the log then says what to copy). Never add to this list: later ones are remembered in stock.txt.
constexpr std::string_view shippedBefore[] = {
    "gameplay.apartments", "gameplay.characters", "gameplay.lifecycle", "gameplay.shops", "online.activities", "online.bank", "online.chat",
    "online.creator", "online.dealer", "online.freeroam", "online.furniture", "online.garage", "online.homes", "online.jobs.taxi",
    "online.minigolf", "online.missions", "online.pool", "online.progression", "online.property", "online.races", "online.robberies",
    "online.sessions", "online.social", "online.street", "roleplay.chat", "roleplay.core", "roleplay.jobs", "vehicles.freeroam"};

/// backups/resources/stock.txt: the newer ones this server has had, one id a line.
std::set<std::string> readHad(const Rules &r) {
    std::set<std::string> had;
    std::ifstream in(backupsOf(r) / "stock.txt", std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (plainId(line)) had.insert(line);
    }
    return had;
}
void writeHad(const Rules &r, const std::set<std::string> &had) {
    fs::create_directories(backupsOf(r));
    const fs::path file = backupsOf(r) / "stock.txt", next = backupsOf(r) / "stock.new";
    {
        std::ofstream out(next, std::ios::binary | std::ios::trunc);
        for (const auto &id : had) out << id << '\n';
        if (!out.flush()) throw std::runtime_error("cannot write " + next.string());
    }
    fs::rename(next, file);
}
} // namespace

namespace {
/// An installed resource, and what the package has for it.
struct Entry {
    fs::path from;
    Compared files;
    std::string packageHash;
    std::optional<scr::ResourceManifest> have, next;
    bool update = false;
    std::string reason, root;  // why it stays; root: the resource it waits for
};

/// Everything installed. One whose new version two starts did not get through counts as its old version already: run()
/// puts that back.
std::map<std::string, Entry> survey(const Rules &r, const Known &known, const State &state, std::vector<std::string> &problems) {
    std::map<std::string, Entry> all;
    std::error_code ec;
    for (const auto &d : fs::directory_iterator(r.resources, ec)) {
        if (d.is_symlink() || !d.is_directory()) continue;
        const std::string id = d.path().filename().string();
        const auto pending = state.pending.find(id);
        const bool goesBack = pending != state.pending.end() && pending->second.starts >= 2;
        const fs::path dir = goesBack ? backupsOf(r) / pending->second.folder / id : d.path();
        Entry e;
        e.have = manifest(dir);
        if (e.from = packaged(r.package, id); !e.from.empty()) {
            try {
                e.files = compare(dir, e.from, id, known);
                e.packageHash = hashOf(files(e.from));
                e.next = manifest(e.from);
                e.update = !goesBack && e.files.edited.empty() && !e.files.behind.empty() && e.next;
            } catch (const std::exception &x) {
                problems.push_back(id + ": " + x.what());
                e = {{}, {}, {}, std::move(e.have), {}, false, {}, {}};
            }
        }
        all.emplace(id, std::move(e));
    }
    return all;
}

/// The key of State::failed for resources that wait for a change in any of the package's resources, or in gameplay.toml.
std::string anyChange(const Rules &r, const std::map<std::string, Entry> &all) {
    std::map<std::string, std::string> packageHashes;
    for (const auto &[id, e] : all)
        if (!e.packageHash.empty()) packageHashes[id] = e.packageHash;
    return triedKey(r, hashOf(packageHashes));
}

/// Which of them can run here: clears `update` of the others and says why.
void decide(const Rules &r, const State &state, std::map<std::string, Entry> &all) {
    const std::string any = anyChange(r, all);
    // One that stays keeps everything that depends on it, so repeat until nothing changes.
    const auto hold = [](Entry &e, std::string reason, std::string root = {}) { e.update = false, e.reason = std::move(reason), e.root = std::move(root); };
    const auto triedBefore = [&](const std::string &id) {
        const auto e = all.find(id);
        const auto f = state.failed.find(id);
        return e != all.end() && f != state.failed.end() && (f->second == triedKey(r, e->second.packageHash) || f->second == any);
    };
    for (auto &[id, e] : all) {
        if (!e.update) continue;
        if (const auto missing = notGranted(r, *e.next); !missing.empty()) hold(e, grantText(id, missing));
        else if (triedBefore(id) && std::none_of(e.next->dependencies.begin(), e.next->dependencies.end(), [&](const auto &need) { return triedBefore(need.id); }))
            hold(e, "the update to it did not work on this server and was undone. It is tried again when gameplay.toml or the server version changes");
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (auto &[id, e] : all) {
            const auto &m = e.update ? e.next : e.have;
            if (!m) continue;
            for (const auto &need : m->dependencies) {
                const auto d = all.find(need.id);
                if (!e.update) {  // it stays: what it needs may only move to a version it takes
                    if (d != all.end() && d->second.update && d->second.have && need.requirement.matches(d->second.have->version) &&
                        !need.requirement.matches(d->second.next->version)) {
                        hold(d->second, id + ", which stays as it is, needs " + need.id + " " + need.requirement.text());
                        changed = true;
                    }
                    continue;
                }
                if (d == all.end())
                    hold(e, "it needs the resource " + need.id + ", which is not installed. Copy its folder from the server package to resources" +
                                (packaged(r.package, need.id).empty() ? "" : ": " + packaged(r.package, need.id).string()));
                else if (Entry &on = d->second; !on.update && !on.files.behind.empty())
                    hold(e, "it goes together with " + need.id, on.root.empty() ? need.id : on.root);
                else if (const auto &version = on.update ? on.next : on.have; !version || !need.requirement.matches(version->version))
                    hold(e, "it needs " + need.id + " " + need.requirement.text() + (version ? ", and " + version->version.to_string() + " is installed" : ""));
                else continue;
                changed = true;
                break;
            }
        }
    }
}
} // namespace

NewOnes addNew(const Rules &r, const std::vector<std::string> &start, const std::string &refuse) {
    NewOnes out;
    std::error_code ec;
    if (r.package.empty()) return out;
    const std::set<std::string> before = readHad(r);
    std::set<std::string> had = before, installed;
    std::map<std::string, scr::ResourceManifest> here, coming;  // by id
    for (const auto &d : fs::directory_iterator(r.resources, ec)) {
        installed.insert(d.path().filename().string());
        if (auto m = manifest(d.path())) installed.insert(m->id), here.emplace(m->id, std::move(*m));
    }
    for (const auto &id : start) {
        if (std::find(std::begin(shippedBefore), std::end(shippedBefore), id) != std::end(shippedBefore)) continue;
        const fs::path from = packaged(r.package, id);
        if (from.empty()) continue;
        if (installed.contains(id)) had.insert(id);
        else if (!had.contains(id))
            if (auto m = manifest(from)) coming.emplace(id, std::move(*m));
    }
    const auto leave = [&](const std::string &id, const std::string &why) { out.left[id] = why; };
    for (auto it = coming.begin(); it != coming.end();) {
        const auto missing = notGranted(r, it->second);
        if (refuse.empty() && missing.empty()) { ++it; continue; }
        leave(it->first, refuse.empty() ? grantText(it->first, missing)
                                        : refuse + ". To have it, copy the folder " + shown(packaged(r.package, it->first)) + " to resources" +
                                              (missing.empty() ? ", then restart the server" : "; " + grantText(it->first, missing)));
        it = coming.erase(it);
    }
    // What each one depends on, in the version this start leaves it at: run() comes next and decides the same way, so a
    // version that stays out (its grant, an edited file, tried before) does not count.
    std::map<std::string, Entry> installedNow;
    std::vector<std::string> unread;  // run() names them
    const State state = readState(r);
    if (!coming.empty()) installedNow = survey(r, readKnown(r.package), state, unread);
    while (!coming.empty()) {
        auto all = installedNow;
        for (const auto &[id, m] : coming) all[id].have = m;
        decide(r, state, all);
        std::string drop;
        for (const auto &[id, m] : coming) {
            for (const auto &need : m.dependencies) {
                const auto h = here.find(need.id);  // an owner's folder may have another name than its id
                const auto d = all.find(need.id);
                const scr::ResourceManifest *is = d != all.end() && d->second.have ? &*(d->second.update ? d->second.next : d->second.have)
                                                  : h != here.end()               ? &h->second
                                                                                  : nullptr;
                if (is && need.requirement.matches(is->version)) continue;
                leave(id, "it needs " + need.id + " " + need.requirement.text() + (is ? ", and " + is->version.to_string() + " is installed" : ", which is not here"));
                drop = id;
                break;
            }
            if (!drop.empty()) break;
        }
        if (drop.empty()) break;
        coming.erase(drop);
    }
    for (const auto &[id, m] : coming) try {
            stage(r, packaged(r.package, id), id, {});
            fs::create_directories(r.resources);
            fs::rename(stagedOf(r, id), r.resources / id);
            had.insert(id);
            out.added.push_back(id);
        } catch (const std::exception &e) {
            fs::remove_all(stagedOf(r, id), ec);
            leave(id, e.what());
        }
    try {
        if (had != before) writeHad(r, had);
    } catch (const std::exception &e) {
        out.problems.push_back(e.what());
    }
    return out;
}

std::vector<std::string> notHere(const Rules &r) {
    std::vector<std::string> ids;
    if (r.package.empty()) return ids;
    std::error_code ec;
    std::set<std::string> installed;
    for (const auto &d : fs::directory_iterator(r.resources, ec)) {
        installed.insert(d.path().filename().string());
        if (const auto m = manifest(d.path())) installed.insert(m->id);
    }
    const std::set<std::string> before = readHad(r);
    std::set<std::string> had = before;
    for (const auto &d : fs::directory_iterator(r.package / "presets" / "freeroam" / "resources", ec)) {
        const std::string id = d.path().filename().string();
        if (std::find(std::begin(shippedBefore), std::end(shippedBefore), id) != std::end(shippedBefore) || packaged(r.package, id).empty()) continue;
        if (installed.contains(id)) had.insert(id);
        else if (!had.contains(id)) ids.push_back(id);
    }
    std::sort(ids.begin(), ids.end());
    std::string version, named;
    {
        std::ifstream in(r.package / "VERSION");
        in >> version;
        std::ifstream last(backupsOf(r) / "named.txt");
        last >> named;
    }
    if (version.empty()) version = "unknown";
    try {
        if (had != before) writeHad(r, had);
        if (ids.empty()) return ids;
        if (named == version) return {};
        fs::create_directories(backupsOf(r));
        std::ofstream(backupsOf(r) / "named.txt", std::ios::trunc) << version << '\n';
    } catch (const std::exception &) {  // a folder it cannot write: the line comes again at the next start
    }
    return ids;
}

Compared compare(const fs::path &installed, const fs::path &from, const std::string &id, const Known &known) {
    Compared c{id, {}, {}};
    const auto mine = files(installed), theirs = files(from);
    for (const auto &[path, hash] : mine) {
        const auto t = theirs.find(path);
        if (t != theirs.end() && t->second == hash) continue;
        (known.contains({hash, id + "/" + path}) ? c.behind : c.edited).push_back(path);
    }
    for (const auto &[path, hash] : theirs)
        if (!mine.contains(path)) c.behind.push_back(path);
    return c;
}

std::string repair(const Rules &r) {
    std::error_code ec;
    if (!fs::exists(r.dataDir / "backups", ec)) return {};
    try {
        State state = readState(r);
        recover(r, state);
    } catch (const std::exception &e) {
        return e.what();
    }
    return {};
}

Report Refresh::run() {
    Report report;
    if (r_.package.empty()) return report;
    const Known known = readKnown(r_.package);
    if (known.empty()) return report;
    State state;
    std::vector<std::string> gaveUp;
    try {
        state = readState(r_);
        recover(r_, state);
        // Replaced, and two starts did not get as far as finish(): the old version, before it keeps the server down.
        for (auto &[id, p] : std::map(state.pending)) {
            if (p.starts < 2) {
                ++state.pending[id].starts;
                continue;
            }
            if (const auto note = swapBack(r_, id, backupsOf(r_) / p.folder / id); !note.empty()) report.problems.push_back(note);
            gaveUp.push_back(id);
            state.pending.erase(id);
        }
        if (!state.pending.empty() || !state.failed.empty()) writeState(r_, state);
    } catch (const std::exception &e) {
        report.problems.push_back(e.what());
        return report;
    }

    std::map<std::string, Entry> all = survey(r_, known, state, report.problems);

    // A start that never ended does not say which resource was at fault. All that went back wait for the same thing: a change
    // in any of the package's resources, or in gameplay.toml.
    if (!gaveUp.empty()) {
        for (const auto &id : gaveUp) state.failed[id] = anyChange(r_, all);
        try {
            writeState(r_, state);
        } catch (const std::exception &x) {
            report.problems.push_back(x.what());
        }
    }
    decide(r_, state, all);

    std::error_code ec;
    std::vector<std::string> ids;
    try {
        for (const auto &[id, e] : all)
            if (e.update) stage(r_, e.from, id, {}), ids.push_back(id);
        if (!ids.empty()) swapIn(r_, state, ids);
        report.updated = ids;
        for (const auto &[id, e] : all)
            if (!e.from.empty() && e.files.edited.empty() && (e.update || e.files.behind.empty())) state.base[id] = e.packageHash;
        writeState(r_, state);
    } catch (const std::exception &x) {
        report.problems.push_back(std::string("no resource was updated: ") + x.what());
        for (const auto &id : ids) fs::remove_all(stagedOf(r_, id), ec);
    }

    // What stays, and what the owner can do about it.
    const auto version = [](const std::optional<scr::ResourceManifest> &m) { return m ? m->version.to_string() : std::string("?"); };
    for (const auto &[id, e] : all) {
        std::vector<std::string> waiting;
        for (const auto &[other, o] : all)
            if (o.root == id) waiting.push_back(other);
        if (!e.files.edited.empty()) {
            Kept k{e.files, {}, waiting};
            if (!e.files.behind.empty())
                k.message = id + " has older files than this server version. It was not updated because you edited " + joined(e.files.edited) +
                            ". To update the other files and keep yours: resource update " + id;
            else {
                // Only edited files differ. Newer in the package, when that is not the version they were edited from; without
                // a record of it, when more than one version of such a file was ever shipped.
                std::vector<std::string> shipped;
                for (const auto &f : e.files.edited)
                    if (const std::size_t n = std::size_t(std::count_if(known.begin(), known.end(), [&](const auto &file) { return file.second == id + "/" + f; })); n > 1)
                        shipped.push_back(f);
                const auto base = state.base.find(id);
                if (shipped.empty() || (base != state.base.end() && base->second == e.packageHash)) continue;
                k.message = id + ": you edited " + joined(shipped) + ", and this server version " + (base != state.base.end() ? "has" : "may have") +
                            " a newer one. Yours stays. Compare it with " + e.from.string() + ", then: resource update " + id;
            }
            report.edited.push_back(std::move(k));
        } else if (!e.reason.empty() && e.root.empty())
            report.held.push_back({id, version(e.have), version(e.next), e.reason, waiting});
    }
    return report;
}

std::vector<Refresh::Failure> Refresh::failures(const std::vector<Started> &now) const {
    const State state = readState(r_);
    std::map<std::string, const Started *> all;
    for (const auto &s : now) all[s.id] = &s;
    std::vector<Failure> out;
    for (const auto &s : now) {
        // One that did not run at the end of the last start either is not the update's doing.
        if (s.running || s.error.empty() || (!state.ran.empty() && !state.ran.contains(s.id))) continue;
        Failure f{s.id, {}};
        std::vector<std::string> uses{s.id};  // it and everything it depends on
        for (std::size_t i = 0; i < uses.size(); ++i) {
            if (state.pending.contains(uses[i]) || returned_.contains(uses[i])) f.replaced.insert(uses[i]);
            if (const auto it = all.find(uses[i]); it != all.end())
                for (const auto &n : it->second->needs)
                    if (std::find(uses.begin(), uses.end(), n) == uses.end()) uses.push_back(n);
        }
        if (!f.replaced.empty()) out.push_back(std::move(f));
    }
    return out;
}

std::vector<std::string> Refresh::check(const std::vector<Started> &now) {
    const State state = readState(r_);
    const auto failed = failures(now);
    if (round_ == 0) failures_ = failed.size();
    if (state.pending.empty() || failed.empty() || round_ >= 2) return {};
    std::set<std::string> back;
    if (round_++ == 0) {
        // The resource itself when it was replaced, otherwise the replaced ones it depends on...
        for (const auto &f : failed)
            if (state.pending.contains(f.id)) back.insert(f.id);
            else back.insert(f.replaced.begin(), f.replaced.end());
        // ... and the replaced ones that depend on them.
        for (std::size_t before = 0; before != back.size();) {
            before = back.size();
            for (const auto &s : now)
                if (state.pending.contains(s.id) && std::any_of(s.needs.begin(), s.needs.end(), [&](const auto &n) { return back.contains(n); }))
                    back.insert(s.id);
        }
    } else  // that was not enough: every one of them
        for (const auto &[id, p] : state.pending) back.insert(id);
    return {back.begin(), back.end()};
}

std::vector<std::string> Refresh::putBack(const std::vector<std::string> &ids) {
    std::vector<std::string> problems;
    State state = readState(r_);
    for (const auto &id : ids) {
        try {
            const auto p = state.pending.find(id);
            if (p == state.pending.end()) continue;
            if (const auto note = swapBack(r_, id, backupsOf(r_) / p->second.folder / id); !note.empty()) notes_.push_back(note);
            state.pending.erase(p);
            state.base.erase(id);
            returned_.insert(id);
            writeState(r_, state);
        } catch (const std::exception &e) {
            problems.push_back(id + ": " + e.what());
        }
    }
    return problems;
}

void Refresh::finish(const std::vector<Started> &now) {
    if (r_.package.empty()) return;
    State state = readState(r_);
    if (failures(now).size() < failures_) {  // otherwise the old version did not help either: the update was not the reason
        std::map<std::string, const Started *> all;
        for (const auto &s : now) all[s.id] = &s;
        for (const auto &id : returned_) {
            // One that went back with something it depends on was not at fault. It waits for that one, and comes with it.
            std::vector<std::string> uses{id};
            for (std::size_t i = 0; i < uses.size(); ++i)
                if (const auto it = all.find(uses[i]); it != all.end())
                    for (const auto &n : it->second->needs)
                        if (std::find(uses.begin(), uses.end(), n) == uses.end()) uses.push_back(n);
            if (std::none_of(uses.begin() + 1, uses.end(), [&](const auto &n) { return returned_.contains(n); }))
                state.failed[id] = triedKey(r_, hashOf(files(packaged(r_.package, id))));
        }
    }
    state.pending.clear();
    state.ran.clear();
    for (const auto &s : now)
        if (s.running) state.ran.insert(s.id);
    writeState(r_, state);
}

Updated updateOne(const Rules &r, const std::string &id) {
    const fs::path from = packaged(r.package, id), installed = r.resources / id;
    if (from.empty()) return {false, "the server package has no resource " + id};
    std::error_code ec;
    if (!fs::is_directory(installed, ec)) return {false, "resources/" + id + " does not exist. The package's copy is in " + from.string()};
    const Known known = readKnown(r.package);
    if (known.empty()) return {false, "this server package has no presets/stock-resources.txt"};
    try {
        const auto c = compare(installed, from, id, known);
        State state = readState(r);
        state.base[id] = hashOf(files(from));
        if (c.behind.empty()) {
            writeState(r, state);
            return {true, c.edited.empty() ? id + " already has the package's files"
                                           : id + ": only files you edited differ from the package (" + joined(c.edited) + "); they stay. The package's are in " + from.string()};
        }
        const auto next = manifest(from);
        if (!next) return {false, id + ": the package's resource.toml is not readable"};
        if (const auto missing = notGranted(r, *next); !missing.empty()) return {false, id + " was not updated: " + grantText(id, missing)};
        for (const auto &d : fs::directory_iterator(r.resources, ec)) {
            const auto m = d.is_directory() ? manifest(d.path()) : std::nullopt;
            if (!m) continue;
            const auto old = manifest(installed);
            for (const auto &need : m->dependencies)
                if (need.id == id && old && need.requirement.matches(old->version) && !need.requirement.matches(next->version))
                    return {false, id + " was not updated: " + m->id + " needs " + id + " " + need.requirement.text() + ". Update " + m->id + " first"};
        }
        for (const auto &need : next->dependencies) {
            const auto m = manifest(r.resources / need.id);
            if (!m || !need.requirement.matches(m->version))
                return {false, id + " was not updated: it needs " + need.id + " " + need.requirement.text() +
                                   (m ? ", and " + m->version.to_string() + " is installed. First: resource update " + need.id : ", which is not installed")};
        }
        stage(r, from, id, c.edited);
        swapIn(r, state, {id});
        state.pending.erase(id);
        state.failed.erase(id);
        writeState(r, state);
        return {true, id + ": " + std::to_string(c.behind.size()) + " files updated" + (c.edited.empty() ? "" : "; your own files stay: " + joined(c.edited)) +
                          ". The old folder is in backups/resources. Start it with: resource ensure " + id};
    } catch (const std::exception &e) {
        return {false, id + ": " + e.what()};
    }
}

} // namespace sixm::stock
