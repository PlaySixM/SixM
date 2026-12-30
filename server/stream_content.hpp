#pragma once
// Server-sent game content (docs/developers/STREAM_CONTENT.md): the sounds, textures and models a server's resources send
// their players, SixM's counterpart of FiveM's stream/ folder. A resource names one folder in resource.toml:
//
//   [client]
//   stream = "stream"
//
// Every Ogg Opus file in it is a sound; textures (PNG) and models (.sxm) are listed in its stream.toml. The server
// checks every file with the same checks the player's client runs again (shared/ogg_opus.hpp, png_image.hpp, sxm.hpp),
// lists them in one manifest (shared/stream_manifest.hpp) and sends them by SHA-256 over the content fetch/blob records,
// only to players whose client negotiated streamCapability, and only while gameplay.toml [stream] enabled = true.
#include "server/client_content.hpp"
#include "shared/stream_check.hpp"
#include "shared/stream_manifest.hpp"

#include <cstdint>
#include <filesystem>
#include <list>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace sixm::stream {

/// gameplay.toml [stream].
struct ServerConfig {
    bool enabled = false;        ///< the switch: off, nothing is offered and the capability is not granted
    std::uint64_t maxBytes = 512ull << 20;  ///< max_mib: all stream files together (at most 2048 MiB)
    std::uint32_t rateMiBs = 64; ///< rate_mib_s: stream bytes a second to all players together
    bool replace = false;        ///< replace: allow replacing stock textures and models (off until probes T3/M1 pass)
    std::filesystem::path stockKeys;  ///< stock_keys: sorted little-endian u64 keys a new name may not use
};

/// The stream folder a resource names in resource.toml [client] stream ("" without one). Throws std::runtime_error.
std::string streamFolder(const std::filesystem::path &resourceDir);

/// Reads, checks and lists one resource's stream folder. Adds each file's path to `files` (hash -> path). Throws
/// std::runtime_error naming the file and the rule it breaks. `warnings` gets what is skipped or odd but allowed.
std::vector<Entry> readStream(const std::filesystem::path &resourceDir, const std::string &resource, const std::string &folder,
                              std::map<std::string, std::filesystem::path> &files, std::vector<std::string> &warnings,
                              const Limits &limits = {}, bool allowReplace = false);

/// Names stock models and dictionaries cannot be replaced with (SixM's own UI and the player's models).
bool protectedName(std::string_view name);

/// Every stream file of the running resources.
class Store {
  public:
    void configure(ServerConfig config);
    [[nodiscard]] const ServerConfig &config() const { return config_; }
    /// Adds a resource's stream folder, all or none. Returns a problem when a rule is broken.
    std::vector<content::Problem> addResource(const std::string &resource, const std::filesystem::path &dir);
    void clear();
    /// Builds the manifest after the resources were added.
    void finish();
    [[nodiscard]] const std::vector<Entry> &entries() const { return entries_; }
    [[nodiscard]] const std::vector<std::string> &warnings() const { return warnings_; }
    [[nodiscard]] std::uint64_t bytes() const { return total_; }
    [[nodiscard]] const std::string &digest() const { return digest_; }
    /// The content.stream event (server notice text). Digest "" when nothing is offered.
    [[nodiscard]] std::string event() const;
    /// The bytes of a stream file or of the manifest, by SHA-256; nullptr when unknown or when the file on disk changed
    /// since the server checked it. Files are read on demand and kept in a small cache.
    const std::string *blob(std::string_view hash);
    /// A sound a resource sends, by its name; nullptr when unknown.
    [[nodiscard]] const Entry *sound(std::string_view resource, std::string_view name) const;

  private:
    ServerConfig config_;
    std::vector<std::uint64_t> stockKeys_;
    std::vector<Entry> entries_;
    std::vector<std::string> warnings_;
    std::map<std::string, std::filesystem::path, std::less<>> files_;
    std::string manifest_, digest_;
    std::uint64_t total_ = 0;
    // Recently read files (hash -> bytes), at most cacheBytes together, oldest dropped first.
    std::list<std::pair<std::string, std::string>> cache_;
    std::uint64_t cached_ = 0;
    static constexpr std::uint64_t cacheBytes = 128ull << 20;
};

} // namespace sixm::stream
