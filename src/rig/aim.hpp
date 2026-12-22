// CaretakerVR — aim resolution. Pure: no engine calls.
//
// An aim ray starts at the wrist and points down the hand's forward (+X) axis. When
// tracking is invalid the ray re-anchors at the shoulder and keeps the last good
// direction, so pointing degrades instead of snapping to the world axis.
//
// Smoothing is an exponential filter followed by a hard angular-rate clamp, so the
// measured rate can never exceed max_rate_deg_s no matter what the hand does.
#pragma once

#include "../host/Types.hpp"
#include "../math/mathx.hpp"

namespace cvr {

struct AimRay {
    Vec3 origin{};
    Vec3 dir{1.0, 0.0, 0.0};
    bool valid{false};    // the ray is usable
    bool fallback{false}; // shoulder-anchored, not tracked hand
    Vec3 point(double distance_ue) const;
};

struct AimConfig {
    double wrist_forward_ue{0.0};   // origin offset along the aim axis from the wrist
    double smoothing_time_s{0.035}; // exponential time constant (lag ~= this)
    double max_rate_deg_s{540.0};   // hard angular-rate cap
    double max_dt_s{0.10};          // clamp for hitches / first frame
};

// Raw, unsmoothed ray from a hand pose. valid == false when the pose is unusable.
AimRay aim_from_hand(const HandPose& hand, double forward_offset_ue = 0.0);

// Shoulder-anchored fallback: origin at the shoulder, pointing along `direction`.
AimRay aim_from_shoulder(Vec3 shoulder, Vec3 direction);

class AimSolver {
public:
    AimSolver() = default;
    explicit AimSolver(const AimConfig& cfg) { set_config(cfg); }

    void set_config(const AimConfig& cfg);
    const AimConfig& config() const { return cfg_; }

    // resolve() must be called once per frame. dt_s is the frame delta in seconds.
    AimRay resolve(const HandPose& hand, Vec3 shoulder, Vec3 body_forward, double dt_s);

    const AimRay& last() const { return last_; }
    bool has_last() const { return has_last_; }
    void reset();

private:
    AimConfig cfg_{};
    AimRay    last_{};
    Vec3      last_good_dir_{1.0, 0.0, 0.0};
    bool      has_last_{false};
    bool      has_good_{false};
};

} // namespace cvr
