#pragma once
// Server operators (docs/hosting/OPERATORS.md): who hosts a SixM server and who helps them, by SixM
// account, and the in-game commands they get (docs/hosting/INGAME_COMMANDS.md).
//
// Roles are the website dashboard's team roles, with the same permissions
// (sixm-accounts community-model.js):
//
//   owner      view, configure, moderate, team, security
//   admin      view, configure, moderate
//   developer  view, configure
//   moderator  view, moderate
//   viewer     view
//
// Operators live in <data>/operators.toml, keyed by the authenticated identity the server already
// has for every player ("sixm:sxm_..."; written as the bare account id). Each entry has a source:
//   local    set on this machine (console "operator set", or by hand in the file)
//   website  set by the dashboard agent from the website team; the agent changes only these
//   config   gameplay.toml [operators] owners: always present, changed only in that file
//
// The command engine is pure: everything it does to the world goes through Host, so tests run it
// with a stand-in host. Nothing a client sends names the actor: the caller passes the session's
// own authenticated identity.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::operators {

enum Permission : unsigned { view = 1, configure = 2, moderate = 4, team = 8, security = 16 };

/// Roles from least to most privileged.
inline constexpr std::string_view roleNames[] = {"viewer", "moderator", "developer", "admin", "owner"};
/// The role's permissions; nullopt for an unknown role.
std::optional<unsigned> permissionsOf(std::string_view role);
/// "view, configure" (in the website's order).
std::string describe(unsigned permissions);
const char *permissionName(Permission p);

/// A SixM account id: sxm_ and 10 characters of the accounts' base32 alphabet.
bool validAccountId(std::string_view id);
/// The identity an operator id names: "sxm_..." and "sixm:sxm_..." -> "sixm:sxm_...". Another
/// "provider:id" (development logins such as "synthetic:alice") only when `otherProviders`.
/// "" when it is not an identity.
std::string identityOf(std::string_view id, bool otherProviders);
/// How an identity is written in operators.toml and shown: "sixm:sxm_..." -> "sxm_...".
std::string shortId(std::string_view identity);

struct Operator {
    std::string identity;  ///< "sixm:sxm_..."
    std::string role;      ///< one of roleNames
    std::string source = "local";  ///< local, website or config
    std::string name;      ///< last known display name (informational)
    std::string by;        ///< who set it: "console:local", "api:dashboard", "sixm:sxm_...", "config"
    std::int64_t at = 0;   ///< Unix seconds
};

struct Change {
    bool ok = false;
    bool changed = false;
    std::string message;
};

class Store {
  public:
    explicit Store(std::filesystem::path file = {}, bool otherProviders = false);
    const std::filesystem::path &file() const { return file_; }

    /// Reads the file (a missing file is an empty list). Throws std::runtime_error naming the
    /// entry for a malformed file: the server does not start with operators it cannot read.
    void load();
    /// Parses operators.toml text (load() without a file). Throws like load().
    void parse(std::string_view text);
    std::string serialize() const;
    /// Writes the file atomically (temporary file, then rename). False with `error` set.
    bool save(std::string &error) const;

    /// gameplay.toml [operators] owners: config entries, replacing any earlier config entries.
    void setConfigOwners(const std::vector<std::string> &identities);

    const Operator *find(std::string_view identity) const;
    std::vector<Operator> list() const;
    /// The permissions an identity holds (0 for a player who is not an operator).
    unsigned permissions(std::string_view identity) const;
    std::string roleOf(std::string_view identity) const;

    /// Adds or changes an operator. A website change never replaces a local or config entry, and
    /// nothing at runtime replaces a config entry.
    Change set(Operator op);
    /// Removes an operator; with `onlySource`, only an entry with that source.
    Change remove(std::string_view identity, std::string_view onlySource = {});
    /// Records the display name an operator was last seen with (not saved by itself).
    void seen(std::string_view identity, std::string_view name);

  private:
    std::filesystem::path file_;
    bool otherProviders_;
    std::map<std::string, Operator, std::less<>> entries_;
};

// ---- in-game commands ------------------------------------------------------------------------

struct Player {
    std::string session, identity, name;
};

struct Reply {
    bool ok = false;
    std::string text;
};

/// What the commands do to the server. The server implements it with its real services.
class Host {
  public:
    virtual ~Host() = default;
    /// Everyone playing now.
    virtual std::vector<Player> players() = 0;
    /// A built-in administrative command ("kick <session> \"reason\"", "ban add ...") run as the
    /// actor's own identity: the server checks its permission and records it in the audit log.
    virtual Reply execute(const Player &actor, const std::string &line) = 0;
    virtual Reply mute(const Player &target, bool muted) = 0;
    virtual Reply voiceRange(float metres) = 0;
    virtual Reply setTime(int hour, int minute) = 0;
    virtual Reply setWeather(const std::string &name) = 0;
    virtual Reply setDensity(double value) = 0;
    virtual std::string serverInfo() = 0;
    /// Records an operator command attempt: allowed or refused, with the actor (audit and log).
    virtual void record(const Player &actor, const std::string &role, const std::string &command,
                        const std::string &target, const std::string &outcome, const std::string &detail) = 0;
};

struct CommandInfo {
    std::string name;     ///< without the slash: "kick", "resource restart"
    Permission permission;
    std::string usage;    ///< "/kick <player> [reason]"
    std::string description;
};

/// Every in-game operator command, in help order ("help" itself is for everyone).
const std::vector<CommandInfo> &catalogue();
/// Commands listed as not available on this server yet, with the reason.
const std::map<std::string, std::string, std::less<>> &unavailable();

class Commands {
  public:
    Commands(Store &store, Host &host) : store_(store), host_(host) {}
    /// A chat line that starts with '/', from an authenticated session. The reply is for that
    /// player only.
    Reply run(const Player &actor, std::string_view line);
    /// "/help" for a player with these permissions.
    std::string help(unsigned permissions) const;

  private:
    struct Target {
        std::optional<Player> player;
        std::string error;
    };
    Target resolve(std::string_view who, const Player &actor);
    std::string nameOf(const std::string &identity) const;
    Store &store_;
    Host &host_;
    std::map<std::string, std::string> names_;  ///< identity -> last display name seen
};

/// Quotes one argument for an administrative command line (MSix syntax: "..." with \" and \\).
std::string quote(std::string_view text);
/// Removes control characters and colour codes, collapses spaces, at most `max` bytes.
std::string cleanText(std::string_view text, std::size_t max);

}  // namespace sixm::operators
