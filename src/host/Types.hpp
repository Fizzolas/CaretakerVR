// CaretakerVR plugin — host-independent types.
// UE space: X forward, Y right, Z up. Units are Unreal units (cm) unless a name
// says _m. Angles in degrees. No engine headers may be included here.
#pragma once
#include <cmath>
#include <cstdint>
#include <string>

namespace cvr {

struct Vec3 {
    double x{0}, y{0}, z{0};
    constexpr Vec3() = default;
    constexpr Vec3(double X, double Y, double Z) : x(X), y(Y), z(Z) {}
};
inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(Vec3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline Vec3 operator*(double s, Vec3 a) { return a * s; }
inline Vec3& operator+=(Vec3& a, Vec3 b) { a = a + b; return a; }
inline double dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline double length(Vec3 v) { return std::sqrt(dot(v, v)); }
inline Vec3 normalized(Vec3 v) {
    const double l = length(v);
    return l > 1e-9 ? v * (1.0 / l) : Vec3{0, 0, 0};
}
inline bool is_finite(Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// Pitch (up/down), Yaw (left/right), Roll — degrees, UE convention.
struct Rot {
    double pitch{0}, yaw{0}, roll{0};
    constexpr Rot() = default;
    constexpr Rot(double P, double Y, double R) : pitch(P), yaw(Y), roll(R) {}
};
inline bool is_finite(Rot r) {
    return std::isfinite(r.pitch) && std::isfinite(r.yaw) && std::isfinite(r.roll);
}

struct Quat {
    double x{0}, y{0}, z{0}, w{1};
    constexpr Quat() = default;
    constexpr Quat(double X, double Y, double Z, double W) : x(X), y(Y), z(Z), w(W) {}
};
inline bool is_finite(Quat q) {
    return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w);
}

struct HandPose {
    Vec3 pos;
    Quat rot;
    bool valid{false};
};

enum class Side { Left, Right };

// What the game said when we asked "what is in front of this hand".
struct TraceResult {
    bool     hit{false};
    double   distance_m{0.0};
    uint64_t actor_id{0};
    double   mass_kg{0.0};    // 0 = unknown
    double   size_hint{0.0};  // 0..1, bigger = easier to point at
    bool     blocked{false};  // geometry between hand and candidate
};

// Verbs are the game's own actions. Discovered at runtime; a plugin that cannot find
// one reports unsupported rather than pretending.
enum class Verb {
    Interact,   // press-to-use (doors, panels, pickups)
    Grab,       // hold-to-carry
    Release,
    Throw,
    Crouch,
    Sprint,
    Count
};

struct VerbArgs {
    Side     hand{Side::Right};
    uint64_t target_actor{0};
    Vec3     world_point{};
    Vec3     hand_velocity{};
};

// Structured trace of what the discovery pass found, for Doctor + tests.
struct DiscoveryReport {
    bool found_engine{false};
    bool found_world{false};
    bool found_player_controller{false};
    bool found_pawn{false};
    bool found_camera{false};

    std::string pawn_class;
    std::string camera_component;
    // Candidate first-person mesh components, ranked best-first.
    std::string fp_mesh_candidates[6]{};
    int         fp_mesh_count{0};
    // Verbs the game exposed, by Verb index.
    bool verb_supported[static_cast<int>(Verb::Count)]{};
    int  components_scanned{0};
};

} // namespace cvr
