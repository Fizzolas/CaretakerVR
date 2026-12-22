// CaretakerVR -- live UE 5.8.2 dual-eye Lumen VR CVar optimizer. See lumen_vr.hpp.
#include "bind/lumen_vr.hpp"

#include <cstdio>
#include <string>
#include <vector>

#include "bind/ue.hpp"
#include "bind/uevr_host.hpp"
#include "core/log.hpp"
#include "core/seh.hpp"

namespace cvr {

namespace {

std::wstring fmt_float_w(double v) {
    wchar_t buf[64]{};
    std::swprintf(buf, sizeof(buf) / sizeof(wchar_t), L"%.3f", v);
    return buf;
}

std::wstring fmt_int_w(int v) {
    return std::to_wstring(v);
}

constexpr const char* kReadbackCvars[] = {
    "r.Lumen.StereoOptimizations",
    "r.Lumen.ScreenProbeGather.DownsampleFactor",
    "r.Lumen.ScreenProbeGather.IntegrateDownsampleFactor",
    "r.Lumen.ScreenProbeGather.TracingOctahedronResolution",
    "r.Lumen.ScreenProbeGather.RadianceCache.GridResolution",
    "r.Lumen.ScreenProbeGather.RadianceCache.ProbeResolution",
    "r.Lumen.ScreenProbeGather.RadianceCache.NumProbesToTraceBudget",
    "r.Lumen.ScreenProbeGather.MaxRoughnessToEvaluateRoughSpecular",
    "r.Lumen.Reflections.MaxRoughnessToTraceClamp",
    "r.Lumen.Reflections.MaxRoughnessToTrace",
    "r.Lumen.Reflections.RadianceCache",
    "r.Lumen.Reflections.RadianceCache.MinRoughness",
    "r.Lumen.Reflections.RadianceCache.MaxRoughness",
    "r.Lumen.Reflections.DownsampleFactor",
    "r.Lumen.Reflections.DownsampleCheckerboard",
    "r.Lumen.TranslucencyVolume.ShareRadianceCacheWithOpaque",
    "r.Lumen.TranslucencyVolume.GridPixelSize",
};

bool is_float_cvar(const std::string& name) {
    return name.find("Roughness") != std::string::npos;
}

} // namespace

LumenVrModule::LumenVrModule(UevrHost& host, rig::LumenVrConfig cfg)
    : host_(host), cfg_(rig::sanitize_lumen_config(cfg)) {}

bool LumenVrModule::init() {
    cvr::log::info("[lumen-vr] configured: enabled=%s preset=%s probe_ds=%d radiance=%d/%d refl_max_rough=%.2f gi_reuse=%s (applies only in VR/VirtualVR; auto-restores on flat)",
                   cfg_.enabled ? "true" : "false",
                   rig::to_string(cfg_.preset),
                   cfg_.screen_probe_downsample,
                   cfg_.radiance_cache_grid_res,
                   cfg_.radiance_cache_probe_res,
                   cfg_.refl_max_roughness_clamp,
                   cfg_.reuse_gi_for_reflections ? "true" : "false");
    return true;
}

void LumenVrModule::apply_live_config(const rig::LumenVrConfig& cfg) {
    cfg_ = rig::sanitize_lumen_config(cfg);
    dirty_ = true;
}

void LumenVrModule::apply_vr_cvars() {
    const auto entries = rig::build_lumen_vr_cvars(cfg_);
    if (entries.empty()) {
        if (applied_) restore_stock_cvars();
        dirty_ = false;
        return;
    }

    int applied = 0;
    int missing = 0;
    bool cm_ok = false;

    cvr::seh::call([&] {
        try {
            auto* cm = ue::API::get()->get_console_manager();
            if (cm == nullptr) return;
            cm_ok = true;

            for (const auto& e : entries) {
                const std::string name_s = e.name;
                auto& rec = saved_[name_s];
                if (rec.wname.empty()) {
                    rec.name = name_s;
                    rec.wname = ue::widen(name_s);
                    rec.is_float = e.is_float;
                }

                auto* var = cm->find_variable(rec.wname);
                if (var == nullptr) {
                    ++missing;
                    continue;
                }

                if (!rec.saved) {
                    if (e.is_float) rec.orig_f = var->get_float();
                    else rec.orig_i = var->get_int();
                    rec.saved = true;
                }

                const std::wstring wval = e.is_float ? fmt_float_w(e.f_val) : fmt_int_w(e.i_val);
                var->set(wval);
                ++applied;
            }
        } catch (...) {
            cm_ok = false;
        }
    });

    if (!cm_ok) {
        cvr::log::warn("[lumen-vr] FConsoleManager unavailable; will retry next tick");
        return;
    }

    applied_count_ = applied;
    missing_count_ = missing;
    applied_ = (applied > 0);
    dirty_ = false;

    cvr::log::info("[lumen-vr] applied preset=%s (%d/%zu CVars, missing=%d; probe_ds=%d radiance=%d/%d refl_clamp=%.2f gi_reuse=%d)",
                   rig::to_string(cfg_.preset), applied, entries.size(), missing,
                   cfg_.screen_probe_downsample, cfg_.radiance_cache_grid_res,
                   cfg_.radiance_cache_probe_res, cfg_.refl_max_roughness_clamp,
                   cfg_.reuse_gi_for_reflections ? 1 : 0);
}

void LumenVrModule::restore_stock_cvars() {
    if (saved_.empty()) {
        applied_ = false;
        applied_count_ = 0;
        dirty_ = false;
        return;
    }

    int restored = 0;
    cvr::seh::call([&] {
        try {
            auto* cm = ue::API::get()->get_console_manager();
            if (cm == nullptr) return;
            for (const auto& kv : saved_) {
                const SavedCvar& rec = kv.second;
                if (!rec.saved) continue;
                auto* var = cm->find_variable(rec.wname);
                if (var == nullptr) continue;
                const std::wstring wval = rec.is_float ? fmt_float_w(rec.orig_f) : fmt_int_w(rec.orig_i);
                var->set(wval);
                ++restored;
            }
        } catch (...) {
        }
    });

    applied_ = false;
    applied_count_ = 0;
    dirty_ = false;
    cvr::log::info("[lumen-vr] restored %d stock flatscreen Lumen CVar(s)", restored);
}

void LumenVrModule::tick(float) {
    const bool vr_or_virtual = (host_.source() == PoseSource::VR || host_.virtual_hmd_active());
    const bool want = cfg_.enabled && cfg_.preset != rig::LumenVrPreset::Off && vr_or_virtual;

    if (want && (!applied_ || dirty_)) {
        apply_vr_cvars();
    } else if (!want && applied_) {
        restore_stock_cvars();
    }
}

void LumenVrModule::reset() {
    if (applied_) {
        restore_stock_cvars();
    }
}

std::string LumenVrModule::live_readback_json() const {
    std::string out;
    out.reserve(1400);
    char head[256];
    std::snprintf(head, sizeof(head),
                  "{\"active\":%s,\"preset\":\"%s\",\"applied_count\":%d,\"missing_count\":%d,\"cvars\":{",
                  applied_ ? "true" : "false",
                  rig::to_string(cfg_.preset),
                  applied_count_,
                  missing_count_);
    out += head;

    bool first = true;
    cvr::seh::call([&] {
        try {
            auto* cm = ue::API::get()->get_console_manager();
            if (cm == nullptr) return;
            for (const char* cname : kReadbackCvars) {
                const std::string ns = cname;
                const std::wstring ws = ue::widen(ns);
                auto* var = cm->find_variable(ws);
                if (var == nullptr) continue;
                if (!first) out += ",";
                first = false;
                char item[160];
                if (is_float_cvar(ns)) {
                    std::snprintf(item, sizeof(item), "\"%s\":%.3f", cname, var->get_float());
                } else {
                    std::snprintf(item, sizeof(item), "\"%s\":%d", cname, var->get_int());
                }
                out += item;
            }
        } catch (...) {
        }
    });

    out += "}}";
    return out;
}

} // namespace cvr
