#include "adapters/larp/native_frontend.h"
#include "adapters/larp/native_frontend_wire.hpp"
#include "adapters/larp/observation_channel.hpp"
#include <cstring>
#include <stdexcept>
#include <thread>

void testNativeSessionClient();
void testNativeActionClient();

namespace {
void check(bool condition, const char* description) {
    if (!condition) throw std::runtime_error(description);
}
}

// Exercise the exported operations against the real, per-process mailbox implementation.
// This suite has no game page and does not qualify native input, bindings or rendering.
void nativeFrontendContractTest() {
    using namespace sixm::larp;
    constexpr uint32_t build = 1794606036, bytes = sizeof(SixmNativeFrontendV1);
    check(!sixmGetNativeFrontendV1(1, bytes, build + 1) && !sixmGetNativeFrontendV1(2, bytes, build) &&
          !sixmGetNativeFrontendV1(1, bytes - 1, build), "unrecognized ABI or title");
    const auto* api = sixmGetNativeFrontendV1(1, bytes, build);
    check(api && !std::strcmp(api->select_action, "SIXM_PM_CURRENT_SESSION"), "page descriptor");
    const auto attachment = api->attach();
    check(attachment && !api->attach(), "exclusive attachment");
    RecordChannel<FrontendPageRequest> requests;
    RecordChannel<FrontendPageSnapshot> snapshots;
    const auto pid = GetCurrentProcessId();
    check(requests.open(pid, true) && snapshots.open(pid, true), "admission mappings");
    FrontendPageSnapshot data{1, pid, 123, 0, GetTickCount64(), FrontendState::waiting};
    check(snapshots.transfer(data, true), "admission heartbeat");
    const auto page = api->open(attachment);
    SixmNativePageViewV1 view{};
    auto refresh = [&](uint32_t state) {
        const auto deadline = GetTickCount64() + 3000;
        do {
            check(api->read(attachment, page, &view), "current visit");
            if (view.state == state) return;
            Sleep(10);
        } while (GetTickCount64() < deadline);
        throw std::runtime_error("expected page state did not arrive");
    };
    check(page && !api->open(attachment), "single active visit");
    refresh(SIXM_PAGE_WAITING);
    FrontendPageRequest request;
    check(requests.transfer(request, false) && request.connection == data.connection &&
          request.page == page && frontendFresh(request.stamp, GetTickCount64()), "correlated selection");
    int wrongThread{};
    std::thread([&] { wrongThread = api->detach(attachment); }).join();
    check(!wrongThread, "UI-thread ownership");
    data.page = page;
    data.state = FrontendState::ready;
    data.capacity = 24;
    data.roomPlayers = data.serverPlayers = 2;
    strcpy_s(data.server, "Session A");
    strcpy_s(data.roomMode, "public");
    auto publish = [&] {
        data.stamp = GetTickCount64();
        check(snapshots.transfer(data, true), "published view");
    };
    publish();
    refresh(SIXM_PAGE_READY);
    check(!std::strcmp(view.server_utf8, "Session A") && view.room_players == 2, "server fields");
    data.roomPlayers = 1;
    strcpy_s(data.roomMode, "solo");
    publish();
    const auto deadline = GetTickCount64() + 3000;
    while (view.room_players != 1 && GetTickCount64() < deadline) {
        Sleep(10);
        check(api->read(attachment, page, &view), "update on same visit");
    }
    check(view.room_players == 1 && !std::strcmp(view.room_mode, "solo"), "changed value while open");
    std::memset(data.roomMode, 'X', sizeof(data.roomMode));
    publish();
    refresh(SIXM_PAGE_UNAVAILABLE);
    check(!*view.server_utf8 && !view.room_players, "malformed input clears prior values");
    ++data.connection;
    publish();
    refresh(SIXM_PAGE_OFFLINE);
    check(!*view.server_utf8, "reconnect invalidates the old page");
    check(api->close(attachment, page) && !api->read(attachment, page, &view), "close fences updates");
    auto next = api->open(attachment);
    check(next && next != page && !api->close(attachment, page), "old Back cannot close the new page");
    // A late reply can have a valid admission, yet belong to an earlier menu visit.
    strcpy_s(data.roomMode, "public");
    publish();
    check(api->read(attachment, next, &view) && view.state == SIXM_PAGE_WAITING && !*view.server_utf8,
          "reopening ignores a reply for an older page");
    check(api->detach(attachment), "detach with open visit");
    check(requests.transfer(request, false) && !request.page && request.connection == data.connection,
          "detach withdraws request");
    const auto second = api->attach();
    check(second && second != attachment && !api->detach(attachment) && api->detach(second),
          "stale attachment cannot detach successor");
    // A provider on a fiber (ViceHook's script fibers resume on any OS thread) keeps its attachment when its
    // fiber moves to another thread, and no other thread can use it.
    {
        struct Run { const SixmNativeFrontendV1* api; uint64_t attachment{}; int detached{}; void* main{}; };
        Run fromFiber{api};
        void* other = nullptr;
        std::thread([&] {
            fromFiber.main = ConvertThreadToFiber(nullptr);
            void* f = CreateFiber(0, [](void* p) {
                auto* r = static_cast<Run*>(p);
                r->attachment = r->api->attach();
                SwitchToFiber(r->main);
                r->detached = r->api->detach(r->attachment);
                SwitchToFiber(r->main);
            }, &fromFiber);
            SwitchToFiber(f);
            other = f;
            ConvertFiberToThread();
        }).join();
        check(fromFiber.attachment != 0, "a fiber can attach");
        int stranger = 1;
        std::thread([&] { stranger = api->detach(fromFiber.attachment); }).join();
        check(!stranger, "another thread cannot detach a fiber's attachment");
        std::thread([&] {
            fromFiber.main = ConvertThreadToFiber(nullptr);
            SwitchToFiber(other);  // the same fiber, now on another OS thread
            DeleteFiber(other);
            ConvertFiberToThread();
        }).join();
        check(fromFiber.detached == 1, "the attaching fiber keeps its attachment on another thread");
    }
    // The module posts a menu action only for a live admission, with that admission's connection.
    {
        RecordChannel<FrontendActionRequest> actions;
        check(actions.open(pid, true), "action mapping");
        FrontendPageSnapshot live{1, pid, 777, 0, GetTickCount64(), FrontendState::waiting};
        check(snapshots.transfer(live, true) && frontendConnected(), "connected");
        check(postFrontendAction(FrontendAction::soloSession) && !postFrontendAction(FrontendAction::none), "post");
        FrontendActionRequest got{};
        check(actions.transfer(got, false) && got.connection == 777 && got.action == FrontendAction::soloSession &&
              got.serial && frontendFresh(got.stamp, GetTickCount64()), "posted record");
        FrontendPageSnapshot gone{};
        check(snapshots.transfer(gone, true) && !frontendConnected() && !postFrontendAction(FrontendAction::routeHome),
              "no admission, no action");
    }
    testNativeSessionClient();
    testNativeActionClient();
}
