#pragma once
// The UI host folder's access grants (0.2.43 install audit, item 10).
//
// Each trust domain's UI host runs in an AppContainer that may read and execute the UI host's folder: the grant is an
// inherited ACE on that folder (MSix runtime grant_appcontainer_read_execute). Up to 0.2.43 the container name held
// the client's process id, so every join added one more ACE to the whole CEF folder and none was ever removed: joins
// got slower and after a few hundred the folder's 64 KB ACL was full and the overlay could not start. Now the name is
// stable per installation (install_container_id), and the ACEs earlier joins left behind are removed once
// (remove_stale_container_aces). A volume without access lists (exFAT, FAT) needs no grant at all.
#include <windows.h>

#include <filesystem>
#include <string>
#include <vector>

namespace sixm::ui {

/// "i" + 8 hex digits: the same for the same folder (case and a trailing separator ignored), on every run.
std::string install_container_id(const std::filesystem::path& folder);

/// False on a volume that keeps no access lists (exFAT, FAT): nothing there is access checked, so no grant is
/// needed (and none can be written). True when it cannot be told.
bool persistent_acls(const std::filesystem::path& folder);

/// Why the AppContainer `container` could not read `folder` with everything in it, or "". The runtime's grant only looks at the
/// folder itself; a file in it can have rights of its own (inheritance switched off, moved in, another owner), refuse the
/// container, or be a link. The first such file is named, relative to the folder.
std::string unreadable_by(const std::filesystem::path& folder, const std::wstring& container);

/// True for an AppContainer package SID (S-1-15-2-x-x-x-x-x-x-x), not ALL APPLICATION PACKAGES or a capability.
bool is_container_sid(PSID sid);

struct ContainerAclCleanup {
    int removed = 0;    ///< explicit AppContainer ACEs taken off the folder
    std::string error;  ///< empty: done (or nothing to do)
};
/// Removes the folder's explicit ACCESS_ALLOWED ACEs for AppContainer SIDs other than the `keep` containers'
/// (their inherited copies in the folder's files go with them). Serialised with the runtime's grants
/// (Local\msix.rt.ui.acl-grant). The folder is rewritten only when something is removed.
ContainerAclCleanup remove_stale_container_aces(const std::filesystem::path& folder, const std::vector<std::wstring>& keep);

/// How many GameUi instances (in any process of this logon session) use one installation's containers. A stable
/// container is shared: one client must not delete the profile, or another's grants, while a second one runs.
class SharedContainerUse {
  public:
    SharedContainerUse() = default;
    ~SharedContainerUse() { leave(); }
    SharedContainerUse(const SharedContainerUse&) = delete;
    SharedContainerUse& operator=(const SharedContainerUse&) = delete;
    /// Counts this user in (once).
    void join(const std::string& id);
    /// Another user is counted in (unknown: true, the safe answer).
    [[nodiscard]] bool others() const;
    /// Counts this user out. Returns whether another user remains (false when this one never joined).
    bool leave();
    [[nodiscard]] bool joined() const { return handle_ != nullptr; }

  private:
    HANDLE handle_ = nullptr;
};

} // namespace sixm::ui
