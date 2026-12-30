#pragma once
// Where SixM's switch files (sixm-*.on, .off, .flag, .txt) and its host profile are, seen from the game module.
//
//   LarpCity, VODKA, VODKA RDNA, Larp More Better   <profile>\Larp\mods\sixm-larp-callback.asi
//   larp-amd                                        <profile>\Larp\mods\vicehook\sixm-larp-callback.asi
//
// The scripts write into <profile>\Larp\mods for every host (Install-GameContent.ps1). The module used to look only beside
// itself and to count three folders up for the profile, so on larp-amd it missed every switch (the phone app, 0.2.47) and
// the place of the pause menu's Play Online request.
//
// Pure logic, no file system of its own: tests/own_folder_tests.cpp.
#include <string>
#include <string_view>
#include <vector>

namespace sixm::larp::own_folder {

/// The folder part, without the last separator; "" when there is none.
inline std::wstring parent(const std::wstring &path) {
    const auto cut = path.find_last_of(L"\\/");
    return cut == std::wstring::npos ? std::wstring() : path.substr(0, cut);
}
/// The last part is `name` (lower case), whatever the case on disk.
inline bool named(const std::wstring &path, std::wstring_view name) {
    const auto cut = path.find_last_of(L"\\/");
    const std::wstring_view last = std::wstring_view(path).substr(cut == std::wstring::npos ? 0 : cut + 1);
    if (last.size() != name.size()) return false;
    for (std::size_t i = 0; i < name.size(); ++i)
        if ((last[i] >= L'A' && last[i] <= L'Z' ? wchar_t(last[i] - L'A' + L'a') : last[i]) != name[i]) return false;
    return true;
}
/// Larp\mods for the module at `module`: its own folder, or the one above mods\vicehook.
inline std::wstring mods(const std::wstring &module) {
    const std::wstring own = parent(module), above = parent(own);
    return named(own, L"vicehook") && named(above, L"mods") ? above : own;
}
/// `name` beside the module or in Larp\mods, the first that is there; else where it would be beside the module.
/// "" when the module's path is not known. `isThere`: bool(const std::wstring &path).
template <class IsThere> std::wstring file(const std::wstring &module, const std::wstring &name, IsThere isThere) {
    const std::wstring own = parent(module);
    if (own.empty()) return {};
    const std::wstring beside = own + L"\\" + name, shared = mods(module) + L"\\" + name;
    return !isThere(beside) && isThere(shared) ? shared : beside;
}
/// The host profile: two folders above Larp\mods, if it has a Larp folder; else "".
template <class IsThere> std::wstring profile(const std::wstring &module, IsThere isThere) {
    const std::wstring root = parent(parent(mods(module)));
    return !root.empty() && isThere(root + L"\\Larp") ? root : std::wstring();
}

}  // namespace sixm::larp::own_folder
