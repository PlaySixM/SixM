// The game module's switch files and host profile on every port's folder layout (adapters/larp/own_folder.hpp). The layouts
// are the ones Prepare-FreeroamHost.ps1 makes ($vhRel); tests/host-preparation.ps1 checks that script. No game, no files.
#include "adapters/larp/own_folder.hpp"
#include <iostream>
#include <set>

using namespace sixm::larp::own_folder;

namespace {
int failures = 0;
void check(bool ok, const std::string &what) {
    if (!ok) { ++failures; std::cerr << "failed: " << what << "\n"; }
}
struct Port { const char *name; const wchar_t *folder; };
}

int main() {
    const std::wstring root = L"C:\\Users\\J\x00F6rg\\SixM\\hosts\\one", mods_ = root + L"\\Larp\\mods";
    const Port ports[] = {{"LarpCity", L"\\Larp\\mods"}, {"VODKA", L"\\Larp\\mods"}, {"VODKA RDNA", L"\\Larp\\mods"},
                          {"Larp More Better", L"\\Larp\\mods"}, {"larp-amd", L"\\Larp\\mods\\vicehook"}, {"larp-amd, other case", L"\\Larp\\Mods\\ViceHook"}};
    // Every name the module looks for.
    const wchar_t *names[] = {L"sixm-phone.on", L"sixm-map.on", L"sixm-phone-contacts.off", L"sixm-livepause-menu.off", L"sixm-livepause-saves.on",
                              L"sixm-probe-phone.flag", L"sixm-trace.flag", L"sixm-native-pause.flag", L"sixm-body-probe.txt", L"sixm-anim-test.txt", L"sixm-snow.txt"};
    for (const auto &p : ports) {
        const std::string port = p.name;
        const std::wstring own = root + p.folder, module = own + L"\\sixm-larp-callback.asi";
        const std::wstring shared = own.substr(0, mods_.size());  // Larp\mods as this port spells it
        std::set<std::wstring> disk{root + L"\\Larp", root + L"\\sixm-host-profile.json"};
        const auto there = [&](const std::wstring &f) { return disk.count(f) > 0; };
        check(mods(module) == shared, port + ": Larp\\mods is found");
        check(profile(module, there) == root, port + ": the profile, where the launcher reads sixm-native-request.json");
        for (const auto *n : names) {
            const std::wstring name = n;
            std::string what = port + ": ";
            for (const wchar_t c : name) what += char(c);  // all ASCII
            check(!there(file(module, name, there)), what + " is not there when nobody wrote it");
            disk.insert(root + L"\\Larp\\" + name);
            check(!there(file(module, name, there)), what + " in Larp itself is not ours");
            disk.insert(shared + L"\\" + name);
            check(file(module, name, there) == shared + L"\\" + name, what + " written into Larp\\mods is found");
            disk.insert(own + L"\\" + name);
            check(file(module, name, there) == own + L"\\" + name, what + " beside the module comes first");
        }
    }
    const auto all = [](const std::wstring &) { return true; };
    const auto none = [](const std::wstring &) { return false; };
    check(file(L"", L"sixm-phone.on", all).empty() && profile(L"", all).empty(), "an unknown module path finds nothing");
    check(file(L"x.asi", L"sixm-phone.on", all).empty(), "nor does a name without a folder");
    check(mods(L"D:\\vicehook\\x.asi") == L"D:\\vicehook", "a folder called vicehook elsewhere is not larp-amd's");
    check(profile(root + L"\\Larp\\mods\\x.asi", none).empty(), "no Larp folder: not a host profile");
    if (failures) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "own folder ok\n";
}
