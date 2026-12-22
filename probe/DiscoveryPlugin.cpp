// CaretakerVR — live discovery probe.
//
// Purpose: run inside the real game, with NO headset required, and dump what the
// engine actually contains. This replaces guessing at class and function names.
//
// It loads early (UEVR's plugin loader runs before VR rendering), waits for the
// pawn, then writes a report next to the DLL.
//
// Defensive by construction: every API call is null-checked, the whole body is in
// try/catch, and the probe runs once.

#include <windows.h>
#include <cstdio>
#include <string>
#include <vector>
#include <mutex>

#include "uevr/Plugin.hpp"

using namespace uevr;

namespace {

std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = ::WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring module_dir() {
    wchar_t buf[MAX_PATH]{};
    HMODULE self = nullptr;
    ::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                         (LPCWSTR)&module_dir, &self);
    ::GetModuleFileNameW(self, buf, MAX_PATH);
    std::wstring p(buf);
    const auto slash = p.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : p.substr(0, slash);
}

void append(std::string& out, const std::string& line) { out += line; out += "\r\n"; }

// Named candidate classes we want to enumerate objects of.
struct ClassProbe {
    const wchar_t* cls;
    const char*    label;
};

} // namespace

class DiscoveryPlugin : public uevr::Plugin {
public:
    void on_initialize() override {
        try {
            if (API::get() == nullptr) return;
            API::get()->log_info("[CaretakerVR] probe loaded");
            m_armed = true;
        } catch (...) {}
    }

    void on_pre_engine_tick(API::UGameEngine* engine, float) override {
        if (!m_armed || m_done) return;
        try {
            if (++m_ticks < 240) return;   // let the world finish loading
            run();
        } catch (...) {
            write_report("probe threw before completing");
            m_done = true;
        }
    }

private:
    void run() {
        using API = uevr::API;
        auto& api_holder = API::get();
        API* api = api_holder.get();
        if (api == nullptr) return;

        std::string r;
        append(r, "CaretakerVR discovery probe");
        append(r, "===========================");
        append(r, "");

        // ---- engine / world / pc / pawn -------------------------------------
        API::UEngine* engine = api->get_engine();
        append(r, std::string("engine          : ") + (engine ? narrow(engine->get_full_name()) : "NULL"));

        API::UObject* pc = api->get_player_controller(0);
        append(r, std::string("playerController: ") + (pc ? narrow(pc->get_full_name()) : "NULL"));

        API::UObject* pawn = nullptr;
        if (pc != nullptr) {
            pawn = pc->get_property<API::UObject*>(L"Pawn");
        }
        append(r, std::string("pawn            : ") + (pawn ? narrow(pawn->get_full_name()) : "NULL"));
        if (pawn == nullptr) {
            // Menu world: no pawn yet. Keep waiting rather than giving up - the
            // probe should survive until a save is loaded.
            if (++m_attempts < 600) { m_ticks = 0; return; }
            write_report(r + "\r\nno pawn after 600 attempts; load a save with the game running");
            m_done = true;
            return;
        }
        m_attempts = 0;

        // The menu has its own pawn (BP_VoyageMenuPawn_C) which has no skeletal
        // mesh, so discovering against it is useless. Wait for a gameplay pawn and
        // re-run whenever the pawn changes.
        {
            const std::string full = narrow(pawn->get_full_name());
            if (full.find("MenuPawn") != std::string::npos) { m_ticks = 0; return; }
            if (full == m_last_pawn) { m_done = true; return; }
            m_last_pawn = full;
        }

        // ---- pawn class + its functions -------------------------------------
        API::UClass* pawn_class = nullptr;
        try { pawn_class = pawn->get_class(); } catch (...) {}
        if (pawn_class != nullptr) {
            append(r, std::string("pawn class      : ") + narrow(pawn_class->get_full_name()));
        }

        append(r, "");
        append(r, "--- components (objects whose name contains the pawn name) ---");
        const ClassProbe probes[] = {
            {L"Class /Script/Engine.SkeletalMeshComponent",  "SkeletalMeshComponent"},
            {L"Class /Script/Engine.StaticMeshComponent",    "StaticMeshComponent"},
            {L"Class /Script/Engine.CameraComponent",        "CameraComponent"},
            {L"Class /Script/Engine.SceneComponent",         "SceneComponent"},
            {L"Class /Script/Engine.ChildActorComponent",    "ChildActorComponent"},
        };

        const std::string pawn_short = [&] {
            auto full = narrow(pawn->get_full_name());
            auto cut = full.find_last_of(".:/ ");
            return cut == std::string::npos ? full : full.substr(cut + 1);
        }();

        append(r, std::string("(pawn short name: ") + pawn_short + ")");

        for (const auto& p : probes) {
            API::UClass* cls = api->find_uobject<API::UClass>(p.cls);
            if (cls == nullptr) {
                append(r, std::string("  [missing class] ") + p.label);
                continue;
            }
            std::vector<API::UObject*> objs;
            try { objs = cls->get_objects_matching(); } catch (...) { append(r, "  [enum failed] "); continue; }

            int shown = 0;
            for (auto* o : objs) {
                if (o == nullptr) continue;
                std::string full;
                try { full = narrow(o->get_full_name()); } catch (...) { continue; }
                if (full.find(pawn_short) == std::string::npos) continue;
                append(r, "  " + full);
                if (++shown >= 40) { append(r, "  ... (truncated)"); break; }
            }
            if (shown == 0) append(r, std::string("  (none matching pawn)  [") + p.label + "]");
        }

        // ---- candidate verbs on the pawn class ------------------------------
        append(r, "");
        append(r, "--- candidate interaction functions on the pawn ---");
        const wchar_t* verbs[] = {
            L"Interact", L"InteractWith", L"Grab", L"Release", L"Pickup", L"Drop",
            L"Use", L"Connect", L"Disconnect", L"Attach", L"Detach", L"Hose",
            L"Socket", L"Equip", L"Unequip"
        };
        if (pawn_class != nullptr) {
            for (auto* v : verbs) {
                API::UFunction* fn = nullptr;
                try { fn = pawn_class->find_function(v); } catch (...) {}
                if (fn != nullptr) {
                    append(r, "  FOUND  " + narrow(std::wstring(v)) + "   -> " + narrow(fn->get_full_name()));
                }
            }
            append(r, "  (functions not listed were not found by exact name)");
        }

        // ---- verdict --------------------------------------------------------
        append(r, "");
        append(r, "--- end of report ---");

        write_report(r);
        m_done = true;

        // also echo the headline to the UEVR log so it shows up in log.txt
        try {
            API::get()->log_info("[CaretakerVR] discovery report written next to the plugin DLL");
            API::get()->log_info("[CaretakerVR] pawn=%s", narrow(pawn->get_full_name()).c_str());
        } catch (...) {}
    }

    void write_report(const std::string& body) {
        try {
            std::wstring path = module_dir() + L"\\CaretakerVR-discovery.txt";
            HANDLE h = ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                                     CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE) return;
            DWORD wrote = 0;
            ::WriteFile(h, body.data(), (DWORD)body.size(), &wrote, nullptr);
            ::CloseHandle(h);
        } catch (...) {}
    }

    bool m_armed{false};
    bool m_done{false};
    bool m_reported{false};
    int  m_ticks{0};
    int  m_attempts{0};
    std::string m_last_pawn;
};

std::unique_ptr<DiscoveryPlugin> g_plugin{new DiscoveryPlugin()};
