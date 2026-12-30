#pragma once
// SixM Online character creator (Tier A): the game's own people a character can be, by body and face. GTA VI has no
// face sliders: each person (ambient ped model) has its own face and body, so the creator chooses WHO the player is.
// The list is generated (tools/creator/gen_creator_catalogue.py -> creator_catalogue.inc) with the server's copy
// (server/examples/online.creator/config.toml) and the appearance catalogue the server reports models against. C++17:
// the F8 menu (SixMMenu.asi), the game module and the network client include it.
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sixm::larp {

struct CreatorFace {
    std::uint64_t key;   ///< the game's 64-bit model key
    const char *id;      ///< catalogue id: the game's model name (what the server stores and peers report)
    const char *label;   ///< what the menu shows ("Streetwear")
    char body;           ///< 'm' male, 'f' female
    char group;          ///< 'p' online player, 'y' young, 'x' adult, 'm' middle-aged, 'o' older, 'g' gang
};

#define SIXM_CREATOR_ROW(key, id, label, body, group) CreatorFace{key, id, label, body, group},
inline constexpr CreatorFace creatorFaces[] = {
#include "creator_catalogue.inc"
};
#undef SIXM_CREATOR_ROW
inline constexpr std::size_t creatorFaceCount = sizeof(creatorFaces) / sizeof(creatorFaces[0]);
/// The etag of server/data/appearance-catalogue.larp.json once it lists the creator's people.
inline constexpr const char *creatorAppearanceEtag = SIXM_CREATOR_APPEARANCE_ETAG;

inline const CreatorFace *creatorFaceByKey(std::uint64_t key) noexcept {
    if (!key) return nullptr;
    for (const auto &f : creatorFaces)
        if (f.key == key) return &f;
    return nullptr;
}
inline const CreatorFace *creatorFaceById(const char *id) noexcept {
    if (!id || !*id) return nullptr;
    for (const auto &f : creatorFaces)
        if (std::strcmp(f.id, id) == 0) return &f;
    return nullptr;
}
/// A person in a body ('m' or 'f') and, when group is not 0, in that group (CreatorFace::group).
inline bool creatorIn(const CreatorFace &f, char body, char group) noexcept {
    return f.body == body && (!group || f.group == group);
}
/// How many people a body has (in a group, when group is not 0).
inline std::size_t creatorBodyCount(char body, char group = 0) noexcept {
    std::size_t n = 0;
    for (const auto &f : creatorFaces) n += creatorIn(f, body, group);
    return n;
}
/// The index'th person of a body (and group) (0-based, in list order), or nullptr past the end.
inline const CreatorFace *creatorFaceOf(char body, std::size_t index, char group = 0) noexcept {
    for (const auto &f : creatorFaces)
        if (creatorIn(f, body, group) && index-- == 0) return &f;
    return nullptr;
}
/// Where a person sits in its body's list (in a group, when group is not 0) (0-based), or -1 when the key is not a
/// creator person there.
inline int creatorFaceIndex(std::uint64_t key, char group = 0) noexcept {
    const CreatorFace *face = creatorFaceByKey(key);
    if (!face || (group && face->group != group)) return -1;
    int i = 0;
    for (const auto &f : creatorFaces) {
        if (&f == face) return i;
        i += creatorIn(f, face->body, group);
    }
    return -1;
}

}  // namespace sixm::larp
