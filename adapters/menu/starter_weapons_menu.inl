// ---- 0.2.43 starter weapons: the server's [spawn] starter_weapons, given in game -----------------------------------------
// Included by sixm_menu.cpp inside its anonymous namespace; sixm_menu::tick calls starterWeaponsTick. The rules are
// adapters/larp/starter_weapons.hpp (StarterWeaponPlan, tested headless); this file reads the game and runs the gives
// and take-backs as jobs on Kerosene's worker fiber (they wait for the game a few frames).
//   * Give: VI_GIVE_ITEM_TO_PED_ASYNC through vspawn::giveItemRaw with Kerosene's "keep" landing (the Weapons page's
//     first try: onto the body where there is room, nothing swapped, dropped or thrown; checked in game on Jason
//     2026-12-02/06). Never the swap: a player whose handgun places are full keeps their own guns. Then the ammo of its
//     type is raised to the starter amount if lower (SET_PED_AMMO_BY_TYPE, as Kerosene's ammo rows), never added on top.
//   * Take back (the client gone): _REMOVE_PED_WEAPONS_OF_TYPE by the weapon's carry class, as Kerosene's loadouts remove
//     (the game's own remove: not dropped, not stored). The game has no remove by hash, and that one takes the FIRST
//     weapon of the class it finds, so (0.2.43 final review #8) it is used only while the body carries no other weapon
//     of that class (larp::takeBackHitsOwn): otherwise the take-back is skipped and logged, the player's own weapon is
//     never touched (SixM's stays on that body). A weapon of the player's own the game took anyway (a race) is given
//     straight back. The ammo of its type goes back to at most what the ped had before, removed or not (0.2.43 r3 review
//     fix 9: a skipped take-back still takes SixM's ammo, larp::takeBackAmmo; the K17 left on the body then holds what
//     the player had before, 0 when nothing).
//   * Components (a suppressor), EXPERIMENTAL (0.2.43 final review #7): the server sends them only with [spawn]
//     starter_weapons_components_experimental = true (the Online preset sends none). The game fits them to the weapon
//     object, not the item, so on a drawn weapon SixM gave this body: the game's own mods list for the weapon is read
//     once (_GET_MODIFICATIONS_OF_WEAPON_ITEM 0xEA6BBD45D8A1E164: logged, "starter weapons: mods of ..."); a configured
//     component the list does not name is never fitted; one that is goes on with _ADD_WEAPON_OBJECT_COMPONENTS
//     (0x7EB4D8252084C7E1) in an array built on the header the game made for that list (larp::ScriptArrays::build:
//     count 1, every element the component, bounded); a tick later _IS_WEAPON_MOD_ON_WEAPON_OBJECT and
//     _IS_PED_CURRENT_WEAPON_SILENCED say whether it worked: the first candidate that silences the weapon is kept (and
//     is the only one fitted on later draws), one that is on but does not silence is taken off again
//     (_REMOVE_WEAPON_OBJECT_COMPONENT). Never on a weapon the player owned themselves (it would reach their story save).
//     Any of these natives not returning switches components off for the session (larp::ComponentFit).
// IN-GAME CHECKS (WEAPONS.md has none of these on a SixM body yet): the give on a creator body (an ambient ped model the
// player controls), whether the keep landing draws the weapon (it is put away again if it does), the arrest reading
// (TASK::IS_PED_BEING_ARRESTED, corroborated, not called by SixM before), and, on the Testing config only, the
// components: the mods list, the array layout and which component silences the Klose K17.
namespace starter {
constexpr uint64_t kRemoveOfClass = 0xEA2BB98924C11E6Cull;  // _REMOVE_PED_WEAPONS_OF_TYPE(ped, carry class) (Kerosene)
constexpr uint64_t kCurrentWeapon = 0x465FE2ABC5781BB4ull;  // GET_CURRENT_PED_WEAPON(ped, Hash*, int, BOOL)
constexpr uint64_t kCutscenePlaying = 0x5729033625EDA6F2ull;
constexpr uint64_t kBeingArrested = 0xBA0129776F5F60C5ull;  // TASK::IS_PED_BEING_ARRESTED(ped) -> int
constexpr uint64_t kGiveOne = 1ull | (0xFFFFFFFFull << 32);  // the give's count cell: one of it
constexpr uint64_t kGiveReason = 0xE4DF46D5ull << 32;         // joaat("default")
constexpr uint64_t kLandKeep = 0;                             // weapons.cpp Fit::Keep
constexpr uint64_t kWeaponEntity = 0x650F4A03C4C6F56Cull;     // GET_CURRENT_PED_WEAPON_ENTITY_INDEX(ped, int) (weapon_host.inl)
constexpr uint64_t kAddComponents = 0x7EB4D8252084C7E1ull;    // _ADD_WEAPON_OBJECT_COMPONENTS(weapon object, script array*) -> BOOL
// VISE re-deep explosions-radio-weapons-1.0.2.1 (static, not called by SixM before; components only, experimental):
constexpr uint64_t kModsOf = 0xEA6BBD45D8A1E164ull;           // _GET_MODIFICATIONS_OF_WEAPON_ITEM(u32 weapon, ScriptArray**) -> BOOL
constexpr uint64_t kModOn = 0x0BBE7D0D80981DB3ull;            // _IS_WEAPON_MOD_ON_WEAPON_OBJECT(weapon object, u32) -> BOOL
constexpr uint64_t kRemoveComponent = 0x097C22FBD51D88D4ull;  // _REMOVE_WEAPON_OBJECT_COMPONENT(weapon object, u32) -> BOOL
constexpr uint64_t kSilenced = 0x272EFAD142263DCAull;         // _IS_PED_CURRENT_WEAPON_SILENCED(ped) -> BOOL

larp::HeldChannel<larp::StarterWeaponsV1> g_channel;
larp::StarterWeaponPlan g_plan;
std::atomic<int> g_state{1};  // SixMMenuStarterWeapons: 1 nothing of SixM's on a story character, 2 still some to take back
std::map<uint64_t, Ped> g_peds;  // ped key -> the ped (what was given, for taking it back)
uint64_t g_next = 0;
std::set<uint32_t> g_kept;  // taken by a script (loadout_menu.inl): not given again until the server's next list
uint32_t g_keptSerial = 0;
larp::StarterWeaponPlan::Occasion g_saidOccasion = larp::StarterWeaponPlan::Occasion::none;
bool g_saidOnline = false;
std::map<uint32_t, std::array<uint32_t, larp::StarterWeaponsV1::maxComponents>> g_components;  // weapon -> its components
larp::ComponentFit g_fit;  // which component next, and what came of it (review #7)
struct Mods {
    bool read = false, ok = false;
    uint64_t header[larp::ScriptArrays::headerCells] = {};
    std::vector<uint32_t> list;
};
std::map<uint32_t, Mods> g_mods;  // weapon -> the game's mods list for it (read once)
std::set<uint32_t> g_saidMods;     // weapons whose skipped candidates were logged
struct Pending {
    bool active = false;
    Entity object{};
    uint32_t weapon = 0, component = 0;
    uint64_t at = 0;
} g_pending;            // a fit waiting a tick to be read
Entity g_doneObject{};  // the weapon object nothing more is fitted on

bool yes(BOOL v) { return (uint32_t(v) & 0xFF) != 0; }
uint64_t keyOf(const Ped &p) { return p.valid() ? (p.a ^ (p.b << 1)) | 1 : 0; }
bool carried(const Ped &p, uint32_t w) { return yes(WEAPON::IS_PED_CARRYING_WEAPON(p, w)); }
/// The player owns it: on the body, held, or in the character's inventory (Kerosene's weapons.cpp has()).
bool owns(const Ped &p, uint32_t w) {
    if (carried(p, w) || yes(WEAPON::HAS_PED_GOT_WEAPON(p, w, 0, FALSE))) return true;
    const int inv = INVENTORY::_INVENTORY_GET_INVENTORY_ID_FROM_PED(p);
    return inv != 0 && inv != -1 && INVENTORY::_INVENTORY_GET_INVENTORY_ITEM_COUNT_WITH_ITEMID(inv, w, FALSE) > 0;
}
uint32_t inHand(const Ped &p) {
    alignas(16) uint64_t out[2] = {};
    vh::invoke<uint64_t>(kCurrentWeapon, p, out, 0, FALSE);
    return uint32_t(out[0]);
}
/// The ammo of w's type on p, and the type (0: none, a melee weapon).
int32_t ammoOf(const Ped &p, uint32_t w, uint32_t &type) {
    type = WEAPON::GET_PED_AMMO_TYPE_FROM_WEAPON(p, w);
    return type ? int32_t(WEAPON::GET_PED_AMMO_BY_TYPE(p, type)) : -1;
}
/// Waits (worker fiber) until p owns w (or no longer does), at most `ms` of real time: the same at 20 fps and at 240.
bool waitFor(const Ped &p, uint32_t w, bool want, uint64_t ms) {
    for (const uint64_t end = GetTickCount64() + ms; GetTickCount64() < end && game::exists(p) && owns(p, w) != want;) WAIT(0);
    return game::exists(p) && owns(p, w) == want;
}

/// Worker fiber: one starter weapon onto the player's ped.
void give(const larp::StarterAction a, const Ped p) {
    using Given = larp::StarterWeaponPlan::Given;
    if (!game::exists(p) || !(game::me() == p)) {
        util::log("sixm: starter weapons: %08X not given: the player's body changed", a.hash);
        return g_plan.given(a, Given::failed, -1);
    }
    if (owns(p, a.hash)) return g_plan.given(a, Given::owned, -1);
    if (!yes(WEAPON::IS_WEAPON_VALID(a.hash))) {
        util::log("sixm: starter weapons: %08X is not a weapon in this game ([spawn] starter_weapons on the server)", a.hash);
        return g_plan.given(a, Given::failed, -1);
    }
    uint32_t type0 = 0;
    const int32_t before = ammoOf(p, a.hash, type0);
    const uint32_t held = inHand(p);
    std::string why;
    vspawn::giveItemRaw(p, a.hash, kGiveOne, kGiveReason, kLandKeep, &why);
    if (!waitFor(p, a.hash, true, 1500)) {
        util::log("sixm: starter weapons: the game didn't take %08X (%s)", a.hash, why.empty() ? "no room on the body?" : why.c_str());
        return g_plan.given(a, Given::failed, -1);
    }
    g_peds[keyOf(p)] = p;
    uint32_t type = 0;
    const int32_t have = ammoOf(p, a.hash, type);
    const int32_t known = type && type == type0 ? before : -1;
    if (a.ammo > 0 && type && have >= 0) {
        const int32_t want = std::max(known >= 0 ? known : have, a.ammo);  // at least the starter amount, never on top
        if (want != have) WEAPON::SET_PED_AMMO_BY_TYPE(p, type, want, 0);
    }
    // The keep landing should only put it on the body; if it drew it, the player gets their hands back.
    if (inHand(p) == a.hash && held != a.hash) {
        const Hash back = held ? Hash(held) : WEAPON::_GET_DEFAULT_UNARMED_WEAPON_HASH(p);
        if (back) WEAPON::SET_CURRENT_PED_WEAPON(p, back, TRUE, 0, FALSE, FALSE, 0);
    }
    uint32_t t = 0;
    util::log("sixm: starter weapons: gave %08X, ammo %d (before %d, starter %d)", a.hash, int(ammoOf(p, a.hash, t)), int(known), int(a.ammo));
    g_plan.given(a, Given::given, known);
}

/// Copies n bytes of the game's memory at `address` (false when it cannot be read: nothing copied is used).
bool readGame(uint64_t address, void *out, size_t n) {
    if (!address || !out) return false;
    __try {
        std::memcpy(out, reinterpret_cast<const void *>(address), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool returnedNow() { return nativeLastCallStatus() == VHCallStatus::Returned; }
/// The game's mods list for weapon w (read once a session; nullptr: none read).
const Mods *modsOf(uint32_t w) {
    Mods &m = g_mods[w];
    if (m.read) return m.ok ? &m : nullptr;
    m.read = true;
    if (!game::nativeOk(kModsOf)) {
        util::log("sixm: starter weapons: components: _GET_MODIFICATIONS_OF_WEAPON_ITEM is not in this game: nothing fitted");
        return nullptr;
    }
    alignas(16) uint64_t out[8] = {};  // the game writes a pointer to its array into the first cell
    const BOOL ok = vh::invoke<BOOL>(kModsOf, Hash(w), reinterpret_cast<uint64_t>(out));
    if (!returnedNow()) {
        g_fit.switchOff();
        util::log("sixm: starter weapons: components: _GET_MODIFICATIONS_OF_WEAPON_ITEM did not return: components off this session");
        return nullptr;
    }
    const uint64_t array = out[0];
    if (!yes(ok) || !array || !readGame(array, m.header, sizeof m.header) || !larp::ScriptArrays::listOk(m.header)) {
        util::log("sixm: starter weapons: components: no mods list for %08X (returned %d, array %llX, count %u, element %u): nothing fitted",
                  w, int(yes(ok)), (unsigned long long)array, unsigned(larp::ScriptArrays::count(m.header)),
                  unsigned(larp::ScriptArrays::elementSize(m.header)));
        return nullptr;
    }
    std::vector<unsigned char> bytes(size_t(larp::ScriptArrays::count(m.header)) * larp::ScriptArrays::elementSize(m.header));
    if (!bytes.empty() && !readGame(array + 0x28, bytes.data(), bytes.size())) {
        util::log("sixm: starter weapons: components: the mods list of %08X could not be read: nothing fitted", w);
        return nullptr;
    }
    m.list = larp::ScriptArrays::hashes(m.header, bytes.data());
    m.ok = true;
    std::string text;
    for (const uint32_t h : m.list) text += util::fmt(" %08X", h);
    util::log("sixm: starter weapons: mods of %08X (%u, element %u bytes):%s", w, unsigned(m.list.size()),
              unsigned(larp::ScriptArrays::elementSize(m.header)), text.empty() ? " none" : text.c_str());
    return &m;
}

/// Experimental components on the weapon object in the player's hand, if it is one SixM gave this body (one step per
/// tick: a fit, or the reading of the last fit). Only components the server sent (only with its experimental switch).
void fitComponents(const Ped &me, uint64_t now) {
    if (g_fit.off()) return;
    const uint32_t w = inHand(me);
    if (g_pending.active) {  // the last fit, read a tick later on the same object
        if (now < g_pending.at + 250) return;
        g_pending.active = false;
        const Entity object = w == g_pending.weapon ? vh::invoke<Entity>(kWeaponEntity, me, 0) : Entity{};
        const uint32_t c = g_pending.component;
        if (!object.valid() || !(object == g_pending.object)) {
            const auto v = g_fit.lost(g_pending.weapon, c);
            util::log("sixm: starter weapons: component %08X on %08X: the weapon was put away before it could be read (%s)", c,
                      g_pending.weapon, v == larp::ComponentFit::Verdict::dropped ? "not tried again" : "tried again");
            return;
        }
        const bool canAsk = game::nativeOk(kModOn) && game::nativeOk(kSilenced);
        const BOOL on = canAsk ? vh::invoke<BOOL>(kModOn, object, Hash(c)) : FALSE;
        const bool onOk = canAsk && returnedNow();
        const BOOL quiet = onOk ? vh::invoke<BOOL>(kSilenced, me) : FALSE;
        if (!onOk || !returnedNow()) {
            g_fit.switchOff();
            util::log("sixm: starter weapons: components: the mod / silenced reading is not available: components off this session");
            return;
        }
        const auto v = g_fit.seen(w, c, yes(on), yes(quiet));
        bool off = false;
        if (v == larp::ComponentFit::Verdict::takeOff && game::nativeOk(kRemoveComponent)) {
            (void)vh::invoke<BOOL>(kRemoveComponent, object, Hash(c));
            off = returnedNow();
            if (!off) g_fit.switchOff();
        }
        if (v == larp::ComponentFit::Verdict::kept) g_doneObject = object;
        util::log("sixm: starter weapons: component %08X on %08X: on %d, silenced %d: %s", c, w, int(yes(on)), int(yes(quiet)),
                  v == larp::ComponentFit::Verdict::kept      ? "KEPT (this is the suppressor)"
                  : v == larp::ComponentFit::Verdict::takeOff ? (off ? "not a suppressor, taken off again" : "not a suppressor, could NOT be taken off")
                  : v == larp::ComponentFit::Verdict::again   ? "did not go on, tried again"
                                                              : "did not go on, not tried again");
        return;
    }
    const auto parts = g_components.find(w);
    if (!w || parts == g_components.end() || !parts->second[0]) return;
    bool granted = false;
    for (const auto &g : g_plan.grants()) granted = granted || (g.ped == keyOf(me) && g.hash == w);
    if (!granted) return;
    const Entity object = vh::invoke<Entity>(kWeaponEntity, me, 0);
    if (!object.valid() || object == g_doneObject || !game::nativeOk(kAddComponents)) return;
    const Mods *mods = modsOf(w);
    larp::ComponentFit::Skip why = larp::ComponentFit::Skip::none;
    const uint32_t c = g_fit.next(w, parts->second, mods ? &mods->list : nullptr, &why);
    if (why == larp::ComponentFit::Skip::notListed && g_saidMods.insert(w).second)
        util::log("sixm: starter weapons: a configured component of %08X is not one of its mods (the list above): not fitted", w);
    if (!c) {
        g_doneObject = object;
        return;
    }
    alignas(16) uint64_t array[larp::ScriptArrays::builtCells] = {};
    if (!mods || !larp::ScriptArrays::build(mods->header, c, array)) {
        g_doneObject = object;
        util::log("sixm: starter weapons: components: the game's array header for %08X is not usable: nothing fitted", w);
        return;
    }
    const BOOL result = vh::invoke<BOOL>(kAddComponents, object, reinterpret_cast<uint64_t>(array));
    const bool back = returnedNow();
    g_fit.called(back);
    if (!back) {
        util::log("sixm: starter weapons: _ADD_WEAPON_OBJECT_COMPONENTS did not return for %08X: components off this session", w);
        return;
    }
    g_pending.active = true;
    g_pending.object = object;
    g_pending.weapon = w;
    g_pending.component = c;
    g_pending.at = now;
    util::log("sixm: starter weapons: component %08X onto %08X (fit %u): the game says %d; read next tick", c, w, g_fit.calls(),
              int(yes(result)));
}

/// Worker fiber: what SixM gave, taken back from the ped it went to (the client is gone: the story may save again).
void revoke(const larp::StarterAction a) {
    const auto it = g_peds.find(a.ped);
    const Ped p = it == g_peds.end() ? Ped{} : it->second;
    if (!game::exists(p)) return g_plan.revoked(a, true, -1);  // the body is gone (a SixM body is deleted on leaving)
    uint32_t type = 0;
    const int32_t left = ammoOf(p, a.hash, type);
    if (carried(p, a.hash)) {
        const int cls = carry::weaponClass(a.hash);
        std::vector<std::pair<uint32_t, int>> body;  // review #8: what else of that class the body carries
        uint32_t other = 0;
        for (const uint32_t w : weapons::carriedList(p)) {
            const int k = w == a.hash ? cls : carry::weaponClass(w);
            body.push_back({w, k});
            if (w != a.hash && (k == cls || k < 0) && !other) other = w;
        }
        if (larp::takeBackHitsOwn(a.hash, cls, body)) {
            if (cls > 0)
                util::log("sixm: starter weapons: %08X not taken back: the body also carries %08X of its carry class %d, and the "
                          "game removes by class (it could take the player's own): SixM's stays on that body",
                          a.hash, other, cls);
            else
                util::log("sixm: starter weapons: %08X has no carry class to remove it by: it stays on that body", a.hash);
        } else {
            const std::vector<uint32_t> before = weapons::carriedList(p);
            for (int k = 0; k < 4 && carried(p, a.hash); ++k) {  // one removal at a time, each awaited (Kerosene's loadouts)
                const size_t had = weapons::carriedList(p).size();
                vh::invoke<uint64_t>(kRemoveOfClass, p, cls);
                for (const uint64_t end = GetTickCount64() + 1500; GetTickCount64() < end && carried(p, a.hash) &&
                                                                   weapons::carriedList(p).size() >= had;)
                    WAIT(0);
            }
            // The game removes the first weapon of that class it finds: one of the player's own goes straight back.
            const std::vector<uint32_t> after = weapons::carriedList(p);
            for (uint32_t w : before) {
                if (w == a.hash || std::find(after.begin(), after.end(), w) != after.end()) continue;
                std::string why;
                vspawn::giveItemRaw(p, w, kGiveOne, kGiveReason, kLandKeep, &why);
                const bool back = waitFor(p, w, true, 1500);
                util::log("sixm: starter weapons: %08X went with it: %s", w, back ? "given back" : "NOT given back");
            }
        }
    }
    const bool removed = !owns(p, a.hash);
    // r3 review fix 9: SixM's ammo goes whether or not the weapon could be removed.
    int32_t ammoNow = -1;
    if (type) {
        const int32_t now = int32_t(WEAPON::GET_PED_AMMO_BY_TYPE(p, type));
        if (const int32_t back = larp::takeBackAmmo(now, a.restoreAmmo); back >= 0) WEAPON::SET_PED_AMMO_BY_TYPE(p, type, back, 0);
        ammoNow = int32_t(WEAPON::GET_PED_AMMO_BY_TYPE(p, type));
    }
    util::log("sixm: starter weapons: took back %08X: %s (ammo was %d, back to at most %d, now %d)", a.hash,
              removed ? "removed" : "NOT removed, still on the body: only SixM's ammo taken back", int(left), int(a.restoreAmmo),
              int(ammoNow));
    g_plan.revoked(a, removed, left);
    for (auto i = g_peds.begin(); i != g_peds.end();) {  // forget the bodies nothing is owed by any more
        bool owed = false;
        for (const auto &g : g_plan.grants()) owed = owed || g.ped == i->first;
        i = owed ? std::next(i) : g_peds.erase(i);
    }
}
}  // namespace starter

/// Every frame from sixm_menu::tick: four times a second, the record, the player and the plan.
void starterWeaponsTick(uint64_t now) {
    namespace st = starter;
    if (now < st::g_next) return;
    st::g_next = now + 250;
    struct Tell { ~Tell() { starter::g_state = starter::g_plan.settled() ? 1 : 2; } } tell;
    larp::StarterWeaponsV1 rec{};
    const bool present = st::g_channel.read(GetCurrentProcessId(), rec);
    larp::StarterLink link = larp::readStarterLink(rec, present, GetCurrentProcessId(), now);
    if (link.serial != st::g_keptSerial || !link.online) st::g_kept.clear(), st::g_keptSerial = link.serial;
    if (!st::g_kept.empty()) {
        uint32_t n = 0;
        for (uint32_t i = 0; i < link.count; ++i)
            if (!st::g_kept.count(link.weapons[i].hash)) link.weapons[n++] = link.weapons[i];
        link.count = n;
    }
    if (link.online) {
        st::g_components.clear();
        for (uint32_t i = 0; i < link.count; ++i) st::g_components[link.weapons[i].hash] = link.weapons[i].components;
    }
    if (!link.online && !st::g_plan.online() && st::g_plan.grants().empty() && !st::g_plan.busy()) return;  // single player
    larp::StarterPed ped{};
    const Ped me = game::me();
    if (game::exists(me)) {
        ped.key = st::keyOf(me);
        ped.alive = !st::yes(ENTITY::IS_ENTITY_DEAD(me));
        const bool arrested = game::nativeOk(st::kBeingArrested) && vh::invoke<int>(st::kBeingArrested, me) != 0;
        const bool cutscene = game::nativeOk(st::kCutscenePlaying) && st::yes(vh::invoke<BOOL>(st::kCutscenePlaying));
        ped.free = !arrested && !cutscene && !st::yes(CAM::IS_SCREEN_FADED_OUT()) && !st::yes(STREAMING::IS_PLAYER_SWITCH_IN_PROGRESS());
    }
    int owned[larp::StarterWeaponsV1::maxWeapons] = {};
    const bool facts = st::g_plan.wantsFacts() && ped.key;
    for (uint32_t i = 0; i < link.count; ++i) owned[i] = facts ? (st::owns(me, link.weapons[i].hash) ? 1 : 0) : -1;
    const larp::StarterAction a = st::g_plan.step(now, link, ped, facts ? owned : nullptr);
    if (link.online && ped.alive && !st::g_plan.busy()) {
        st::fitComponents(me, now);
        for (const auto &g : st::g_plan.grants())  // what the body has left, for its next body (no refill by switching)
            if (g.ped == ped.key) {
                uint32_t type = 0;
                st::g_plan.ammoSeen(ped.key, g.hash, st::ammoOf(me, g.hash, type));
            }
    }
    if (link.online != st::g_saidOnline || (link.online && st::g_plan.occasion() != st::g_saidOccasion)) {
        st::g_saidOnline = link.online;
        st::g_saidOccasion = st::g_plan.occasion();
        const auto c = st::g_plan.counts();
        util::log("sixm: starter weapons: %s, %u weapon(s), occasion %d; given %u, owned %u, failed %u, gave up %u, taken back %u",
                  link.online ? "online" : "offline", unsigned(link.count), int(st::g_saidOccasion), c.given, c.owned, c.failed,
                  c.gaveUp, c.revoked);
    }
    if (a.kind == larp::StarterAction::Kind::none) return;
    // The player's own jobs first (a full queue would also tell them "Busy"): the plan asks again on a later tick.
    const bool posted = jobs::queued() < 24 && (a.kind == larp::StarterAction::Kind::give
                                                    ? jobs::post("SixM starter weapon", [a, me] { st::give(a, me); })
                                                    : jobs::post("SixM starter weapon", [a] { st::revoke(a); }));
    if (!posted) st::g_plan.cancel(a);
}
