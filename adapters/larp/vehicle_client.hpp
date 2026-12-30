#pragma once
#include "vehicle_presentation.hpp"
#include "vehicle_follow.hpp"
#include "vehicle_look_records.hpp"
#include "../contract/adapter.hpp"
#include "client/driver_motion.hpp"
#include <msix/runtime/sdk/json.hpp>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace sixm::larp {
class LiveVehicles {
    struct Local {
        DesiredCar target{};
        DriverMotionWindow motion;
        Id stamp{}, seatSample{}, offSeatSince{};
        int observedSeat{-2};
        float pitch{}, roll{}; Id tiltAt{};  // a lent car's: the one attitude mailbox goes round them
        bool awaitingExit{}, wantsEntry{};
    };
    // lookRev (0.2.43, vehicle.state look_rev): the server's look revision of the spawn (0: none yet); lookKnown: the
    // server said (a server without vehicleLookCapability never does).
    // locked (0.2.43 fix): the server has the car locked and this character has no key (vehicle.state locked and not
    // access): the game locks its copy's doors too.
    struct Seating { Id entity{}, spawn{}; std::array<Id,maxTrialSeats> riders{}; size_t count{}; Id lookRev{}; bool lookKnown{}, locked{}; };
    // A car the server seats the local player in, once the game showed the player in that seat (0.2.41): when the
    // game no longer does (the player got out, the car was wrecked or removed locally) "getout" goes to the server
    // even if no seat change was seen, and again every few seconds while the server still seats the player.
    struct SeatWatch { Id epoch{}, confirmed{}, nextExit{}, missingSince{}; };
    static constexpr Id exitAfterMs=1500, exitRetryMs=3000;
    // A seat the game shows the player in while the server seats them nowhere (0.2.41, players could not ride
    // together): the entry request was refused or lost, the server freed a driver whose samples stopped (pause map,
    // alt-tab), or the game sat the player in a seat the server gives someone else (an empty driver's seat while that
    // driver's replica was not seated yet). After claimAfterMs the client asks again: for that seat when it is free,
    // otherwise for the first free seat (the game then moves the player there), every claimRetryMs.
    struct Claim { Id since{}, next{}; };
    static constexpr Id claimAfterMs=1500, claimRetryMs=3000;
    std::map<Handle,Local> active;
    std::map<std::string,Seating> seats;
    std::map<std::string,SeatWatch> watched;
    std::map<std::string,Claim> claims;
    Id next{}, self{};
    RecordChannel<VehicleIntent> intents;
    RecordChannel<VehicleFeedback> feedback;
    RecordChannel<DriverAttitude> attitude;
    bool attitudeOpen{};
    bool armed{};
    // ---- car looks (0.2.43, vehicle_look_records.hpp) ------------------------------------------------------------------
    struct ServerLook { Id spawn{}, rev{}; vlook::Look look{}; };
    struct LookSent { Id spawn{}, at{}; vlook::Look look{}; };  // 0.2.43 fix 3: compared with vlook::sameCar
    std::map<std::string,ServerLook> serverLooks;  // vehicle_id -> the server's look of its current spawn
    std::map<std::string,LookSent> lookSent;       // vehicle_id -> the last report sent for it
    RecordChannel<VehicleLooks> lookOut;
    RecordChannel<VehicleLookReadback> lookIn;
    std::vector<std::pair<CarKey,Id>> lookPublished;  // what VehicleLook1 holds (car, rev)
    // 0.2.43 fix 3: the server's clock minus GetTickCount64 (ms), for the radio track's start (vlook::radioStartSlot), which
    // the game reads and sets in GetTickCount64 and the wire carries in server time. Unknown: no start goes either way.
    std::optional<std::int64_t> serverMinusTick;
    bool lookClock{};  // VehicleLook1 was written with the server's clock known
    Id lookEpoch{}, lookSerial{};
    unsigned lookInterval{};
    bool looksOpen{}, looksEnabled{};
public:
    /// The first look report for a car the server has none for is repeated this often while it still has none (a
    /// report can be refused as stale while the spawn is being linked); a driver's change at most this often.
    /// 0.2.43 fix 3 (audit 2): 2.5 s, over the server's 2 s change limit (VehicleLookBook::changeMs): two reports 2 s apart
    /// arrived less than 2 s apart after jitter and the second was refused, now that a car's condition changes often.
    static constexpr Id firstLookRetryMs=5000, lookChangeMs=2500;
    void start(DWORD pid) {
        if(!intents.openReceiver(pid) || !feedback.openReceiver(pid)) throw std::runtime_error("Owned vehicle mailboxes unavailable");
        armed=true;
        attitudeOpen=attitude.openReceiver(pid,500);  // smooth sync C; without it driven cars report no pitch or roll
        looksOpen=lookOut.openReceiver(pid) && lookIn.openReceiver(pid);  // 0.2.43; without them cars still show
    }
    /// 0.2.43: the server granted vehicleLookCapability (vehicle.look notices; vehicle-look reports may be sent).
    void enableLooks(bool on) { looksEnabled=on; }
    /// 0.2.43 fix 3: the server's clock (ms) is GetTickCount64 plus `offset` (the client's render clock), or unknown.
    void setServerClock(std::optional<std::int64_t> offset) { serverMinusTick=offset; }
    /// A look with its radio track's start moved by `delta` ms (local -> server: +offset, server -> local: -offset). With
    /// no clock the start and the track are left out: the track is only worth having with its start.
    static vlook::Look shiftRadioStart(vlook::Look look,std::optional<std::int64_t> delta) {
        const auto start=look.itemIn(vlook::radioStartSlot);
        if(!start) return look;
        if(!delta) {
            vlook::put(look,vlook::radioStartSlot,0);
            vlook::put(look,vlook::radioTrackSlot,0);
            return look;
        }
        std::uint32_t moved=start+std::uint32_t(std::int64_t(*delta));
        if(!moved) moved=1;  // 0 drops a slot: one millisecond off instead
        vlook::put(look,vlook::radioStartSlot,moved);
        return look;
    }
    void suspend() noexcept {
        active.clear(); VehicleIntent empty{}; intents.transfer(empty,true);
        if(looksOpen) { VehicleLooks none{}; lookOut.transfer(none,true); }
        lookPublished.clear();
    }
    void clear() noexcept { suspend(); seats.clear(); watched.clear(); claims.clear(); serverLooks.clear(); lookSent.clear(); }
    void notice(std::string_view wire, Id selfEntity) {
        if(!armed) return;
        self=selfEntity;
        if(wire.find("vehicle.")==wire.npos) return;
        namespace json=msix::rt::json;
        json::Value root; json::ParseError err;
        if(!json::parse(wire,root,err)) return;
        auto str=[](const json::Value* v){return v && v->is_string() ? v->string() : std::string{};};
        auto number=[&](const json::Value* v) -> Id {
            auto s=str(v); Id result{};
            auto [p,ec]=std::from_chars(s.data(),s.data()+s.size(),result);
            return ec==std::errc{} && p==s.data()+s.size() ? result : 0;
        };
        auto script=root.find("script"), data=root.find("data");
        if(str(root.find("t"))!="event" || !script || !script->is_bool() || script->boolean() || !data || !data->is_object()) return;
        const auto id=str(data->find("vehicle_id")), name=str(root.find("name"));
        if(id.empty() || id.size()>128 || id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")!=id.npos) return;
        if(name=="vehicle.removed") { seats.erase(id); watched.erase(id); claims.erase(id); serverLooks.erase(id); lookSent.erase(id); return; }
        if(name=="vehicle.look") {
            // 0.2.43: the server's look of this spawn; a newer revision replaces it. Untrusted text: parsed, not repaired.
            const Id spawn=number(data->find("generation")), rev=number(data->find("rev"));
            auto look=vlook::parse(str(data->find("look")));
            if(!looksEnabled || !spawn || !rev || !look) return;
            // 0.2.43 fix 3: the car's condition and radio track travel apart ("state", vlook::conditionSlot); a malformed
            // state is dropped, the paint still applies.
            if(const auto state=vlook::parse(str(data->find("state")))) *look=vlook::merge(*look,*state);
            auto it=serverLooks.find(id);
            if(it!=serverLooks.end() && it->second.spawn==spawn && it->second.rev>=rev) return;
            if(it==serverLooks.end() && serverLooks.size()>=512) return;
            serverLooks[id]={spawn,rev,*look};
            std::cout << "{\"event\":\"vehicle_look_received\",\"vehicle_id\":\"" << id << "\",\"generation\":" << spawn << ",\"rev\":" << rev
                      << ",\"slots\":" << look->count << ",\"preset\":" << (look->preset ? "true" : "false") << "}\n";
            return;
        }
        if(name!="vehicle.state") return;
        Seating record{number(data->find("entity")),number(data->find("generation"))};
        auto list=data->find("seat_entities");
        if(!record.entity || !record.spawn || !list || !list->is_array() || list->array().size()>maxTrialSeats) { seats.erase(id); return; }
        for(size_t i=0;i<list->array().size();++i) record.riders[i]=number(&list->array()[i]);
        record.count=list->array().size();
        // 0.2.43 fix: locked for this character only when the server says so and gives it no access. Review fix 11: an
        // older server (0.2.42) sends "locked" but no "access": unknown, so the copy is not locked here (its owner was
        // locked out of their own car); the server's getin still refuses whoever has no key.
        if(const auto *locked=data->find("locked"); locked && locked->is_bool() && locked->boolean()) {
            const auto *access=data->find("access");
            record.locked=access && access->is_bool() && !access->boolean();
        }
        if(const auto *rev=data->find("look_rev"); looksEnabled && rev && rev->is_string() && (rev->string()=="0" || number(rev))) {
            record.lookRev=number(rev);
            record.lookKnown=true;
        }
        if(auto look=serverLooks.find(id); look!=serverLooks.end() && look->second.spawn!=record.spawn) serverLooks.erase(look);  // a new spawn
        if(auto prior=seats.find(id); prior!=seats.end() &&
           (prior->second.spawn!=record.spawn || prior->second.entity!=record.entity || prior->second.riders!=record.riders)) {
            claims.erase(id);
            if(prior->second.spawn!=record.spawn || prior->second.entity!=record.entity ||
               std::find(record.riders.begin(),record.riders.end(),self)==record.riders.end()) watched.erase(id);
        }
        if(seats.contains(id) || seats.size()<512) seats[id]=record;
    }
    Handle create(Id session, Id world, const Adapter::VehicleIdentity &id, NativePose pose) {
        if(!armed || !world || !session || !id.spawn || !id.entity || !id.modelKey || !pose.valid() || active.size()>=maxTrialCars) return {};
        Handle h{world,++next};
        Local local;
        local.target.key={session,id.entity,world,id.spawn,h.slot}; local.target.model=id.modelKey; local.target.pose=pose;
        active.emplace(h,local);
        return h;
    }
    void retire(Handle h) {active.erase(h);}
    void move(Handle h, NativePose p, bool correct) {
        if(auto it=active.find(h); it!=active.end() && p.valid()) {
            it->second.target.pose=p;
            // A correction or a pose without motion: held where it is (no lead on the game side).
            it->second.target.vx=it->second.target.vy=it->second.target.vz=it->second.target.yawRate=0;
            it->second.target.poseUs=0;
            if(correct) {++it->second.target.correction; it->second.motion.clear();}
        }
    }
    /// 0.2.41.1: a presented pose with its motion (native units) and the presentation time it is for.
    /// `pitch`, `roll` (smooth sync C, degrees as the server frame has them: nose up, right side down): the attitude the
    /// game sets on an airborne car (vehicle_follow.hpp air mode), flagged carAttitude.
    void move(Handle h, NativePose p, Vec3f velocity, float yawRate, uint64_t poseUs, float pitch = 0.f, float roll = 0.f,
              bool flying = false, bool boosting = false, std::optional<std::uint8_t> hover = {}) {
        if(auto it=active.find(h); it!=active.end() && p.valid()) {
            auto &t=it->second.target;
            const bool moving=std::isfinite(velocity.x) && std::isfinite(velocity.y) && std::isfinite(velocity.z) &&
                std::isfinite(yawRate) && std::hypot(velocity.x,velocity.y,velocity.z)<1000.f && std::abs(yawRate)<20.f;
            t.pose=p;
            t.vx=moving ? velocity.x : 0.f; t.vy=moving ? velocity.y : 0.f; t.vz=moving ? velocity.z : 0.f;
            t.yawRate=moving ? yawRate : 0.f;
            t.poseUs=poseUs;
            const bool tilted=std::isfinite(pitch) && std::isfinite(roll) && std::abs(pitch)<=180.f && std::abs(roll)<=180.f;
            t.pitch=tilted ? pitch : 0.f;
            t.roll=tilted ? roll : 0.f;
            t.flags=tilted ? (t.flags|carAttitude) : (t.flags&~carAttitude);
            t.flags=flying && !t.controlling ? (t.flags|carFlying) : (t.flags&~carFlying);
            t.flags=boosting && (t.flags & carFlying) ? (t.flags|carBoosting) : (t.flags&~carBoosting);
            t.flags&=~(carHover|carHoverState);
            if(hover && (t.flags & carFlying)) t.flags|=carHover|(std::uint32_t(*hover)<<carHoverStateShift);
        }
    }
    std::string occupancy(Id epoch,unsigned interval) {
        VehicleFeedback view{};
        const auto now=GetTickCount64();
        if(!armed || !self || !feedback.transfer(view,false) || !view.available || !interval || view.epoch!=epoch ||
           view.interval!=interval || !view.stamp || view.stamp>now || now-view.stamp>250 || view.count>view.cars.size()) return {};
        // Process exits before entries so rapid changes cannot claim two seats.
        for(bool exiting:{true,false}) for(unsigned i=0;i<view.count;++i) {
            const auto &a=view.cars[i];
            if((a.seat==-2)!=exiting || a.seat < -2 || a.seat>=int(maxTrialSeats)-1 || !a.model) continue;
            auto it=active.find(Handle{a.key.world,a.key.incarnation});
            if(it==active.end() || it->second.target.key!=a.key || it->second.seatSample>=view.stamp) continue;
            auto &l=it->second;
            for(const auto &[id,s]:seats) if(s.entity==a.key.entity && s.spawn==a.key.spawn) {
                const int old=l.observedSeat;
                l.seatSample=view.stamp;
                const bool seated=std::find(s.riders.begin(),s.riders.end(),self)!=s.riders.end();
                // A transient failed native seat read must not hand control to a second driver.
                // Stop driver samples immediately, but confirm the exit with fresh feedback.
                if(seated && exiting && old>=-1 && !l.awaitingExit) {
                    if(!l.offSeatSince) l.offSeatSince=view.stamp;
                    if(view.stamp-l.offSeatSince<150) break;
                }
                l.offSeatSince=0;
                l.observedSeat=a.seat;
                if(!seated) l.awaitingExit=false;
                if(old!=a.seat) l.wantsEntry=!exiting;
                if(l.awaitingExit) break;
                const auto suffix=" "+id+" "+std::to_string(s.spawn);
                // The game can slide a passenger into an empty driver animation while
                // the real driver streams. Never surrender the acknowledged passenger
                // seat or request control of the occupied driver's seat for this.
                if(seated && a.seat==-1 && s.riders[0] && s.riders[0]!=self) {
                    l.wantsEntry=false;
                    break;
                }
                if(old!=a.seat && seated && (exiting || s.riders[size_t(a.seat+1)]!=self)) {
                    l.awaitingExit=true;
                    return "getout"+suffix;
                }
                if(!l.wantsEntry) break;
                if(s.riders[size_t(a.seat+1)]==self) {l.wantsEntry=false;break;}
                // The server permits one seat per character. A changed native seat can
                // precede the authoritative exit notice for this or a different car.
                if(s.riders[size_t(a.seat+1)] || std::any_of(seats.begin(),seats.end(),[&](const auto &pair){
                    const auto &riders=pair.second.riders;
                    return std::find(riders.begin(),riders.end(),self)!=riders.end();
                })) break;
                l.wantsEntry=false;
                return "getin "+std::to_string(a.seat+1)+suffix;
            }
        }
        if(auto out=seatWatch(view,epoch); !out.empty()) return out;
        return seatClaim(view);
    }
    std::string seatClaim(const VehicleFeedback &view) {
        const bool seatedSomewhere=std::any_of(seats.begin(),seats.end(),[&](const auto &pair){
            const auto &riders=pair.second.riders;
            return std::find(riders.begin(),riders.end(),self)!=riders.end();
        });
        std::set<std::string> shown;
        std::string out;
        for(unsigned i=0;i<view.count;++i) {
            const auto &a=view.cars[i];
            if(a.seat< -1 || a.seat>=int(maxTrialSeats)-1) continue;
            auto lease=active.find(Handle{a.key.world,a.key.incarnation});
            if(lease==active.end() || lease->second.target.key!=a.key || lease->second.awaitingExit) continue;
            for(const auto &[id,s]:seats) {
                if(s.entity!=a.key.entity || s.spawn!=a.key.spawn) continue;
                if(seatedSomewhere || !s.count) break;  // a seat change in progress: occupancy() above releases the old seat first
                shown.insert(id);
                auto &c=claims[id];
                if(!c.since) c.since=view.stamp;
                if(!out.empty() || view.stamp<c.since+claimAfterMs || view.stamp<c.next) break;
                size_t want=size_t(a.seat+1);
                if(want>=s.count) want=0;
                else if(s.riders[want]) want=0;
                if(!want && (a.seat!=-1 || s.riders[0])) {
                    for(size_t j=1;j<s.count;++j) if(!s.riders[j]) { want=j; break; }
                    if(!want) break;  // full: the game removes the player (vehicle_host.inl)
                }
                c.next=view.stamp+claimRetryMs;
                out="getin "+std::to_string(want)+" "+id+" "+std::to_string(s.spawn);
                break;
            }
        }
        for(auto it=claims.begin();it!=claims.end();) it=shown.contains(it->first) ? std::next(it) : claims.erase(it);
        return out;
    }
    // The level check behind the seat changes above: every car the server seats the local player in.
    std::string seatWatch(const VehicleFeedback &view,Id epoch) {
        for(auto it=watched.begin();it!=watched.end();)
            it=seats.contains(it->first) ? std::next(it) : watched.erase(it);
        for(const auto &[id,s]:seats) {
            const auto rider=std::find(s.riders.begin(),s.riders.end(),self);
            if(rider==s.riders.end()) { watched.erase(id); continue; }
            const int seat=int(rider-s.riders.begin())-1;
            bool here=false;
            for(unsigned i=0;i<view.count && !here;++i) {
                const auto &a=view.cars[i];
                auto lease=active.find(Handle{a.key.world,a.key.incarnation});
                const bool shuffle=seat>=0 && a.seat==-1 && s.riders[0] && s.riders[0]!=self;
                here=a.key.entity==s.entity && a.key.spawn==s.spawn && (a.seat==seat || shuffle) &&
                     lease!=active.end() && lease->second.target.key==a.key;
                if(here) lease->second.awaitingExit=false;  // the server and the game agree on the seat: no exit pending
            }
            auto &w=watched[id];
            if(w.epoch!=epoch) w={epoch};  // a new game world: seated again before this applies
            if(here) { w={epoch,view.stamp}; continue; }
            if(!w.confirmed) continue;
            // Silence during a pause is not evidence of an exit. Start timing at the first missing sample.
            if(!w.missingSince) w.missingSince=view.stamp;
            if(view.stamp<w.missingSince+exitAfterMs || view.stamp<w.nextExit) continue;
            w.nextExit=view.stamp+exitRetryMs;
            for(auto &[h,l]:active) if(l.target.key.entity==s.entity && l.target.key.spawn==s.spawn) l.awaitingExit=true;
            return "getout "+id+" "+std::to_string(s.spawn);
        }
        return {};
    }
    void control(Handle h, bool want) {
        if(auto it=active.find(h); it!=active.end()) {
            it->second.target.controlling=want;
            it->second.target.flags &= ~(carFlightMask | carFlying | carBoosting | carHover | carHoverState | carHoverGrant);
            it->second.motion.clear(); it->second.stamp=0;
        }
    }
    void flight(Id entity, Handle h, std::uint8_t speed) {
        if (auto it = active.find(h); it != active.end()) {
            auto &t = it->second.target;
            if (t.key.entity == entity && t.controlling && speed >= 15 && speed <= 75)
                t.flags = (t.flags & ~carFlightMask) | (std::uint32_t(speed) << 8);
        }
    }
    void hover(Id entity, Handle h, std::uint8_t flags) {
        if (auto it = active.find(h); it != active.end()) {
            auto &t = it->second.target;
            if (t.key.entity == entity && t.controlling)
                t.flags = (t.flags & ~carHoverGrant) | ((std::uint32_t(flags) << carHoverGrantShift) & carHoverGrant);
        }
    }
    void publish(Id epoch,unsigned interval) {
        if(!armed) return;
        VehicleIntent out{epoch,GetTickCount64(),self,interval};
        for(auto &[h,c]:active) {
            auto &entry=out.cars[out.count++];
            entry=c.target;
            entry.riders = {};
            for(const auto &[id,s]:seats)
                if(s.entity==entry.key.entity && s.spawn==entry.key.spawn) {
                    entry.riders=s.riders;
                    entry.flags=s.locked ? (entry.flags|carLocked) : (entry.flags&~carLocked);
                    break;
                }
            // Reuse the exact seat snapshot sent to the game for local blips.
            c.target.riders = entry.riders;
        }
        intents.transfer(out,true);
    }
    // A passenger's own stand-in can lag the car by several snapshots. Match
    // both the service entity and its spawn before following the vehicle.
    std::optional<NativePose> riderBlip(Id entity, NativePose local) const {
        if (!armed || !entity) return {};
        for (const auto &[h,c] : active) {
            const auto &riders = c.target.riders;
            if (std::find(riders.begin(), riders.end(), entity) == riders.end()) continue;
            const auto pos = c.target.controlling ? local : c.target.pose;
            if (pos.valid()) return pos;
        }
        return {};
    }
    /// 0.2.43: the server's looks of the cars the game has, into VehicleLook1, written only when one changed.
    void publishLooks(Id epoch,unsigned interval) {
        if(!armed || !looksOpen) return;
        std::vector<std::pair<CarKey,Id>> now;
        VehicleLooks out{epoch,0,interval};
        if(looksEnabled)
            for(const auto &[h,c]:active) {
                const auto &key=c.target.key;
                for(const auto &[id,s]:seats) {
                    if(s.entity!=key.entity || s.spawn!=key.spawn) continue;
                    if(auto look=serverLooks.find(id); look!=serverLooks.end() && look->second.spawn==key.spawn && out.count<out.cars.size()) {
                        const auto shift=serverMinusTick ? std::optional<std::int64_t>(-*serverMinusTick) : std::nullopt;
                        out.cars[out.count++]={key,look->second.rev,shiftRadioStart(look->second.look,shift)};
                        now.emplace_back(key,look->second.rev);
                    }
                    break;
                }
            }
        // Audit 2: also when the server's clock becomes known (or is lost): the radio track's start goes with it.
        if(now==lookPublished && epoch==lookEpoch && interval==lookInterval && serverMinusTick.has_value()==lookClock) return;
        out.serial=++lookSerial;
        if(!lookOut.transfer(out,true)) return;  // the game holds the lock: next pass
        lookPublished=std::move(now); lookEpoch=epoch; lookInterval=interval; lookClock=serverMinusTick.has_value();
    }
    /// 0.2.43: a "vehicle-look" command from what the game read on its copies (VehicleLookReport1), or "". A car the
    /// server has no look for yet: the game's read, once (again every firstLookRetryMs while the server still has none).
    /// A car with a look: only while the local player drives it, only once the game has put the server's look on and
    /// seen it hold, and only when the read differs from it (a Mod Shop or Kerosene paint change), at most every
    /// lookChangeMs. A game still showing its own pick is never reported over the server's look.
    std::string lookReport(Id epoch,unsigned interval,Id now) {
        if(!armed || !looksOpen || !looksEnabled) return {};
        VehicleLookReadback view{};
        if(!lookIn.transfer(view,false) || view.epoch!=epoch || view.interval!=interval || !interval || view.count>view.cars.size()) return {};
        for(unsigned i=0;i<view.count;++i) {
            const auto &r=view.cars[i];
            if(r.look.empty() || r.look.count>vlook::maxSlots) continue;
            auto lease=active.find(Handle{r.key.world,r.key.incarnation});
            if(lease==active.end() || lease->second.target.key!=r.key) continue;
            for(const auto &[id,s]:seats) {
                if(s.entity!=r.key.entity || s.spawn!=r.key.spawn) continue;
                if(!s.lookKnown) break;
                const auto read=shiftRadioStart(r.look,serverMinusTick);  // the radio track's start in server time
                const auto text=vlook::format(read);
                auto &sent=lookSent[id];
                if(sent.spawn!=s.spawn) sent={s.spawn};
                if(!s.lookRev) {
                    if(sent.at && vlook::sameCar(sent.look,read) && now-sent.at<firstLookRetryMs) break;
                } else {
                    const auto look=serverLooks.find(id);
                    if(!r.driving || look==serverLooks.end() || look->second.spawn!=s.spawn || look->second.rev!=s.lookRev ||
                       r.appliedRev!=look->second.rev || vlook::sameCar(read,look->second.look)) break;
                    if(sent.at && now-sent.at<lookChangeMs) break;  // differs from the server's: again until it takes it
                }
                sent.look=read; sent.at=now ? now : 1;
                return "vehicle-look "+std::to_string(s.entity)+" "+std::to_string(s.spawn)+" "+text;
            }
        }
        return {};
    }
    std::optional<VehicleSample> readDriver(Handle h, Id epoch,unsigned interval, const PlacementConfig &frame) {
        auto it=active.find(h);
        if(it==active.end() || !it->second.target.controlling) return {};
        VehicleFeedback view{};
        if(!feedback.transfer(view,false)) return {};
        auto &car=it->second;
        const bool lent=std::all_of(car.target.riders.begin(),car.target.riders.end(),[](Id r){return !r;});
        const auto* actual=view.driver(car.target.key,epoch,interval,GetTickCount64(),lent);
        if(!actual || view.stamp<=car.stamp) return {};
        const auto &p=actual->pose;
        VehicleSample sample{};
        sample.pose=frame.server(p.x,p.y,p.z,-p.radians*180./std::numbers::pi);
        Id measuredAt = 0;
        // Smooth sync C: the pitch and roll the game reads on this car (DriverAttitude), so viewers can show a bank, a dive
        // or a loop. Without that mailbox (an older game module) they stay 0, as before.
        if(attitudeOpen) {
            DriverAttitude a{};
            if(attitude.transfer(a,false) && a.key==car.target.key && a.epoch==epoch && a.interval==interval &&
               a.stamp+250>=view.stamp && a.stamp<=view.stamp+250) {
                sample.flying = actual->model == car.target.model && (car.target.flags & carFlightMask) &&
                                (a.valid & DriverAttitude::pilotFlying);
                sample.boosting = sample.flying && (a.valid & DriverAttitude::pilotBoosting);
                if (sample.flying) sample.throttle = std::uint8_t(a.valid >> 8);
                if (sample.flying && (a.valid & DriverAttitude::hoverValid) && (car.target.flags & carHoverGrant)) {
                    sample.hover = std::uint8_t(a.valid >> DriverAttitude::hoverShift);
                    sample.hasHover = true;
                }
                measuredAt = a.stamp;
                if ((a.valid & DriverAttitude::rotationValid) && std::isfinite(a.pitch) && std::isfinite(a.roll) &&
                    std::abs(a.pitch)<=180.f && std::abs(a.roll)<=180.f) {
                    sample.motion.pitch=a.pitch;
                    sample.motion.roll=a.roll;
                    car.pitch=a.pitch; car.roll=a.roll; car.tiltAt=view.stamp;
                }
            }
        }
        if(lent && car.tiltAt && view.stamp-car.tiltAt<1000) { sample.motion.pitch=car.pitch; sample.motion.roll=car.roll; }
        car.motion.add(sample, view.stamp, measuredAt);
        car.stamp=view.stamp;
        return valid(sample) ? std::optional(sample) : std::nullopt;
    }
};
} // namespace sixm::larp
