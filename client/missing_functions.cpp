// Functions of Windows that a compatibility layer may not have (Wine, launcher issue 22). Linked directly, one missing
// name keeps the whole program from starting, and it ends without a word. userenv.dll (the pages' container) and
// dcomp.dll (the overlay) are therefore loaded on their first use, and a function that is not there answers E_NOTIMPL:
// every caller checks its HRESULT and says what failed, or takes the overlay's second way.
#ifdef _WIN32
#include <windows.h>

#include <delayimp.h>

namespace {
HRESULT WINAPI notHere() {
    SetLastError(ERROR_PROC_NOT_FOUND);
    return E_NOTIMPL;
}
FARPROC WINAPI missing(unsigned event, PDelayLoadInfo) {
    if (event == dliFailLoadLib) return reinterpret_cast<FARPROC>(GetModuleHandleW(L"kernel32.dll"));  // then the name fails below
    if (event == dliFailGetProc) return reinterpret_cast<FARPROC>(&notHere);
    return nullptr;
}
}  // namespace
ExternC const PfnDliHook __pfnDliFailureHook2 = missing;
#endif
