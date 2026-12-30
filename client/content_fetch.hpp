#pragma once
// Server content on the client (docs/developers/CLIENT_CONTENT.md): downloads the pages a server
// lists in its content.index event, verifies every byte against its SHA-256 and lays each page out
// as <cache>/pages/<digest>/<id>/, the folder layout the UI host reads.
//
// Files are kept by hash in <cache>/blobs, so a page that several servers send, or that did not
// change since the last visit, is not downloaded again. Nothing is shown before every file of a page
// has been verified; a page that fails is reported and left out.
#include "shared/service.hpp"
#include "protocol/codec.hpp"
#include "shared/content_rules.hpp"
#include "shared/json.hpp"

#include <msix/runtime/sdk/json.hpp>

#include <algorithm>
#include <deque>
#include <iostream>
#include <iterator>
#include <utility>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace sixm::client {

class ContentFetcher {
public:
    /// A page whose files are all verified: `root` holds `<id>/manifest.json` and the rest.
    struct Page {
        std::string id, resource, version, digest;
        std::filesystem::path root;
    };
    /// Sends one fetch record; false when it cannot be sent now (it is retried on a later tick).
    using Send = std::function<bool(Id request, const std::string &hash, std::uint32_t offset)>;

    explicit ContentFetcher(std::filesystem::path cache) : cache_(std::move(cache)) {}

    /// Reads a server notice. True when it was a content.index event (the server's page list).
    bool notice(std::string_view text, Id now) {
        namespace json = msix::rt::json;
        if (text.empty() || text.front() != '{')
            return false;
        json::Value v;
        json::ParseError err;
        if (!json::parse(text, v, err) || !v.is_object())
            return false;
        const auto *t = v.find("t"), *n = v.find("name"), *s = v.find("script"), *d = v.find("data");
        if (!t || !t->is_string() || t->string() != "event" || !n || !n->is_string() || n->string() != "content.index" || !s ||
            !s->is_bool() || s->boolean() || !d || !d->is_object())
            return false;
        const auto *pages = d->find("pages");
        if (!pages || !pages->is_array() || pages->array().size() > 16)
            return event("content_refused", "\"error\":\"the server's page list is not valid\""), true;
        std::vector<Wanted> wanted;
        for (const auto &p : pages->array()) {
            const auto *id = p.find("id"), *res = p.find("resource"), *ver = p.find("version"), *dig = p.find("digest"), *bytes = p.find("bytes");
            if (!id || !id->is_string() || !content::validPageId(id->string()) || !res || !res->is_string() || res->string().size() > 64 ||
                !ver || !ver->is_string() || ver->string().size() > 32 || !dig || !dig->is_string() || !content::validHash(dig->string()) ||
                !bytes || !bytes->is_integer() || bytes->number() < 0 || bytes->number() > maxContentFile) {
                event("content_refused", "\"error\":\"the server's page list has an invalid entry\"");
                continue;
            }
            wanted.push_back({id->string(), res->string(), ver->string(), dig->string()});
        }
        start(std::move(wanted), now);
        return true;
    }

    /// Sends due requests, retries timed-out ones and finishes pages whose files are all here.
    void tick(Id now, const Send &send) {
        for (auto it = downloads_.begin(); it != downloads_.end();) {
            auto &d = it->second;
            if (d.request && now - d.sentAt > 10000) {  // no answer: ask again, at most 3 times
                d.request = 0;
                if (++d.attempts > 3) {
                    const std::string hash = it->first;
                    fail(hash, "the server did not answer");
                    it = downloads_.upper_bound(hash);
                    continue;
                }
            }
            ++it;
        }
        for (auto &[hash, d] : downloads_) {
            if (inFlight() >= 4)
                break;
            if (d.request || now < d.notBefore)
                continue;
            const Id request = ++nextRequest_;
            if (!send(request, hash, static_cast<std::uint32_t>(d.data.size())))
                break;
            d.request = request;
            d.sentAt = now;
        }
        finishPages(now);
    }

    /// A blob record from the server.
    void blob(const Message &m, Id now) {
        auto it = std::find_if(downloads_.begin(), downloads_.end(), [&](const auto &e) { return e.second.request == m.request; });
        if (it == downloads_.end())
            return;  // an answer to a request already given up
        const std::string hash = it->first;
        auto &d = it->second;
        d.request = 0;
        if (m.status == 2) {  // busy
            d.notBefore = now + 250;
            return;
        }
        if (m.status != 0)
            return fail(hash, m.status == 1 ? "the server does not have it" : "the server refused the request");
        if (m.offset != d.data.size() || (d.total && m.total != d.total) || m.total > maxContentFile ||
            (m.blob.empty() && m.total != d.data.size()))
            return fail(hash, "the server sent a piece that does not fit");
        d.total = m.total;
        d.data.append(reinterpret_cast<const char *>(m.blob.data()), m.blob.size());
        if (d.data.size() < d.total)
            return;  // the next piece goes out on the next tick
        if (content::sha256Hex(d.data) != hash)
            return fail(hash, "a file did not match its SHA-256 (changed on the way)");
        store(hash, d.data);
        downloads_.erase(it);
        finishPages(now);
    }

    /// Pages that became ready since the last call, and the current list (ready pages only).
    std::vector<Page> takeReady() { return std::exchange(ready_, {}); }
    [[nodiscard]] const std::vector<Page> &pages() const { return current_; }
    [[nodiscard]] bool idle() const { return downloads_.empty() && pending_.empty(); }
    /// The page laid out in the next folder after `bad`, for when Windows does not let the page's UI host read that one (rights
    /// that cannot be changed, a link): every file verified again. Empty when no folder is left or the files are not here.
    std::filesystem::path another(const std::string &id, const std::string &digest, const std::filesystem::path &bad) {
        Files files;
        if (!content::validPageId(id) || !content::validHash(digest) || !listFiles(id, digest, files).empty())
            return {};
        const auto all = places(digest);
        const auto at = std::find(all.begin(), all.end(), bad);
        for (auto it = at == all.end() ? all.begin() : std::next(at); it != all.end(); ++it)
            if (*it != bad && (intact(*it / id, files) || layOut(*it, id, digest, files)))
                return *it;
        return {};
    }
    /// True once after the page list changed (a page came, went or was replaced).
    bool takeChanged() { return std::exchange(changed_, false); }

private:
    struct Wanted {
        std::string id, resource, version, digest;
    };
    using Files = std::vector<std::pair<std::string, std::string>>;  // path, hash
    struct Pending {
        Wanted page;
        Id since = 0;
        bool indexed = false;
        Files files;
    };
    struct Download {
        std::string data;
        std::uint32_t total = 0;
        Id request = 0, sentAt = 0, notBefore = 0;
        int attempts = 0;
    };

    std::filesystem::path blobPath(const std::string &hash) const { return cache_ / "blobs" / hash.substr(0, 2) / hash; }
    /// Where a page's files may lie: the usual folder, one beside it, one outside the cache.
    std::vector<std::filesystem::path> places(const std::string &digest) const {
        std::error_code ec;
        const auto pages = std::filesystem::absolute(cache_, ec) / "pages";
        std::vector<std::filesystem::path> out{pages / digest, pages / (digest + "-new")};
        if (const auto temp = std::filesystem::temp_directory_path(ec); !ec)
            out.push_back(temp / SIXM_SERVICE_FOLDER / "pages" / digest);
        return out;
    }

    std::size_t inFlight() const {
        return std::count_if(downloads_.begin(), downloads_.end(), [](const auto &e) { return e.second.request != 0; });
    }

    void event(std::string_view name, const std::string &fields) {
        std::cout << "{\"event\":\"" << name << "\"" << (fields.empty() ? "" : ",") << fields << "}\n";
    }

    static bool readVerified(const std::filesystem::path &path, const std::string &hash, std::string *out = nullptr) {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return false;
        std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (content::sha256Hex(data) != hash)
            return false;
        if (out)
            *out = std::move(data);
        return true;
    }
    /// Every file is there and is the one the server listed.
    static bool intact(const std::filesystem::path &dir, const Files &files) {
        return std::all_of(files.begin(), files.end(), [&](const auto &f) { return readVerified(dir / std::filesystem::path(f.first), f.second); });
    }
    /// The page's files in `root` as a new folder (the last one's rights go with it). False when it cannot be written.
    bool layOut(const std::filesystem::path &root, const std::string &id, const std::string &digest, const Files &files) const {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
        if (std::filesystem::exists(std::filesystem::symlink_status(root, ec)))
            return false;  // something that is not ours to replace
        for (const auto &[path, hash] : files) {
            std::string data;
            if (!cached(hash, &data) && !readVerified(places(digest).front() / id / std::filesystem::path(path), hash, &data))
                return false;
            const auto to = root / id / std::filesystem::path(path);
            std::filesystem::create_directories(to.parent_path(), ec);
            std::ofstream out(to, std::ios::binary | std::ios::trunc);
            out.write(data.data(), static_cast<std::streamsize>(data.size()));
            out.close();
            if (!out)
                return false;
        }
        std::ofstream(root / ".complete") << digest << "\n";
        return true;
    }

    // The cached copy of a blob, verified; empty optional-like flag when missing or damaged.
    bool cached(const std::string &hash, std::string *out = nullptr) const {
        return readVerified(blobPath(hash), hash, out);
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

    void want(const std::string &hash) {
        if (!downloads_.contains(hash) && !cached(hash))
            downloads_.emplace(hash, Download{});
    }

    void start(std::vector<Wanted> wanted, Id now) {
        std::vector<Page> keep;
        pending_.clear();
        for (auto &w : wanted) {
            // The files themselves, not only the marker: one that a cleaner or a virus scanner took would leave the page blank for ever.
            Files files;
            std::error_code ec;
            const auto all = places(w.digest);
            const auto have = listFiles(w.id, w.digest, files).empty()
                                  ? std::find_if(all.begin(), all.end(), [&](const auto &root) { return std::filesystem::exists(root / ".complete", ec) && intact(root / w.id, files); })
                                  : all.end();
            if (have != all.end()) {
                keep.push_back({w.id, w.resource, w.version, w.digest, *have});
                continue;
            }
            want(w.digest);
            pending_.push_back({std::move(w), now});
        }
        // Downloads nothing pending needs any more (the server dropped or replaced the page).
        std::set<std::string> needed;
        for (const auto &p : pending_)
            needed.insert(p.page.digest);
        for (auto it = downloads_.begin(); it != downloads_.end();)
            it = needed.contains(it->first) || it->second.request ? std::next(it) : downloads_.erase(it);
        current_ = keep;
        ready_ = keep;
        changed_ = true;
        event("content_index", "\"pages\":" + std::to_string(wanted.size()) + ",\"cached\":" + std::to_string(keep.size()));
    }

    void fail(const std::string &hash, const std::string &why) {
        downloads_.erase(hash);
        for (auto it = pending_.begin(); it != pending_.end();) {
            const bool affected = it->page.digest == hash ||
                                  std::any_of(it->files.begin(), it->files.end(), [&](const auto &f) { return f.second == hash; });
            if (affected) {
                event("content_page", "\"id\":\"" + jsonEscape(it->page.id) + "\",\"state\":\"failed\",\"error\":\"" + jsonEscape(why) + "\"");
                it = pending_.erase(it);
            } else
                ++it;
        }
    }

    // A page's file list (its index, whose hash is the page digest). Returns an error, or "".
    std::string listFiles(const std::string &pageId, const std::string &digest, Files &out) const {
        namespace json = msix::rt::json;
        std::string text;
        if (!cached(digest, &text))
            return "the page's file list is missing from the cache";
        json::Value v;
        json::ParseError err;
        const auto *id = (json::parse(text, v, err) && v.is_object()) ? v.find("id") : nullptr;
        const auto *files = v.find("files");
        if (!id || !id->is_string() || id->string() != pageId || !files || !files->is_array() || files->array().size() > 512) {
            return "the page's file list is not valid";
        }
        double total = 0;
        std::set<std::string> paths;
        for (const auto &f : files->array()) {
            if (!f.is_array() || f.array().size() != 3 || !f.array()[0].is_string() || !f.array()[1].is_string() ||
                !f.array()[2].is_integer() || !content::validRelative(f.array()[0].string()) ||
                !content::validHash(f.array()[1].string()) || !paths.insert(f.array()[0].string()).second) {
                return "the page's file list has an invalid entry";
            }
            total += f.array()[2].number();
            out.emplace_back(f.array()[0].string(), f.array()[1].string());
        }
        if (total > maxContentFile)
            return "the page is larger than 4 MiB";
        if (!paths.contains("manifest.json"))
            return "the page has no manifest.json";
        return {};
    }
    std::string readIndex(Pending &p) {
        if (auto why = listFiles(p.page.id, p.page.digest, p.files); !why.empty())
            return why;
        p.indexed = true;
        for (const auto &f : p.files)
            want(f.second);
        return {};
    }

    void finishPages(Id now) {
        for (auto it = pending_.begin(); it != pending_.end();) {
            auto &p = *it;
            if (!p.indexed) {
                if (downloads_.contains(p.page.digest)) {
                    ++it;
                    continue;
                }
                if (const auto why = readIndex(p); !why.empty()) {
                    event("content_page", "\"id\":\"" + jsonEscape(p.page.id) + "\",\"state\":\"failed\",\"error\":\"" + jsonEscape(why) + "\"");
                    it = pending_.erase(it);
                    continue;
                }
            }
            if (std::any_of(p.files.begin(), p.files.end(), [&](const auto &f) { return downloads_.contains(f.second); })) {
                ++it;
                continue;
            }
            // Every file is in the cache: lay the page out, verifying each copy, then mark it complete.
            std::filesystem::path root;
            for (const auto &place : places(p.page.digest))
                if (layOut(place, p.page.id, p.page.digest, p.files)) {
                    root = place;
                    break;
                }
            // (`another` may choose a different one when Windows does not let the page's UI host read it.)
            const bool ok = !root.empty();
            const auto dir = root / p.page.id;
            std::uint64_t bytes = 0;
            std::error_code ec;
            for (const auto &f : p.files)
                if (const auto n = ok ? std::filesystem::file_size(dir / std::filesystem::path(f.first), ec) : 0; !ec)
                    bytes += n;
            event("content_page", "\"id\":\"" + jsonEscape(p.page.id) + "\",\"resource\":\"" + jsonEscape(p.page.resource) +
                                      "\",\"state\":\"" + (ok ? "ready" : "failed") + "\",\"files\":" + std::to_string(p.files.size()) +
                                      ",\"bytes\":" + std::to_string(bytes) + ",\"ms\":" + std::to_string(now - p.since) +
                                      (ok ? ",\"dir\":\"" + jsonEscape(dir.generic_string()) + "\"" : ",\"error\":\"the cache could not be written\""));
            if (ok) {
                Page ready{p.page.id, p.page.resource, p.page.version, p.page.digest, root};
                current_.push_back(ready);
                ready_.push_back(std::move(ready));
                changed_ = true;
            }
            it = pending_.erase(it);
        }
    }

    std::filesystem::path cache_;
    std::map<std::string, Download> downloads_;
    std::deque<Pending> pending_;
    std::vector<Page> current_, ready_;
    bool changed_ = false;
    Id nextRequest_ = 0;
};

} // namespace sixm::client
