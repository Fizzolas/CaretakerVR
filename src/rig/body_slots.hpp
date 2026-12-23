// CaretakerVR -- pure-logic diegetic body-slot & physical gesture tracker.
//
// Zero OS or engine dependencies. Operates in the yaw-only HMD frame (cm):
// +X forward, +Y right, +Z up. Left-handed mode mirrors lateral Y signs and
// swaps the dominant hand for wrist/ADS checks.
#pragma once

#include <cstdint>
#include <string_view>

#include "../host/Types.hpp"

namespace cvr::rig {

enum class BodyZone {
    None,
    BackRight,
    BackLeft,
    HipRight,
    HipLeft,
    ChestCenter,
    ChestLeft,
    TempleRight,
    WristLeft
};

const char* to_string(BodyZone z);

struct BodySlotsConfig {
    bool   left_handed{false};
    double exit_hysteresis_cm{4.0};
    double chest_socket_radius_cm{28.0};
    double wrist_radius_cm{14.0};
    double melee_swing_speed_cm_s{160.0};
    double throw_speed_cm_s{135.0};
    double ads_eye_radius_cm{24.0};
    double ads_forward_min_cm{8.0};
    double ads_forward_max_cm{42.0};
};

struct ZoneHaptic {
    double amplitude{0.0};
    double duration_s{0.0};
};

ZoneHaptic zone_enter_haptic(BodyZone z);

struct BodySlotSampleInput {
    HandPose hmd{};
    HandPose hands[2]{};
    bool     grip[2]{};
    bool     carrying{false};
    bool     has_equipped_weapon{false};
    bool     has_chest_socket_pos{false};
    Vec3     chest_socket_world_pos{};
    double   dt_s{1.0 / 90.0};
};

struct BodySlotFrame {
    BodyZone   zone[2]{BodyZone::None, BodyZone::None};
    bool       zone_entered[2]{false, false};
    ZoneHaptic enter_haptic[2]{};
    Vec3       hand_vel_cm_s[2]{};
    double     hand_speed_cm_s[2]{0.0, 0.0};
    bool       melee_swing[2]{false, false};
    bool       throw_release[2]{false, false};
    bool       raise_ads_active{false};
};

class BodySlotTracker {
public:
    void reset();

    BodySlotFrame update(const BodySlotSampleInput& in, const BodySlotsConfig& cfg = {});

    BodyZone classify_hand(Side side, const HandPose& hmd, const HandPose hands[2],
                           bool has_chest_socket, const Vec3& chest_socket_pos,
                           BodyZone prev_zone, const BodySlotsConfig& cfg) const;

private:
    BodyZone prev_zone_[2]{BodyZone::None, BodyZone::None};
    Vec3     prev_pos_[2]{};
    bool     has_prev_pos_[2]{false, false};
    Vec3     vel_smooth_[2]{};
    bool     prev_grip_[2]{false, false};
    double   melee_cooldown_s_[2]{0.0, 0.0};
    bool     prev_ads_{false};
};

} // namespace cvr::rig
