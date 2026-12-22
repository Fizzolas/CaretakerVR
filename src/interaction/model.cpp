// CaretakerVR — interaction model implementation (pure logic).
#include "interaction/model.hpp"

#include <algorithm>

namespace cvr {
namespace interaction {

namespace {

constexpr double kPi = 3.14159265358979323846;

double clampd(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

int sidx(Side s) { return s == Side::Right ? 1 : 0; }
Side side_of(int i) { return i == 1 ? Side::Right : Side::Left; }

bool pose_ok(const HandPose& p) {
    if (!p.valid) return false;
    if (!is_finite(p.pos) || !is_finite(p.rot)) return false;
    const double n2 = p.rot.x * p.rot.x + p.rot.y * p.rot.y +
                      p.rot.z * p.rot.z + p.rot.w * p.rot.w;
    // Rejects zero quats and grossly denormalised ones (NaN already rejected).
    return n2 > 0.25 && n2 < 2.25;
}

Vec3 forward_of(Quat q) {
    const Quat n = quat_norm(q);
    return quat_rotate(n, Vec3{1, 0, 0});
}

Vec3 shoulder_fallback(const IHost& host, Side s, double w2m) {
    const double sign = (s == Side::Right) ? 1.0 : -1.0;
    Rot rot = host.pawn_rotation();
    if (!is_finite(rot)) rot = Rot{};
    const double yaw = rot.yaw * kPi / 180.0;
    Vec3 lateral{0.0, sign * 0.18 / w2m, -0.15 / w2m};
    Vec3 world{ lateral.x * std::cos(yaw) - lateral.y * std::sin(yaw),
                lateral.x * std::sin(yaw) + lateral.y * std::cos(yaw),
                lateral.z };
    return host.pawn_location() + world;
}

Quat basis_quat(Vec3 x_axis, Vec3 up_ref) {
    Vec3 x = normalized(x_axis);
    if (length(x) < 0.5) return Quat{};
    Vec3 z = up_ref - x * dot(up_ref, x);
    if (length(z) < 1e-6) {
        Vec3 alt{0, 1, 0};
        z = alt - x * dot(alt, x);
        if (length(z) < 1e-6) return Quat{};
    }
    z = normalized(z);
    Vec3 y = cross(z, x);
    // Columns are the object's local axes in world space.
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
    return quat_norm(q);
}

bool tags_compatible(uint32_t socket_tag, uint32_t prop_tag) {
    return socket_tag == 0 || prop_tag == 0 || socket_tag == prop_tag;
}

} // namespace

// --- math --------------------------------------------------------------------

Quat quat_mul(Quat a, Quat b) {
    return Quat{a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
                a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
                a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Quat quat_conj(Quat q) { return Quat{-q.x, -q.y, -q.z, q.w}; }

Quat quat_norm(Quat q) {
    const double n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!(n > 1e-12) || !std::isfinite(n)) return Quat{};
    return Quat{q.x / n, q.y / n, q.z / n, q.w / n};
}

Vec3 quat_rotate(Quat q, Vec3 v) {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = cross(u, v) * 2.0;
    return v + t * q.w + cross(u, t);
}

Quat quat_from_yaw_pitch(double yaw_deg, double pitch_deg) {
    const double y = yaw_deg * kPi / 180.0;
    const double p = -pitch_deg * kPi / 180.0;
    const Quat qz{0, 0, std::sin(y * 0.5), std::cos(y * 0.5)};
    const Quat qy{0, std::sin(p * 0.5), 0, std::cos(p * 0.5)};
    return quat_norm(quat_mul(qz, qy));
}

Quat quat_from_rot(const Rot& r) {
    const double yaw = r.yaw * kPi / 180.0;
    const double pitch = -r.pitch * kPi / 180.0;
    const double roll = r.roll * kPi / 180.0;
    const Quat qz{0, 0, std::sin(yaw * 0.5), std::cos(yaw * 0.5)};
    const Quat qy{0, std::sin(pitch * 0.5), 0, std::cos(pitch * 0.5)};
    const Quat qx{std::sin(roll * 0.5), 0, 0, std::cos(roll * 0.5)};
    return quat_norm(quat_mul(quat_mul(qz, qy), qx));
}

Quat quat_axis_angle(Vec3 axis, double deg) {
    const Vec3 n = normalized(axis);
    if (length(n) < 0.5) return Quat{};
    const double h = deg * kPi / 360.0;
    const double s = std::sin(h);
    return Quat{n.x * s, n.y * s, n.z * s, std::cos(h)};
}

// --- names -------------------------------------------------------------------

const char* to_string(State s) {
    switch (s) {
        case State::Idle: return "Idle";
        case State::Focused: return "Focused";
        case State::Reaching: return "Reaching";
        case State::Held: return "Held";
        case State::HeldAnchored: return "HeldAnchored";
        case State::ReadyToConnect: return "ReadyToConnect";
        case State::Releasing: return "Releasing";
        case State::Lost: return "Lost";
    }
    return "?";
}

const char* to_string(Rung r) {
    switch (r) {
        case Rung::Verb: return "Verb";
        case Rung::SyntheticInput: return "SyntheticInput";
        case Rung::FocusOnly: return "FocusOnly";
    }
    return "?";
}

const char* to_string(EventKind k) {
    switch (k) {
        case EventKind::FocusGained: return "FocusGained";
        case EventKind::FocusLost: return "FocusLost";
        case EventKind::Grab: return "Grab";
        case EventKind::GrabRejected: return "GrabRejected";
        case EventKind::Block: return "Block";
        case EventKind::HeavyLift: return "HeavyLift";
        case EventKind::VelocityRelease: return "VelocityRelease";
        case EventKind::WeakHandRelease: return "WeakHandRelease";
        case EventKind::ReadyToConnect: return "ReadyToConnect";
        case EventKind::Connected: return "Connected";
        case EventKind::Release: return "Release";
        case EventKind::Lost: return "Lost";
        case EventKind::Degraded: return "Degraded";
        case EventKind::LevelReset: return "LevelReset";
    }
    return "?";
}

// --- Model -------------------------------------------------------------------

Model::Model(Params p) : p_(p) {
    sanitize_params();
}

void Model::sanitize_params() {
    const Params d;
    auto pos = [](double& v, double def) {
        if (!std::isfinite(v) || v <= 0.0) v = def;
    };
    auto nonneg = [](double& v, double def) {
        if (!std::isfinite(v) || v < 0.0) v = def;
    };
    pos(p_.reach_m, d.reach_m);
    pos(p_.max_grab_mass_kg, d.max_grab_mass_kg);
    pos(p_.max_hand_speed_mps, d.max_hand_speed_mps);
    pos(p_.socket_radius_m, d.socket_radius_m);
    pos(p_.two_hand_bounds_m, d.two_hand_bounds_m);
    pos(p_.hand_radius_m, d.hand_radius_m);
    pos(p_.tether_stiffness, d.tether_stiffness);
    pos(p_.tether_max_m, d.tether_max_m);
    pos(p_.tether_max_speed_mps, d.tether_max_speed_mps);
    nonneg(p_.tether_damping, d.tether_damping);
    nonneg(p_.w_angle, d.w_angle);
    nonneg(p_.w_dist, d.w_dist);
    nonneg(p_.w_size, d.w_size);
    if (!std::isfinite(p_.hysteresis) || p_.hysteresis < 0.0) p_.hysteresis = d.hysteresis;
    p_.hysteresis = clampd(p_.hysteresis, 0.0, 2.0);
    if (p_.block_haptic_ticks < 1) p_.block_haptic_ticks = d.block_haptic_ticks;
    if (p_.max_bad_poses < 1) p_.max_bad_poses = d.max_bad_poses;
    for (int i = 0; i < 2; ++i) {
        if (!std::isfinite(p_.grip_strength[i]) || p_.grip_strength[i] <= 0.0)
            p_.grip_strength[i] = d.grip_strength[i];
    }
}

void Model::set_params(const Params& p) {
    p_ = p;
    sanitize_params();
}

void Model::set_synthetic_available(Verb v, bool ok) {
    const int i = static_cast<int>(v);
    if (i >= 0 && i < static_cast<int>(Verb::Count)) synthetic_[i] = ok;
}

bool Model::synthetic_available(Verb v) const {
    const int i = static_cast<int>(v);
    return i >= 0 && i < static_cast<int>(Verb::Count) && synthetic_[i];
}

Rung Model::rung_of(Verb v, const IHost& host) const {
    if (host.verb_available(v)) return Rung::Verb;
    if (synthetic_available(v)) return Rung::SyntheticInput;
    return Rung::FocusOnly;
}

void Model::add_object(const ObjectDesc& d) {
    if (d.id == 0) return;
    for (auto& o : objects_) {
        if (o.id == d.id) { o = d; return; }
    }
    objects_.push_back(d);
}

void Model::clear_objects() { objects_.clear(); }

void Model::set_sockets(std::vector<Socket> sockets) { sockets_ = std::move(sockets); }

const ObjectDesc* Model::desc(uint64_t actor) const {
    for (const auto& o : objects_) {
        if (o.id == actor) return &o;
    }
    return nullptr;
}

void Model::reset() {
    hard_reset();
    objects_.clear();
    sockets_.clear();
    ++transitions_;
    events_.clear();
    haptics_.clear();
    actions_.clear();
    emit_event(EventKind::LevelReset, Side::Right, 0, 0);
}

void Model::hard_reset() {
    state_ = State::Idle;
    state_ticks_ = 0;
    grip_count_ = 0;
    hold_ = HoldState{};
    pending_ = Pending{};
    focus_[0] = FocusSlots{};
    focus_[1] = FocusSlots{};
    track_[0] = HandTrack{};
    track_[1] = HandTrack{};
    object_view_ = ObjectPose{};
    ready_socket_ = 0;
    heavy_ticks_ = 0;
    release_ticks_ = 0;
    missing_ticks_[0] = missing_ticks_[1] = 0;
    lost_sides_[0] = lost_sides_[1] = false;
    lost_waiting_for_hands_ = false;
}

void Model::set_state(State s) {
    if (state_ == s) return;
    state_ = s;
    state_ticks_ = 0;
    ++transitions_;
}

Vec3 Model::shoulder_position(const IHost& host, Side s) {
    const Vec3 host_shoulder = host.shoulder(s);
    if (is_finite(host_shoulder) && length(host_shoulder) > 1.0) return host_shoulder;
    const double w2m = host.world_to_metres();
    const double scale = (std::isfinite(w2m) && w2m > 0.0) ? w2m : 0.01;
    HandPose h = host.hmd();
    Vec3 head;
    if (h.valid && is_finite(h.pos)) {
        head = h.pos;
    } else {
        head = host.pawn_location() + Vec3{0, 0, 1.45 / scale};
    }
    return head + (shoulder_fallback(host, s, scale) - host.pawn_location());
}

bool Model::gripping(Side s) const { return hold_.grips[sidx(s)].active; }

const FocusInfo& Model::focus(Side s) const { return focus_[sidx(s)].info; }

void Model::emit_event(EventKind k, Side s, uint64_t actor, double value) {
    Event e;
    e.kind = k;
    e.side = s;
    e.actor = actor;
    e.value = value;
    events_.push_back(e);
}

void Model::emit_haptic(Side s, double amplitude, double seconds) {
    Haptic h;
    h.side = s;
    h.amplitude = clampd(amplitude, 0.0, 1.0);
    h.seconds = seconds > 0.0 ? seconds : 0.0;
    haptics_.push_back(h);
}

void Model::emit_block(Side s) {
    emit_haptic(s, 0.2, 0.06);
    emit_event(EventKind::Block, s, hold_.actor, 0.2);
    block_cooldown_ = p_.block_haptic_ticks;
}

// --- tick --------------------------------------------------------------------

void Model::tick(const IHost& host, const FrameInput& in, double dt) {
    events_.clear();
    haptics_.clear();
    actions_.clear();

    if (!std::isfinite(dt) || dt <= 0.0) {
        ++bad_ticks_;
        return;
    }
    dt = clampd(dt, 1e-4, 0.1);
    ++ticks_;
    ++state_ticks_;
    if (block_cooldown_ > 0) --block_cooldown_;

    bool ok[2];
    update_tracking(host, dt, ok);

    const double w2m = host.world_to_metres();
    if (!host.world_ready() || !std::isfinite(w2m) || w2m <= 0.0) {
        if (state_ != State::Idle || grip_count_ > 0) hard_reset();
        return;
    }

    const bool holding = (state_ == State::Held || state_ == State::HeldAnchored ||
                          state_ == State::ReadyToConnect);

    // Tracking / actor loss while engaged.
    if (holding || state_ == State::Reaching) {
        bool lost = false;
        Side lost_side = Side::Right;
        if (!in.held_actor_present) {
            lost = true;
        }
        for (int i = 0; i < 2; ++i) {
            if (!holding) {
                if (state_ == State::Reaching && sidx(pending_.side) == i && missing_ticks_[i] > 0) {
                    lost = true;
                    lost_side = side_of(i);
                }
            } else if (hold_.grips[i].active && !ok[i]) {
                if (missing_ticks_[i] >= p_.max_bad_poses) {
                    lost = true;
                    lost_side = side_of(i);
                }
            }
        }
        if (lost) {
            const uint64_t actor = hold_.actor ? hold_.actor : pending_.actor;
            finish_release(4, false);
            hold_.actor = 0;
            sync_object_view();
            lost_sides_[0] = !ok[0];
            lost_sides_[1] = !ok[1];
            lost_waiting_for_hands_ = true;
            emit_event(EventKind::Lost, lost_side, actor, 0.0);
            set_state(State::Lost);
            return;
        }
    }

    if (state_ != State::Lost) {
        update_focus(host, in, ok, w2m);
        handle_grab_presses(host, in, ok);
    }

    switch (state_) {
        case State::Reaching:
            commit_pending(host, in);
            break;
        case State::Held:
        case State::HeldAnchored:
        case State::ReadyToConnect:
            tick_holding(host, in, dt, ok, w2m);
            break;
        case State::Releasing:
            ++release_ticks_;
            if (release_ticks_ >= 1) set_state(State::Idle);
            break;
        case State::Lost: {
            bool hands_back = true;
            for (int i = 0; i < 2; ++i) {
                if (lost_sides_[i] && !ok[i]) hands_back = false;
            }
            if (lost_waiting_for_hands_ && hands_back && state_ticks_ > 0) {
                lost_sides_[0] = lost_sides_[1] = false;
                lost_waiting_for_hands_ = false;
                set_state(State::Idle);
            }
            break;
        }
        default:
            break;
    }

    if (state_ == State::Idle || state_ == State::Focused) {
        const bool any = focus_[0].info.active || focus_[1].info.active;
        set_state(any ? State::Focused : State::Idle);
    }
}

void Model::update_tracking(const IHost& host, double dt, bool ok[2]) {
    for (int i = 0; i < 2; ++i) {
        const HandPose hp = host.hand(side_of(i));
        if (pose_ok(hp)) {
            double speed = 0.0;
            if (track_[i].have_last) {
                const double w2m = host.world_to_metres();
                const double scale = (std::isfinite(w2m) && w2m > 0.0) ? w2m : 0.01;
                speed = length(hp.pos - track_[i].last.pos) * scale / dt;
            }
            track_[i].speed_mps = speed;
            track_[i].last = hp;
            track_[i].have_last = true;
            track_[i].valid = true;
            missing_ticks_[i] = 0;
            ok[i] = true;
        } else {
            track_[i].valid = false;
            track_[i].speed_mps = 0.0;
            if (missing_ticks_[i] < 1000000) ++missing_ticks_[i];
            ok[i] = false;
        }
    }
}

void Model::sync_object_view() {
    object_view_.actor = hold_.actor;
    object_view_.pos = hold_.pos;
    object_view_.rot = hold_.rot;
    object_view_.held = grip_count_ > 0;
}

void Model::update_focus(const IHost& host, const FrameInput& in, bool ok[2], double w2m) {
    Vec3 shoulders[2] = {shoulder_position(host, Side::Left),
                         shoulder_position(host, Side::Right)};

    for (int i = 0; i < 2; ++i) {
        const Side side = side_of(i);
        const FocusSlots prev = focus_[i];
        FocusInfo nf;

        const bool hand_busy = hold_.grips[i].active ||
                               (pending_.active && sidx(pending_.side) == i);
        if (!hand_busy && ok[i]) {
            Candidate cands[9];
            double scores[9];
            int n = 0;
            const HandPose hp = track_[i].last;
            const Vec3 fwd = forward_of(hp.rot);

            if (in.hands[i].candidate_count > 0) {
                const int cnt = std::min<int>(in.hands[i].candidate_count, 8);
                for (int c = 0; c < cnt; ++c) {
                    const Candidate& src = in.hands[i].candidates[c];
                    if (src.actor == 0 || !is_finite(src.point)) continue;
                    cands[n++] = src;
                }
            } else {
                const TraceResult tr = host.trace_hand(side, p_.reach_m);
                if (tr.hit && tr.actor_id != 0 && std::isfinite(tr.distance_m) &&
                    tr.distance_m >= 0.0) {
                    Candidate c;
                    c.actor = tr.actor_id;
                    
                    c.point = hp.pos + fwd * (tr.distance_m / w2m);
                    c.mass_kg = (std::isfinite(tr.mass_kg) && tr.mass_kg > 0.0) ? tr.mass_kg : 0.0;
                    c.size_hint = std::isfinite(tr.size_hint) ? clampd(tr.size_hint, 0.0, 1.0) : 0.0;
                    c.blocked = tr.blocked;
                    if (is_finite(c.point)) cands[n++] = c;
                }
            }

            bool usable[9] = {};
            for (int c = 0; c < n; ++c) {
                const Vec3 delta = cands[c].point - hp.pos;
                const double dist_m = length(delta) * w2m;
                if (!(dist_m > 1e-9) || !std::isfinite(dist_m)) continue;
                const Vec3 dir = normalized(delta);
                const double cosine = clampd(dot(dir, normalized(fwd)), -1.0, 1.0);
                const double angle01 = std::acos(cosine) / kPi;
                const double dist01 = clampd(dist_m / p_.reach_m, 0.0, 1.0);
                const double size01 = clampd(cands[c].size_hint, 0.0, 1.0);
                scores[c] = p_.w_angle * (1.0 - angle01) + p_.w_dist * (1.0 - dist01) +
                            p_.w_size * size01;
                cands[c].size_hint = size01;
                usable[c] = std::isfinite(scores[c]);
            }

            // Choose with hysteresis. Recompute per-candidate info as needed.
            int best = -1;
            for (int c = 0; c < n; ++c) {
                if (!usable[c]) continue;
                if (best < 0 || scores[c] > scores[best] + 1e-12 ||
                    (std::fabs(scores[c] - scores[best]) <= 1e-12 &&
                     cands[c].actor < cands[best].actor)) {
                    best = c;
                }
            }
            int incumbent = -1;
            if (prev.info.active) {
                for (int c = 0; c < n; ++c) {
                    if (usable[c] && cands[c].actor == prev.info.actor) { incumbent = c; break; }
                }
            }

            int chosen = -1;
            if (best >= 0) {
                if (incumbent >= 0 && cands[best].actor != cands[incumbent].actor &&
                    scores[best] > scores[incumbent] + p_.hysteresis) {
                    chosen = best;
                } else if (incumbent >= 0) {
                    chosen = incumbent;
                } else {
                    chosen = best;
                }
            }

            if (chosen >= 0) {
                const Candidate& c = cands[chosen];
                const Vec3 delta = c.point - hp.pos;
                nf.active = true;
                nf.actor = c.actor;
                nf.point = c.point;
                nf.score = scores[chosen];
                nf.distance_m = length(delta) * w2m;
                nf.angle = std::acos(clampd(dot(normalized(delta), normalized(fwd)), -1.0, 1.0));
                nf.blocked = c.blocked;
                nf.mass_kg = c.mass_kg;
                nf.size_hint = clampd(c.size_hint, 0.0, 1.0);
                nf.shoulder_m = length(c.point - shoulders[i]) * w2m;
                nf.in_reach = nf.shoulder_m <= p_.reach_m + 1e-9;
                nf.held_ticks = (prev.info.active && prev.info.actor == c.actor)
                                    ? prev.info.held_ticks + 1
                                    : 1;
            }
        }

        focus_[i].info = nf;
        focus_[i].raw_score = nf.score;

        if (nf.active && (!prev.info.active || nf.actor != prev.info.actor)) {
            if (prev.info.active) emit_event(EventKind::FocusLost, side, prev.info.actor, 0.0);
            emit_event(EventKind::FocusGained, side, nf.actor, nf.score);
        } else if (!nf.active && prev.info.active) {
            emit_event(EventKind::FocusLost, side, prev.info.actor, 0.0);
        }
    }
}

Vec3 Model::grip_target(Side s, const Grip& g) const {
    const HandPose& h = track_[sidx(s)].last;
    return h.pos + quat_rotate(quat_norm(h.rot), g.p_off);
}

Vec3 Model::predicted_object_pos(const IHost& host) const {
    if (grip_count_ == 0) return hold_.pos;
    Vec3 sum;
    int n = 0;
    for (int i = 0; i < 2; ++i) {
        if (!hold_.grips[i].active) continue;
        const HandPose h = host.hand(side_of(i));
        if (!pose_ok(h)) continue;
        sum += h.pos + quat_rotate(quat_norm(h.rot), hold_.grips[i].p_off);
        ++n;
    }
    if (n == 0) return hold_.pos;
    return sum * (1.0 / n);
}

void Model::handle_grab_presses(const IHost& host, const FrameInput& in, bool ok[2]) {
    // Dominant (right) first so simultaneous presses are deterministic.
    for (int pass = 0; pass < 2; ++pass) {
        const int i = pass == 0 ? 1 : 0;
        const Side side = side_of(i);
        if (!in.hands[i].grab_pressed) continue;
        if (hold_.grips[i].active) continue;
        if (state_ == State::Reaching || state_ == State::Releasing || state_ == State::Lost)
            continue;

        const FocusInfo& f = focus_[i].info;
        const bool holding = grip_count_ > 0;

        if (holding) {
            if (!f.active) {
                emit_block(side);
                emit_event(EventKind::GrabRejected, side, hold_.actor, 1.0);
                continue;
            }
            if (f.actor != hold_.actor) {
                emit_block(side);
                emit_event(EventKind::GrabRejected, side, f.actor, 2.0);
                continue;
            }
            try_join(host, side, f, host.world_to_metres());
            continue;
        }

        if (!f.active) continue; // grabbing empty air is silent
        if (f.blocked || !f.in_reach) {
            emit_block(side);
            emit_event(EventKind::GrabRejected, side, f.actor, f.blocked ? 3.0 : 4.0);
            continue;
        }
        const Rung rung = rung_of(Verb::Grab, host);
        if (rung == Rung::FocusOnly) {
            emit_block(side);
            emit_event(EventKind::Degraded, side, f.actor, 0.0);
            emit_event(EventKind::GrabRejected, side, f.actor, 5.0);
            continue;
        }
        if (!ok[i]) continue;
        start_grab(host, side, f, host.world_to_metres());
    }
}

void Model::start_grab(const IHost& host, Side s, const FocusInfo& f, double w2m) {
    const int i = sidx(s);
    const HandPose& h = track_[i].last;
    const Quat hq = quat_norm(h.rot);

    pending_ = Pending{};
    pending_.active = true;
    pending_.side = s;
    pending_.actor = f.actor;
    pending_.point = f.point;
    pending_.p_off = quat_rotate(quat_conj(hq), f.point - h.pos);
    pending_.q_off = Quat{};
    pending_.hand_rot = hq;
    pending_.mass = f.mass_kg;
    pending_.started = ticks_;
    pending_.score = f.score;

    const ObjectDesc* d = desc(f.actor);
    if (d && std::isfinite(d->mass_kg) && d->mass_kg > 0.0) pending_.mass = d->mass_kg;
    if (!std::isfinite(pending_.mass) || pending_.mass < 0.0) pending_.mass = 0.0;

    // Focus is cleared by the next update_focus (the hand is now busy); clearing
    // it here would invalidate the caller's FocusInfo reference before the event.
    set_state(State::Reaching);

    const Rung rung = rung_of(Verb::Grab, host);
    Action a;
    a.verb = Verb::Grab;
    a.side = s;
    a.actor = f.actor;
    a.point = f.point;
    a.rung = rung;
    actions_.push_back(a);

    emit_haptic(s, 0.35, 0.12);
    emit_event(EventKind::Grab, s, f.actor, pending_.mass);
    (void)w2m;
}

void Model::try_join(const IHost& host, Side s, const FocusInfo& f, double w2m) {
    const int i = sidx(s);
    if (grip_count_ >= 2 || hold_.grips[i].active) return;
    if (f.actor != hold_.actor) return;
    if (f.blocked || !f.in_reach) return;
    if (!track_[i].valid) return;

    const HandPose& h = track_[i].last;
    const Quat hq = quat_norm(h.rot);
    Grip& g = hold_.grips[i];
    g.active = true;
    g.side_index = i;
    g.p_off = quat_rotate(quat_conj(hq), hold_.pos - h.pos);
    g.q_off = quat_mul(quat_conj(hq), hold_.rot);
    g.metric = p_.grip_strength[i] * (0.5 + 0.5 * clampd(f.score, 0.0, 1.0));
    ++grip_count_;

    if (state_ == State::ReadyToConnect) set_state(State::Held);

    emit_haptic(s, 0.35, 0.12);
    emit_event(EventKind::Grab, s, hold_.actor, hold_.mass);

    Action a;
    a.verb = Verb::Grab;
    a.side = s;
    a.actor = hold_.actor;
    a.point = hold_.pos;
    a.rung = rung_of(Verb::Grab, host);
    actions_.push_back(a);
    (void)w2m;
}

void Model::commit_pending(const IHost& host, const FrameInput& in) {
    if (!pending_.active) {
        set_state(State::Idle);
        return;
    }
    if (ticks_ <= pending_.started) return; // one confirmation tick

    const int i = sidx(pending_.side);
    if (!in.held_actor_present || !track_[i].valid) {
        const uint64_t actor = pending_.actor;
        pending_ = Pending{};
        set_state(State::Idle);
        emit_event(EventKind::GrabRejected, side_of(i), actor, 6.0);
        return;
    }

    const ObjectDesc* d = desc(pending_.actor);
    hold_ = HoldState{};
    hold_.actor = pending_.actor;
    hold_.mass = pending_.mass;
    hold_.bounds = p_.two_hand_bounds_m;
    hold_.tag = 0;
    if (d) {
        if (std::isfinite(d->bounds_m) && d->bounds_m > 0.0) hold_.bounds = d->bounds_m;
        hold_.tag = d->socket_tag;
        if (std::isfinite(d->mass_kg) && d->mass_kg > 0.0) hold_.mass = d->mass_kg;
    }
    hold_.pos = pending_.point;
    hold_.rot = pending_.hand_rot;
    hold_.anchor = hold_.pos;
    hold_.vel = Vec3{};
    hold_.obstructed = false;

    Grip& g = hold_.grips[i];
    g = Grip{};
    g.active = true;
    g.side_index = i;
    g.p_off = pending_.p_off;
    g.q_off = pending_.q_off;
    g.metric = p_.grip_strength[i] * (0.5 + 0.5 * clampd(pending_.score, 0.0, 1.0));
    grip_count_ = 1;
    ready_socket_ = 0;
    heavy_ticks_ = 0;
    pending_ = Pending{};
    sync_object_view();

    if (hold_.mass > p_.max_grab_mass_kg + 1e-9) {
        set_state(State::HeldAnchored);
        emit_event(EventKind::HeavyLift, side_of(i), hold_.actor, 0.15);
        emit_haptic(side_of(i), 0.15, 0.04);
    } else {
        set_state(State::Held);
    }

    Action a;
    a.verb = Verb::Grab;
    a.side = side_of(i);
    a.actor = hold_.actor;
    a.point = hold_.pos;
    a.rung = rung_of(Verb::Grab, host);
    actions_.push_back(a);
}

void Model::release_grip(Side s, int reason, bool want_event) {
    const int i = sidx(s);
    Grip& g = hold_.grips[i];
    if (!g.active) return;
    const uint64_t actor = hold_.actor;
    g.active = false;
    if (grip_count_ > 0) --grip_count_;
    if (want_event) emit_event(EventKind::Release, s, actor, static_cast<double>(reason));

    if (grip_count_ == 0) {
        finish_release(reason, false);
        return;
    }

    // Re-anchor the survivor's offset to the current pose: the object must not jump.
    const int j = 1 - i;
    if (hold_.grips[j].active && track_[j].valid) {
        const HandPose& h = track_[j].last;
        const Quat hq = quat_norm(h.rot);
        hold_.grips[j].p_off = quat_rotate(quat_conj(hq), hold_.pos - h.pos);
        hold_.grips[j].q_off = quat_mul(quat_conj(hq), hold_.rot);
    }
}

void Model::finish_release(int reason, bool want_event) {
    const uint64_t actor = hold_.actor;
    hold_.grips[0].active = false;
    hold_.grips[1].active = false;
    grip_count_ = 0;
    ready_socket_ = 0;
    pending_ = Pending{};
    heavy_ticks_ = 0;
    if (want_event) emit_event(EventKind::Release, Side::Right, actor, reason);
    last_release_reason_ = reason;
    hold_.actor = 0;
    hold_.vel = Vec3{};
    sync_object_view();
    object_view_.actor = 0;
    release_ticks_ = 0;
    set_state(State::Releasing);
}

void Model::apply_obstruction(const IHost& host, const FrameInput& in, Vec3& target, double w2m) {
    hold_.obstructed = false;
    const double margin = p_.hand_radius_m;

    // A blocked tick never advances the object and never drags it backwards:
    // it freezes at the last legal pose (the hand may be inside geometry, the
    // prop must not be).
    auto clamp_blocked = [&](const Vec3& wrist, const Vec3& fwd, double limit_m,
                             double along_target_m) {
        hold_.obstructed = true;
        const double prev_along = dot(hold_.pos - wrist, fwd) * w2m;
        if (limit_m <= 1e-9 || prev_along > limit_m + 1e-9) {
            target = hold_.pos;
        } else {
            target = wrist + fwd * (limit_m / w2m);
        }
        (void)along_target_m;
    };

    if (in.object_obstruction_m >= 0.0) {
        const Vec3 delta = target - hold_.pos;
        const double d_m = length(delta) * w2m;
        const double lim = in.object_obstruction_m - margin;
        if (d_m > std::max(0.0, lim) + 1e-9) {
            const Vec3 fwd = (d_m > 1e-9) ? normalized(delta) : Vec3{1, 0, 0};
            clamp_blocked(hold_.pos, fwd, lim, d_m);
        }
    } else {
        for (int i = 0; i < 2; ++i) {
            if (!hold_.grips[i].active || !track_[i].valid) continue;
            const HandPose& h = track_[i].last;
            const Vec3 fwd = forward_of(h.rot);
            const double along_m = dot(target - h.pos, fwd) * w2m;
            if (along_m <= 1e-6) continue;
            const TraceResult tr = host.trace_hand(side_of(i), along_m + margin);
            if (tr.hit && tr.blocked && tr.actor_id != hold_.actor) {
                const double lim = tr.distance_m - margin;
                if (along_m > lim) clamp_blocked(h.pos, fwd, lim, along_m);
            }
        }
    }
    if (hold_.obstructed && block_cooldown_ <= 0) {
        emit_block(side_of(hold_.grips[0].active ? 0 : 1));
    }
}

void Model::tick_holding(const IHost& host, const FrameInput& in, double dt, bool ok[2],
                         double w2m) {
    if (grip_count_ == 0) {
        set_state(State::Releasing);
        return;
    }

    // 1. Velocity guard.
    for (int i = 0; i < 2; ++i) {
        if (!hold_.grips[i].active) continue;
        if (ok[i] && track_[i].speed_mps > p_.max_hand_speed_mps) {
            const Side s = side_of(i);
            const uint64_t actor = hold_.actor;
            emit_event(EventKind::VelocityRelease, s, actor, track_[i].speed_mps);
            release_grip(s, 1, false);
        }
    }
    if (grip_count_ == 0) return;

    // 2. User release.
    for (int i = 0; i < 2; ++i) {
        if (hold_.grips[i].active && in.hands[i].release_pressed) {
            const Side s = side_of(i);
            const Rung rung = rung_of(Verb::Release, host);
            Action a;
            a.verb = Verb::Release;
            a.side = s;
            a.actor = hold_.actor;
            a.point = hold_.pos;
            a.rung = rung;
            if (rung != Rung::FocusOnly) actions_.push_back(a);
            release_grip(s, 0, true);
        }
    }
    if (grip_count_ == 0) return;

    // 3. Two-hand separation.
    if (grip_count_ == 2) {
        const double sep_m = length(track_[0].last.pos - track_[1].last.pos) * w2m;
        if (sep_m > hold_.bounds + 1e-9) {
            const Grip& gl = hold_.grips[0];
            const Grip& gr = hold_.grips[1];
            int loser = 0;
            if (gr.metric > gl.metric + 1e-12) loser = 0;
            else if (gl.metric > gr.metric + 1e-12) loser = 1;
            else loser = 0; // documented tie-break: left hand lets go

            const Side ls = side_of(loser);
            emit_event(EventKind::WeakHandRelease, ls, hold_.actor, sep_m);
            release_grip(ls, 2, false);
            if (grip_count_ == 0) return;
        }
    }

    // 4. Target pose.
    int valid[2] = {0, 0};
    Vec3 target_pos;
    Quat target_rot;
    int nvalid = 0;
    for (int i = 0; i < 2; ++i) {
        if (!hold_.grips[i].active) continue;
        valid[i] = ok[i] ? 1 : 0;
        if (!valid[i]) continue;
        const Vec3 p = grip_target(side_of(i), hold_.grips[i]);
        target_pos += p;
        ++nvalid;
    }
    if (nvalid == 0) return; // hold still during a tracking grace window

    target_pos = target_pos * (1.0 / nvalid);
    if (nvalid == 2) {
        const Vec3 axis = track_[1].last.pos - track_[0].last.pos;
        target_rot = basis_quat(axis, Vec3{0, 0, 1});
        if (!is_finite(target_rot) || (target_rot.w == 1.0 && target_rot.x == 0.0 &&
                                       target_rot.y == 0.0 && target_rot.z == 0.0)) {
            target_rot = hold_.rot;
        }
    } else {
        for (int i = 0; i < 2; ++i) {
            if (hold_.grips[i].active && valid[i]) {
                const Quat q = quat_mul(quat_norm(track_[i].last.rot),
                                        quat_norm(hold_.grips[i].q_off));
                target_rot = quat_norm(q);
                break;
            }
        }
    }
    if (!is_finite(target_pos) || !is_finite(target_rot)) return;

    apply_obstruction(host, in, target_pos, w2m);
    if (!is_finite(target_pos)) target_pos = hold_.pos;
    if (hold_.obstructed) hold_.recovering = true;

    // 5. Follow or resist.
    if (state_ == State::Held || state_ == State::ReadyToConnect) {
        const Vec3 old = hold_.pos;
        if (hold_.recovering || hold_.obstructed) {
            // Coming off a jam: catch up at a bounded rate, never teleport.
            const Vec3 delta = target_pos - hold_.pos;
            const double max_step = (0.8 / w2m) * dt;
            if (length(delta) <= max_step) {
                hold_.pos = target_pos;
                if (!hold_.obstructed) hold_.recovering = false;
            } else {
                hold_.pos += normalized(delta) * max_step;
            }
            if (hold_.obstructed) hold_.recovering = true;
        } else {
            hold_.pos = target_pos;
        }
        hold_.rot = target_rot;
        if (dt > 1e-9) hold_.vel = (hold_.pos - old) * (1.0 / dt);
    } else { // HeldAnchored
        Vec3 stretch = target_pos - hold_.pos;
        double stretch_m = length(stretch) * w2m;
        if (stretch_m > p_.tether_max_m) {
            stretch = normalized(stretch) * (p_.tether_max_m / w2m);
            stretch_m = p_.tether_max_m;
        }
        const double force = p_.tether_stiffness * stretch_m;
        double accel_m = force / std::max(1.0, hold_.mass);
        accel_m = std::min(accel_m, 25.0);
        if (stretch_m > 1e-5) {
            const Vec3 dir = normalized(stretch);
            hold_.vel += dir * (accel_m / w2m) * dt;
        }
        hold_.vel = hold_.vel * std::exp(-p_.tether_damping * dt);
        const double vmax_units = p_.tether_max_speed_mps / w2m;
        if (length(hold_.vel) > vmax_units) hold_.vel = normalized(hold_.vel) * vmax_units;
        hold_.pos += hold_.vel * dt;
        const Vec3 off = hold_.pos - hold_.anchor;
        if (length(off) * w2m > p_.tether_max_m) {
            hold_.pos = hold_.anchor + normalized(off) * (p_.tether_max_m / w2m);
            hold_.vel = Vec3{};
        }
        hold_.rot = target_rot;

        if (stretch_m > 0.02) {
            ++heavy_ticks_;
            const double ramp_seconds = heavy_ticks_ * dt;
            if (heavy_ticks_ % 6 == 0 && ramp_seconds <= 0.6) {
                // 0.15 -> 0.50 over ~0.6 s of sustained pull, then silence.
                const double amp = 0.15 + 0.35 * clampd(ramp_seconds / 0.6, 0.0, 1.0);
                emit_haptic(side_of(hold_.grips[0].active ? 0 : 1), amp, 0.04);
            }
        } else {
            heavy_ticks_ = 0;
        }
    }
    sync_object_view();

    // 6. Socket proximity — explicit connect only, never automatic.
    if (state_ == State::Held || state_ == State::ReadyToConnect) {
        const Socket* sock = ready_socket_at(w2m);
        if (sock && rung_of(Verb::Interact, host) != Rung::FocusOnly) {
            ready_socket_ = sock->id;
            if (state_ != State::ReadyToConnect) {
                set_state(State::ReadyToConnect);
                emit_event(EventKind::ReadyToConnect, side_of(hold_.grips[0].active ? 0 : 1),
                           hold_.actor, static_cast<double>(sock->id));
            }
            const bool connect = in.hands[0].connect_pressed || in.hands[1].connect_pressed;
            if (connect) {
                const Side s = side_of(hold_.grips[0].active ? 0 : 1);
                hold_.pos = sock->pos;
                hold_.rot = quat_from_rot(sock->rot);
                hold_.vel = Vec3{};
                sync_object_view();
                emit_event(EventKind::Connected, s, hold_.actor, static_cast<double>(sock->id));
                emit_haptic(s, 0.2, 0.06);

                Action a;
                a.verb = Verb::Interact;
                a.side = s;
                a.actor = hold_.actor;
                a.point = sock->pos;
                a.rung = rung_of(Verb::Interact, host);
                actions_.push_back(a);
                finish_release(3, false);
            }
        } else if (!sock) {
            ready_socket_ = 0;
            if (state_ == State::ReadyToConnect) set_state(State::Held);
        }
    }
}

const Socket* Model::ready_socket_at(double w2m) const {
    const Socket* best = nullptr;
    double best_d = 0.0;
    for (const auto& s : sockets_) {
        if (!tags_compatible(s.tag, hold_.tag)) continue;
        const double r = (s.radius_m > 0.0) ? s.radius_m : p_.socket_radius_m;
        const double d = length(s.pos - hold_.pos) * w2m;
        if (d <= r + 1e-12 && (best == nullptr || d < best_d)) {
            best = &s;
            best_d = d;
        }
    }
    return best;
}

} // namespace interaction
} // namespace cvr
