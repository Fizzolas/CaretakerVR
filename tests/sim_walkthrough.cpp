// CaretakerVR — scripted 60-second walkthrough against MockHost.
//
// 5400 ticks at 90 Hz: enter world, focus the body-rack hose, grab, carry in
// 6DoF, jam it against a bulkhead, route around, connect to a socket, lift a
// 48 kg battery, two-hand a spare hose, fling-guard, tracking loss, ladder
// degradation, level change. Every tick checks the physical invariants.
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <string>

#include "interaction/model.hpp"
#include "mock/MockHost.hpp"

using namespace cvr;
using namespace cvr::interaction;
using cvr::test::MockHost;

static const double kDt = 1.0 / 90.0;
static const int kTotalTicks = 5400;

static int g_fail = 0;
static int g_checks = 0;

static void check(bool ok, const char* what, int tick) {
    ++g_checks;
    if (!ok) {
        std::printf("FAIL t=%d  %s\n", tick, what);
        ++g_fail;
    }
}

static Vec3 lerp(Vec3 a, Vec3 b, double u) {
    u = u < 0 ? 0 : (u > 1 ? 1 : u);
    return a + (b - a) * u;
}

static double ease(double u) {
    u = u < 0 ? 0 : (u > 1 ? 1 : u);
    return u * u * (3.0 - 2.0 * u);
}

struct Sim {
    MockHost host;
    Model model;
    FrameInput in;
    int tick = 0;

    Vec3 prev_obj;
    uint64_t prev_actor = 0;
    bool prev_held = false;

    bool saw_focus = false, saw_held = false, saw_block = false, saw_socket = false;
    bool saw_connected = false, saw_heavy = false, saw_two_hand = false;
    bool saw_velocity = false, saw_lost = false, saw_degraded = false;
    bool saw_reset = false, saw_snap = false;

    Sim() {
        Params p;
        p.grip_strength[0] = 0.6; // left is the weaker hand
        model.set_params(p);
        register_world();

        host.set_pawn(Vec3{0, 0, 0}, Rot{});
        host.set_hmd_pose(Vec3{0, 0, 170}, Quat{});
        host.set_hand_pose(Side::Left, Vec3{20, -20, 120}, Quat{});
        host.set_hand_pose(Side::Right, Vec3{20, 20, 120}, Quat{});
    }

    void register_world() {
        model.add_object(ObjectDesc{1, 8.2, 0.55, 0.55, 1}); // rack hose
        model.add_object(ObjectDesc{2, 7.5, 0.50, 0.50, 1}); // spare hose
        model.add_object(ObjectDesc{3, 48.0, 0.45, 0.35, 0});
        model.add_object(ObjectDesc{4, 4.5, 0.35, 0.30, 0});
        Socket a;
        a.id = 100;
        a.pos = Vec3{110, 0, 110};
        a.rot = Rot{0, 90, 0};
        a.radius_m = 0.08;
        a.tag = 1;
        Socket b;
        b.id = 101;
        b.pos = Vec3{110, 45, 110};
        b.rot = Rot{0, 0, 0};
        b.radius_m = 0.08;
        b.tag = 2;
        model.set_sockets({a, b});
    }

    void edge_clear() {
        for (int i = 0; i < 2; ++i) {
            in.hands[i].grab_pressed = false;
            in.hands[i].release_pressed = false;
            in.hands[i].connect_pressed = false;
        }
    }

    Vec3 frozen;
    int frozen_phase = -1;
    Vec3 freeze_target(int phase, uint64_t id) {
        if (frozen_phase != phase) {
            const MockHost::Prop* p = host.prop(id);
            frozen = p ? p->pos : Vec3{60, 0, 100};
            frozen_phase = phase;
        }
        return frozen;
    }

    void tick_once(int t) {
        tick = t;
        in.object_obstruction_m = -1.0;
        if (model.grip_count() > 0 && model.held_actor() != 0) {
            const Vec3 want = model.predicted_object_pos(host);
            in.object_obstruction_m =
                host.segment_clearance(model.object().pos, want, model.held_actor());
        }

        model.tick(host, in, kDt);

        for (const auto& h : model.haptics()) host.haptic(h.side, h.amplitude, h.seconds);
        for (const auto& a : model.actions()) {
            if (a.rung == Rung::FocusOnly) continue;
            VerbArgs args;
            args.hand = a.side;
            args.target_actor = a.actor;
            args.world_point = a.point;
            host.verb_invoke(a.verb, args);
        }
        if (model.object().held && model.held_actor() != 0) {
            host.set_actor_transform(model.held_actor(), model.object().pos, Rot{});
        }

        observe();
        edge_clear();
    }

    void observe() {
        const State st = model.state();
        const ObjectPose& o = model.object();

        if (model.focus(Side::Left).active || model.focus(Side::Right).active) saw_focus = true;
        if (st == State::Held) saw_held = true;
        if (st == State::HeldAnchored) saw_heavy = true;
        if (st == State::ReadyToConnect) saw_socket = true;
        if (st == State::Lost) saw_lost = true;
        if (model.grip_count() == 2) saw_two_hand = true;

        for (const auto& e : model.events()) {
            switch (e.kind) {
                case EventKind::Block: saw_block = true; break;
                case EventKind::Connected:
                    saw_connected = true;
                    saw_snap = true;
                    break;
                case EventKind::VelocityRelease: saw_velocity = true; break;
                case EventKind::Degraded: saw_degraded = true; break;
                case EventKind::LevelReset: saw_reset = true; break;
                default: break;
            }
        }

        const bool held = o.held && model.held_actor() != 0;
        if (held) {
            check(is_finite(o.pos), "held object pos finite", tick);
            check(is_finite(o.rot), "held object rot finite", tick);
            check(!host.inside_any_wall(o.pos), "held object outside geometry", tick);
            check(st == State::Held || st == State::HeldAnchored ||
                      st == State::ReadyToConnect,
                  "held state coherent", tick);
            if (prev_held && prev_actor == model.held_actor()) {
                const double step_m = length(o.pos - prev_obj) * host.world_to_metres();
                check(step_m <= 6.5 * kDt + 1e-6, "held object does not teleport", tick);
            }
        }
        if (st == State::Held || st == State::HeldAnchored || st == State::ReadyToConnect) {
            check(model.grip_count() > 0, "holding state has a grip", tick);
            check(model.held_actor() != 0, "holding state has an actor", tick);
        }
        if (st == State::ReadyToConnect) {
            check(model.ready_socket() != 0, "ready socket set", tick);
        }
        // 6DoF carry: the hand-local grab offset must be exactly preserved.
        if (tick > 420 && tick < 720 && st == State::Held) {
            const HandPose h = host.hand(Side::Right);
            const Vec3 local =
                quat_rotate(quat_conj(quat_norm(h.rot)), o.pos - h.pos);
            static Vec3 first_local{0, 0, 0};
            static bool have_local = false;
            if (!have_local) {
                first_local = local;
                have_local = true;
            }
            check(std::fabs(local.x - first_local.x) < 0.01 &&
                      std::fabs(local.y - first_local.y) < 0.01 &&
                      std::fabs(local.z - first_local.z) < 0.01,
                  "grab offset is fixed", tick);
        }
        prev_held = held;
        prev_actor = held ? model.held_actor() : 0;
        prev_obj = o.pos;
    }
};


int main() {
    Sim s;

    for (int t = 0; t < kTotalTicks; ++t) {
        // --- 0..2 s: enter the world, hands at rest -------------------------
        if (t < 180) {
            // nothing
        }
        // --- 2..4 s: right hand to the body rack ----------------------------
        else if (t < 360) {
            const double u = (t - 180) / 180.0;
            const Vec3 wrist = lerp(Vec3{20, 20, 120}, Vec3{18, 18, 126}, ease(u));
            s.host.aim_hand(Side::Right, wrist, Vec3{32, 18, 126});
        }
        // --- 4..4.5 s: grab ---------------------------------------------------
        else if (t < 405) {
            s.host.aim_hand(Side::Right, Vec3{18, 18, 126}, Vec3{32, 18, 126});
            if (t == 360) {
                s.in.hands[1].grab_pressed = true;
                check(s.model.state() != State::Held, "grab is not instantaneous", t);
            }
        }
        // --- 4.5..8 s: 6DoF carry with rotation ------------------------------
        else if (t < 720) {
            const double u = (t - 405) / 315.0;
            const Vec3 wrist = lerp(Vec3{18, 18, 126}, Vec3{42, 8, 144}, ease(u));
            const double yaw = 25.0 * std::sin(3.14159265358979 * u);
            const double pitch = 10.0 * std::sin(3.14159265358979 * u);
            s.host.set_hand_pose(Side::Right, wrist, quat_from_yaw_pitch(yaw, pitch));
            check(s.model.state() == State::Held, "carry keeps Held", t);
        }
        // --- 8..12 s: walk forward and jam the hose into the bulkhead --------
        else if (t < 1080) {
            const double u = (t - 720) / 360.0;
            s.host.set_pawn(Vec3{lerp(Vec3{0, 0, 0}, Vec3{45, 0, 0}, ease(u)).x, 0, 0}, Rot{});
            s.host.set_hmd_pose(Vec3{s.host.pawn_location().x, 0, 170}, Quat{});
            const Vec3 wrist = lerp(Vec3{42, 8, 144}, Vec3{55, 0, 115}, ease(u));
            s.host.set_hand_pose(Side::Right, wrist, quat_from_yaw_pitch(0, 0));
            if (t > 900) {
                check(s.model.object().pos.x < 60.0, "hose stays in front of bulkhead", t);
            }
        }
        // --- 12..14 s: hold the jam; block feedback must be present ----------
        else if (t < 1260) {
            s.host.set_hand_pose(Side::Right, Vec3{55, 0, 115}, quat_from_yaw_pitch(0, 0));
            check(s.model.obstructed(), "obstruction is reported while jammed", t);
            check(s.model.object().pos.x < 60.0, "jammed hose outside wall", t);
        }
        // --- 14..16 s: pull the jammed hose back off the wall -----------------
        else if (t < 1440) {
            const double u = (t - 1260) / 180.0;
            s.host.set_hand_pose(Side::Right, lerp(Vec3{55, 0, 115}, Vec3{45, 0, 115}, ease(u)),
                                 quat_from_yaw_pitch(0, 0));
        }
        // --- 16..18 s: route around the bulkhead (Y first, then X) ------------
        else if (t < 1620) {
            const double u = (t - 1440) / 180.0;
            s.host.set_pawn(Vec3{lerp(Vec3{45, 0, 0}, Vec3{60, 0, 0}, ease(u)).x, 0, 0}, Rot{});
            s.host.set_hmd_pose(Vec3{s.host.pawn_location().x, 0, 170}, Quat{});
            Vec3 wrist;
            if (u < 0.5) {
                wrist = lerp(Vec3{45, 0, 115}, Vec3{45, 25, 115}, ease(u * 2.0));
            } else {
                wrist = lerp(Vec3{45, 25, 115}, Vec3{80, 25, 115}, ease((u - 0.5) * 2.0));
            }
            s.host.set_hand_pose(Side::Right, wrist, quat_from_yaw_pitch(0, 0));
        }
        // --- 18..20 s: present the hose to socket A --------------------------
        else if (t < 1800) {
            const double u = (t - 1620) / 180.0;
            const Vec3 wrist = lerp(Vec3{80, 25, 115}, Vec3{100, 0, 110}, ease(u));
            s.host.set_hand_pose(Side::Right, wrist, quat_from_yaw_pitch(0, 0));
            if (t > 1780) {
                check(s.model.state() == State::ReadyToConnect, "socket proximity detected", t);
            }
        }
        // --- 20..22 s: hover for 2 s; never auto-connect ----------------------
        else if (t < 1980) {
            s.host.set_hand_pose(Side::Right, Vec3{100, 0, 110}, quat_from_yaw_pitch(0, 0));
            check(s.model.state() == State::ReadyToConnect, "stays ready while hovering", t);
            check(s.model.held_actor() != 0, "still holding while ready", t);
            for (const auto& e : s.model.events()) {
                check(e.kind != EventKind::Connected, "no silent auto-connect", t);
            }
        }
        // --- 22..22.5 s: explicit connect ------------------------------------
        else if (t < 2025) {
            s.host.set_hand_pose(Side::Right, Vec3{100, 0, 110}, quat_from_yaw_pitch(0, 0));
            if (t == 1980) s.in.hands[1].connect_pressed = true;
            if (t == 1981) {
                const Socket* sock = nullptr;
                for (const auto& so : s.model.sockets()) {
                    if (so.id == 100) sock = &so;
                }
                check(sock != nullptr, "socket registered", t);
                if (sock) {
                    check(std::fabs(s.model.object().pos.x - sock->pos.x) < 1e-6,
                          "snap position x", t);
                    check(std::fabs(s.model.object().pos.y - sock->pos.y) < 1e-6,
                          "snap position y", t);
                    check(std::fabs(s.model.object().pos.z - sock->pos.z) < 1e-6,
                          "snap position z", t);
                }
            }
        }
        // --- 22.5..26 s: the 48 kg battery -----------------------------------
        else if (t < 2340) {
            if (t < 2160) {
                const double u = (t - 2025) / 135.0;
                const Vec3 pawn = lerp(Vec3{60, 0, 0}, Vec3{60, -20, 0}, ease(u));
                s.host.set_pawn(pawn, Rot{});
                s.host.set_hmd_pose(Vec3{pawn.x, pawn.y, 170}, Quat{});
                s.host.set_hand_pose(Side::Right, Vec3{60, -20, 120}, quat_from_yaw_pitch(0, -20));
            } else if (t < 2160 + 5) {
                s.host.aim_hand(Side::Right, Vec3{75, -52, 98}, Vec3{85, -52, 98});
                if (t == 2160) s.in.hands[1].grab_pressed = true;
            } else if (t < 2300) {
                const double u = (t - 2165) / 135.0;
                const Vec3 wrist = lerp(Vec3{75, -52, 98}, Vec3{95, -52, 98}, ease(u));
                s.host.aim_hand(Side::Right, wrist, Vec3{105, -52, 98});
                check(s.model.state() == State::HeldAnchored, "battery is anchored", t);
            } else {
                s.host.aim_hand(Side::Right, Vec3{95, -52, 98}, Vec3{105, -52, 98});
                if (t == 2300) s.in.hands[1].release_pressed = true;
            }
        }
        // --- 26..30 s: two hands on the spare hose ---------------------------
        else if (t < 2700) {
            const Vec3 hose = s.freeze_target(0, 2);
            if (t < 2400) {
                const double u = (t - 2340) / 60.0;
                const Vec3 pawn = lerp(Vec3{60, -20, 0}, Vec3{55, -20, 0}, ease(u));
                s.host.set_pawn(pawn, Rot{});
                s.host.set_hmd_pose(Vec3{pawn.x, pawn.y, 170}, Quat{});
                s.host.set_hand_pose(Side::Right, Vec3{63, -28, 98}, quat_from_yaw_pitch(0, 0));
                s.host.set_hand_pose(Side::Left, Vec3{63, -32, 102}, quat_from_yaw_pitch(0, 0));
            } else if (t == 2400) {
                s.host.aim_hand(Side::Right, Vec3{63, -28, 98}, hose);
                s.in.hands[1].grab_pressed = true;
            } else if (t < 2430) {
                s.host.aim_hand(Side::Right, Vec3{63, -28, 98}, hose);
            } else if (t == 2430) {
                s.host.aim_hand(Side::Right, Vec3{63, -28, 98}, hose);
                s.host.aim_hand(Side::Left, Vec3{63, -32, 102}, hose);
                s.in.hands[0].grab_pressed = true;
            } else if (t < 2580) {
                s.host.aim_hand(Side::Right, Vec3{63, -28, 98}, hose);
                s.host.aim_hand(Side::Left, Vec3{63, -32, 102}, hose);
            } else if (t < 2660) {
                const double u = (t - 2580) / 80.0;
                s.host.set_hand_pose(Side::Right, lerp(Vec3{63, -28, 98}, Vec3{63, 5, 100},
                                                       ease(u)), quat_from_yaw_pitch(0, 0));
                s.host.set_hand_pose(Side::Left, lerp(Vec3{63, -32, 102}, Vec3{63, -60, 100},
                                                      ease(u)), quat_from_yaw_pitch(0, 0));
            } else {
                s.host.set_hand_pose(Side::Right, Vec3{63, 5, 100}, quat_from_yaw_pitch(0, 0));
                s.host.set_hand_pose(Side::Left, Vec3{63, -60, 100}, quat_from_yaw_pitch(0, 0));
                if (t == 2660) s.in.hands[1].release_pressed = true;
            }
        }
        // --- 30..32 s: velocity guard ----------------------------------------
        else if (t < 2880) {
            const Vec3 hose = s.freeze_target(1, 2);
            const Vec3 wrist{hose.x - 7, hose.y, hose.z};
            if (t < 2760) {
                s.host.aim_hand(Side::Right, wrist, hose);
                if (t == 2740) s.in.hands[1].grab_pressed = true;
            } else if (t == 2760) {
                s.host.set_hand_pose(Side::Right, Vec3{wrist.x + 120, wrist.y, wrist.z},
                                     quat_from_yaw_pitch(0, 0));
            } else {
                s.host.aim_hand(Side::Right, wrist, hose);
                if (t == 2770) s.in.hands[1].release_pressed = true;
            }
        }
        // --- 32..36 s: tracking loss -----------------------------------------
        else if (t < 3240) {
            const Vec3 hose = s.freeze_target(2, 2);
            const Vec3 wrist{hose.x - 7, hose.y, hose.z};
            if (t < 3000) {
                s.host.set_hand_valid(Side::Right, true);
                s.host.aim_hand(Side::Right, wrist, hose);
                if (t == 2980) s.in.hands[1].grab_pressed = true;
            } else if (t < 3020) {
                s.host.set_hand_valid(Side::Right, false);
                check(t < 3010 || s.model.state() == State::Lost ||
                          s.model.state() == State::Releasing,
                      "tracking loss releases", t);
            } else {
                s.host.set_hand_valid(Side::Right, true);
                s.host.aim_hand(Side::Right, wrist, hose);
                if (t > 3020) {
                    check(s.model.state() == State::Idle ||
                              s.model.state() == State::Focused ||
                              s.model.state() == State::Releasing,
                          "tracking recovery is clean", t);
                }
            }
        }
        // --- 36..40 s: degradation ladder -------------------------------------
        else if (t < 3600) {
            const Vec3 hose = s.freeze_target(3, 2);
            const Vec3 wrist{hose.x - 7, hose.y, hose.z};
            s.host.aim_hand(Side::Right, wrist, hose);
            if (t == 3240) s.host.set_verb_available(Verb::Grab, false);
            if (t == 3300) {
                s.in.hands[1].grab_pressed = true;
                check(s.model.state() != State::Held, "no grab on focus-only rung", t);
            }
            if (t == 3360) {
                s.model.set_synthetic_available(Verb::Grab, true);
                s.in.hands[1].grab_pressed = true;
            }
            if (t == 3400) s.in.hands[1].release_pressed = true;
            if (t == 3480) s.host.set_verb_available(Verb::Grab, true);
            if (t == 3490) s.model.set_synthetic_available(Verb::Grab, false);
        }
        // --- 40..44 s: level change -------------------------------------------
        else if (t < 3960) {
            if (t == 3600) {
                s.model.reset();
                s.saw_reset = true;
                check(s.model.state() == State::Idle, "reset is immediate", t);
                check(s.model.grip_count() == 0, "reset clears grips", t);
                s.host.spawn_default_world();
                s.host.set_world_ready(false);
                s.host.set_pawn(Vec3{0, 0, 0}, Rot{});
                s.host.set_hmd_pose(Vec3{0, 0, 170}, Quat{});
                s.host.set_hand_valid(Side::Right, true);
                s.host.set_hand_pose(Side::Left, Vec3{20, -20, 120}, Quat{});
                s.host.set_hand_pose(Side::Right, Vec3{20, 20, 120}, Quat{});
            }
            if (t == 3620) {
                s.host.set_world_ready(true);
                s.register_world();
            }
            if (t > 3620 && t < 3800) {
                const double u = (t - 3620) / 180.0;
                s.host.aim_hand(Side::Right, lerp(Vec3{20, 20, 120}, Vec3{18, 18, 126},
                                                  ease(u)), Vec3{32, 18, 126});
                check(s.model.state() == State::Idle || s.model.state() == State::Focused,
                      "level change leaves a clean machine", t);
            }
            if (t == 3800) {
                s.host.aim_hand(Side::Right, Vec3{18, 18, 126}, Vec3{32, 18, 126});
                s.in.hands[1].grab_pressed = true;
            }
            if (t > 3800 && t < 3900) {
                s.host.set_hand_pose(Side::Right, Vec3{18 + (t - 3800) * 0.1, 18, 126},
                                     quat_from_yaw_pitch(0, 0));
            }
            if (t == 3900) s.in.hands[1].release_pressed = true;
        }
        // --- 44..50 s: quiet carry / release ----------------------------------
        else if (t < 4500) {
            s.host.set_hand_pose(Side::Right, Vec3{30, 18, 120}, quat_from_yaw_pitch(0, 0));
            if (t == 4400) s.in.hands[1].release_pressed = true;
        }
        // --- 50..60 s: rest ------------------------------------------------
        else {
            const double u = (t - 4500) / 900.0;
            s.host.set_hand_pose(Side::Right, lerp(Vec3{30, 18, 120}, Vec3{20, 20, 120},
                                                   ease(u)), quat_from_yaw_pitch(0, 0));
        }

        s.tick_once(t);
    }

    check(s.saw_focus, "scenario saw focus", kTotalTicks);
    check(s.saw_held, "scenario saw Held", kTotalTicks);
    check(s.saw_block, "scenario saw a block", kTotalTicks);
    check(s.saw_socket, "scenario saw ReadyToConnect", kTotalTicks);
    check(s.saw_connected, "scenario connected", kTotalTicks);
    check(s.saw_heavy, "scenario saw HeldAnchored", kTotalTicks);
    check(s.saw_two_hand, "scenario saw two-hand", kTotalTicks);
    check(s.saw_velocity, "scenario saw velocity release", kTotalTicks);
    check(s.saw_lost, "scenario saw Lost", kTotalTicks);
    check(s.saw_degraded, "scenario saw the degradation ladder", kTotalTicks);
    check(s.model.state() == State::Idle || s.model.state() == State::Focused,
          "ends in a resting state", kTotalTicks);
    check(s.prev_held == false || s.model.held_actor() == s.prev_actor,
          "bookkeeping intact", kTotalTicks);

    std::printf(
        "sim_walkthrough: ticks=%d checks=%d failures=%d transitions=%lld state=%s\n",
        kTotalTicks, g_checks, g_fail, s.model.transition_count(),
        to_string(s.model.state()));
    std::printf("  focus=%d held=%d block=%d socket=%d connected=%d snap=%d\n",
                (int)s.saw_focus, (int)s.saw_held, (int)s.saw_block, (int)s.saw_socket,
                (int)s.saw_connected, (int)s.saw_snap);
    std::printf("  heavy=%d twohand=%d velocity=%d lost=%d degraded=%d reset=%d\n",
                (int)s.saw_heavy, (int)s.saw_two_hand, (int)s.saw_velocity, (int)s.saw_lost,
                (int)s.saw_degraded, (int)s.saw_reset);
    return g_fail == 0 ? 0 : 1;
}
