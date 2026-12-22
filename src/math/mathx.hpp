// CaretakerVR — UE-space math. No engine headers, no globals, no engine types.
// UE space: X forward, Y right, Z up. Units are centimetres (uu) unless a name says _m.
// Angles are degrees at the API boundary; quaternion internals use radians.
//
// Every public function is total: it never produces NaN or infinity, whatever it is fed.
#pragma once

#include <cmath>

#include "../host/Types.hpp"

namespace cvr::mathx {

inline constexpr double kPi         = 3.14159265358979323846;
inline constexpr double kDegToRad   = kPi / 180.0;
inline constexpr double kRadToDeg   = 180.0 / kPi;
inline constexpr double kUePerMetre = 100.0;  // 1 uu = 1 cm
inline constexpr double kUeEpsilon  = 1e-6;   // 0.01 micrometre: "same place"
inline constexpr double kMaxCoordUe = 1.0e12; // beyond this the input is garbage

// ---------------------------------------------------------------- scalars / units

double clampd(double v, double lo, double hi);
double clamp01(double v);

// Wrap to (-180, 180]. Non-finite input -> 0.
double wrap_degrees(double deg);

bool ue_to_metres_ok(double ue);  // finite and inside kMaxCoordUe

double ue_to_metres(double ue);
double metres_to_ue(double m);
Vec3   ue_to_metres(Vec3 v);
Vec3   metres_to_ue(Vec3 v);

// True when the value is finite and of a believable magnitude.
bool is_sane(Vec3 v);
bool is_sane(Rot r);
bool is_sane(Quat q);
bool is_sane(const HandPose& h);

// ------------------------------------------------------------------------- Vec3

double length_sq(Vec3 v);
double distance(Vec3 a, Vec3 b);
Vec3   lerp(Vec3 a, Vec3 b, double t);

// Scale v down to at most max_len_ue. Never grows it.
Vec3 clamp_length(Vec3 v, double max_len_ue);

// Unit vector, or `fallback` for zero / non-finite / absurd input.
Vec3 safe_normalized(Vec3 v, Vec3 fallback = Vec3{1.0, 0.0, 0.0});

double angle_between_rad(Vec3 a, Vec3 b);  // 0..pi, 0 for degenerate input
double angle_between_deg(Vec3 a, Vec3 b);

// Rotate `from` toward `to` by at most max_step_rad. The result is always unit length
// and the angular change is always <= max_step_rad.
Vec3 rotate_toward(Vec3 from, Vec3 to, double max_step_rad);

// ------------------------------------------------------------------------- Quat

Quat   q_identity();
Quat   q_scale(Quat q, double s);
Quat   q_normalized(Quat q);          // identity for zero / non-finite / huge input
Quat   q_mul(Quat a, Quat b);         // apply b first, then a (UE convention)
Quat   q_conjugate(Quat q);
Quat   q_inverse(Quat q);
double q_dot(Quat a, Quat b);
Vec3   q_rotate(Quat q, Vec3 v);
Quat   q_from_axis_angle(Vec3 axis, double angle_rad);
Quat   q_slerp(Quat a, Quat b, double t);  // shortest arc, t clamped to [0,1]
double q_angle_deg(Quat a, Quat b);        // geodesic angle between two rotations

Quat q_from_rot(Rot r);  // UE pitch/yaw/roll degrees -> quaternion
Rot  q_to_rot(Quat q);   // quaternion -> UE pitch/yaw/roll degrees

Vec3 q_forward(Quat q);  // rotation of +X
Vec3 q_right(Quat q);    // rotation of +Y
Vec3 q_up(Quat q);       // rotation of +Z

// Yaw/pitch of a direction, roll = 0. Used by the aim fallback.
Rot rot_from_forward(Vec3 forward);

// ------------------------------------------------------------------ OpenXR -> UE
// OpenXR tracking space: right-handed, +X right, +Y up, -Z forward, metres.
// UE world space:        left-handed,  +X forward, +Y right, +Z up, cm (world_to_meters).
Vec3     openxr_pos_to_ue(double x, double y, double z, double world_to_meters = kUePerMetre);
Quat     openxr_quat_to_ue(double x, double y, double z, double w);
// Re-anchor a tracking-space device pose onto the rendered world HMD pose so
// head turns do not counter-rotate hands.
HandPose anchor_vr_device(const Vec3& hmd_world_pos, const Quat& hmd_world_q,
                          const Vec3& hmd_track_ue, const Quat& hmd_track_q,
                          const Vec3& dev_track_ue, const Quat& dev_track_q);

} // namespace cvr::mathx
