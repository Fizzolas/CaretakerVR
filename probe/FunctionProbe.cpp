// CaretakerVR — discovery probe v2: enumerate UFunctions.
//
// v1 proved the pipeline and found the components. It also proved that guessing
// function names does not work: exact-name lookup on the pawn found nothing.
//
// v2 stops guessing. It resolves the components v1 discovered, then walks each
// class's field linked list (UStruct::get_children -> UField::get_next) and dumps
// every UFunction with its name. That is the data needed to bind interaction.
//
// Still needs no headset.

#include <windows.h>
#include <string>
#include <vector>
#include <memory>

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
    ::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)&module_dir, &self);
    ::GetModuleFileNameW(self, buf, MAX_PATH);
    std::wstring p(buf);
    const auto slash = p.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : p.substr(0, slash);
}

void line(std::string& out, const std::string& s) { out += s; out += "\r\n"; }

} // namespace

class FunctionProbe : public uevr::Plugin {
public:
    void on_initialize() override {
        try {
            if (API::get() == nullptr) return;
            API::get()->log_info("[CaretakerVR] function probe v2 loaded");
            m_armed = true;
        } catch (...) {}
    }

    void on_pre_engine_tick(API::UGameEngine*, float) override {
        if (!m_armed || m_done) return;
        try {
            if (++m_ticks < 300) return;
            run();
        } catch (...) {
            write("probe v2 threw");
            m_done = true;
        }
    }

private:
    using API = uevr::API;

    // Dump every UFunction on a class and its superclasses.
    void dump_functions(std::string& out, API::UStruct* st, const char* label, int max_depth = 4) {
        if (st == nullptr) { line(out, std::string("  [") + label + "] class NULL"); return; }
        line(out, std::string("  [") + label + "] class = " + narrow(st->get_full_name()));

        int depth = 0;
        int total = 0;
        for (API::UStruct* cur = st; cur != nullptr && depth < max_depth; cur = cur->get_super_struct(), ++depth) {
            int n = 0;
            API::UField* f = nullptr;
            try { f = cur->get_children(); } catch (...) { break; }

            for (int guard = 0; f != nullptr && guard < 4000; ++guard) {
                try {
                    API::UClass* fn_class = API::UFunction::static_class();
                    if (fn_class != nullptr && f->is_a(fn_class)) {
                        line(out, std::string("      fn  ") + narrow(f->get_full_name()));
                        ++n; ++total;
                    }
                } catch (...) {}
                try { f = f->get_next(); } catch (...) { break; }
            }
            if (n == 0) line(out, "      (no functions at this level)");
        }
        line(out, std::string("      -- total functions: ") + std::to_string(total));
    }

    // Resolve an object by its full path and dump its class's functions.
    void probe_object(std::string& out, const wchar_t* full_path, const char* label) {
        line(out, "");
        line(out, std::string("=== ") + label + " ===");
        API::UObject* obj = nullptr;
        try { obj = API::get()->find_uobject<API::UObject>(full_path); } catch (...) {}
        if (obj == nullptr) { line(out, "  not found by path"); return; }
        line(out, "  object = " + narrow(obj->get_full_name()));
        API::UClass* cls = nullptr;
        try { cls = obj->get_class(); } catch (...) {}
        dump_functions(out, cls, label);
    }

    void run() {
        auto& holder = API::get();
        API* api = holder.get();
        if (api == nullptr) return;

        std::string out;
        line(out, "CaretakerVR function probe v2");
        line(out, "=============================");

        API::UObject* pc = api->get_player_controller(0);
        if (pc == nullptr) { m_ticks = 0; return; }
        API::UObject* pawn = nullptr;
        try { pawn = pc->get_property<API::UObject*>(L"Pawn"); } catch (...) {}
        if (pawn == nullptr) { m_ticks = 0; return; }

        std::string pawn_full;
        try { pawn_full = narrow(pawn->get_full_name()); } catch (...) {}
        if (pawn_full.find("MenuPawn") != std::string::npos) { m_ticks = 0; return; }
        if (pawn_full == m_last) { m_done = true; return; }
        m_last = pawn_full;

        line(out, "pawn = " + pawn_full);

        // The pawn class itself (all functions, so we can see the real naming).
        {
            API::UClass* cls = nullptr;
            try { cls = pawn->get_class(); } catch (...) {}
            line(out, "");
            line(out, "=== pawn class functions ===");
            dump_functions(out, cls, "pawn");
        }

        // Components v1 discovered. Paths are derived from the pawn's own full name
        // so they stay correct across sessions.
        const std::wstring base(pawn_full.begin(), pawn_full.end());
        auto path = [&](const wchar_t* leaf) { return base + L"." + leaf; };

        probe_object(out, path(L"PhysicsGrabber").c_str(), "PhysicsGrabber");
        probe_object(out, path(L"InteractiveDetectorPointerComponent").c_str(), "InteractiveDetector");
        probe_object(out, path(L"ElectricSocket").c_str(), "ElectricSocket");
        probe_object(out, path(L"EquipmentComponent").c_str(), "EquipmentComponent");
        probe_object(out, path(L"WidgetInteractionComponent").c_str(), "WidgetInteraction");

        line(out, "");
        line(out, "--- end ---");
        write(out);
        m_done = true;

        try { api->log_info("[CaretakerVR] function probe v2 wrote its report"); } catch (...) {}
    }

    void write(const std::string& body) {
        try {
            std::wstring p = module_dir() + L"\\CaretakerVR-functions.txt";
            HANDLE h = ::CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                     FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE) return;
            DWORD wrote = 0;
            ::WriteFile(h, body.data(), (DWORD)body.size(), &wrote, nullptr);
            ::CloseHandle(h);
        } catch (...) {}
    }

    bool m_armed{false};
    bool m_done{false};
    int  m_ticks{0};
    std::string m_last;
};

std::unique_ptr<FunctionProbe> g_plugin{new FunctionProbe()};
