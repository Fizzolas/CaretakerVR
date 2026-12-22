#include "calibration.hpp"

#include <algorithm>
#include <cmath>

#include "../math/mathx.hpp"

namespace cvr {
namespace {

constexpr int kMaxSamples = 512;

struct Valid {
    Vec3 pos;
    Quat rot;
    Vec3 comp_pos;
    Quat comp_rot;
};

// Cyclic Jacobi eigen decomposition of a 4x4 symmetric matrix.
// A is destroyed; V receives the eigenvectors as columns; d receives the eigenvalues.
void jacobi4(double A[4][4], double V[4][4], double d[4]) {
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) V[i][j] = (i == j) ? 1.0 : 0.0;
    }
    for (int sweep = 0; sweep < 64; ++sweep) {
        double off = 0.0;
        for (int i = 0; i < 4; ++i) {
            for (int j = i + 1; j < 4; ++j) off += A[i][j] * A[i][j];
        }
        if (!(off > 1e-28)) break;
        for (int p = 0; p < 3; ++p) {
            for (int q = p + 1; q < 4; ++q) {
                const double apq = A[p][q];
                if (std::fabs(apq) < 1e-300) continue;
                const double theta = (A[q][q] - A[p][p]) / (2.0 * apq);
                const double sign = (theta >= 0.0) ? 1.0 : -1.0;
                const double t = sign / (std::fabs(theta) + std::sqrt(theta * theta + 1.0));
                const double c = 1.0 / std::sqrt(t * t + 1.0);
                const double s = t * c;
                for (int k = 0; k < 4; ++k) {
                    const double akp = A[k][p], akq = A[k][q];
                    A[k][p] = c * akp - s * akq;
                    A[k][q] = s * akp + c * akq;
                }
                for (int k = 0; k < 4; ++k) {
                    const double apk = A[p][k], aqk = A[q][k];
                    A[p][k] = c * apk - s * aqk;
                    A[q][k] = s * apk + c * aqk;
                }
                for (int k = 0; k < 4; ++k) {
                    const double vkp = V[k][p], vkq = V[k][q];
                    V[k][p] = c * vkp - s * vkq;
                    V[k][q] = s * vkp + c * vkq;
                }
            }
        }
    }
    for (int i = 0; i < 4; ++i) d[i] = A[i][i];
}

// Dominant-eigenvector mean of a set of unit quaternions (chordal L2 on S^3, which is
// the orthogonal-Procrustes / Horn absolute-orientation solution for this problem).
Quat quaternion_mean(const Quat* q, int n) {
    if (n <= 0) return mathx::q_identity();
    double S[4][4] = {};
    for (int i = 0; i < n; ++i) {
        const Quat v = mathx::q_normalized(q[i]);
        const double a[4] = {v.x, v.y, v.z, v.w};
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) S[r][c] += a[r] * a[c];
        }
    }
    double V[4][4];
    double d[4];
    jacobi4(S, V, d);
    int best = 0;
    for (int i = 1; i < 4; ++i) {
        if (d[i] > d[best]) best = i;
    }
    const Quat out{V[0][best], V[1][best], V[2][best], V[3][best]};
    return mathx::q_normalized(out);
}

int collect(const CalibSample* in, int count, int cap, Valid* out) {
    if (in == nullptr || count <= 0) return 0;
    int n = 0;
    for (int i = 0; i < count && n < cap; ++i) {
        const CalibSample& s = in[i];
        if (!s.hand.valid) continue;
        if (!mathx::is_sane(s.hand) || !mathx::is_sane(s.comp_pos) || !mathx::is_sane(s.comp_rot)) continue;
        out[n].pos      = s.hand.pos;
        out[n].rot      = mathx::q_normalized(s.hand.rot);
        out[n].comp_pos = s.comp_pos;
        out[n].comp_rot = mathx::q_normalized(s.comp_rot);
        ++n;
    }
    return n;
}

CalibResult fail(const char* why, int used) {
    CalibResult r{};
    r.ok         = false;
    r.confidence = 0.0;
    r.used       = used;
    r.reason     = why;
    r.offset     = AttachOffset{};
    return r;
}

double spread_of(const Valid* v, int n, Vec3 centroid) {
    if (n <= 1) return 0.0;
    double acc = 0.0;
    for (int i = 0; i < n; ++i) {
        const Vec3 d = v[i].pos - centroid;
        acc += length(d) * length(d);
    }
    acc /= static_cast<double>(n);
    return acc > 0.0 ? std::sqrt(acc) : 0.0;
}

// Fills residual statistics and the confidence product for a candidate offset.
void score(const Valid* v, int n, const CalibConfig& cfg, Vec3 centroid, double spread, CalibResult& r) {
    double pos_acc = 0.0;
    double rot_acc = 0.0;
    for (int i = 0; i < n; ++i) {
        HandPose h;
        h.pos   = v[i].pos;
        h.rot   = v[i].rot;
        h.valid = true;
        const Vec3 pred = apply_offset_pos(h, r.offset);
        const Vec3 d    = v[i].comp_pos - pred;
        pos_acc += length(d) * length(d);
        const double ang = mathx::q_angle_deg(apply_offset_rot(h, r.offset), v[i].comp_rot);
        rot_acc += ang * ang;
    }
    const double inv_n = 1.0 / static_cast<double>(n);
    r.rms_mm      = std::sqrt(pos_acc * inv_n) * 10.0;  // ue (cm) -> mm
    r.rot_rms_deg = std::sqrt(rot_acc * inv_n);
    (void)centroid;

    const double sample_f = mathx::clamp01(static_cast<double>(n) / 8.0);
    const double geom_f   = mathx::clamp01(spread / std::max(1e-9, cfg.spread_saturation_ue));
    const double res_f    = 1.0 / (1.0 + r.rms_mm / std::max(1e-9, cfg.rms_scale_mm));
    const double rot_f    = 1.0 / (1.0 + r.rot_rms_deg / std::max(1e-9, cfg.rot_scale_deg));
    r.confidence = mathx::clamp01(sample_f * geom_f * res_f * rot_f);
    if (!std::isfinite(r.confidence)) r.confidence = 0.0;
}

} // namespace

CalibResult solve_offset_2pt(const CalibSample* samples, int count) {
    Valid v[kMaxSamples];
    const int n = collect(samples, count, kMaxSamples, v);
    if (n == 0) return fail("none", 0);
    if (n < 2) return fail("too_few", n);

    Quat acc{0.0, 0.0, 0.0, 0.0};
    Vec3 pos_acc{};
    const Quat ref = mathx::q_mul(mathx::q_inverse(v[0].rot), v[0].comp_rot);
    for (int i = 0; i < n; ++i) {
        Quat qi = mathx::q_mul(mathx::q_inverse(v[i].rot), v[i].comp_rot);
        if (mathx::q_dot(qi, ref) < 0.0) qi = mathx::q_scale(qi, -1.0);
        acc = Quat{acc.x + qi.x, acc.y + qi.y, acc.z + qi.z, acc.w + qi.w};
        pos_acc += mathx::q_rotate(mathx::q_inverse(v[i].rot), v[i].comp_pos - v[i].pos);
    }
    const double inv_n = 1.0 / static_cast<double>(n);

    CalibResult r{};
    r.offset.pos   = pos_acc * inv_n;
    r.offset.rot   = mathx::q_normalized(acc);
    r.offset.valid = mathx::is_sane(r.offset.pos) && mathx::is_sane(r.offset.rot);
    r.used         = n;
    r.reason       = "two_point";
    if (!r.offset.valid) return fail("degenerate", n);

    Vec3 centroid{};
    for (int i = 0; i < n; ++i) centroid += v[i].pos;
    centroid = centroid * inv_n;
    const double spread = spread_of(v, n, centroid);
    if (spread < 1e-6) return fail("degenerate", n);

    CalibConfig cfg{};
    score(v, n, cfg, centroid, spread, r);
    r.confidence = std::min(r.confidence, 0.35);  // two samples cannot validate anything
    r.ok         = true;
    return r;
}

CalibResult solve_offset(const CalibSample* samples, int count, const CalibConfig& cfg) {
    const int cap = std::max(2, std::min(cfg.max_samples, kMaxSamples));
    Valid v[kMaxSamples];
    const int n = collect(samples, count, cap, v);
    if (n == 0) return fail("none", 0);
    if (n == 1) return fail("too_few", 1);
    if (n == 2) return solve_offset_2pt(samples, count);

    Vec3 centroid{};
    for (int i = 0; i < n; ++i) centroid += v[i].pos;
    centroid = centroid * (1.0 / static_cast<double>(n));

    const double spread = spread_of(v, n, centroid);
    if (spread < 1e-6) return fail("degenerate", n);  // identical hand poses

    // Rotation: mean of the per-sample relative rotations (the offset is a child of the
    // hand, so each sample gives one direct estimate of it).
    Quat rel[kMaxSamples];
    for (int i = 0; i < n; ++i) rel[i] = mathx::q_mul(mathx::q_inverse(v[i].rot), v[i].comp_rot);

    CalibResult r{};
    r.offset.rot = quaternion_mean(rel, n);

    // Position: mean of the hand-local translations.
    Vec3 pos_acc{};
    for (int i = 0; i < n; ++i) {
        pos_acc += mathx::q_rotate(mathx::q_inverse(v[i].rot), v[i].comp_pos - v[i].pos);
    }
    r.offset.pos   = pos_acc * (1.0 / static_cast<double>(n));
    r.offset.valid = mathx::is_sane(r.offset.pos) && mathx::is_sane(r.offset.rot);
    r.used         = n;
    r.reason       = "ok";
    if (!r.offset.valid) return fail("degenerate", n);

    score(v, n, cfg, centroid, spread, r);
    r.ok = (n >= std::max(2, cfg.min_samples));
    if (!r.ok) {
        r.confidence = 0.0;
        r.reason     = "too_few";
    }
    return r;
}

} // namespace cvr
