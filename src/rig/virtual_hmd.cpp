// CaretakerVR -- pure-logic Virtual HMD & 6DoF controller pose simulator.
#include "virtual_hmd.hpp"

#include <cmath>

#include "../math/mathx.hpp"

namespace cvr::rig {

using namespace cvr::mathx;

const char* to_string(VirtualPosePreset p) {
    switch (p) {
        case VirtualPosePreset::Neutral:       return "neutral";
        case VirtualPosePreset::AimForward:    return "aim_forward";
        case VirtualPosePreset::ReachInteract: return "reach_interact";
        case VirtualPosePreset::ChestSocket:   return "chest_socket";
        case VirtualPosePreset::ShoulderStow:  return "shoulder_stow";
        case VirtualPosePreset::WaveDemo:      return "wave_demo";
        case VirtualPosePreset::HipRight:      return "hip_right";
        case VirtualPosePreset::HipLeft:       return "hip_left";
        case VirtualPosePreset::ChestLeft:     return "chest_left";
        case VirtualPosePreset::TempleRight:   return "temple_right";
        case VirtualPosePreset::WristLeft:     return "wrist_left";
    }
    return "neutral";
}

VirtualPosePreset parse_virtual_preset(std::string_view s) {
    if (s == "aim_forward" || s == "aim")         return VirtualPosePreset::AimForward;
    if (s == "reach_interact" || s == "reach")    return VirtualPosePreset::ReachInteract;
    if (s == "chest_socket" || s == "chest")      return VirtualPosePreset::ChestSocket;
    if (s == "shoulder_stow" || s == "stow")      return VirtualPosePreset::ShoulderStow;
    if (s == "wave_demo" || s == "wave")          return VirtualPosePreset::WaveDemo;
    if (s == "hip_right")                         return VirtualPosePreset::HipRight;
    if (s == "hip_left")                          return VirtualPosePreset::HipLeft;
    if (s == "chest_left")                        return VirtualPosePreset::ChestLeft;
    if (s == "temple_right" || s == "temple")     return VirtualPosePreset::TempleRight;
    if (s == "wrist_left" || s == "wrist")        return VirtualPosePreset::WristLeft;
    return VirtualPosePreset::Neutral;
}

VirtualRigSample sample_virtual_rig(const Vec3& cam_loc, const Rot& cam_rot,
                                     const VirtualHmdConfig& cfg, double elapsed_s) {
    VirtualRigSample out;
    if (!is_sane(cam_loc) || !is_sane(cam_rot)) {
        return out;
    }
    const double t = std::isfinite(elapsed_s) ? elapsed_s : 0.0;
    const double yaw_off = std::isfinite(cfg.head_yaw_offset_deg) ? clampd(cfg.head_yaw_offset_deg, -180.0, 180.0) : 0.0;
    const double pitch_off = std::isfinite(cfg.head_pitch_offset_deg) ? clampd(cfg.head_pitch_offset_deg, -85.0, 85.0) : 0.0;

    const Rot hmd_rot{clampd(cam_rot.pitch + pitch_off, -89.0, 89.0), cam_rot.yaw + yaw_off, 0.0};
    const Quat hmd_q = q_from_rot(hmd_rot);
    const Quat body_q = q_from_rot(Rot{0.0, hmd_rot.yaw, 0.0});
    const Quat cam_q = q_from_rot(cam_rot);

    out.hmd = HandPose{cam_loc, hmd_q, true};

    Vec3 off_l{38.0, -22.0, -25.0};
    Vec3 off_r{38.0,  22.0, -25.0};
    Rot  rot_l{0.0, hmd_rot.yaw + 8.0, 0.0};
    Rot  rot_r{0.0, hmd_rot.yaw - 8.0, 0.0};
    bool pitch_follow_r = false;

    const double breathe = std::sin(t * 1.4) * 1.5;

    switch (cfg.preset) {
        case VirtualPosePreset::Neutral:
            off_l.z += breathe;
            off_r.z += breathe;
            break;

        case VirtualPosePreset::AimForward:
            off_l = Vec3{34.0, -20.0, -24.0 + breathe * 0.5};
            off_r = Vec3{46.0,  14.0, -12.0};
            rot_r = Rot{cam_rot.pitch, cam_rot.yaw, 0.0};
            pitch_follow_r = true;
            break;

        case VirtualPosePreset::ReachInteract:
            off_l = Vec3{40.0, -22.0, -22.0};
            off_r = Vec3{56.0,  12.0, -14.0};
            rot_r = Rot{cam_rot.pitch, cam_rot.yaw, 0.0};
            pitch_follow_r = true;
            break;

        case VirtualPosePreset::ChestSocket:
            off_l = Vec3{16.0, -4.0, -34.0};
            off_r = Vec3{38.0, 22.0, -24.0 + breathe};
            rot_l = Rot{-25.0, hmd_rot.yaw + 45.0, 0.0};
            break;

        case VirtualPosePreset::ShoulderStow:
            off_l = Vec3{38.0, -22.0, -25.0 + breathe};
            off_r = Vec3{-18.0, 22.0, 8.0};
            rot_r = Rot{60.0, hmd_rot.yaw - 90.0, 0.0};
            break;

        case VirtualPosePreset::WaveDemo:
            off_l = Vec3{38.0 + 8.0 * std::cos(t * 1.6),
                         -24.0 + 10.0 * std::sin(t * 1.6),
                         -18.0 + 12.0 * std::sin(t * 3.2)};
            off_r = Vec3{40.0 + 8.0 * std::sin(t * 1.6),
                          24.0 + 10.0 * std::cos(t * 1.6),
                         -16.0 + 12.0 * std::sin(t * 2.7)};
            rot_l = Rot{20.0 * std::sin(t * 2.2), hmd_rot.yaw + 15.0 * std::cos(t * 1.6), 25.0 * std::sin(t * 1.6)};
            rot_r = Rot{20.0 * std::cos(t * 2.2), hmd_rot.yaw - 15.0 * std::sin(t * 1.6), -25.0 * std::cos(t * 1.6)};
            break;

        case VirtualPosePreset::HipRight:
            off_l = Vec3{38.0, -22.0, -25.0 + breathe};
            off_r = Vec3{-2.0,  24.0, -66.0};
            rot_r = Rot{-55.0, hmd_rot.yaw, 0.0};
            break;

        case VirtualPosePreset::HipLeft:
            off_l = Vec3{-2.0, -24.0, -66.0};
            off_r = Vec3{38.0,  22.0, -25.0 + breathe};
            rot_l = Rot{-55.0, hmd_rot.yaw, 0.0};
            break;

        case VirtualPosePreset::ChestLeft:
            off_l = Vec3{38.0, -22.0, -25.0 + breathe};
            off_r = Vec3{10.0, -20.0, -22.0};
            rot_r = Rot{-15.0, hmd_rot.yaw - 55.0, 0.0};
            break;

        case VirtualPosePreset::TempleRight:
            off_l = Vec3{38.0, -22.0, -25.0 + breathe};
            off_r = Vec3{2.0,   17.0,   1.0};
            rot_r = Rot{25.0, hmd_rot.yaw + 35.0, 0.0};
            break;

        case VirtualPosePreset::WristLeft: {
            off_l = Vec3{32.0, -14.0, -20.0};
            rot_l = Rot{10.0, hmd_rot.yaw + 45.0, 45.0};
            const Vec3 fwd_l = q_forward(q_from_rot(Rot{10.0, 45.0, 45.0}));
            off_r = off_l - fwd_l * 8.0;
            rot_r = Rot{-10.0, hmd_rot.yaw - 35.0, 0.0};
            break;
        }
    }

    const Vec3 pos_l = cam_loc + q_rotate(body_q, off_l);
    const Vec3 pos_r = cam_loc + q_rotate(pitch_follow_r ? cam_q : body_q, off_r);

    out.hands[0] = HandPose{pos_l, q_from_rot(rot_l), true};
    out.hands[1] = HandPose{pos_r, q_from_rot(rot_r), true};
    out.aim_hands[0] = out.hands[0];
    out.aim_hands[1] = out.hands[1];
    return out;
}

} // namespace cvr::rig
