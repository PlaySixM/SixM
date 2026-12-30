#include "server/client_content.hpp"
#include "shared/content_rules.hpp"

#include <msix/scripting/manifest.hpp>
#include <msix/server/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>

namespace sixm::content {
namespace fs = std::filesystem;
namespace scr = msix::script;

namespace {

[[noreturn]] void fail(const std::string &what) { throw std::runtime_error(what); }

// Files a page may hold: what a browser shows, never something it runs outside the page.
bool allowedExtension(const std::string &name) {
    static const std::set<std::string> allowed{".html", ".htm", ".css", ".js", ".mjs", ".json", ".map", ".png", ".jpg", ".jpeg",
                                               ".gif", ".webp", ".svg", ".ico", ".woff", ".woff2", ".ttf", ".otf", ".mp3", ".ogg",
                                               ".wav", ".webm", ".mp4", ".txt"};
    const auto dot = name.rfind('.');
    if (dot == std::string::npos)
        return false;
    std::string ext = name.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return allowed.contains(ext);
}

bool validVersion(std::string_view v) {
    return !v.empty() && v.size() <= 32 && std::all_of(v.begin(), v.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+';
    });
}

std::string readAll(const fs::path &file, std::uintmax_t size) {
    std::ifstream in(file, std::ios::binary);
    if (!in)
        fail(file.filename().string() + ": cannot be read");
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (size && !in.read(bytes.data(), static_cast<std::streamsize>(size)))
        fail(file.filename().string() + ": cannot be read");
    return bytes;
}

} // namespace

bool reservedPageId(std::string_view id) {
    static const std::set<std::string, std::less<>> reserved{"hud", "menus", "notifications", "character", "bank", "inventory",
                                                             "online", "freeroam", "creator", "launcher", "sixm"};
    return reserved.contains(id);
}

bool pagesOn(const fs::path &resourceDir, const scr::Value *overrides) {
    auto table = [&](const fs::path &name) {
        std::ifstream in(resourceDir / name, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        auto parsed = scr::parse_toml(text.str(), name.string());
        return parsed && parsed.value().is_map() ? parsed.value() : scr::Value(scr::Value::Map{});
    };
    auto word = [](const scr::Value *v) { return v && v->is_string() ? v->as_string() : std::string(); };
    const auto manifest = table("resource.toml");
    const scr::Value *client = manifest.find("client"), *about = manifest.find("resource");
    const auto key = client && client->is_map() ? word(client->find("ui_if")) : std::string();
    if (key.empty())
        return true;
    const scr::Value *v = overrides && overrides->is_map() ? overrides->find(key) : nullptr;
    const auto file = about && about->is_map() ? word(about->find("config")) : std::string();
    const auto config = !v && validRelative(file) ? table(file) : scr::Value(scr::Value::Map{});
    if (!v)
        v = config.find(key);
    return v && v->is_bool() && v->as_bool();
}

std::vector<std::string> clientFolders(const fs::path &resourceDir) {
    std::ifstream in(resourceDir / "resource.toml", std::ios::binary);
    if (!in)
        return {};
    std::ostringstream text;
    text << in.rdbuf();
    auto parsed = scr::parse_toml(text.str(), "resource.toml");
    if (!parsed)
        fail(parsed.error().message());
    const auto &doc = parsed.value();
    const scr::Value *client = doc.is_map() ? doc.find("client") : nullptr;
    if (!client)
        return {};
    if (!client->is_map())
        fail("[client] must be a table");
    std::vector<std::string> folders;
    for (const auto &e : client->as_map()) {
        if (e.key == "scripts")
            fail("[client] scripts: client-side scripts are not available yet; send pages with ui = [\"ui/<page>\"]");
        if (e.key == "stream")
            continue;  // game content: server/stream_content.hpp reads it
        if (e.key == "ui_if") {
            if (!e.value.is_string() || e.value.as_string().empty())
                fail("[client] ui_if names one of the resource's settings, e.g. ui_if = \"enabled\"");
            continue;
        }
        if (e.key != "ui")
            fail("[client] has an unknown key \"" + e.key + "\" (ui, ui_if, stream)");
        if (!e.value.is_array())
            fail("[client] ui must be a list of folders, e.g. ui = [\"ui/shop\"]");
        for (const auto &f : e.value.as_array()) {
            if (!f.is_string() || !validRelative(f.as_string()))
                fail("[client] ui: each entry is a folder inside the resource, like \"ui/shop\" (letters, digits, . _ -; no hidden "
                     "or parent folders)");
            if (std::find(folders.begin(), folders.end(), f.as_string()) != folders.end())
                fail("[client] ui lists \"" + f.as_string() + "\" twice");
            folders.push_back(f.as_string());
        }
    }
    return folders;
}

Page readPage(const fs::path &resourceDir, const std::string &resource, const std::string &folder,
              std::map<std::string, std::string> &blobs, const Limits &limits) {
    std::error_code ec;
    const fs::path root = resourceDir / fs::path(folder);
    if (fs::is_symlink(root, ec) || !fs::is_directory(root, ec))
        fail("[client] ui \"" + folder + "\" is not a folder in the resource");
    Page page;
    page.resource = resource;
    page.folder = folder;
    for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const auto rel = it->path().lexically_relative(root).generic_string();
        if (it->is_symlink(ec))
            fail(folder + "/" + rel + ": links are not sent to players");
        if (it->is_directory(ec)) {
            if (!validRelative(rel))
                fail(folder + "/" + rel + ": folder names use letters, digits, . _ - and are not hidden");
            continue;
        }
        if (!it->is_regular_file(ec))
            fail(folder + "/" + rel + ": not a regular file");
        if (!validRelative(rel))
            fail(folder + "/" + rel + ": file names use letters, digits, . _ -, are not hidden, at most 8 folders deep");
        if (!allowedExtension(rel))
            fail(folder + "/" + rel + ": this kind of file is not sent to players (pages, styles, scripts, JSON, images, fonts, "
                 "audio and video are)");
        const auto size = it->file_size(ec);
        if (ec || size > limits.perResource)
            fail(folder + "/" + rel + ": larger than " + std::to_string(limits.perResource >> 20) + " MiB");
        if (page.files.size() >= limits.filesPerPage)
            fail(folder + ": more than " + std::to_string(limits.filesPerPage) + " files");
        auto bytes = readAll(it->path(), size);
        File f{rel, sha256Hex(bytes), static_cast<std::uint32_t>(size)};
        page.bytes += size;
        blobs.emplace(f.hash, std::move(bytes));
        page.files.push_back(std::move(f));
    }
    if (ec)
        fail(folder + ": " + ec.message());
    std::sort(page.files.begin(), page.files.end(), [](const File &a, const File &b) { return a.path < b.path; });

    const auto manifest = std::find_if(page.files.begin(), page.files.end(), [](const File &f) { return f.path == "manifest.json"; });
    if (manifest == page.files.end())
        fail(folder + ": manifest.json is missing (id, version, title, entry, permissions; docs/UI_RESOURCES.md)");
    auto json = msix::server::Json::parse(blobs.at(manifest->hash));
    if (!json || !json.value().is_object())
        fail(folder + "/manifest.json: not a JSON object");
    const auto &m = json.value();
    const auto *id = m.find("id");
    if (!id || !id->is_string() || !validPageId(id->as_string()))
        fail(folder + "/manifest.json: id is 1-40 of a-z 0-9 - (it names the page in the player's game)");
    if (reservedPageId(id->as_string()))
        fail(folder + "/manifest.json: id \"" + id->as_string() + "\" belongs to SixM's own interface; pick another");
    page.id = id->as_string();
    const auto *version = m.find("version");
    if (!version || !version->is_string() || !validVersion(version->as_string()))
        fail(folder + "/manifest.json: version is required, like \"1.0.0\"");
    page.version = version->as_string();
    std::string entry = "index.html";
    if (const auto *e = m.find("entry")) {
        if (!e->is_string())
            fail(folder + "/manifest.json: entry must be a file name");
        entry = e->as_string();
    }
    if (std::none_of(page.files.begin(), page.files.end(), [&](const File &f) { return f.path == entry; }))
        fail(folder + "/manifest.json: entry \"" + entry + "\" is not in the folder");
    // A server's page talks to the resource that ships it and to nothing else: its own methods and
    // events (app.call / app.events under "<resource>."), and keyboard focus. The client enforces
    // the same rule; checking it here tells the author at start instead of in a player's log.
    if (const auto *perms = m.find("permissions")) {
        if (!perms->is_array())
            fail(folder + "/manifest.json: permissions must be a list");
        const std::string own = resource + ".";
        for (const auto &p : perms->as_array()) {
            const std::string text = p.is_string() ? p.as_string() : std::string();
            if (!serverPagePermission(text, resource))
                fail(folder + "/manifest.json: permission \"" + text.substr(0, 80) + "\" is not for a server's page; it may use \"app.call:" +
                     own + "*\", \"app.events:" + own + "*\" and \"ui.focus\"");
        }
    }
    if (const auto *sixm = m.find("sixm"); sixm && sixm->is_object()) {
        if (const auto *listed = sixm->find("listed"); listed && !listed->is_bool())
            fail(folder + "/manifest.json: sixm.listed is true or false (false: not in F8 > Online > Server Pages)");
        if (const auto *d = sixm->find("domain"); d && d->is_string() && (d->as_string() == "menus" || d->as_string() == "hud"))
            fail(folder + "/manifest.json: a server's page runs in its own sandbox; remove sixm.domain \"" + d->as_string() + "\"");
        if (const auto *key = sixm->find("hotkey"); key && !key->is_null()) {  // the game would quietly give it another one
            const std::string name = key->is_string() ? key->as_string() : "";
            if (name.size() != 2 || (name[0] != 'F' && name[0] != 'f') || name[1] < '2' || name[1] > '6')
                page.warnings.push_back(folder + "/manifest.json: sixm.hotkey is F2, F3, F4, F5 or F6" + (name.empty() ? "" : ", not \"" + name.substr(0, 20) + "\"") +
                                        ": the page gets a free one of those, or none");
        }
    }

    // Mistakes that leave a page drawn but dead (it is still sent; the author sees why at start):
    // inline code, which the page's Content-Security-Policy blocks, and methods the UI host does not know
    // (api.json missing, or a method's permission other than "app.call:<method>"), so msix.request fails
    // inside the page and nothing reaches the server. 0.2.40's acme.hello test page had both.
    bool grantsCalls = false;
    if (const auto *perms = m.find("permissions"); perms && perms->is_array())
        for (const auto &p : perms->as_array())
            grantsCalls = grantsCalls || (p.is_string() && p.as_string().starts_with("app.call:"));
    for (const auto &f : page.files) {
        const auto dot = f.path.rfind('.');
        std::string ext = dot == std::string::npos ? std::string() : f.path.substr(dot);
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext == ".html" || ext == ".htm")
            if (const auto what = inlineScriptIn(blobs.at(f.hash)); !what.empty())
                page.warnings.push_back(folder + "/" + f.path + " has " + what +
                                        ": the page's Content-Security-Policy blocks it (script-src 'self'), so that code never "
                                        "runs; put it in a .js file and load it with <script src=\"...\">");
    }
    const auto api = std::find_if(page.files.begin(), page.files.end(), [](const File &f) { return f.path == "api.json"; });
    if (grantsCalls && api == page.files.end()) {
        page.warnings.push_back(folder + ": no api.json, so the page's msix.request calls fail before they reach the server; "
                                "list each method, e.g. {\"methods\":{\"" + resource + ".ping\":{\"permission\":\"app.call:" +
                                resource + ".ping\"}}}");
    } else if (api != page.files.end()) {
        auto doc = msix::server::Json::parse(blobs.at(api->hash));
        const auto *methods = doc && doc.value().is_object() ? doc.value().find("methods") : nullptr;
        if (!methods || !methods->is_object())
            page.warnings.push_back(folder + "/api.json: no \"methods\" object, so the page's msix.request calls fail");
        else
            for (const auto &[name, def] : methods->as_object()) {
                const auto *perm = def.is_object() ? def.find("permission") : nullptr;
                const std::string p = perm && perm->is_string() ? perm->as_string() : std::string();
                if (!apiMethodPermission(name, p))
                    page.warnings.push_back(folder + "/api.json: method " + name + " needs \"permission\": \"app.call:" + name +
                                            "\" (it has \"" + p + "\"); otherwise the UI host leaves it out and msix.request fails");
            }
    }

    page.index = "{\"id\":\"" + page.id + "\",\"version\":\"" + page.version + "\",\"files\":[";
    for (std::size_t i = 0; i < page.files.size(); ++i)
        page.index += (i ? ",[\"" : "[\"") + page.files[i].path + "\",\"" + page.files[i].hash + "\"," +
                      std::to_string(page.files[i].size) + "]";
    page.index += "]}";
    page.digest = sha256Hex(page.index);
    blobs.emplace(page.digest, page.index);
    return page;
}

std::vector<Problem> Store::addResource(const std::string &resource, const fs::path &dir) {
    std::vector<Page> added;
    std::map<std::string, std::string> blobs;
    try {
        const auto folders = clientFolders(dir);
        if (folders.size() > limits_.pagesPerResource)
            fail("[client] ui lists more than " + std::to_string(limits_.pagesPerResource) + " pages");
        std::uint64_t bytes = 0;
        for (const auto &f : folders) {
            auto page = readPage(dir, resource, f, blobs, limits_);
            for (const auto &p : pages_)
                if (p.id == page.id)
                    fail(f + ": page id \"" + page.id + "\" is already sent by " + p.resource);
            for (const auto &p : added)
                if (p.id == page.id)
                    fail(f + ": page id \"" + page.id + "\" is used twice");
            bytes += page.bytes;
            added.push_back(std::move(page));
        }
        if (bytes > limits_.perResource)
            fail("its pages are " + std::to_string(bytes) + " bytes together; at most " + std::to_string(limits_.perResource >> 20) +
                 " MiB per resource");
        if (pages_.size() + added.size() > limits_.pagesPerServer)
            fail("the server would send more than " + std::to_string(limits_.pagesPerServer) + " pages");
        if (total_ + bytes > limits_.perServer)
            fail("the server's pages would pass " + std::to_string(limits_.perServer >> 20) + " MiB");
        total_ += bytes;
    } catch (const std::exception &e) {
        return {{resource, e.what()}};
    }
    for (auto &[hash, bytes] : blobs)
        blobs_.emplace(hash, std::move(bytes));
    for (auto &p : added)
        pages_.push_back(std::move(p));
    return {};
}

void Store::clear() {
    pages_.clear();
    blobs_.clear();
    total_ = 0;
}

const std::string *Store::blob(std::string_view hash) const {
    const auto it = blobs_.find(hash);
    return it == blobs_.end() ? nullptr : &it->second;
}

std::string Store::indexEvent() const {
    std::string out = "{\"t\":\"event\",\"name\":\"content.index\",\"script\":false,\"data\":{\"pages\":[";
    for (std::size_t i = 0; i < pages_.size(); ++i) {
        const auto &p = pages_[i];
        out += std::string(i ? "," : "") + "{\"id\":\"" + p.id + "\",\"resource\":\"" + p.resource + "\",\"version\":\"" + p.version +
               "\",\"digest\":\"" + p.digest + "\",\"files\":" + std::to_string(p.files.size()) + ",\"bytes\":" + std::to_string(p.bytes) + "}";
    }
    return out + "]}}";
}

} // namespace sixm::content
