#pragma once
#include <stdint.h>

// Optional Windows x64 C ABI implemented by the SixM ASI. A title-aware frontend provider is
// the caller. Querying this interface does not mean a menu has been installed.
// Keep the module loaded from discovery until the root is removed, pending callbacks have
// drained and detach has completed. All lifecycle calls run on the same frontend thread,
// after the title is ready and outside the loader lock. No title or VM pointers cross this ABI.
#ifdef __cplusplus
extern "C" {
#endif

enum SixmNativePageState {
    SIXM_PAGE_OFFLINE = 0, SIXM_PAGE_WAITING = 1, SIXM_PAGE_READY = 2, SIXM_PAGE_UNAVAILABLE = 3
};

typedef struct SixmNativePageViewV1 {
    uint32_t state, server_players, server_capacity, room_players;
    char server_utf8[256], room_mode[16];
} SixmNativePageViewV1;

typedef struct SixmNativeFrontendV1 {
    uint32_t size, version, title_build, content_version;
    const char *content_id, *catalogue, *section_id, *page_id, *select_action;
    // Attach only after verifying this content generation in the prepared profile and confirming
    // the title can register the root and its bindings. Zero fails. If root registration then
    // fails, detach immediately. The provider owns native focus, localization, input and Back.
    uint64_t (*attach)(void);
    // A successful select of Current Session creates a new visit. Zero means the supplied
    // attachment is invalid, a visit is already active, or the call needs retrying.
    uint64_t (*open)(uint64_t attachment);
    // While open, call on frontend updates (at least once/second even while gameplay is paused).
    // Returns 1 for an active visit, 0 for an invalid/wrong-thread call. Render UTF-8 as literal
    // text, clearing all fields whenever state is not READY. Never display a prior view on error.
    int (*read)(uint64_t attachment, uint64_t visit, SixmNativePageViewV1 *view);
    // On Back, pause close, world replacement, or menu teardown. Closing is independent of
    // transport disconnect. Detach also closes an open visit. Both return 1 on success.
    int (*close)(uint64_t attachment, uint64_t visit);
    int (*detach)(uint64_t attachment);
} SixmNativeFrontendV1;

// Resolve this named export from a verified, retained SixM module. The returned immutable
// table lives in that module. Exact version/size/build required. Strings are NUL-terminated.
#ifdef SIXM_FRONTEND_IMPLEMENTATION
__declspec(dllexport)
#endif
const SixmNativeFrontendV1 *sixmGetNativeFrontendV1(uint32_t version, uint32_t table_size,
                                                   uint32_t title_build);
#ifdef __cplusplus
}
#endif
