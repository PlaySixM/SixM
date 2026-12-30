#pragma once
// C013: the client side of networked vehicles. Vehicle entities arrive as Enter / Pose /
// LeaveScope / Destroy records with the vehicle extensions (protocol/codec.hpp). A vehicle
// this client does not control is presented between bracketing samples on a cubic Hermite
// curve through their velocities, and extrapolated with its velocity for at most
// `maxExtrapolationS` when samples run late. A vehicle this client controls (it holds the
// control grant) is driven by the local game: the adapter reports its transform, which is
// sent to the server as a vehicle intent; a refused sample comes back as a teleport pose and
// the adapter puts the local vehicle back.
#include "adapters/contract/adapter.hpp"
#include "protocol/codec.hpp"
#include "client/vehicle_selection.hpp"
#include <deque>
#include <map>
#include <optional>
#include <set>

namespace sixm {

class VehicleReplicas {
  public:
    struct Sample {
        Id tick{};
        VehicleSample value{};
    };
    struct Replica {
        Id generation{}, modelKey{}, spawn{};
        Id control{};  ///< this client's control grant (0: someone else drives or nobody)
        std::uint8_t flightSpeed{}, hoverGrant{};
        Handle handle{};
        Id world{};    ///< adapter world the handle belongs to
        bool controlling{};  ///< the adapter was told it drives this vehicle
        bool modelReported{};
        std::optional<Adapter::VehicleCondition> reported;
        Id reportedAt{};
        std::deque<Sample> samples;
        VehicleSample shown{};
        Pose predictionError{};
        bool predicted{}, reconcile{};
        // Driving (0.2.41): the last sample sent and when (client ms), the server ticks of the current run of
        // corrections (refused samples), and until when samples carry the relocation flag.
        std::optional<VehicleSample> sent;
        Id sentAt{}, correctionFrom{}, correctionLast{}, relocateUntil{};
    };
    static constexpr std::size_t maxVehicles = 512;
    /// 0.2.43: at most this many are given to the adapter, the nearest to the player first (client/vehicle_selection.hpp);
    /// the larp game holds 32 (vehicle_presentation.hpp maxTrialCars). Chosen again every selectMs.
    static constexpr std::size_t maxShown = 32;
    static constexpr Id selectMs = 250;
    static constexpr float maxExtrapolationS = 0.5f;
    /// A driven car that moved further between two samples than twice its speed explains, plus this, was moved by
    /// the game at once (a teleport, a respawn, a flip): the samples say so (relocation) for `relocateMs`.
    static constexpr float relocateSlackM = 20.f;
    static constexpr Id relocateMs = 1000;
    /// Corrections for this long (the server refused every sample) make the client resync: its samples ask the
    /// server to take the car where the local game has it (since 0.2.41.6 the server takes every jump as a relocation
    /// anyway, flagged or not; the flag still says it was the game's own teleport).
    static constexpr float resyncAfterS = 2.f;

    VehicleReplicas(Adapter &adapter, Id session, unsigned hz) : adapter_(adapter), session_(session), hz_(hz) {}
    VehicleReplicas(const VehicleReplicas &) = delete;
    VehicleReplicas &operator=(const VehicleReplicas &) = delete;
    ~VehicleReplicas();

    /// Whether a record is for this set: a vehicle Enter / Pose, or the removal of a vehicle entity.
    bool handles(const Message &m) const { return m.hasVehicle || entities_.contains(m.entity); }
    void apply(const Message &m);
    /// Presents every vehicle this client does not control at `tick` (server ticks); `nowMs` is
    /// the client clock (the presented tick is slewed, see render()).
    void render(double tick, Id nowMs);
    /// A vehicle intent for the vehicle this client controls, or nullopt (none, or the adapter
    /// cannot read it). `stamp`: the client's clock since start. The intent carries the relocation flag
    /// (Message::teleport) after a jump of the local car or a run of corrections (see relocateSlackM).
    std::optional<Message> driverSample(const Message &welcome, Id sequence, Id stamp, Id after = 0);  // the first controlled car past `after`: with super strength there can be several
    const std::map<Id, Replica> &visible() const { return entities_; }
    /// A command reporting the driven vehicle's runtime readback ("vehicle-model ..." once per
    /// control, then "vehicle-damage ..." when the damage changes, at most once a second), or "".
    std::string conditionReport(Id now);
    /// The vehicle entity this client controls (0: none).
    Id controlled() const;
    double renderedAt() const { return rendered_; }
    /// 0.2.43: where the local player is (server frame), for the nearest-first choice.
    void setViewer(Pose p) { viewer_ = p; }
    /// The entities chosen to be shown on the last pass.
    const std::set<Id> &shown() const { return wanted_; }

  private:
    void drop(std::map<Id, Replica>::iterator it);
    Adapter &adapter_;
    Id session_;
    unsigned hz_;
    std::map<Id, Replica> entities_;
    double rendered_{};
    Id renderedMs_{};
    std::optional<Pose> viewer_;
    std::set<Id> wanted_;
    Id nextSelect_{};
    void select(Id nowMs);
};

} // namespace sixm
