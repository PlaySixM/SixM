// SixM Arcade: the weapons an arena gives. Included by sixm_menu.cpp after starter_weapons_menu.inl (its game helpers). The
// game module says which weapons the arena has (export SixMArenaArms, adapters/larp/arena_arms.hpp); this plugin, the only
// one that can hand out a weapon, gives those the player does not own and takes exactly those back when the arena is over,
// also when the module or its export goes away. The player's own weapons are never removed: the game removes by carry class,
// so nothing is given into a class where they have one. Theirs stands in (ArenaArmsPlan), and the module is told which
// (SixMArenaStandIn); it draws it and sets its ammo.
namespace arenaarms {
bool onBody(const Ped &p, uint32_t h) { return starter::carried(p, h) || starter::inHand(p) == h; }
larp::ArenaArmsPlan g_plan;
std::map<uint64_t, Ped> g_peds;
uint64_t g_next = 0;

struct Body {
    Ped ped;
    bool owns(uint32_t h) const { return onBody(ped, h); }
    std::vector<uint32_t> carried() const { return weapons::carriedList(ped); }
    int cls(uint32_t h) const {
        static std::map<uint32_t, int> known;
        if (const auto it = known.find(h); it != known.end()) return it->second;
        const int c = carry::weaponClass(h);
        util::log("sixm: arena weapons: %08X is of carry class %d (3 long gun, 2 handgun, 1 melee)", h, c);
        return known[h] = c;
    }
};
larp::ArenaArmsV1 wanted() {
    using Read = bool(__cdecl *)(larp::ArenaArmsV1 *);
    const HMODULE module = GetModuleHandleW(L"sixm-larp-callback.asi");
    const auto read = module ? reinterpret_cast<Read>(GetProcAddress(module, "SixMArenaArms")) : nullptr;
    larp::ArenaArmsV1 r;
    if (!read || !read(&r)) r = {};
    return r;
}
void tell(uint32_t hash, uint32_t own) {
    using Tell = void(__cdecl *)(uint32_t, uint32_t);
    const HMODULE module = GetModuleHandleW(L"sixm-larp-callback.asi");
    if (const auto f = module ? reinterpret_cast<Tell>(GetProcAddress(module, "SixMArenaStandIn")) : nullptr) f(hash, own);
    static std::map<uint32_t, uint32_t> said;
    if (std::exchange(said[hash], own) != own && own) util::log("sixm: arena weapons: the player's own %08X stands in for %08X", own, hash);
}
void give(const larp::ArenaArmsPlan::Todo t, const Ped p) {
    if (!game::exists(p) || !(game::me() == p) || onBody(p, t.hash)) return g_plan.done(t, false);
    const bool theirs = starter::owns(p, t.hash);  // put by somewhere: it comes onto the body and stays theirs
    if (!starter::yes(WEAPON::IS_WEAPON_VALID(t.hash))) {
        util::log("sixm: arena weapons: %08X is not a weapon in this game", t.hash);
        return g_plan.done(t, false);
    }
    std::string why;
    vspawn::giveItemRaw(p, t.hash, starter::kGiveOne, starter::kGiveReason, starter::kLandKeep, &why);
    for (const uint64_t end = GetTickCount64() + 1500; GetTickCount64() < end && game::exists(p) && !onBody(p, t.hash);) WAIT(0);
    const bool ok = game::exists(p) && onBody(p, t.hash);
    if (ok) g_peds[t.ped] = p;
    util::log("sixm: arena weapons: %08X %s", t.hash, ok ? "given" : why.empty() ? "not taken by the game (no room on the body?)" : why.c_str());
    g_plan.done(t, ok && !theirs);
}
void take(const larp::ArenaArmsPlan::Todo t) {
    const auto it = g_peds.find(t.ped);
    const Ped p = it == g_peds.end() ? Ped{} : it->second;
    if (!game::exists(p) || !starter::carried(p, t.hash)) return g_plan.done(t, true);
    const int cls = carry::weaponClass(t.hash);
    const std::vector<uint32_t> before = weapons::carriedList(p);
    std::vector<std::pair<uint32_t, int>> body;
    for (const uint32_t w : before)  // others of the arena's may go too: they come back below when they are still wanted
        if (w == t.hash || !g_plan.gave(t.ped, w)) body.push_back({w, w == t.hash ? cls : carry::weaponClass(w)});
    if (larp::takeBackHitsOwn(t.hash, cls, body)) {
        util::log("sixm: arena weapons: %08X stays on the body: taking it (carry class %d) could take one of the player's own", t.hash, cls);
        return g_plan.done(t, true);
    }
    for (int k = 0; k < 4 && game::exists(p) && starter::carried(p, t.hash); ++k) {  // one at a time, whichever it finds first
        const size_t had = weapons::carriedList(p).size();
        vh::invoke<uint64_t>(starter::kRemoveOfClass, p, cls);
        for (const uint64_t end = GetTickCount64() + 1500; GetTickCount64() < end && game::exists(p) && weapons::carriedList(p).size() >= had;) WAIT(0);
    }
    const std::vector<uint32_t> after = weapons::carriedList(p);
    const larp::ArenaArmsV1 want = wanted();
    for (const uint32_t w : before) {
        const bool wants = want.active && std::find(want.weapons.begin(), want.weapons.begin() + std::min(want.count, larp::ArenaArmsV1::most), w) != want.weapons.begin() + std::min(want.count, larp::ArenaArmsV1::most);
        if (w == t.hash || (g_plan.gave(t.ped, w) && !wants) || std::find(after.begin(), after.end(), w) != after.end()) continue;
        std::string why;
        vspawn::giveItemRaw(p, w, starter::kGiveOne, starter::kGiveReason, starter::kLandKeep, &why);
        util::log("sixm: arena weapons: %08X went with it: %s", w, starter::waitFor(p, w, true, 1500) ? "given back" : "NOT given back");
    }
    util::log("sixm: arena weapons: %08X %s", t.hash, starter::carried(p, t.hash) ? "NOT taken back" : "taken back");
    g_plan.done(t, true);
}
} // namespace arenaarms

void arenaWeaponsTick(uint64_t now) {
    namespace aa = arenaarms;
    if (now < aa::g_next) return;
    aa::g_next = now + 150;
    const larp::ArenaArmsV1 want = aa::wanted();
    if (!want.active && aa::g_plan.idle()) {
        aa::g_peds.clear();
        return;
    }
    const Ped me = game::me();
    const bool here = game::exists(me) && !starter::yes(ENTITY::IS_ENTITY_DEAD(me));
    const auto todo = aa::g_plan.step(now, want, here ? starter::keyOf(me) : 0, aa::Body{me});
    if (want.active && here)
        for (uint32_t i = 0; i < std::min(want.count, larp::ArenaArmsV1::most); ++i) {
            const auto s = aa::g_plan.stands().find(want.weapons[i]);
            aa::tell(want.weapons[i], s == aa::g_plan.stands().end() ? 0 : s->second);
        }
    if (todo.kind == larp::ArenaArmsPlan::Todo::none) return;
    const bool posted = jobs::queued() < 24 && (todo.kind == larp::ArenaArmsPlan::Todo::give ? jobs::post("SixM arena weapon", [todo, me] { aa::give(todo, me); })
                                                                                             : jobs::post("SixM arena weapon", [todo] { aa::take(todo); }));
    if (!posted) aa::g_plan.cancel();
}
