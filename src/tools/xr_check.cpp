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
#include <fstream>
#include <string>
#include <vector>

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

std::wstring widen_utf8(const std::string& s) {
    if (s.empty()) return {};
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

bool file_exists(const std::wstring& path) {
    const DWORD attr = ::GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring get_env_wstring(const wchar_t* name) {
    const DWORD needed = ::GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0) return {};
    std::wstring buf(static_cast<std::size_t>(needed), L'\0');
    const DWORD written = ::GetEnvironmentVariableW(name, buf.data(), needed);
    if (written == 0 || written >= needed) return {};
    buf.resize(written);
    return buf;
}

std::wstring strip_trailing_sep(std::wstring p) {
    while (!p.empty() && (p.back() == L'\\' || p.back() == L'/')) {
        p.pop_back();
    }
    return p;
}

std::wstring parent_dir(const std::wstring& p) {
    const std::wstring clean = strip_trailing_sep(p);
    const std::size_t pos = clean.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return {};
    return clean.substr(0, pos);
}

std::wstring get_exe_dir() {
    std::vector<wchar_t> buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) return {};
        if (len < buf.size() - 1) {
            return parent_dir(std::wstring(buf.data(), len));
        }
        buf.resize(buf.size() * 2);
        if (buf.size() > 32768) return {};
    }
}

std::string trim_ascii(std::string s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.erase(s.begin());
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.pop_back();
    }
    return s;
}

std::wstring read_saved_uevr_dir() {
    const std::wstring appdata = get_env_wstring(L"APPDATA");
    if (appdata.empty()) return {};
    const std::wstring paths_file = appdata + L"\\UnrealVRMod\\VoyageSteam-Win64-Shipping\\plugins\\CaretakerVR-paths.txt";
    if (!file_exists(paths_file)) return {};

    std::ifstream in(paths_file.c_str());
    if (!in) return {};
    std::string line;
    const std::string prefix = "uevr_dir=";
    while (std::getline(in, line)) {
        if (line.size() > prefix.size() && line.compare(0, prefix.size(), prefix) == 0) {
            return strip_trailing_sep(widen_utf8(trim_ascii(line.substr(prefix.size()))));
        }
    }
    return {};
}

HMODULE load_openxr_loader(const std::string& explicit_loader) {
    if (!explicit_loader.empty()) {
        const std::wstring wloader = widen_utf8(explicit_loader);
        if (HMODULE m = ::LoadLibraryW(wloader.c_str())) {
            return m;
        }
    }

    std::vector<std::wstring> dirs;
    dirs.push_back(get_env_wstring(L"UEVR_DIR"));
    dirs.push_back(read_saved_uevr_dir());

    const std::wstring exe_dir = get_exe_dir();
    if (!exe_dir.empty()) {
        dirs.push_back(exe_dir + L"\\UEVR");
        const std::wstring p1 = parent_dir(exe_dir);
        const std::wstring p2 = p1.empty() ? std::wstring() : parent_dir(p1);
        const std::wstring p3 = p2.empty() ? std::wstring() : parent_dir(p2);
        if (!p2.empty()) dirs.push_back(p2 + L"\\UEVR");
        if (!p3.empty()) dirs.push_back(p3 + L"\\UEVR");
    }

    dirs.push_back(L"C:\\UEVR");
    dirs.push_back(L"C:\\UEVR-fork");

    const std::wstring local_appdata = get_env_wstring(L"LOCALAPPDATA");
    if (!local_appdata.empty()) dirs.push_back(local_appdata + L"\\UEVR");

    const std::wstring user_profile = get_env_wstring(L"USERPROFILE");
    if (!user_profile.empty()) dirs.push_back(user_profile + L"\\UEVR");

    for (const auto& raw : dirs) {
        const std::wstring clean = strip_trailing_sep(raw);
        if (clean.empty()) continue;
        const std::wstring candidate = clean + L"\\openxr_loader.dll";
        if (file_exists(candidate)) {
            if (HMODULE m = ::LoadLibraryW(candidate.c_str())) {
                return m;
            }
        }
    }

    return ::LoadLibraryW(L"openxr_loader.dll");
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

    HMODULE mod = load_openxr_loader(loader_path);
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
