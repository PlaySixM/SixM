// A009 combined runtime + gameplay consumer for SixM: SynthApp (runtime ABI), the real CEF
// UI host through the C003 UI bridge, and the SixM dedicated server's gameplay services. Every page
// call (characters, bank, inventory, HUD) is forwarded to the server as a `ui` command and answered
// from the real services for this connection's own character; the reply reaches the page
// asynchronously. Derived from the runtime's UI demo (MSix-runtime b0fd09e, read-only).
//
// consumer-args (comma separated):
//   host=<absolute path to msix_cef_ui_host.exe>   required (a copy owned by SixM)
//   server=<ipv4>:<port>   the SixM server (TCP)       required
//   login=<credential>     e.g. synthetic:ava          required
//   script                 automated scenario with checks (prints "[a009] PASS/FAIL ..."), then idles
//   shots=<absolute dir>   PNG screenshots of the composited frame at each milestone
//   pace                   16 ms per frame
//   first=<name>,last=<name>  the name the scripted creator types (default Ava Lindqvist)
//   c005                   multiplayer steps after the A009 scenario: see the other player move, buy
//                          an item and drop it through the inventory page, disconnect and reconnect
//   keep                   keep the AppContainer profiles (and the UI hosts' logs) after exit
// Keys (game-owned, never sent to pages): F2 character, F3 inventory, F4 bank, F5 HUD on/off, F9 kill the
// menus UI host (recovery), F7 disconnect from / reconnect to the server. Esc returns keyboard focus to
// the game.
//
// C005: the session's adapter is the SynthApp adapter (runtime_adapter.hpp), so the same
// connection that carries this player's gameplay also replicates the other players: each one is a
// SynthApp remote entity that moves with its server poses, and this player's SynthApp movement
// (WASD in a window, a scripted walk headless) is sent to the server as intent. The AppContainers
// are per player (sixm.synthapp.ui.menus.<login name>), so two clients on one PC never share one.
#include "msix/runtime/msix_rt_abi_character.h"
#include "msix/runtime/msix_rt_bootstrap.h"
#include "msix/runtime/sdk/consumer.hpp"
#include "msix/runtime/ui_bridge/bridge.hpp"
#include "msix/runtime/sdk/gameplay_mapping.hpp"
#include "msix/runtime/sdk/json.hpp"

#include "adapters/synthapp/runtime_adapter.hpp"
#include "adapters/ui/game_ui.hpp"
#include "client/session.hpp"
#include "networking/endpoint.hpp"

#include <deque>
#include <map>

#include <d3d11.h>
#include <tlhelp32.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <set>
#include <string>
#include <vector>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

using namespace msix::rt;
using Microsoft::WRL::ComPtr;
namespace gm = msix::rt::gameplay;

namespace {

using Clock = std::chrono::steady_clock;

// SynthApp's character model for A006 appearances (same binding as the runtime's UI demo).
gm::AppearanceBinding citizen_binding() {
    gm::AppearanceBinding b;
    b.archetypes = {{"citizen", "synth.citizen"}};
    gm::ArchetypeBinding a;
    a.skin_tone = "colour.skin";
    a.eye_color = "colour.eyes";
    a.hair_style = "hair.style";
    a.hair_color = "hair.colour";
    a.hair_highlight = "hair.highlight";
    a.facial_hair_style = "beard.style";
    a.facial_hair_color = "beard.colour";
    a.facial_hair_opacity = "beard.density";
    a.face_mother = "face.mother";
    a.face_father = "face.father";
    a.face_mix = "face.mix";
    a.face_morphs = {{"jaw", "face.jaw"}, {"nose", "face.nose"}, {"eyes", "face.eyes"}, {"brow", "face.brow"}, {"cheeks", "face.cheeks"}};
    a.body = {{"height", "body.height"}, {"build", "body.build"}};
    a.clothing = {{"top", {"outfit.top", ""}}, {"legs", {"outfit.legs", ""}}, {"shoes", {"outfit.feet", ""}}};
    a.accessories = {{"hat", {"acc.hat", ""}}, {"glasses", {"acc.glasses", ""}}, {"watch", {"acc.watch", ""}}};
    b.by_runtime_archetype["synth.citizen"] = a;
    return b;
}

std::string dump(const json::Value& v) {
    std::string o;
    if (v.is_null())
        o = "null";
    else if (v.is_bool())
        o = v.boolean() ? "true" : "false";
    else if (v.is_number()) {
        char b[40];
        if (v.is_integer())
            std::snprintf(b, sizeof(b), "%lld", static_cast<long long>(v.number()));
        else
            std::snprintf(b, sizeof(b), "%.17g", v.number());
        o = b;
    } else if (v.is_string())
        json::quote(o, v.string());
    else if (v.is_array()) {
        o = "[";
        bool f = true;
        for (auto& x : v.array()) {
            o += (f ? "" : ",") + dump(x);
            f = false;
        }
        o += "]";
    } else {
        o = "{";
        bool f = true;
        for (auto& [k, x] : v.object()) {
            if (!f)
                o += ",";
            f = false;
            json::quote(o, k);
            o += ":" + dump(x);
        }
        o += "}";
    }
    return o;
}

/// This player's connection to the SixM server: login, then page calls forwarded as `ui`
/// commands (async: request id -> the page's call), server notices carrying UI events.
class ServerLink final : public sixm::ui::UiServer {
public:
    std::vector<std::string> log;      ///< "method ok" / "method failed: code"
    std::int64_t cash = -1, bank = -1; ///< whole dollars, from wallet replies and events
    std::vector<std::string> events;   ///< BRIDGE event JSON to broadcast to open views
    std::function<void(const std::string& method, const json::Value& result)> on_result;
    std::function<void(const std::string&)> say;
    int calls = 0, refused = 0, logins = 0;
    std::string welcome; ///< the last accepted login's reply

    /// `adapter`: the session's SixM adapter (C005: the A011 SynthApp adapter, which presents the
    /// other players and samples this player's intent). It outlives this link's sessions.
    void start(const std::string& address, unsigned port, std::string credential, sixm::Adapter& adapter) {
        credential_ = std::move(credential);
        adapter_ = &adapter;
        port_ = port;
        sixm::net::Options o;
        o.address = address;
        endpoint_ = sixm::net::makeEndpoint(o);
        connect();
    }
    /// A new connection and session (C005 reconnect); logs in again once active.
    void connect() {
        session_.reset(); // after a lost connection: retire its replicas before its socket goes
        io_ = endpoint_->connect(port_);
        session_ = std::make_unique<sixm::ClientSession>(*adapter_, *endpoint_, *io_, false, sixm::millis(), sixm::gameplayCapability);
        session_->onText = [this](const sixm::Message& m) { on_text(m); };
        login_sent_ = logged_in_ = lost_ = false;
    }
    /// Leaves cleanly (Bye, then waits for the server to close). The session's replicas are retired
    /// from SynthApp; calls still waiting fail, later page calls wait for the next login.
    bool disconnect() {
        bool clean = false;
        if (session_ && session_->active() && !lost_) {
            try {
                session_->leave();
                clean = true;
            } catch (const std::exception& e) {
                if (say)
                    say(std::string("leave failed: ") + e.what());
            }
        }
        fail_pending("server_unavailable", "disconnected from the game server");
        session_.reset();
        io_.reset();
        logged_in_ = false;
        return clean;
    }
    bool connected() const { return session_ != nullptr && !lost_; }
    const sixm::ClientSession* session() const { return session_.get(); }
    bool logged_in() const { return logged_in_; }
    /// A game command (not a page call), e.g. "buy water 2": the reply text is the server's own.
    void command(const std::string& line, std::function<void(bool ok, const std::string& text)> done) {
        Call c{0, line, line, nullptr, std::move(done)};
        if (lost_ || !logged_in_) {
            log.push_back(line + " failed: not_logged_in");
            c.raw(false, "not logged in");
            return;
        }
        send(std::move(c));
    }
    void pump() {
        if (!session_ || lost_)
            return;
        try {
            const auto now = sixm::millis();
            session_->receive(now);
            if (session_->active()) {
                if (!login_sent_) {
                    login_sent_ = true;
                    session_->sendText(sixm::Kind::login, credential_);
                }
                while (logged_in_ && !queue_.empty()) {
                    send(std::move(queue_.front()));
                    queue_.pop_front();
                }
                session_->update(now);
            }
            io_->flush();
        } catch (const std::exception& e) {
            lost_ = true;
            if (say)
                say(std::string("server connection lost: ") + e.what());
            fail_pending("server_unavailable", "the game server is not reachable");
        }
    }
    /// A page call; `done` receives the BRIDGE reply.
    void forward(std::string call_json, std::function<void(std::string)> done) override {
        json::Value v;
        json::ParseError err;
        std::int64_t id = 0;
        std::string method;
        if (json::parse(call_json, v, err) && v.is_object()) {
            if (auto* i = v.find("id"); i && i->is_number())
                id = static_cast<std::int64_t>(i->number());
            if (auto* m = v.find("method"); m && m->is_string())
                method = m->string();
        }
        ++calls;
        if (call_json.size() + 3 > sixm::maxText) { // refused, never truncated
            ++refused;
            log.push_back(method + " failed: too_large");
            done(error_reply(id, "too_large", "the call is larger than 4 KiB"));
            return;
        }
        if (lost_) { // (C010: was called after `done` had been moved into the call)
            ++refused;
            log.push_back(method + " failed: server_unavailable");
            done(error_reply(id, "server_unavailable", "the game server is not reachable"));
            return;
        }
        Call c{id, method, "ui " + call_json, std::move(done)};
        if (!logged_in_)
            queue_.push_back(std::move(c));
        else
            send(std::move(c));
    }
    void take_events(std::vector<std::string>& out) override {
        out.insert(out.end(), std::make_move_iterator(events.begin()), std::make_move_iterator(events.end()));
        events.clear();
    }
    void leave() { (void)disconnect(); }

private:
    struct Call {
        std::int64_t call_id;
        std::string method, line;
        std::function<void(std::string)> done;          ///< a page call: receives the BRIDGE reply
        std::function<void(bool, const std::string&)> raw; ///< a game command: receives the text
    };
    void fail_pending(const char* code, const char* message) {
        for (auto& [id, c] : pending_) {
            log.push_back(c.method + " failed: " + code);
            if (c.raw)
                c.raw(false, message);
            else
                c.done(error_reply(c.call_id, code, message));
        }
        pending_.clear();
    }
    static std::string error_reply(std::int64_t id, const char* code, const char* message) {
        return "{\"t\":\"reply\",\"id\":" + std::to_string(id) + ",\"ok\":false,\"code\":\"" + code + "\",\"message\":\"" + message + "\"}";
    }
    void send(Call c) {
        const auto request = session_->sendText(sixm::Kind::command, c.line);
        pending_[request] = std::move(c);
    }
    void wallet_from(const json::Value& r) {
        if (auto* c = r.find("cash"); c && c->is_number())
            cash = static_cast<std::int64_t>(c->number());
        if (auto* b = r.find("bank"); b && b->is_number())
            bank = static_cast<std::int64_t>(b->number());
    }
    void on_text(const sixm::Message& m) {
        if (m.kind == sixm::Kind::notice) {
            if (!m.text.empty() && m.text.front() == '{') { // a UI event for the pages
                json::Value v;
                json::ParseError err;
                if (json::parse(m.text, v, err))
                    if (auto* n = v.find("name"); n && n->is_string() && n->string() == "wallet.changed")
                        if (auto* d = v.find("data"))
                            wallet_from(*d);
                events.push_back(m.text);
            } else if (say)
                say("server: " + m.text);
            return;
        }
        if (m.request == 0) { // the login result
            logged_in_ = m.status == 0;
            if (logged_in_) {
                ++logins;
                welcome = m.text;
            }
            if (say)
                say(std::string(logged_in_ ? "logged in: " : "login refused: ") + m.text);
            if (!logged_in_) {
                for (auto& c : queue_)
                    c.done(error_reply(c.call_id, "not_logged_in", "login was refused"));
                queue_.clear();
            }
            return;
        }
        auto it = pending_.find(m.request);
        if (it == pending_.end())
            return; // a late reply after the page gave up
        Call c = std::move(it->second);
        pending_.erase(it);
        if (c.raw) {
            const bool ok = m.status == 0;
            log.push_back(c.method + (ok ? " ok" : " failed: refused"));
            refused += !ok;
            c.raw(ok, m.text);
            return;
        }
        json::Value v;
        json::ParseError err;
        const bool parsed = json::parse(m.text, v, err) && v.is_object();
        const json::Value* ok = parsed ? v.find("ok") : nullptr;
        if (ok && ok->is_bool() && ok->boolean()) {
            log.push_back(c.method + " ok");
            if (auto* r = v.find("result")) {
                if (r->is_object())
                    wallet_from(*r);
                if (on_result)
                    on_result(c.method, *r);
            }
        } else {
            ++refused;
            const json::Value* code = parsed ? v.find("code") : nullptr;
            log.push_back(c.method + " failed: " + (code && code->is_string() ? code->string() : std::string("error")));
        }
        c.done(parsed ? m.text : error_reply(c.call_id, "error", "invalid server reply"));
    }

    sixm::Adapter* adapter_ = nullptr;
    unsigned port_ = 0;
    std::unique_ptr<sixm::net::Endpoint> endpoint_;
    std::unique_ptr<sixm::net::Connection> io_;
    std::unique_ptr<sixm::ClientSession> session_;
    std::string credential_;
    bool login_sent_ = false, logged_in_ = false, lost_ = false;
    std::deque<Call> queue_;
    std::map<sixm::Id, Call> pending_;
};

const char* cursor_name(std::uint32_t c) {
    switch (c) {
    case ui::kGameCursor: return "game";
    case MSIX_UI_IPC_CURSOR_POINTER: return "pointer";
    case MSIX_UI_IPC_CURSOR_HAND: return "hand";
    case MSIX_UI_IPC_CURSOR_IBEAM: return "ibeam";
    default: return "other";
    }
}

msix_rt_input_event ev(std::uint32_t kind, int x = 0, int y = 0, std::uint32_t vk = 0) {
    msix_rt_input_event e{};
    e.struct_size = sizeof(e);
    e.kind = kind;
    e.x = x;
    e.y = y;
    e.virtual_key = vk;
    if (kind == MSIX_RT_INPUT_MOUSE_DOWN || kind == MSIX_RT_INPUT_MOUSE_UP)
        e.button = MSIX_RT_BUTTON_LEFT;
    return e;
}

// Writes the render target (BGRA8/RGBA8) as a PNG with WIC.
bool save_png(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11RenderTargetView* rtv, const std::wstring& path) {
    ComPtr<ID3D11Resource> res;
    rtv->GetResource(&res);
    ComPtr<ID3D11Texture2D> tex;
    if (FAILED(res.As(&tex)))
        return false;
    D3D11_TEXTURE2D_DESC d{};
    tex->GetDesc(&d);
    const bool rgba = d.Format == DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BindFlags = 0;
    d.MiscFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> st;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &st)))
        return false;
    ctx->CopyResource(st.Get(), tex.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(st.Get(), 0, D3D11_MAP_READ, 0, &m)))
        return false;
    std::vector<std::uint8_t> px(static_cast<std::size_t>(d.Width) * d.Height * 4);
    for (UINT y = 0; y < d.Height; ++y) {
        const auto* src = static_cast<const std::uint8_t*>(m.pData) + static_cast<std::size_t>(y) * m.RowPitch;
        auto* dst = px.data() + static_cast<std::size_t>(y) * d.Width * 4;
        for (UINT x = 0; x < d.Width; ++x) {
            dst[x * 4 + 0] = src[x * 4 + (rgba ? 2 : 0)];
            dst[x * 4 + 1] = src[x * 4 + 1];
            dst[x * 4 + 2] = src[x * 4 + (rgba ? 0 : 2)];
            dst[x * 4 + 3] = 255; // the back buffer is opaque
        }
    }
    ctx->Unmap(st.Get(), 0);
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false;
    {
        ComPtr<IWICImagingFactory> f;
        ComPtr<IWICStream> s;
        ComPtr<IWICBitmapEncoder> enc;
        ComPtr<IWICBitmapFrameEncode> fr;
        WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
        ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
             SUCCEEDED(f->CreateStream(&s)) && SUCCEEDED(s->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
             SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
             SUCCEEDED(enc->Initialize(s.Get(), WICBitmapEncoderNoCache)) &&
             SUCCEEDED(enc->CreateNewFrame(&fr, nullptr)) && SUCCEEDED(fr->Initialize(nullptr)) &&
             SUCCEEDED(fr->SetSize(d.Width, d.Height)) && SUCCEEDED(fr->SetPixelFormat(&fmt)) &&
             SUCCEEDED(fr->WritePixels(d.Height, d.Width * 4, static_cast<UINT>(px.size()), px.data())) &&
             SUCCEEDED(fr->Commit()) && SUCCEEDED(enc->Commit());
    }
    if (SUCCEEDED(co))
        CoUninitialize();
    return ok;
}

// All processes descending from `root` (the UI host and the CEF processes it started).
std::vector<DWORD> process_tree(DWORD root) {
    std::vector<DWORD> out{root};
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return out;
    std::vector<std::pair<DWORD, DWORD>> all; // pid, parent
    PROCESSENTRY32W pe{sizeof(pe)};
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
        all.emplace_back(pe.th32ProcessID, pe.th32ParentProcessID);
    CloseHandle(snap);
    for (bool grew = true; grew;) {
        grew = false;
        for (auto& [pid, parent] : all)
            if (std::find(out.begin(), out.end(), parent) != out.end() && std::find(out.begin(), out.end(), pid) == out.end()) {
                out.push_back(pid);
                grew = true;
            }
    }
    return out;
}

// C010: the UI core (trust domains, views, page calls, server events) is sixm::ui::GameUi, shared with
// the overlay client for windowed game hosts.
using sixm::ui::Domain;

class Demo final : public ConsumerCallbacks, public InputHandler, public RenderHandler {
public:
    Status attach(msix_rt_provider_open_fn open, std::string_view args) {
        for (std::size_t p = 0; p <= args.size();) {
            const std::size_t e = std::min(args.find(',', p), args.size());
            const std::string kv(args.substr(p, e - p));
            if (kv.rfind("host=", 0) == 0)
                host_ = std::filesystem::path(kv.substr(5));
            else if (kv.rfind("shots=", 0) == 0)
                shots_ = std::filesystem::path(kv.substr(6));
            else if (kv.rfind("server=", 0) == 0)
                server_ = kv.substr(7);
            else if (kv.rfind("login=", 0) == 0)
                login_ = kv.substr(6);
            else if (kv == "script")
                script_ = true;
            else if (kv == "keep")
                keep_ = true;
            else if (kv == "pace")
                pace_ = true;
            else if (kv == "c005")
                c005_ = true;
            else if (kv.rfind("first=", 0) == 0)
                first_ = kv.substr(6);
            else if (kv.rfind("last=", 0) == 0)
                last_ = kv.substr(5);
            p = e + 1;
        }
        if (server_.find(':') == std::string::npos || login_.empty())
            return Status(Errc::invalid_argument, "a009: server=<ipv4>:<port> and login=<credential> are required");
        if (host_.empty() || !host_.is_absolute())
            return Status(Errc::invalid_argument, "cef demo: host=<absolute path to msix_cef_ui_host.exe> is required");
        if (!shots_.empty())
            std::filesystem::create_directories(shots_);

        OpenOptions o;
        o.consumer_name = "sixm.a009-gameplay";
        auto p = Provider::open(open, o);
        if (!p)
            return p.status();
        provider_ = std::move(*p);
        auto remote = provider_.remote_entities();
        if (!remote)
            return remote.status();
        remote_ = std::move(*remote);
        // C005: A011's SynthApp adapter for the session (remote players, this player's intent).
        auto intent = provider_.intent();
        if (!intent)
            return intent.status();
        intent_ = std::move(*intent);
        if (auto observer = provider_.local_observer())
            observer_ = std::move(*observer);
        adapter_ = std::make_unique<sixm::synthapp::RuntimeAdapter>(provider_, remote_, intent_, observer_);
        if (auto c = provider_.query(MSIX_RT_CAP_CHARACTER, 1, sizeof(msix_rt_character_api)))
            chr_ = static_cast<const msix_rt_character_api*>(*c);
        if (!chr_)
            return Status(Errc::unsupported, "cef demo: needs msix.character");
        if (auto st = provider_.start(*this); !st)
            return st;
        adapter_->start(); // SynthApp can already have a world
        auto in = provider_.input_events();
        auto rd = provider_.render_d3d11();
        if (!in || !rd)
            return Status(Errc::unsupported, "cef demo: needs msix.input.events and msix.render.d3d11");
        input_ = std::move(*in);
        render_ = std::move(*rd);
        auto ir = input_.register_handler(*this);
        auto rr = render_.register_handler(*this);
        if (!ir || !rr)
            return Status(Errc::internal, "cef demo: sink registration");
        input_reg_ = std::move(*ir);
        render_reg_ = std::move(*rr);

        // The game's character service validates against SynthApp's real catalogue.
        auto cat = gm::read_catalogue(chr_, nullptr);
        if (!cat)
            return cat.status();
        catalogue_ = std::move(*cat);
        for (auto& pr : gm::check_binding(binding_, catalogue_))
            say("binding note: " + pr.archetype + " " + pr.role + ": " + pr.problem);
        capabilities_ = gm::capabilities_json(gm::derive_capabilities(binding_, catalogue_, "citizen"));
        say("character capabilities: " + capabilities_);

        // The SixM server: this player's gameplay (login, characters, bank, inventory).
        link_.say = [this](const std::string& s) { say(s); };
        link_.on_result = [this](const std::string& method, const json::Value& r) {
            // The server accepted a look: show it on SynthApp's character.
            if (method == "characters.create" || method == "characters.select" || method == "characters.set_appearance")
                if (auto* a = r.find("appearance"); a && a->is_object()) {
                    const auto t = gm::translate_appearance(dump(*a), binding_, catalogue_);
                    if (t.ok())
                        apply_look(t);
                    else
                        say("server look not shown: " + t.rejected.front().path + " " + t.rejected.front().reason);
                }
        };
        try {
            const auto colon = server_.rfind(':');
            link_.start(server_.substr(0, colon), static_cast<unsigned>(std::stoul(server_.substr(colon + 1))), login_, *adapter_);
        } catch (const std::exception& e) {
            say(std::string("cannot reach the SixM server: ") + e.what());
            return Status(Errc::internal, "a009: cannot reach the SixM server");
        }

        // Two trust domains, two UI hosts, two AppContainers per player (sixm::ui::GameUi).
        sixm::ui::GameUiConfig uc;
        uc.host = host_;
        uc.profileId = login_.starts_with("synthetic:") ? login_.substr(10) : "host" + std::to_string(GetCurrentProcessId());
        uc.keep_profiles = keep_;
        uc.say = [this](const std::string& s) { say(s); };
        // Capabilities come from the runtime (what SynthApp can show); everything else goes to the server.
        uc.local_result = [this](const std::string& method) -> std::optional<std::string> {
            if (method != "characters.capabilities")
                return std::nullopt;
            link_.log.push_back("characters.capabilities ok");
            return capabilities_;
        };
        uc.on_reply = [this](const std::string& resource, const std::string&) {
            say("call from " + resource + ": " + link_.log.back());
        };
        ui_ = std::make_unique<sixm::ui::GameUi>(std::move(uc), link_);
        if (auto st = ui_->prepare(); !st)
            return st;
        domains_ = ui_->domains(); // prepare() builds the domains from the installed resources: take them after
        say("attached: real CEF UI hosts (the UI library msix_ui, pinned), AppContainer + private desktop + job");
        return {};
    }

    void detach() {
        const bool clean = link_.disconnect(); // Send Bye before waiting for CEF hosts to stop.
        if (ui_)
            ui_->stop();
        render_reg_.reset();
        input_reg_.reset();
        if (showcase_.world != 0 && remote_.holds(showcase_))
            (void)remote_.retire(showcase_);
        const unsigned live = remote_.provider_live_count();
        std::printf("[a009] summary passes=%d failures=%d calls=%d refused=%d looks_applied=%d menus_sessions=%d "
                    "hud_sessions=%d cash=%lld bank=%lld logins=%d clean_leave=%d remote_live=%u\n",
                    passes_, failures_, link_.calls, link_.refused, looks_applied_, domains_ ? domains_[0].sessions : 0,
                    domains_ ? domains_[1].sessions : 0, static_cast<long long>(link_.cash), static_cast<long long>(link_.bank),
                    link_.logins, int(clean), live);
        if (ui_) // bridges destroyed; AppContainer profiles deleted unless "keep"
            ui_->release();
        provider_.shutdown();
        remote_ = RemoteEntities{};
        input_ = InputEvents{};
        render_ = RenderD3D11{};
        adapter_.reset();
    }

    // ---- [presentation] ----
    void on_frame(const msix_rt_frame_info& f) override {
        frame_ = f.frame_index;
        if (f.world != 0 && showcase_.world == 0) {
            msix_rt_pose pose{};
            pose.position = {2, 0, 3};
            pose.orientation = quat_from_heading(180);
            if (auto h = remote_.create("synth.citizen", pose))
                showcase_ = *h;
        }
        if (!started_ && luid_known_ && width_ > 1) {
            started_ = true;
            const std::uint64_t bits = luid_bits_;
            const LUID l{static_cast<DWORD>(bits), static_cast<LONG>(bits >> 32)};
            ui_->start(l, width_, height_);
        }
        // The session: gameplay replies and events, the other players' poses, this player's intent.
        adapter_->begin_frame();
        link_.pump();
        try {
            adapter_->flush_poses();
        } catch (const std::exception& e) {
            if (!adapter_->failed)
                say(std::string("remote players not presented: ") + e.what());
            adapter_->failed = true;
        }
        report_players();
        ui_->pump();
        if (script_)
            step();
        const std::uint32_t cap = ui_->capture();
        if (cap != capture_) {
            capture_ = cap;
            (void)input_.set_capture(cap);
        }
        if (pace_ && (!script_done_ || (c005_ && !final_leave_))) // C005 keeps pace until its final leave
            Sleep(16);
    }

    void on_host_event(const msix_rt_host_event& e) override {
        if (adapter_)
            adapter_->on_host_event(e);
    }
    void on_entity_lost(msix_rt_entity_handle h, msix_rt_result) override {
        if (adapter_)
            adapter_->on_entity_lost(h);
    }

    // ---- [render] ----
    void on_device_event(std::uint32_t ev_, void* device, std::uint32_t w, std::uint32_t h, std::uint32_t) override {
        if (ev_ == MSIX_RT_DEVICE_CREATED) {
            auto* d = static_cast<ID3D11Device*>(device);
            ui_->device_created(d);
            const LUID l = ui::adapter_luid(d);
            luid_bits_ = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(l.HighPart)) << 32) | l.LowPart;
            luid_known_ = true;
            if (w > 1 && h > 1) {
                width_ = w;
                height_ = h;
            }
        } else if (ev_ == MSIX_RT_DEVICE_LOST || ev_ == MSIX_RT_DEVICE_DETACHED) {
            ui_->device_lost();
        }
    }
    void on_overlay(const msix_rt_d3d11_frame& f) override {
        width_ = f.width;
        height_ = f.height;
        auto* ctx = static_cast<ID3D11DeviceContext*>(f.context);
        auto* rtv = static_cast<ID3D11RenderTargetView*>(f.render_target);
        ui_->render(ctx, rtv, f.width, f.height); // HUD below, menus above
        if (!shot_.empty()) {
            const std::string name = shot_;
            shot_.clear();
            if (!shots_.empty()) {
                const auto path = shots_ / (name + ".png");
                say(std::string(save_png(static_cast<ID3D11Device*>(f.device), ctx, rtv, path.wstring()) ? "screenshot " : "screenshot FAILED ") +
                    path.string());
            }
        }
        if (probe_) { // pixel checks for the scripted run
            probe_(static_cast<ID3D11Device*>(f.device), ctx, rtv);
            probe_ = nullptr;
        }
    }

    // ---- [input] ----
    std::uint32_t on_input(const msix_rt_input_event& e) override {
        if ((e.kind == MSIX_RT_INPUT_KEY_DOWN || e.kind == MSIX_RT_INPUT_KEY_UP) && e.virtual_key == VK_F7) {
            if (e.kind == MSIX_RT_INPUT_KEY_DOWN && !(e.flags & MSIX_RT_INPUT_FLAG_REPEAT))
                toggle_connection();
            return MSIX_RT_INPUT_CONSUMED; // game-owned key: never reaches a page
        }
        return ui_->route_input(e) ? MSIX_RT_INPUT_CONSUMED : MSIX_RT_INPUT_PASS; // F2-F5, F9, then the pages
    }

private:
    void say(const std::string& s) {
        std::printf("[a009] %s\n", s.c_str());
        std::fflush(stdout); // the tests read the log while the game runs
    }
    void check(bool ok, const std::string& what) {
        (ok ? passes_ : failures_) += 1;
        say(std::string(ok ? "PASS " : "FAIL ") + what);
    }

    // ---- views (sixm::ui::GameUi) ----
    Domain& domain_of(const std::string& r) { return ui_->domain_of(r); }
    void toggle(const std::string& r) { ui_->toggle(r); }
    void toggle_connection() {
        if (link_.connected()) {
            const bool clean = link_.disconnect();
            players_.clear();
            say(std::string("disconnected from the server (") + (clean ? "clean leave" : "connection was already lost") + ")");
        } else {
            try {
                link_.connect();
                say("reconnecting to the server");
            } catch (const std::exception& e) {
                say(std::string("reconnect failed: ") + e.what());
            }
        }
    }
    // The other players this session presents in SynthApp: logs arrivals and departures, records
    // the distinct positions seen per player (movement), and prints A011's "sixm local/remote" lines.
    void report_players() {
        const auto* s = link_.session();
        if (!s || !s->active() || !s->replicas)
            return;
        const auto now = sixm::millis();
        const bool report = now >= next_report_;
        std::set<sixm::Id> visible;
        for (const auto& [id, replica] : s->replicas->visible()) {
            const auto pose = adapter_->presented(replica.handle);
            if (!pose)
                continue;
            visible.insert(id);
            auto& seen = moves_[id];
            if (!players_.count(id))
                say("player " + std::to_string(id) + " is here: presented as a SynthApp remote entity");
            if (seen.size() < 64)
                seen.insert({std::lround(pose->x * 10), std::lround(pose->y * 10)});
            if (report)
                std::printf("sixm remote %llu %llu %.3f %.3f\n", static_cast<unsigned long long>(id),
                            static_cast<unsigned long long>(adapter_->world()), pose->x, pose->y);
        }
        for (auto id : players_)
            if (!visible.count(id)) {
                say("player " + std::to_string(id) + " left");
                ++departures_;
            }
        players_ = std::move(visible);
        if (report) {
            if (auto local = adapter_->observeLocal())
                std::printf("sixm local %llu %.3f %.3f\n", static_cast<unsigned long long>(local->world), local->pose.x,
                            local->pose.y);
            next_report_ = now + 250;
        }
    }
    void apply_look(const gm::AppearanceTranslation& t) {
        if (showcase_.world == 0)
            return;
        const auto v = t.abi();
        msix_rt_appearance_issue issues[16]{};
        std::uint32_t n = 0;
        const msix_rt_result r = chr_->apply_appearance(chr_->self, showcase_, MSIX_RT_APPLY_ATOMIC, v.data(),
                                                        static_cast<std::uint32_t>(v.size()), issues, 16,
                                                        sizeof(msix_rt_appearance_issue), &n);
        if (succeeded(r)) {
            ++looks_applied_;
            say("SynthApp character synth.citizen now wears the new look (" + std::to_string(v.size()) + " values)");
        } else {
            say("apply_appearance " + std::string(result_name(r)) + (n ? " at " + t.path_of(issues[0].index) : ""));
        }
    }

    // ---- scripted scenario --------------------------------------------------------------
    // Each step waits for its condition (wall clock) and fails after its timeout.
    struct Scan {
        ui::ViewLayout box;
        int x = 0, y = 0, step = 24, wait = 0;
        std::vector<std::pair<int, int>> hands, beams;
        bool done = false;
    };
    using Step = std::function<bool()>; // true = done (advance)
    std::vector<std::pair<std::string, Step>> plan_;
    std::size_t at_ = 0;
    Clock::time_point step_start_{};
    double step_timeout_s_ = 90;
    Scan scan_;
    std::vector<msix_rt_input_event> keys_;
    std::size_t log_seen_ = 0;
    std::int64_t cash_before_ = 0;

    bool called(const std::string& line) {
        for (std::size_t i = 0; i < link_.log.size(); ++i)
            if (link_.log[i] == line)
                return true;
        return false;
    }
    bool view_ready(const std::string& r) {
        Domain& d = domain_of(r);
        auto it = d.open.find(r);
        if (it == d.open.end() || !d.ready.count(it->second))
            return false;
        for (auto& vi : d.bridge->views())
            if (vi.id == it->second)
                return vi.shown_seq >= 1;
        return false;
    }
    ui::ViewLayout box_of(const std::string& r) {
        Domain& d = domain_of(r);
        for (auto& vi : d.bridge->views())
            if (d.open.count(r) && vi.id == d.open[r])
                return vi.layout;
        return {};
    }
    // Moves the pointer over a grid of the view, two frames per point, recording which points
    // the page reports as clickable (hand) and as text fields (I-beam).
    bool scan_step() {
        Scan& s = scan_;
        if (s.done)
            return true;
        if (s.wait > 0) {
            --s.wait;
            return false;
        }
        const auto& b = s.box.bounds;
        if (s.x != 0 || s.y != 0) {
            const std::uint32_t c = domains_[0].bridge->cursor();
            if (c == MSIX_UI_IPC_CURSOR_HAND)
                s.hands.emplace_back(s.x, s.y);
            else if (c == MSIX_UI_IPC_CURSOR_IBEAM)
                s.beams.emplace_back(s.x, s.y);
            s.x += s.step;
            if (s.x >= b.x + b.width) {
                s.x = b.x + s.step / 2;
                s.y += s.step;
            }
        } else {
            s.x = b.x + s.step / 2;
            s.y = b.y + s.step / 2;
        }
        if (s.y >= b.y + b.height) {
            s.done = true;
            return true;
        }
        domains_[0].bridge->route_input(ev(MSIX_RT_INPUT_MOUSE_MOVE, s.x, s.y));
        s.wait = 2;
        return false;
    }
    void start_scan(const std::string& r, int step) {
        scan_ = {};
        scan_.box = box_of(r);
        scan_.step = step;
    }
    void click(int x, int y) {
        auto& b = *domains_[0].bridge;
        b.route_input(ev(MSIX_RT_INPUT_MOUSE_MOVE, x, y));
        b.route_input(ev(MSIX_RT_INPUT_MOUSE_DOWN, x, y));
        b.route_input(ev(MSIX_RT_INPUT_MOUSE_UP, x, y));
    }
    void type(const std::string& text) {
        for (char ch : text) {
            const std::uint32_t vk = static_cast<std::uint32_t>(std::toupper(static_cast<unsigned char>(ch)));
            keys_.push_back(ev(MSIX_RT_INPUT_KEY_DOWN, 0, 0, vk));
            msix_rt_input_event t = ev(MSIX_RT_INPUT_TEXT);
            typed_.push_back(std::string(1, ch));
            t.text = {nullptr, 0}; // filled when sent (keeps the string alive)
            keys_.push_back(t);
            keys_.push_back(ev(MSIX_RT_INPUT_KEY_UP, 0, 0, vk));
        }
    }
    void key(std::uint32_t vk, const char* text = nullptr) {
        keys_.push_back(ev(MSIX_RT_INPUT_KEY_DOWN, 0, 0, vk));
        if (text) {
            typed_.push_back(text);
            keys_.push_back(ev(MSIX_RT_INPUT_TEXT));
        }
        keys_.push_back(ev(MSIX_RT_INPUT_KEY_UP, 0, 0, vk));
    }
    std::vector<std::string> typed_;
    std::size_t typed_at_ = 0;
    bool send_keys() { // one event per frame, so the page sees real keystroke timing
        if (keys_.empty())
            return true;
        msix_rt_input_event e = keys_.front();
        keys_.erase(keys_.begin());
        std::string text;
        if (e.kind == MSIX_RT_INPUT_TEXT) {
            text = typed_[typed_at_++];
            e.text = {text.data(), text.size()};
        }
        domains_[0].bridge->route_input(e);
        return keys_.empty();
    }
    int wait_frames_ = 0;
    bool wait(int frames) {
        if (wait_frames_ == 0)
            wait_frames_ = frames;
        return --wait_frames_ == 0;
    }

    void build_plan() {
        auto& P = plan_;
        P.push_back({"both UI hosts ready inside their AppContainers", [this] {
                         return domains_[0].host_ready && domains_[1].host_ready;
                     }});
        P.push_back({"isolation: every CEF process in the AppContainer, none on the user's desktop", [this] {
                         if (!wait(60)) // let CEF start its GPU and renderer processes
                             return false;
                         for (Domain* dp = domains_; dp != domains_ + 2; ++dp) {
                             Domain& d = *dp;
                             const auto pids = process_tree(d.bridge->host_pid());
                             int contained = 0;
                             for (DWORD pid : pids)
                                 if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
                                     auto t = ui::token_facts(h);
                                     contained += t && t->appcontainer && t->integrity_rid == SECURITY_MANDATORY_LOW_RID;
                                     CloseHandle(h);
                                 }
                             struct Ctx {
                                 const std::vector<DWORD>* pids;
                                 int windows;
                             } c{&pids, 0};
                             EnumWindows([](HWND w, LPARAM lp) -> BOOL {
                                 auto* x = reinterpret_cast<Ctx*>(lp);
                                 DWORD pid = 0;
                                 GetWindowThreadProcessId(w, &pid);
                                 x->windows += std::find(x->pids->begin(), x->pids->end(), pid) != x->pids->end();
                                 return TRUE;
                             }, reinterpret_cast<LPARAM>(&c));
                             check(contained == static_cast<int>(pids.size()) && pids.size() >= 3 && c.windows == 0,
                                   d.name + ": " + std::to_string(pids.size()) + " processes, " + std::to_string(contained) +
                                       " in the AppContainer at Low integrity, " + std::to_string(c.windows) +
                                       " windows on the user's desktop");
                         }
                         return true;
                     }});
        P.push_back({"HUD rendered by CEF, composited with transparency", [this] {
                         if (!view_ready("hud") || !called("hud.snapshot ok"))
                             return false;
                         if (!probing_) {
                             probing_ = true;
                             probe_ = [this](ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11RenderTargetView* rtv) {
                                 int ui = 0, sky = 0;
                                 read_pixels(dev, ctx, rtv, [&](std::uint32_t px) {
                                     const int r = (px >> 16) & 0xFF, g = (px >> 8) & 0xFF, b = px & 0xFF;
                                     const bool is_sky = std::abs(r - 89) <= 2 && std::abs(g - 140) <= 2 && std::abs(b - 204) <= 2;
                                     (is_sky ? sky : ui) += 1;
                                 });
                                 probe_result_ = {ui, sky};
                             };
                             shot_ = "01_hud";
                             return false;
                         }
                         if (probe_)
                             return false;
                         probing_ = false;
                         check(probe_result_.first > 500 && probe_result_.second > 10000,
                               "HUD: " + std::to_string(probe_result_.first) + " pixels drawn by the page, " +
                                   std::to_string(probe_result_.second) + " showing the game through it (transparent)");
                         return true;
                     }});
        P.push_back({"open the bank (game key)", [this] {
                         toggle("bank");
                         return true;
                     }});
        P.push_back({"bank page loaded its summary from the game", [this] {
                         return view_ready("bank") && called("bank.summary ok");
                     }});
        P.push_back({"mouse: find the bank's controls by the cursor the page reports", [this] {
                         if (scan_.box.bounds.width <= 1 && !scan_.done)
                             start_scan("bank", 28);
                         if (!scan_step())
                             return false;
                         check(!scan_.hands.empty() && !scan_.beams.empty(),
                               "mouse reaches the page: " + std::to_string(scan_.hands.size()) + " points show a hand, " +
                                   std::to_string(scan_.beams.size()) + " an I-beam");
                         return true;
                     }});
        P.push_back({"keyboard: type an amount, Tab to Deposit, Enter", [this] {
                         if (keys_.empty() && typed_at_ == 0) {
                             cash_before_ = link_.cash;
                             const auto [x, y] = scan_.beams.front(); // the first text field: the amount
                             click(x, y);
                             type("123");
                             for (int i = 0; i < 5; ++i) // past the four quick-amount buttons to Deposit
                                 key(VK_TAB);
                             key(VK_RETURN, "\r");
                         }
                         return send_keys();
                     }});
        P.push_back({"the deposit reached the game", [this] {
                         if (!called("bank.deposit ok"))
                             return false;
                         check(link_.cash == cash_before_ - 123,
                               "keyboard: typed 123, Tab x5, Enter -> bank.deposit on the SixM server; cash " +
                                   std::to_string(cash_before_) + " -> " + std::to_string(link_.cash));
                         shot_ = "02_bank";
                         return true;
                     }});
        P.push_back({"close the bank from the page (its close button)", [this] {
                         if (!wait(30))
                             return false;
                         // The close button: the top-most clickable point, right-most on that row.
                         std::pair<int, int> best{-1, 1 << 30};
                         for (auto& h : scan_.hands)
                             if (h.second < best.second || (h.second == best.second && h.first > best.first))
                                 best = h;
                         click(best.first, best.second);
                         return true;
                     }});
        P.push_back({"bank closed", [this] {
                         if (domains_[0].open.count("bank"))
                             return false;
                         check(true, "UI closed by the page (msix.ui.close) and the game was told");
                         return true;
                     }});
        P.push_back({"open the inventory (game key)", [this] {
                         toggle("inventory");
                         return true;
                     }});
        P.push_back({"inventory loaded from the game", [this] {
                         if (!view_ready("inventory") || !called("inventory.list ok"))
                             return false;
                         if (!wait(20))
                             return false;
                         shot_ = "03_inventory";
                         check(true, "inventory rendered from the game's items");
                         return true;
                     }});
        P.push_back({"close the inventory (game key)", [this] {
                         toggle("inventory");
                         return true;
                     }});
        P.push_back({"inventory closed", [this] { return !domains_[0].open.count("inventory"); }});
        P.push_back({"open the character creator (game key)", [this] {
                         toggle("character");
                         return true;
                     }});
        P.push_back({"creator loaded SynthApp's capabilities", [this] {
                         return view_ready("character") && called("characters.capabilities ok") &&
                                called("characters.list ok");
                     }});
        // The account already has a character (created at login by the server's login resource), so
        // the page opens on the list: press "New character" (the lowest clickable row) first.
        P.push_back({"find the New character button", [this] {
                         if (!wait(30))
                             return false;
                         start_scan("character", 28);
                         step_timeout_s_ = 180;
                         return true;
                     }});
        P.push_back({"scan the character list", [this] { return scan_step(); }});
        P.push_back({"click New character", [this] {
                         int low = -1;
                         for (auto& h : scan_.hands)
                             low = std::max(low, h.second);
                         std::vector<int> xs;
                         for (auto& h : scan_.hands)
                             if (h.second == low)
                                 xs.push_back(h.first);
                         if (xs.empty()) {
                             check(false, "character list: no New character button found");
                             return true;
                         }
                         std::sort(xs.begin(), xs.end());
                         click(xs[xs.size() / 2], low);
                         return true;
                     }});
        P.push_back({"find the name fields and buttons", [this] {
                         if (!wait(30))
                             return false;
                         start_scan("character", 28);
                         step_timeout_s_ = 180; // about 850 points, three frames each
                         return true;
                     }});
        P.push_back({"scan the creator", [this] { return scan_step(); }});
        P.push_back({"type a name", [this] {
                         if (keys_.empty() && !typing_name_) {
                             typing_name_ = true;
                             if (scan_.beams.empty()) {
                                 check(false, "creator: no text field found");
                                 return true;
                             }
                             // First name: the left-most I-beam on the top row of fields.
                             std::sort(scan_.beams.begin(), scan_.beams.end(),
                                       [](auto& a, auto& b) { return a.second != b.second ? a.second < b.second : a.first < b.first; });
                             const auto first = scan_.beams.front();
                             std::pair<int, int> last = first;
                             for (auto& b : scan_.beams)
                                 if (std::abs(b.second - first.second) <= 20 && b.first > last.first + 60)
                                     last = b;
                             click(first.first, first.second);
                             type(first_);
                             pending_click_ = last;
                         }
                         if (!send_keys())
                             return false;
                         if (pending_click_.first >= 0) {
                             click(pending_click_.first, pending_click_.second);
                             pending_click_ = {-1, -1};
                             type(last_);
                             return false;
                         }
                         return true;
                     }});
        P.push_back({"screenshot the creator", [this] {
                         if (!wait(30))
                             return false;
                         shot_ = "04_character_creator";
                         return true;
                     }});
        P.push_back({"click Create character", [this] {
                         if (!wait(10))
                             return false;
                         // The page's primary action: the lowest clickable row, right-most point.
                         std::pair<int, int> best{-1, -1};
                         for (auto& h : scan_.hands)
                             if (h.second > best.second || (h.second == best.second && h.first > best.first))
                                 best = h;
                         click(best.first, best.second);
                         return true;
                     }});
        P.push_back({"the character was created through the page", [this] {
                         if (!called("characters.create ok") || !called("characters.select ok"))
                             return false;
                         check(looks_applied_ >= 1, "character creator: characters.create + select; the look was "
                                                    "validated by the C003 mapping and applied to SynthApp (" +
                                                        std::to_string(looks_applied_) + ")");
                         return true;
                     }});
        P.push_back({"screenshot the result", [this] {
                         if (!wait(40))
                             return false;
                         shot_ = "05_character_created";
                         return true;
                     }});
        P.push_back({"recovery: kill the menus UI host", [this] {
                         sessions_before_ = domains_[0].sessions;
                         ui_->kill_host(sixm::ui::GameUi::kMenus);
                         return true;
                     }});
        P.push_back({"the menus UI host is restarted and the creator reopened", [this] {
                         if (domains_[0].sessions <= sessions_before_ || !view_ready("character"))
                             return false;
                         if (!wait(40))
                             return false;
                         shot_ = "06_recovered";
                         check(domains_[1].host_ready,
                               "recovery: menus UI host restarted (session " + std::to_string(domains_[0].sessions) +
                                   "), character view reopened; the HUD host was not affected");
                         return true;
                     }});
        if (c005_)
            build_c005_plan();
    }

    // ---- C005: two players on one server ----------------------------------------------------
    bool called_since(const std::string& line) const {
        for (std::size_t i = log_mark_; i < link_.log.size(); ++i)
            if (link_.log[i] == line)
                return true;
        return false;
    }
    const std::string* first_since(const std::string& prefix) const {
        for (std::size_t i = log_mark_; i < link_.log.size(); ++i)
            if (link_.log[i].rfind(prefix, 0) == 0)
                return &link_.log[i];
        return nullptr;
    }
    void build_c005_plan() {
        auto& P = plan_;
        P.push_back({"C005: close the character view (game key)", [this] {
                         if (domains_[0].open.count("character"))
                             toggle("character");
                         return true;
                     }});
        P.push_back({"C005: character view closed", [this] { return !domains_[0].open.count("character"); }});
        // SynthApp draws no entities (its frame is the sky and the pages), so the other player is shown
        // by the log: the remote entity's presented positions.
        P.push_back({"C005: see the other player move", [this] {
                         for (auto& [id, seen] : moves_)
                             if (seen.size() >= 3) {
                                 check(true, "multiplayer: player " + std::to_string(id) + " seen moving through " +
                                                 std::to_string(seen.size()) + " positions, presented as a SynthApp remote entity");
                                 return true;
                             }
                         return false;
                     }});
        P.push_back({"C005: buy an item at the store (game command)", [this] {
                         log_mark_ = link_.log.size();
                         link_.command("buy water 2", [this](bool ok, const std::string& text) {
                             say(std::string("store: buy water 2 -> ") + (ok ? "" : "refused: ") + text);
                         });
                         return true;
                     }});
        P.push_back({"C005: the purchase reached the inventory", [this] {
                         const std::string* r = first_since("buy water 2 ");
                         if (!r)
                             return false;
                         check(*r == "buy water 2 ok", "store: bought 2 water on the server (" + *r + ")");
                         return true;
                     }});
        P.push_back({"C005: open the inventory (game key)", [this] {
                         log_mark_ = link_.log.size();
                         toggle("inventory");
                         return true;
                     }});
        P.push_back({"C005: the inventory loaded the purchase", [this] {
                         if (!view_ready("inventory") || !called_since("inventory.list ok"))
                             return false;
                         if (!wait(30))
                             return false;
                         shot_ = "07_inventory_with_purchase";
                         start_scan("inventory", 28);
                         step_timeout_s_ = 180;
                         return true;
                     }});
        P.push_back({"C005: scan the inventory", [this] { return scan_step(); }});
        P.push_back({"C005: select the item", [this] {
                         // The page has three columns: filters (150 px), item slots, details (260 px). The
                         // first slot is the top-left clickable point of the middle column.
                         const auto& b = scan_.box.bounds;
                         std::pair<int, int> slot{-1, 1 << 30};
                         for (auto& h : scan_.hands)
                             if (h.first > b.x + 170 && h.first < b.x + b.width - 280 &&
                                 (h.second < slot.second || (h.second == slot.second && h.first < slot.first)))
                                 slot = h;
                         if (slot.first < 0) {
                             std::string pts;
                             for (auto& h : scan_.hands)
                                 pts += " " + std::to_string(h.first - b.x) + "," + std::to_string(h.second - b.y);
                             check(false, "inventory: no item slot found; clickable points (panel-relative):" + pts);
                             return true;
                         }
                         say("inventory: clicking the item slot at " + std::to_string(slot.first - b.x) + "," + std::to_string(slot.second - b.y) + " (panel)");
                         click(slot.first, slot.second);
                         return true;
                     }});
        P.push_back({"C005: find the drop controls", [this] {
                         if (!wait(30))
                             return false;
                         start_scan("inventory", 28);
                         step_timeout_s_ = 180;
                         return true;
                     }});
        P.push_back({"C005: scan the item details", [this] { return scan_step(); }});
        P.push_back({"C005: press Drop (quantity 1)", [this] {
                         // The details column (the right 260 px, below the header) of a selected item ends
                         // with the quantity field and Drop: Drop is its lowest clickable control, below
                         // Use. (Text shows an I-beam too, so the field itself is not a reliable anchor.)
                         const auto& b = scan_.box.bounds;
                         int low = -1;
                         for (auto& h : scan_.hands)
                             if (h.first > b.x + b.width - 260 && h.second > b.y + 70)
                                 low = std::max(low, h.second);
                         std::vector<int> xs;
                         for (auto& h : scan_.hands)
                             if (h.first > b.x + b.width - 260 && h.second == low)
                                 xs.push_back(h.first);
                         if (xs.empty()) {
                             check(false, "inventory: no Drop button in the details, so no item was selected");
                             return true;
                         }
                         std::sort(xs.begin(), xs.end());
                         log_mark_ = link_.log.size();
                         say("inventory: clicking Drop at " + std::to_string(xs[xs.size() / 2] - b.x) + "," +
                             std::to_string(low - b.y) + " (panel)");
                         click(xs[xs.size() / 2], low);
                         return true;
                     }});
        P.push_back({"C005: the drop reached the server", [this] {
                         const std::string* r = first_since("inventory.drop ");
                         if (!r)
                             return false;
                         check(*r == "inventory.drop ok",
                               "inventory: selected the item and pressed Drop on the page -> inventory.drop on the SixM server (" + *r + ")");
                         shot_ = "08_inventory_drop";
                         return true;
                     }});
        P.push_back({"C005: close the inventory (game key)", [this] {
                         if (!wait(30))
                             return false;
                         toggle("inventory");
                         return true;
                     }});
        P.push_back({"C005: inventory closed", [this] { return !domains_[0].open.count("inventory"); }});
        // The money to compare after the reconnect: the active character's wallet, read from the server
        // (cash and bank shown so far can belong to the account's other character).
        P.push_back({"C005: read the wallet from the server", [this] {
                         log_mark_ = link_.log.size();
                         link_.forward("{\"t\":\"call\",\"id\":0,\"kind\":\"app\",\"method\":\"wallet.get\",\"params\":null}",
                                       [](std::string) {});
                         return true;
                     }});
        P.push_back({"C005: wallet read", [this] {
                         if (!called_since("wallet.get ok"))
                             return false;
                         cash_before_ = link_.cash;
                         bank_before_ = link_.bank;
                         say("wallet before the disconnect: cash " + std::to_string(cash_before_) + ", bank " +
                             std::to_string(bank_before_));
                         return true;
                     }});
        P.push_back({"C005: disconnect from the server", [this] {
                         toggle_connection();
                         check(!link_.connected() && players_.empty() && adapter_->live_bindings() == 0,
                               "disconnect: clean leave; the other player's SynthApp entity was retired");
                         return true;
                     }});
        P.push_back({"C005: stay offline briefly", [this] { return wait(90); }});
        P.push_back({"C005: reconnect", [this] {
                         toggle_connection();
                         return true;
                     }});
        P.push_back({"C005: logged in again", [this] {
                         if (link_.logins < 2)
                             return false;
                         check(true, "reconnect: new connection and session, logged in again (" + link_.welcome + ")");
                         return true;
                     }});
        P.push_back({"C005: the other player is visible again", [this] {
                         if (players_.empty())
                             return false;
                         check(true, "after the reconnect the other player is presented again (" +
                                         std::to_string(*players_.begin()) + ")");
                         return true;
                     }});
        P.push_back({"C005: open the bank after the reconnect (game key)", [this] {
                         log_mark_ = link_.log.size();
                         toggle("bank");
                         return true;
                     }});
        P.push_back({"C005: the money survived the reconnect", [this] {
                         if (!view_ready("bank") || !called_since("bank.summary ok"))
                             return false;
                         if (!wait(30)) // let the page draw the summary
                             return false;
                         check(link_.cash == cash_before_ && link_.bank == bank_before_,
                               "bank after the reconnect: cash " + std::to_string(link_.cash) + ", bank " +
                                   std::to_string(link_.bank) + " (unchanged, read from the server's ledger)");
                         shot_ = "09_reconnected_bank";
                         return true;
                     }});
        P.push_back({"C005: close the bank (game key)", [this] {
                         if (!wait(30))
                             return false;
                         toggle("bank");
                         return true;
                     }});
    }
    // After the scenario: stay until the other player has done its own disconnect and reconnect
    // (it must see this player again), then leave the server cleanly. A departure seen at any time
    // while connected counts; if the other player's reconnect fell in this player's own offline
    // moment, a 300 s limit ends the wait.
    void linger() {
        if (!c005_ || final_leave_)
            return;
        if (linger_start_ == Clock::time_point{}) {
            linger_start_ = Clock::now();
            departures_at_linger_ = departures_;
        }
        const double t = std::chrono::duration<double>(Clock::now() - linger_start_).count();
        if (departures_ > 0 && !players_.empty() && peer_back_ == Clock::time_point{})
            peer_back_ = Clock::now();
        // Done waiting: the other player reconnected and has been here 5 s, or it has left for good.
        const bool peer_gone = departures_ > departures_at_linger_ && players_.empty() && departures_ >= 2;
        const bool peer_done = peer_gone || (peer_back_ != Clock::time_point{} &&
                                             std::chrono::duration<double>(Clock::now() - peer_back_).count() > 5);
        if (!peer_done && t < 300)
            return;
        final_leave_ = true;
        const bool clean = link_.disconnect();
        players_.clear();
        say(std::string("C005 left the server ") + (clean ? "cleanly" : "(not clean)") + "; other players presented " +
            std::to_string(adapter_->live_bindings()) + (peer_done ? "" : "; the other player never reconnected"));
    }
    std::size_t log_mark_ = 0;
    std::int64_t bank_before_ = 0;
    int departures_ = 0, departures_at_linger_ = 0;
    bool final_leave_ = false;
    Clock::time_point linger_start_{}, peer_back_{};
    bool probing_ = false, typing_name_ = false;
    std::pair<int, int> pending_click_{-1, -1}, probe_result_{0, 0};
    int sessions_before_ = 0;
    std::function<void(ID3D11Device*, ID3D11DeviceContext*, ID3D11RenderTargetView*)> probe_;

    static void read_pixels(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11RenderTargetView* rtv,
                            const std::function<void(std::uint32_t)>& each) {
        ComPtr<ID3D11Resource> res;
        rtv->GetResource(&res);
        ComPtr<ID3D11Texture2D> tex;
        if (FAILED(res.As(&tex)))
            return;
        D3D11_TEXTURE2D_DESC d{};
        tex->GetDesc(&d);
        d.BindFlags = 0;
        d.MiscFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> st;
        if (FAILED(dev->CreateTexture2D(&d, nullptr, &st)))
            return;
        ctx->CopyResource(st.Get(), tex.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(ctx->Map(st.Get(), 0, D3D11_MAP_READ, 0, &m)))
            return;
        for (UINT y = 0; y < d.Height; y += 2)
            for (UINT x = 0; x < d.Width; x += 2)
                each(*reinterpret_cast<const std::uint32_t*>(static_cast<const std::uint8_t*>(m.pData) + y * m.RowPitch + x * 4));
        ctx->Unmap(st.Get(), 0);
    }

    void step() {
        if (plan_.empty()) {
            build_plan();
            step_start_ = Clock::now();
        }
        if (script_done_) {
            linger();
            return;
        }
        if (at_ >= plan_.size()) {
            script_done_ = true;
            say(std::string("scenario complete: ") + (failures_ == 0 ? "all checks passed" : "FAILURES"));
            return;
        }
        if (plan_[at_].second()) {
            ++at_;
            step_start_ = Clock::now();
            wait_frames_ = 0;
            const std::string& done = plan_[at_ - 1].first; // these start a scan with 180 s for it
            if (done != "find the name fields and buttons" && done != "C005: the inventory loaded the purchase" &&
                done != "C005: find the drop controls")
                step_timeout_s_ = 90;
        } else if (std::chrono::duration<double>(Clock::now() - step_start_).count() > step_timeout_s_) {
            check(false, "timed out: " + plan_[at_].first);
            script_done_ = true;
        }
    }

    Provider provider_;
    RemoteEntities remote_;
    InputEvents input_;
    RenderD3D11 render_;
    SinkRegistration input_reg_, render_reg_;
    const msix_rt_character_api* chr_ = nullptr;
    IntentSampler intent_;
    std::optional<LocalObserver> observer_;
    std::unique_ptr<sixm::synthapp::RuntimeAdapter> adapter_; // outlives link_'s sessions
    std::set<sixm::Id> players_;                                 // other players presented now
    std::map<sixm::Id, std::set<std::pair<long, long>>> moves_;  // distinct positions seen (decimetres)
    sixm::Id next_report_ = 0;
    std::string first_ = "Ava", last_ = "Lindqvist";
    bool c005_ = false;
    ServerLink link_;
    gm::RuntimeCatalogue catalogue_;
    gm::AppearanceBinding binding_ = citizen_binding();
    std::string capabilities_, server_, login_;
    std::unique_ptr<sixm::ui::GameUi> ui_; // after link_: destroyed first (it forwards to link_)
    Domain* domains_ = nullptr;           // ui_->domains(): [0] menus, [1] HUD
    std::vector<ui::Event> events_;
    std::filesystem::path host_, shots_;
    bool script_ = false, pace_ = false, keep_ = false, started_ = false, script_done_ = false;
    std::atomic<bool> luid_known_{false};
    std::atomic<std::uint64_t> luid_bits_{0};
    std::atomic<std::uint32_t> width_{1}, height_{1};
    std::uint32_t capture_ = 0, last_cursor_ = ui::kGameCursor;
    std::uint64_t frame_ = 0;
    msix_rt_entity_handle showcase_{};
    std::string shot_;
    int passes_ = 0, failures_ = 0, looks_applied_ = 0;
};

} // namespace

MSIX_RT_EXTERN_C __declspec(dllexport) msix_rt_result MSIX_RT_CALL
msix_rt_consumer_attach(const msix_rt_attach_info* info, void** out_session) MSIX_RT_NOEXCEPT {
    try {
        if (!info || !out_session || info->struct_size < sizeof(msix_rt_attach_info) || !info->open)
            return MSIX_RT_E_INVALID_ARGUMENT;
        auto demo = std::make_unique<Demo>();
        const Status st = demo->attach(info->open, to_view(info->args));
        if (!st) {
            std::printf("[a009] attach failed: %s\n", st.message().c_str());
            demo->detach();
            return st.code();
        }
        *out_session = demo.release();
        return MSIX_RT_OK;
    } catch (...) {
        return MSIX_RT_E_INTERNAL;
    }
}

MSIX_RT_EXTERN_C __declspec(dllexport) void MSIX_RT_CALL msix_rt_consumer_detach(void* session) MSIX_RT_NOEXCEPT {
    try {
        auto* demo = static_cast<Demo*>(session);
        if (demo) {
            demo->detach();
            delete demo;
        }
    } catch (...) {
    }
}
