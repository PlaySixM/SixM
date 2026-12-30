// See container_acl.hpp.
#include "adapters/ui/container_acl.hpp"

#include <aclapi.h>
#include <userenv.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>

#pragma comment(lib, "userenv.lib")
#pragma comment(lib, "advapi32.lib")

namespace sixm::ui {

std::string install_container_id(const std::filesystem::path& folder) {
    std::error_code ec;
    std::filesystem::path full = std::filesystem::absolute(folder, ec);
    if (ec)
        full = folder;
    std::wstring s = full.lexically_normal().wstring();
    for (auto& c : s)
        if (c == L'/')
            c = L'\\';
    while (s.size() > 3 && s.back() == L'\\')
        s.pop_back();
    if (!s.empty())
        CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    std::uint64_t h = 14695981039346656037ull; // FNV-1a 64 over the UTF-16 code units
    for (wchar_t c : s) {
        h = (h ^ static_cast<std::uint8_t>(c & 0xff)) * 1099511628211ull;
        h = (h ^ static_cast<std::uint8_t>((c >> 8) & 0xff)) * 1099511628211ull;
    }
    char out[16]{};
    std::snprintf(out, sizeof out, "i%08x", static_cast<unsigned>(static_cast<std::uint32_t>(h ^ (h >> 32))));
    return out;
}

bool persistent_acls(const std::filesystem::path& folder) {
    wchar_t volume[MAX_PATH + 1]{};
    if (!GetVolumePathNameW(folder.c_str(), volume, MAX_PATH))
        return true;
    DWORD flags = 0;
    if (!GetVolumeInformationW(volume, nullptr, 0, nullptr, nullptr, &flags, nullptr, 0))
        return true;
    return (flags & FILE_PERSISTENT_ACLS) != 0;
}

bool is_container_sid(PSID sid) {
    if (sid == nullptr || !IsValidSid(sid))
        return false;
    const SID_IDENTIFIER_AUTHORITY package = SECURITY_APP_PACKAGE_AUTHORITY;
    const auto* authority = GetSidIdentifierAuthority(sid);
    if (std::memcmp(authority, &package, sizeof package) != 0)
        return false;
    return *GetSidSubAuthorityCount(sid) == SECURITY_APP_PACKAGE_RID_COUNT &&
           *GetSidSubAuthority(sid, 0) == SECURITY_APP_PACKAGE_BASE_RID;
}

namespace {
struct SidFree {
    void operator()(void* p) const noexcept {
        if (p != nullptr)
            FreeSid(p);
    }
};
struct LocalFreer {
    void operator()(void* p) const noexcept {
        if (p != nullptr)
            LocalFree(p);
    }
};
} // namespace

namespace {
/// The rights `dacl` leaves an AppContainer on one file, in the order Windows reads it (a refusal before a grant counts).
bool container_may_read(PACL dacl, PSID container, PSID all_packages) {
    ACL_SIZE_INFORMATION info{};
    if (dacl == nullptr || !GetAclInformation(dacl, &info, sizeof info, AclSizeInformation))
        return false; // no access list at all: open to users, never to containers
    GENERIC_MAPPING map{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
    DWORD wanted = FILE_GENERIC_READ;
    for (DWORD i = 0; i < info.AceCount && wanted != 0; ++i) {
        void* ace = nullptr;
        if (!GetAce(dacl, i, &ace))
            continue;
        const auto* header = static_cast<ACE_HEADER*>(ace);
        const bool allow = header->AceType == ACCESS_ALLOWED_ACE_TYPE;
        if ((header->AceFlags & INHERIT_ONLY_ACE) != 0 || (!allow && header->AceType != ACCESS_DENIED_ACE_TYPE))
            continue;
        auto* entry = static_cast<ACCESS_ALLOWED_ACE*>(ace); // a refusal has the same layout
        PSID sid = &entry->SidStart;
        if (!EqualSid(sid, container) && !EqualSid(sid, all_packages))
            continue;
        DWORD mask = entry->Mask;
        MapGenericMask(&mask, &map);
        if (!allow && (mask & wanted) != 0)
            return false;
        if (allow)
            wanted &= ~mask;
    }
    return wanted == 0;
}
} // namespace

std::string unreadable_by(const std::filesystem::path& folder, const std::wstring& container) {
    PSID raw = nullptr;
    if (FAILED(DeriveAppContainerSidFromAppContainerName(container.c_str(), &raw)) || raw == nullptr)
        return "the container has no SID";
    const std::unique_ptr<void, SidFree> sid(raw);
    BYTE all[SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof all;
    if (!CreateWellKnownSid(WinBuiltinAnyPackageSid, nullptr, all, &size))
        return "Windows error " + std::to_string(GetLastError());
    const bool lists = persistent_acls(folder);
    const auto wrong = [&](const std::filesystem::path& p) -> std::string {
        const DWORD a = GetFileAttributesW(p.c_str());
        if (a == INVALID_FILE_ATTRIBUTES)
            return "Windows error " + std::to_string(GetLastError());
        if (a & FILE_ATTRIBUTE_REPARSE_POINT)
            return "it is a link";
        // The container gets at most what its user may do.
        const HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                     FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            const DWORD e = GetLastError(); // in use by a virus scanner this moment: the right to read it is there
            return e == ERROR_SHARING_VIOLATION ? "" : "Windows error " + std::to_string(e);
        }
        PACL dacl = nullptr;
        PSECURITY_DESCRIPTOR sd = nullptr;
        const DWORD e = lists ? GetSecurityInfo(h, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr, &sd) : ERROR_SUCCESS;
        CloseHandle(h);
        const std::unique_ptr<void, LocalFreer> sd_h(sd);
        if (e != ERROR_SUCCESS)
            return "Windows error " + std::to_string(e);
        return !lists || container_may_read(dacl, raw, all) ? "" : "its access list does not let the page in";
    };
    if (const auto w = wrong(folder); !w.empty())
        return "the folder: " + w;
    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(folder, ec), end;
    for (; !ec && it != end; it.increment(ec))
        if (const auto w = wrong(it->path()); !w.empty()) {
            const auto name = it->path().lexically_relative(folder).generic_u8string();
            return std::string(name.begin(), name.end()) + ": " + w;
        }
    return ec ? "the folder cannot be listed: Windows error " + std::to_string(ec.value()) : "";
}

ContainerAclCleanup remove_stale_container_aces(const std::filesystem::path& folder, const std::vector<std::wstring>& keep) {
    ContainerAclCleanup result;
    std::vector<std::unique_ptr<void, SidFree>> kept;
    for (const auto& name : keep) {
        PSID sid = nullptr;
        if (FAILED(DeriveAppContainerSidFromAppContainerName(name.c_str(), &sid)) || sid == nullptr) {
            result.error = "cannot derive the SID of a container to keep";
            return result; // never remove what might be a container in use
        }
        kept.emplace_back(sid);
    }
    // The runtime's own grant lock: a grant rewrites the whole DACL (read, add, write back).
    HANDLE lock = CreateMutexW(nullptr, FALSE, L"Local\\msix.rt.ui.acl-grant");
    if (lock == nullptr) {
        result.error = "cannot open the folder grant lock";
        return result;
    }
    const DWORD w = WaitForSingleObject(lock, 120000);
    if (w != WAIT_OBJECT_0 && w != WAIT_ABANDONED) {
        CloseHandle(lock);
        result.error = "another process is still granting folder access";
        return result;
    }
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (GetNamedSecurityInfoW(folder.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr,
                              &sd) != ERROR_SUCCESS) {
        ReleaseMutex(lock);
        CloseHandle(lock);
        result.error = "cannot read the folder's access list";
        return result;
    }
    std::unique_ptr<void, LocalFreer> sd_h(sd);
    ACL_SIZE_INFORMATION info{};
    if (dacl == nullptr || !GetAclInformation(dacl, &info, sizeof info, AclSizeInformation)) {
        ReleaseMutex(lock);
        CloseHandle(lock);
        return result; // no DACL: nothing granted, nothing to remove
    }
    std::vector<DWORD> stale;
    for (DWORD i = 0; i < info.AceCount; ++i) {
        void* ace = nullptr;
        if (!GetAce(dacl, i, &ace))
            continue;
        const auto* header = static_cast<ACE_HEADER*>(ace);
        if (header->AceType != ACCESS_ALLOWED_ACE_TYPE || (header->AceFlags & INHERITED_ACE) != 0)
            continue;
        PSID sid = const_cast<DWORD*>(&static_cast<ACCESS_ALLOWED_ACE*>(ace)->SidStart);
        if (!is_container_sid(sid))
            continue;
        bool keep_it = false;
        for (const auto& k : kept)
            keep_it = keep_it || EqualSid(sid, k.get());
        if (!keep_it)
            stale.push_back(i);
    }
    if (!stale.empty()) {
        std::vector<unsigned char> copy(dacl->AclSize);
        std::memcpy(copy.data(), dacl, dacl->AclSize);
        auto* edited = reinterpret_cast<PACL>(copy.data());
        bool ok = true;
        for (auto it = stale.rbegin(); it != stale.rend() && ok; ++it)
            ok = DeleteAce(edited, *it) != FALSE;
        SECURITY_DESCRIPTOR_CONTROL control = 0;
        DWORD revision = 0;
        const bool is_protected = GetSecurityDescriptorControl(sd, &control, &revision) && (control & SE_DACL_PROTECTED);
        const SECURITY_INFORMATION what = DACL_SECURITY_INFORMATION |
                                          (is_protected ? PROTECTED_DACL_SECURITY_INFORMATION : UNPROTECTED_DACL_SECURITY_INFORMATION);
        std::wstring path = folder.wstring();
        if (!ok)
            result.error = "cannot edit the folder's access list";
        else if (SetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT, what, nullptr, nullptr, edited, nullptr) != ERROR_SUCCESS)
            result.error = "cannot write the folder's access list";
        else
            result.removed = static_cast<int>(stale.size());
    }
    ReleaseMutex(lock);
    CloseHandle(lock);
    return result;
}

void SharedContainerUse::join(const std::string& id) {
    if (handle_ != nullptr)
        return;
    const std::wstring name = L"Local\\sixm.ui.container-users." + std::wstring(id.begin(), id.end());
    handle_ = CreateSemaphoreW(nullptr, 0, 0x7fffffff, name.c_str());
    if (handle_ != nullptr && !ReleaseSemaphore(handle_, 1, nullptr)) {
        CloseHandle(handle_);
        handle_ = nullptr;
    }
}

bool SharedContainerUse::others() const {
    if (handle_ == nullptr)
        return false;
    // The count is this user's own 1 plus everyone else's: read it by adding one and taking it back.
    LONG before = 0;
    if (!ReleaseSemaphore(handle_, 1, &before))
        return true;
    WaitForSingleObject(handle_, 0);
    return before > 1;
}

bool SharedContainerUse::leave() {
    if (handle_ == nullptr)
        return false;
    WaitForSingleObject(handle_, 0); // this user's count
    bool remaining = true;
    LONG before = 0;
    if (ReleaseSemaphore(handle_, 1, &before)) {
        WaitForSingleObject(handle_, 0);
        remaining = before > 0;
    }
    CloseHandle(handle_);
    handle_ = nullptr;
    return remaining;
}

} // namespace sixm::ui
