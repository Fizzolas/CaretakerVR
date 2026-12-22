// CaretakerVR -- pure-logic dual-eye Lumen VR optimization presets & sanitizer.
#include "lumen_vr.hpp"

#include <algorithm>
#include <cmath>

namespace cvr::rig {

namespace {

int clamp_int(int v, int lo, int hi) {
    return std::max(lo, std::min(hi, v));
}

double clamp_finite(double v, double lo, double hi, double fallback) {
    if (!std::isfinite(v)) return fallback;
    return std::max(lo, std::min(hi, v));
}

int snap_pow2_choice(int v, int a, int b, int c) {
    if (v < (a + b) / 2) return a;
    if (v < (b + c) / 2) return b;
    return c;
}

} // namespace

const char* to_string(LumenVrPreset p) {
    switch (p) {
        case LumenVrPreset::Off:          return "off";
        case LumenVrPreset::Balanced:     return "balanced";
        case LumenVrPreset::Performance:  return "performance";
        case LumenVrPreset::UltraGiReuse: return "ultra_gi_reuse";
    }
    return "balanced";
}

LumenVrPreset parse_lumen_preset(std::string_view s) {
    if (s == "off" || s == "disabled" || s == "0")              return LumenVrPreset::Off;
    if (s == "performance" || s == "perf")                      return LumenVrPreset::Performance;
    if (s == "ultra_gi_reuse" || s == "ultra" || s == "max")    return LumenVrPreset::UltraGiReuse;
    return LumenVrPreset::Balanced;
}

LumenVrConfig lumen_preset_config(LumenVrPreset p) {
    LumenVrConfig cfg;
    cfg.preset = p;
    cfg.stereo_optimizations = true;
    cfg.reuse_gi_for_reflections = true;
    cfg.share_translucency_radiance_cache = true;

    switch (p) {
        case LumenVrPreset::Off:
            cfg.enabled = false;
            break;

        case LumenVrPreset::Balanced:
            cfg.enabled = true;
            cfg.screen_probe_downsample = 32;
            cfg.integrate_downsample = 2;
            cfg.tracing_octahedron_res = 8;
            cfg.radiance_cache_grid_res = 32;
            cfg.radiance_cache_probe_res = 16;
            cfg.radiance_cache_trace_budget = 150;
            cfg.refl_max_roughness_clamp = 0.20;
            cfg.refl_radiance_min_roughness = 0.05;
            cfg.refl_radiance_max_roughness = 0.25;
            cfg.gi_rough_specular_max_roughness = 0.80;
            cfg.refl_downsample = 2;
            cfg.translucency_grid_pixel_size = 64;
            break;

        case LumenVrPreset::Performance:
            cfg.enabled = true;
            cfg.screen_probe_downsample = 32;
            cfg.integrate_downsample = 2;
            cfg.tracing_octahedron_res = 8;
            cfg.radiance_cache_grid_res = 24;
            cfg.radiance_cache_probe_res = 16;
            cfg.radiance_cache_trace_budget = 100;
            cfg.refl_max_roughness_clamp = 0.15;
            cfg.refl_radiance_min_roughness = 0.02;
            cfg.refl_radiance_max_roughness = 0.20;
            cfg.gi_rough_specular_max_roughness = 0.80;
            cfg.refl_downsample = 2;
            cfg.translucency_grid_pixel_size = 96;
            break;

        case LumenVrPreset::UltraGiReuse:
            cfg.enabled = true;
            cfg.screen_probe_downsample = 64;
            cfg.integrate_downsample = 2;
            cfg.tracing_octahedron_res = 4;
            cfg.radiance_cache_grid_res = 24;
            cfg.radiance_cache_probe_res = 8;
            cfg.radiance_cache_trace_budget = 80;
            cfg.refl_max_roughness_clamp = 0.05;
            cfg.refl_radiance_min_roughness = 0.00;
            cfg.refl_radiance_max_roughness = 0.10;
            cfg.gi_rough_specular_max_roughness = 0.90;
            cfg.refl_downsample = 2;
            cfg.translucency_grid_pixel_size = 96;
            break;
    }
    return cfg;
}

LumenVrConfig sanitize_lumen_config(LumenVrConfig cfg) {
    cfg.screen_probe_downsample = snap_pow2_choice(cfg.screen_probe_downsample, 16, 32, 64);
    cfg.integrate_downsample = clamp_int(cfg.integrate_downsample, 1, 2);
    cfg.tracing_octahedron_res = snap_pow2_choice(cfg.tracing_octahedron_res, 4, 8, 16);

    cfg.radiance_cache_grid_res = clamp_int(cfg.radiance_cache_grid_res, 16, 48);
    cfg.radiance_cache_probe_res = snap_pow2_choice(cfg.radiance_cache_probe_res, 8, 16, 32);
    cfg.radiance_cache_trace_budget = clamp_int(cfg.radiance_cache_trace_budget, 60, 400);

    cfg.refl_max_roughness_clamp = clamp_finite(cfg.refl_max_roughness_clamp, 0.0, 1.0, 0.20);
    cfg.refl_radiance_min_roughness = clamp_finite(cfg.refl_radiance_min_roughness, 0.0, 1.0, 0.05);
    cfg.refl_radiance_max_roughness = clamp_finite(cfg.refl_radiance_max_roughness,
                                                   cfg.refl_radiance_min_roughness, 1.0, 0.25);
    cfg.gi_rough_specular_max_roughness = clamp_finite(cfg.gi_rough_specular_max_roughness, 0.0, 1.0, 0.80);
    cfg.refl_downsample = clamp_int(cfg.refl_downsample, 1, 2);

    cfg.translucency_grid_pixel_size = clamp_int(cfg.translucency_grid_pixel_size, 32, 128);
    return cfg;
}

std::vector<LumenCvarEntry> build_lumen_vr_cvars(const LumenVrConfig& raw) {
    std::vector<LumenCvarEntry> out;
    if (!raw.enabled || raw.preset == LumenVrPreset::Off) {
        return out;
    }
    const LumenVrConfig c = sanitize_lumen_config(raw);
    out.reserve(17);

    // 1. Dual-eye stereo cache sharing & shrunk per-eye screen probe grid
    out.push_back({"r.Lumen.StereoOptimizations", false, c.stereo_optimizations ? 1 : 0, 0.0});
    out.push_back({"r.Lumen.ScreenProbeGather.DownsampleFactor", false, c.screen_probe_downsample, 0.0});
    out.push_back({"r.Lumen.ScreenProbeGather.IntegrateDownsampleFactor", false, c.integrate_downsample, 0.0});
    out.push_back({"r.Lumen.ScreenProbeGather.TracingOctahedronResolution", false, c.tracing_octahedron_res, 0.0});

    // 2. Shrunk world Radiance Cache probe grid & probe resolution
    out.push_back({"r.Lumen.ScreenProbeGather.RadianceCache.GridResolution", false, c.radiance_cache_grid_res, 0.0});
    out.push_back({"r.Lumen.ScreenProbeGather.RadianceCache.ProbeResolution", false, c.radiance_cache_probe_res, 0.0});
    out.push_back({"r.Lumen.ScreenProbeGather.RadianceCache.NumProbesToTraceBudget", false, c.radiance_cache_trace_budget, 0.0});
    out.push_back({"r.Lumen.ScreenProbeGather.MaxRoughnessToEvaluateRoughSpecular", true, 0, c.gi_rough_specular_max_roughness});

    // 3. Re-use GI rays & Radiance Cache for reflections (avoid duplicate reflection ray tracing)
    if (c.reuse_gi_for_reflections) {
        out.push_back({"r.Lumen.Reflections.MaxRoughnessToTraceClamp", true, 0, c.refl_max_roughness_clamp});
        out.push_back({"r.Lumen.Reflections.MaxRoughnessToTrace", true, 0, c.refl_max_roughness_clamp});
        out.push_back({"r.Lumen.Reflections.RadianceCache", false, 1, 0.0});
        out.push_back({"r.Lumen.Reflections.RadianceCache.MinRoughness", true, 0, c.refl_radiance_min_roughness});
        out.push_back({"r.Lumen.Reflections.RadianceCache.MaxRoughness", true, 0, c.refl_radiance_max_roughness});
    }
    out.push_back({"r.Lumen.Reflections.DownsampleFactor", false, c.refl_downsample, 0.0});
    out.push_back({"r.Lumen.Reflections.DownsampleCheckerboard", false, c.refl_downsample > 1 ? 1 : 0, 0.0});

    // 4. Share opaque Radiance Cache with translucency volume
    out.push_back({"r.Lumen.TranslucencyVolume.ShareRadianceCacheWithOpaque", false, c.share_translucency_radiance_cache ? 1 : 0, 0.0});
    out.push_back({"r.Lumen.TranslucencyVolume.GridPixelSize", false, c.translucency_grid_pixel_size, 0.0});

    return out;
}

} // namespace cvr::rig
