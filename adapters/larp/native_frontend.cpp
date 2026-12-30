#define SIXM_FRONTEND_IMPLEMENTATION
#include "native_frontend.h"
#include "native_frontend_wire.hpp"
#include "observation_channel.hpp"
#include <bcrypt.h>
#include <cstring>
#include <string_view>

namespace {
using namespace sixm::larp;
constexpr uint32_t scarlettBuild = 1794606036;
constexpr uint64_t pollIntervalMs = 250;

struct Visit {
    uint64_t id{}, connection{}, lastRequest{}, nextPoll{}, lastSnapshot{};
    SixmNativePageViewV1 view{};
};
// The caller that attached: its fiber when it runs on one, else its thread. ViceHook runs plugin scripts as
// fibers that may resume on another OS thread each tick, and a fiber never runs twice at once.
struct Context {
    bool fiber{};
    uintptr_t id{};
    friend bool operator==(const Context&, const Context&) = default;
};
Context caller() {
    if (IsThreadAFiber()) return {true, reinterpret_cast<uintptr_t>(GetCurrentFiber())};
    return {false, GetCurrentThreadId()};
}
struct Frontend {
    uint64_t attachment{};
    Context owner{};
    Visit visit{};
};
Frontend frontend;
SRWLOCK lock = SRWLOCK_INIT;
struct Guard {
    Guard() { AcquireSRWLockExclusive(&lock); }
    ~Guard() { ReleaseSRWLockExclusive(&lock); }
};

uint64_t nonce() {
    uint64_t value{};
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&value), sizeof(value),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return 0;
    return value;
}
bool owns(uint64_t attachment) {
    return attachment && frontend.attachment == attachment && caller() == frontend.owner;
}
bool publishRequest(const Visit& visit, uint64_t page, uint64_t now) {
    FrontendPageRequest request{1, GetCurrentProcessId(), visit.connection, page, now};
    RecordChannel<FrontendPageRequest> channel;
    return visit.connection && channel.open(request.pid, false) && channel.transfer(request, true);
}
enum class Read { missing, busy, valid };
Read snapshot(FrontendPageSnapshot& record) {
    RecordChannel<FrontendPageSnapshot> channel;
    if (!channel.open(GetCurrentProcessId(), false)) return Read::missing;
    return channel.transfer(record, false) ? Read::valid : Read::busy;
}
bool active(const FrontendPageSnapshot& record, uint64_t now) {
    return record.version == 1 && record.pid == GetCurrentProcessId() && record.connection &&
           frontendFresh(record.stamp, now) &&
           (record.state == FrontendState::ready || record.state == FrontendState::waiting ||
            record.state == FrontendState::unavailable);
}
void clearView(Visit& visit, SixmNativePageState state) {
    visit.view = {};
    visit.view.state = state;
}
bool validFields(const FrontendPageSnapshot& record) {
    const char* end = static_cast<const char*>(std::memchr(record.server, 0, sizeof(record.server)));
    const char* modeEnd = static_cast<const char*>(std::memchr(record.roomMode, 0, sizeof(record.roomMode)));
    if (!end || end == record.server || !modeEnd || !record.capacity ||
        !record.roomPlayers || record.roomPlayers > record.serverPlayers ||
        record.serverPlayers > record.capacity) return false;
    std::string_view mode(record.roomMode, static_cast<size_t>(modeEnd - record.roomMode));
    if (mode != "public" && mode != "solo" && mode != "invite_only") return false;
    for (const char* it = record.server; it != end; ++it)
        if (static_cast<unsigned char>(*it) < 0x20 || *it == 0x7f) return false;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, record.server,
                               static_cast<int>(end - record.server), nullptr, 0) != 0;
}
void poll(Visit& visit, uint64_t now) {
    FrontendPageSnapshot record{};
    const auto result = snapshot(record);
    if (result == Read::busy) {
        if (!frontendFresh(visit.lastSnapshot, now)) clearView(visit, SIXM_PAGE_UNAVAILABLE);
        return;
    }
    if (result == Read::missing || !active(record, now) || record.connection != visit.connection) {
        // Once the admission vanishes or changes, only another explicit select may bind to it.
        visit.connection = 0;
        clearView(visit, SIXM_PAGE_OFFLINE);
        return;
    }
    if (publishRequest(visit, visit.id, now)) visit.lastRequest = now;
    if (!frontendFresh(visit.lastRequest, now)) {
        clearView(visit, SIXM_PAGE_UNAVAILABLE);
        return;
    }
    if (record.page != visit.id || record.state == FrontendState::waiting) {
        clearView(visit, SIXM_PAGE_WAITING);
    } else if (record.state != FrontendState::ready || !validFields(record)) {
        clearView(visit, SIXM_PAGE_UNAVAILABLE);
    } else {
        clearView(visit, SIXM_PAGE_READY);
        visit.view.server_players = record.serverPlayers;
        visit.view.room_players = record.roomPlayers;
        visit.view.server_capacity = record.capacity;
        std::memcpy(visit.view.server_utf8, record.server, std::strlen(record.server));
        std::memcpy(visit.view.room_mode, record.roomMode, std::strlen(record.roomMode));
    }
    visit.lastSnapshot = record.stamp;
}
uint64_t attach() {
    Guard guard;
    if (frontend.attachment) return 0;
    frontend.attachment = nonce();
    frontend.owner = caller();
    return frontend.attachment;
}
uint64_t openPage(uint64_t attachment) {
    Guard guard;
    if (!owns(attachment) || frontend.visit.id) return 0;
    FrontendPageSnapshot record{};
    const auto result = snapshot(record);
    if (result == Read::busy) return 0;
    auto& visit = frontend.visit;
    visit.id = nonce();
    if (!visit.id) return 0;
    const auto now = GetTickCount64();
    if (result == Read::valid && active(record, now)) {
        visit.connection = record.connection;
        clearView(visit, SIXM_PAGE_WAITING);
    }
    return visit.id;
}
int readPage(uint64_t attachment, uint64_t id, SixmNativePageViewV1* view) {
    if (!view) return 0;
    *view = {};
    Guard guard;
    auto& visit = frontend.visit;
    if (!owns(attachment) || !id || id != visit.id) return 0;
    const auto now = GetTickCount64();
    if (visit.connection && now >= visit.nextPoll) {
        poll(visit, now);
        visit.nextPoll = now + pollIntervalMs;
    }
    if (visit.view.state == SIXM_PAGE_READY && !frontendFresh(visit.lastSnapshot, now))
        clearView(visit, SIXM_PAGE_UNAVAILABLE);
    *view = visit.view;
    return 1;
}
void endVisit() {
    auto& visit = frontend.visit;
    // Best effort notification. If the reader is busy or gone the request lease expires.
    if (visit.connection) publishRequest(visit, 0, GetTickCount64());
    visit = {};
}
int closePage(uint64_t attachment, uint64_t id) {
    Guard guard;
    if (!owns(attachment) || !id || id != frontend.visit.id) return 0;
    endVisit();
    return 1;
}
int detach(uint64_t attachment) {
    Guard guard;
    if (!owns(attachment)) return 0;
    endVisit();
    frontend = {};
    return 1;
}
uint64_t actionSerial{};
}

namespace sixm::larp {
bool frontendConnected() {
    FrontendPageSnapshot record{};
    return snapshot(record) == Read::valid && active(record, GetTickCount64());
}
bool postFrontendAction(FrontendAction action) {
    if (!frontendActionValid(action)) return false;
    FrontendPageSnapshot record{};
    const auto now = GetTickCount64();
    if (snapshot(record) != Read::valid || !active(record, now)) return false;
    if (!actionSerial) actionSerial = nonce();
    FrontendActionRequest request{1, GetCurrentProcessId(), record.connection, ++actionSerial, now, action};
    RecordChannel<FrontendActionRequest> channel;
    return channel.open(request.pid, false) && channel.transfer(request, true);
}
}

namespace {
const SixmNativeFrontendV1 api{
    sizeof(SixmNativeFrontendV1), 1, scarlettBuild, 1, "sixm.online.frontend", "pause-page.json",
    "sixm.online", "sixm.online.current-session", "SIXM_PM_CURRENT_SESSION",
    attach, openPage, readPage, closePage, detach
};
}

extern "C" __declspec(dllexport) const SixmNativeFrontendV1* sixmGetNativeFrontendV1(
    uint32_t version, uint32_t tableSize, uint32_t titleBuild) {
    return version == api.version && tableSize == api.size && titleBuild == api.title_build ? &api : nullptr;
}
