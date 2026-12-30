// ---- 0.2.49 weapons by script (msix.weapons): the orders of server/player_loadout.hpp, done in game ---------------------
// Included by sixm_menu.cpp after starter_weapons_menu.inl and arena_weapons_menu.inl (their game helpers); sixm_menu::tick
// calls loadoutTick. The game module hands over the orders (export SixMLoadoutOrders); the rules are orders::LoadoutPlan
// (shared/player_orders.hpp, tested headless). One job on Kerosene's worker fiber per order: clear, take, give.
//   * Taking: the game removes by carry class, the first weapon of the class it finds. What went with it and was not
//     named comes straight back, with its ammo. A weapon without a carry class (a throwable) cannot be removed: it loses
//     its ammo.
//     On a story character nothing is removed by a class that holds one of the player's own guns (its attachments would be
//     lost, and the story save written with it): the weapon loses its rounds instead (orders::mayRemoveClass).
//   * Giving: onto the body where there is room (2 long guns, 2 handguns, a melee weapon), nothing swapped or dropped.
//   * A story character keeps its weapons in the story save. What the body carried before the first order goes back when
//     the session is over, and story saves wait for it (SixMMenuStarterWeapons). SixM's own bodies are gone by then.
// [untested in game: the whole path; its parts are those of the starter and arena weapons]
namespace scriptarms {
using Held = orders::LoadoutPlan::Held;
orders::LoadoutPlan g_plan;
std::map<uint64_t, Ped> g_peds;
std::set<uint64_t> g_story;  // the bodies that are a story character
uint64_t g_next = 0;

int32_t rounds(const Ped &p, uint32_t w) {
    uint32_t type = 0;
    return starter::ammoOf(p, w, type);
}
void setRounds(const Ped &p, uint32_t w, int32_t n) {
    const auto type = WEAPON::GET_PED_AMMO_TYPE_FROM_WEAPON(p, w);
    if (type && n >= 0) WEAPON::SET_PED_AMMO_BY_TYPE(p, type, n, 0);
}
std::vector<Held> carriedNow(const Ped &p) {
    std::vector<Held> out;
    for (const uint32_t w : weapons::carriedList(p)) out.push_back({w, rounds(p, w)});
    return out;
}
bool put(const Ped &p, uint32_t w, int32_t ammo) {
    if (!starter::carried(p, w)) {
        if (!starter::yes(WEAPON::IS_WEAPON_VALID(w))) {
            util::log("sixm: weapons by script: %08X is not a weapon in this game", w);
            return false;
        }
        const uint32_t hand = starter::inHand(p);
        std::string why;
        vspawn::giveItemRaw(p, w, starter::kGiveOne, starter::kGiveReason, starter::kLandKeep, &why);
        for (const uint64_t end = GetTickCount64() + 1500; GetTickCount64() < end && game::exists(p) && !starter::carried(p, w);) WAIT(0);
        if (!game::exists(p) || !starter::carried(p, w)) {
            util::log("sixm: weapons by script: the game didn't take %08X (%s)", w, why.empty() ? "no room on the body?" : why.c_str());
            return false;
        }
        if (starter::inHand(p) == w && hand != w) {  // it was drawn: the player gets their hands back
            const Hash back = hand ? Hash(hand) : WEAPON::_GET_DEFAULT_UNARMED_WEAPON_HASH(p);
            if (back) WEAPON::SET_CURRENT_PED_WEAPON(p, back, TRUE, 0, FALSE, FALSE, 0);
        }
    }
    setRounds(p, w, ammo);
    return true;
}
/// Takes `named` off the body and gives back what went with them.
void takeOff(const Ped &p, uint64_t body, const std::vector<uint32_t> &named) {
    std::vector<int> own;  // the carry classes of the player's own weapons, on a story character
    if (const auto *before = g_story.count(body) ? g_plan.before(body) : nullptr)
        for (const Held &h : *before) own.push_back(carry::weaponClass(h.hash));
    const std::vector<Held> before = carriedNow(p);
    const auto gone = [&](uint32_t w) { return std::find(named.begin(), named.end(), w) != named.end(); };
    for (const uint32_t w : named) {
        if (!starter::carried(p, w)) continue;
        const int cls = carry::weaponClass(w);
        for (int k = 0; cls >= 1 && cls <= 3 && orders::mayRemoveClass(cls, own) && k < 6 && game::exists(p) && starter::carried(p, w); ++k) {
            const size_t had = weapons::carriedList(p).size();
            vh::invoke<uint64_t>(starter::kRemoveOfClass, p, cls);
            for (const uint64_t end = GetTickCount64() + 1500; GetTickCount64() < end && game::exists(p) && weapons::carriedList(p).size() >= had;) WAIT(0);
            if (weapons::carriedList(p).size() >= had) break;  // it takes nothing
        }
        if (!game::exists(p)) return;
        const bool still = starter::carried(p, w);
        if (still) setRounds(p, w, 0);
        util::log("sixm: weapons by script: %08X %s", w, still ? "cannot be removed: no rounds left for it" : "taken");
    }
    for (const Held &h : before)
        if (!gone(h.hash)) (void)put(p, h.hash, h.ammo);
}
void done(const orders::Loadout o, const Ped p, uint64_t body) {
    if (!game::exists(p) || !(game::me() == p)) return g_plan.cancel();  // the next look sees the new body
    if (!g_plan.knows(body)) {
        std::vector<Held> own;  // the player's own: not what the starter weapons gave this body
        for (Held h : carriedNow(p)) {
            const auto &given = starter::g_plan.grants();
            const auto grant = std::find_if(given.begin(), given.end(), [&](const auto &g) { return g.ped == body && g.hash == h.hash; });
            if (grant == given.end()) own.push_back(h);
        }
        const HMODULE module = GetModuleHandleW(L"sixm-larp-callback.asi");
        const auto ownBody = module ? reinterpret_cast<bool(__cdecl *)()>(GetProcAddress(module, "SixMOwnBody")) : nullptr;
        if (!ownBody || !ownBody()) g_story.insert(body);
        g_plan.remember(body, std::move(own));
        g_peds[body] = p;
    }
    std::vector<uint32_t> named;
    if (o.clear)
        for (const uint32_t w : weapons::carriedList(p)) {
            bool again = false;  // given again right after: only its rounds change
            for (uint32_t i = 0; i < o.giveCount; ++i) again = again || o.give[i].hash == w;
            if (!again) named.push_back(w);
        }
    else named.assign(o.take.begin(), o.take.begin() + std::min<size_t>(o.takeCount, o.take.size()));
    for (const uint32_t w : named) starter::g_kept.insert(w);  // the starter weapons do not bring it back
    takeOff(p, body, named);
    unsigned ok = 0;
    for (uint32_t i = 0; i < o.giveCount && i < o.give.size(); ++i) {
        starter::g_kept.erase(o.give[i].hash);
        ok += put(p, o.give[i].hash, o.give[i].ammo) ? 1 : 0;
    }
    util::log("sixm: weapons by script: order %u done: %s%zu named to go, %u of %u given", o.serial, o.clear ? "clear, " : "", named.size(), ok, unsigned(o.giveCount));
    g_plan.orderDone(o.serial);
}
void putBack(uint64_t body) {
    const auto it = g_peds.find(body);
    const Ped p = it == g_peds.end() ? Ped{} : it->second;
    const auto *before = g_plan.before(body);
    if (before && game::exists(p)) {
        std::vector<uint32_t> others;
        for (const uint32_t w : weapons::carriedList(p))
            if (std::none_of(before->begin(), before->end(), [&](const Held &h) { return h.hash == w; })) others.push_back(w);
        takeOff(p, body, others);
        unsigned ok = 0;
        for (const Held &h : *before) ok += put(p, h.hash, h.ammo) ? 1 : 0;
        util::log("sixm: weapons by script: the session is over: %u of %zu of the player's own weapons are back", ok, before->size());
    }
    g_peds.erase(body);
    g_story.erase(body);
    g_plan.putBackDone(body);
}
}  // namespace scriptarms

/// Every frame from sixm_menu::tick: four times a second, the orders, the player and the plan.
void loadoutTick(uint64_t now) {
    namespace sa = scriptarms;
    if (now < sa::g_next) return;
    sa::g_next = now + 250;
    using Read = bool(__cdecl *)(uint32_t, uint64_t *, orders::Loadouts *);
    const HMODULE module = GetModuleHandleW(L"sixm-larp-callback.asi");
    const auto read = module ? reinterpret_cast<Read>(GetProcAddress(module, "SixMLoadoutOrders")) : nullptr;
    static orders::Loadouts list;  // 2 KB: not on the script fiber's stack
    uint64_t session = 0;
    const bool live = read && read(sizeof list, &session, &list) && session;
    if (!live && sa::g_plan.settled()) return;
    if (live && !list.count && sa::g_plan.settled()) list = {};
    const Ped me = game::me();
    uint64_t body = 0;
    bool free = false;
    if (game::exists(me)) {
        body = starter::keyOf(me);
        const bool arrested = game::nativeOk(starter::kBeingArrested) && vh::invoke<int>(starter::kBeingArrested, me) != 0;
        const bool cutscene = game::nativeOk(starter::kCutscenePlaying) && starter::yes(vh::invoke<BOOL>(starter::kCutscenePlaying));
        free = !starter::yes(ENTITY::IS_ENTITY_DEAD(me)) && !arrested && !cutscene && !starter::yes(CAM::IS_SCREEN_FADED_OUT()) &&
               !starter::yes(STREAMING::IS_PLAYER_SWITCH_IN_PROGRESS()) && arenaarms::g_plan.idle();
    }
    const auto s = sa::g_plan.step(now, live, session, list, body, free);
    using Kind = orders::LoadoutPlan::Step;
    if (s.kind == Kind::nothing) return;
    const bool posted = jobs::queued() < 24 && (s.kind == Kind::order ? jobs::post("SixM weapons", [o = s.order_, me, body] { sa::done(o, me, body); })
                                                                      : jobs::post("SixM weapons", [b = s.body] { sa::putBack(b); }));
    if (!posted) sa::g_plan.cancel();
}
