#include "aim.hpp"

#include <algorithm>
#include <cmath>

namespace cvr {
namespace {

Vec3 sanitize_dir(Vec3 v, Vec3 fallback) {
    const Vec3 n = mathx::safe_normalized(v, Vec3{0.0, 0.0, 0.0});
    if (mathx::length_sq(n) < 0.5) return fallback;
    return n;
}

} // namespace

Vec3 AimRay::point(double distance_ue) const {
    const double d = mathx::clampd(distance_ue, 0.0, 1.0e6);
    const Vec3 p = origin + dir * d;
    return mathx::is_sane(p) ? p : origin;
}

AimRay aim_from_hand(const HandPose& hand, double forward_offset_ue) {
    AimRay r{};
    const Vec3 fwd = mathx::q_forward(hand.rot);
    if (!hand.valid || !mathx::is_sane(hand) || mathx::length_sq(fwd) < 0.5) return r;
    const double off = std::isfinite(forward_offset_ue) ? mathx::clampd(forward_offset_ue, -100.0, 100.0) : 0.0;
    r.origin = hand.pos + fwd * off;
    r.dir    = fwd;
    r.valid  = mathx::is_sane(r.origin);
    if (!r.valid) r.origin = {};
    return r;
}

AimRay aim_from_shoulder(Vec3 shoulder, Vec3 direction) {
    AimRay r{};
    r.origin   = mathx::is_sane(shoulder) ? shoulder : Vec3{};
    r.dir      = sanitize_dir(direction, Vec3{1.0, 0.0, 0.0});
    r.valid    = true;
    r.fallback = true;
    return r;
}

void AimSolver::set_config(const AimConfig& cfg) {
    cfg_ = cfg;
    cfg_.wrist_forward_ue   = std::isfinite(cfg_.wrist_forward_ue) ? mathx::clampd(cfg_.wrist_forward_ue, -100.0, 100.0) : 0.0;
    cfg_.smoothing_time_s   = (std::isfinite(cfg_.smoothing_time_s) && cfg_.smoothing_time_s > 0.0) ? cfg_.smoothing_time_s : 0.0;
    cfg_.max_rate_deg_s     = (std::isfinite(cfg_.max_rate_deg_s) && cfg_.max_rate_deg_s > 0.0) ? cfg_.max_rate_deg_s : 0.0;
    cfg_.max_dt_s           = (std::isfinite(cfg_.max_dt_s) && cfg_.max_dt_s > 0.0) ? cfg_.max_dt_s : 0.1;
}

void AimSolver::reset() {
    last_        = AimRay{};
    last_good_dir_ = Vec3{1.0, 0.0, 0.0};
    has_last_    = false;
    has_good_    = false;
}

AimRay AimSolver::resolve(const HandPose& hand, Vec3 shoulder, Vec3 body_forward, double dt_s) {
    // --- target ray -------------------------------------------------------
    AimRay target{};
    const Vec3 fwd = mathx::q_forward(hand.rot);
    const bool tracked = hand.valid && mathx::is_sane(hand) && mathx::length_sq(fwd) > 0.5;

    if (tracked) {
        target.origin = hand.pos + fwd * cfg_.wrist_forward_ue;
        target.dir    = fwd;
        target.valid  = true;
        if (!mathx::is_sane(target.origin)) {
            target.origin = {};
            target.valid  = false;
        }
        last_good_dir_ = fwd;
        has_good_      = true;
    } else {
        const Vec3 anchor = mathx::is_sane(shoulder) ? shoulder
                            : (mathx::is_sane(hand.pos) ? hand.pos : Vec3{});
        Vec3 dir;
        if (has_good_) {
            dir = last_good_dir_;
        } else if (mathx::length_sq(mathx::safe_normalized(body_forward, Vec3{0.0, 0.0, 0.0})) > 0.5) {
            dir = sanitize_dir(body_forward, Vec3{1.0, 0.0, 0.0});
        } else {
            dir = {1.0, 0.0, 0.0};
        }
        target        = aim_from_shoulder(anchor, dir);
        target.valid  = true;
        target.fallback = true;
    }

    // --- smoothing --------------------------------------------------------
    const double dt = std::isfinite(dt_s) ? mathx::clampd(dt_s, 0.0, cfg_.max_dt_s) : 0.0;
    Vec3 out_dir = target.dir;

    if (has_last_) {
        const Vec3 prev = sanitize_dir(last_.dir, target.dir);
        const double ang = mathx::angle_between_rad(prev, target.dir);
        double step = 0.0;
        if (dt > 0.0 && ang > 0.0) {
            const double tau = cfg_.smoothing_time_s;
            const double k   = (tau > 0.0) ? (1.0 - std::exp(-dt / tau)) : 1.0;
            step = ang * mathx::clamp01(k);
            const double rate_cap = cfg_.max_rate_deg_s * mathx::kDegToRad * dt;
            step = std::min(step, rate_cap);
            step = std::min(step, ang);
        }
        out_dir = mathx::rotate_toward(prev, target.dir, step);
    }

    AimRay out{};
    out.origin   = target.origin;
    out.dir      = sanitize_dir(out_dir, target.dir);
    out.fallback = target.fallback;
    out.valid    = mathx::is_sane(out.origin) && mathx::is_sane(out.dir);

    last_     = out;
    has_last_ = true;
    return out;
}

} // namespace cvr
