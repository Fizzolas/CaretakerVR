// CaretakerVR -- pure-logic dual-eye Lumen VR optimization presets & sanitizer.
//
// Zero Windows/UEVR headers so it stays inside the pure-logic contract boundary.
// Every emitted CVar is verified present in VoyageSteam-Win64-Shipping.exe (UE 5.8.2):
//   * Shrinks per-eye Screen Probe Gather grid (DownsampleFactor 16 -> 32/64)
//   * Shrinks Radiance Cache world probe grid & probe resolution (48/32 -> 32/16 or 24/8)
//   * Re-uses GI screen-probe / Radiance Cache rays for reflections (MaxRoughnessToTraceClamp
//     + Reflections.RadianceCache + TranslucencyVolume.ShareRadianceCacheWithOpaque)
#pragma once

#include <string_view>
#include <vector>

namespace cvr::rig {

enum class LumenVrPreset {
    Off,
    Balanced,
    Performance,
    UltraGiReuse
};

const char* to_string(LumenVrPreset p);
LumenVrPreset parse_lumen_preset(std::string_view s);

struct LumenVrConfig {
    bool enabled{true};
    LumenVrPreset preset{LumenVrPreset::Balanced};
    bool stereo_optimizations{true};

    // Per-eye Screen Probe Gather (power-of-2 enforced: 16, 32, or 64)
    int screen_probe_downsample{32};
    int integrate_downsample{2};      // 1 or 2
    int tracing_octahedron_res{8};    // 4, 8, or 16

    // World Radiance Cache (grid 16..48, probe res power-of-2: 8, 16, or 32)
    int radiance_cache_grid_res{32};
    int radiance_cache_probe_res{16};
    int radiance_cache_trace_budget{150};

    // Re-use GI rays / Radiance Cache for reflections
    bool   reuse_gi_for_reflections{true};
    double refl_max_roughness_clamp{0.20};
    double refl_radiance_min_roughness{0.05};
    double refl_radiance_max_roughness{0.25};
    double gi_rough_specular_max_roughness{0.80};
    int    refl_downsample{2};        // 1 or 2

    // Share Radiance Cache with volumetric/translucency lighting
    bool share_translucency_radiance_cache{true};
    int  translucency_grid_pixel_size{64};
};

LumenVrConfig lumen_preset_config(LumenVrPreset p);
LumenVrConfig sanitize_lumen_config(LumenVrConfig cfg);

struct LumenCvarEntry {
    const char* name;
    bool   is_float{false};
    int    i_val{0};
    double f_val{0.0};
};

std::vector<LumenCvarEntry> build_lumen_vr_cvars(const LumenVrConfig& cfg);

} // namespace cvr::rig
