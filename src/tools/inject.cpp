// CaretakerVR -- native silent headless DLL injector (zero UEVRInjector GUI).
//
// Injects openxr_loader.dll (if absent) and UEVRBackend.dll directly into
// the target game process using standard Win32 LoadLibraryW remote threads,
// then re-snapshots target modules to verify UEVRBackend.dll is loaded.
//
// Exit codes:
//   0 = INJECTED or ALREADY_INJECTED
//   1 = Injection error / missing DLL / verification failed
//   2 = Target process not running
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace {

std::wstring widen_utf8(const std::string& s) {
    if (s.empty()) return {};
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

bool eq_icase(const wchar_t* a, const wchar_t* b) {
    return ::_wcsicmp(a, b) == 0;
}

DWORD find_process_id(const std::wstring& exe_name) {
    HANDLE snap = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (::Process32FirstW(snap, &pe)) {
        do {
            if (eq_icase(pe.szExeFile, exe_name.c_str())) {
                pid = pe.th32ProcessID;
                break;
            }
        } while (::Process32NextW(snap, &pe));
    }
    ::CloseHandle(snap);
    return pid;
}

bool process_has_module(DWORD pid, const std::wstring& mod_name) {
    HANDLE snap = ::CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return false;

    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    bool found = false;
    if (::Module32FirstW(snap, &me)) {
        do {
            if (eq_icase(me.szModule, mod_name.c_str())) {
                found = true;
                break;
            }
        } while (::Module32NextW(snap, &me));
    }
    ::CloseHandle(snap);
    return found;
}

bool file_exists(const std::wstring& path) {
    const DWORD attr = ::GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool dir_has_file(const std::wstring& dir, const wchar_t* file) {
    if (dir.empty()) return false;
    std::wstring full = dir;
    while (!full.empty() && (full.back() == L'\\' || full.back() == L'/')) {
        full.pop_back();
    }
    if (full.empty()) return false;
    return file_exists(full + L"\\" + file);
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

std::wstring resolve_default_uevr_dir() {
    std::vector<std::wstring> candidates;
    candidates.push_back(get_env_wstring(L"UEVR_DIR"));
    candidates.push_back(read_saved_uevr_dir());

    const std::wstring exe_dir = get_exe_dir();
    if (!exe_dir.empty()) {
        candidates.push_back(exe_dir + L"\\UEVR");
        const std::wstring p1 = parent_dir(exe_dir);
        const std::wstring p2 = p1.empty() ? std::wstring() : parent_dir(p1);
        const std::wstring p3 = p2.empty() ? std::wstring() : parent_dir(p2);
        if (!p2.empty()) candidates.push_back(p2 + L"\\UEVR");
        if (!p3.empty()) candidates.push_back(p3 + L"\\UEVR");
    }

    candidates.push_back(L"C:\\UEVR");
    candidates.push_back(L"C:\\UEVR-fork");

    const std::wstring local_appdata = get_env_wstring(L"LOCALAPPDATA");
    if (!local_appdata.empty()) candidates.push_back(local_appdata + L"\\UEVR");

    const std::wstring user_profile = get_env_wstring(L"USERPROFILE");
    if (!user_profile.empty()) candidates.push_back(user_profile + L"\\UEVR");

    for (const auto& raw : candidates) {
        const std::wstring clean = strip_trailing_sep(raw);
        if (dir_has_file(clean, L"UEVRBackend.dll")) {
            return clean;
        }
    }
    return {};
}

bool inject_dll(HANDLE proc, const std::wstring& dll_path, DWORD& out_err) {
    out_err = 0;
    if (!file_exists(dll_path)) {
        out_err = ERROR_FILE_NOT_FOUND;
        return false;
    }

    const std::size_t bytes = (dll_path.size() + 1) * sizeof(wchar_t);
    void* remote_mem = ::VirtualAllocEx(proc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote_mem) {
        out_err = ::GetLastError();
        return false;
    }

    SIZE_T written = 0;
    if (!::WriteProcessMemory(proc, remote_mem, dll_path.c_str(), bytes, &written) || written != bytes) {
        out_err = ::GetLastError();
        ::VirtualFreeEx(proc, remote_mem, 0, MEM_RELEASE);
        return false;
    }

    HMODULE k32 = ::GetModuleHandleW(L"kernel32.dll");
    auto load_lib = k32 ? reinterpret_cast<LPTHREAD_START_ROUTINE>(::GetProcAddress(k32, "LoadLibraryW")) : nullptr;
    if (!load_lib) {
        out_err = ::GetLastError();
        ::VirtualFreeEx(proc, remote_mem, 0, MEM_RELEASE);
        return false;
    }

    HANDLE thread = ::CreateRemoteThread(proc, nullptr, 0, load_lib, remote_mem, 0, nullptr);
    if (!thread) {
        out_err = ::GetLastError();
        ::VirtualFreeEx(proc, remote_mem, 0, MEM_RELEASE);
        return false;
    }

    const DWORD wait_res = ::WaitForSingleObject(thread, 15000);
    if (wait_res != WAIT_OBJECT_0) {
        out_err = (wait_res == WAIT_TIMEOUT) ? WAIT_TIMEOUT : ::GetLastError();
        ::CloseHandle(thread);
        ::VirtualFreeEx(proc, remote_mem, 0, MEM_RELEASE);
        return false;
    }

    ::CloseHandle(thread);
    ::VirtualFreeEx(proc, remote_mem, 0, MEM_RELEASE);
    return true;
}

void emit(bool as_json, bool ok, const char* status, DWORD pid, DWORD err_code = 0) {
    if (as_json) {
        std::printf("{\"ok\":%s,\"status\":\"%s\",\"pid\":%lu,\"error\":%lu}\n",
                    ok ? "true" : "false", status,
                    static_cast<unsigned long>(pid),
                    static_cast<unsigned long>(err_code));
    } else {
        if (err_code != 0) {
            std::printf("%s pid=%lu error=%lu\n", status,
                        static_cast<unsigned long>(pid),
                        static_cast<unsigned long>(err_code));
        } else if (pid != 0) {
            std::printf("%s pid=%lu\n", status, static_cast<unsigned long>(pid));
        } else {
            std::printf("%s\n", status);
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    std::string proc_name = "VoyageSteam-Win64-Shipping.exe";
    std::string uevr_dir_arg;
    bool as_json = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--json") {
            as_json = true;
        } else if (arg == "--process" && i + 1 < argc) {
            proc_name = argv[++i];
        } else if (arg == "--uevr-dir" && i + 1 < argc) {
            uevr_dir_arg = argv[++i];
        }
    }

    const std::wstring wproc = widen_utf8(proc_name);
    const std::wstring wdir = !uevr_dir_arg.empty()
        ? strip_trailing_sep(widen_utf8(uevr_dir_arg))
        : resolve_default_uevr_dir();

    const DWORD pid = find_process_id(wproc);
    if (pid == 0) {
        emit(as_json, false, "NOT_RUNNING", 0);
        return 2;
    }

    if (process_has_module(pid, L"UEVRBackend.dll")) {
        emit(as_json, true, "ALREADY_INJECTED", pid);
        return 0;
    }

    if (wdir.empty()) {
        emit(as_json, false, "MISSING_UEVR_DIR", pid, ERROR_FILE_NOT_FOUND);
        return 1;
    }

    const std::wstring oxr_dll = wdir + L"\\openxr_loader.dll";
    const std::wstring backend_dll = wdir + L"\\UEVRBackend.dll";

    if (!file_exists(backend_dll)) {
        emit(as_json, false, "MISSING_BACKEND_DLL", pid, ERROR_FILE_NOT_FOUND);
        return 1;
    }

    HANDLE proc = ::OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
        FALSE, pid);
    if (!proc) {
        emit(as_json, false, "OPEN_PROCESS_FAILED", pid, ::GetLastError());
        return 1;
    }

    DWORD err = 0;
    if (file_exists(oxr_dll) && !process_has_module(pid, L"openxr_loader.dll")) {
        if (!inject_dll(proc, oxr_dll, err)) {
            ::CloseHandle(proc);
            emit(as_json, false, "INJECT_OPENXR_FAILED", pid, err);
            return 1;
        }
    }

    if (!inject_dll(proc, backend_dll, err)) {
        ::CloseHandle(proc);
        emit(as_json, false, "INJECT_BACKEND_FAILED", pid, err);
        return 1;
    }

    ::CloseHandle(proc);

    // Confirm via module snapshot instead of relying on 32-bit remote thread exit code.
    bool verified = false;
    for (int i = 0; i < 10; ++i) {
        if (process_has_module(pid, L"UEVRBackend.dll")) {
            verified = true;
            break;
        }
        ::Sleep(100);
    }

    if (!verified) {
        emit(as_json, false, "VERIFY_MODULE_FAILED", pid, ERROR_MOD_NOT_FOUND);
        return 1;
    }

    emit(as_json, true, "INJECTED", pid);
    return 0;
}
