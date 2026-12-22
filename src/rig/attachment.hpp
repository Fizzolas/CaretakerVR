// CaretakerVR — hand/component attachment state machine. Pure: no engine calls.
// The host asks `poll()` what to do and reports back with `on_result()`.
//
//   Idle -> PendingAttach -> Attached -> Lost -> Reattach -> Attached
//                                 ^                          |
//                                 +--------------------------+
//
// Retries back off geometrically and stop after a bounded number of attempts; the
// machine then reports Lost and stays quiet until the host asks again.
#pragma once

#include <string>

#include "../host/Types.hpp"
#include "../math/mathx.hpp"

namespace cvr {

// Relative transform of a component inside the hand's frame (hand space, UE units).
// Applying it to the hand pose reproduces the component's world pose exactly.
struct AttachOffset {
    Vec3 pos{};
    Quat rot{};
    bool valid{false};
};

// Capture the component's world pose in the hand's local frame.
AttachOffset capture_offset(const HandPose& hand, Vec3 component_pos, Quat component_rot);

// Component world pose implied by a hand pose and a captured offset.
Vec3 apply_offset_pos(const HandPose& hand, const AttachOffset& off);
Quat apply_offset_rot(const HandPose& hand, const AttachOffset& off);

enum class AttachState { Idle, PendingAttach, Attached, Lost, Reattach };

const char* to_string(AttachState s);

struct AttachConfig {
    int    max_attempts{5};        // per cycle, including the first try
    double first_retry_s{0.05};    // delay before attempt 2
    double backoff_factor{2.0};    // each further delay is multiplied by this
    double max_retry_s{2.0};       // delay cap
    double result_timeout_s{0.50}; // an unanswered request counts as a failure
    double reattach_delay_s{0.25}; // Lost -> Reattach dwell
    int    max_reattach_cycles{2}; // full retry cycles after a lost attachment
};

class Attachment {
public:
    struct Action {
        enum class Kind { None, Attach, Detach };
        Kind        kind{Kind::None};
        Side        side{Side::Right};
        std::string component;
        Vec3        offset_pos{};  // hand-local, UE units
        Rot         offset_rot{};  // hand-local, degrees
        int         attempt{0};    // 1-based
        bool ok() const { return kind != Kind::None; }
    };

    Attachment();
    explicit Attachment(const AttachConfig& cfg);

    void set_config(const AttachConfig& cfg);
    const AttachConfig& config() const { return cfg_; }

    // Bind `component` to the hand, capturing the offset between the two poses now.
    // Returns false (and leaves the side Idle) for an invalid hand pose or component.
    bool begin_attach(Side side, std::string component, const HandPose& hand,
                      Vec3 component_pos, Quat component_rot, double now_s);

    // The component vanished under us (destroyed, level change, mesh swap).
    // Attached -> Lost; the machine may schedule a Reattach after reattach_delay_s.
    void notify_lost(Side side, double now_s);

    // Host-driven reattach, reusing the captured offset. Idempotent while pending.
    bool request_reattach(Side side, double now_s);
    // Host-driven reattach with a fresh offset capture (component respawned elsewhere).
    bool request_reattach(Side side, const HandPose& hand, Vec3 component_pos,
                          Quat component_rot, double now_s);

    // Ask the host to detach; the next poll returns a Detach action and the side is Idle.
    void begin_detach(Side side, double now_s);

    // Host feedback for the last Attach action. Stray results are ignored.
    void on_result(Side side, bool success, double now_s);

    // Advance the machine and return the action the host should perform now, if any.
    Action poll(Side side, double now_s);

    void reset(Side side);

    AttachState         state(Side side) const;
    const std::string&  component(Side side) const;
    const AttachOffset& offset(Side side) const;
    int                 attempts(Side side) const;
    int                 reattach_cycles(Side side) const;
    bool                awaiting_result(Side side) const;
    bool                gave_up(Side side) const;
    double              next_attempt_at(Side side) const;

private:
    struct SideState {
        AttachState state{AttachState::Idle};
        std::string component;
        AttachOffset offset{};
        int    attempt{0};
        int    reattach_cycles{0};
        double next_attempt_at{0.0};
        double awaiting_since{0.0};
        double lost_at{0.0};
        bool   awaiting{false};
        bool   pending_reattach{false};
        bool   gave_up{false};
        bool   detach_pending{false};
    };

    SideState&       get(Side side);
    const SideState& get(Side side) const;
    void             fail_attempt(SideState& s, double now_s);
    double           retry_delay(int failed_attempt) const;

    AttachConfig cfg_{};
    SideState    sides_[2]{};
};

} // namespace cvr
