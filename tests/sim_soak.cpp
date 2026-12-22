// CaretakerVR — 10,000-tick randomised soak test.
//
// Drives the real interaction model against MockHost with seeded random input,
// scripted tracking loss, verb degradation and level changes. Asserts:
//   no NaN, no unbounded growth, no state stuck past its budget, no state-pair
//   oscillation above K, mass/socket/geometry invariants, determinism.
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>

#include "interaction/model.hpp"
#include "mock/MockHost.hpp"

using namespace cvr;
using namespace cvr::interaction;
using cvr::test::MockHost;

static const double kDt = 1.0 / 90.0;
static const int kTicks = 10000;
static const int kMaxPairTransitions = 900;

struct SoakResult {
    long long checks = 0;
    long long fails = 0;
    long long transitions = 0;
    int max_pair = 0;
    int max_state_ticks = 0;
    int grabs = 0, connects = 0, blocks = 0, losses = 0, resets = 0;
    uint64_t checksum = 0;
};

static uint64_t mix(uint64_t h, uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    return h;
}

static uint64_t bits(double d) {
    uint64_t u = 0;
    std::memcpy(&u, &d, sizeof(u));
    return u;
}

static int state_index(State s) { return static_cast<int>(s); }

static SoakResult run_soak(uint64_t seed, bool verbose) {
    SoakResult r;
    MockHost host(seed);
    Model model;
    std::vector<ObjectDesc> descs = {
        ObjectDesc{1, 4.0, 0.40, 0.40, 1},
        ObjectDesc{2, 9.0, 0.55, 0.50, 1},
        ObjectDesc{3, 60.0, 0.50, 0.35, 0},
        ObjectDesc{4, 2.0, 0.35, 0.30, 0},
    };
    std::vector<Socket> socks = {
        Socket{200, Vec3{40, 0, 110}, Rot{0, 0, 0}, 0.08, 1},
        Socket{201, Vec3{80, 20, 100}, Rot{0, 90, 0}, 0.08, 2},
        Socket{202, Vec3{40, 0, 130}, Rot{0, 0, 0}, 0.08, 1},
    };

    auto register_world = [&]() {
        model.clear_objects();
        for (const auto& d : descs) model.add_object(d);
        model.set_sockets(socks);
    };
    register_world();

    host.clear_props();
    host.add_prop(MockHost::Prop{1, "soft", Vec3{40, 0, 130}, 4.0, 0.40, 0.05, 1, true});
    host.add_prop(MockHost::Prop{2, "hose", Vec3{55, -15, 110}, 9.0, 0.50, 0.04, 1, true});
    host.add_prop(MockHost::Prop{3, "engine", Vec3{60, 20, 100}, 60.0, 0.35, 0.12, 0, true});
    host.add_prop(MockHost::Prop{4, "can", Vec3{25, 30, 135}, 2.0, 0.30, 0.05, 0, true});
    host.clear_walls();
    host.add_wall(Vec3{-300, -300, -8}, Vec3{400, 400, 0});  // floor
    host.add_wall(Vec3{70, -10, 80}, Vec3{72, 30, 140});     // pillar
    host.set_pawn(Vec3{0, 0, 0}, Rot{});
    host.set_hmd_pose(Vec3{0, 0, 170}, Quat{});

    FrameInput in;
    struct HandAI {
        Vec3 waypoint{20, 0, 120};
        Vec3 aim{40, 0, 120};
        int retarget = 0;
    } ai[2];
    for (int i = 0; i < 2; ++i) {
        host.set_hand_pose(i ? Side::Right : Side::Left,
                           Vec3{20, i ? 20.0 : -20.0, 120}, Quat{});
    }
    int invalid[2] = {0, 0};
    host.set_hand_valid(Side::Left, true);
    host.set_hand_valid(Side::Right, true);

    model.set_params(Params{});

    auto check = [&](bool cond, const char* what, int t) {
        ++r.checks;
        if (!cond) {
            ++r.fails;
            if (verbose && r.fails <= 20) std::printf("SOAK FAIL t=%d %s\n", t, what);
        }
    };

    State prev_state = State::Idle;
    int state_dur = 0;
    int pair_counts[8][8] = {};
    for (int a = 0; a < 8; ++a)
        for (int b = 0; b < 8; ++b) pair_counts[a][b] = 0;

    auto desc_of = [&](uint64_t id) -> const ObjectDesc* {
        for (const auto& d : descs)
            if (d.id == id) return &d;
        return nullptr;
    };

    for (int t = 0; t < kTicks; ++t) {
        // --- scheduled events -------------------------------------------------
        if (t % 3000 == 0 && t > 0) {
            model.reset();
            register_world();
            host.spawn_default_world();
            host.clear_props();
            host.add_prop(MockHost::Prop{1, "soft", Vec3{40, 0, 130}, 4.0, 0.40, 0.05, 1, true});
            host.add_prop(MockHost::Prop{2, "hose", Vec3{55, -15, 110}, 9.0, 0.50, 0.04, 1, true});
            host.add_prop(MockHost::Prop{3, "engine", Vec3{60, 20, 100}, 60.0, 0.35, 0.12, 0, true});
            host.add_prop(MockHost::Prop{4, "can", Vec3{25, 30, 135}, 2.0, 0.30, 0.05, 0, true});
            host.clear_walls();
            host.add_wall(Vec3{-300, -300, -8}, Vec3{400, 400, 0});
            host.add_wall(Vec3{70, -10, 80}, Vec3{72, 30, 140});
            for (int i = 0; i < 2; ++i) {
                host.set_hand_pose(i ? Side::Right : Side::Left,
                                   Vec3{20, i ? 20.0 : -20.0, 120}, Quat{});
                host.set_hand_valid(i ? Side::Right : Side::Left, true);
                invalid[i] = 0;
                ai[i].retarget = 0;
            }
            ++r.resets;
        }
        if (t % 900 == 0) {
            const int mode = (t / 900) % 3;
            const bool grab_verb = (mode == 0);
            const bool synth = (mode == 1);
            host.set_verb_available(Verb::Grab, grab_verb);
            host.set_verb_available(Verb::Release, grab_verb);
            model.set_synthetic_available(Verb::Grab, synth);
        }
        if (t % 700 == 0 && t > 0) {
            invalid[1] = 12; // tracking loss, long enough to trip Lost
        }

        // --- hand AI -----------------------------------------------------------
        for (int i = 0; i < 2; ++i) {
            const Side s = i ? Side::Right : Side::Left;
            const int si = i;
            if (invalid[si] > 0) {
                --invalid[si];
                host.set_hand_valid(s, false);
                continue;
            }
            host.set_hand_valid(s, true);

            if (--ai[si].retarget <= 0) {
                const int pick = host.next_int(4) + 1;
                const MockHost::Prop* p = host.prop(static_cast<uint64_t>(pick));
                if (p) {
                    const double ang = host.next_range(0.0, 6.283185307179586);
                    const double rad = host.next_range(0.14, 0.24) / host.world_to_metres();
                    ai[si].aim = p->pos;
                    ai[si].waypoint = p->pos + Vec3{std::cos(ang) * rad,
                                                    std::sin(ang) * rad,
                                                    host.next_range(-8.0, 8.0)};
                }
                ai[si].retarget = 35 + host.next_int(110);
            }

            Vec3 pos = host.hand(s).pos;
            // Rare teleport: exercises the velocity guard.
            if (host.next_int(2000) == 0) {
                pos = Vec3{host.next_range(-40, 90), host.next_range(-60, 60),
                           host.next_range(70, 170)};
            } else {
                const Vec3 d = ai[si].waypoint - pos;
                const double len = length(d);
                if (len > 1.2) pos += normalized(d) * 1.2;
            }
            host.aim_hand(s, pos, ai[si].aim);
        }

        // --- random edges -------------------------------------------------------
        in = FrameInput{};
        for (int i = 0; i < 2; ++i) {
            if (host.next_int(64) == 0) in.hands[i].grab_pressed = true;
            if (host.next_int(90) == 0) in.hands[i].release_pressed = true;
            if (host.next_int(140) == 0) in.hands[i].connect_pressed = true;
        }

        // --- driver obstruction sweep ------------------------------------------
        if (model.grip_count() > 0 && model.held_actor() != 0) {
            const Vec3 want = model.predicted_object_pos(host);
            in.object_obstruction_m =
                host.segment_clearance(model.object().pos, want, model.held_actor());
        }

        model.tick(host, in, kDt);

        // Apply outputs like the driver would.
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

        // --- invariants ----------------------------------------------------------
        const State st = model.state();
        const ObjectPose& o = model.object();
        const uint64_t actor = model.held_actor();
        const bool held = o.held && actor != 0;

        check(is_finite(o.pos), "object pos finite", t);
        check(is_finite(o.rot), "object rot finite", t);
        check(model.events().size() <= 32, "event count bounded", t);
        check(model.haptics().size() <= 16, "haptic count bounded", t);
        check(model.actions().size() <= 4, "action count bounded", t);
        check(length(o.pos) < 1000.0, "object not unbounded", t);
        for (int i = 0; i < 2; ++i) {
            if (host.hand(i ? Side::Right : Side::Left).valid) {
                check(length(host.hand(i ? Side::Right : Side::Left).pos) < 1000.0,
                      "hand not unbounded", t);
            }
        }

        if (held) {
            check(!host.inside_any_wall(o.pos), "held object outside geometry", t);
            check(st == State::Held || st == State::HeldAnchored ||
                      st == State::ReadyToConnect,
                  "held state coherent", t);
            const ObjectDesc* d = desc_of(actor);
            if (d) {
                if (st == State::Held) {
                    check(d->mass_kg <= model.params().max_grab_mass_kg,
                          "Held respects mass limit", t);
                }
                if (st == State::HeldAnchored) {
                    check(d->mass_kg > model.params().max_grab_mass_kg,
                          "HeldAnchored only over mass", t);
                }
            }
        }
        if (st == State::Held || st == State::HeldAnchored || st == State::ReadyToConnect) {
            check(model.grip_count() > 0, "holding state has grip", t);
        }
        if (st == State::ReadyToConnect) {
            bool found = false;
            for (const auto& so : socks) {
                if (so.id == model.ready_socket()) {
                    found = true;
                    const double d = length(so.pos - o.pos) * host.world_to_metres();
                    const double rad = so.radius_m > 0 ? so.radius_m : model.params().socket_radius_m;
                    check(d <= rad + 1e-6, "ready inside socket radius", t);
                }
            }
            check(found, "ready socket known", t);
        }
        for (const auto& e : model.events()) {
            if (e.kind == EventKind::Connected) {
                ++r.connects;
                for (const auto& so : socks) {
                    if (static_cast<uint64_t>(e.value) == so.id) {
                        check(length(so.pos - o.pos) < 1e-6, "connect pose snapped", t);
                        const Quat want = quat_from_rot(so.rot);
                        const double qd = std::fabs(o.rot.x * want.x + o.rot.y * want.y +
                                                    o.rot.z * want.z + o.rot.w * want.w);
                        check(qd > 0.999999, "connect rotation snapped", t);
                    }
                }
            }
            if (e.kind == EventKind::Grab) ++r.grabs;
            if (e.kind == EventKind::Block) ++r.blocks;
            if (e.kind == EventKind::Lost) ++r.losses;
            r.checksum = mix(r.checksum, static_cast<uint64_t>(e.kind));
            r.checksum = mix(r.checksum, e.actor);
        }
        r.checksum = mix(r.checksum, bits(o.pos.x));
        r.checksum = mix(r.checksum, bits(o.pos.y));
        r.checksum = mix(r.checksum, static_cast<uint64_t>(st));
        r.checksum = mix(r.checksum, actor);

        // --- state duration + oscillation ---------------------------------------
        if (st == prev_state) {
            ++state_dur;
        } else {
            if (prev_state == State::Reaching) check(state_dur <= 3, "Reaching not stuck", t);
            if (prev_state == State::Releasing) check(state_dur <= 3, "Releasing not stuck", t);
            if (prev_state == State::Lost) check(state_dur <= 300, "Lost not stuck", t);
            const int a = state_index(prev_state);
            const int b = state_index(st);
            const int lo = a < b ? a : b;
            const int hi = a < b ? b : a;
            ++pair_counts[lo][hi];
            state_dur = 1;
            prev_state = st;
        }
        if (st == State::Held || st == State::HeldAnchored || st == State::ReadyToConnect ||
            st == State::Reaching || st == State::Releasing || st == State::Lost) {
            check(state_dur <= 3000, "state not stuck", t);
        }
        if (state_dur > r.max_state_ticks) r.max_state_ticks = state_dur;
    }

    if (prev_state == State::Reaching) check(state_dur <= 3, "Reaching not stuck at end", kTicks);
    if (prev_state == State::Releasing) check(state_dur <= 3, "Releasing not stuck at end", kTicks);
    if (prev_state == State::Lost) check(state_dur <= 300, "Lost not stuck at end", kTicks);

    for (int a = 0; a < 8; ++a) {
        for (int b = a; b < 8; ++b) {
            if (pair_counts[a][b] > r.max_pair) r.max_pair = pair_counts[a][b];
        }
    }
    r.transitions = model.transition_count();
    check(r.max_pair <= kMaxPairTransitions, "no state-pair oscillation", kTicks);
    r.checksum = mix(r.checksum, static_cast<uint64_t>(r.transitions));
    r.checksum = mix(r.checksum, static_cast<uint64_t>(r.grabs));
    r.checksum = mix(r.checksum, static_cast<uint64_t>(r.connects));
    return r;
}

int main() {
    const uint64_t seed = 0xC0FFEE123456789ull;
    const SoakResult a = run_soak(seed, true);
    const SoakResult b = run_soak(seed, false);

    const bool deterministic =
        a.checksum == b.checksum && a.transitions == b.transitions &&
        a.grabs == b.grabs && a.connects == b.connects && a.fails == b.fails;

    std::printf(
        "sim_soak: ticks=%d checks=%lld failures=%lld transitions=%lld\n"
        "  max_pair_transitions=%d (K=%d) max_state_ticks=%d\n"
        "  grabs=%d connects=%d blocks=%d losses=%d resets=%d\n"
        "  determinism=%s checksum=%016llx\n",
        kTicks, a.checks, a.fails, a.transitions, a.max_pair, kMaxPairTransitions,
        a.max_state_ticks, a.grabs, a.connects, a.blocks, a.losses, a.resets,
        deterministic ? "PASS" : "FAIL",
        static_cast<unsigned long long>(a.checksum));

    return (a.fails == 0 && deterministic) ? 0 : 1;
}
