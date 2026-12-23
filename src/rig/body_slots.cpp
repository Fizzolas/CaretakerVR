// CaretakerVR -- pure-logic diegetic body-slot & physical gesture tracker.
#include "body_slots.hpp"

#include <algorithm>
#include <cmath>

#include "../math/mathx.hpp"

namespace cvr::rig {

using namespace cvr::mathx;

namespace {

int side_idx(Side s) { return s == Side::Left ? 0 : 1; }

bool in_box(const Vec3& p, const Vec3& center, double hx, double hy, double hz) {
    return std::fabs(p.x - center.x) <= hx &&
           std::fabs(p.y - center.y) <= hy &&
           std::fabs(p.z - center.z) <= hz;
}

bool in_sphere(const Vec3& p, const Vec3& center, double radius) {
    return distance(p, center) <= radius;
}

} // namespace

const char* to_string(BodyZone z) {
    switch (z) {
        case BodyZone::BackRight:   return "back_right";
        case BodyZone::BackLeft:    return "back_left";
        case BodyZone::HipRight:    return "hip_right";
        case BodyZone::HipLeft:     return "hip_left";
        case BodyZone::ChestCenter: return "chest_center";
        case BodyZone::ChestLeft:   return "chest_left";
        case BodyZone::TempleRight: return "temple_right";
        case BodyZone::WristLeft:   return "wrist_left";
        default:                    return "none";
    }
}

ZoneHaptic zone_enter_haptic(BodyZone z) {
    switch (z) {
        case BodyZone::BackRight:   return {0.26, 0.040};
        case BodyZone::BackLeft:    return {0.24, 0.038};
        case BodyZone::HipRight:    return {0.20, 0.030};
        case BodyZone::HipLeft:     return {0.18, 0.028};
        case BodyZone::ChestCenter: return {0.28, 0.045};
        case BodyZone::ChestLeft:   return {0.16, 0.025};
        case BodyZone::TempleRight: return {0.14, 0.020};
        case BodyZone::WristLeft:   return {0.22, 0.032};
        default:                    return {0.0, 0.0};
    }
}

void BodySlotTracker::reset() {
    prev_zone_[0] = prev_zone_[1] = BodyZone::None;
    prev_pos_[0] = prev_pos_[1] = Vec3{};
    has_prev_pos_[0] = has_prev_pos_[1] = false;
    vel_smooth_[0] = vel_smooth_[1] = Vec3{};
    prev_grip_[0] = prev_grip_[1] = false;
    melee_cooldown_s_[0] = melee_cooldown_s_[1] = 0.0;
    prev_ads_ = false;
}

BodyZone BodySlotTracker::classify_hand(Side side, const HandPose& hmd, const HandPose hands[2],
                                        bool has_chest_socket, const Vec3& chest_socket_pos,
                                        BodyZone prev_zone, const BodySlotsConfig& cfg) const {
    const int i = side_idx(side);
    if (!hmd.valid || !is_sane(hmd.pos) || !is_finite(hmd.rot)) return BodyZone::None;
    if (!hands[i].valid || !is_sane(hands[i].pos)) return BodyZone::None;

    const double m = cfg.left_handed ? -1.0 : 1.0;
    const double base_hyst = std::isfinite(cfg.exit_hysteresis_cm) && cfg.exit_hysteresis_cm > 0.0
                                 ? cfg.exit_hysteresis_cm
                                 : 0.0;
    auto h = [&](BodyZone z) { return prev_zone == z ? base_hyst : 0.0; };

    const Vec3 hand_pos = hands[i].pos;

    // 1. Dominant hand tapping off-hand inner wrist.
    const int dom = cfg.left_handed ? 0 : 1;
    const int off = 1 - dom;
    if (i == dom && hands[off].valid && is_sane(hands[off].pos) && is_finite(hands[off].rot)) {
        const Vec3 off_wrist = hands[off].pos - q_forward(hands[off].rot) * 8.0;
        if (in_sphere(hand_pos, off_wrist, cfg.wrist_radius_cm + h(BodyZone::WristLeft))) {
            return BodyZone::WristLeft;
        }
    }

    // Yaw-only HMD frame: +X forward, +Y right, +Z up.
    const double yaw_deg = q_to_rot(hmd.rot).yaw;
    const Quat inv_yaw = q_inverse(q_from_rot(Rot{0.0, yaw_deg, 0.0}));
    const Vec3 rel = q_rotate(inv_yaw, hand_pos - hmd.pos);

    // 2. TempleRight (visor / zoom / scanner).
    if (in_sphere(rel, Vec3{2.0, 17.0 * m, 1.0}, 14.0 + h(BodyZone::TempleRight))) {
        return BodyZone::TempleRight;
    }

    // 3. ChestCenter (ElectricSocket cable pull/switch).
    if (has_chest_socket && is_sane(chest_socket_pos)) {
        if (in_sphere(hand_pos, chest_socket_pos, cfg.chest_socket_radius_cm + h(BodyZone::ChestCenter))) {
            return BodyZone::ChestCenter;
        }
    } else if (in_sphere(rel, Vec3{14.0, 0.0, -34.0}, 18.0 + h(BodyZone::ChestCenter))) {
        return BodyZone::ChestCenter;
    }

    // 4. ChestLeft (worn gear / light / cassette).
    if (in_sphere(rel, Vec3{10.0, -20.0 * m, -22.0}, 16.0 + h(BodyZone::ChestLeft))) {
        return BodyZone::ChestLeft;
    }

    // 5. BackRight (primary holster / back stow).
    {
        const double hz = h(BodyZone::BackRight);
        if (in_box(rel, Vec3{-18.0, 22.0 * m, 6.0}, 22.0 + hz, 18.0 + hz, 24.0 + hz)) {
            return BodyZone::BackRight;
        }
    }

    // 6. BackLeft (unstow / secondary holster / back stow).
    {
        const double hz = h(BodyZone::BackLeft);
        if (in_box(rel, Vec3{-18.0, -22.0 * m, 6.0}, 22.0 + hz, 18.0 + hz, 24.0 + hz)) {
            return BodyZone::BackLeft;
        }
    }

    // 7. HipRight (holster slot 2 / cycle).
    if (in_sphere(rel, Vec3{-2.0, 24.0 * m, -66.0}, 22.0 + h(BodyZone::HipRight))) {
        return BodyZone::HipRight;
    }

    // 8. HipLeft (holster slot 3 / reload pouch).
    if (in_sphere(rel, Vec3{-2.0, -24.0 * m, -66.0}, 22.0 + h(BodyZone::HipLeft))) {
        return BodyZone::HipLeft;
    }

    return BodyZone::None;
}

BodySlotFrame BodySlotTracker::update(const BodySlotSampleInput& in, const BodySlotsConfig& cfg) {
    BodySlotFrame out;
    const bool valid_dt = std::isfinite(in.dt_s) && in.dt_s >= 0.001 && in.dt_s <= 0.1;
    const double dt = valid_dt ? in.dt_s : (1.0 / 90.0);

    for (int i = 0; i < 2; ++i) {
        const Side s = (i == 0) ? Side::Left : Side::Right;
        if (melee_cooldown_s_[i] > 0.0) {
            melee_cooldown_s_[i] = std::max(0.0, melee_cooldown_s_[i] - dt);
        }

        // Zone classification with exit hysteresis.
        const BodyZone z = classify_hand(s, in.hmd, in.hands, in.has_chest_socket_pos,
                                         in.chest_socket_world_pos, prev_zone_[i], cfg);
        out.zone[i] = z;
        if (z != BodyZone::None && z != prev_zone_[i]) {
            out.zone_entered[i] = true;
            out.enter_haptic[i] = zone_enter_haptic(z);
        }
        prev_zone_[i] = z;

        // EMA-smoothed hand velocity (cm/s), rejecting teleport spikes (>1500 cm/s).
        if (in.hands[i].valid && is_sane(in.hands[i].pos)) {
            if (has_prev_pos_[i] && valid_dt) {
                const Vec3 raw_vel = (in.hands[i].pos - prev_pos_[i]) * (1.0 / dt);
                const double raw_spd = length(raw_vel);
                if (std::isfinite(raw_spd) && raw_spd <= 1500.0) {
                    const double alpha = 0.45;
                    vel_smooth_[i] = vel_smooth_[i] * (1.0 - alpha) + raw_vel * alpha;
                } else {
                    vel_smooth_[i] = Vec3{};
                }
            }
            prev_pos_[i] = in.hands[i].pos;
            has_prev_pos_[i] = true;
        } else {
            has_prev_pos_[i] = false;
            vel_smooth_[i] = Vec3{};
        }

        out.hand_vel_cm_s[i] = vel_smooth_[i];
        out.hand_speed_cm_s[i] = length(vel_smooth_[i]);

        // Melee swing gesture: gripping empty hand swinging fast.
        if (in.grip[i] && !in.carrying && out.hand_speed_cm_s[i] >= cfg.melee_swing_speed_cm_s &&
            melee_cooldown_s_[i] <= 0.0) {
            out.melee_swing[i] = true;
            melee_cooldown_s_[i] = 0.35;
        }

        // Directional throw gesture: releasing grip while carrying fast.
        if (!in.grip[i] && prev_grip_[i] && in.carrying &&
            out.hand_speed_cm_s[i] >= cfg.throw_speed_cm_s) {
            out.throw_release[i] = true;
        }

        prev_grip_[i] = in.grip[i];
    }

    // Physical raise-to-eye ADS check on dominant hand.
    const int dom = cfg.left_handed ? 0 : 1;
    bool ads_now = false;
    if (in.has_equipped_weapon && in.hmd.valid && is_sane(in.hmd.pos) && is_finite(in.hmd.rot) &&
        in.hands[dom].valid && is_sane(in.hands[dom].pos)) {
        const double yaw_deg = q_to_rot(in.hmd.rot).yaw;
        const Quat inv_yaw = q_inverse(q_from_rot(Rot{0.0, yaw_deg, 0.0}));
        const Vec3 rel = q_rotate(inv_yaw, in.hands[dom].pos - in.hmd.pos);
        const double h = prev_ads_ ? 4.0 : 0.0;
        const double yz_r = std::sqrt(rel.y * rel.y + rel.z * rel.z);
        if (rel.x >= (cfg.ads_forward_min_cm - h) &&
            rel.x <= (cfg.ads_forward_max_cm + h) &&
            yz_r <= (cfg.ads_eye_radius_cm + h)) {
            ads_now = true;
        }
    }
    prev_ads_ = ads_now;
    out.raise_ads_active = ads_now;

    return out;
}

} // namespace cvr::rig
