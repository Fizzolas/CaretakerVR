// CaretakerVR -- plain C ABI between proxy loader (CaretakerVR.dll) and
// hot-reloadable core (CaretakerVR_Core.dll).
#pragma once

#include <cstdint>

inline constexpr uint32_t CVR_CORE_ABI_VERSION = 1;

struct CvrCoreApi {
    uint32_t abi_version;
    bool (*startup)(const void* uevr_init_param);
    void (*shutdown)();
    void (*on_pre_engine_tick)(void* engine, float delta);
    void (*on_post_engine_tick)(void* engine, float delta);
    void (*on_post_calculate_stereo_view_offset)(void* device, int view_index, float w2m,
                                                 void* pos, void* rot, bool is_double);
    void (*on_xinput_get_state)(uint32_t* retval, uint32_t user_index, void* state);
    void (*on_device_reset)();
    bool (*consume_reload_request)();
};

using CvrCoreGetApiFn = const CvrCoreApi* (*)();
