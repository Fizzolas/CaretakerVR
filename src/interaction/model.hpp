// CaretakerVR — interaction model (pure logic, S5).
//
// No engine headers, no Windows headers, no globals, no threads, no I/O.
// Every engine read goes through cvr::IHost (S0). The model never mutates the
// world: it emits a target object pose, haptic intents and verb intents, and
// the driver (S6) applies them.
//
// Units: host positions are Unreal units (cm); all tuning parameters are metres
// or kilograms and are converted with IHost::world_to_metres().
#pragma once

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "host/Types.hpp"

// --- Host contract -----------------------------------------------------------
// Fallback host interface shape when src/host/IHost.hpp is not present in a
// standalone test build. When src/host/IHost.hpp is present, the guarded
// include below wins and this block is skipped.
#if defined(__has_include)
#  if __has_include("host/IHost.hpp")
#    include "host/IHost.hpp"
#    define CVR_P3_HAS_IHOST 1
#  endif
#endif

#ifndef CVR_P3_HAS_IHOST
namespace cvr {
class IHost {
public:
    virtual ~IHost() = default;

    virtual bool world_ready() const = 0;
    virtual double world_to_metres() const = 0;

    virtual HandPose hand(Side) const = 0;
    virtual HandPose hmd() const = 0;

    virtual Vec3 pawn_location() const = 0;
    virtual Rot pawn_rotation() const = 0;
    virtual Vec3 camera_location() const = 0;

    virtual TraceResult trace_hand(Side, double reach_m) const = 0;

    virtual bool verb_available(Verb) const = 0;
    virtual bool verb_invoke(Verb, const VerbArgs&) = 0;

    virtual bool attach_component(Side, const std::string& component_name,
                                  const Vec3& offset_ue, const Rot& rot) = 0;
    virtual bool detach_component(Side) = 0;

    virtual void haptic(Side, double amplitude, double seconds) = 0;
    virtual void log(int level, const char* fmt, ...) = 0;
};
} // namespace cvr
#endif

namespace cvr {
namespace interaction {

// --- Small public math (tests and the mock share the model's conventions) ----
// Quat is (x,y,z,w) and rotates column vectors: v' = q * v * q^-1.
// UE space is X forward, Y right, Z up. A hand's forward is q * (1,0,0); the
// controller's -Y convention belongs to the binding layer.
Quat quat_mul(Quat a, Quat b);
Quat quat_conj(Quat q);
Quat quat_norm(Quat q);
Vec3 quat_rotate(Quat q, Vec3 v);
Quat quat_from_rot(const Rot& r);                 // UE rotator -> quat
Quat quat_from_yaw_pitch(double yaw_deg, double pitch_deg);
Quat quat_axis_angle(Vec3 axis, double deg);

// --- State machine -----------------------------------------------------------
enum class State {
    Idle,
    Focused,
    Reaching,
    Held,
    HeldAnchored,   // over max_grab_mass_kg: tether, not carry
    ReadyToConnect, // held hose hovering a compatible socket
    Releasing,
    Lost            // tracking or actor disappeared
};
const char* to_string(State s);

// --- Degradation ladder ------------------------------------------------------
enum class Rung { Verb, SyntheticInput, FocusOnly };
const char* to_string(Rung r);

// --- Tuning ------------------------------------------------------------------
struct Params {
    double reach_m              = 0.9;
    double max_grab_mass_kg     = 25.0;
    double max_hand_speed_mps   = 6.0;
    double hysteresis           = 0.15;
    double w_angle              = 0.55;
    double w_dist               = 0.30;
    double w_size               = 0.15;

    double socket_radius_m      = 0.07;
    double two_hand_bounds_m    = 0.40;   // fallback when the prop is unknown
    double hand_radius_m        = 0.05;   // capsule radius / wall safety margin

    double tether_stiffness     = 400.0;  // N/m
    double tether_damping       = 20.0;   // 1/s
    double tether_max_m         = 1.2;    // max stretch from the grab anchor
    double tether_max_speed_mps = 0.5;    // never teleports

    double grip_strength[2]     = {1.0, 1.0}; // Left, Right; used for two-hand tie-break
    int    max_bad_poses        = 8;          // consecutive invalid ticks before Lost
    int    block_haptic_ticks   = 12;         // throttle for contact-block feedback
};

// --- Inputs ------------------------------------------------------------------
struct Candidate {
    uint64_t actor    = 0;
    Vec3     point;                 // UE units, world
    double   mass_kg  = 0.0;
    double   size_hint= 0.0;        // 0..1
    bool     blocked  = false;      // geometry between wrist and candidate
};

struct HandInput {
    bool grab_pressed    = false;   // edge
    bool release_pressed = false;   // edge
    bool connect_pressed = false;   // edge, only meaningful in ReadyToConnect
    Candidate candidates[8];        // optional override; empty -> host.trace_hand
    int       candidate_count = 0;
};

struct FrameInput {
    HandInput hands[2];             // 0 = Left, 1 = Right
    bool held_actor_present = true;
    // Optional driver sweep: metres from the held object's current position to
    // the first blocker along its desired motion. <0 means "model, trace it".
    double object_obstruction_m = -1.0;
};

// --- World description (registered by the driver / mock) ---------------------
struct ObjectDesc {
    uint64_t id        = 0;
    double   mass_kg   = 0.0;
    double   bounds_m  = 0.40;      // max sensible hand separation
    double   size_hint = 0.3;
    uint32_t socket_tag= 0;         // 0 = fits any socket
};

struct Socket {
    uint64_t id        = 0;
    Vec3     pos;                   // UE units, world
    Rot      rot;
    double   radius_m  = 0.0;       // 0 -> Params::socket_radius_m
    uint32_t tag       = 0;         // 0 = accepts any prop
};

// --- Outputs -----------------------------------------------------------------
struct Haptic { Side side; double amplitude; double seconds; };

struct Action {
    Verb verb = Verb::Grab;
    Side side = Side::Right;
    uint64_t actor = 0;
    Vec3 point;
    Rung rung = Rung::Verb;
};

enum class EventKind {
    FocusGained,
    FocusLost,
    Grab,
    GrabRejected,
    Block,
    HeavyLift,
    VelocityRelease,
    WeakHandRelease,
    ReadyToConnect,
    Connected,
    Release,
    Lost,
    Degraded,
    LevelReset
};
const char* to_string(EventKind k);

struct Event {
    EventKind kind = EventKind::FocusGained;
    Side      side = Side::Right;
    uint64_t  actor = 0;
    double    value = 0.0;      // reason code / socket id / amplitude
};

struct FocusInfo {
    bool     active = false;
    bool     blocked = false;
    bool     in_reach = false;
    uint64_t actor = 0;
    Vec3     point;
    double   score = 0.0;
    double   angle = 0.0;       // radians, hand forward vs direction
    double   distance_m = 0.0;  // wrist -> point
    double   shoulder_m = 0.0;  // shoulder -> point
    double   mass_kg = 0.0;
    double   size_hint = 0.0;
    int      held_ticks = 0;
};

struct ObjectPose {
    uint64_t actor = 0;
    Vec3     pos;
    Quat     rot;
    bool     held = false;
};

// --- The model ---------------------------------------------------------------
class Model {
public:
    explicit Model(Params p = Params{});

    void set_params(const Params& p);
    const Params& params() const { return p_; }

    // Ladder rung 2 is a driver capability (synthesise the game's own binding).
    void set_synthetic_available(Verb v, bool ok);
    bool synthetic_available(Verb v) const;
    Rung rung_of(Verb v, const IHost& host) const;

    void add_object(const ObjectDesc& d);
    void clear_objects();
    void set_sockets(std::vector<Socket> sockets);
    const std::vector<Socket>& sockets() const { return sockets_; }

    // Full level-change reset: state, grips, focus, sockets, object cache.
    // Parameters, synthetic flags and rung configuration survive.
    void reset();

    void tick(const IHost& host, const FrameInput& in, double dt);

    State state() const { return state_; }
    int   state_ticks() const { return state_ticks_; }
    long long tick_count() const { return ticks_; }
    long long transition_count() const { return transitions_; }
    int   bad_ticks() const { return bad_ticks_; }

    bool gripping(Side s) const;
    int  grip_count() const { return grip_count_; }
    uint64_t held_actor() const { return grip_count_ > 0 ? hold_.actor : 0; }

    const FocusInfo& focus(Side s) const;
    const ObjectPose& object() const { return object_view_; }
    Vec3 object_velocity() const { return hold_.vel; }
    // Where the held object would go this tick if nothing blocked it. Drivers
    // sweep from object().pos to this point (ignoring the held actor) and pass
    // the result as FrameInput::object_obstruction_m.
    Vec3 predicted_object_pos(const IHost& host) const;
    const std::vector<Event>& events() const { return events_; }
    const std::vector<Haptic>& haptics() const { return haptics_; }
    const std::vector<Action>& actions() const { return actions_; }

    uint64_t ready_socket() const { return ready_socket_; }
    bool obstructed() const { return hold_.obstructed; }

    // Tests / driver: where the model thinks each shoulder is, in UE units.
    static Vec3 shoulder_position(const IHost& host, Side s);

private:
    struct Grip {
        bool     active = false;
        Vec3     p_off;             // object origin in hand-local space
        Quat     q_off;             // object rotation in hand-local space
        double   metric = 0.0;      // grip strength, for deterministic tie-breaks
        int      side_index = 0;
    };
    struct HoldState {
        uint64_t actor = 0;
        double   mass = 0.0;
        double   bounds = 0.40;
        uint32_t tag = 0;
        Vec3     pos;
        Quat     rot;
        Vec3     vel;
        Vec3     anchor;            // set on grab; heavy tether limit
        bool     obstructed = false;
        bool     recovering = false; // unstick catch-up after a jam
        Grip     grips[2];
    };
    struct Pending {
        bool     active = false;
        Side     side = Side::Right;
        uint64_t actor = 0;
        Vec3     point;
        Vec3     p_off;
        Quat     q_off;
        Quat     hand_rot;
        double   mass = 0.0;
        long long started = 0;
        double   score = 0.0;
    };
    struct HandTrack {
        bool     have_last = false;
        HandPose last;
        bool     valid = false;
        double   speed_mps = 0.0;
    };
    struct FocusSlots {
        FocusInfo info;
        double    raw_score = 0.0;
    };

    void sanitize_params();
    void hard_reset();
    void set_state(State s);

    void update_tracking(const IHost& host, double dt, bool ok[2]);
    void lose_hold(Side side, uint64_t actor);
    void update_focus(const IHost& host, const FrameInput& in, bool ok[2], double w2m);
    void handle_grab_presses(const IHost& host, const FrameInput& in, bool ok[2]);
    void start_grab(const IHost& host, Side s, const FocusInfo& f, double w2m);
    void commit_pending(const IHost& host, const FrameInput& in);
    void tick_holding(const IHost& host, const FrameInput& in, double dt, bool ok[2], double w2m);
    void release_grip(Side s, int reason, bool want_event);
    void finish_release(int reason, bool want_event);
    void try_join(const IHost& host, Side s, const FocusInfo& f, double w2m);

    Vec3 grip_target(Side s, const Grip& g) const;
    void apply_obstruction(const IHost& host, const FrameInput& in, Vec3& target, double w2m);
    void sync_object_view();
    const ObjectDesc* desc(uint64_t actor) const;
    const Socket* ready_socket_at(double w2m) const;
    void emit_event(EventKind k, Side s, uint64_t actor, double value = 0.0);
    void emit_haptic(Side s, double amplitude, double seconds);
    void emit_block(Side s);

    Params p_;
    std::vector<ObjectDesc> objects_;
    std::vector<Socket> sockets_;
    bool synthetic_[static_cast<int>(Verb::Count)]{};

    State state_ = State::Idle;
    int   state_ticks_ = 0;
    long long ticks_ = 0;
    long long transitions_ = 0;
    int   bad_ticks_ = 0;
    int   missing_ticks_[2]{};
    bool  lost_sides_[2]{};
    bool  lost_waiting_for_hands_ = false;

    HoldState hold_;
    int grip_count_ = 0;
    Pending pending_;
    HandTrack track_[2];
    FocusSlots focus_[2];
    ObjectPose object_view_;

    uint64_t ready_socket_ = 0;
    int heavy_ticks_ = 0;
    int block_cooldown_ = 0;
    int release_ticks_ = 0;
    int last_release_reason_ = 0;

    std::vector<Event> events_;
    std::vector<Haptic> haptics_;
    std::vector<Action> actions_;
};

} // namespace interaction
} // namespace cvr
