// test_rig.cpp - standalone checks for src/rig/*. Plain asserts, own main.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "../src/rig/aim.hpp"
#include "../src/rig/attachment.hpp"
#include "../src/rig/calibration.hpp"
#include "../src/rig/ik.hpp"
#include "../src/rig/body_slots.hpp"
#include "../src/rig/input_router.hpp"
#include "../src/rig/virtual_hmd.hpp"
#include "../src/rig/lumen_vr.hpp"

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

#define CHECK(x)         check((x), #x, __LINE__)
#define NEAR(a, b, eps)  check_near((a), (b), (eps), #a " ~ " #b, __LINE__)

static bool finite_vec(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
static bool finite_q(Quat q) { return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w); }
static bool unit(Vec3 v) { return std::fabs(length(v) - 1.0) <= 1e-9; }

// Quaternion equality without the acos resolution floor (acos(1-eps) amplifies noise).
static bool quat_close(Quat a, Quat b, double eps) {
    const double d1 = std::max(std::fabs(a.x - b.x), std::max(std::fabs(a.y - b.y),
                      std::max(std::fabs(a.z - b.z), std::fabs(a.w - b.w))));
    const double d2 = std::max(std::fabs(a.x + b.x), std::max(std::fabs(a.y + b.y),
                      std::max(std::fabs(a.z + b.z), std::fabs(a.w + b.w))));
    return std::min(d1, d2) <= eps;
}

// Deterministic LCG so every run sees the same "noise".
struct Rng {
    unsigned long long s{0x9E3779B97F4A7C15ull};
    double unit() {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<double>((s >> 11) & 0x1FFFFFFFFFFFFFull) / 9007199254740992.0;
    }
    double sym(double half) { return (unit() * 2.0 - 1.0) * half; }
};

static HandPose make_hand(Vec3 pos, Rot rot) {
    HandPose h;
    h.pos   = pos;
    h.rot   = q_from_rot(rot);
    h.valid = true;
    return h;
}

static AttachOffset make_offset(Vec3 pos, Rot rot) {
    AttachOffset o;
    o.pos   = pos;
    o.rot   = q_from_rot(rot);
    o.valid = true;
    return o;
}

// ------------------------------------------------------------------ attachment

static void test_offset_roundtrip() {
    const HandPose hand = make_hand(Vec3{12, -7, 88}, Rot{12, 95, -20});
    const Vec3 comp_pos{40, 30, 100};
    const Quat comp_rot = q_from_rot(Rot{-5, 10, 70});

    const AttachOffset off = capture_offset(hand, comp_pos, comp_rot);
    CHECK(off.valid);

    // Apply: the offset reproduces the component pose from the hand pose.
    const Vec3 c_pos = apply_offset_pos(hand, off);
    const Quat c_rot = apply_offset_rot(hand, off);
    NEAR(distance(c_pos, comp_pos), 0.0, 1e-6);
    CHECK(quat_close(c_rot, comp_rot, 1e-9));

    // Invert: using the component frame as the reference recovers the hand pose.
    HandPose frame;
    frame.pos   = c_pos;
    frame.rot   = c_rot;
    frame.valid = true;
    const AttachOffset inv = capture_offset(frame, hand.pos, hand.rot);
    CHECK(inv.valid);
    NEAR(distance(apply_offset_pos(frame, inv), hand.pos), 0.0, 1e-6);
    CHECK(quat_close(apply_offset_rot(frame, inv), hand.rot, 1e-9));

    // ... and the same round trip holds on 200 random poses.
    Rng rng;
    for (int i = 0; i < 200; ++i) {
        const HandPose h = make_hand(Vec3{rng.sym(50), rng.sym(50), rng.sym(50)},
                                     Rot{rng.sym(85), rng.sym(180), rng.sym(180)});
        const Vec3 cp{rng.sym(80), rng.sym(80), rng.sym(80)};
        const Quat cr = q_from_rot(Rot{rng.sym(85), rng.sym(180), rng.sym(180)});
        const AttachOffset o = capture_offset(h, cp, cr);
        CHECK(o.valid);
        CHECK(distance(apply_offset_pos(h, o), cp) <= 1e-6);
        CHECK(quat_close(apply_offset_rot(h, o), cr, 1e-9));

        HandPose f;
        f.pos   = apply_offset_pos(h, o);
        f.rot   = apply_offset_rot(h, o);
        f.valid = true;
        const AttachOffset back = capture_offset(f, h.pos, h.rot);
        CHECK(distance(apply_offset_pos(f, back), h.pos) <= 1e-6);
        CHECK(quat_close(apply_offset_rot(f, back), h.rot, 1e-9));
    }

    // Garbage in -> invalid offset out, never NaN.
    const AttachOffset bad = capture_offset(hand, Vec3{NAN, 0, 0}, comp_rot);
    CHECK(!bad.valid);
    NEAR(distance(bad.pos, Vec3{}), 0.0, 1e-12);
    HandPose no_track;
    no_track.pos = {1, 2, 3};
    CHECK(!capture_offset(no_track, comp_pos, comp_rot).valid);
}

static void test_attachment_happy_path() {
    Attachment att;
    const HandPose hand = make_hand(Vec3{0, 0, 80}, Rot{10, 20, 30});
    const Vec3 comp_pos{25, 5, 90};
    const Quat comp_rot = q_from_rot(Rot{0, 0, 45});

    CHECK(att.state(Side::Right) == AttachState::Idle);
    CHECK(att.begin_attach(Side::Right, "HoseAnim", hand, comp_pos, comp_rot, 100.0));
    CHECK(att.state(Side::Right) == AttachState::PendingAttach);
    CHECK(att.state(Side::Left) == AttachState::Idle);  // sides are independent

    Attachment::Action a = att.poll(Side::Right, 100.0);
    CHECK(a.ok());
    CHECK(a.kind == Attachment::Action::Kind::Attach);
    CHECK(a.component == "HoseAnim");
    CHECK(a.attempt == 1);
    CHECK(att.awaiting_result(Side::Right));
    CHECK(att.state(Side::Right) == AttachState::PendingAttach);

    // The emitted offset is the captured one, so the host can attach immediately.
    const AttachOffset expect = capture_offset(hand, comp_pos, comp_rot);
    NEAR(distance(a.offset_pos, expect.pos), 0.0, 1e-6);
    NEAR(wrap_degrees(a.offset_rot.pitch - q_to_rot(expect.rot).pitch), 0.0, 1e-6);

    CHECK(!att.poll(Side::Right, 100.0).ok());  // no duplicate while in flight

    att.on_result(Side::Right, true, 100.0);
    CHECK(att.state(Side::Right) == AttachState::Attached);
    CHECK(!att.poll(Side::Right, 100.5).ok());

    // Stray results are ignored.
    att.on_result(Side::Right, false, 101.0);
    CHECK(att.state(Side::Right) == AttachState::Attached);

    // Detach is a one-shot action and returns to Idle.
    att.begin_detach(Side::Right, 102.0);
    CHECK(att.state(Side::Right) == AttachState::Idle);
    Attachment::Action d = att.poll(Side::Right, 102.0);
    CHECK(d.ok());
    CHECK(d.kind == Attachment::Action::Kind::Detach);
    CHECK(!att.poll(Side::Right, 102.1).ok());
}

static void test_attachment_backoff() {
    Attachment att;  // defaults: 5 attempts, 50 ms, x2
    const HandPose hand = make_hand(Vec3{0, 0, 80}, Rot{0, 0, 0});
    CHECK(att.begin_attach(Side::Left, "Hose", hand, Vec3{20, 0, 80}, q_identity(), 0.0));

    std::vector<double> times;
    for (int ms = 0; ms <= 5000; ++ms) {
        const double t = ms * 0.001;
        Attachment::Action a = att.poll(Side::Left, t);
        if (a.ok()) {
            times.push_back(t);
            att.on_result(Side::Left, false, t);  // the host keeps failing
        }
    }

    CHECK(times.size() == 5);  // bounded, not spinning
    CHECK(att.state(Side::Left) == AttachState::Lost);
    CHECK(att.gave_up(Side::Left));
    CHECK(!att.awaiting_result(Side::Left));

    // Gaps must grow: 50, 100, 200, 400 ms.
    for (size_t i = 1; i < times.size(); ++i) {
        const double gap = times[i] - times[i - 1];
        CHECK(gap >= 0.02);  // never a tight loop
        if (i >= 2) {
            const double prev_gap = times[i - 1] - times[i - 2];
            CHECK(gap >= prev_gap * 1.5);  // geometric backoff
        }
    }

    // After giving up it stays quiet.
    int extra = 0;
    for (int ms = 5000; ms < 9000; ++ms) {
        if (att.poll(Side::Left, ms * 0.001).ok()) ++extra;
    }
    CHECK(extra == 0);
}

static void test_attachment_lost_reattach() {
    Attachment att;
    const HandPose hand = make_hand(Vec3{0, 0, 80}, Rot{0, 0, 0});
    CHECK(att.begin_attach(Side::Right, "Hose", hand, Vec3{20, 0, 80}, q_identity(), 0.0));
    CHECK(att.poll(Side::Right, 0.0).ok());
    att.on_result(Side::Right, true, 0.0);
    CHECK(att.state(Side::Right) == AttachState::Attached);

    // The component vanishes: Attached -> Lost, then Reattach after the dwell.
    att.notify_lost(Side::Right, 10.0);
    CHECK(att.state(Side::Right) == AttachState::Lost);
    CHECK(!att.poll(Side::Right, 10.1).ok());  // still inside reattach_delay_s
    CHECK(att.state(Side::Right) == AttachState::Lost);

    Attachment::Action a = att.poll(Side::Right, 10.3);
    CHECK(a.ok());
    CHECK(att.state(Side::Right) == AttachState::Reattach);
    CHECK(a.attempt == 1);
    CHECK(a.component == "Hose");
    att.on_result(Side::Right, true, 10.3);
    CHECK(att.state(Side::Right) == AttachState::Attached);

    // Explicit reattach is idempotent while pending.
    att.notify_lost(Side::Right, 20.0);
    CHECK(att.request_reattach(Side::Right, 20.0));
    CHECK(att.request_reattach(Side::Right, 20.0));
    int emitted = 0;
    for (int ms = 0; ms < 50; ++ms) {
        if (att.poll(Side::Right, 20.0 + ms * 0.001).ok()) ++emitted;
    }
    CHECK(emitted == 1);
}

static void test_attachment_bounded_reattach_cycles() {
    Attachment att;  // max_reattach_cycles = 2
    const HandPose hand = make_hand(Vec3{0, 0, 80}, Rot{0, 0, 0});
    CHECK(att.begin_attach(Side::Right, "Hose", hand, Vec3{20, 0, 80}, q_identity(), 0.0));
    CHECK(att.poll(Side::Right, 0.0).ok());
    att.on_result(Side::Right, true, 0.0);
    att.notify_lost(Side::Right, 1.0);

    int emitted = 0;
    for (int ms = 0; ms <= 30000; ++ms) {
        Attachment::Action a = att.poll(Side::Right, 1.0 + ms * 0.001);
        if (a.ok()) {
            ++emitted;
            att.on_result(Side::Right, false, 1.0 + ms * 0.001);
        }
    }
    CHECK(emitted == 10);  // 2 cycles x 5 attempts, then it stops
    CHECK(att.state(Side::Right) == AttachState::Lost);
    CHECK(att.gave_up(Side::Right));
    CHECK(att.reattach_cycles(Side::Right) == 2);
}

static void test_attachment_timeout() {
    Attachment att;  // result_timeout_s = 0.5
    const HandPose hand = make_hand(Vec3{0, 0, 80}, Rot{0, 0, 0});
    CHECK(att.begin_attach(Side::Right, "Hose", hand, Vec3{20, 0, 80}, q_identity(), 0.0));
    CHECK(att.poll(Side::Right, 0.0).ok());

    CHECK(!att.poll(Side::Right, 0.4).ok());   // still waiting
    CHECK(!att.poll(Side::Right, 0.52).ok());  // timed out; the retry is in the future
    CHECK(att.attempts(Side::Right) == 2);

    Attachment::Action a = att.poll(Side::Right, 0.60);
    CHECK(a.ok());
    CHECK(a.attempt == 2);
}

static void test_attachment_garbage() {
    Attachment att;
    HandPose nan_hand = make_hand(Vec3{0, 0, 0}, Rot{0, 0, 0});
    nan_hand.pos = Vec3{NAN, 0, 0};
    CHECK(!att.begin_attach(Side::Right, "Hose", nan_hand, Vec3{1, 2, 3}, q_identity(), 0.0));
    CHECK(att.state(Side::Right) == AttachState::Idle);

    HandPose no_track;
    CHECK(!att.begin_attach(Side::Left, "Hose", no_track, Vec3{1, 2, 3}, q_identity(), 0.0));
    CHECK(!att.begin_attach(Side::Right, "", make_hand(Vec3{}, Rot{}), Vec3{1, 2, 3}, q_identity(), 0.0));

    const HandPose hand = make_hand(Vec3{0, 0, 80}, Rot{0, 0, 0});
    CHECK(!att.begin_attach(Side::Right, "Hose", hand, Vec3{NAN, NAN, NAN}, q_identity(), 0.0));
    CHECK(!att.begin_attach(Side::Right, "Hose", hand, Vec3{20, 0, 80}, q_identity(), NAN));

    CHECK(att.begin_attach(Side::Right, "Hose", hand, Vec3{20, 0, 80}, q_identity(), 1.0));
    const Attachment::Action a = att.poll(Side::Right, NAN);
    CHECK(!a.ok());  // a broken clock produces no work, and no NaN
    CHECK(finite_vec(a.offset_pos));
}

// ----------------------------------------------------------------- calibration

static void test_calibration_noisy() {
    const AttachOffset truth = make_offset(Vec3{10, -4, 6}, Rot{20, 40, -10});
    Rng rng;
    CalibSample s[8];
    for (CalibSample& c : s) {
        c.hand = make_hand(Vec3{rng.sym(30), rng.sym(30), rng.sym(30)},
                           Rot{rng.sym(60), rng.sym(180), rng.sym(30)});
        const Vec3 cp = apply_offset_pos(c.hand, truth) + Vec3{rng.sym(0.2), rng.sym(0.2), rng.sym(0.2)};
        const Quat wobble = q_from_axis_angle(Vec3{rng.sym(1), rng.sym(1), rng.sym(1)}, rng.sym(0.4) * kDegToRad);
        c.comp_pos = cp;
        c.comp_rot = q_mul(wobble, apply_offset_rot(c.hand, truth));
    }

    const CalibResult r = solve_offset(s, 8);
    CHECK(r.ok);
    CHECK(r.used == 8);
    CHECK(r.confidence >= 0.5);
    CHECK(r.rms_mm < 5.0);
    CHECK(r.rot_rms_deg < 2.0);
    const double pos_err_mm  = distance(r.offset.pos, truth.pos) * 10.0;  // ue -> mm
    const double rot_err_deg = q_angle_deg(r.offset.rot, truth.rot);
    CHECK(pos_err_mm <= 5.0);
    CHECK(rot_err_deg <= 2.0);
    std::printf("  calibration(8): pos_err=%.3f mm  rot_err=%.3f deg  rms=%.3f mm  confidence=%.2f\n",
                pos_err_mm, rot_err_deg, r.rms_mm, r.confidence);

    // More samples are never worse.
    CalibSample many[32];
    for (CalibSample& c : many) {
        c.hand = make_hand(Vec3{rng.sym(30), rng.sym(30), rng.sym(30)},
                           Rot{rng.sym(60), rng.sym(180), rng.sym(30)});
        c.comp_pos = apply_offset_pos(c.hand, truth) + Vec3{rng.sym(0.2), rng.sym(0.2), rng.sym(0.2)};
        const Quat wobble = q_from_axis_angle(Vec3{rng.sym(1), rng.sym(1), rng.sym(1)}, rng.sym(0.4) * kDegToRad);
        c.comp_rot = q_mul(wobble, apply_offset_rot(c.hand, truth));
    }
    const CalibResult r32 = solve_offset(many, 32);
    CHECK(r32.ok);
    CHECK(r32.confidence >= 0.5);
    CHECK(distance(r32.offset.pos, truth.pos) * 10.0 <= 5.0);
    CHECK(q_angle_deg(r32.offset.rot, truth.rot) <= 2.0);
}

static void test_calibration_degenerate() {
    const AttachOffset truth = make_offset(Vec3{10, -4, 6}, Rot{20, 40, -10});
    const HandPose hand = make_hand(Vec3{3, 4, 5}, Rot{10, 20, 30});

    CalibSample one[1];
    one[0].hand     = hand;
    one[0].comp_pos = apply_offset_pos(hand, truth);
    one[0].comp_rot = apply_offset_rot(hand, truth);
    const CalibResult r1 = solve_offset(one, 1);
    CHECK(!r1.ok);
    CHECK(r1.confidence < 0.35);
    CHECK(r1.used == 1);
    CHECK(finite_vec(r1.offset.pos));
    CHECK(finite_q(r1.offset.rot));

    CalibSample same[8];
    for (CalibSample& c : same) {
        c.hand     = hand;
        c.comp_pos = apply_offset_pos(hand, truth);
        c.comp_rot = apply_offset_rot(hand, truth);
    }
    const CalibResult r2 = solve_offset(same, 8);
    CHECK(!r2.ok);
    CHECK(r2.confidence < 0.35);
    CHECK(finite_vec(r2.offset.pos));

    CalibSample nan[4];
    for (CalibSample& c : nan) {
        c.hand.valid = true;
        c.hand.pos   = Vec3{NAN, NAN, NAN};
        c.hand.rot   = Quat{NAN, 0, 0, 1};
        c.comp_pos   = Vec3{INFINITY, 0, 0};
        c.comp_rot   = Quat{0, 0, 0, NAN};
    }
    const CalibResult r3 = solve_offset(nan, 4);
    CHECK(!r3.ok);
    CHECK(r3.confidence == 0.0);
    CHECK(r3.used == 0);
    CHECK(finite_vec(r3.offset.pos));
    CHECK(finite_q(r3.offset.rot));

    const CalibResult r4 = solve_offset(nullptr, 7);
    CHECK(!r4.ok);
    CHECK(r4.confidence == 0.0);
}

static void test_calibration_partial_nan() {
    const AttachOffset truth = make_offset(Vec3{-8, 3, 2}, Rot{-5, 15, 8});
    Rng rng;
    CalibSample s[9];
    for (int i = 0; i < 8; ++i) {
        s[i].hand     = make_hand(Vec3{rng.sym(25), rng.sym(25), rng.sym(25)},
                                  Rot{rng.sym(50), rng.sym(180), rng.sym(20)});
        s[i].comp_pos = apply_offset_pos(s[i].hand, truth);
        s[i].comp_rot = apply_offset_rot(s[i].hand, truth);
    }
    s[8].hand.valid = true;
    s[8].hand.pos   = Vec3{NAN, 0, 0};
    s[8].hand.rot   = q_identity();
    s[8].comp_pos   = Vec3{0, 0, 0};
    s[8].comp_rot   = q_identity();

    const CalibResult r = solve_offset(s, 9);
    CHECK(r.ok);
    CHECK(r.used == 8);  // the bad sample is dropped, not fatal
    CHECK(distance(r.offset.pos, truth.pos) <= 1e-6);
    CHECK(quat_close(r.offset.rot, truth.rot, 1e-9));
}

static void test_calibration_two_point() {
    const AttachOffset truth = make_offset(Vec3{5, 2, -3}, Rot{0, 25, 0});
    CalibSample two[2];
    two[0].hand = make_hand(Vec3{10, 0, 60}, Rot{0, 10, 0});
    two[1].hand = make_hand(Vec3{-20, 15, 70}, Rot{60, -40, 20});
    for (CalibSample& c : two) {
        c.comp_pos = apply_offset_pos(c.hand, truth);
        c.comp_rot = apply_offset_rot(c.hand, truth);
    }

    const CalibResult r = solve_offset_2pt(two, 2);
    CHECK(r.ok);
    CHECK(r.used == 2);
    CHECK(r.confidence <= 0.4);
    NEAR(distance(r.offset.pos, truth.pos), 0.0, 1e-6);
    CHECK(quat_close(r.offset.rot, truth.rot, 1e-9));

    const CalibResult routed = solve_offset(two, 2);  // n == 2 routes to the fallback
    CHECK(routed.ok);
    CHECK(distance(routed.offset.pos, truth.pos) <= 1e-6);

    const CalibResult zero = solve_offset_2pt(nullptr, 0);
    CHECK(!zero.ok);

    CalibSample dup[2];
    dup[0] = two[0];
    dup[1] = two[0];
    CHECK(!solve_offset_2pt(dup, 2).ok);  // an identical pair is degenerate
}

// ------------------------------------------------------------------------ aim

static void test_aim_basic() {
    const HandPose hand = make_hand(Vec3{10, 20, 30}, Rot{0, 90, 0});
    const AimRay r = aim_from_hand(hand);
    CHECK(r.valid);
    CHECK(!r.fallback);
    NEAR(distance(r.origin, hand.pos), 0.0, 1e-9);  // origin is the wrist
    NEAR(distance(r.dir, Vec3{0, 1, 0}), 0.0, 1e-9);

    HandPose bad;
    bad.pos = {1, 2, 3};
    CHECK(!aim_from_hand(bad).valid);

    const AimRay sh = aim_from_shoulder(Vec3{0, 0, 100}, Vec3{0, 0, 0});
    CHECK(sh.valid && sh.fallback);
    CHECK(unit(sh.dir));  // a zero hint still yields a usable axis
    NEAR(distance(sh.point(50.0), Vec3{50, 0, 100}), 0.0, 1e-9);
}

static void test_aim_fallback() {
    AimSolver solver;
    const HandPose hand = make_hand(Vec3{20, 0, 100}, Rot{0, 90, 0});  // looking +Y
    const Vec3 shoulder{0, 0, 100};
    const Vec3 body{1, 0, 0};

    const AimRay tracked = solver.resolve(hand, shoulder, body, 1.0 / 90.0);
    CHECK(tracked.valid);
    CHECK(!tracked.fallback);
    NEAR(distance(tracked.dir, Vec3{0, 1, 0}), 0.0, 1e-9);

    HandPose lost;  // tracking invalid
    AimRay fb{};
    for (int i = 0; i < 90; ++i) {
        fb = solver.resolve(lost, shoulder, body, 1.0 / 90.0);
        CHECK(fb.valid);
        CHECK(fb.fallback);
        NEAR(distance(fb.origin, shoulder), 0.0, 1e-9);
        CHECK(unit(fb.dir));
    }
    // Shoulder-anchored, but still pointing where the hand last pointed.
    NEAR(angle_between_deg(fb.dir, Vec3{0, 1, 0}), 0.0, 1e-3);

    // A fresh solver with no history falls back to the body forward.
    AimSolver fresh;
    const AimRay cold = fresh.resolve(lost, shoulder, Vec3{0, -1, 0}, 1.0 / 90.0);
    CHECK(cold.fallback);
    NEAR(angle_between_deg(cold.dir, Vec3{0, -1, 0}), 0.0, 1e-9);
}

static void test_aim_rate_limit() {
    AimConfig cfg;
    cfg.max_rate_deg_s = 540.0;
    AimSolver solver(cfg);
    Rng rng;

    const Vec3 shoulder{0, 0, 100};
    const Vec3 body{1, 0, 0};
    HandPose hand = make_hand(Vec3{20, 0, 100}, Rot{0, 0, 0});
    Vec3 prev = solver.resolve(hand, shoulder, body, 1.0 / 90.0).dir;

    for (int i = 0; i < 800; ++i) {
        hand.rot = q_from_rot(Rot{rng.sym(80), rng.unit() * 360.0, rng.sym(90)});
        // Includes long frames and frames past max_dt_s.
        const double dt = (i % 11 == 0) ? 0.250 : (1.0 / 90.0 + rng.sym(0.004));
        const AimRay r = solver.resolve(hand, shoulder, body, dt);
        CHECK(r.valid);
        CHECK(unit(r.dir));
        const double delta_deg = angle_between_deg(prev, r.dir);
        const double budget    = cfg.max_rate_deg_s * std::min(dt, cfg.max_dt_s);
        CHECK(delta_deg <= budget + 1e-9);
        prev = r.dir;
    }

    // A hard 180 flip in one 100 ms frame is capped, not teleported.
    AimSolver flip(cfg);
    const HandPose east = make_hand(Vec3{20, 0, 100}, Rot{0, 0, 0});
    const HandPose west = make_hand(Vec3{20, 0, 100}, Rot{0, 180, 0});
    const Vec3 start  = flip.resolve(east, shoulder, body, 1.0 / 90.0).dir;
    const Vec3 turned = flip.resolve(west, shoulder, body, cfg.max_dt_s).dir;
    NEAR(angle_between_deg(start, turned), cfg.max_rate_deg_s * cfg.max_dt_s, 1e-6);
}

static void test_aim_lag() {
    AimSolver solver;  // defaults
    const Vec3 shoulder{0, 0, 100};
    const Vec3 body{1, 0, 0};
    const double dt = 1.0 / 90.0;
    const double rate_deg_s = 120.0;  // a brisk but normal wrist turn

    HandPose hand = make_hand(Vec3{20, 0, 100}, Rot{0, 0, 0});
    double worst_lag_ms = 0.0;

    for (int i = 0; i < 200; ++i) {
        hand.rot = q_from_rot(Rot{0, rate_deg_s * dt * i, 0});
        const AimRay r = solver.resolve(hand, shoulder, body, dt);
        if (i > 30) {  // ignore the spin-up
            const double lag_deg = angle_between_deg(r.dir, q_forward(hand.rot));
            const double lag_ms  = lag_deg / rate_deg_s * 1000.0;
            if (lag_ms > worst_lag_ms) worst_lag_ms = lag_ms;
        }
    }
    std::printf("  aim lag at %.0f deg/s: worst %.1f ms\n", rate_deg_s, worst_lag_ms);
    CHECK(worst_lag_ms <= 100.0);
    CHECK(worst_lag_ms > 1.0);  // it actually smooths
}

static void test_aim_garbage() {
    AimSolver solver;
    const Vec3 shoulder{0, 0, 100};
    HandPose h;
    h.valid = true;

    const double bad[] = {NAN, INFINITY, -INFINITY, 1e308, 0.0};
    for (double g : bad) {
        h.pos = Vec3{g, g, g};
        h.rot = Quat{g, g, g, g};
        for (double dt : bad) {
            const AimRay r = solver.resolve(h, Vec3{g, g, g}, Vec3{g, g, g}, dt);
            CHECK(r.valid);
            CHECK(finite_vec(r.origin));
            CHECK(finite_vec(r.dir));
            CHECK(unit(r.dir));
        }
    }

    // Negative and zero dt must not produce NaN.
    const HandPose ok_hand = make_hand(Vec3{0, 0, 100}, Rot{0, 45, 0});
    for (double dt : {-1.0, 0.0, 1e-9}) {
        const AimRay r = solver.resolve(ok_hand, shoulder, Vec3{1, 0, 0}, dt);
        CHECK(finite_vec(r.dir));
        CHECK(unit(r.dir));
    }

    solver.reset();
    CHECK(!solver.has_last());
    CHECK(finite_vec(solver.last().dir));
}

// ------------------------------------------------------------------ 2-bone IK

static void test_ik_two_bone_both_arms() {
    for (int si = 0; si < 2; ++si) {
        const Side side = si == 0 ? Side::Left : Side::Right;
        const double ysign = side == Side::Right ? 1.0 : -1.0;

        rig::ArmIkInput in;
        in.side = side;
        in.upper_pos = Vec3{0.0, ysign * 18.0, 140.0};
        in.lower_pos = Vec3{20.0, ysign * 22.0, 120.0};
        in.hand_pos  = Vec3{42.0, ysign * 16.0, 118.0};
        in.upper_rot = q_from_rot(Rot{10.0, ysign * -15.0, ysign * 25.0});
        in.lower_rot = q_from_rot(Rot{-5.0, ysign * 20.0, ysign * -10.0});
        in.hand_rot  = q_from_rot(Rot{15.0, ysign * 10.0, ysign * 35.0});
        in.target_pos = Vec3{36.0, ysign * 14.0, 132.0};
        in.target_rot = q_from_rot(Rot{20.0, ysign * -30.0, 12.0});
        in.body_fwd   = Vec3{1.0, 0.0, 0.0};
        in.body_right = Vec3{0.0, 1.0, 0.0};
        in.body_up    = Vec3{0.0, 0.0, 1.0};

        const double l1 = distance(in.upper_pos, in.lower_pos);
        const double l2 = distance(in.lower_pos, in.hand_pos);

        const rig::ArmIkOutput out = rig::solve_two_bone_arm_world(in);
        CHECK(out.valid);
        NEAR(distance(out.hand_pos, in.target_pos), 0.0, 1e-4);
        NEAR(distance(out.upper_pos, out.lower_pos), l1, 1e-4);
        NEAR(distance(out.lower_pos, out.hand_pos), l2, 1e-4);

        // Elbow should bend outward and/or downward relative to the shoulder-wrist midpoint.
        const Vec3 mid = (in.upper_pos + out.hand_pos) * 0.5;
        const Vec3 side_out = Vec3{0.0, ysign, 0.0};
        CHECK(dot(out.lower_pos - mid, side_out) > 0.0 || out.lower_pos.z < mid.z);

        // Axis-agnostic delta rotation check: dq_upper maps animated upper dir to solved upper dir.
        const Quat dq_upper = q_mul(out.upper_rot, q_inverse(in.upper_rot));
        const Vec3 upper_dir_rot = q_rotate(dq_upper, safe_normalized(in.lower_pos - in.upper_pos));
        NEAR(distance(upper_dir_rot, safe_normalized(out.lower_pos - out.upper_pos)), 0.0, 1e-6);

        const Quat dq_arm = q_mul(out.lower_rot, q_inverse(in.lower_rot));
        const Vec3 fore_dir_rot = q_rotate(dq_arm, safe_normalized(in.hand_pos - in.lower_pos));
        NEAR(distance(fore_dir_rot, safe_normalized(out.hand_pos - out.lower_pos)), 0.0, 1e-6);
    }
}

static void test_ik_reach_clamping() {
    rig::ArmIkInput in;
    in.side = Side::Right;
    in.upper_pos = Vec3{0.0, 18.0, 140.0};
    in.lower_pos = Vec3{30.0, 18.0, 140.0};
    in.hand_pos  = Vec3{58.0, 18.0, 140.0};
    in.upper_rot = q_identity();
    in.lower_rot = q_identity();
    in.hand_rot  = q_identity();
    in.target_rot = q_identity();

    // Far beyond max reach (L1 + L2 = 58 cm).
    in.target_pos = Vec3{200.0, 18.0, 140.0};
    const rig::ArmIkOutput far_out = rig::solve_two_bone_arm_world(in);
    CHECK(far_out.valid);
    NEAR(distance(far_out.upper_pos, far_out.hand_pos), 57.0, 1e-4);
    NEAR(distance(far_out.upper_pos, far_out.lower_pos), 30.0, 1e-4);
    NEAR(distance(far_out.lower_pos, far_out.hand_pos), 28.0, 1e-4);

    // Too close to shoulder (|L1 - L2| = 2 cm -> min_reach = 4 cm).
    in.target_pos = in.upper_pos + Vec3{0.1, 0.0, 0.0};
    const rig::ArmIkOutput near_out = rig::solve_two_bone_arm_world(in);
    CHECK(near_out.valid);
    NEAR(distance(near_out.upper_pos, near_out.hand_pos), 4.0, 1e-4);
    NEAR(distance(near_out.upper_pos, near_out.lower_pos), 30.0, 1e-4);
    NEAR(distance(near_out.lower_pos, near_out.hand_pos), 28.0, 1e-4);
}

static void test_ik_hand_mesh_frame_mirrored() {
    // Arbitrary mirrored hand bone orientations (simulating UE5 Manny hand_l vs hand_r).
    const Quat bone_rots[2]{
        q_from_rot(Rot{25.0, -70.0, 135.0}),
        q_from_rot(Rot{-25.0, 110.0, -45.0})
    };
    const Quat targets[2]{
        q_from_rot(Rot{15.0, -35.0, 10.0}),
        q_from_rot(Rot{-20.0, 48.0, -18.0})
    };
    const Vec3 hand_pos{10.0, 20.0, 120.0};
    // Anatomical world finger directions: fingers +X, thumb/top (pinky->index) +Z.
    const Vec3 middle_pos = hand_pos + Vec3{10.0, 0.0, 0.0};
    const Vec3 index_pos  = hand_pos + Vec3{8.0, 0.0, 3.0};
    const Vec3 pinky_pos  = hand_pos + Vec3{8.0, 0.0, -3.0};

    for (int i = 0; i < 2; ++i) {
        bool ok = false;
        const Quat frame = rig::compute_hand_mesh_frame(hand_pos, bone_rots[i], middle_pos, index_pos, pinky_pos, &ok);
        CHECK(ok);

        rig::ArmIkInput in;
        in.side = i == 0 ? Side::Left : Side::Right;
        in.upper_pos = Vec3{0.0, i == 0 ? -18.0 : 18.0, 140.0};
        in.lower_pos = Vec3{25.0, i == 0 ? -20.0 : 20.0, 130.0};
        in.hand_pos  = Vec3{48.0, i == 0 ? -16.0 : 16.0, 125.0};
        in.upper_rot = q_identity();
        in.lower_rot = q_identity();
        in.hand_rot  = bone_rots[i];
        in.target_pos = Vec3{38.0, i == 0 ? -12.0 : 12.0, 132.0};
        in.target_rot = targets[i];
        in.hand_mesh_frame = frame;
        in.has_hand_mesh_frame = true;

        const rig::ArmIkOutput out = rig::solve_two_bone_arm_world(in);
        CHECK(out.valid);

        // Transform the bone-local finger vectors by the solved hand bone rotation:
        // fingers must point along target +X, pinky->index along target +Z.
        const Quat inv_orig = q_inverse(bone_rots[i]);
        const Vec3 local_fingers = safe_normalized(q_rotate(inv_orig, middle_pos - hand_pos));
        const Vec3 local_knuckles = safe_normalized(q_rotate(inv_orig, index_pos - pinky_pos));
        NEAR(distance(q_rotate(out.hand_rot, local_fingers), q_forward(targets[i])), 0.0, 1e-6);
        NEAR(distance(q_rotate(out.hand_rot, local_knuckles), q_up(targets[i])), 0.0, 1e-6);
    }
}

static void test_ik_garbage() {
    rig::ArmIkInput bad;
    bad.upper_pos = Vec3{NAN, 0.0, 0.0};
    CHECK(!rig::solve_two_bone_arm_world(bad).valid);

    rig::ArmIkInput zero;
    zero.upper_pos = Vec3{0.0, 0.0, 0.0};
    zero.lower_pos = Vec3{0.0, 0.0, 0.0};
    zero.hand_pos  = Vec3{0.0, 0.0, 0.0};
    CHECK(!rig::solve_two_bone_arm_world(zero).valid);

    // Parallel and antiparallel q_from_two_vectors.
    const Quat id = rig::q_from_two_vectors(Vec3{1, 0, 0}, Vec3{1, 0, 0});
    CHECK(quat_close(id, q_identity(), 1e-9));
    const Quat flip = rig::q_from_two_vectors(Vec3{1, 0, 0}, Vec3{-1, 0, 0});
    NEAR(distance(q_rotate(flip, Vec3{1, 0, 0}), Vec3{-1, 0, 0}), 0.0, 1e-6);
    CHECK(finite_q(rig::q_from_two_vectors(Vec3{0, 0, 0}, Vec3{NAN, 0, 0})));

    bool ok = true;
    const Quat f = rig::compute_hand_mesh_frame(Vec3{}, q_identity(), Vec3{NAN, 0, 0}, Vec3{}, Vec3{}, &ok);
    CHECK(!ok);
    CHECK(finite_q(f));
}

static void test_shoulder_stow_zone() {
    const HandPose hmd = make_hand(Vec3{0.0, 0.0, 170.0}, Rot{0.0, 0.0, 0.0});
    // Right over-the-shoulder & left over-the-shoulder.
    CHECK(rig::is_in_shoulder_stow_zone(hmd, Vec3{-18.0, 22.0, 178.0}));
    CHECK(rig::is_in_shoulder_stow_zone(hmd, Vec3{-18.0, -22.0, 178.0}));
    // Rotated head yaw (90 deg -> facing +Y, behind is -Y).
    const HandPose hmd_yaw = make_hand(Vec3{10.0, 20.0, 170.0}, Rot{35.0, 90.0, 0.0});
    CHECK(rig::is_in_shoulder_stow_zone(hmd_yaw, Vec3{30.0, 2.0, 175.0}));
    // In front of chest / waist / too far behind.
    CHECK(!rig::is_in_shoulder_stow_zone(hmd, Vec3{35.0, 15.0, 145.0}));
    CHECK(!rig::is_in_shoulder_stow_zone(hmd, Vec3{-15.0, 18.0, 110.0}));
    CHECK(!rig::is_in_shoulder_stow_zone(hmd, Vec3{-80.0, 0.0, 170.0}));
    // Invalid HMD or NaN hand position.
    HandPose invalid_hmd;
    CHECK(!rig::is_in_shoulder_stow_zone(invalid_hmd, Vec3{-18.0, 22.0, 178.0}));
    CHECK(!rig::is_in_shoulder_stow_zone(hmd, Vec3{NAN, 0.0, 170.0}));
}

static void test_virtual_hmd_presets() {
    const Vec3 cam_loc{100.0, 200.0, 170.0};
    const Rot cam_rot{5.0, 30.0, 0.0};
    const rig::VirtualPosePreset all[] = {
        rig::VirtualPosePreset::Neutral,
        rig::VirtualPosePreset::AimForward,
        rig::VirtualPosePreset::ReachInteract,
        rig::VirtualPosePreset::ChestSocket,
        rig::VirtualPosePreset::ShoulderStow,
        rig::VirtualPosePreset::WaveDemo,
        rig::VirtualPosePreset::HipRight,
        rig::VirtualPosePreset::HipLeft,
        rig::VirtualPosePreset::ChestLeft,
        rig::VirtualPosePreset::TempleRight,
        rig::VirtualPosePreset::WristLeft,
    };
    rig::BodySlotTracker bt;
    rig::BodySlotsConfig bcfg;
    for (rig::VirtualPosePreset p : all) {
        rig::VirtualHmdConfig cfg;
        cfg.active = true;
        cfg.preset = p;
        const rig::VirtualRigSample s = rig::sample_virtual_rig(cam_loc, cam_rot, cfg, 0.5);
        CHECK(s.hmd.valid && finite_vec(s.hmd.pos) && finite_q(s.hmd.rot));
        CHECK(s.hands[0].valid && finite_vec(s.hands[0].pos) && finite_q(s.hands[0].rot));
        CHECK(s.hands[1].valid && finite_vec(s.hands[1].pos) && finite_q(s.hands[1].rot));
        if (p == rig::VirtualPosePreset::ShoulderStow) {
            CHECK(rig::is_in_shoulder_stow_zone(s.hmd, s.hands[1].pos));
        } else if (p == rig::VirtualPosePreset::HipRight) {
            CHECK(bt.classify_hand(Side::Right, s.hmd, s.hands, false, Vec3{}, rig::BodyZone::None, bcfg) == rig::BodyZone::HipRight);
        } else if (p == rig::VirtualPosePreset::HipLeft) {
            CHECK(bt.classify_hand(Side::Left, s.hmd, s.hands, false, Vec3{}, rig::BodyZone::None, bcfg) == rig::BodyZone::HipLeft);
        } else if (p == rig::VirtualPosePreset::ChestLeft) {
            CHECK(bt.classify_hand(Side::Right, s.hmd, s.hands, false, Vec3{}, rig::BodyZone::None, bcfg) == rig::BodyZone::ChestLeft);
        } else if (p == rig::VirtualPosePreset::TempleRight) {
            CHECK(bt.classify_hand(Side::Right, s.hmd, s.hands, false, Vec3{}, rig::BodyZone::None, bcfg) == rig::BodyZone::TempleRight);
        } else if (p == rig::VirtualPosePreset::WristLeft) {
            CHECK(bt.classify_hand(Side::Right, s.hmd, s.hands, false, Vec3{}, rig::BodyZone::None, bcfg) == rig::BodyZone::WristLeft);
        }
    }
    rig::VirtualHmdConfig wave;
    wave.active = true;
    wave.preset = rig::VirtualPosePreset::WaveDemo;
    const auto w0 = rig::sample_virtual_rig(cam_loc, cam_rot, wave, 0.0);
    const auto w1 = rig::sample_virtual_rig(cam_loc, cam_rot, wave, 1.0);
    CHECK(distance(w0.hands[0].pos, w1.hands[0].pos) > 5.0);
    CHECK(distance(w0.hands[1].pos, w1.hands[1].pos) > 5.0);
    CHECK(rig::parse_virtual_preset("shoulder_stow") == rig::VirtualPosePreset::ShoulderStow);
    CHECK(rig::parse_virtual_preset("wave_demo") == rig::VirtualPosePreset::WaveDemo);
    CHECK(rig::parse_virtual_preset("hip_right") == rig::VirtualPosePreset::HipRight);
    CHECK(rig::parse_virtual_preset("hip_left") == rig::VirtualPosePreset::HipLeft);
    CHECK(rig::parse_virtual_preset("chest_left") == rig::VirtualPosePreset::ChestLeft);
    CHECK(rig::parse_virtual_preset("temple_right") == rig::VirtualPosePreset::TempleRight);
    CHECK(rig::parse_virtual_preset("wrist_left") == rig::VirtualPosePreset::WristLeft);
    const auto nan_s = rig::sample_virtual_rig(Vec3{NAN, 0.0, 0.0}, cam_rot, wave, 0.0);
    CHECK(!nan_s.hmd.valid);
}

static void test_lumen_vr_presets() {
    const rig::LumenVrPreset active_presets[] = {
        rig::LumenVrPreset::Balanced,
        rig::LumenVrPreset::Performance,
        rig::LumenVrPreset::UltraGiReuse,
    };
    for (rig::LumenVrPreset p : active_presets) {
        const rig::LumenVrConfig c = rig::lumen_preset_config(p);
        CHECK(c.enabled);
        CHECK(c.screen_probe_downsample == 16 || c.screen_probe_downsample == 32 || c.screen_probe_downsample == 64);
        CHECK(c.radiance_cache_probe_res == 8 || c.radiance_cache_probe_res == 16 || c.radiance_cache_probe_res == 32);
        const auto cvars = rig::build_lumen_vr_cvars(c);
        CHECK(cvars.size() == 17);
    }

    const rig::LumenVrConfig off_cfg = rig::lumen_preset_config(rig::LumenVrPreset::Off);
    CHECK(rig::build_lumen_vr_cvars(off_cfg).empty());

    // Sanitizer snaps non-power-of-2 probe sizes and guards NaN floats.
    rig::LumenVrConfig dirty;
    dirty.screen_probe_downsample = 24;
    dirty.radiance_cache_probe_res = 999;
    dirty.refl_max_roughness_clamp = NAN;
    const rig::LumenVrConfig clean = rig::sanitize_lumen_config(dirty);
    CHECK(clean.screen_probe_downsample == 32);
    CHECK(clean.radiance_cache_probe_res == 32);
    CHECK(std::isfinite(clean.refl_max_roughness_clamp));

    dirty.screen_probe_downsample = 0;
    CHECK(rig::sanitize_lumen_config(dirty).screen_probe_downsample == 16);
    dirty.screen_probe_downsample = 999;
    CHECK(rig::sanitize_lumen_config(dirty).screen_probe_downsample == 64);

    // UltraGiReuse shrinks probe grid further & clamps reflection tracing lower than Balanced.
    const auto bal = rig::lumen_preset_config(rig::LumenVrPreset::Balanced);
    const auto ult = rig::lumen_preset_config(rig::LumenVrPreset::UltraGiReuse);
    CHECK(ult.screen_probe_downsample > bal.screen_probe_downsample);
    CHECK(ult.radiance_cache_probe_res < bal.radiance_cache_probe_res);
    CHECK(ult.refl_max_roughness_clamp < bal.refl_max_roughness_clamp);
}

static bool has_cmd(const rig::RouterOutput& o, rig::CommandKind k, int arg = -999) {
    for (const auto& c : o.commands) {
        if (c.kind == k && (arg == -999 || c.arg == arg)) return true;
    }
    return false;
}

static void test_body_slots_all_8_zones() {
    rig::BodySlotTracker t;
    rig::BodySlotsConfig cfg;
    const HandPose hmd = make_hand(Vec3{0.0, 0.0, 170.0}, Rot{0.0, 0.0, 0.0});
    HandPose hands[2]{make_hand(Vec3{40.0, -25.0, 140.0}, Rot{}), make_hand(Vec3{40.0, 25.0, 140.0}, Rot{})};

    // Neutral space -> None.
    CHECK(t.classify_hand(Side::Right, hmd, hands, false, Vec3{}, rig::BodyZone::None, cfg) == rig::BodyZone::None);

    // All 8 zones.
    hands[1] = make_hand(Vec3{-18.0, 22.0, 176.0}, Rot{});
    CHECK(t.classify_hand(Side::Right, hmd, hands, false, Vec3{}, rig::BodyZone::None, cfg) == rig::BodyZone::BackRight);
    hands[0] = make_hand(Vec3{-18.0, -22.0, 176.0}, Rot{});
    CHECK(t.classify_hand(Side::Left, hmd, hands, false, Vec3{}, rig::BodyZone::None, cfg) == rig::BodyZone::BackLeft);
    hands[1] = make_hand(Vec3{-2.0, 24.0, 104.0}, Rot{});
    CHECK(t.classify_hand(Side::Right, hmd, hands, false, Vec3{}, rig::BodyZone::None, cfg) == rig::BodyZone::HipRight);
    hands[0] = make_hand(Vec3{-2.0, -24.0, 104.0}, Rot{});
    CHECK(t.classify_hand(Side::Left, hmd, hands, false, Vec3{}, rig::BodyZone::None, cfg) == rig::BodyZone::HipLeft);
    hands[1] = make_hand(Vec3{14.0, 0.0, 136.0}, Rot{});
    CHECK(t.classify_hand(Side::Right, hmd, hands, false, Vec3{}, rig::BodyZone::None, cfg) == rig::BodyZone::ChestCenter);
    hands[1] = make_hand(Vec3{10.0, -20.0, 148.0}, Rot{});
    CHECK(t.classify_hand(Side::Right, hmd, hands, false, Vec3{}, rig::BodyZone::None, cfg) == rig::BodyZone::ChestLeft);
    hands[1] = make_hand(Vec3{2.0, 17.0, 171.0}, Rot{});
    CHECK(t.classify_hand(Side::Right, hmd, hands, false, Vec3{}, rig::BodyZone::None, cfg) == rig::BodyZone::TempleRight);
    hands[0] = make_hand(Vec3{32.0, -14.0, 150.0}, Rot{0.0, 0.0, 0.0});
    hands[1] = make_hand(Vec3{24.0, -14.0, 150.0}, Rot{}); // 8 cm behind L hand
    CHECK(t.classify_hand(Side::Right, hmd, hands, false, Vec3{}, rig::BodyZone::None, cfg) == rig::BodyZone::WristLeft);

    // Live chest socket world pos override.
    hands[1] = make_hand(Vec3{50.0, 50.0, 140.0}, Rot{});
    CHECK(t.classify_hand(Side::Right, hmd, hands, true, Vec3{52.0, 50.0, 140.0}, rig::BodyZone::None, cfg) == rig::BodyZone::ChestCenter);

    // Exit hysteresis keeps HipRight until past radius + 4 cm.
    hands[1] = make_hand(Vec3{-2.0, 24.0 + 24.0, 104.0}, Rot{});
    CHECK(t.classify_hand(Side::Right, hmd, hands, false, Vec3{}, rig::BodyZone::None, cfg) == rig::BodyZone::None);
    CHECK(t.classify_hand(Side::Right, hmd, hands, false, Vec3{}, rig::BodyZone::HipRight, cfg) == rig::BodyZone::HipRight);

    // Left-handed mirror swaps lateral Y signs and wrist hand.
    rig::BodySlotsConfig lh;
    lh.left_handed = true;
    hands[0] = make_hand(Vec3{-2.0, -24.0, 104.0}, Rot{}); // physically left -> mirrored HipRight
    CHECK(t.classify_hand(Side::Left, hmd, hands, false, Vec3{}, rig::BodyZone::None, lh) == rig::BodyZone::HipRight);
    hands[1] = make_hand(Vec3{32.0, 14.0, 150.0}, Rot{0.0, 0.0, 0.0});
    hands[0] = make_hand(Vec3{24.0, 14.0, 150.0}, Rot{});
    CHECK(t.classify_hand(Side::Left, hmd, hands, false, Vec3{}, rig::BodyZone::None, lh) == rig::BodyZone::WristLeft);

    // Yaw invariance (turned 90 deg -> right is -X, forward is +Y).
    const HandPose hmd_y = make_hand(Vec3{0.0, 0.0, 170.0}, Rot{25.0, 90.0, 0.0});
    hands[1] = make_hand(Vec3{-24.0, -2.0, 104.0}, Rot{});
    CHECK(t.classify_hand(Side::Right, hmd_y, hands, false, Vec3{}, rig::BodyZone::None, cfg) == rig::BodyZone::HipRight);

    // Invalid/NaN rejection + distinct zone enter haptics.
    HandPose bad_hmd;
    CHECK(t.classify_hand(Side::Right, bad_hmd, hands, false, Vec3{}, rig::BodyZone::None, cfg) == rig::BodyZone::None);
    hands[1] = make_hand(Vec3{NAN, 0.0, 170.0}, Rot{});
    CHECK(t.classify_hand(Side::Right, hmd, hands, false, Vec3{}, rig::BodyZone::None, cfg) == rig::BodyZone::None);
    CHECK(rig::zone_enter_haptic(rig::BodyZone::ChestCenter).amplitude > 0.0);
    CHECK(rig::zone_enter_haptic(rig::BodyZone::None).amplitude == 0.0);
}

static void test_body_slots_gestures() {
    rig::BodySlotTracker t;
    rig::BodySlotsConfig cfg;
    rig::BodySlotSampleInput in;
    in.hmd = make_hand(Vec3{0.0, 0.0, 170.0}, Rot{});
    in.hands[0] = make_hand(Vec3{40.0, -22.0, 140.0}, Rot{});
    in.hands[1] = make_hand(Vec3{35.0, 22.0, 140.0}, Rot{});
    in.dt_s = 0.01;
    t.update(in, cfg);

    // Fast empty grip swing triggers melee once then respects cooldown.
    in.grip[1] = true;
    bool fired_melee = false;
    for (int i = 0; i < 6; ++i) {
        in.hands[1].pos.x += 5.0; // 500 cm/s
        const auto f = t.update(in, cfg);
        if (f.melee_swing[1]) fired_melee = true;
    }
    CHECK(fired_melee);
    in.hands[1].pos.x += 5.0;
    CHECK(!t.update(in, cfg).melee_swing[1]); // cooldown active

    // Fast carrying release triggers throw_release.
    t.reset();
    in.carrying = true;
    in.grip[1] = true;
    in.hands[1].pos = Vec3{30.0, 20.0, 140.0};
    t.update(in, cfg);
    for (int i = 0; i < 4; ++i) {
        in.hands[1].pos.x += 4.5;
        t.update(in, cfg);
    }
    in.grip[1] = false;
    in.hands[1].pos.x += 4.5;
    CHECK(t.update(in, cfg).throw_release[1]);

    // Teleport spike (>1500 cm/s) resets smoothed speed to 0.
    in.hands[1].pos.x += 100.0;
    CHECK(t.update(in, cfg).hand_speed_cm_s[1] < 1.0);

    // Physical raise-to-eye ADS box + hysteresis.
    t.reset();
    in.carrying = false;
    in.grip[1] = false;
    in.has_equipped_weapon = true;
    in.hands[1].pos = Vec3{24.0, 4.0, 168.0};
    CHECK(t.update(in, cfg).raise_ads_active);
    in.hands[1].pos = Vec3{24.0, 26.0, 170.0}; // inside +4 cm exit hysteresis
    CHECK(t.update(in, cfg).raise_ads_active);
    in.hands[1].pos = Vec3{24.0, 35.0, 170.0}; // outside hysteresis
    CHECK(!t.update(in, cfg).raise_ads_active);
}

static void test_input_router_context_passthrough() {
    rig::InputRouter r;
    rig::BodySlotFrame body;
    rig::ControllerSnapshot ctrl;
    ctrl.grip[0] = true; ctrl.trigger[1] = true; ctrl.a[0] = true; ctrl.b[0] = true;
    ctrl.stick_x[1] = 1.0;

    rig::WorldInputState ws;
    ws.menu_or_radial_open = true;
    const auto menu_out = r.tick(ctrl, ws, body, 0.011);
    CHECK(menu_out.context == rig::InputContext::MenuOrRadial);
    CHECK(menu_out.bridge.passthrough_all);
    CHECK(!menu_out.bridge.suppress_raw_x);
    CHECK(menu_out.commands.empty());

    ws.menu_or_radial_open = false;
    ws.in_vehicle = true;
    const auto veh_out = r.tick(ctrl, ws, body, 0.011);
    CHECK(veh_out.context == rig::InputContext::VehicleOrMount);
    CHECK(veh_out.bridge.passthrough_all);
    CHECK(!veh_out.bridge.suppress_right_stick_x);
    CHECK(veh_out.commands.empty());
}

static void test_input_router_diegetic_slots() {
    rig::InputRouter r;
    rig::WorldInputState ws;
    rig::BodySlotFrame body;
    rig::ControllerSnapshot ctrl;

    // BackRight grip -> HolsterTogglePrimary; closer prop yields to GrabPress.
    body.zone[1] = rig::BodyZone::BackRight;
    ctrl.grip[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::HolsterTogglePrimary));
    ctrl.grip[1] = false;
    r.tick(ctrl, ws, body, 0.011);
    ws.has_closer_prop[1] = true;
    ctrl.grip[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::GrabPress));
    ctrl.grip[1] = false;
    ws.has_closer_prop[1] = false;
    r.tick(ctrl, ws, body, 0.011);

    // BackLeft -> UnstowToHands if stowing else HolsterSlot(1).
    body.zone[1] = rig::BodyZone::BackLeft;
    ws.is_stowing = true;
    ctrl.grip[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::UnstowToHands));
    ctrl.grip[1] = false;
    ws.is_stowing = false;
    r.tick(ctrl, ws, body, 0.011);
    ctrl.grip[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::HolsterSlot, 1));
    ctrl.grip[1] = false;
    r.tick(ctrl, ws, body, 0.011);

    // HipRight -> HolsterSlot(2) on grip, HolsterNext on trigger.
    body.zone[1] = rig::BodyZone::HipRight;
    ctrl.grip[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::HolsterSlot, 2));
    ctrl.grip[1] = false;
    ctrl.trigger[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::HolsterNext));
    ctrl.trigger[1] = false;
    r.tick(ctrl, ws, body, 0.011);

    // HipLeft -> ballistic trigger=Reload, non-ballistic trigger=ActionBarNext.
    body.zone[1] = rig::BodyZone::HipLeft;
    ws.equipped_is_ballistic = true;
    ctrl.trigger[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::Reload));
    ctrl.trigger[1] = false;
    ws.equipped_is_ballistic = false;
    r.tick(ctrl, ws, body, 0.011);
    ctrl.trigger[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::ActionBarNext));
    ctrl.trigger[1] = false;
    r.tick(ctrl, ws, body, 0.011);

    // ChestCenter grip -> ChestCablePull; ChestLeft double-tap grip -> CassetteNext.
    body.zone[1] = rig::BodyZone::ChestCenter;
    ctrl.grip[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::ChestCablePull));
    ctrl.grip[1] = false;
    r.tick(ctrl, ws, body, 0.011);
    body.zone[1] = rig::BodyZone::ChestLeft;
    ctrl.grip[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::CassettePlayPause));
    ctrl.grip[1] = false;
    r.tick(ctrl, ws, body, 0.10);
    ctrl.grip[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.05), rig::CommandKind::CassetteNext));
    ctrl.grip[1] = false;
    ctrl.trigger[1] = true;
    r.tick(ctrl, ws, body, 0.011);
    ctrl.trigger[1] = false;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::EquipmentInteract));

    // TempleRight -> ZoomToggle; WristLeft -> OpenWristRadial.
    body.zone[1] = rig::BodyZone::TempleRight;
    ctrl.trigger[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::ZoomToggle));
    ctrl.trigger[1] = false;
    r.tick(ctrl, ws, body, 0.011);
    body.zone[1] = rig::BodyZone::WristLeft;
    ctrl.trigger[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::OpenWristRadial));
}

static void test_input_router_shift_chords() {
    rig::InputRouter r;
    rig::WorldInputState ws;
    rig::BodySlotFrame body;
    rig::ControllerSnapshot ctrl;

    // Enter Shift via empty-hand Left Grip in neutral space.
    ctrl.grip[0] = true;
    auto o = r.tick(ctrl, ws, body, 0.011);
    CHECK(o.shift_active);
    CHECK(o.bridge.suppress_raw_x && o.bridge.suppress_raw_a_right &&
          o.bridge.suppress_raw_b_right && o.bridge.suppress_right_stick_x &&
          o.bridge.suppress_stick_clicks);

    ctrl.trigger[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::Reload));
    ctrl.trigger[1] = false; ctrl.trigger[0] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::SwitchAmmoOrMode));
    ctrl.trigger[0] = false; ctrl.a[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::InspectStart));
    ctrl.a[1] = false;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::InspectRelease));

    ws.has_equipped_weapon = true;
    ctrl.b[1] = true;
    r.tick(ctrl, ws, body, 0.011);
    ctrl.b[1] = false;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::DropHeldItem));
    ws.has_equipped_weapon = false;
    ctrl.b[1] = true;
    r.tick(ctrl, ws, body, 0.011);
    ctrl.b[1] = false;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::UnHolster));

    ctrl.a[0] = true;
    r.tick(ctrl, ws, body, 0.011);
    ctrl.a[0] = false;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::SwitchPreferredCable));

    // Shift+Y short tap -> BuildMenu; long hold -> PauseMenu.
    ctrl.b[0] = true;
    r.tick(ctrl, ws, body, 0.05);
    ctrl.b[0] = false;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.05), rig::CommandKind::ToggleBuildMenu));
    ctrl.b[0] = true;
    r.tick(ctrl, ws, body, 0.05);
    bool pause_fired = false;
    for (int i = 0; i < 6; ++i) {
        if (has_cmd(r.tick(ctrl, ws, body, 0.10), rig::CommandKind::TogglePauseMenu)) pause_fired = true;
    }
    CHECK(pause_fired);
    ctrl.b[0] = false;

    // Shift+R-Grip tap -> ToggleToolsMenu; Shift+R-Grip+Y -> TogglePoseableIk.
    ctrl.grip[1] = true;
    r.tick(ctrl, ws, body, 0.011);
    ctrl.grip[1] = false;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::ToggleToolsMenu));
    ctrl.grip[1] = true;
    r.tick(ctrl, ws, body, 0.011);
    ctrl.b[0] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::TogglePoseableIk));
    ctrl.b[0] = false; ctrl.grip[1] = false;

    // Sticks: HolsterPrev/Next, ActionBarNext/Prev/Activate, Cassette, MeleeKick.
    ctrl.stick_x[1] = 1.0; CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::HolsterNext));
    ctrl.stick_x[1] = -1.0; CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::HolsterPrev));
    ctrl.stick_x[1] = 0.0;
    ctrl.stick_y[1] = 1.0; CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::ActionBarNext));
    ctrl.stick_y[1] = -1.0; CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::ActionBarPrev));
    ctrl.stick_y[1] = 0.0;
    ctrl.stick_click[1] = true; CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::ActionBarActivateCurrent));
    ctrl.stick_click[1] = false;
    ctrl.stick_x[0] = 1.0; CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::CassetteNext));
    ctrl.stick_x[0] = -1.0; CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::CassettePrev));
    ctrl.stick_x[0] = 0.0;
    ctrl.stick_y[0] = 1.0; CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::CassettePlayPause));
    ctrl.stick_y[0] = -1.0; CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::CassetteMute));
    ctrl.stick_y[0] = 0.0;
    ctrl.stick_click[0] = true; CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::MeleeKickStart));
    ctrl.stick_click[0] = false; CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::MeleeKickRelease));
}

static void test_input_router_carrying_and_placement() {
    rig::InputRouter r;
    rig::BodySlotFrame body;
    rig::ControllerSnapshot ctrl;
    rig::WorldInputState ws;

    // Carrying mode: rotate, precision placement, stow over shoulder.
    ws.is_grabbing = true;
    ws.can_stow_grabbed = true;
    ctrl.grip[1] = true;
    ctrl.stick_x[1] = 0.8;
    auto co = r.tick(ctrl, ws, body, 0.011);
    CHECK(co.context == rig::InputContext::Carrying);
    CHECK(co.bridge.suppress_right_stick_x);
    CHECK(has_cmd(co, rig::CommandKind::GrabRotateH));
    ctrl.stick_x[1] = 0.0;
    ctrl.a[0] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::TogglePrecisionPlacement));
    ctrl.a[0] = false;
    body.zone[1] = rig::BodyZone::BackRight;
    ctrl.grip[1] = false;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::StowGrabbed));

    // Placement mode: base + Shift chords.
    r.reset();
    ws = {};
    body = {};
    ws.placement_active = true;
    ctrl = {};
    ctrl.trigger[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::PlacementConfirm));
    ctrl.trigger[1] = false; ctrl.b[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::PlacementCancel));
    ctrl.b[1] = false; ctrl.a[0] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::PlacementCycleSnap));
    ctrl.a[0] = false; ctrl.b[0] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::PlacementPieceRadial));
    ctrl.b[0] = false; ctrl.stick_x[1] = 1.0;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::PlacementRotate));
    ctrl.stick_x[1] = 0.0;

    ctrl.grip[0] = true;
    r.tick(ctrl, ws, body, 0.011);
    ctrl.stick_x[1] = 1.0; CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::PlacementNextPiece));
    ctrl.stick_x[1] = -1.0; CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::PlacementPrevPiece));
    ctrl.stick_x[1] = 0.0;
    ctrl.b[1] = true; CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::PlacementUndo));
    ctrl.b[1] = false; ctrl.a[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::PlacementToggleStability));
    ctrl.a[1] = false; ctrl.a[0] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::PlacementRemove));
    ctrl.a[0] = false; ctrl.b[0] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::PlacementToggleRoom));
}

static void test_input_router_v051_principles() {
    rig::InputRouter r;
    rig::BodySlotFrame body;
    rig::ControllerSnapshot ctrl;
    rig::WorldInputState ws;

    // 1. Left-hand grab with grabbable focus emits GrabPress, NOT Shift.
    ws.has_grabbable_focus[0] = true;
    ctrl.grip[0] = true;
    auto o = r.tick(ctrl, ws, body, 0.011);
    CHECK(!o.shift_active);
    CHECK(has_cmd(o, rig::CommandKind::GrabPress));
    ctrl.grip[0] = false;
    ws.has_grabbable_focus[0] = false;
    r.tick(ctrl, ws, body, 0.011);

    // 2. Full InteractTwo lifecycle: Start -> Ongoing -> Trigger (0.50s) -> Complete.
    ctrl.a[0] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.05), rig::CommandKind::InteractTwoStart));
    bool saw_ongoing = false, saw_trigger = false;
    for (int i = 0; i < 12; ++i) {
        auto step = r.tick(ctrl, ws, body, 0.05);
        if (has_cmd(step, rig::CommandKind::InteractTwoOngoing)) saw_ongoing = true;
        if (has_cmd(step, rig::CommandKind::InteractTwoTrigger)) saw_trigger = true;
    }
    CHECK(saw_ongoing && saw_trigger);
    ctrl.a[0] = false;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.05), rig::CommandKind::InteractTwoComplete));

    // Context interrupt cancels active InteractTwo cleanly.
    ctrl.a[0] = true;
    r.tick(ctrl, ws, body, 0.05);
    ws.menu_or_radial_open = true;
    auto interrupt = r.tick(ctrl, ws, body, 0.05);
    CHECK(interrupt.bridge.passthrough_all);
    CHECK(has_cmd(interrupt, rig::CommandKind::InteractTwoCancel));
    ws.menu_or_radial_open = false;
    ctrl.a[0] = false;
    r.tick(ctrl, ws, body, 0.05);

    // 3. Shift chords: non-ballistic armed R-Trigger -> ThrowItem; ballistic -> Reload.
    ctrl.grip[0] = true;
    r.tick(ctrl, ws, body, 0.011);
    ws.has_equipped_weapon = true;
    ws.equipped_is_ballistic = false;
    ctrl.trigger[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::ThrowItem));
    ctrl.trigger[1] = false;
    ws.equipped_is_ballistic = true;
    r.tick(ctrl, ws, body, 0.011);
    ctrl.trigger[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::Reload));
    ctrl.trigger[1] = false;

    // Shift + R-B long hold -> DropStowed.
    ctrl.b[1] = true;
    r.tick(ctrl, ws, body, 0.05);
    bool drop_stowed = false;
    for (int i = 0; i < 6; ++i) {
        if (has_cmd(r.tick(ctrl, ws, body, 0.10), rig::CommandKind::DropStowed)) drop_stowed = true;
    }
    CHECK(drop_stowed);
    ctrl.b[1] = false;

    // Shift + R-Grip long hold -> OpenMacroRadial.
    ctrl.grip[1] = true;
    r.tick(ctrl, ws, body, 0.05);
    bool macro_radial = false;
    for (int i = 0; i < 6; ++i) {
        if (has_cmd(r.tick(ctrl, ws, body, 0.10), rig::CommandKind::OpenMacroRadial)) macro_radial = true;
    }
    CHECK(macro_radial);
    ctrl.grip[1] = false;

    // Shift + Left X long hold -> LootAllOrInteractThree.
    ctrl.a[0] = true;
    r.tick(ctrl, ws, body, 0.05);
    bool loot_all = false;
    for (int i = 0; i < 6; ++i) {
        if (has_cmd(r.tick(ctrl, ws, body, 0.10), rig::CommandKind::LootAllOrInteractThree)) loot_all = true;
    }
    CHECK(loot_all);
    ctrl.a[0] = false;
    ctrl.grip[0] = false;
    r.tick(ctrl, ws, body, 0.05);

    // 4. Body-slot expansions: WristLeft Grip -> TrackingMenu; ChestLeft Trig hold -> EquipmentMenu; TempleRight Grip -> ToggleCameraView.
    body.zone[1] = rig::BodyZone::WristLeft;
    ctrl.grip[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::OpenTrackingMenu));
    ctrl.grip[1] = false;
    body.zone[1] = rig::BodyZone::TempleRight;
    r.tick(ctrl, ws, body, 0.011);
    ctrl.grip[1] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::ToggleCameraView));
    ctrl.grip[1] = false;
    body.zone[1] = rig::BodyZone::ChestLeft;
    r.tick(ctrl, ws, body, 0.011);
    ctrl.trigger[1] = true;
    r.tick(ctrl, ws, body, 0.05);
    bool eq_menu = false;
    for (int i = 0; i < 6; ++i) {
        if (has_cmd(r.tick(ctrl, ws, body, 0.10), rig::CommandKind::OpenEquipmentMenu)) eq_menu = true;
    }
    CHECK(eq_menu);
    ctrl.trigger[1] = false;
    body.zone[1] = rig::BodyZone::None;
    r.tick(ctrl, ws, body, 0.05);

    // 5. 3D Widget hovered -> Scroll, SecondaryClick, ReleaseWidgetFocus.
    ws.widget_hovered = true;
    ws.has_camera_widget_focus = true;
    ctrl.stick_y[1] = 0.8;
    ctrl.a[0] = true;
    ctrl.b[1] = true;
    auto wo = r.tick(ctrl, ws, body, 0.011);
    CHECK(has_cmd(wo, rig::CommandKind::WidgetScroll));
    CHECK(has_cmd(wo, rig::CommandKind::WidgetSecondaryClick));
    CHECK(has_cmd(wo, rig::CommandKind::ReleaseWidgetFocus));
    ws.widget_hovered = false;
    ws.has_camera_widget_focus = false;
    ctrl = {};
    r.tick(ctrl, ws, body, 0.011);

    // 6. Ladder safety + Companion radial + Cable mount.
    ws.on_ladder = true;
    body.zone[1] = rig::BodyZone::HipRight;
    ctrl.grip[1] = true;
    ctrl.b[1] = true;
    auto lo = r.tick(ctrl, ws, body, 0.011);
    CHECK(!has_cmd(lo, rig::CommandKind::HolsterSlot));
    CHECK(has_cmd(lo, rig::CommandKind::ExitLadder));
    ws.on_ladder = false;
    body.zone[1] = rig::BodyZone::None;
    ctrl = {};
    r.tick(ctrl, ws, body, 0.011);

    ws.focusing_companion = true;
    ctrl.a[0] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::OpenCompanionRadial));
    ws.focusing_companion = false;
    ctrl.a[0] = false;
    r.tick(ctrl, ws, body, 0.011);

    ws.focusing_cable = true;
    ctrl.a[0] = true;
    CHECK(has_cmd(r.tick(ctrl, ws, body, 0.011), rig::CommandKind::CableMountToggle));
}

static void test_input_router_fuzz_10k() {
    uint32_t seed = 0xC0FFEE42u;
    auto next_u = [&]() {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    };
    auto next_b = [&](unsigned pct) { return (next_u() % 100u) < pct; };
    auto next_axis = [&]() { return (static_cast<double>(next_u() % 2001u) - 1000.0) / 1000.0; };

    rig::BodySlotTracker bt;
    rig::InputRouter rt;
    rig::BodySlotsConfig bcfg;
    rig::InputRouterConfig rcfg;
    const HandPose hmd = make_hand(Vec3{0.0, 0.0, 170.0}, Rot{0.0, 0.0, 0.0});
    int passthrough_hits = 0;

    for (int step = 0; step < 10000; ++step) {
        rig::ControllerSnapshot ctrl;
        for (int i = 0; i < 2; ++i) {
            ctrl.grip[i]        = next_b(35);
            ctrl.trigger[i]     = next_b(35);
            ctrl.a[i]           = next_b(25);
            ctrl.b[i]           = next_b(25);
            ctrl.stick_click[i] = next_b(15);
            ctrl.stick_x[i]     = next_axis();
            ctrl.stick_y[i]     = next_axis();
        }
        rig::WorldInputState ws;
        ws.menu_or_radial_open     = next_b(15);
        ws.in_vehicle              = next_b(15);
        ws.placement_active        = next_b(15);
        ws.is_grabbing             = next_b(25);
        ws.can_stow_grabbed        = next_b(50);
        ws.is_stowing              = next_b(30);
        ws.has_equipped_weapon     = next_b(50);
        ws.equipped_is_ballistic   = ws.has_equipped_weapon && next_b(50);
        ws.has_closer_prop[0]      = next_b(20);
        ws.has_closer_prop[1]      = next_b(20);
        ws.has_grabbable_focus[0]  = next_b(25);
        ws.has_grabbable_focus[1]  = next_b(25);
        ws.ready_to_connect        = next_b(20);
        ws.widget_hovered          = next_b(15);
        ws.has_camera_widget_focus = next_b(10);
        ws.on_ladder               = next_b(10);
        ws.is_swimming             = next_b(10);
        ws.focusing_companion      = next_b(10);
        ws.focusing_cable          = next_b(15);

        rig::BodySlotSampleInput bin;
        bin.hmd = hmd;
        bin.hands[0] = make_hand(Vec3{next_axis() * 60.0, next_axis() * 50.0, 140.0 + next_axis() * 50.0}, Rot{});
        bin.hands[1] = make_hand(Vec3{next_axis() * 60.0, next_axis() * 50.0, 140.0 + next_axis() * 50.0}, Rot{});
        bin.grip[0] = ctrl.grip[0];
        bin.grip[1] = ctrl.grip[1];
        bin.carrying = ws.is_grabbing;
        bin.has_equipped_weapon = ws.has_equipped_weapon;
        bin.dt_s = 0.016;

        const rig::BodySlotFrame bf = bt.update(bin, bcfg);
        CHECK(std::isfinite(bf.hand_speed_cm_s[0]) && std::isfinite(bf.hand_speed_cm_s[1]));

        const rig::RouterOutput ro = rt.tick(ctrl, ws, bf, 0.016, rcfg);
        if (ws.menu_or_radial_open || ws.in_vehicle) {
            CHECK(ro.bridge.passthrough_all);
            CHECK(!ro.bridge.suppress_raw_x);
            ++passthrough_hits;
        }
        for (const auto& c : ro.commands) {
            CHECK(std::isfinite(c.value));
        }
    }
    CHECK(passthrough_hits > 1000);
}

int main() {
    std::printf("test_rig\n");
    test_offset_roundtrip();
    test_attachment_happy_path();
    test_attachment_backoff();
    test_attachment_lost_reattach();
    test_attachment_bounded_reattach_cycles();
    test_attachment_timeout();
    test_attachment_garbage();
    test_calibration_noisy();
    test_calibration_degenerate();
    test_calibration_partial_nan();
    test_calibration_two_point();
    test_aim_basic();
    test_aim_fallback();
    test_aim_rate_limit();
    test_aim_lag();
    test_aim_garbage();
    test_ik_two_bone_both_arms();
    test_ik_reach_clamping();
    test_ik_hand_mesh_frame_mirrored();
    test_ik_garbage();
    test_shoulder_stow_zone();
    test_virtual_hmd_presets();
    test_lumen_vr_presets();
    test_body_slots_all_8_zones();
    test_body_slots_gestures();
    test_input_router_context_passthrough();
    test_input_router_diegetic_slots();
    test_input_router_shift_chords();
    test_input_router_carrying_and_placement();
    test_input_router_v051_principles();
    test_input_router_fuzz_10k();
    std::printf("%s  checks=%d  failed=%d\n", g_fails == 0 ? "PASS" : "FAIL", g_checks, g_fails);
    return g_fails == 0 ? 0 : 1;
}
