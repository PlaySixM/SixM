// 0.2.43 install audit, item 10 (adapters/ui/container_acl.hpp): the UI host folder keeps one grant per installation's
// containers. On a temporary folder: ACEs for per-process container names are removed with their inherited copies,
// the kept container's ACE and every other entry stay, a second run removes nothing; the container id is stable per
// folder; the shared-use count tells the last user. No UI host, AppContainer profile or game is involved.
#include "adapters/ui/container_acl.hpp"

#include <aclapi.h>
#include <sddl.h>
#include <userenv.h>

#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#pragma comment(lib, "userenv.lib")
#pragma comment(lib, "advapi32.lib")

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        ++failures;
}

PSID container(const std::wstring& name) {
    PSID sid = nullptr;
    if (FAILED(DeriveAppContainerSidFromAppContainerName(name.c_str(), &sid)))
        return nullptr;
    return sid;
}

bool grant(const std::filesystem::path& folder, PSID sid) {
    PACL old_dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (GetNamedSecurityInfoW(folder.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &old_dacl, nullptr, &sd) !=
        ERROR_SUCCESS)
        return false;
    EXPLICIT_ACCESSW ea{};
    ea.grfAccessPermissions = GENERIC_READ | GENERIC_EXECUTE;
    ea.grfAccessMode = GRANT_ACCESS;
    ea.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    ea.Trustee.ptstrName = static_cast<LPWSTR>(sid);
    PACL new_dacl = nullptr;
    const bool ok = SetEntriesInAclW(1, &ea, old_dacl, &new_dacl) == ERROR_SUCCESS;
    std::wstring path = folder.wstring();
    const bool set = ok && SetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, new_dacl,
                                                 nullptr) == ERROR_SUCCESS;
    LocalFree(new_dacl);
    LocalFree(sd);
    return set;
}

/// How many ACEs for `sid` the object has: explicit (not inherited) or inherited ones.
int aces(const std::filesystem::path& object, PSID sid, bool inherited) {
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (GetNamedSecurityInfoW(object.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr, &sd) !=
        ERROR_SUCCESS)
        return -1;
    int n = 0;
    ACL_SIZE_INFORMATION info{};
    if (dacl && GetAclInformation(dacl, &info, sizeof info, AclSizeInformation))
        for (DWORD i = 0; i < info.AceCount; ++i) {
            void* ace = nullptr;
            if (!GetAce(dacl, i, &ace) || static_cast<ACE_HEADER*>(ace)->AceType != ACCESS_ALLOWED_ACE_TYPE)
                continue;
            const bool is_inherited = (static_cast<ACE_HEADER*>(ace)->AceFlags & INHERITED_ACE) != 0;
            if (is_inherited == inherited && EqualSid(&static_cast<ACCESS_ALLOWED_ACE*>(ace)->SidStart, sid))
                ++n;
        }
    LocalFree(sd);
    return n;
}
} // namespace

int main() {
    wchar_t tmp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmp);
    const auto root = std::filesystem::path(tmp) / (L"sixm-ui-acl-test-" + std::to_wstring(GetCurrentProcessId()));
    const auto folder = root / L"ui_host";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(folder / L"locales", ec);
    std::ofstream(folder / L"msix_cef_ui_host.exe") << "x";
    std::ofstream(folder / L"locales" / L"en-US.pak") << "x";

    // Container ids: stable per folder, whatever the case or a final separator; another folder differs.
    const auto id = sixm::ui::install_container_id(folder);
    check(id.size() == 9 && id[0] == 'i' && id.find_first_not_of("0123456789abcdef", 1) == std::string::npos, "id is i + 8 hex digits");
    std::wstring upper = folder.wstring();
    for (auto& c : upper) c = static_cast<wchar_t>(towupper(c));
    check(sixm::ui::install_container_id(upper + L"\\") == id, "id ignores case and a trailing separator");
    check(sixm::ui::install_container_id(root / L"other" / L"ui_host") != id, "another folder has another id");
    check(sixm::ui::persistent_acls(folder), "the temporary folder's drive keeps access lists");

    const std::wstring prefix = L"sixm.test.acl." + std::to_wstring(GetCurrentProcessId());
    PSID old1 = container(prefix + L".menus.client1111");
    PSID old2 = container(prefix + L".hud.client2222");
    PSID keep = container(prefix + L".menus." + std::wstring(id.begin(), id.end()));
    PSID all_packages = nullptr, everyone = nullptr;
    ConvertStringSidToSidW(L"S-1-15-2-1", &all_packages);
    ConvertStringSidToSidW(L"S-1-1-0", &everyone);
    check(old1 && old2 && keep && all_packages && everyone, "SIDs derived");
    check(sixm::ui::is_container_sid(old1) && !sixm::ui::is_container_sid(all_packages) && !sixm::ui::is_container_sid(everyone),
          "only package SIDs count as containers");
    check(grant(folder, old1) && grant(folder, old2) && grant(folder, keep) && grant(folder, all_packages) && grant(folder, everyone),
          "grants written");
    const auto pak = folder / L"locales" / L"en-US.pak";
    // Windows stores an inheritable GENERIC_READ | GENERIC_EXECUTE grant as two explicit ACEs: one for the folder
    // itself (mapped rights) and an inherit-only one (generic rights).
    check(aces(folder, old1, false) == 2 && aces(pak, old1, true) == 1, "an old grant is on the folder and inherited by its files");

    const auto first = sixm::ui::remove_stale_container_aces(folder, {prefix + L".menus." + std::wstring(id.begin(), id.end())});
    check(first.error.empty() && first.removed == 4, "the two old containers' entries are removed");
    check(aces(folder, old1, false) == 0 && aces(folder, old2, false) == 0, "no old entry left on the folder");
    check(aces(pak, old1, true) == 0 && aces(pak, old2, true) == 0, "no inherited copy left in its files");
    check(aces(folder, keep, false) == 2 && aces(pak, keep, true) == 1, "the kept container's grant stays");
    check(aces(folder, all_packages, false) == 2 && aces(folder, everyone, false) == 2 && aces(pak, everyone, true) == 1, "other entries stay");
    const auto second = sixm::ui::remove_stale_container_aces(folder, {prefix + L".menus." + std::wstring(id.begin(), id.end())});
    check(second.error.empty() && second.removed == 0, "a second run removes nothing");

    // Shared use: the last user is the one that may delete the profiles.
    const std::string use = "test" + std::to_string(GetCurrentProcessId());
    sixm::ui::SharedContainerUse a, b;
    a.join(use);
    check(a.joined() && !a.others(), "one user: no others");
    b.join(use);
    check(a.others() && b.others(), "two users see each other");
    check(b.leave(), "the first to leave is told another remains");
    check(!a.others(), "after it left, no others");
    check(!a.leave(), "the last to leave is told none remains");

    FreeSid(old1);
    FreeSid(old2);
    FreeSid(keep);
    LocalFree(all_packages);
    LocalFree(everyone);
    std::filesystem::remove_all(root, ec);
    std::printf(failures ? "%d check(s) failed\n" : "all checks passed\n", failures);
    return failures ? 1 : 0;
}
