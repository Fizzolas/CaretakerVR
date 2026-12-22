// CaretakerVR — hand->component offset calibration. Pure: no engine calls.
//
// Given N (hand pose, component world pose) pairs, solve the hand-local offset that
// best explains them, plus a confidence value. Never throws, never returns NaN:
// garbage samples are dropped, and input that cannot determine a rotation is reported
// as ok=false with confidence 0.
#pragma once

#include "../host/Types.hpp"
#include "attachment.hpp"

namespace cvr {

struct CalibSample {
    HandPose hand;
    Vec3     comp_pos{};
    Quat     comp_rot{};
};

struct CalibResult {
    bool         ok{false};
    AttachOffset offset{};        // hand-local component transform
    double       confidence{0.0}; // 0..1; 0 whenever ok is false
    double       rms_mm{0.0};     // position residual
    double       rot_rms_deg{0.0};// rotation residual
    int          used{0};         // samples that survived validation
    const char*  reason{"unset"}; // "ok", "too_few", "degenerate", "none", "two_point"
};

struct CalibConfig {
    int    min_samples{3};            // below this, no full solve
    int    max_samples{512};
    double spread_saturation_ue{5.0}; // 5 cm of hand spread = full geometry confidence
    double rms_scale_mm{5.0};         // residual at which the residual factor halves
    double rot_scale_deg{2.0};
};

// Least-squares solve. n == 2 routes to the two-point fallback.
CalibResult solve_offset(const CalibSample* samples, int count, const CalibConfig& cfg = CalibConfig{});

// Simple fallback: average the per-sample relative transforms. Exact for clean data.
CalibResult solve_offset_2pt(const CalibSample* samples, int count);

} // namespace cvr
