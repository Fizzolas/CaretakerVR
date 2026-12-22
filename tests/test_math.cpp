// test_math.cpp - standalone checks for src/math/mathx.*. Plain asserts, own main.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

#include "../src/math/mathx.hpp"

using namespace cvr;
using namespace cvr::mathx;

static int g_checks = 0;
static int g_fails  = 0;

static void check(bool cond, const char* what, int line) {
    ++g_checks;
    if (!cond) {
        ++g_fails;
        std::printf("  FAIL  line %-4d  %s\n", line, what);
    }
}

static void check_near(double a, double b, double eps, const char* what, int line) {
    ++g_checks;
    if (!(std::fabs(a - b) <= eps)) {
        ++g_fails;
        std::printf("  FAIL  line %-4d  %s  (%.12g vs %.12g, eps %.3g)\n", line, what, a, b, eps);
    }
}

#define CHECK(x)              check((x), #x, __LINE__)
#define NEAR(a, b, eps)       check_near((a), (b), (eps), #a " ~ " #b, __LINE__)

// Quaternion equality without the acos resolution floor: min(|a-b|, |a+b|) per component.
static bool quat_close(Quat a, Quat b, double eps) {
    const double d1 = std::max(std::fabs(a.x - b.x), std::max(std::fabs(a.y - b.y),
                      std::max(std::fabs(a.z - b.z), std::fabs(a.w - b.w))));
    const double d2 = std::max(std::fabs(a.x + b.x), std::max(std::fabs(a.y + b.y),
                      std::max(std::fabs(a.z + b.z), std::fabs(a.w + b.w))));
    return std::min(d1, d2) <= eps;
}
#define CHECK_QUAT(a, b, eps) check(quat_close((a), (b), (eps)), #a " == " #b, __LINE__)
#define CHECK_ROT(a, b, deg)  check(q_angle_deg((a), (b)) <= (deg), #a " ~ " #b, __LINE__)

static bool all_finite(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
static bool all_finite_q(Quat q) { return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w); }
static bool unit(Vec3 v) { return std::fabs(length(v) - 1.0) <= 1e-9; }

static void test_vec() {
    const Vec3 a{1, 2, 3}, b{-4, 5, 0.5};
    NEAR(dot(a, b), 1 * -4 + 2 * 5 + 3 * 0.5, 1e-12);
    const Vec3 c = cross(Vec3{1, 0, 0}, Vec3{0, 1, 0});
    NEAR(distance(c, Vec3{0, 0, 1}), 0.0, 1e-12);
    NEAR(length(Vec3{3, 4, 0}), 5.0, 1e-12);
    NEAR(length_sq(Vec3{3, 4, 0}), 25.0, 1e-12);
    NEAR(distance(a, b), std::sqrt(25.0 + 9.0 + 6.25), 1e-12);

    NEAR(distance(lerp(Vec3{0, 0, 0}, Vec3{10, 0, 0}, 0.25), Vec3{2.5, 0, 0}), 0.0, 1e-12);
    NEAR(distance(lerp(a, b, -3.0), a), 0.0, 1e-12);  // t clamps

    NEAR(length(clamp_length(Vec3{300, 400, 0}, 50.0)), 50.0, 1e-9);
    NEAR(distance(clamp_length(Vec3{1, 1, 0}, 50.0), Vec3{1, 1, 0}), 0.0, 1e-12);  // never grows

    CHECK(unit(safe_normalized(Vec3{0, 0, 0})));
    CHECK(unit(safe_normalized(Vec3{NAN, 1, 2})));
    NEAR(angle_between_deg(Vec3{1, 0, 0}, Vec3{0, 1, 0}), 90.0, 1e-9);
    NEAR(angle_between_deg(Vec3{1, 0, 0}, Vec3{1, 0, 0}), 0.0, 1e-9);
    NEAR(angle_between_deg(Vec3{1, 0, 0}, Vec3{-1, 0, 0}), 180.0, 1e-9);
    NEAR(angle_between_deg(Vec3{0, 0, 0}, Vec3{1, 0, 0}), 0.0, 1e-12);

    // rotate_toward never overshoots and never leaves the unit sphere.
    const Vec3 from{1, 0, 0}, to{0, 1, 0};
    const Vec3 mid = rotate_toward(from, to, 0.2);
    CHECK(unit(mid));
    NEAR(angle_between_rad(mid, from), 0.2, 1e-12);
    NEAR(angle_between_rad(mid, to), kPi / 2 - 0.2, 1e-9);
    CHECK(unit(rotate_toward(from, to, 10.0)));  // clamped to the target
    NEAR(angle_between_rad(rotate_toward(from, to, 10.0), to), 0.0, 1e-12);
    // Antiparallel must not divide by zero.
    const Vec3 anti = rotate_toward(from, Vec3{-1, 0, 0}, 0.5);
    CHECK(all_finite(anti));
    NEAR(angle_between_rad(anti, from), 0.5, 1e-9);
}

static void test_units() {
    NEAR(ue_to_metres(100.0), 1.0, 1e-12);
    NEAR(metres_to_ue(1.0), 100.0, 1e-12);
    NEAR(metres_to_ue(ue_to_metres(37.5)), 37.5, 1e-12);
    const Vec3 v = ue_to_metres(Vec3{100, -250, 0});
    NEAR(distance(v, Vec3{1.0, -2.5, 0.0}), 0.0, 1e-12);
    NEAR(distance(metres_to_ue(v), Vec3{100, -250, 0}), 0.0, 1e-9);
    // Garbage collapses to zero rather than exploding.
    NEAR(distance(ue_to_metres(Vec3{NAN, 0, 0}), Vec3{}), 0.0, 1e-12);
    NEAR(ue_to_metres(INFINITY), 0.0, 1e-12);
}

static void test_rot_quat() {
    const double pitches[] = {-89, -80, -45, -20, 0, 15, 44, 89};
    const double yaws[]    = {-180, -135, -91, -45, 0, 37, 90, 179};
    const double rolls[]   = {-180, -90, -33, 0, 22, 90, 144, 180};

    for (double p : pitches) {
        for (double y : yaws) {
            for (double r : rolls) {
                const Rot in{p, y, r};
                const Quat q = q_from_rot(in);
                CHECK(all_finite_q(q));
                NEAR(std::fabs(std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w) - 1.0), 0.0, 1e-12);

                const Rot out = q_to_rot(q);
                CHECK(std::isfinite(out.pitch) && std::isfinite(out.yaw) && std::isfinite(out.roll));
                CHECK_QUAT(q_from_rot(out), q, 1e-9);

                if (std::fabs(p) < 88.0) {  // away from gimbal lock the angles are unambiguous
                    NEAR(wrap_degrees(out.pitch - p), 0.0, 1e-6);
                    NEAR(wrap_degrees(out.yaw - y), 0.0, 1e-6);
                    NEAR(wrap_degrees(out.roll - r), 0.0, 1e-6);
                }
            }
        }
    }

    // UE forward vector convention: pitch/yaw set it, roll does not.
    for (double p : {-70.0, -15.0, 0.0, 25.0, 80.0}) {
        for (double y : {-150.0, -30.0, 0.0, 60.0, 170.0}) {
            const Quat q = q_from_rot(Rot{p, y, 0.0});
            const double pr = p * kDegToRad, yr = y * kDegToRad;
            const Vec3 expect{std::cos(pr) * std::cos(yr), std::cos(pr) * std::sin(yr), std::sin(pr)};
            NEAR(distance(q_forward(q), expect), 0.0, 1e-9);
            CHECK(unit(q_right(q)));
            CHECK(unit(q_up(q)));
            NEAR(dot(q_forward(q), q_right(q)), 0.0, 1e-12);
            NEAR(dot(q_forward(q), q_up(q)), 0.0, 1e-12);
        }
    }

    // Gimbal lock: pitch +-90 still yields the right forward and round-trips.
    for (double p : {-90.0, 90.0}) {
        const Quat q = q_from_rot(Rot{p, 33.0, -12.0});
        CHECK_QUAT(q_from_rot(q_to_rot(q)), q, 1e-9);
        NEAR(std::fabs(q_forward(q).z - (p > 0 ? 1.0 : -1.0)), 0.0, 1e-12);
    }

    // Multiply applies the right-hand rotation first.
    const Quat a = q_from_rot(Rot{25, 40, -15});
    const Quat b = q_from_rot(Rot{-10, 130, 60});
    const Vec3 v{3, -2, 7};
    NEAR(distance(q_rotate(q_mul(a, b), v), q_rotate(a, q_rotate(b, v))), 0.0, 1e-9);

    // Inverse round-trips, and rotation preserves length.
    CHECK_QUAT(q_mul(a, q_inverse(a)), q_identity(), 1e-12);
    NEAR(length(q_rotate(a, v)), length(v), 1e-12);

    // Axis-angle in UE space: +90 about Z sends +X to +Y.
    const Quat z90 = q_from_axis_angle(Vec3{0, 0, 1}, kPi / 2);
    NEAR(distance(q_forward(z90), Vec3{0, 1, 0}), 0.0, 1e-12);
    CHECK_QUAT(q_from_axis_angle(Vec3{0, 0, 0}, 1.0), q_identity(), 1e-15);

    // q_angle_deg is 0..180 and sign-agnostic.
    NEAR(q_angle_deg(q_identity(), q_from_rot(Rot{0, 90, 0})), 90.0, 1e-9);
    NEAR(q_angle_deg(q_from_rot(Rot{0, 179, 0}), q_from_rot(Rot{0, -179, 0})), 2.0, 1e-9);
    NEAR(q_angle_deg(a, q_scale(a, -2.0)), 0.0, 1e-9);
}

static void test_slerp() {
    const Quat id = q_identity();
    const Quat z90 = q_from_rot(Rot{0, 90, 0});
    CHECK_QUAT(q_slerp(id, z90, 0.0), id, 1e-12);
    CHECK_QUAT(q_slerp(id, z90, 1.0), z90, 1e-12);
    CHECK_QUAT(q_slerp(id, z90, -4.0), id, 1e-12);   // t clamps
    CHECK_QUAT(q_slerp(id, z90, 4.0), z90, 1e-12);

    const Quat half = q_slerp(id, z90, 0.5);
    NEAR(distance(q_forward(half), Vec3{std::sqrt(0.5), std::sqrt(0.5), 0}), 0.0, 1e-9);

    // Shortest arc: 270 deg is the same rotation as -90, so halfway is -45.
    const Quat z270 = q_from_rot(Rot{0, 270, 0});
    const Quat h2 = q_slerp(id, z270, 0.5);
    NEAR(distance(q_forward(h2), Vec3{std::cos(-kPi / 4), std::sin(-kPi / 4), 0}), 0.0, 1e-9);

    // Monotone angle growth.
    double prev = -1.0;
    for (int i = 0; i <= 20; ++i) {
        const double ang = q_angle_deg(id, q_slerp(id, q_from_rot(Rot{10, 120, -30}), i / 20.0));
        CHECK(ang + 1e-9 >= prev);
        prev = ang;
    }
}

static void test_garbage() {
    const double bad[] = {NAN, INFINITY, -INFINITY, 0.0, -0.0, 1e308, -1e308, 1e-320, 1e13};
    for (double g : bad) {
        CHECK(std::isfinite(clampd(g, -1.0, 1.0)));
        CHECK(std::isfinite(clamp01(g)));
        CHECK(std::isfinite(wrap_degrees(g)));
        CHECK(std::isfinite(ue_to_metres(g)));
        CHECK(std::isfinite(metres_to_ue(g)));
        CHECK(std::isfinite(q_angle_deg(Quat{g, g, g, g}, Quat{1, 0, 0, 0})));

        const Vec3 v{g, g, g};
        CHECK(all_finite(ue_to_metres(v)));
        CHECK(all_finite(metres_to_ue(v)));
        CHECK(all_finite(lerp(v, Vec3{1, 2, 3}, g)));
        CHECK(all_finite(clamp_length(v, g)));
        CHECK(all_finite(safe_normalized(v)));
        CHECK(unit(safe_normalized(v)));
        CHECK(std::isfinite(angle_between_deg(v, Vec3{1, 0, 0})));
        CHECK(all_finite(rotate_toward(v, Vec3{0, 1, 0}, g)));
        CHECK(all_finite(rotate_toward(Vec3{0, 1, 0}, v, g)));
        CHECK(std::isfinite(distance(v, Vec3{1, 2, 3})));

        const Quat q{g, g, g, g};
        CHECK(all_finite_q(q_normalized(q)));
        CHECK(all_finite_q(q_mul(q, q)));
        CHECK(all_finite_q(q_inverse(q)));
        CHECK(all_finite_q(q_from_axis_angle(v, g)));
        CHECK(all_finite_q(q_slerp(q, q_identity(), g)));
        CHECK(all_finite_q(q_from_rot(Rot{g, g, g})));
        CHECK(std::isfinite(q_to_rot(q).pitch));
        CHECK(std::isfinite(q_to_rot(q).yaw));
        CHECK(std::isfinite(q_to_rot(q).roll));
        CHECK(all_finite(q_rotate(q, Vec3{1, 0, 0})));
        CHECK(all_finite(q_forward(q)));
        CHECK(all_finite(q_right(q)));
        CHECK(all_finite(q_up(q)));
        CHECK(std::isfinite(rot_from_forward(v).yaw));

        HandPose hp;
        hp.pos   = v;
        hp.rot   = q;
        hp.valid = true;
        CHECK(is_sane(hp) == (std::isfinite(g) && std::fabs(g) < kMaxCoordUe));
    }

    // Zero quaternion must not normalise into NaN.
    CHECK_QUAT(q_normalized(Quat{0, 0, 0, 0}), q_identity(), 1e-15);
    CHECK(is_sane(HandPose{}));
    CHECK(is_sane(Vec3{1, 2, 3}));
    CHECK(!is_sane(Vec3{NAN, 0, 0}));
    CHECK(!is_sane(Quat{0, 0, 0, NAN}));
}

static void test_openxr_ue() {
    auto near_vec = [](Vec3 u, Vec3 v, double eps) {
        return std::fabs(u.x - v.x) <= eps && std::fabs(u.y - v.y) <= eps && std::fabs(u.z - v.z) <= eps;
    };
    // Axis mapping: OpenXR (+X right, +Y up, -Z forward) -> UE (+X forward, +Y right, +Z up) cm.
    CHECK(near_vec(openxr_pos_to_ue(0, 0, -1), Vec3{100, 0, 0}, 1e-9));
    CHECK(near_vec(openxr_pos_to_ue(1, 0, 0),  Vec3{0, 100, 0}, 1e-9));
    CHECK(near_vec(openxr_pos_to_ue(0, 1, 0),  Vec3{0, 0, 100}, 1e-9));
    CHECK(near_vec(openxr_pos_to_ue(0, 0, -0.5, 50.0), Vec3{25, 0, 0}, 1e-9));

    const double s = std::sqrt(0.5);
    // OpenXR turn right: -90 deg about +Y => (0, -s, 0, s) -> UE yaw +90
    const Rot yaw_r = q_to_rot(openxr_quat_to_ue(0, -s, 0, s));
    CHECK(std::fabs(yaw_r.pitch) < 1e-5 && std::fabs(yaw_r.yaw - 90.0) < 1e-5 && std::fabs(yaw_r.roll) < 1e-5);
    // OpenXR pitch up: +90 deg about +X => (s, 0, 0, s) -> UE pitch +90
    const Rot pitch_u = q_to_rot(openxr_quat_to_ue(s, 0, 0, s));
    CHECK(std::fabs(pitch_u.pitch - 90.0) < 1e-5);
    // OpenXR roll right: -90 deg about +Z => (0, 0, -s, s) -> UE roll +90
    const Rot roll_r = q_to_rot(openxr_quat_to_ue(0, 0, -s, s));
    CHECK(std::fabs(roll_r.pitch) < 1e-5 && std::fabs(roll_r.yaw) < 1e-5 && std::fabs(roll_r.roll - 90.0) < 1e-5);

    // Anchor invariance: a stationary hand in room space stays at the same UE world
    // position and orientation when the HMD rotates in both tracking and world space.
    const Vec3 hmd_world_pos{500, 200, 170};
    const Quat world_base = q_from_rot(Rot{0, 35, 0}); // player body faces 35 deg yaw
    const Vec3 dev_track_ue = openxr_pos_to_ue(0.25, -0.3, -0.45);
    const Quat dev_track_q  = openxr_quat_to_ue(0, -s, 0, s);

    // Pose A: HMD faces forward in tracking space
    const Quat hmd_t0 = q_identity();
    const Quat hmd_w0 = q_mul(world_base, hmd_t0);
    const HandPose a = anchor_vr_device(hmd_world_pos, hmd_w0, Vec3{0, 0, 0}, hmd_t0, dev_track_ue, dev_track_q);
    CHECK(a.valid);

    // Pose B: HMD turned 60 deg right & pitched 20 deg down in tracking space (and therefore world space)
    const Quat hmd_t1 = q_from_rot(Rot{-20, 60, 0});
    const Quat hmd_w1 = q_mul(world_base, hmd_t1);
    const HandPose b = anchor_vr_device(hmd_world_pos, hmd_w1, Vec3{0, 0, 0}, hmd_t1, dev_track_ue, dev_track_q);
    CHECK(b.valid);
    CHECK(near_vec(a.pos, b.pos, 1e-6));
    CHECK(q_angle_deg(a.rot, b.rot) < 1e-6);
}

int main() {
    std::printf("test_math\n");
    test_vec();
    test_units();
    test_rot_quat();
    test_slerp();
    test_garbage();
    test_openxr_ue();
    std::printf("%s  checks=%d  failed=%d\n", g_fails == 0 ? "PASS" : "FAIL", g_checks, g_fails);
    return g_fails == 0 ? 0 : 1;
}
