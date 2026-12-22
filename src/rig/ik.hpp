// CaretakerVR -- pure-logic delta-rotation analytical 2-bone arm IK solver.
//
// No engine headers, no Windows headers, no globals.
// UE space: X forward, Y right, Z up, units in centimetres (uu).
//
// Axis-agnostic swing deltas avoid guessing skeleton bone-axis conventions:
// given live animated world transforms for (upperarm, lowerarm, hand), we
// compute shortest-arc swing deltas from the animated limb vectors to the
// solved IK vectors and compose them with the animated world rotations.
// Wrist orientation uses a calibrated finger-basis frame measured from the
// live hand/middle/index/pinky bones so Left and Right align identically.
#pragma once

#include "../host/Types.hpp"
#include "../math/mathx.hpp"

namespace cvr::rig {

// Shortest-arc unit quaternion rotating unit/non-zero vector `from` onto `to`.
// Handles parallel, antiparallel, and degenerate/non-finite inputs cleanly.
Quat q_from_two_vectors(Vec3 from, Vec3 to);

// Converts a right-handed orthonormal basis [X, Y, Z] (columns = world axes of
// the local frame) into a unit quaternion such that q_forward(q) == X,
// q_right(q) == Y, q_up(q) == Z.
Quat q_from_basis(Vec3 x_axis, Vec3 y_axis, Vec3 z_axis);

// Computes the controller-aligned hand basis inside the hand bone's local frame:
//   +X = wrist -> middle knuckle (fingers forward)
//   +Z = pinky -> index knuckle  (thumb/top edge up, orthogonalized)
//   +Y = cross(Z, X)
// Apply with: hand_bone_world_rot = q_mul(target_rot, q_inverse(hand_mesh_frame)).
Quat compute_hand_mesh_frame(const Vec3& hand_pos, const Quat& hand_rot,
                             const Vec3& middle_pos, const Vec3& index_pos,
                             const Vec3& pinky_pos, bool* ok = nullptr);

struct ArmIkInput {
    Side side{Side::Right};
    Vec3 upper_pos{};
    Vec3 lower_pos{};
    Vec3 hand_pos{};
    Quat upper_rot{};
    Quat lower_rot{};
    Quat hand_rot{};
    Vec3 target_pos{};
    Quat target_rot{};
    Vec3 body_fwd{1.0, 0.0, 0.0};
    Vec3 body_right{0.0, 1.0, 0.0};
    Vec3 body_up{0.0, 0.0, 1.0};
    Quat hand_mesh_frame{};
    bool has_hand_mesh_frame{false};
};

struct ArmIkOutput {
    bool   valid{false};
    Vec3   upper_pos{};
    Vec3   lower_pos{};
    Vec3   hand_pos{};
    Quat   upper_rot{};
    Quat   lower_rot{};
    Quat   hand_rot{};
    double upper_len{0.0};
    double lower_len{0.0};
};

ArmIkOutput solve_two_bone_arm_world(const ArmIkInput& in);

// Pure-logic over-the-shoulder stow/unstow zone check in yaw-only HMD frame (cm).
bool is_in_shoulder_stow_zone(const HandPose& hmd, const Vec3& hand_pos);

} // namespace cvr::rig
