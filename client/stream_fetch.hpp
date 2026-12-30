#pragma once
// Server-sent game content on the client (docs/developers/STREAM_CONTENT.md): reads the content.stream event, fetches the
// server's stream manifest by its digest, downloads what the player agreed to (--stream-consent all|required), checks
// every file twice (its SHA-256, then the same Ogg Opus / PNG / .sxm checks the server ran) and keeps it by hash in the
// content cache (<cache>/blobs, shared with server pages). Nothing here runs in the game, and nothing a server sends
// reaches the game: sounds play in SixM's own mixer, textures and models are built into game files by SixM's compilers
// in a later step, from the player's own game data.
//
// Requests for stream files use ids from streamRequestBase up, so blob records can be told apart from page downloads.
#include "protocol/codec.hpp"
#include "shared/content_rules.hpp"
#include "shared/json.hpp"
#include "shared/stream_check.hpp"
#include "shared/stream_manifest.hpp"

#include <msix/runtime/sdk/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace sixm::client {

inline constexpr Id streamRequestBase = Id(1) << 48;

enum class StreamConsent { none, required, all };

inline bool parseStreamConsent(std::string_view s, StreamConsent &out) {
    if (s == "none") return out = StreamConsent::none, true;
    if (s == "required") return out = StreamConsent::required, true;
    if (s == "all") return out = StreamConsent::all, true;
    return false;
}

class StreamFetcher {
  public:
    using Send = std::function<bool(Id request, const std::string &hash, std::uint32_t offset)>;

    /// A file that is in the cache and passed its checks.
    struct Ready {
        stream::Entry entry;
        std::filesystem::path file;  ///< <cache>/blobs/xx/<hash>
    };

    StreamFetcher(std::filesystem::path cache, StreamConsent consent, bool sounds = true, std::string approval = {})
        : cache_(std::move(cache)), consent_(consent), sounds_(sounds), approval_(std::move(approval)) {}

    /// Reads a server notice. True when it was the content.stream event.
    bool notice(std::string_view text, Id now) {
        namespace json = msix::rt::json;
        if (text.empty() || text.front() != '{') return false;
        json::Value v;
        json::ParseError err;
        if (!json::parse(text, v, err) || !v.is_object()) return false;
        const auto *t = v.find("t"), *n = v.find("name"), *d = v.find("data");
        if (!t || !t->is_string() || t->string() != "event" || !n || !n->is_string() || n->string() != "content.stream" || !d ||
            !d->is_object())
            return false;
        const auto *digest = d->find("digest");
        if (!digest || !digest->is_string() || (!digest->string().empty() && !content::validHash(digest->string()))) {
            event("stream_refused", "\"error\":\"the server's stream event is not valid\"");
            return true;
        }
        if (consent_ == StreamConsent::none || (!approval_.empty() && !digest->string().empty() &&
            !approval_.starts_with(digest->string() + "."))) {
            start({}, now);
            event("stream_refused", "\"error\":\"Server content changed. Rejoin to review it.\"");
            return true;
        }
        start(digest->string(), now);
        auto num = [&](const char *key) {
            const auto *x = d->find(key);
            return x && x->is_integer() && x->number() >= 0 ? static_cast<std::uint64_t>(x->number()) : 0;
        };
        if (!digest_.empty())
            event("stream_offer", "\"digest\":\"" + digest_ + "\",\"files\":" + std::to_string(num("files")) + ",\"bytes\":" +
                                      std::to_string(num("bytes")) + ",\"required_bytes\":" + std::to_string(num("required_bytes")) +
                                      ",\"consent\":\"" + consentName() + "\"");
        return true;
    }

    /// Sends due requests, retries timed-out ones.
    void tick(Id now, const Send &send) {
        for (auto it = downloads_.begin(); it != downloads_.end();) {
            auto &d = it->second;
            if (d.request && now - d.sentAt > 10000) {
                d.request = 0;
                if (++d.attempts > 3) {
                    const std::string hash = it->first;
                    ++it;
                    fail(hash, "the server did not answer");
                    continue;
                }
            }
            ++it;
        }
        std::size_t inFlight = 0;
        for (const auto &[h, d] : downloads_) inFlight += d.request != 0;
        for (auto &[hash, d] : downloads_) {
            if (inFlight >= maxInFlight) break;
            if (d.request || now < d.notBefore) continue;
            const Id request = streamRequestBase + ++nextRequest_;
            if (!send(request, hash, static_cast<std::uint32_t>(d.data.size()))) break;
            d.request = request;
            d.sentAt = now;
            ++inFlight;
        }
        if (!digest_.empty() && manifestRead_ && downloads_.empty() && !finished_) finish(now);
    }

    /// A blob record answering one of this fetcher's requests (request >= streamRequestBase).
    void blob(const Message &m, Id now) {
        auto it = std::find_if(downloads_.begin(), downloads_.end(), [&](const auto &e) { return e.second.request == m.request; });
        if (it == downloads_.end()) return;
        const std::string hash = it->first;
        auto &d = it->second;
        d.request = 0;
        if (m.status == 2) {
            d.notBefore = now + 250;
            return;
        }
        if (m.status != 0) return fail(hash, m.status == 1 ? "the server does not have it" : "the server refused the request");
        if (m.offset != d.data.size() || (d.total && m.total != d.total) || m.total > d.cap || (m.blob.empty() && m.total != d.data.size()))
            return fail(hash, "the server sent a piece that does not fit");
        d.total = m.total;
        d.data.append(reinterpret_cast<const char *>(m.blob.data()), m.blob.size());
        if (d.data.size() < d.total) return;
        if (content::sha256Hex(d.data) != hash) return fail(hash, "a file did not match its SHA-256 (changed on the way)");
        std::string data = std::move(d.data);
        downloads_.erase(it);
        if (hash == digest_) return readManifest(data, now);
        store(hash, data);
        accept(hash, data);
    }

    [[nodiscard]] bool idle() const { return downloads_.empty(); }
    [[nodiscard]] bool finished() const { return finished_; }
    [[nodiscard]] const std::vector<Ready> &ready() const { return ready_; }
    /// A sound a resource sends that is ready to play: its file in the cache, or nullopt.
    std::optional<std::filesystem::path> sound(std::string_view resource, std::string_view name) const {
        for (const auto &r : ready_)
            if (r.entry.kind == stream::Kind::sound && r.entry.resource == resource && r.entry.name == name) return r.file;
        return std::nullopt;
    }
    /// True once after the ready set changed (new manifest, files arrived, or the server stopped offering).
    bool takeChanged() { return std::exchange(changed_, false); }

  private:
    struct Download {
        std::string data;
        std::uint32_t total = 0, cap = 0;
        Id request = 0, sentAt = 0, notBefore = 0;
        int attempts = 0;
    };
    static constexpr std::size_t maxInFlight = 8;

    std::string consentName() const { return consent_ == StreamConsent::all ? "all" : consent_ == StreamConsent::required ? "required" : "none"; }
    std::filesystem::path blobPath(const std::string &hash) const { return cache_ / "blobs" / hash.substr(0, 2) / hash; }
    void event(std::string_view name, const std::string &fields) const {
        std::cout << "{\"event\":\"" << name << "\"" << (fields.empty() ? "" : ",") << fields << "}\n";
    }

    bool cached(const std::string &hash, std::string *out = nullptr) const {
        std::ifstream in(blobPath(hash), std::ios::binary);
        if (!in) return false;
        std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (content::sha256Hex(data) != hash) return false;
        if (out) *out = std::move(data);
        return true;
    }
    void store(const std::string &hash, const std::string &data) {
        std::error_code ec;
        const auto path = blobPath(hash);
        std::filesystem::create_directories(path.parent_path(), ec);
        const auto tmp = path.string() + ".part";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            out.write(data.data(), static_cast<std::streamsize>(data.size()));
        }
        std::filesystem::rename(tmp, path, ec);
    }

    void start(const std::string &digest, Id now) {
        if (digest == digest_ && (manifestRead_ || downloads_.contains(digest))) return;  // the same offer again
        downloads_.clear();
        entries_.clear();
        ready_.clear();
        digest_ = digest;
        manifestRead_ = finished_ = false;
        since_ = now;
        changed_ = true;
        if (digest_.empty()) return;  // nothing offered any more
        std::string text;
        if (cached(digest_, &text)) return readManifest(text, now);
        downloads_.emplace(digest_, Download{{}, 0, static_cast<std::uint32_t>(stream::maxManifest)});
    }

    void readManifest(const std::string &text, Id now) {
        std::string err;
        auto parsed = stream::parseManifest(text, err);
        if (!parsed) {
            event("stream_refused", "\"error\":\"" + jsonEscape(err) + "\"");
            finished_ = true;
            return;
        }
        // Compare the actual manifest to the prompt before reading even one cached asset.
        // A launcher approval covers additions only. Replacements need separate consent.
        if (!approval_.empty()) {
            std::uint64_t total = 0, required = 0, counts[4]{};
            bool replaces = false;
            for (const auto &e : *parsed) {
                total += e.size;
                if (e.required) required += e.size;
                ++counts[static_cast<unsigned>(e.kind)];
                replaces |= e.mode == stream::Mode::replace;
            }
            const auto actual = digest_ + "." + std::to_string(total) + "." + std::to_string(required) + "." +
                std::to_string(counts[1]) + "." + std::to_string(counts[2]) + "." + std::to_string(counts[3]);
            if (replaces || actual != approval_) {
                event("stream_refused", "\"error\":\"Server content differs from the approved download.\"");
                finished_ = true;
                return;
            }
        }
        store(digest_, text);
        manifestRead_ = true;
        entries_ = std::move(*parsed);
        std::size_t skipped = 0;
        for (const auto &e : entries_) {
            if (!wanted(e)) {
                ++skipped;
                continue;
            }
            std::string data;
            if (cached(e.hash, &data)) {
                accept(e.hash, data);
                continue;
            }
            if (!downloads_.contains(e.hash)) downloads_.emplace(e.hash, Download{{}, 0, e.size});
        }
        skipped_ = skipped;
        event("stream_manifest", "\"files\":" + std::to_string(entries_.size()) + ",\"to_download\":" + std::to_string(downloads_.size()) +
                                     ",\"skipped\":" + std::to_string(skipped));
        (void)now;
    }

    bool wanted(const stream::Entry &e) const {
        return e.required || (consent_ == StreamConsent::all && (e.kind != stream::Kind::sound || sounds_));
    }

    // A verified file: the same checks the server ran, then it is ready (for every wanted entry with these bytes).
    void accept(const std::string &hash, const std::string &data) {
        for (const auto &e : entries_) {
            if (e.hash != hash || !wanted(e)) continue;
            if (data.size() != e.size) {
                fileFailed(e, "its size is not the listed one");
                continue;
            }
            if (const auto why = stream::checkFile(e.kind, data); !why.empty()) {
                fileFailed(e, why);
                continue;
            }
            if (std::any_of(ready_.begin(), ready_.end(), [&](const Ready &r) { return r.entry == e; })) continue;
            ready_.push_back({e, blobPath(hash)});
            changed_ = true;
            event("stream_file", "\"resource\":\"" + jsonEscape(e.resource) + "\",\"path\":\"" + jsonEscape(e.path) + "\",\"kind\":\"" +
                                     std::string(stream::kindName(e.kind)) + "\",\"state\":\"ready\"");
        }
    }

    void fileFailed(const stream::Entry &e, const std::string &why) {
        event("stream_file", "\"resource\":\"" + jsonEscape(e.resource) + "\",\"path\":\"" + jsonEscape(e.path) + "\",\"kind\":\"" +
                                 std::string(stream::kindName(e.kind)) + "\",\"state\":\"failed\",\"error\":\"" + jsonEscape(why) + "\"");
    }

    void fail(const std::string &hash, const std::string &why) {
        downloads_.erase(hash);
        if (hash == digest_) {
            event("stream_refused", "\"error\":\"the content list: " + jsonEscape(why) + "\"");
            finished_ = true;
            return;
        }
        for (const auto &e : entries_)
            if (e.hash == hash) fileFailed(e, why);
    }

    void finish(Id now) {
        finished_ = true;
        std::uint64_t bytes = 0;
        std::size_t counts[4]{};
        for (const auto &r : ready_) bytes += r.entry.size, ++counts[static_cast<int>(r.entry.kind)];
        event("stream_ready", "\"files\":" + std::to_string(ready_.size()) + ",\"bytes\":" + std::to_string(bytes) + ",\"sounds\":" +
                                  std::to_string(counts[1]) + ",\"textures\":" + std::to_string(counts[2]) + ",\"models\":" +
                                  std::to_string(counts[3]) + ",\"skipped\":" + std::to_string(skipped_) + ",\"ms\":" +
                                  std::to_string(now - since_));
    }

    std::filesystem::path cache_;
    StreamConsent consent_;
    bool sounds_;
    std::string approval_, digest_;
    bool manifestRead_ = false, finished_ = false, changed_ = false;
    Id since_ = 0, nextRequest_ = 0;
    std::size_t skipped_ = 0;
    std::vector<stream::Entry> entries_;
    std::vector<Ready> ready_;
    std::map<std::string, Download> downloads_;
};

} // namespace sixm::client
