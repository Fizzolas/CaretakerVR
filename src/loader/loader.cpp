// CaretakerVR -- permanent UEVR proxy loader with shadow-copy hot reload.
//
// UEVR loads plugins\CaretakerVR.dll once. This thin loader copies
// plugins\CaretakerVR\CaretakerVR_Core.dll to a numbered shadow DLL and loads
// it so developers can rebuild & hot-reload CaretakerVR_Core.dll in <1 second
// while the game stays running.
#include "uevr/Plugin.hpp"

#include "core/seh.hpp"
#include "loader/core_abi.hpp"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <shared_mutex>
#include <string>

namespace {

HMODULE g_self_module = nullptr;

std::wstring self_dir() {
    wchar_t path[MAX_PATH * 2]{};
    DWORD n = ::GetModuleFileNameW(g_self_module, path, static_cast<DWORD>(std::size(path)));
    if (n == 0 || n >= std::size(path)) return {};
    return std::filesystem::path(path).parent_path().wstring();
}

bool file_write_time(const std::filesystem::path& p, FILETIME& out) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!::GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &data)) return false;
    out = data.ftLastWriteTime;
    return true;
}

bool same_time(const FILETIME& a, const FILETIME& b) {
    return a.dwLowDateTime == b.dwLowDateTime && a.dwHighDateTime == b.dwHighDateTime;
}

void cleanup_old_shadows(const std::filesystem::path& core_dir) {
    std::error_code ec;
    if (!std::filesystem::exists(core_dir, ec)) return;
    for (const auto& entry : std::filesystem::directory_iterator(core_dir, ec)) {
        if (!entry.is_regular_file()) continue;
        const std::wstring name = entry.path().filename().wstring();
        if (name.rfind(L"CaretakerVR_Core.active.", 0) == 0 && entry.path().extension() == L".dll") {
            std::filesystem::remove(entry.path(), ec);
        }
    }
}

class CaretakerLoader final : public uevr::Plugin {
public:
    void on_dllmain() override {
        // Record our own HMODULE so we can locate plugins\CaretakerVR\.
        HMODULE h = nullptr;
        ::GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&self_dir), &h);
        g_self_module = h;
    }

    void on_initialize() override {
        const auto dir = std::filesystem::path(self_dir());
        core_dir_ = dir / L"CaretakerVR";
        core_src_ = core_dir_ / L"CaretakerVR_Core.dll";
        saved_param_ = uevr::API::get()->param();
        cleanup_old_shadows(core_dir_);

        std::unique_lock<std::shared_mutex> lock(rw_);
        load_locked();
    }

    void on_pre_engine_tick(uevr::API::UGameEngine* engine, float delta) override {
        bool want_reload = false;
        {
            std::shared_lock<std::shared_mutex> lock(rw_);
            if (api_ != nullptr && api_->on_pre_engine_tick != nullptr) {
                cvr::seh::call([&] { api_->on_pre_engine_tick(engine, delta); });
            }
            if ((++poll_ticks_ % 30) == 0) {
                if (api_ != nullptr && api_->consume_reload_request != nullptr) {
                    cvr::seh::call([&] { want_reload = api_->consume_reload_request(); });
                }
                if (!want_reload) {
                    FILETIME ft{};
                    if (file_write_time(core_src_, ft) && !same_time(ft, last_ft_)) {
                        if (!pending_change_) {
                            pending_change_ = true;
                            pending_ft_ = ft;
                            pending_tick_ = poll_ticks_;
                        } else if (same_time(ft, pending_ft_) && (poll_ticks_ - pending_tick_) >= 15) {
                            want_reload = true;
                        } else if (!same_time(ft, pending_ft_)) {
                            pending_ft_ = ft;
                            pending_tick_ = poll_ticks_;
                        }
                    } else {
                        pending_change_ = false;
                    }
                }
            }
        }
        if (want_reload) {
            std::unique_lock<std::shared_mutex> lock(rw_);
            unload_locked();
            load_locked();
        }
    }

    void on_post_engine_tick(uevr::API::UGameEngine* engine, float delta) override {
        std::shared_lock<std::shared_mutex> lock(rw_);
        if (api_ != nullptr && api_->on_post_engine_tick != nullptr) {
            cvr::seh::call([&] { api_->on_post_engine_tick(engine, delta); });
        }
    }

    void on_post_calculate_stereo_view_offset(UEVR_StereoRenderingDeviceHandle device, int view_index,
                                              float world_to_meters, UEVR_Vector3f* position,
                                              UEVR_Rotatorf* rotation, bool is_double) override {
        std::shared_lock<std::shared_mutex> lock(rw_);
        if (api_ != nullptr && api_->on_post_calculate_stereo_view_offset != nullptr) {
            cvr::seh::call([&] {
                api_->on_post_calculate_stereo_view_offset(device, view_index, world_to_meters, position, rotation, is_double);
            });
        }
    }

    void on_xinput_get_state(uint32_t* retval, uint32_t user_index, XINPUT_STATE* state) override {
        std::shared_lock<std::shared_mutex> lock(rw_);
        if (api_ != nullptr && api_->on_xinput_get_state != nullptr) {
            cvr::seh::call([&] { api_->on_xinput_get_state(retval, user_index, state); });
        }
    }

    void on_device_reset() override {
        std::shared_lock<std::shared_mutex> lock(rw_);
        if (api_ != nullptr && api_->on_device_reset != nullptr) {
            cvr::seh::call([&] { api_->on_device_reset(); });
        }
    }

private:
    bool load_locked() {
        pending_change_ = false;
        std::error_code ec;
        if (!std::filesystem::exists(core_src_, ec)) {
            if (saved_param_ && saved_param_->functions && saved_param_->functions->log_error) {
                saved_param_->functions->log_error("[CaretakerLoader] missing CaretakerVR_Core.dll");
            }
            return false;
        }
        const uint32_t seq = ++seq_;
        const std::filesystem::path shadow = core_dir_ / (L"CaretakerVR_Core.active." + std::to_wstring(seq) + L".dll");
        std::filesystem::copy_file(core_src_, shadow, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) {
            return false;
        }
        FILETIME ft{};
        if (file_write_time(core_src_, ft)) last_ft_ = ft;

        HMODULE mod = ::LoadLibraryW(shadow.c_str());
        if (mod == nullptr) {
            return false;
        }
        auto get_api = reinterpret_cast<CvrCoreGetApiFn>(::GetProcAddress(mod, "cvr_core_get_api"));
        if (get_api == nullptr) {
            ::FreeLibrary(mod);
            return false;
        }
        const CvrCoreApi* api = get_api();
        if (api == nullptr || api->abi_version != CVR_CORE_ABI_VERSION || api->startup == nullptr) {
            ::FreeLibrary(mod);
            return false;
        }

        bool ok = false;
        cvr::seh::call([&] { ok = api->startup(saved_param_); });
        if (!ok) {
            if (api->shutdown != nullptr) cvr::seh::call([&] { api->shutdown(); });
            ::FreeLibrary(mod);
            return false;
        }

        core_mod_ = mod;
        api_ = api;
        active_shadow_ = shadow;
        if (saved_param_ && saved_param_->functions && saved_param_->functions->log_info) {
            saved_param_->functions->log_info("[CaretakerLoader] loaded core generation %u", static_cast<unsigned>(seq));
        }
        return true;
    }

    void unload_locked() {
        if (api_ != nullptr && api_->shutdown != nullptr) {
            cvr::seh::call([&] { api_->shutdown(); });
        }
        api_ = nullptr;
        if (core_mod_ != nullptr) {
            ::FreeLibrary(core_mod_);
            core_mod_ = nullptr;
        }
        if (!active_shadow_.empty()) {
            std::error_code ec;
            std::filesystem::remove(active_shadow_, ec);
            active_shadow_.clear();
        }
    }

    std::shared_mutex rw_;
    const UEVR_PluginInitializeParam* saved_param_{nullptr};
    std::filesystem::path core_dir_;
    std::filesystem::path core_src_;
    std::filesystem::path active_shadow_;
    HMODULE core_mod_{nullptr};
    const CvrCoreApi* api_{nullptr};
    FILETIME last_ft_{};
    bool pending_change_{false};
    FILETIME pending_ft_{};
    uint64_t pending_tick_{0};
    uint64_t poll_ticks_{0};
    std::atomic<uint32_t> seq_{0};
};

} // namespace

std::unique_ptr<CaretakerLoader> g_plugin = std::make_unique<CaretakerLoader>();
