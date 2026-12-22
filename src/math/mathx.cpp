#include "mathx.hpp"

#include <algorithm>

namespace cvr::mathx {
namespace {

constexpr double kTiny = 1e-300;

double max_abs(Vec3 v) {
    return std::max(std::fabs(v.x), std::max(std::fabs(v.y), std::fabs(v.z)));
}

Quat q_add(Quat a, Quat b) { return Quat{a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }

} // namespace

// ---------------------------------------------------------------- scalars / units

double clampd(double v, double lo, double hi) {
    if (!std::isfinite(v)) return lo;
    if (hi < lo) std::swap(lo, hi);
    return v < lo ? lo : (v > hi ? hi : v);
}

double clamp01(double v) { return clampd(v, 0.0, 1.0); }

double wrap_degrees(double deg) {
    if (!std::isfinite(deg)) return 0.0;
    double r = std::fmod(deg, 360.0);
    if (r <= -180.0) r += 360.0;
    if (r > 180.0) r -= 360.0;
    return r;
}

bool ue_to_metres_ok(double ue) { return std::isfinite(ue) && std::fabs(ue) < kMaxCoordUe; }

double ue_to_metres(double ue) { return ue_to_metres_ok(ue) ? ue / kUePerMetre : 0.0; }
double metres_to_ue(double m) { return ue_to_metres_ok(m) ? m * kUePerMetre : 0.0; }

Vec3 ue_to_metres(Vec3 v) {
    if (!is_sane(v)) return Vec3{};
    return Vec3{v.x / kUePerMetre, v.y / kUePerMetre, v.z / kUePerMetre};
}

Vec3 metres_to_ue(Vec3 v) {
    if (!is_sane(v)) return Vec3{};
    return Vec3{v.x * kUePerMetre, v.y * kUePerMetre, v.z * kUePerMetre};
}

bool is_sane(Vec3 v) {
    return is_finite(v) && max_abs(v) < kMaxCoordUe;
}

bool is_sane(Rot r) { return is_finite(r) && std::fabs(r.pitch) < 1.0e6 && std::fabs(r.yaw) < 1.0e6 && std::fabs(r.roll) < 1.0e6; }

bool is_sane(Quat q) {
    if (!is_finite(q)) return false;
    const double m = std::max(std::fabs(q.x), std::max(std::fabs(q.y), std::max(std::fabs(q.z), std::fabs(q.w))));
    return m < 1.0e6;
}

bool is_sane(const HandPose& h) { return is_sane(h.pos) && is_sane(h.rot); }

// ------------------------------------------------------------------------- Vec3

double length_sq(Vec3 v) { return dot(v, v); }

double distance(Vec3 a, Vec3 b) {
    if (!is_sane(a) || !is_sane(b)) return 0.0;
    return std::sqrt(length_sq(a - b));
}

Vec3 lerp(Vec3 a, Vec3 b, double t) {
    if (!is_sane(a) || !is_sane(b)) return Vec3{};
    const double s = clamp01(t);
    return Vec3{a.x + (b.x - a.x) * s, a.y + (b.y - a.y) * s, a.z + (b.z - a.z) * s};
}

Vec3 clamp_length(Vec3 v, double max_len_ue) {
    if (!is_sane(v)) return Vec3{};
    const double m = max_abs(v);
    if (m < kTiny) return Vec3{};
    const Vec3 s = v * (1.0 / m);                 // pre-scale so the dot cannot overflow
    const double l = std::sqrt(dot(s, s)) * m;    // true length
    const double cap = std::isfinite(max_len_ue) ? std::max(0.0, max_len_ue) : 0.0;
    if (!std::isfinite(l) || l <= cap) return v;
    if (cap <= 0.0) return Vec3{};
    return v * (cap / l);
}

Vec3 safe_normalized(Vec3 v, Vec3 fallback) {
    if (!is_sane(fallback)) fallback = Vec3{1.0, 0.0, 0.0};
    if (!is_sane(v)) return fallback;
    const double m = max_abs(v);
    if (m < kTiny) return fallback;
    const Vec3 s = v * (1.0 / m);
    const double l = std::sqrt(dot(s, s));
    if (!(l > 1e-12) || !std::isfinite(l)) return fallback;
    return s * (1.0 / l);
}

double angle_between_rad(Vec3 a, Vec3 b) {
    const Vec3 u = safe_normalized(a, Vec3{0.0, 0.0, 0.0});
    const Vec3 w = safe_normalized(b, Vec3{0.0, 0.0, 0.0});
    if (length_sq(u) < 0.5 || length_sq(w) < 0.5) return 0.0;
    return std::acos(clampd(dot(u, w), -1.0, 1.0));
}

double angle_between_deg(Vec3 a, Vec3 b) { return angle_between_rad(a, b) * kRadToDeg; }

Vec3 rotate_toward(Vec3 from, Vec3 to, double max_step_rad) {
    const Vec3 a = safe_normalized(from, Vec3{1.0, 0.0, 0.0});
    const Vec3 b = safe_normalized(to, a);
    const double step = std::isfinite(max_step_rad) ? std::max(0.0, max_step_rad) : 0.0;
    const double ang = std::acos(clampd(dot(a, b), -1.0, 1.0));
    if (!(ang > 1e-12) || step <= 0.0) return a;
    if (step >= ang) return b;

    Vec3 axis = cross(a, b);
    double axis_len = std::sqrt(length_sq(axis));
    if (!(axis_len > 1e-9)) {
        // Antiparallel: any perpendicular axis is valid; pick one deterministically.
        const Vec3 ref = (std::fabs(a.x) < 0.9) ? Vec3{1.0, 0.0, 0.0} : Vec3{0.0, 1.0, 0.0};
        axis = cross(a, ref);
        axis_len = std::sqrt(length_sq(axis));
        if (!(axis_len > 1e-9)) return a;
    }
    axis = axis * (1.0 / axis_len);
    const Vec3 out = q_rotate(q_from_axis_angle(axis, step), a);
    return safe_normalized(out, a);
}

// ------------------------------------------------------------------------- Quat

Quat q_identity() { return Quat{0.0, 0.0, 0.0, 1.0}; }

Quat q_scale(Quat q, double s) {
    if (!std::isfinite(s) || !is_finite(q)) return q_identity();
    return Quat{q.x * s, q.y * s, q.z * s, q.w * s};
}

Quat q_normalized(Quat q) {
    if (!is_finite(q)) return q_identity();
    const double m = std::max(std::fabs(q.x), std::max(std::fabs(q.y), std::max(std::fabs(q.z), std::fabs(q.w))));
    if (!(m > kTiny)) return q_identity();
    Quat s = q_scale(q, 1.0 / m);  // components now <= 1, dot cannot overflow
    const double n = std::sqrt(q_dot(s, s));
    if (!(n > 1e-12) || !std::isfinite(n)) return q_identity();
    return q_scale(s, 1.0 / n);
}

Quat q_mul(Quat a, Quat b) {
    const Quat p = q_normalized(a);
    const Quat r = q_normalized(b);
    return q_normalized(Quat{
        p.w * r.x + p.x * r.w + p.y * r.z - p.z * r.y,
        p.w * r.y - p.x * r.z + p.y * r.w + p.z * r.x,
        p.w * r.z + p.x * r.y - p.y * r.x + p.z * r.w,
        p.w * r.w - p.x * r.x - p.y * r.y - p.z * r.z});
}

Quat q_conjugate(Quat q) {
    if (!is_finite(q)) return q_identity();
    return Quat{-q.x, -q.y, -q.z, q.w};
}

Quat q_inverse(Quat q) {
    const Quat n = q_normalized(q);
    return q_conjugate(n);
}

double q_dot(Quat a, Quat b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }

Vec3 q_rotate(Quat q, Vec3 v) {
    if (!is_sane(v)) return Vec3{};
    const Quat n = q_normalized(q);
    const Vec3 u{n.x, n.y, n.z};
    const Vec3 t = cross(u, v) * 2.0;
    const Vec3 out = v + t * n.w + cross(u, t);
    return is_finite(out) ? out : Vec3{};
}

Quat q_from_axis_angle(Vec3 axis, double angle_rad) {
    if (!std::isfinite(angle_rad)) return q_identity();
    const Vec3 a = safe_normalized(axis, Vec3{0.0, 0.0, 0.0});
    if (length_sq(a) < 0.5) return q_identity();
    const double h = angle_rad * 0.5;
    const double s = std::sin(h);
    return q_normalized(Quat{a.x * s, a.y * s, a.z * s, std::cos(h)});
}

Quat q_slerp(Quat a, Quat b, double t) {
    const Quat qa = q_normalized(a);
    Quat qb = q_normalized(b);
    const double s = clamp01(t);
    double d = q_dot(qa, qb);
    if (d < 0.0) {
        qb = q_scale(qb, -1.0);
        d = -d;
    }
    if (d > 0.9995) return q_normalized(q_add(q_scale(qa, 1.0 - s), q_scale(qb, s)));
    d = clampd(d, -1.0, 1.0);
    const double th = std::acos(d);
    const double sn = std::sin(th);
    if (!(std::fabs(sn) > 1e-12)) return qa;
    const double wa = std::sin((1.0 - s) * th) / sn;
    const double wb = std::sin(s * th) / sn;
    return q_normalized(q_add(q_scale(qa, wa), q_scale(qb, wb)));
}

double q_angle_deg(Quat a, Quat b) {
    const double d = std::fabs(q_dot(q_normalized(a), q_normalized(b)));
    return 2.0 * std::acos(clampd(d, 0.0, 1.0)) * kRadToDeg;
}

Quat q_from_rot(Rot r) {
    if (!is_finite(r)) return q_identity();
    const double p = r.pitch * kDegToRad * 0.5;
    const double y = r.yaw * kDegToRad * 0.5;
    const double o = r.roll * kDegToRad * 0.5;
    const double sp = std::sin(p), cp = std::cos(p);
    const double sy = std::sin(y), cy = std::cos(y);
    const double sr = std::sin(o), cr = std::cos(o);
    // UE FRotator::Quaternion().
    return q_normalized(Quat{
        cr * sp * sy - sr * cp * cy,
        -cr * sp * cy - sr * cp * sy,
        cr * cp * sy - sr * sp * cy,
        cr * cp * cy + sr * sp * sy});
}

Rot q_to_rot(Quat q) {
    const Vec3 f = q_forward(q);
    const double pitch = std::asin(clampd(f.z, -1.0, 1.0)) * kRadToDeg;
    const double yaw = std::atan2(f.y, f.x) * kRadToDeg;
    const Vec3 r = q_right(q);
    const double yr = yaw * kDegToRad;
    const Vec3 right0{-std::sin(yr), std::cos(yr), 0.0};
    const Vec3 up0 = cross(f, right0);
    const double roll = std::atan2(-dot(r, up0), dot(r, right0)) * kRadToDeg;
    const Rot out{pitch, yaw, roll};
    return is_finite(out) ? out : Rot{};
}

Vec3 q_forward(Quat q) { return q_rotate(q, Vec3{1.0, 0.0, 0.0}); }
Vec3 q_right(Quat q) { return q_rotate(q, Vec3{0.0, 1.0, 0.0}); }
Vec3 q_up(Quat q) { return q_rotate(q, Vec3{0.0, 0.0, 1.0}); }

Rot rot_from_forward(Vec3 forward) {
    const Vec3 f = safe_normalized(forward, Vec3{1.0, 0.0, 0.0});
    const double pitch = std::asin(clampd(f.z, -1.0, 1.0)) * kRadToDeg;
    const double yaw = std::atan2(f.y, f.x) * kRadToDeg;
    const Rot out{pitch, yaw, 0.0};
    return is_finite(out) ? out : Rot{};
}

// ------------------------------------------------------------------ OpenXR -> UE

Vec3 openxr_pos_to_ue(double x, double y, double z, double world_to_meters) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(world_to_meters)) {
        return Vec3{};
    }
    const double s = world_to_meters > 0.0 ? world_to_meters : kUePerMetre;
    const Vec3 out{-z * s, x * s, y * s};
    return is_sane(out) ? out : Vec3{};
}

Quat openxr_quat_to_ue(double x, double y, double z, double w) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(w)) {
        return q_identity();
    }
    // Basis change M maps (x, y, z) -> (-z, x, y) with det(M) = -1 (reflection).
    // Axial/rotation vector maps as -(M * v) = (z, -x, -y); w unchanged.
    return q_normalized(Quat{z, -x, -y, w});
}

HandPose anchor_vr_device(const Vec3& hmd_world_pos, const Quat& hmd_world_q,
                          const Vec3& hmd_track_ue, const Quat& hmd_track_q,
                          const Vec3& dev_track_ue, const Quat& dev_track_q) {
    HandPose h;
    if (!is_sane(hmd_world_pos) || !is_sane(hmd_world_q) ||
        !is_sane(hmd_track_ue) || !is_sane(hmd_track_q) ||
        !is_sane(dev_track_ue) || !is_sane(dev_track_q)) {
        return h;
    }
    const Quat base_q = q_mul(hmd_world_q, q_inverse(hmd_track_q));
    const Vec3 rel = dev_track_ue - hmd_track_ue;
    h.pos = hmd_world_pos + q_rotate(base_q, rel);
    h.rot = q_normalized(q_mul(base_q, dev_track_q));
    h.valid = is_sane(h.pos) && is_sane(h.rot) && length(rel) < 350.0;
    return h;
}

} // namespace cvr::mathx
