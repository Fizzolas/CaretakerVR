// CaretakerVR_Core -- hot-reloadable VR engine & interaction core DLL.
//
// Loaded by plugins\CaretakerVR.dll via the plain C ABI in loader/core_abi.hpp.
// Can be rebuilt and hot-reloaded while the game stays running.
#include <windows.h>
#include <Xinput.h>

#include "uevr/API.hpp"

#include "bind/arms.hpp"
#include "bind/diag_module.hpp"
#include "bind/interaction_driver.hpp"
#include "bind/lumen_vr.hpp"
#include "bind/probe.hpp"
#include "bind/sdk_dump.hpp"
#include "bind/telemetry.hpp"
#include "bind/uevr_host.hpp"
#include "bind/vr_actions.hpp"
#include "core/config.hpp"
#include "core/log.hpp"
#include "core/module.hpp"
#include "core/seh.hpp"
#include "loader/core_abi.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <string>

#ifndef CVR_VERSION
#define CVR_VERSION "0.5.0"
#endif

namespace {

constexpr const char* kPluginName = "CaretakerVR";

std::string narrow(const std::wstring& text) {
    if (text.empty()) return {};
    const int source_length = static_cast<int>(text.size());
    const int needed = ::WideCharToMultiByte(CP_UTF8, 0, text.c_str(), source_length, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<std::size_t>(needed), '\0');
    const int written = ::WideCharToMultiByte(CP_UTF8, 0, text.c_str(), source_length, out.data(), needed, nullptr, nullptr);
    if (written <= 0) return {};
    out.resize(static_cast<std::size_t>(written));
    return out;
}

class CoreModule final : public cvr::Module {
public:
    CoreModule(int tick_log_every, int flush_every)
        : tick_log_every_(tick_log_every > 0 ? tick_log_every : 600),
          flush_every_(flush_every > 0 ? flush_every : 600) {}

    const char* name() const noexcept override { return "CoreModule"; }

    bool init() override {
        ticks_ = 0;
        accumulated_seconds_ = 0.0;
        samples_ = 0;
        cvr::log::info("%s: init (log every %d ticks, flush every %d ticks)",
                       name(), tick_log_every_, flush_every_);
        return true;
    }

    void tick(float delta_seconds) override {
        ++ticks_;
        if (delta_seconds > 0.0f) {
            accumulated_seconds_ += static_cast<double>(delta_seconds);
            ++samples_;
        }
        if (ticks_ % static_cast<std::uint64_t>(tick_log_every_) != 0) return;

        const double average_ms = samples_ > 0 ? (accumulated_seconds_ / static_cast<double>(samples_)) * 1000.0 : 0.0;
        const double fps = average_ms > 0.0 ? 1000.0 / average_ms : 0.0;
        cvr::log::info("%s alive: %llu ticks, avg frame %.2f ms (%.1f fps), %zu module(s) registered",
                       name(), static_cast<unsigned long long>(ticks_), average_ms, fps,
                       cvr::Registry::instance().size());
        accumulated_seconds_ = 0.0;
        samples_ = 0;

        if (flush_every_ > 0 && ticks_ % static_cast<std::uint64_t>(flush_every_) == 0) {
            cvr::log::to_file("CoreModule periodic snapshot");
        }
    }

    void reset() override {
        cvr::log::info("%s: reset (device reset / level change)", name());
        ticks_ = 0;
        accumulated_seconds_ = 0.0;
        samples_ = 0;
    }

private:
    int tick_log_every_{600};
    int flush_every_{600};
    std::uint64_t ticks_{0};
    double accumulated_seconds_{0.0};
    std::uint64_t samples_{0};
};

class HostModule final : public cvr::Module {
public:
    explicit HostModule(cvr::UevrHost& host) : host_(host) {}
    const char* name() const noexcept override { return "Host"; }
    void tick(float dt) override {
        host_.refresh(dt > 0.0f ? (double)dt : 0.0);
        const cvr::PoseSource s = host_.source();
        if (s != last_) {
            cvr::log::info("[host] pose source: %s -> %s", cvr::to_string(last_), cvr::to_string(s));
            last_ = s;
        }
    }
private:
    cvr::UevrHost& host_;
    cvr::PoseSource last_{cvr::PoseSource::None};
};

cvr::Vec3 parse_vec(const std::string& text, cvr::Vec3 fallback) {
    cvr::Vec3 v;
    if (std::sscanf(text.c_str(), "%lf , %lf , %lf", &v.x, &v.y, &v.z) == 3) return v;
    return fallback;
}

cvr::Rot parse_rot(const std::string& text, cvr::Rot fallback) {
    cvr::Rot r;
    if (std::sscanf(text.c_str(), "%lf , %lf , %lf", &r.pitch, &r.yaw, &r.roll) == 3) return r;
    return fallback;
}

std::string vec_text(const cvr::Vec3& v) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%.1f,%.1f,%.1f", v.x, v.y, v.z);
    return buf;
}

struct CoreState {
    cvr::Config config;
    std::unique_ptr<cvr::UevrHost> host;
    cvr::VrActionBridge action_bridge;
    cvr::ArmsModule* arms{nullptr};
    cvr::InteractionModule* interact{nullptr};
    cvr::LumenVrModule* lumen_vr{nullptr};
    cvr::ProbeModule* probe{nullptr};
    cvr::SdkDumpModule* sdk_dump{nullptr};
    cvr::TelemetryModule* telemetry{nullptr};
    bool post_tick_seen{false};

    void seed(std::string_view s, std::string_view k, std::string_view v) {
        if (!config.has(s, k)) config.set_string(s, k, v);
    }

    void seed_defaults() {
        seed("core", "log_level", "info");
        seed("core", "tick_log_every_ticks", "600");
        seed("core", "log_flush_every_ticks", "600");
        seed("features", "core_enabled", "true");
        seed("features", "probe_enabled", "true");
        seed("features", "sdk_dump_enabled", "true");
        seed("features", "arms_enabled", "true");
        seed("features", "interaction_enabled", "true");
        seed("features", "lumen_vr_enabled", "true");
        seed("features", "diag_enabled", "true");
        seed("features", "telemetry_enabled", "true");
        // Flatscreen safety: sim mode is OPT-IN ONLY (false by default).
        seed("sim", "enabled", "false");
        seed("sim", "keys", "false");
        seed("sim", "right_offset_cm", vec_text(cvr::SimHandsConfig{}.right_offset));
        seed("sim", "left_offset_cm", vec_text(cvr::SimHandsConfig{}.left_offset));
        seed("arms", "mode", "auto");
        seed("arms", "detach_leader_pose", "false");
        seed("arms", "ik_space", "component");
        seed("arms", "ik_weight", "1.0");
        seed("arms", "left_component", "SK_LeftArm");
        seed("arms", "right_component", "SK_RightArm");
        seed("arms", "left_offset_cm", "0,0,0");
        seed("arms", "right_offset_cm", "0,0,0");
        seed("arms", "left_rot_offset_deg", "0,0,0");
        seed("arms", "right_rot_offset_deg", "0,0,0");
        seed("vr_camera", "decouple_hand_from_camera", "true");
        seed("vr_camera", "lock_right_stick_pitch", "true");
        seed("vr_camera", "hide_uevr_gui", "true");
        seed("interaction", "redirect_pointer_in_vr", "true");
        seed("interaction", "redirect_pointer_in_sim", "false");
        seed("interaction", "show_hand_ray", "true");
        seed("interaction", "reach_m", "2.0");
        seed("vr_input", "remap_actions", "true");
        seed("vr_input", "log_buttons", "true");
        seed("vr_input", "left_handed", "false");
        seed("vr_input", "diegetic_slots", "true");
        seed("vr_input", "shift_chords", "true");
        seed("vr_input", "physical_gestures", "true");
        seed("vr_input", "physical_ads", "true");
        seed("vr_input", "hand_aim_placement", "true");
        seed("vr_lumen", "enabled", "true");
        seed("vr_lumen", "preset", "balanced");
        seed("vr_lumen", "stereo_optimizations", "true");
        seed("vr_lumen", "screen_probe_downsample", "32");
        seed("vr_lumen", "radiance_cache_grid_res", "32");
        seed("vr_lumen", "radiance_cache_probe_res", "16");
        seed("vr_lumen", "reuse_gi_for_reflections", "true");
        seed("vr_lumen", "refl_max_roughness_clamp", "0.20");
        seed("vr_lumen", "refl_downsample", "2");
        seed("telemetry", "port", "17835");
    }

    void add_feature(cvr::Registry& registry, std::unique_ptr<cvr::Module> m, std::string_view key) {
        cvr::Module* added = registry.add(std::move(m));
        if (added == nullptr) return;
        const bool on = config.get_bool("features", key, true);
        added->set_enabled(on);
        cvr::log::info("module %s: %s", added->name(), on ? "enabled" : "disabled by config");
    }
};

std::unique_ptr<CoreState> g_state;

bool core_startup(const void* uevr_init_param) {
    try {
        if (uevr_init_param == nullptr) return false;
        uevr::API::initialize(static_cast<const UEVR_PluginInitializeParam*>(uevr_init_param));

        g_state = std::make_unique<CoreState>();
        CoreState& st = *g_state;

        cvr::log::set_level(cvr::log::Level::Info);
        cvr::log::info("=== %s Core %s loaded ===", kPluginName, CVR_VERSION);
        cvr::log::info("built %s %s, MSVC %d, ABI v%u", __DATE__, __TIME__, _MSC_VER, CVR_CORE_ABI_VERSION);
        cvr::log::info("dll directory: %s", narrow(cvr::log::module_dir()).c_str());

        // Prefer CaretakerVR.ini in parent plugins\ directory if core lives in plugins\CaretakerVR\.
        const std::wstring cfg_path = cvr::Config::default_path();
        st.config.set_path(cfg_path);
        const bool existed = st.config.load();
        cvr::log::info("config %s: %s (%zu key(s))",
                       existed ? "loaded" : "missing, using defaults",
                       narrow(cfg_path).c_str(), st.config.key_count());
        st.seed_defaults();
        if (st.config.dirty()) st.config.save();

        cvr::log::set_level(cvr::log::level_from_string(st.config.get_string("core", "log_level", "info")));

        cvr::Registry& registry = cvr::Registry::instance();
        registry.clear();

        const int tick_log_every = st.config.get_int("core", "tick_log_every_ticks", 600);
        const int flush_every = st.config.get_int("core", "log_flush_every_ticks", 600);
        if (cvr::Module* core = registry.add(std::make_unique<CoreModule>(tick_log_every, flush_every))) {
            core->set_enabled(st.config.get_bool("features", "core_enabled", true));
        }

        cvr::SimHandsConfig sim;
        sim.enabled = st.config.get_bool("sim", "enabled", false);
        sim.keys = st.config.get_bool("sim", "keys", false);
        sim.right_offset = parse_vec(st.config.get_string("sim", "right_offset_cm", ""), sim.right_offset);
        sim.left_offset = parse_vec(st.config.get_string("sim", "left_offset_cm", ""), sim.left_offset);

        cvr::VrCameraConfig vr_cam;
        vr_cam.decouple_hand_from_camera = st.config.get_bool("vr_camera", "decouple_hand_from_camera", true);
        vr_cam.lock_right_stick_pitch = st.config.get_bool("vr_camera", "lock_right_stick_pitch", true);
        vr_cam.hide_uevr_gui = st.config.get_bool("vr_camera", "hide_uevr_gui", true);
        st.host = std::make_unique<cvr::UevrHost>(sim, vr_cam);

        cvr::ArmsConfig arms;
        const std::string arms_mode = st.config.get_string("arms", "mode", "auto");
        if (arms_mode == "poseable") arms.mode = cvr::ArmsMode::PoseableIk;
        else if (arms_mode == "ik") arms.mode = cvr::ArmsMode::Ik;
        else if (arms_mode == "follow") arms.mode = cvr::ArmsMode::Follow;
        else if (arms_mode == "off") arms.mode = cvr::ArmsMode::Off;
        else arms.mode = cvr::ArmsMode::Auto;
        arms.detach_leader_pose = st.config.get_bool("arms", "detach_leader_pose", false);
        arms.ik_world_space = st.config.get_string("arms", "ik_space", "component") == "world";
        arms.ik_weight = st.config.get_double("arms", "ik_weight", 1.0);
        arms.component[0] = st.config.get_string("arms", "left_component", "SK_LeftArm");
        arms.component[1] = st.config.get_string("arms", "right_component", "SK_RightArm");
        arms.offset[0] = parse_vec(st.config.get_string("arms", "left_offset_cm", ""), {});
        arms.offset[1] = parse_vec(st.config.get_string("arms", "right_offset_cm", ""), {});
        arms.rot_offset[0] = parse_rot(st.config.get_string("arms", "left_rot_offset_deg", ""), {});
        arms.rot_offset[1] = parse_rot(st.config.get_string("arms", "right_rot_offset_deg", ""), {});

        cvr::InteractionConfig icfg;
        icfg.redirect_pointer_in_vr = st.config.get_bool("interaction", "redirect_pointer_in_vr", true);
        icfg.redirect_pointer_in_sim = st.config.get_bool("interaction", "redirect_pointer_in_sim", false);
        icfg.show_hand_ray = st.config.get_bool("interaction", "show_hand_ray", true);
        icfg.reach_m = st.config.get_double("interaction", "reach_m", 2.0);
        icfg.remap_actions = st.config.get_bool("vr_input", "remap_actions", true);
        icfg.log_vr_buttons = st.config.get_bool("vr_input", "log_buttons", true);
        icfg.left_handed = st.config.get_bool("vr_input", "left_handed", false);
        icfg.diegetic_slots = st.config.get_bool("vr_input", "diegetic_slots", true);
        icfg.shift_chords = st.config.get_bool("vr_input", "shift_chords", true);
        icfg.physical_gestures = st.config.get_bool("vr_input", "physical_gestures", true);
        icfg.physical_ads = st.config.get_bool("vr_input", "physical_ads", true);
        icfg.hand_aim_placement = st.config.get_bool("vr_input", "hand_aim_placement", true);

        registry.add(std::make_unique<HostModule>(*st.host));
        auto probe_ptr = std::make_unique<cvr::ProbeModule>(*st.host);
        st.probe = probe_ptr.get();
        st.add_feature(registry, std::move(probe_ptr), "probe_enabled");

        auto sdk_ptr = std::make_unique<cvr::SdkDumpModule>(*st.host);
        st.sdk_dump = sdk_ptr.get();
        st.add_feature(registry, std::move(sdk_ptr), "sdk_dump_enabled");

        auto arms_ptr = std::make_unique<cvr::ArmsModule>(*st.host, arms);
        st.arms = arms_ptr.get();
        st.add_feature(registry, std::move(arms_ptr), "arms_enabled");

        auto interact_ptr = std::make_unique<cvr::InteractionModule>(*st.host, icfg, st.arms, &st.action_bridge);
        st.interact = interact_ptr.get();
        st.add_feature(registry, std::move(interact_ptr), "interaction_enabled");

        cvr::rig::LumenVrConfig lcfg = cvr::rig::lumen_preset_config(
            cvr::rig::parse_lumen_preset(st.config.get_string("vr_lumen", "preset", "balanced")));
        lcfg.enabled = st.config.get_bool("vr_lumen", "enabled", lcfg.enabled);
        lcfg.stereo_optimizations = st.config.get_bool("vr_lumen", "stereo_optimizations", lcfg.stereo_optimizations);
        lcfg.screen_probe_downsample = st.config.get_int("vr_lumen", "screen_probe_downsample", lcfg.screen_probe_downsample);
        lcfg.radiance_cache_grid_res = st.config.get_int("vr_lumen", "radiance_cache_grid_res", lcfg.radiance_cache_grid_res);
        lcfg.radiance_cache_probe_res = st.config.get_int("vr_lumen", "radiance_cache_probe_res", lcfg.radiance_cache_probe_res);
        lcfg.reuse_gi_for_reflections = st.config.get_bool("vr_lumen", "reuse_gi_for_reflections", lcfg.reuse_gi_for_reflections);
        lcfg.refl_max_roughness_clamp = st.config.get_double("vr_lumen", "refl_max_roughness_clamp", lcfg.refl_max_roughness_clamp);
        lcfg.refl_downsample = st.config.get_int("vr_lumen", "refl_downsample", lcfg.refl_downsample);
        auto lumen_ptr = std::make_unique<cvr::LumenVrModule>(*st.host, lcfg);
        st.lumen_vr = lumen_ptr.get();
        st.add_feature(registry, std::move(lumen_ptr), "lumen_vr_enabled");

        st.add_feature(registry, std::make_unique<cvr::DiagModule>(*st.host, *st.arms, *st.interact), "diag_enabled");

        const int port = st.config.get_int("telemetry", "port", 17835);
        auto tel_ptr = std::make_unique<cvr::TelemetryModule>(
            *st.host, *st.arms, *st.interact, *st.lumen_vr, *st.probe, *st.sdk_dump,
            st.action_bridge, st.config, CVR_VERSION, static_cast<uint16_t>(port));
        st.telemetry = tel_ptr.get();
        st.add_feature(registry, std::move(tel_ptr), "telemetry_enabled");

        registry.init_all();

        std::string names;
        for (const std::string& n : registry.module_names()) {
            if (!names.empty()) names += ", ";
            names += n;
        }
        cvr::log::info("registry ready: %zu module(s) [%s] (flatscreen dormant when sim=false & no HMD)",
                       registry.size(), names.c_str());
        cvr::log::to_file("core startup");
        return true;
    } catch (const std::exception& e) {
        cvr::log::error("core_startup failed: %s", e.what());
        cvr::log::to_file("core startup failed");
        return false;
    } catch (...) {
        cvr::log::error("core_startup failed with unknown exception");
        return false;
    }
}

void core_shutdown() {
    try {
        cvr::log::info("=== %s Core shutting down (hot reload / unload) ===", kPluginName);
        if (g_state && g_state->telemetry) {
            g_state->telemetry->stop();
        }
        cvr::Registry::instance().reset_all();
        cvr::Registry::instance().clear();
        cvr::log::to_file("core shutdown");
        g_state.reset();
    } catch (...) {
    }
}

void core_pre_tick(void*, float delta) {
    cvr::Registry::instance().safe_tick(delta);
}

void core_post_tick(void*, float) {
    if (!g_state) return;
    if (!g_state->post_tick_seen) {
        g_state->post_tick_seen = true;
        cvr::log::debug("on_post_engine_tick: engine callbacks are live");
    }
    if (g_state->arms && g_state->arms->enabled()) g_state->arms->post_tick();
    if (g_state->interact && g_state->interact->enabled()) g_state->interact->post_tick();
}

void core_stereo_view(void*, int view_index, float world_to_meters, void* pos, void* rot, bool is_double) {
    if (!g_state || !g_state->host || pos == nullptr || rot == nullptr) return;
    if (view_index != 0 && view_index != 1) return;
    cvr::seh::call([&] {
        cvr::Vec3 p{};
        cvr::Rot r{};
        if (is_double) {
            const auto* pd = static_cast<const UEVR_Vector3d*>(pos);
            const auto* rd = static_cast<const UEVR_Rotatord*>(rot);
            p = cvr::Vec3{pd->x, pd->y, pd->z};
            r = cvr::Rot{rd->pitch, rd->yaw, rd->roll};
        } else {
            const auto* pf = static_cast<const UEVR_Vector3f*>(pos);
            const auto* rf = static_cast<const UEVR_Rotatorf*>(rot);
            p = cvr::Vec3{pf->x, pf->y, pf->z};
            r = cvr::Rot{rf->pitch, rf->yaw, rf->roll};
        }
        g_state->host->record_stereo_view(view_index, world_to_meters, p, r);
    });
}

void core_xinput(uint32_t* retval, uint32_t user_index, void* state) {
    if (!g_state) return;
    cvr::seh::call([&] {
        g_state->action_bridge.apply_xinput(retval, user_index, static_cast<XINPUT_STATE*>(state));
    });
}

void core_device_reset() {
    cvr::log::info("on_device_reset: resetting modules");
    cvr::Registry::instance().reset_all();
    cvr::log::to_file("device reset");
}

bool core_consume_reload() {
    if (!g_state || !g_state->telemetry) return false;
    return g_state->telemetry->consume_reload_request();
}

const CvrCoreApi kCoreApi{
    CVR_CORE_ABI_VERSION,
    &core_startup,
    &core_shutdown,
    &core_pre_tick,
    &core_post_tick,
    &core_stereo_view,
    &core_xinput,
    &core_device_reset,
    &core_consume_reload,
};

} // namespace

extern "C" __declspec(dllexport) const CvrCoreApi* cvr_core_get_api() {
    return &kCoreApi;
}

BOOL APIENTRY DllMain(HMODULE, DWORD, LPVOID) {
    return TRUE;
}
