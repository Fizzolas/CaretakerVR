// CaretakerVR -- pure-logic analytical 2-bone arm IK solver. See ik.hpp.
#include "ik.hpp"

#include <algorithm>
#include <cmath>

namespace cvr::rig {

using namespace cvr::mathx;

Quat q_from_two_vectors(Vec3 from, Vec3 to) {
    if (!is_sane(from) || !is_sane(to)) return q_identity();
    const double lf = length(from);
    const double lt = length(to);
    if (!(lf > 1e-9) || !(lt > 1e-9)) return q_identity();

    const Vec3 a = from * (1.0 / lf);
    const Vec3 b = to * (1.0 / lt);
    const double d = clampd(dot(a, b), -1.0, 1.0);

    if (d > 0.999999) return q_identity();

    if (d < -0.999999) {
        const Vec3 ref = (std::fabs(a.x) < 0.9) ? Vec3{1.0, 0.0, 0.0} : Vec3{0.0, 1.0, 0.0};
        const Vec3 axis = safe_normalized(cross(a, ref), Vec3{0.0, 0.0, 1.0});
        return q_normalized(Quat{axis.x, axis.y, axis.z, 0.0});
    }

    const Vec3 c = cross(a, b);
    const double w = 1.0 + d;
    return q_normalized(Quat{c.x, c.y, c.z, w});
}

Quat q_from_basis(Vec3 x_axis, Vec3 y_axis, Vec3 z_axis) {
    if (!is_sane(x_axis) || !is_sane(y_axis) || !is_sane(z_axis)) return q_identity();
    const Vec3 x = safe_normalized(x_axis, Vec3{1.0, 0.0, 0.0});
    Vec3 z = z_axis - x * dot(z_axis, x);
    if (length(z) < 1e-6) {
        const Vec3 ref = (std::fabs(x.z) < 0.9) ? Vec3{0.0, 0.0, 1.0} : Vec3{0.0, 1.0, 0.0};
        z = ref - x * dot(ref, x);
    }
    z = safe_normalized(z, Vec3{0.0, 0.0, 1.0});
    Vec3 y = cross(z, x);
    // Preserve handedness matching supplied y_axis if finite and aligned, otherwise right-handed cross(z, x).
    if (length(y) < 1e-6) return q_identity();
    y = safe_normalized(y, Vec3{0.0, 1.0, 0.0});
    z = safe_normalized(cross(x, y), z);

    const double m00 = x.x, m01 = y.x, m02 = z.x;
    const double m10 = x.y, m11 = y.y, m12 = z.y;
    const double m20 = x.z, m21 = y.z, m22 = z.z;
    const double tr = m00 + m11 + m22;

    Quat q;
    if (tr > 0.0) {
        const double s = std::sqrt(tr + 1.0) * 2.0;
        q.w = 0.25 * s;
        q.x = (m21 - m12) / s;
        q.y = (m02 - m20) / s;
        q.z = (m10 - m01) / s;
    } else if (m00 > m11 && m00 > m22) {
        const double s = std::sqrt(1.0 + m00 - m11 - m22) * 2.0;
        q.w = (m21 - m12) / s;
        q.x = 0.25 * s;
        q.y = (m01 + m10) / s;
        q.z = (m02 + m20) / s;
    } else if (m11 > m22) {
        const double s = std::sqrt(1.0 + m11 - m00 - m22) * 2.0;
        q.w = (m02 - m20) / s;
        q.x = (m01 + m10) / s;
        q.y = 0.25 * s;
        q.z = (m12 + m21) / s;
    } else {
        const double s = std::sqrt(1.0 + m22 - m00 - m11) * 2.0;
        q.w = (m10 - m01) / s;
        q.x = (m02 + m20) / s;
        q.y = (m12 + m21) / s;
        q.z = 0.25 * s;
    }
    return q_normalized(q);
}

Quat compute_hand_mesh_frame(const Vec3& hand_pos, const Quat& hand_rot,
                             const Vec3& middle_pos, const Vec3& index_pos,
                             const Vec3& pinky_pos, bool* ok) {
    if (ok) *ok = false;
    if (!is_sane(hand_pos) || !is_sane(hand_rot) ||
        !is_sane(middle_pos) || !is_sane(index_pos) || !is_sane(pinky_pos)) {
        return q_identity();
    }

    const Vec3 fwd_w = middle_pos - hand_pos;
    const Vec3 up_w  = index_pos - pinky_pos;
    if (length(fwd_w) < 1e-3 || length(up_w) < 1e-3) {
        return q_identity();
    }

    const Quat hand_inv = q_inverse(hand_rot);
    const Vec3 x_local = safe_normalized(q_rotate(hand_inv, fwd_w), Vec3{0.0, 0.0, 0.0});
    const Vec3 z_approx = q_rotate(hand_inv, up_w);
    const Vec3 y_raw = cross(z_approx, x_local);
    if (length(x_local) < 0.5 || length(y_raw) < 1e-4) {
        return q_identity();
    }

    const Vec3 y_local = safe_normalized(y_raw, Vec3{0.0, 1.0, 0.0});
    const Vec3 z_local = safe_normalized(cross(x_local, y_local), Vec3{0.0, 0.0, 1.0});
    if (ok) *ok = true;
    return q_from_basis(x_local, y_local, z_local);
}

ArmIkOutput solve_two_bone_arm_world(const ArmIkInput& in) {
    ArmIkOutput out;
    if (!is_sane(in.upper_pos) || !is_sane(in.lower_pos) || !is_sane(in.hand_pos) ||
        !is_sane(in.upper_rot) || !is_sane(in.lower_rot) || !is_sane(in.hand_rot) ||
        !is_sane(in.target_pos) || !is_sane(in.target_rot) ||
        !is_sane(in.body_fwd) || !is_sane(in.body_right) || !is_sane(in.body_up)) {
        return out;
    }

    const double l1 = distance(in.upper_pos, in.lower_pos);
    const double l2 = distance(in.lower_pos, in.hand_pos);
    if (!std::isfinite(l1) || !std::isfinite(l2) || l1 < 5.0 || l2 < 5.0) {
        return out;
    }

    const double min_reach = std::fabs(l1 - l2) + 2.0;
    const double max_reach = std::max(min_reach + 0.5, l1 + l2 - 1.0);

    const Vec3 raw_to_target = in.target_pos - in.upper_pos;
    const double raw_dist = length(raw_to_target);
    const Vec3 u = (raw_dist > 1e-6)
        ? (raw_to_target * (1.0 / raw_dist))
        : safe_normalized(in.body_fwd, Vec3{1.0, 0.0, 0.0});

    const double d = clampd(raw_dist, min_reach, max_reach);
    const Vec3 clamped_target = in.upper_pos + u * d;

    const Vec3 body_fwd = safe_normalized(in.body_fwd, Vec3{1.0, 0.0, 0.0});
    const Vec3 body_right = safe_normalized(in.body_right, Vec3{0.0, 1.0, 0.0});
    const Vec3 body_up = safe_normalized(in.body_up, Vec3{0.0, 0.0, 1.0});
    const Vec3 side_out = (in.side == Side::Right) ? body_right : (body_right * -1.0);

    const Vec3 pole = safe_normalized(side_out * 0.65 - body_fwd * 0.55 - body_up * 0.50, side_out);
    Vec3 b_raw = pole - u * dot(pole, u);
    if (length(b_raw) < 1e-4) {
        b_raw = (body_up * -1.0) - u * dot(body_up * -1.0, u);
    }
    if (length(b_raw) < 1e-4) {
        b_raw = side_out - u * dot(side_out, u);
    }
    if (length(b_raw) < 1e-4) {
        const Vec3 ref = (std::fabs(u.z) < 0.9) ? Vec3{0.0, 0.0, 1.0} : Vec3{0.0, 1.0, 0.0};
        b_raw = cross(u, ref);
    }
    const Vec3 b = safe_normalized(b_raw, Vec3{0.0, 0.0, -1.0});

    // Law of cosines for triangle (upper, elbow, clamped_target).
    const double a = (l1 * l1 + d * d - l2 * l2) / (2.0 * d);
    const double h_sq = std::max(0.0, l1 * l1 - a * a);
    const double h = std::sqrt(h_sq);
    const Vec3 elbow_pos = in.upper_pos + u * a + b * h;

    // Axis-agnostic delta rotations in world space.
    const Vec3 anim_upper_dir = safe_normalized(in.lower_pos - in.upper_pos, u);
    const Vec3 solved_upper_dir = safe_normalized(elbow_pos - in.upper_pos, u);
    const Quat dq_upper = q_from_two_vectors(anim_upper_dir, solved_upper_dir);
    const Quat upper_rot = q_normalized(q_mul(dq_upper, in.upper_rot));

    const Vec3 anim_forearm_dir = safe_normalized(in.hand_pos - in.lower_pos, u);
    const Vec3 anim_forearm_rot = safe_normalized(q_rotate(dq_upper, anim_forearm_dir), u);
    const Vec3 solved_forearm_dir = safe_normalized(clamped_target - elbow_pos, u);
    const Quat dq_lower = q_from_two_vectors(anim_forearm_rot, solved_forearm_dir);
    const Quat dq_arm = q_mul(dq_lower, dq_upper);
    const Quat lower_rot = q_normalized(q_mul(dq_arm, in.lower_rot));

    const Quat hand_rot = (in.has_hand_mesh_frame && is_sane(in.hand_mesh_frame))
        ? q_normalized(q_mul(in.target_rot, q_inverse(in.hand_mesh_frame)))
        : q_normalized(q_mul(dq_arm, in.hand_rot));

    if (!is_sane(elbow_pos) || !is_sane(clamped_target) ||
        !is_sane(upper_rot) || !is_sane(lower_rot) || !is_sane(hand_rot)) {
        return out;
    }

    out.valid = true;
    out.upper_pos = in.upper_pos;
    out.lower_pos = elbow_pos;
    out.hand_pos = clamped_target;
    out.upper_rot = upper_rot;
    out.lower_rot = lower_rot;
    out.hand_rot = hand_rot;
    out.upper_len = l1;
    out.lower_len = l2;
    return out;
}

bool is_in_shoulder_stow_zone(const HandPose& hmd, const Vec3& hand_pos) {
    if (!hmd.valid || !is_sane(hmd.pos) || !is_sane(hmd.rot) || !is_sane(hand_pos)) {
        return false;
    }
    const Quat yaw_q = q_from_rot(Rot{0.0, q_to_rot(hmd.rot).yaw, 0.0});
    const Vec3 local = q_rotate(q_inverse(yaw_q), hand_pos - hmd.pos);
    if (!is_sane(local)) return false;
    return local.x <= -8.0 && local.z >= -22.0 && local.z <= 28.0 &&
           std::fabs(local.y) <= 45.0 && length(local) <= 60.0;
}

} // namespace cvr::rig
