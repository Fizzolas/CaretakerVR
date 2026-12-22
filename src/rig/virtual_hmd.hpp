// CaretakerVR -- pure-logic Virtual HMD & 6DoF controller pose simulator.
//
// Zero Windows/UEVR headers so it stays inside the pure-logic contract boundary.
// Used when no physical headset is awake to augment & verify the full VR rig
// (decoupled HMD orientation, both-hand 2-bone IK arms, shoulder stow zone,
// chest cable socket reach, and virtual controller buttons).
#pragma once

#include <string_view>

#include "../host/Types.hpp"

namespace cvr::rig {

enum class VirtualPosePreset {
    Neutral,
    AimForward,
    ReachInteract,
    ChestSocket,
    ShoulderStow,
    WaveDemo
};

const char* to_string(VirtualPosePreset p);
VirtualPosePreset parse_virtual_preset(std::string_view s);

struct VirtualButtons {
    bool grip[2]{};     // 0 = Left, 1 = Right
    bool trigger[2]{};
    bool a[2]{};        // Left = X, Right = A
    bool b[2]{};        // Left = Y, Right = B
};

struct VirtualHmdConfig {
    bool active{false};
    VirtualPosePreset preset{VirtualPosePreset::Neutral};
    double head_yaw_offset_deg{0.0};
    double head_pitch_offset_deg{0.0};
    VirtualButtons buttons{};
};

struct VirtualRigSample {
    HandPose hmd{};
    HandPose hands[2]{};
    HandPose aim_hands[2]{};
};

VirtualRigSample sample_virtual_rig(const Vec3& cam_loc, const Rot& cam_rot,
                                     const VirtualHmdConfig& cfg, double elapsed_s);

} // namespace cvr::rig
