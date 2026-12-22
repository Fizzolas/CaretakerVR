// CaretakerVR — interaction model unit tests. Own main(); no test framework.
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <algorithm>

#include "interaction/model.hpp"
#include "mock/MockHost.hpp"

using namespace cvr;
using namespace cvr::interaction;
using cvr::test::MockHost;

static int g_checks = 0;
static int g_fails = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        ++g_checks;                                                              \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);         \
            ++g_fails;                                                           \
        }                                                                        \
    } while (0)

#define CHECK_NEAR(a, b, tol)                                                    \
    do {                                                                         \
        ++g_checks;                                                              \
        const double _a = (a), _b = (b), _t = (tol);                             \
        if (!(std::fabs(_a - _b) <= _t)) {                                       \
            std::printf("FAIL %s:%d  |%g - %g| > %g\n", __FILE__, __LINE__, _a,  \
                        _b, _t);                                                 \
            ++g_fails;                                                           \
        }                                                                        \
    } while (0)

static const Quat kId{};
static const double kDt = 1.0 / 90.0;

static int si(Side s) { return s == Side::Right ? 1 : 0; }

static bool has_event(const Model& m, EventKind k) {
    for (const auto& e : m.events()) {
        if (e.kind == k) return true;
    }
    return false;
}

static bool has_haptic(const Model& m, double amp, double secs) {
    for (const auto& h : m.haptics()) {
        if (std::fabs(h.amplitude - amp) < 0.02 && std::fabs(h.seconds - secs) < 0.005)
            return true;
    }
    return false;
}

static void add_candidate(FrameInput& in, Side s, uint64_t actor, Vec3 pt, double size,
                          bool blocked = false, double mass = 0.0) {
    HandInput& h = in.hands[si(s)];
    if (h.candidate_count >= 8) return;
    Candidate& c = h.candidates[h.candidate_count++];
    c.actor = actor;
    c.point = pt;
    c.size_hint = size;
    c.blocked = blocked;
    c.mass_kg = mass;
}

static void aim_rack_hose(MockHost& host) {
    host.aim_hand(Side::Right, Vec3{18, 18, 126}, Vec3{32, 18, 126});
}

// 1. Reach envelope + blocked traces.
static void test_reach_envelope_and_block() {
    {
        MockHost host;
        Model m;
        m.add_object(ObjectDesc{7, 5.0, 0.40, 0.30, 0});
        host.set_hand_pose(Side::Right, Vec3{75, 18, 155}, kId);
        FrameInput in;
        add_candidate(in, Side::Right, 7, Vec3{85, 18, 155}, 0.5);
        m.tick(host, in, kDt);
        CHECK(m.focus(Side::Right).active);
        CHECK(m.focus(Side::Right).in_reach);
        CHECK(m.state() == State::Focused);

        in.hands[1].grab_pressed = true;
        m.tick(host, in, kDt);
        CHECK(m.state() == State::Reaching);
        CHECK(has_haptic(m, 0.35, 0.12));
        CHECK(has_event(m, EventKind::Grab));

        in.hands[1].grab_pressed = false;
        m.tick(host, in, kDt);
        CHECK(m.state() == State::Held);
        CHECK(m.grip_count() == 1);
        CHECK(m.held_actor() == 7);
    }
    {
        // 97 cm from the shoulder: focusable, not graspable.
        MockHost host;
        Model m;
        host.set_hand_pose(Side::Right, Vec3{85, 18, 155}, kId);
        FrameInput in;
        add_candidate(in, Side::Right, 7, Vec3{95, 18, 155}, 0.5);
        m.tick(host, in, kDt);
        CHECK(m.focus(Side::Right).active);
        CHECK(!m.focus(Side::Right).in_reach);

        in.hands[1].grab_pressed = true;
        m.tick(host, in, kDt);
        CHECK(m.state() == State::Focused);
        CHECK(!m.gripping(Side::Right));
        CHECK(has_event(m, EventKind::GrabRejected));
        CHECK(has_haptic(m, 0.2, 0.06));
        CHECK_NEAR(m.object().pos.x, 0.0, 1e-12); // nothing teleported to the hand
    }
    {
        // Blocked candidate: in reach, but a wall is between.
        MockHost host;
        Model m;
        host.set_hand_pose(Side::Right, Vec3{0, 0, 155}, kId);
        host.add_wall(Vec3{3, -20, 140}, Vec3{5, 20, 170});
        host.add_prop(MockHost::Prop{15, "panel", Vec3{15, 0, 155}, 2.0, 0.3, 0.03, 0, true});
        FrameInput in;
        m.tick(host, in, kDt);
        CHECK(m.focus(Side::Right).active);
        CHECK(m.focus(Side::Right).blocked);
        CHECK(m.focus(Side::Right).in_reach);

        in.hands[1].grab_pressed = true;
        m.tick(host, in, kDt);
        CHECK(!m.gripping(Side::Right));
        CHECK(m.state() != State::Reaching);
        CHECK(has_event(m, EventKind::GrabRejected));
        CHECK(has_haptic(m, 0.2, 0.06));
    }
}

// 2. Focus scoring + 0.15 hysteresis.
static void test_focus_scoring_hysteresis() {
    MockHost host;
    Model m;
    host.set_hand_pose(Side::Right, Vec3{0, 0, 155}, kId);

    const Vec3 a10{50.0 * std::cos(10.0 * 3.14159265358979 / 180.0),
                   50.0 * std::sin(10.0 * 3.14159265358979 / 180.0), 155};
    const Vec3 a20{50.0 * std::cos(20.0 * 3.14159265358979 / 180.0),
                   50.0 * std::sin(20.0 * 3.14159265358979 / 180.0), 155};
    const Vec3 b0{50, 0, 155};

    FrameInput in;
    add_candidate(in, Side::Right, 10, a10, 0.2);
    m.tick(host, in, kDt);
    CHECK(m.focus(Side::Right).active);
    CHECK(m.focus(Side::Right).actor == 10);
    CHECK_NEAR(m.focus(Side::Right).score, 0.6828, 0.002);

    // B beats A by ~0.1355 < 0.15: incumbent keeps focus.
    in = FrameInput{};
    add_candidate(in, Side::Right, 10, a10, 0.2);
    add_candidate(in, Side::Right, 11, b0, 0.9);
    m.tick(host, in, kDt);
    CHECK(m.focus(Side::Right).actor == 10);

    // A drifts to 20 degrees: B now wins by ~0.166 > 0.15.
    in = FrameInput{};
    add_candidate(in, Side::Right, 10, a20, 0.2);
    add_candidate(in, Side::Right, 11, b0, 0.9);
    m.tick(host, in, kDt);
    CHECK(m.focus(Side::Right).actor == 11);
    CHECK_NEAR(m.focus(Side::Right).score, 0.8183, 0.002);
    CHECK(has_event(m, EventKind::FocusGained));
}

// 3. State machine + 1:1 kinematic follow, release path.
static void test_state_machine_and_follow() {
    MockHost host;
    Model m;
    m.add_object(ObjectDesc{1, 8.2, 0.55, 0.55, 1});
    aim_rack_hose(host);

    FrameInput in;
    m.tick(host, in, kDt);
    CHECK(m.state() == State::Focused);
    CHECK(m.focus(Side::Right).actor == 1);

    in.hands[1].grab_pressed = true;
    m.tick(host, in, kDt);
    CHECK(m.state() == State::Reaching);
    {
        bool actor_ok = false;
        for (const auto& e : m.events()) {
            if (e.kind == EventKind::Grab && e.actor == 1) actor_ok = true;
        }
        CHECK(actor_ok); // the grab event names the prop, not zero
    }

    in.hands[1].grab_pressed = false;
    m.tick(host, in, kDt);
    CHECK(m.state() == State::Held);
    const Vec3 grab_pos = m.object().pos;
    const Vec3 grab_hand{18, 18, 126};
    const Vec3 local0 = quat_rotate(quat_conj(kId), grab_pos - grab_hand);

    // Carry in 6DoF: move and yaw. The hand-local offset must not drift.
    for (int k = 1; k <= 30; ++k) {
        const double yaw = k * 2.0;
        const Quat q = quat_from_yaw_pitch(yaw, 0);
        host.set_hand_pose(Side::Right,
                           Vec3{18 + k * 0.3, 18 - k * 0.1, 126 + k * 0.2}, q);
        m.tick(host, in, kDt);
        CHECK(m.state() == State::Held);
        const Vec3 local = quat_rotate(
            quat_conj(q), m.object().pos - Vec3{18 + k * 0.3, 18 - k * 0.1, 126 + k * 0.2});
        CHECK_NEAR(local.x, local0.x, 1e-6);
        CHECK_NEAR(local.y, local0.y, 1e-6);
        CHECK_NEAR(local.z, local0.z, 1e-6);
        CHECK(is_finite(m.object().pos));
        CHECK(is_finite(m.object().rot));
    }

    in.hands[1].release_pressed = true;
    m.tick(host, in, kDt);
    CHECK(m.state() == State::Releasing);
    CHECK(has_event(m, EventKind::Release));
    CHECK(m.held_actor() == 0);
    CHECK(!m.object().held);

    in.hands[1].release_pressed = false;
    m.tick(host, in, kDt);
    CHECK(m.state() == State::Idle);
}

// 4. Over-mass: HeldAnchored, spring tether, bounded per-tick motion.
static void test_mass_limit_tether() {
    MockHost host;
    Model m;
    m.add_object(ObjectDesc{3, 48.0, 0.40, 0.35, 0});
    host.set_hand_pose(Side::Right, Vec3{75, 18, 155}, kId);

    FrameInput in;
    add_candidate(in, Side::Right, 3, Vec3{85, 18, 155}, 0.35, false, 48.0);
    m.tick(host, in, kDt);
    in.hands[1].grab_pressed = true;
    m.tick(host, in, kDt);
    in.hands[1].grab_pressed = false;
    m.tick(host, in, kDt);
    CHECK(m.state() == State::HeldAnchored);
    CHECK(has_event(m, EventKind::HeavyLift));

    double prev_x = m.object().pos.x;
    double max_step_m = 0.0;
    for (int k = 1; k <= 30; ++k) {
        host.set_hand_pose(Side::Right, Vec3{75.0 + k, 18, 155}, kId);
        m.tick(host, in, kDt);
        const double step_m = std::fabs(m.object().pos.x - prev_x) * 0.01;
        max_step_m = std::max(max_step_m, step_m);
        prev_x = m.object().pos.x;
        CHECK(is_finite(m.object().pos));
        CHECK(m.state() == State::HeldAnchored);
    }
    const double moved_m = (m.object().pos.x - 85.0) * 0.01;
    CHECK(moved_m > 0.001);   // it does respond
    CHECK(moved_m < 0.25);    // but it resists: the hand moved 0.30 m
    CHECK(max_step_m <= 0.5 * kDt + 1e-6);

    // Pull harder / hold: the heavy-lift haptic ramps up.
    double first_amp = -1.0, last_amp = -1.0;
    for (int k = 0; k < 60; ++k) {
        m.tick(host, in, kDt);
        for (const auto& h : m.haptics()) {
            if (h.seconds == 0.04) {
                if (first_amp < 0) first_amp = h.amplitude;
                last_amp = h.amplitude;
            }
        }
    }
    CHECK(first_amp > 0.0);
    CHECK(last_amp > first_amp + 0.02);
    CHECK(last_amp <= 0.5001);
}

// 5. Velocity guard: a fast hand drops the prop instead of slinging it.
static void test_velocity_guard() {
    MockHost host;
    Model m;
    m.add_object(ObjectDesc{7, 5.0, 0.4, 0.3, 0});
    host.set_hand_pose(Side::Right, Vec3{75, 18, 155}, kId);
    FrameInput in;
    add_candidate(in, Side::Right, 7, Vec3{85, 18, 155}, 0.3);
    m.tick(host, in, kDt);
    in.hands[1].grab_pressed = true;
    m.tick(host, in, kDt);
    in.hands[1].grab_pressed = false;
    m.tick(host, in, kDt);
    CHECK(m.state() == State::Held);

    const Vec3 before = m.object().pos;
    host.set_hand_pose(Side::Right, Vec3{185, 18, 155}, kId); // 1 m in one tick
    in.hands[1].candidate_count = 0;
    m.tick(host, in, kDt);
    CHECK(has_event(m, EventKind::VelocityRelease));
    CHECK(m.state() == State::Releasing);
    CHECK(m.held_actor() == 0);
    CHECK_NEAR(m.object().pos.x, before.x, 1e-9); // the prop was not slung

    m.tick(host, in, kDt);
    CHECK(m.state() == State::Idle);
}

// 6. Two hands: midpoint aim, axis rotation, weaker-hand release.
static void test_two_hand() {
    Params p;
    p.grip_strength[0] = 0.5; // Left is always the weaker hand here
    p.grip_strength[1] = 1.0;
    Model m(p);
    MockHost host;
    m.add_object(ObjectDesc{7, 5.0, 0.50, 0.4, 0});
    host.set_hand_pose(Side::Left, Vec3{50, 0, 150}, kId);
    host.set_hand_pose(Side::Right, Vec3{90, 0, 150}, kId);

    FrameInput in;
    add_candidate(in, Side::Left, 7, Vec3{70, 0, 150}, 0.4);
    add_candidate(in, Side::Right, 7, Vec3{70, 0, 150}, 0.4);
    m.tick(host, in, kDt);

    in.hands[0].grab_pressed = true;
    m.tick(host, in, kDt);
    in.hands[0].grab_pressed = false;
    m.tick(host, in, kDt);
    CHECK(m.state() == State::Held);
    CHECK(m.gripping(Side::Left));

    in.hands[1].grab_pressed = true;
    m.tick(host, in, kDt);
    in.hands[1].grab_pressed = false;
    CHECK(m.grip_count() == 2);
    CHECK(m.state() == State::Held);
    CHECK_NEAR(m.object().pos.x, 70.0, 0.5);
    const Vec3 axis = quat_rotate(m.object().rot, Vec3{1, 0, 0});
    CHECK(axis.x > 0.99);

    // Separate the hands past the prop bounds (0.50 m).
    bool left_released = false;
    for (int k = 1; k <= 70; ++k) {
        host.set_hand_pose(Side::Right, Vec3{90, k * 1.0, 150}, kId);
        m.tick(host, in, kDt);
        if (!m.gripping(Side::Left) && m.gripping(Side::Right)) {
            left_released = true;
            break;
        }
    }
    CHECK(left_released);
    CHECK(m.grip_count() == 1);
    CHECK(m.state() == State::Held);
    CHECK(has_event(m, EventKind::WeakHandRelease));
    CHECK(is_finite(m.object().pos));
}

// 7. Socket: ReadyToConnect on proximity, snap only on explicit connect.
static void test_socket_connect() {
    MockHost host;
    Model m;
    m.add_object(ObjectDesc{1, 8.2, 0.50, 0.55, 1});
    Socket s;
    s.id = 100;
    s.pos = Vec3{36, 18, 130};
    s.rot = Rot{0, 0, 0};
    s.radius_m = 0.08;
    s.tag = 1;
    m.set_sockets({s});

    aim_rack_hose(host);
    FrameInput in;
    m.tick(host, in, kDt);
    in.hands[1].grab_pressed = true;
    m.tick(host, in, kDt);
    in.hands[1].grab_pressed = false;
    m.tick(host, in, kDt);
    CHECK(m.state() == State::Held);

    bool saw_ready = false;
    for (int k = 1; k <= 10; ++k) {
        host.set_hand_pose(Side::Right, Vec3{18 + k * 0.2, 18, 126}, kId);
        m.tick(host, in, kDt);
        if (m.state() == State::ReadyToConnect) saw_ready = true;
    }
    CHECK(saw_ready);
    CHECK(m.state() == State::ReadyToConnect);
    CHECK(m.ready_socket() == 100);
    CHECK(has_event(m, EventKind::ReadyToConnect) || saw_ready);

    const Vec3 held = m.object().pos;
    for (int k = 0; k < 40; ++k) {
        m.tick(host, in, kDt);
        CHECK(m.state() == State::ReadyToConnect);
        CHECK(!has_event(m, EventKind::Connected));
        CHECK_NEAR(m.object().pos.x, held.x, 1e-9);
        CHECK_NEAR(m.object().pos.y, held.y, 1e-9);
        CHECK_NEAR(m.object().pos.z, held.z, 1e-9);
    }

    in.hands[1].connect_pressed = true;
    m.tick(host, in, kDt);
    in.hands[1].connect_pressed = false;
    CHECK(has_event(m, EventKind::Connected));
    CHECK(m.state() == State::Releasing);
    CHECK_NEAR(m.object().pos.x, s.pos.x, 1e-9);
    CHECK_NEAR(m.object().pos.y, s.pos.y, 1e-9);
    CHECK_NEAR(m.object().pos.z, s.pos.z, 1e-9);
    const Quat want = quat_from_rot(s.rot);
    const double qdot = std::fabs(m.object().rot.x * want.x + m.object().rot.y * want.y +
                                  m.object().rot.z * want.z + m.object().rot.w * want.w);
    CHECK(qdot > 0.999999);

    m.tick(host, in, kDt);
    CHECK(m.state() == State::Idle || m.state() == State::Focused);
    CHECK(!m.object().held);
    CHECK(!m.gripping(Side::Right));

    // Incompatible tag: never enters ReadyToConnect, never connects.
    Model m2;
    m2.add_object(ObjectDesc{1, 8.2, 0.50, 0.55, 1});
    Socket bad = s;
    bad.id = 101;
    bad.tag = 2;
    m2.set_sockets({bad});
    MockHost h2;
    aim_rack_hose(h2);
    FrameInput in2;
    m2.tick(h2, in2, kDt);
    in2.hands[1].grab_pressed = true;
    m2.tick(h2, in2, kDt);
    in2.hands[1].grab_pressed = false;
    m2.tick(h2, in2, kDt);
    for (int k = 1; k <= 10; ++k) {
        h2.set_hand_pose(Side::Right, Vec3{18 + k * 0.2, 18, 126}, kId);
        m2.tick(h2, in2, kDt);
    }
    CHECK(m2.state() == State::Held);
    CHECK(m2.ready_socket() == 0);
}

// 8. Degradation ladder, all three rungs.
static void test_degradation_ladder() {
    MockHost host;
    Model m;
    m.add_object(ObjectDesc{1, 8.2, 0.55, 0.55, 1});
    aim_rack_hose(host);
    FrameInput in;
    m.tick(host, in, kDt);
    CHECK(m.rung_of(Verb::Grab, host) == Rung::Verb);

    host.set_verb_available(Verb::Grab, false);
    CHECK(m.rung_of(Verb::Grab, host) == Rung::FocusOnly);
    in.hands[1].grab_pressed = true;
    m.tick(host, in, kDt);
    CHECK(m.state() == State::Focused);
    CHECK(has_event(m, EventKind::Degraded));
    CHECK(has_haptic(m, 0.2, 0.06));

    in.hands[1].grab_pressed = false;
    m.set_synthetic_available(Verb::Grab, true);
    CHECK(m.rung_of(Verb::Grab, host) == Rung::SyntheticInput);
    in.hands[1].grab_pressed = true;
    m.tick(host, in, kDt);
    CHECK(m.state() == State::Reaching);
    CHECK(!m.actions().empty());
    CHECK(m.actions().back().rung == Rung::SyntheticInput);
    in.hands[1].grab_pressed = false;
    m.tick(host, in, kDt);
    CHECK(m.state() == State::Held);

    host.set_verb_available(Verb::Grab, true);
    CHECK(m.rung_of(Verb::Grab, host) == Rung::Verb);
}

// 9. Invalid poses / NaN inputs never corrupt state.
static void test_invalid_poses() {
    {
        MockHost host;
        Model m;
        m.add_object(ObjectDesc{1, 8.2, 0.55, 0.55, 1});
        aim_rack_hose(host);
        FrameInput in;
        m.tick(host, in, kDt);
        CHECK(m.focus(Side::Right).active);

        host.set_hand_pose(Side::Right, Vec3{std::nan(""), 0, 0}, kId);
        m.tick(host, in, kDt);
        CHECK(!m.focus(Side::Right).active);
        CHECK(m.state() == State::Idle);

        aim_rack_hose(host);
        m.tick(host, in, kDt);
        CHECK(m.focus(Side::Right).active);
    }
    {
        // Zero quaternion is not a pose.
        MockHost host;
        Model m;
        m.add_object(ObjectDesc{1, 8.2, 0.55, 0.55, 1});
        aim_rack_hose(host);
        FrameInput in;
        m.tick(host, in, kDt);
        host.set_hand_pose(Side::Right, Vec3{18, 18, 126}, Quat{0, 0, 0, 0});
        m.tick(host, in, kDt);
        CHECK(!m.focus(Side::Right).active);
    }
    {
        // Held: NaN hand -> grace ticks, then Lost; the object pose stays finite.
        MockHost host;
        Model m;
        m.add_object(ObjectDesc{1, 8.2, 0.55, 0.55, 1});
        aim_rack_hose(host);
        FrameInput in;
        m.tick(host, in, kDt);
        in.hands[1].grab_pressed = true;
        m.tick(host, in, kDt);
        in.hands[1].grab_pressed = false;
        m.tick(host, in, kDt);
        CHECK(m.state() == State::Held);

        host.set_hand_pose(Side::Right, Vec3{std::nan(""), 0, 0}, kId);
        for (int k = 0; k < m.params().max_bad_poses; ++k) {
            m.tick(host, in, kDt);
            CHECK(is_finite(m.object().pos));
            CHECK(is_finite(m.object().rot));
        }
        CHECK(m.state() == State::Lost);
        CHECK(m.held_actor() == 0);
        CHECK(has_event(m, EventKind::Lost));

        aim_rack_hose(host);
        m.tick(host, in, kDt);
        CHECK(m.state() == State::Idle);

        // NaN candidate point is ignored.
        FrameInput bad;
        bad.hands[1].candidate_count = 1;
        bad.hands[1].candidates[0].actor = 9;
        bad.hands[1].candidates[0].point = Vec3{std::nan(""), 0, 0};
        m.tick(host, bad, kDt);
        CHECK(!m.focus(Side::Right).active);

        // NaN dt is rejected without touching state.
        const State before = m.state();
        const long long ticks = m.tick_count();
        m.tick(host, in, std::nan(""));
        CHECK(m.state() == before);
        CHECK(m.tick_count() == ticks);
        CHECK(m.bad_ticks() == 1);
    }
    {
        // NaN mass must not create a NaN object pose.
        MockHost host;
        Model m;
        host.set_hand_pose(Side::Right, Vec3{75, 18, 155}, kId);
        FrameInput in;
        add_candidate(in, Side::Right, 7, Vec3{85, 18, 155}, 0.3, false, std::nan(""));
        m.tick(host, in, kDt);
        in.hands[1].grab_pressed = true;
        m.tick(host, in, kDt);
        in.hands[1].grab_pressed = false;
        m.tick(host, in, kDt);
        CHECK(m.state() == State::Held);
        CHECK(is_finite(m.object().pos));
        CHECK(is_finite(m.object().rot));
    }
}

// 10. Level reset is total and clean.
static void test_level_reset() {
    MockHost host;
    Model m;
    m.add_object(ObjectDesc{1, 8.2, 0.55, 0.55, 1});
    aim_rack_hose(host);
    FrameInput in;
    m.tick(host, in, kDt);
    in.hands[1].grab_pressed = true;
    m.tick(host, in, kDt);
    in.hands[1].grab_pressed = false;
    m.tick(host, in, kDt);
    CHECK(m.state() == State::Held);

    m.reset();
    CHECK(m.state() == State::Idle);
    CHECK(m.grip_count() == 0);
    CHECK(m.held_actor() == 0);
    CHECK(!m.object().held);
    CHECK(!m.focus(Side::Left).active);
    CHECK(!m.focus(Side::Right).active);
    CHECK(has_event(m, EventKind::LevelReset));

    // Still usable after reset (world data must be re-registered by the driver).
    m.add_object(ObjectDesc{1, 8.2, 0.55, 0.55, 1});
    FrameInput fresh;
    m.tick(host, fresh, kDt);
    CHECK(m.state() == State::Focused);
    fresh.hands[1].grab_pressed = true;
    m.tick(host, fresh, kDt);
    fresh.hands[1].grab_pressed = false;
    m.tick(host, fresh, kDt);
    CHECK(m.state() == State::Held);

    // World goes away (level travel): clean no-op, no stuck grip.
    host.set_world_ready(false);
    m.tick(host, fresh, kDt);
    CHECK(m.state() == State::Idle);
    CHECK(m.grip_count() == 0);
    CHECK(m.held_actor() == 0);
}

// 11. A held prop never ends up inside a wall the trace reports as blocked.
static void test_no_geometry_penetration() {
    MockHost host;
    host.clear_props();
    host.clear_walls();
    host.add_prop(MockHost::Prop{9, "pipe", Vec3{40, 0, 150}, 5.0, 0.5, 0.0, 0, true});
    host.add_wall(Vec3{60, -20, 130}, Vec3{62, 20, 170});
    host.set_hand_pose(Side::Right, Vec3{25, 0, 150}, kId);

    Model m;
    m.add_object(ObjectDesc{9, 5.0, 0.5, 0.5, 0});
    FrameInput in;
    m.tick(host, in, kDt);
    CHECK(m.focus(Side::Right).actor == 9);
    in.hands[1].grab_pressed = true;
    m.tick(host, in, kDt);
    in.hands[1].grab_pressed = false;
    m.tick(host, in, kDt);
    CHECK(m.state() == State::Held);

    bool saw_block = false;
    double max_object_x = 0.0;
    for (int k = 0; k <= 80; ++k) {
        host.set_hand_pose(Side::Right, Vec3{25 + k * 0.5, 0, 150}, kId);
        in.object_obstruction_m = host.segment_clearance(
            m.object().pos, m.predicted_object_pos(host), m.held_actor());
        m.tick(host, in, kDt);
        if (has_event(m, EventKind::Block)) saw_block = true;
        max_object_x = std::max(max_object_x, m.object().pos.x);
        CHECK(!host.inside_any_wall(m.object().pos));
        CHECK(m.object().pos.x < 60.0);
        CHECK(is_finite(m.object().pos));
    }
    CHECK(saw_block);
    CHECK(max_object_x > 50.0);
    CHECK(m.state() == State::Held);
}

int main() {
    test_reach_envelope_and_block();
    test_focus_scoring_hysteresis();
    test_state_machine_and_follow();
    test_mass_limit_tether();
    test_velocity_guard();
    test_two_hand();
    test_socket_connect();
    test_degradation_ladder();
    test_invalid_poses();
    test_level_reset();
    test_no_geometry_penetration();

    std::printf("test_interaction: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails == 0 ? 0 : 1;
}
