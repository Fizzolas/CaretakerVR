// CaretakerVR -- minimal native OpenXR 1.0 HMD preflight checker.
//
// Zero external OpenXR SDK headers required. Dynamically loads openxr_loader.dll,
// calls xrCreateInstance + xrGetSystem(XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY), and
// exits cleanly after xrDestroyInstance.
//
// Exit codes:
//   0 = HMD ready (XR_SUCCESS and valid XrSystemId)
//   1 = OpenXR runtime reachable, but no HMD available (e.g. XR_ERROR_FORM_FACTOR_UNAVAILABLE)
//   2 = Loader or OpenXR runtime unavailable / xrCreateInstance failed
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

using XrResult   = int32_t;
using XrInstance = uint64_t;
using XrSystemId = uint64_t;
using XrVersion  = uint64_t;
using XrFlags64  = uint64_t;

constexpr XrResult XR_SUCCESS = 0;
constexpr int32_t  XR_TYPE_INSTANCE_CREATE_INFO = 3;
constexpr int32_t  XR_TYPE_SYSTEM_GET_INFO      = 4;
constexpr int32_t  XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY = 1;
constexpr XrVersion XR_CURRENT_API_VERSION_1_0 = (1ULL << 48);

struct XrApplicationInfo {
    char      applicationName[128];
    uint32_t  applicationVersion;
    char      engineName[128];
    uint32_t  engineVersion;
    XrVersion apiVersion;
};

struct XrInstanceCreateInfo {
    int32_t           type;
    const void*       next;
    XrFlags64         createFlags;
    XrApplicationInfo applicationInfo;
    uint32_t          enabledApiLayerCount;
    const char* const* enabledApiLayerNames;
    uint32_t          enabledExtensionCount;
    const char* const* enabledExtensionNames;
};

struct XrSystemGetInfo {
    int32_t     type;
    const void* next;
    int32_t     formFactor;
};

using PFN_xrCreateInstance  = XrResult(WINAPI*)(const XrInstanceCreateInfo*, XrInstance*);
using PFN_xrGetSystem       = XrResult(WINAPI*)(XrInstance, const XrSystemGetInfo*, XrSystemId*);
using PFN_xrDestroyInstance = XrResult(WINAPI*)(XrInstance);

const char* xr_result_name(XrResult r) {
    switch (r) {
        case 0:   return "XR_SUCCESS";
        case -1:  return "XR_ERROR_VALIDATION_FAILURE";
        case -2:  return "XR_ERROR_RUNTIME_FAILURE";
        case -3:  return "XR_ERROR_OUT_OF_MEMORY";
        case -4:  return "XR_ERROR_API_VERSION_UNSUPPORTED";
        case -12: return "XR_ERROR_INITIALIZATION_FAILED";
        case -13: return "XR_ERROR_INSTANCE_LOST";
        case -35: return "XR_ERROR_FORM_FACTOR_UNAVAILABLE";
        case -36: return "XR_ERROR_FORM_FACTOR_UNSUPPORTED";
        case -51: return "XR_ERROR_RUNTIME_UNAVAILABLE";
        default:  return "XR_ERROR_OTHER";
    }
}

void print_json(bool hmd_ready, bool runtime_ready, int32_t code, const char* status, uint64_t sys_id) {
    if (hmd_ready) {
        std::printf("{\"hmd_ready\":true,\"runtime_ready\":true,\"code\":0,\"status\":\"XR_SUCCESS\",\"system_id\":%llu}\n",
                    static_cast<unsigned long long>(sys_id));
    } else {
        std::printf("{\"hmd_ready\":false,\"runtime_ready\":%s,\"code\":%d,\"status\":\"%s\"}\n",
                    runtime_ready ? "true" : "false", static_cast<int>(code), status);
    }
}

} // namespace

int main(int argc, char** argv) {
    std::string loader_path;
    bool as_json = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--json") {
            as_json = true;
        } else if (arg == "--loader" && i + 1 < argc) {
            loader_path = argv[++i];
        }
    }

    HMODULE mod = nullptr;
    if (!loader_path.empty()) {
        mod = ::LoadLibraryA(loader_path.c_str());
    }
    if (!mod) {
        mod = ::LoadLibraryA("C:\\UEVR-fork\\openxr_loader.dll");
    }
    if (!mod) {
        mod = ::LoadLibraryA("openxr_loader.dll");
    }
    if (!mod) {
        if (as_json) print_json(false, false, -51, "LOADER_NOT_FOUND", 0);
        else std::printf("NO_RUNTIME -51 (LOADER_NOT_FOUND)\n");
        return 2;
    }

    auto fn_create  = reinterpret_cast<PFN_xrCreateInstance>(::GetProcAddress(mod, "xrCreateInstance"));
    auto fn_get_sys = reinterpret_cast<PFN_xrGetSystem>(::GetProcAddress(mod, "xrGetSystem"));
    auto fn_destroy = reinterpret_cast<PFN_xrDestroyInstance>(::GetProcAddress(mod, "xrDestroyInstance"));

    if (!fn_create || !fn_get_sys || !fn_destroy) {
        ::FreeLibrary(mod);
        if (as_json) print_json(false, false, -2, "LOADER_MISSING_EXPORTS", 0);
        else std::printf("NO_RUNTIME -2 (LOADER_MISSING_EXPORTS)\n");
        return 2;
    }

    XrInstanceCreateInfo ici{};
    ici.type = XR_TYPE_INSTANCE_CREATE_INFO;
    std::strncpy(ici.applicationInfo.applicationName, "CaretakerVR_XRCheck", sizeof(ici.applicationInfo.applicationName) - 1);
    ici.applicationInfo.applicationVersion = 1;
    std::strncpy(ici.applicationInfo.engineName, "CaretakerVR", sizeof(ici.applicationInfo.engineName) - 1);
    ici.applicationInfo.engineVersion = 1;
    ici.applicationInfo.apiVersion = XR_CURRENT_API_VERSION_1_0;

    XrInstance inst = 0;
    const XrResult create_res = fn_create(&ici, &inst);
    if (create_res != XR_SUCCESS || inst == 0) {
        const char* name = xr_result_name(create_res);
        ::FreeLibrary(mod);
        if (as_json) print_json(false, false, create_res, name, 0);
        else std::printf("NO_RUNTIME %d (%s)\n", static_cast<int>(create_res), name);
        return 2;
    }

    XrSystemGetInfo sgi{};
    sgi.type = XR_TYPE_SYSTEM_GET_INFO;
    sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;

    XrSystemId sys_id = 0;
    const XrResult sys_res = fn_get_sys(inst, &sgi, &sys_id);
    fn_destroy(inst);
    ::FreeLibrary(mod);

    if (sys_res == XR_SUCCESS && sys_id != 0) {
        if (as_json) print_json(true, true, 0, "XR_SUCCESS", sys_id);
        else std::printf("HMD_READY system_id=%llu\n", static_cast<unsigned long long>(sys_id));
        return 0;
    }

    const char* name = xr_result_name(sys_res);
    if (as_json) print_json(false, true, sys_res, name, 0);
    else std::printf("NO_HMD %d (%s)\n", static_cast<int>(sys_res), name);
    return 1;
}
