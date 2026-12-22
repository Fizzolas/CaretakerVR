#include "attachment.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace cvr {
namespace {

int side_index(Side side) {
    const int i = static_cast<int>(side);
    return (i == 0) ? 0 : 1;
}

} // namespace

// --------------------------------------------------------------------- offsets

AttachOffset capture_offset(const HandPose& hand, Vec3 component_pos, Quat component_rot) {
    AttachOffset out{};
    if (!hand.valid || !mathx::is_sane(hand) || !mathx::is_sane(component_pos) ||
        !mathx::is_sane(component_rot)) {
        return out;
    }
    const Quat inv = mathx::q_inverse(hand.rot);
    out.pos = mathx::q_rotate(inv, component_pos - hand.pos);
    out.rot = mathx::q_normalized(mathx::q_mul(inv, component_rot));
    out.valid = mathx::is_sane(out.pos) && mathx::is_sane(out.rot);
    if (!out.valid) out = AttachOffset{};
    return out;
}

Vec3 apply_offset_pos(const HandPose& hand, const AttachOffset& off) {
    if (!off.valid || !mathx::is_sane(hand)) return {};
    const Vec3 p = hand.pos + mathx::q_rotate(hand.rot, off.pos);
    return mathx::is_sane(p) ? p : Vec3{};
}

Quat apply_offset_rot(const HandPose& hand, const AttachOffset& off) {
    if (!off.valid || !mathx::is_sane(hand)) return mathx::q_identity();
    return mathx::q_normalized(mathx::q_mul(hand.rot, off.rot));
}

const char* to_string(AttachState s) {
    switch (s) {
        case AttachState::Idle:          return "Idle";
        case AttachState::PendingAttach: return "PendingAttach";
        case AttachState::Attached:      return "Attached";
        case AttachState::Lost:          return "Lost";
        case AttachState::Reattach:      return "Reattach";
    }
    return "?";
}

// ------------------------------------------------------------------ Attachment

Attachment::Attachment() = default;

Attachment::Attachment(const AttachConfig& cfg) { set_config(cfg); }

void Attachment::set_config(const AttachConfig& cfg) {
    cfg_ = cfg;
    cfg_.max_attempts        = std::max(1, std::min(cfg_.max_attempts, 100));
    cfg_.max_reattach_cycles = std::max(0, std::min(cfg_.max_reattach_cycles, 10));
    cfg_.first_retry_s       = std::isfinite(cfg_.first_retry_s) ? std::max(0.0, cfg_.first_retry_s) : 0.05;
    cfg_.backoff_factor      = (std::isfinite(cfg_.backoff_factor) && cfg_.backoff_factor >= 1.0)
                                   ? cfg_.backoff_factor : 1.0;
    cfg_.max_retry_s         = (std::isfinite(cfg_.max_retry_s) && cfg_.max_retry_s >= 0.0) ? cfg_.max_retry_s : 2.0;
    cfg_.result_timeout_s    = (std::isfinite(cfg_.result_timeout_s) && cfg_.result_timeout_s > 0.0) ? cfg_.result_timeout_s : 0.5;
    cfg_.reattach_delay_s    = (std::isfinite(cfg_.reattach_delay_s) && cfg_.reattach_delay_s >= 0.0) ? cfg_.reattach_delay_s : 0.25;
}

Attachment::SideState& Attachment::get(Side side) { return sides_[side_index(side)]; }
const Attachment::SideState& Attachment::get(Side side) const { return sides_[side_index(side)]; }

double Attachment::retry_delay(int failed_attempt) const {
    const int n = std::max(1, failed_attempt);
    double d = cfg_.first_retry_s * std::pow(cfg_.backoff_factor, static_cast<double>(n - 1));
    if (!std::isfinite(d)) d = cfg_.max_retry_s;
    return std::min(cfg_.max_retry_s, std::max(0.0, d));
}

bool Attachment::begin_attach(Side side, std::string component, const HandPose& hand,
                              Vec3 component_pos, Quat component_rot, double now_s) {
    if (component.empty() || !hand.valid || !mathx::is_sane(hand) || !std::isfinite(now_s)) return false;
    AttachOffset off = capture_offset(hand, component_pos, component_rot);
    if (!off.valid) return false;

    SideState& s = get(side);
    s = SideState{};
    s.component       = std::move(component);
    s.offset          = off;
    s.state           = AttachState::PendingAttach;
    s.attempt         = 1;
    s.next_attempt_at = now_s;
    return true;
}

void Attachment::notify_lost(Side side, double now_s) {
    SideState& s = get(side);
    if (s.state != AttachState::Attached) return;
    s.state            = AttachState::Lost;
    s.lost_at          = std::isfinite(now_s) ? now_s : 0.0;
    s.awaiting         = false;
    s.pending_reattach = cfg_.max_reattach_cycles > 0;
    s.reattach_cycles  = 0;
}

bool Attachment::request_reattach(Side side, double now_s) {
    if (!std::isfinite(now_s)) return false;
    SideState& s = get(side);
    if (!s.offset.valid || s.component.empty()) return false;
    if (s.state == AttachState::Attached) return true;   // already there
    if (s.state == AttachState::Reattach) return true;   // already scheduled / in flight
    if (s.state != AttachState::Lost) return false;

    s.state           = AttachState::Reattach;
    s.attempt         = 1;
    s.next_attempt_at = now_s;
    s.awaiting        = false;
    s.pending_reattach = false;
    s.gave_up         = false;
    if (s.reattach_cycles < cfg_.max_reattach_cycles) ++s.reattach_cycles;
    return true;
}

bool Attachment::request_reattach(Side side, const HandPose& hand, Vec3 component_pos,
                                  Quat component_rot, double now_s) {
    if (!hand.valid || !std::isfinite(now_s)) return false;
    SideState& s = get(side);
    if (s.component.empty()) return false;
    AttachOffset off = capture_offset(hand, component_pos, component_rot);
    if (!off.valid) return false;
    s.offset          = off;
    s.state           = AttachState::Reattach;
    s.attempt         = 1;
    s.next_attempt_at = now_s;
    s.awaiting        = false;
    s.pending_reattach = false;
    s.gave_up         = false;
    if (s.reattach_cycles < cfg_.max_reattach_cycles) ++s.reattach_cycles;
    return true;
}

void Attachment::begin_detach(Side side, double /*now_s*/) {
    SideState& s = get(side);
    if (s.component.empty() && s.state == AttachState::Idle) return;
    s.detach_pending = true;
    s.state          = AttachState::Idle;
    s.awaiting       = false;
    s.pending_reattach = false;
    s.attempt        = 0;
}

void Attachment::on_result(Side side, bool success, double now_s) {
    SideState& s = get(side);
    if (!s.awaiting) return;  // stray or duplicate result: ignore
    s.awaiting = false;
    const double now = std::isfinite(now_s) ? now_s : s.awaiting_since;
    if (success) {
        s.state            = AttachState::Attached;
        s.pending_reattach = false;
        s.gave_up          = false;
        return;
    }
    fail_attempt(s, now);
}

void Attachment::fail_attempt(SideState& s, double now_s) {
    const int failed = std::max(1, s.attempt);
    s.awaiting = false;

    if (failed >= cfg_.max_attempts) {
        if (s.state == AttachState::Reattach && s.reattach_cycles < cfg_.max_reattach_cycles) {
            s.state            = AttachState::Lost;
            s.pending_reattach = true;
            s.lost_at          = now_s;
            return;
        }
        s.state            = AttachState::Lost;
        s.pending_reattach = false;
        s.gave_up          = true;
        return;
    }
    s.attempt++;
    s.next_attempt_at = now_s + retry_delay(failed);
}

Attachment::Action Attachment::poll(Side side, double now_s) {
    Action a;
    a.side = side;
    if (!std::isfinite(now_s)) return a;

    SideState& s = get(side);

    if (s.detach_pending) {
        s.detach_pending = false;
        a.kind      = Action::Kind::Detach;
        a.component = s.component;
        s.component.clear();
        s.offset = AttachOffset{};
        return a;
    }

    // Lost -> Reattach after the dwell, so the host gets a chance to respawn things.
    if (s.state == AttachState::Lost && s.pending_reattach &&
        now_s >= s.lost_at + cfg_.reattach_delay_s) {
        s.pending_reattach = false;
        if (s.reattach_cycles < cfg_.max_reattach_cycles) {
            ++s.reattach_cycles;
            s.state           = AttachState::Reattach;
            s.attempt         = 1;
            s.next_attempt_at = now_s;
        } else {
            s.state   = AttachState::Lost;
            s.gave_up = true;
        }
    }

    if (s.state != AttachState::PendingAttach && s.state != AttachState::Reattach) return a;

    // An unanswered request is a failure, not a stall.
    if (s.awaiting) {
        const double elapsed = now_s - s.awaiting_since;
        if (!(elapsed >= cfg_.result_timeout_s)) return a;
        fail_attempt(s, now_s);
        if (s.state != AttachState::PendingAttach && s.state != AttachState::Reattach) return a;
    }

    if (now_s < s.next_attempt_at) return a;

    a.kind        = Action::Kind::Attach;
    a.component   = s.component;
    a.offset_pos  = s.offset.pos;
    a.offset_rot  = mathx::q_to_rot(s.offset.rot);
    a.attempt     = s.attempt;
    s.awaiting        = true;
    s.awaiting_since  = now_s;
    return a;
}

void Attachment::reset(Side side) { get(side) = SideState{}; }

AttachState Attachment::state(Side side) const { return get(side).state; }
const std::string& Attachment::component(Side side) const { return get(side).component; }
const AttachOffset& Attachment::offset(Side side) const { return get(side).offset; }
int Attachment::attempts(Side side) const { return get(side).attempt; }
int Attachment::reattach_cycles(Side side) const { return get(side).reattach_cycles; }
bool Attachment::awaiting_result(Side side) const { return get(side).awaiting; }
bool Attachment::gave_up(Side side) const { return get(side).gave_up; }
double Attachment::next_attempt_at(Side side) const { return get(side).next_attempt_at; }

} // namespace cvr
