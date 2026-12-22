// CaretakerVR — scripted, deterministic fake world for the interaction tests.
//
// Implements the frozen IHost shape (see interaction/model.hpp for the S0
// fallback) over a tiny sphere/AABB world. No engine, no OS, no randomness
// except the explicit seedable generator used by the soak harness.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "host/Types.hpp"
#include "interaction/model.hpp"

namespace cvr {
namespace test {

class MockHost final : public IHost {
public:
    static constexpr uint64_t kWallActor = 0xFFFFFFFFFFFFFFF0ull;

    struct Prop {
        uint64_t id = 0;
        std::string name;
        Vec3 pos;
        double mass_kg = 0.0;
        double size_hint = 0.3;
        double radius_m = 0.05;
        uint32_t tag = 0;
        bool alive = true;
    };
    struct Wall {
        Vec3 min;
        Vec3 max;
    };
    struct HapticRecord {
        Side side;
        double amplitude;
        double seconds;
    };
    struct Invocation {
        Verb verb;
        Side side;
        uint64_t target;
    };
    struct LogLine {
        int level;
        std::string text;
    };

    explicit MockHost(uint64_t seed = 0x9E3779B97F4A7C15ull) : rng_(seed) {
        hands_[0].pos = Vec3{20, -20, 120};
        hands_[1].pos = Vec3{20, 20, 120};
        hands_[0].rot = Quat{};
        hands_[1].rot = Quat{};
        hands_[0].valid = true;
        hands_[1].valid = true;
        hmd_.pos = Vec3{0, 0, 170};
        hmd_.rot = Quat{};
        hmd_.valid = true;
        for (int i = 0; i < static_cast<int>(Verb::Count); ++i) verbs_[i] = false;
        verbs_[static_cast<int>(Verb::Interact)] = true;
        verbs_[static_cast<int>(Verb::Grab)] = true;
        verbs_[static_cast<int>(Verb::Release)] = true;
        verbs_[static_cast<int>(Verb::Throw)] = true;
        spawn_default_world();
    }

    // --- IHost -----------------------------------------------------------------
    bool world_ready() const override { return world_ready_; }
    double world_to_metres() const override { return w2m_; }

    HandPose hand(Side s) const override {
        HandPose p = hands_[idx(s)];
        p.valid = p.valid && hand_valid_[idx(s)];
        return p;
    }
    HandPose hmd() const override { return hmd_; }
    Vec3 shoulder(Side s) const override {
        const double sign = (s == Side::Right) ? 1.0 : -1.0;
        return Vec3{hmd_.pos.x, hmd_.pos.y + sign * 18.0, hmd_.pos.z - 15.0};
    }
    Vec3 pawn_location() const override { return pawn_; }
    Rot pawn_rotation() const override { return pawn_rot_; }
    Vec3 camera_location() const override { return hmd_.pos; }

    bool trace_clear(Vec3 from, Vec3 to) const override {
        return segment_clearance(from, to, 0) < 0.0;
    }

    TraceResult trace_hand(Side s, double reach_m) const override {
        TraceResult r;
        if (!world_ready_ || !(reach_m > 0.0) || !std::isfinite(reach_m)) return r;
        const int i = idx(s);
        if (!hand_valid_[i] || !is_finite(hands_[i].pos) || !is_finite(hands_[i].rot))
            return r;
        const Vec3 o = hands_[i].pos;
        const Vec3 d = normalized(interaction::quat_rotate(interaction::quat_norm(hands_[i].rot), Vec3{1, 0, 0}));
        if (length(d) < 0.5) return r;

        const double tmax = reach_m / w2m_;
        double best = tmax;
        bool have = false;
        bool wall_hit = false;
        uint64_t actor = 0;

        for (const auto& p : props_) {
            if (!p.alive) continue;
            double t = 0.0;
            if (ray_sphere(o, d, p.pos, p.radius_m / w2m_, best, t) && t < best) {
                best = t;
                have = true;
                wall_hit = false;
                actor = p.id;
            }
        }
        for (const auto& w : walls_) {
            double t = 0.0;
            // Walls win ties: the prop's proxy point sits on its own surface.
            if (ray_aabb(o, d, w.min, w.max, best, t) && t <= best + 1e-9) {
                best = t;
                have = true;
                wall_hit = true;
                actor = kWallActor;
            }
        }
        if (!have) return r;

        r.hit = true;
        r.distance_m = best * w2m_;
        r.actor_id = actor;
        r.blocked = wall_hit;
        if (!wall_hit) {
            const Prop* p = prop(actor);
            if (p) {
                r.mass_kg = p->mass_kg;
                r.size_hint = p->size_hint;
            }
        }
        return r;
    }

    bool verb_available(Verb v) const override {
        const int i = static_cast<int>(v);
        return i >= 0 && i < static_cast<int>(Verb::Count) && verbs_[i];
    }

    bool verb_invoke(Verb v, const VerbArgs& a) override {
        if (!verb_available(v)) return false;
        invocations_.push_back(Invocation{v, a.hand, a.target_actor});
        return true;
    }

    AttachResult attach_component(Side s, const std::string& name, const Vec3&, const Rot&) override {
        attached_[idx(s)] = true;
        attached_name_[idx(s)] = name;
        return AttachResult::Ok;
    }
    bool detach_component(Side s) override {
        attached_[idx(s)] = false;
        attached_name_[idx(s)].clear();
        return true;
    }
    bool set_actor_transform(uint64_t actor_id, const Vec3& pos, const Rot&) override {
        Prop* p = prop(actor_id);
        if (!p) return false;
        p->pos = pos;
        ++transform_writes_;
        return true;
    }

    void haptic(Side s, double amplitude, double seconds) override {
        haptics_.push_back(HapticRecord{s, amplitude, seconds});
    }

    void log(Level level, const char* text) override {
        logs_.push_back(LogLine{static_cast<int>(level), std::string(text ? text : "")});
    }

    // --- scripting -------------------------------------------------------------
    void set_world_ready(bool v) { world_ready_ = v; }
    void set_world_to_metres(double v) {
        if (std::isfinite(v) && v > 0.0) w2m_ = v;
    }
    void set_pawn(Vec3 loc, Rot rot) {
        pawn_ = loc;
        pawn_rot_ = rot;
    }
    void set_hmd_pose(Vec3 pos, Quat rot) {
        hmd_.pos = pos;
        hmd_.rot = rot;
        hmd_.valid = true;
    }
    void set_hand_pose(Side s, Vec3 pos, Quat rot) {
        hands_[idx(s)].pos = pos;
        hands_[idx(s)].rot = rot;
        hands_[idx(s)].valid = true;
    }
    void aim_hand(Side s, Vec3 wrist, Vec3 target) {
        const Vec3 d = target - wrist;
        const double yaw = std::atan2(d.y, d.x) * 180.0 / 3.14159265358979323846;
        const double pitch = std::atan2(d.z, std::sqrt(d.x * d.x + d.y * d.y)) * 180.0 /
                             3.14159265358979323846;
        set_hand_pose(s, wrist, interaction::quat_from_yaw_pitch(yaw, pitch));
    }
    void set_hand_valid(Side s, bool v) { hand_valid_[idx(s)] = v; }
    void set_verb_available(Verb v, bool ok) {
        const int i = static_cast<int>(v);
        if (i >= 0 && i < static_cast<int>(Verb::Count)) verbs_[i] = ok;
    }
    void clear_verbs() {
        for (int i = 0; i < static_cast<int>(Verb::Count); ++i) verbs_[i] = false;
    }

    void add_prop(const Prop& p) {
        if (Prop* e = prop(p.id)) { *e = p; return; }
        props_.push_back(p);
    }
    void clear_props() { props_.clear(); }
    Prop* prop(uint64_t id) {
        for (auto& p : props_) {
            if (p.id == id) return &p;
        }
        return nullptr;
    }
    const Prop* prop(uint64_t id) const {
        for (const auto& p : props_) {
            if (p.id == id) return &p;
        }
        return nullptr;
    }
    void set_prop_pose(uint64_t id, Vec3 pos) {
        if (Prop* p = prop(id)) p->pos = pos;
    }
    void set_prop_alive(uint64_t id, bool alive) {
        if (Prop* p = prop(id)) p->alive = alive;
    }
    void add_wall(Vec3 mn, Vec3 mx) { walls_.push_back(Wall{mn, mx}); }
    void clear_walls() { walls_.clear(); }

    bool inside_any_wall(Vec3 p) const {
        for (const auto& w : walls_) {
            if (p.x >= w.min.x && p.x <= w.max.x && p.y >= w.min.y && p.y <= w.max.y &&
                p.z >= w.min.z && p.z <= w.max.z)
                return true;
        }
        return false;
    }

    // Metres from `from` to the first wall or non-ignored prop along the segment.
    // Returns -1 when the segment is clear.
    double segment_clearance(Vec3 from, Vec3 to, uint64_t ignored) const {
        const Vec3 delta = to - from;
        const double len = length(delta);
        if (!(len > 1e-9)) return -1.0;
        const Vec3 d = delta * (1.0 / len);
        double best = len;
        for (const auto& p : props_) {
            if (!p.alive || p.id == ignored) continue;
            double t = 0.0;
            if (ray_sphere(from, d, p.pos, p.radius_m / w2m_, best, t) && t < best) best = t;
        }
        for (const auto& w : walls_) {
            double t = 0.0;
            if (ray_aabb(from, d, w.min, w.max, best, t) && t < best) best = t;
        }
        if (best >= len - 1e-9) return -1.0;
        return best * w2m_;
    }

    // --- observation -----------------------------------------------------------
    const std::vector<HapticRecord>& haptics() const { return haptics_; }
    const std::vector<Invocation>& invocations() const { return invocations_; }
    const std::vector<LogLine>& logs() const { return logs_; }
    void clear_haptics() { haptics_.clear(); }
    void clear_invocations() { invocations_.clear(); }
    void clear_logs() { logs_.clear(); }
    bool attached(Side s) const { return attached_[idx(s)]; }
    const std::string& attached_name(Side s) const { return attached_name_[idx(s)]; }
    int transform_writes() const { return transform_writes_; }

    // --- deterministic rng -----------------------------------------------------
    void reseed(uint64_t seed) { rng_ = seed; }
    uint64_t next_u64() {
        rng_ += 0x9E3779B97F4A7C15ull;
        uint64_t z = rng_;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    uint32_t next_u32() { return static_cast<uint32_t>(next_u64() >> 32); }
    double next_unit() {
        return static_cast<double>(next_u64() >> 11) * (1.0 / 9007199254740992.0);
    }
    double next_range(double a, double b) { return a + (b - a) * next_unit(); }
    int next_int(int n) {
        return n > 0 ? static_cast<int>(next_u64() % static_cast<uint64_t>(n)) : 0;
    }

    void spawn_default_world() {
        props_.clear();
        walls_.clear();
        add_prop(Prop{1, "hose_rack", Vec3{32, 18, 126}, 8.2, 0.55, 0.04, 1, true});
        add_prop(Prop{2, "hose_spare", Vec3{70, -30, 100}, 7.5, 0.50, 0.04, 1, true});
        add_prop(Prop{3, "battery", Vec3{85, -52, 98}, 48.0, 0.35, 0.12, 0, true});
        add_prop(Prop{4, "canister", Vec3{-20, 40, 100}, 4.5, 0.30, 0.06, 0, true});
        add_wall(Vec3{-200, -200, -6}, Vec3{300, 300, 0});   // floor
        add_wall(Vec3{60, -10, 80}, Vec3{62, 10, 140});      // bulkhead
    }

private:
    static int idx(Side s) { return s == Side::Right ? 1 : 0; }

    static bool ray_sphere(Vec3 o, Vec3 d, Vec3 c, double r, double tmax, double& t) {
        const Vec3 oc = o - c;
        const double b = dot(oc, d);
        const double cc = dot(oc, oc) - r * r;
        const double disc = b * b - cc;
        if (disc < 0.0) return false;
        const double sq = std::sqrt(disc);
        double t0 = -b - sq;
        if (t0 < 0.0) t0 = -b + sq;
        if (t0 < 0.0 || t0 > tmax) return false;
        t = t0;
        return true;
    }

    static bool ray_aabb(Vec3 o, Vec3 d, Vec3 mn, Vec3 mx, double tmax, double& t) {
        double t0 = 0.0, t1 = tmax;
        const double os[3] = {o.x, o.y, o.z};
        const double ds[3] = {d.x, d.y, d.z};
        const double lo[3] = {mn.x, mn.y, mn.z};
        const double hi[3] = {mx.x, mx.y, mx.z};
        for (int a = 0; a < 3; ++a) {
            if (std::fabs(ds[a]) < 1e-12) {
                if (os[a] < lo[a] || os[a] > hi[a]) return false;
            } else {
                double ta = (lo[a] - os[a]) / ds[a];
                double tb = (hi[a] - os[a]) / ds[a];
                if (ta > tb) std::swap(ta, tb);
                if (ta > t0) t0 = ta;
                if (tb < t1) t1 = tb;
                if (t0 > t1) return false;
            }
        }
        t = t0;
        return true;
    }

    HandPose hands_[2];
    bool hand_valid_[2] = {true, true};
    Vec3 pawn_;
    Rot pawn_rot_;
    HandPose hmd_;
    bool world_ready_ = true;
    double w2m_ = 0.01;
    bool verbs_[static_cast<int>(Verb::Count)]{};
    std::vector<Prop> props_;
    std::vector<Wall> walls_;
    std::vector<HapticRecord> haptics_;
    std::vector<Invocation> invocations_;
    std::vector<LogLine> logs_;
    bool attached_[2] = {false, false};
    std::string attached_name_[2];
    int transform_writes_ = 0;
    uint64_t rng_;
};

} // namespace test
} // namespace cvr
