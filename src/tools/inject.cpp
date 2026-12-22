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
#include <string>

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
    std::string uevr_dir = "C:\\UEVR-fork";
    bool as_json = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--json") {
            as_json = true;
        } else if (arg == "--process" && i + 1 < argc) {
            proc_name = argv[++i];
        } else if (arg == "--uevr-dir" && i + 1 < argc) {
            uevr_dir = argv[++i];
        }
    }

    // Strip trailing backslash on uevr_dir if provided.
    while (!uevr_dir.empty() && (uevr_dir.back() == '\\' || uevr_dir.back() == '/')) {
        uevr_dir.pop_back();
    }

    const std::wstring wproc = widen_utf8(proc_name);
    const std::wstring wdir = widen_utf8(uevr_dir);
    const std::wstring oxr_dll = wdir + L"\\openxr_loader.dll";
    const std::wstring backend_dll = wdir + L"\\UEVRBackend.dll";

    const DWORD pid = find_process_id(wproc);
    if (pid == 0) {
        emit(as_json, false, "NOT_RUNNING", 0);
        return 2;
    }

    if (process_has_module(pid, L"UEVRBackend.dll")) {
        emit(as_json, true, "ALREADY_INJECTED", pid);
        return 0;
    }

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
