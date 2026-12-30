#pragma once
#include "native_pose.hpp"
#include "ped_follow.hpp"
#include "remote_interest.hpp"
#include "session_capture.hpp"
#include "world_settings.hpp"
#include "../../shared/player_tag.hpp"
#include "../../shared/types.hpp"
#include <algorithm>
#include <charconv>
#include <fstream>
#include <numbers>
namespace sixm::larp {
inline bool hostEventSignalled(const wchar_t* prefix, DWORD pid) {
    const auto name = prefix + std::to_wstring(pid);
    HANDLE permit = OpenEventW(SYNCHRONIZE, FALSE, name.c_str());
    if (!permit) return false;
    const bool enabled = WaitForSingleObject(permit, 0) == WAIT_OBJECT_0;
    CloseHandle(permit);
    return enabled;
}
inline bool presentationPermitted(DWORD pid) {
    return hostEventSignalled(L"Local\\SixM.Larp.PresentationPermit.",pid);
}
inline bool pairCaptureEnabled(DWORD pid) {
    return hostEventSignalled(L"Local\\SixM.Larp.PairCapture.",pid);
}
// Plan finite native tasks from already-interpolated network targets. Only the title advances the body.
// Up to 0.2.42 (the 20 Hz remotes pass); since smooth sync (0.2.43) the game follows remotes with PedFollow every frame.
struct TravelPlan {
    NativePose previous{}, destination{}, launchBody{};
    uint64_t sampled{}, dispatched{};
    float blend{}, lastBlend{}, lastVx{}, lastVy{};
    int lastCommand{-1};
    unsigned corrections{};
    NativePose settleTarget{}, settleBody{};
    uint64_t settleSince{};
    bool parked{}, startingTravel{};
    // The native travel task (TASK_GO_STRAIGHT_TO_COORD_RELATIVE_TO_ENTITY, ViceHook remote_ops.cpp driveOwnedPed) aims
    // at an offset from the LOCAL player, held in the local player's own frame. When the viewer walks, drives or turns,
    // the remote's target moves and swings with the viewer until the next dispatch (up to 1.15 s later): the remote
    // ran off sideways, got dragged along with the viewer's car and was then pulled back (0.2.41).
    // The viewer's pose at the last travel dispatch is kept; once the target it implies now has moved more than
    // anchorSlackM from the intended one, travel is dispatched again (at most every anchorRefreshMs).
    static constexpr float anchorSlackM = .30f;
    static constexpr uint64_t anchorRefreshMs = 100;
    NativePose anchor{}, pendingAnchor{};
    bool anchored{}, pendingAnchored{};
    unsigned anchorRefreshes{};
    /// An upper bound of how far the task's world target moved since dispatch: the viewer's own move plus the swing of
    /// the offset (goal - viewer) by the viewer's turn. Sign-free, so it needs no assumption about the title's axes.
    static float anchorDrift(NativePose at, NativePose now, NativePose goal) { return pedAnchorDrift(at, now, goal); }
    int update(NativePose actual,NativePose next,uint64_t now,const NativePose* viewer=nullptr) {
        pendingAnchored = viewer && viewer->valid();
        if (pendingAnchored) pendingAnchor = *viewer;
        const auto dt=now-sampled;
        const float dx=next.x-previous.x,dy=next.y-previous.y;
        const float error=std::hypot(next.x-actual.x,next.y-actual.y);
        const bool timed=sampled && dt && dt<=600;
        const float vx=timed ? dx*1000.f/float(dt) : 0.f, vy=timed ? dy*1000.f/float(dt) : 0.f;
        const float speed=std::hypot(vx,vy);
        previous=next; sampled=now;
        const bool braking = timed && speed < .18f && std::hypot(lastVx,lastVy) > .20f;
        // A finite walk task can stop at its own arrival radius. After repeated real
        // samples without progress, release the task so heading and idle can take over.
        if (!timed || speed>=.18f || error>.55f || std::abs(next.z-actual.z)>.15f ||
            std::hypot(next.x-settleTarget.x,next.y-settleTarget.y)>.04f ||
            std::hypot(actual.x-settleBody.x,actual.y-settleBody.y)>.04f) {
            settleSince=0;
            parked=false;
        }
        if (!parked && timed && speed<.18f && error>.20f && error<=.55f && std::abs(next.z-actual.z)<=.15f && lastCommand==3) {
            if (!settleSince) {settleSince=now; settleTarget=next; settleBody=actual;}
            else if (now-settleSince>=1600) parked=true;
        }
        const bool recover=!parked && error>(lastCommand==3 ? .20f : .45f) && speed<.18f;
        const bool moving=speed>.20f || recover;
        // Project lag onto the travel direction. A sideways or already-leading body needs no speed boost.
        const float lag = speed > .2f ? ((next.x-actual.x)*vx + (next.y-actual.y)*vy)/speed : 0.f;
        const float base = moving ? (speed<2.f ? 1.f : speed<3.25f ? 1.5f : 2.f) : 0.f;
        const float desired = std::min(2.f, base + std::clamp((lag-1.f)*.12f,0.f,.5f));
        const float step=2.f*float((std::min)(dt,uint64_t(250)))*.001f;
        blend+=std::clamp(desired-blend,-step,step);
        const float angle=std::abs(std::remainder(next.radians-actual.radians,2.f*std::numbers::pi_v<float>));
        const int command=moving ? 3 : angle>(lastCommand==2 ? .035f : .12f) ? 2 : 1;
        NativePose goal=next;
        if(timed && moving && speed<=8.f){
            // Shorten the lead as the source slows. Never aim beyond a stationary endpoint.
            const float lead=std::clamp(speed*.15f,.12f,.55f);
            goal.x+=vx*lead; goal.y+=vy*lead;
        }
        const float advance=std::hypot(goal.x-destination.x,goal.y-destination.y);
        const auto age=now-dispatched;
        if(command==1 && lastCommand==1) return 0;
        const bool reversed = timed && speed > .2f && vx*lastVx + vy*lastVy < -.15f;
        // A short first walk target can already be behind the source before the
        // body takes its first step. Refresh it once the source has passed it.
        const bool passedStart = startingTravel && command==3 && age>=100 && advance>=.30f &&
            std::hypot(actual.x-launchBody.x,actual.y-launchBody.y)<.12f &&
            (next.x-destination.x)*vx+(next.y-destination.y)*vy>speed*.15f;
        // The viewer moved or turned under an active travel task: its target is no longer the network pose.
        const bool viewerMoved = command==3 && lastCommand==3 && anchored && pendingAnchored && age>=anchorRefreshMs &&
            anchorDrift(anchor,pendingAnchor,destination)>anchorSlackM;
        if(viewerMoved) ++anchorRefreshes;
        if(!viewerMoved && !passedStart && !braking && !reversed && command==lastCommand && age<1150 && (command!=3 || age<450 ||
           (advance<1.f && std::abs(blend-lastBlend)<.4f))) return 0;
        destination=goal;
        if(command==3 && lastCommand!=3) launchBody=actual;
        lastVx=vx; lastVy=vy;
        if(recover && command==3) ++corrections;
        return command;
    }
    void accepted(int command,uint64_t now) {
        if(command){startingTravel=command==3 && lastCommand!=3;dispatched=now;lastCommand=command;lastBlend=blend;
            anchored=command==3 && pendingAnchored; if(anchored) anchor=pendingAnchor;}
    }
};
struct PlacementConfig {
    uint64_t frame{}, generation{}, model{};
    double sx{}, sy{}, sz{}, nx{}, ny{}, nz{}, scale{}, yaw{};
    static PlacementConfig load(const std::string& path) {
        PlacementConfig c;
        std::ifstream in(path);
        std::string tag, model, extra;
        if (!(in >> tag >> c.frame >> c.generation >> model >> c.sx >> c.sy >> c.sz >>
              c.nx >> c.ny >> c.nz >> c.scale >> c.yaw) || tag!="SixM-C007-1" ||
            (in >> extra) || model.size()!=16 || !c.frame)
            throw std::runtime_error("invalid C007 calibration or model configuration");
        auto key=std::from_chars(model.data(),model.data()+model.size(),c.model,16);
        if (key.ec!=std::errc{} || key.ptr!=model.data()+model.size() || !c.model ||
            !std::isfinite(c.scale) || c.scale<=0 || !std::isfinite(c.yaw) || std::abs(c.yaw)>360)
            throw std::runtime_error("invalid C007 model key, scale or yaw");
        for (auto v : {c.sx,c.sy,c.sz,c.nx,c.ny,c.nz})
            if (!std::isfinite(v) || std::abs(v)>1e7) throw std::runtime_error("invalid calibration anchor");
        return c;
    }
    Pose server(double x, double y, double z, double clockwiseDegrees) const {
        const double a=yaw*std::numbers::pi/180, dx=x-nx, dy=y-ny;
        return {float(sx+scale*(std::cos(a)*dx+std::sin(a)*dy)),float(sy+scale*(-std::sin(a)*dx+std::cos(a)*dy)),
            float(std::remainder(clockwiseDegrees+yaw,360.)),float(sz+scale*(z-nz))};
    }
    NativePose native(Pose p) const {
        const double a=yaw*std::numbers::pi/180, x=(p.x-sx)/scale, y=(p.y-sy)/scale;
        return {float(nx+std::cos(a)*x-std::sin(a)*y),float(ny+std::sin(a)*x+std::cos(a)*y),
            float(nz+(p.z-sz)/scale),float(-std::remainder(p.heading-yaw,360.)*std::numbers::pi/180)};
    }
    /// A server-frame velocity (m/s) and yaw rate (degrees per second, clockwise) in native units per second and native
    /// radians per second: the linear part of native().
    void nativeMotion(float vx,float vy,float vz,float yawRateDeg,float &x,float &y,float &z,float &yawRate) const {
        const double a=yaw*std::numbers::pi/180;
        x=float((std::cos(a)*vx-std::sin(a)*vy)/scale);
        y=float((std::sin(a)*vx+std::cos(a)*vy)/scale);
        z=float(vz/scale);
        yawRate=float(-yawRateDeg*std::numbers::pi/180);
    }
};
struct LocalJump {
    static constexpr auto channelName=L"LocalJump";
    uint64_t epoch{}, stamp{};
    uint32_t interval{};
};
struct JumpCue {
    Id tick{}, receipt{};
};
struct RemotePlacement {
    static constexpr auto channelName=L"RemotePlacementV7";
    static constexpr Id awaitingModel=~Id(0);
    RemoteInterest interest{};
    uint64_t model{};
    std::array<NativePose,32> poses{};
    std::array<std::array<char,maxTagBytes+1>,32> names{};
    std::array<Id,32> players{};
    std::array<JumpCue,32> jumps{};
    std::array<Id,32> models{};
    unsigned tagRange{50}, showIds{};
    WorldSettings environment{};
    // Append only complete rows. A missing binding or out-of-range conversion must
    // not invalidate every other player's placement in either mailbox version.
    bool appendPose(RemoteInterest& batch, RemoteIdentity id, NativePose pose) noexcept {
        if (batch.count >= batch.visible.size() || !pose.valid()) return false;
        poses[batch.count] = pose;
        batch.visible[batch.count++] = id;
        return true;
    }
    bool validFor(uint64_t epoch,uint32_t interval,uint64_t now) const {
        if (!model || !interest.validFor(epoch,interval,now)) return false;
        for (unsigned i=0;i<interest.count;++i) if (!poses[i].valid()) return false;
        return true;
    }
};
static_assert(std::is_trivially_copyable_v<RemotePlacement>);
// Smooth sync (0.2.43, DESIGN-SMOOTH-SYNC A): V7 plus each remote's velocity and the time the client presented its
// pose, written on every presentation pass (at most every 4 ms), so the game moves remote players on every frame
// (ped_follow.hpp). A client and game module of different releases see no remote players (another channel name, and
// `layout` must match), never a misread record. The client still writes V7 with its 20 Hz input tick, for a game
// module of 0.2.42 or older.
struct RemotePlacementV8 : RemotePlacement {
    static constexpr auto channelName=L"RemotePlacementV8";
    static constexpr float maxSpeed=1000.f;  ///< native units per second; a faster velocity is not a player's
    uint32_t layout{sizeof(RemotePlacementV8)}, reserved{};
    std::array<Vec3f,32> velocities{};  ///< poses[i]'s velocity, native units per second (PlacementConfig::nativeMotion)
    std::array<uint64_t,32> poseUs{};   ///< when the client presented poses[i] (QPC microseconds); 0: not known
    bool validFor(uint64_t epoch,uint32_t interval,uint64_t now) const {
        if (layout!=sizeof(RemotePlacementV8) || !RemotePlacement::validFor(epoch,interval,now)) return false;
        for (unsigned i=0;i<interest.count;++i) {
            const auto& v=velocities[i];
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z) || std::hypot(v.x,v.y,v.z)>maxSpeed)
                return false;
        }
        return true;
    }
};
static_assert(std::is_trivially_copyable_v<RemotePlacementV8>);
static_assert(sizeof(RemotePlacementV8) == sizeof(RemotePlacement) + 8 + 32 * sizeof(Vec3f) + 32 * sizeof(uint64_t),
              "RemotePlacementV8 adds exactly its own fields (no padding a mismatched compiler could lay out differently)");
}
