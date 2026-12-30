#pragma once
// Server content (docs/developers/CLIENT_CONTENT.md): the UI pages a server's resources send to its
// players, the FiveM "streaming" analogue for pages and their files (never game assets).
//
// A resource lists page folders in resource.toml:
//
//   [client]
//   ui = ["ui/shop"]          # each folder is a UI resource: manifest.json, index.html, ...
//   ui_if = "enabled"         # optional: sent only while this setting (config.toml) is true
//
// The server reads and hashes every file at start (and again when the resource restarts), tells each
// player which pages it has (the content.index event) and sends files on request, piece by piece,
// addressed by SHA-256 (protocol records fetch and blob). The client verifies every hash, so a file
// that changed on the way is refused.
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <msix/scripting/value.hpp>

namespace sixm::content {

struct Limits {
    std::uint64_t perResource = 4u << 20;  ///< all pages of one resource together
    std::uint64_t perServer = 32u << 20;   ///< all pages of the server together
    std::size_t filesPerPage = 512;
    std::size_t pagesPerResource = 4;
    std::size_t pagesPerServer = 16;       ///< keeps the content.index event within one record
};

struct File {
    std::string path;  ///< relative, '/'-separated
    std::string hash;  ///< SHA-256, 64 lower-case hex digits
    std::uint32_t size = 0;
};

struct Page {
    std::string id;        ///< the page's manifest.json id: what the player's UI host knows it by
    std::string resource;  ///< the server resource that ships it
    std::string version;   ///< manifest.json version
    std::string folder;    ///< relative to the resource folder
    std::vector<File> files;
    std::string index;     ///< the file list as JSON; its SHA-256 is `digest`
    std::string digest;
    std::uint64_t bytes = 0;
    /// Mistakes that leave the page drawn but dead (inline scripts, undeclared methods); it is still sent.
    std::vector<std::string> warnings;
};

/// Page ids a server may not use: the first-party interface installed with every client.
bool reservedPageId(std::string_view id);

/// Whether a resource's pages go to players now: always, or with [client] ui_if = "<key>" only while that key of its
/// config.toml is true. `overrides`: the server's [resource_config."<id>"], which wins (null: none).
bool pagesOn(const std::filesystem::path &resourceDir, const msix::script::Value *overrides);

/// The page folders a resource lists in resource.toml [client] ui (empty without [client]).
/// Throws std::runtime_error naming the rule a folder breaks.
std::vector<std::string> clientFolders(const std::filesystem::path &resourceDir);

/// Reads, checks and hashes one page folder. Adds its files to `blobs` (hash -> bytes). Throws
/// std::runtime_error naming the file and the rule it breaks.
Page readPage(const std::filesystem::path &resourceDir, const std::string &resource, const std::string &folder,
              std::map<std::string, std::string> &blobs, const Limits &limits = {});

/// A problem with one resource's pages: the resource still runs, its pages are not sent.
struct Problem {
    std::string resource;
    std::string message;
};

/// Every page of the running resources, and their bytes by hash.
class Store {
public:
    explicit Store(Limits limits = {}) : limits_(limits) {}
    /// Adds a resource's pages, all or none. Returns a problem when a rule is broken.
    std::vector<Problem> addResource(const std::string &resource, const std::filesystem::path &dir);
    void clear();
    [[nodiscard]] const std::string *blob(std::string_view hash) const;
    [[nodiscard]] const std::vector<Page> &pages() const { return pages_; }
    [[nodiscard]] std::uint64_t bytes() const { return total_; }
    /// The content.index event (server notice text). Lists no pages when there are none, so a
    /// client drops the pages of a resource that stopped.
    [[nodiscard]] std::string indexEvent() const;

private:
    Limits limits_;
    std::vector<Page> pages_;
    std::map<std::string, std::string, std::less<>> blobs_;
    std::uint64_t total_ = 0;
};

} // namespace sixm::content
