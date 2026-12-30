#pragma once
// Stock resources after a server update (server#12). A data folder keeps its own copy of the resources, made when the
// server was set up; an update replaced the server and left that copy as it was, so old resource code ran under a new
// server (the Homes page of 0.2.44 answered "this method takes no parameters").
//
// At start, each resource the server package also has is compared with it:
//   * every file is one this or an earlier package shipped (presets/stock-resources.txt, tools/hosting/stock_history.py):
//     nobody edited it. The package's resource replaces it; the old one moves to backups/resources/<time>/.
//   * a file is anybody's own: nothing changes, and the server names the resource and the files.
//     "resource update <id>" then takes the package's version of every file that was not edited.
// An update takes nothing away that worked before it:
//   * a new version is taken only when gameplay.toml grants every permission it asks for and every [dependencies] entry of
//     it, and of the resources that stay, is met. Otherwise it stays, together with everything that depends on it, and the
//     log says what to add. gameplay.toml is never written.
//   * when a resource does not start after the replacement, the old folders come back (check()), and that version is not
//     tried again until the package or gameplay.toml changes. This also covers settings a new version needs: no manifest
//     lists them, so only the start shows it.
//   * the new folder is complete before the old one moves, and backups/resources/state.txt names both: a server killed
//     at any moment finds a whole resource at its next start.
// [resources] update_unedited = false in gameplay.toml keeps every resource as it is. Without a package next to the
// server (a build from source) nothing happens.
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace sixm::stock {

/// The server package's folder (bin/.. of the running server), set once by main.cpp. Empty: no package.
void setPackage(std::filesystem::path folder);
const std::filesystem::path &package();

/// Known file versions: (sha256, "resource/path").
using Known = std::set<std::pair<std::string, std::string>>;
Known readKnown(const std::filesystem::path &package);
/// The hash the list uses: SHA-256 without the carriage returns of CRLF line ends.
std::string digest(const std::string &bytes);

struct Compared {
    std::string id;
    std::vector<std::string> edited;   ///< files no package shipped (the owner's own)
    std::vector<std::string> behind;   ///< files the package has in another version, or that are missing; not edited
    bool current() const { return behind.empty() && edited.empty(); }
};
/// The package's copy of a resource (freeroam preset or optional/roleplay); empty: it has none.
std::filesystem::path packaged(const std::filesystem::path &package, const std::string &id);
/// A path for the log, in UTF-8 (string() throws on Windows for a folder name outside the system's code page).
std::string shown(const std::filesystem::path &path);
Compared compare(const std::filesystem::path &installed, const std::filesystem::path &packaged, const std::string &id, const Known &known);

/// What decides whether a new version can run on this server.
struct Rules {
    std::filesystem::path dataDir, resources, package;
    std::map<std::string, std::vector<std::string>> grants;  ///< gameplay.toml [grants], a mode's included
    std::string settings;                                    ///< the text of gameplay.toml: a change tries a failed version again
};

/// A server set up for freeroam that switches to mode = "roleplay": the resources of the package's optional/roleplay that
/// `start` names, copied into its resources folder. Only while it has none of them; nothing that exists is touched.
/// Returns the ids it added; `problems`: why nothing was.
std::vector<std::string> addMissing(const Rules &rules, const std::vector<std::string> &start, std::vector<std::string> &problems);

/// A mode's stock resources that came with this server version: a server set up before it has no folder of them. They are
/// copied into its resources folder, once each: one that was here and is gone was taken out by its owner. Never over a
/// folder, and only when gameplay.toml (its mode included) grants what it asks for and what it depends on is here, in the
/// version Refresh::run() leaves it at.
struct NewOnes {
    std::vector<std::string> added;
    std::map<std::string, std::string> left;  ///< not copied, and what the owner can do about it. The start skips them.
    std::vector<std::string> problems;
};
/// `refuse`: why this server copies none (they are only named then), or empty.
NewOnes addNew(const Rules &rules, const std::vector<std::string> &start, const std::string &refuse);

/// A server without a mode gets none of them by itself: the ones it does not have, once per server version (remembered in
/// backups/resources/named.txt), so that the log can name them. Empty: none, or named before. One its owner took out is
/// not named.
std::vector<std::string> notHere(const Rules &rules);

struct Held {
    std::string id, installed, offered, reason;
    std::vector<std::string> waiting;  ///< unedited resources that stay with it
};
struct Kept {
    Compared files;
    std::string message;
    std::vector<std::string> waiting;
};
struct Report {
    std::vector<std::string> updated;
    std::vector<Kept> edited;  ///< edited, and the package has newer files (or may have)
    std::vector<Held> held;    ///< not edited, but the new version cannot run here yet
    std::vector<std::string> problems;
};

/// One resource after the start.
struct Started {
    std::string id;
    bool running = false;
    std::string error;                 ///< why it did not start; empty: it was not asked to
    std::vector<std::string> needs;    ///< its [dependencies]
};

/// At every start, also with update_unedited = false ("resource update" can be interrupted too): finishes what a killed
/// server left. Returns what went wrong, or nothing.
std::string repair(const Rules &rules);

class Refresh {
public:
    explicit Refresh(Rules rules) : r_(std::move(rules)) {}
    /// Before the resources load: finishes what a killed server left, then replaces what nobody edited and can run here.
    Report run();
    /// After the start: the resources whose old folders must come back, none when everything that ran before runs. Asked
    /// again after they are back; the second answer is every refreshed resource that is left.
    std::vector<std::string> check(const std::vector<Started> &now);
    /// Puts the old folders of these back (the caller stopped them).
    std::vector<std::string> putBack(const std::vector<std::string> &ids);
    /// The start is over: remembers what ran, and which versions not to try again.
    void finish(const std::vector<Started> &now);
    /// Folders somebody edited after the update, which putBack() moved to the backups: one sentence each.
    const std::vector<std::string> &notes() const { return notes_; }

private:
    struct Failure {
        std::string id;
        std::set<std::string> replaced;  ///< it, or what it depends on, that this update replaced
    };
    std::vector<Failure> failures(const std::vector<Started> &now) const;
    Rules r_;
    std::set<std::string> returned_;
    std::vector<std::string> notes_;
    std::size_t failures_ = 0;  ///< failures at the first check
    unsigned round_ = 0;
};

struct Updated {
    bool ok = false;
    std::string text;
};
/// "resource update <id>": the package's version of the files that were not edited; the edited ones stay.
Updated updateOne(const Rules &rules, const std::string &id);

} // namespace sixm::stock
