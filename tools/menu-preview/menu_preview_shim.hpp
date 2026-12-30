#pragma once
// Included before every source file of SixM Menu in the menu preview (menu_preview.cpp), and nowhere else: the menu
// asks Windows for the window in front, the pads and its own path; the preview answers instead. So a preview has the
// size it was asked for, reads no key or pad of the person at the PC, and keeps its files in its own folder.
#include <windows.h>
namespace menu_preview {
HWND WINAPI foreground();
DWORD WINAPI windowProcess(HWND, LPDWORD pid);
BOOL WINAPI clientRect(HWND, LPRECT r);
DWORD WINAPI modulePath(HMODULE, LPWSTR out, DWORD size);
SHORT WINAPI noKey(int);
HMODULE WINAPI noLibrary(LPCWSTR);
HANDLE WINAPI openFile(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);  // files, never a device
}  // namespace menu_preview
#undef GetModuleFileNameW
#undef LoadLibraryW
#undef CreateFileW
#define GetForegroundWindow menu_preview::foreground
#define GetWindowThreadProcessId menu_preview::windowProcess
#define GetClientRect menu_preview::clientRect
#define GetModuleFileNameW menu_preview::modulePath
#define GetAsyncKeyState menu_preview::noKey
#define LoadLibraryW menu_preview::noLibrary
#define CreateFileW menu_preview::openFile
