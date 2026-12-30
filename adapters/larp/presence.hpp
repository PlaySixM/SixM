#pragma once
#include <windows.h>

namespace sixm::larp {
// Fixed storage only: also used during DLL_PROCESS_ATTACH under the loader lock.
struct PresenceName {
    wchar_t text[64] = L"Local\\SixM.Larp.Presence.v1.";
    explicit PresenceName(DWORD pid) noexcept {
        auto* digit = text + sizeof(L"Local\\SixM.Larp.Presence.v1.") / sizeof(wchar_t) - 1;
        for (int shift = 28; shift >= 0; shift -= 4)
            *digit++ = L"0123456789ABCDEF"[(pid >> shift) & 15];
    }
};
}
