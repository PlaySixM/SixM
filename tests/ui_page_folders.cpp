// A server page whose folder Windows does not let its UI host read: rights of its own on one file, a refusal, a folder whose
// rights this user cannot change (as if Administrators owned it), a link. The page comes from a fresh folder then, and when
// there is none the player is told, with a code, instead of looking at nothing.
//
//   sixm-ui-page-folders-test <empty folder> [<synthetic_ui_peer.exe>]
//
// With the peer (MSix runtime tests; no CEF, no window) a real process in a real AppContainer checks and reads each folder as
// the CEF host does. Without it only the game's side is checked.
#include "adapters/ui/container_acl.hpp"
#include "adapters/ui/game_ui.hpp"
#include "client/content_fetch.hpp"

#include <aclapi.h>
#include <d3d11.h>
#include <sddl.h>
#include <wrl/client.h>

#include <chrono>
#include <fstream>
#include <iostream>
#include <thread>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "advapi32.lib")

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
using sixm::client::ContentFetcher;

namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
    std::cout << (ok ? "ok   " : "FAIL ") << what << "\n";
    failures += !ok;
}

class NoServer final : public sixm::ui::UiServer {
  public:
    void forward(std::string, std::function<void(std::string)>) override {}
    void take_events(std::vector<std::string>&) override {}
};

/// The access list as SDDL; "<me>" is this user. Protected: nothing comes from the folder above.
bool rights(const fs::path& p, std::string sddl) {
    HANDLE token = nullptr;
    alignas(TOKEN_USER) unsigned char user[256];
    DWORD n = 0;
    LPSTR me = nullptr;
    OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token);
    GetTokenInformation(token, TokenUser, user, sizeof user, &n);
    CloseHandle(token);
    ConvertSidToStringSidA(reinterpret_cast<TOKEN_USER*>(user)->User.Sid, &me);
    for (std::size_t at; (at = sddl.find("<me>")) != std::string::npos;)
        sddl.replace(at, 4, me);
    LocalFree(me);
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr))
        return false;
    const bool ok = SetFileSecurityW(p.c_str(), DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, sd) != FALSE;
    LocalFree(sd);
    return ok;
}
// OW: the owner's own right to change the access list is taken away, so this user stands there like before someone else's folder.
// (It may still be deleted, so that the test can clean up.)
constexpr const char* locked = "D:P(A;OICI;FRFXSD;;;OW)(A;OICI;FRFXSD;;;<me>)";

const std::map<std::string, std::string> pageFiles{
    {"manifest.json", R"({"id":"still","version":"1.0.0","title":"Still","entry":"index.html","permissions":[]})"},
    {"index.html", "<!doctype html><title>still</title>"},
    {"img/a.svg", "<svg/>"}};

/// A client's content cache with the page in it, as if a server had sent it.
struct Cache {
    std::map<std::string, std::string> blobs;
    std::string digest;
    int asked = 0;

    Cache() {
        std::string index;
        for (const auto& [path, data] : pageFiles) {
            const auto hash = sixm::content::sha256Hex(data);
            blobs[hash] = data;
            index += (index.empty() ? "" : ",") + ("[\"" + path + "\",\"" + hash + "\"," + std::to_string(data.size()) + "]");
        }
        index = "{\"id\":\"still\",\"files\":[" + index + "]}";
        digest = sixm::content::sha256Hex(index);
        blobs[digest] = index;
    }
    std::vector<ContentFetcher::Page> join(ContentFetcher& fetch) {
        asked = 0;
        (void)fetch.notice("{\"t\":\"event\",\"name\":\"content.index\",\"script\":false,\"data\":{\"pages\":[{\"id\":\"still\",\"resource\":\"online.still\","
                           "\"version\":\"1.0.0\",\"digest\":\"" + digest + "\",\"bytes\":100}]}}", 1);
        for (sixm::Id now = 2; now < 20 && !fetch.idle(); ++now) {
            std::vector<std::pair<sixm::Id, std::string>> wanted;
            fetch.tick(now, [&](sixm::Id request, const std::string& hash, std::uint32_t) { return wanted.emplace_back(request, hash), true; });
            for (const auto& [request, hash] : wanted) {
                ++asked;
                sixm::Message m{};
                m.request = request;
                const auto& data = blobs[hash];
                m.total = static_cast<std::uint32_t>(data.size());
                m.blob.assign(reinterpret_cast<const std::uint8_t*>(data.data()), reinterpret_cast<const std::uint8_t*>(data.data()) + data.size());
                fetch.blob(m, now);
            }
        }
        return fetch.pages();
    }
};

struct Shown {
    bool added = false, ready = false, closed = false;
    long long ms = 0;
    std::string said;
    std::vector<std::string> told;
};
/// The page through the game's UI: its folder checked and granted; with the peer also opened in its container.
Shown show(const fs::path& host, bool peer, const ContentFetcher::Page& page, ContentFetcher* fetch, int times = 1) {
    static int run = 0;
    Shown out;
    sixm::ui::GameUiConfig c;
    c.host = host;
    c.container_prefix = L"sixm.test.fold" + std::to_wstring(++run);
    c.profileId = std::to_string(GetCurrentProcessId());
    c.say = [&](const std::string& line) { out.said += line + "\n"; };
    c.tell = [&](const std::string& line) { out.told.push_back(line); };
    NoServer server;
    sixm::ui::GameUi ui(c, server);
    if (!ui.prepare())
        return out;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device,
                                 nullptr, &ctx)) &&
        FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device,
                                 nullptr, &ctx)))
        return out;
    ui.device_created(device.Get());
    ui.start(msix::rt::ui::adapter_luid(device.Get()), 1280, 720, 1.f);
    sixm::ui::ServerPage p{page.id, page.resource, page.digest, page.root, {}};
    if (fetch)
        p.another = [&](const fs::path& bad) { return fetch->another(page.id, page.digest, bad); };
    for (int i = 0; i < times; ++i)
        ui.set_server_pages({p});
    out.added = ui.stats().server_pages_added == 1;
    if (out.added && peer) {
        const auto t0 = std::chrono::steady_clock::now();
        const auto ms = [&] { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count(); };
        (void)ui.toggle(page.id);
        while (!out.ready && ui.menu_open() && ms() < 15000) {
            ui.pump();
            ui.render(ctx.Get(), nullptr, 1280, 720);
            out.ready = out.said.find("view ready: " + page.id) != std::string::npos;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        out.ms = ms();
        out.closed = !ui.menu_open();
    }
    ui.stop();
    ui.release();
    return out;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (argc < 2)
        return 2;
    const fs::path work = fs::absolute(argv[1]) / std::to_wstring(GetCurrentProcessId());
    const bool peer = argc > 2;
    std::error_code ec;
    fs::create_directories(work / "host" / "ui");
    fs::create_directories(work / "temp");
    SetEnvironmentVariableW(L"TMP", (work / "temp").c_str()); // the last place a page may lie in
    SetEnvironmentVariableW(L"TEMP", (work / "temp").c_str());
    const fs::path host = work / "host" / "msix_cef_ui_host.exe";
    if (peer)
        fs::copy_file(argv[2], host);
    else
        std::ofstream(host) << "not started here";

    Cache server;
    struct Case {
        const char* name;
        const char* expect; ///< where the page is shown from, relative to its cache; "" = nowhere, the player is told
        std::function<bool(const fs::path& cache, const fs::path& root)> spoil;
    };
    const auto usual = "pages/" + server.digest, fresh = usual + "-new", outside = "../temp/SixM/pages/" + server.digest;
    const Case cases[] = {
        {"a good folder", usual.c_str(), [](auto&, auto&) { return true; }},
        {"a file that takes no rights from its folder", fresh.c_str(),
         [](auto&, auto& root) { return rights(root / "still" / "index.html", "D:P(A;;FA;;;<me>)"); }},
        {"a file that refuses app containers", fresh.c_str(),
         [](auto&, auto& root) { return rights(root / "still" / "index.html", "D:P(D;;FR;;;AC)(A;;FA;;;<me>)(A;;FR;;;AC)"); }},
        {"a folder whose rights this user cannot change", fresh.c_str(), [](auto&, auto& root) { return rights(root, locked); }},
        {"the same for all pages: a folder outside the cache", outside.c_str(),
         [](auto& cache, auto& root) { return rights(root, locked) && rights(cache / "pages", locked); }},
        {"a link in the page's folder", fresh.c_str(),
         [](auto& cache, auto& root) {
             std::error_code e;
             fs::rename(root / "still", cache / "elsewhere", e);
             const std::wstring cmd = L"cmd /c mklink /J \"" + (root / "still").wstring() + L"\" \"" + (cache / "elsewhere").wstring() + L"\" >nul";
             return !e && _wsystem(cmd.c_str()) == 0;
         }},
        {"no folder at all can be used", "",
         [&](auto& cache, auto& root) {
             std::error_code e;
             fs::remove_all(work / "temp" / "SixM", e);
             return rights(root, locked) && rights(cache / "pages", locked) && rights(work / "temp", locked);
         }},
    };
    int n = 0;
    for (const auto& t : cases) {
        const fs::path cache = work / ("cache" + std::to_string(++n));
        const std::string name = t.name;
        ContentFetcher fetch(cache);
        auto pages = server.join(fetch);
        if (pages.size() != 1 || !t.spoil(cache, pages[0].root)) {
            check(false, name + ": could not be set up");
            continue;
        }
        ContentFetcher next(cache); // the next join finds the page in the cache
        pages = server.join(next);
        check(pages.size() == 1 && server.asked == 0, name + ": nothing is downloaded again");
        if (pages.size() != 1)
            continue;
        const auto r = show(host, peer, pages[0], &next, 2);
        const bool nowhere = !*t.expect;
        if (nowhere) {
            check(!r.added && r.told.size() == 1 && r.told[0].find("Still could not open (SIXM-UI-1003)") == 0 && r.told[0].size() < 96,
                  name + ": the player is told once, in words that fit the game's note");
        } else {
            const auto at = (cache / t.expect).lexically_normal();
            check(r.added && r.told.empty() && fs::exists(at / "still" / "index.html") &&
                      (at == pages[0].root) == (r.said.find("laid out anew") == std::string::npos),
                  name + ": shown from " + std::string(t.expect).substr(0, 24));
            if (peer)
                check(r.ready, name + ": its UI host reads it inside the container");
        }
        if (failures)
            std::cout << r.said;
    }
    if (peer) { // the peer serves only "still", so it refuses this page's folder as the CEF host refuses a wrong one
        const auto root = work / "refused";
        fs::create_directories(root / "other");
        std::ofstream(root / "other" / "manifest.json") << R"({"id":"other","version":"1.0.0","title":"A page with a very long title \u00e9\u00e9\u00e9","entry":"index.html","permissions":[]})";
        std::ofstream(root / "other" / "index.html") << "<p>other</p>";
        const auto r = show(host, true, {"other", "online.other", "1.0.0", std::string(64, 'a'), root}, nullptr);
        check(r.said.find("--content-root refused: no folder for resource still: Windows error 2") != std::string::npos, "refused by its UI host: the reason is in the game's log");
        check(r.added && !r.ready && r.closed && r.ms < 5000 && r.told.size() == 1 && r.told[0].size() < 96,
              "refused by its UI host: closed after " + std::to_string(r.ms) + " ms, and the player is told once");
        if (failures)
            std::cout << r.said;
    }
    {   // A file of the page is gone or changed: the page is laid out again, not shown broken for ever.
        const fs::path cache = work / "cache-gone";
        ContentFetcher fetch(cache), next(cache), third(cache);
        auto pages = server.join(fetch);
        if (pages.size() == 1)
            fs::remove(pages[0].root / "still" / "index.html");
        pages = server.join(next);
        check(pages.size() == 1 && server.asked == 0 && fs::exists(pages[0].root / "still" / "index.html"), "a file taken out of the page's folder is put back");
        // A player renames the whole content folder with SixM closed.
        fs::rename(cache, work / "cache-renamed", ec);
        pages = server.join(third);
        check(!ec && pages.size() == 1 && server.asked == 4 && fs::exists(pages[0].root / "still" / "index.html"), "a renamed content folder is downloaded anew");
    }
    fs::remove_all(work, ec);
    if (ec)
        std::cout << "left behind: " << work.string() << "\n";
    std::cout << (failures ? "failed" : "passed") << "\n";
    return failures ? 1 : 0;
}
