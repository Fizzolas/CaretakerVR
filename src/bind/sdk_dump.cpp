// CaretakerVR -- UE 5.8.2 reflection SDK & enum dumper. See sdk_dump.hpp.
#include "bind/sdk_dump.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "bind/ue.hpp"
#include "bind/uevr_host.hpp"
#include "core/log.hpp"
#include "core/seh.hpp"

namespace cvr {

using namespace cvr::ue;

namespace {

std::string fn_sig(UFunction* fn) {
    std::string args, ret;
    for (auto* f = reinterpret_cast<UStruct*>(fn)->get_child_properties(); f != nullptr; f = f->get_next()) {
        auto* p = reinterpret_cast<FProperty*>(f);
        const std::string pname = fname_to_string(p->get_fname());
        const std::string t = prop_type(p);
        if (p->is_return_param()) { ret = t; continue; }
        if (!args.empty()) args += ", ";
        if (p->is_out_param() && !p->is_reference_param()) args += "out ";
        else if (p->is_reference_param()) args += "ref ";
        args += t + " " + pname;
    }
    std::string out = short_name(reinterpret_cast<UObject*>(fn)) + "(" + args + ")";
    if (!ret.empty()) out += " -> " + ret;
    return out;
}

bool want_type(const std::string& full) {
    return full.find("/Script/Voyage.") != std::string::npos ||
           full == "Class /Script/Engine.PoseableMeshComponent" ||
           full == "Class /Script/UMG.WidgetInteractionComponent";
}

std::string dump_struct_entry(UStruct* s, const std::string& full, UClass* fn_class) {
    std::string out;
    out += full;
    if (UStruct* sup = s->get_super_struct(); alive(reinterpret_cast<UObject*>(sup))) {
        out += " : " + short_name(reinterpret_cast<UObject*>(sup));
    }
    char hdr[64];
    std::snprintf(hdr, sizeof(hdr), "  [size=0x%X]\r\n", static_cast<unsigned>(std::max(0, s->get_properties_size())));
    out += hdr;

    std::vector<std::pair<int, std::string>> props;
    int guard = 0;
    for (auto* f = s->get_child_properties(); f != nullptr && guard < 1500; f = f->get_next(), ++guard) {
        auto* p = reinterpret_cast<FProperty*>(f);
        props.emplace_back(p->get_offset(), prop_type(p) + " " + fname_to_string(p->get_fname()));
    }
    std::sort(props.begin(), props.end());
    for (const auto& [off, desc] : props) {
        char line[512];
        std::snprintf(line, sizeof(line), "  +0x%04X  %s\r\n", off, desc.c_str());
        out += line;
    }

    if (fn_class != nullptr) {
        std::vector<std::string> fns;
        guard = 0;
        for (auto* fld = s->get_children(); fld != nullptr && guard < 2000; fld = fld->get_next(), ++guard) {
            if (!alive(reinterpret_cast<UObject*>(fld))) break;
            if (reinterpret_cast<UObject*>(fld)->is_a(fn_class)) {
                fns.push_back(fn_sig(reinterpret_cast<UFunction*>(fld)));
            }
        }
        std::sort(fns.begin(), fns.end());
        for (const auto& fn : fns) {
            out += "  fn  " + fn + "\r\n";
        }
    }
    out += "\r\n";
    return out;
}

} // namespace

void SdkDumpModule::tick(float dt) {
    // Only poll F6 hotkey when VR is active or explicitly requested via telemetry.
    if (host_.source() == PoseSource::VR) {
        const bool key = ue::game_window_focused() && (::GetAsyncKeyState(VK_F6) & 0x8000) != 0;
        if (key && !prev_key_) requested_.store(true, std::memory_order_release);
        prev_key_ = key;
    } else {
        prev_key_ = false;
    }

    if (requested_.exchange(false, std::memory_order_acq_rel)) {
        run();
        return;
    }

    if (!host_.world_ready() || host_.source() != PoseSource::VR) {
        settle_ = 0.0;
        return;
    }
    if (done_gen_ == host_.pawn_generation()) return;
    settle_ += dt;
    if (settle_ < 8.0) return;
    done_gen_ = host_.pawn_generation();
    run();
}

bool SdkDumpModule::run() {
    std::vector<std::string> classes;
    std::vector<std::string> structs;
    std::vector<std::string> enums;

    int scanned = 0;
    const bool ok = cvr::seh::call([&] {
        UClass* cls_meta = UClass::static_class();
        UClass* st_meta = API::UScriptStruct::static_class();
        UClass* enum_meta = API::get()->find_uobject<UClass>(L"Class /Script/CoreUObject.Enum");
        UClass* fn_class = UFunction::static_class();
        auto* arr = API::get()->get_uobject_array();
        if (arr == nullptr) return;

        const int count = std::min(arr->get_object_count(), 250000);
        scanned = count;
        for (int i = 0; i < count; ++i) {
            UObject* obj = arr->get_object(i);
            if (!alive(obj)) continue;
            if (cls_meta != nullptr && obj->is_a(cls_meta)) {
                const std::string full = full_name(obj);
                if (!want_type(full)) continue;
                classes.push_back(dump_struct_entry(static_cast<UStruct*>(obj), full, fn_class));
            } else if (st_meta != nullptr && obj->is_a(st_meta)) {
                const std::string full = full_name(obj);
                if (!want_type(full)) continue;
                structs.push_back(dump_struct_entry(static_cast<UStruct*>(obj), full, nullptr));
            } else if (enum_meta != nullptr && obj->is_a(enum_meta)) {
                const std::string full = full_name(obj);
                if (!want_type(full)) continue;
                enums.push_back(full + "\r\n");
            }
        }
    });

    if (!ok) {
        cvr::log::warn("[sdk-dump] SEH fault during scan; writing partial dump");
    }

    std::sort(classes.begin(), classes.end());
    std::sort(structs.begin(), structs.end());
    std::sort(enums.begin(), enums.end());

    std::string body;
    body.reserve(256 * 1024);
    char header[256];
    std::snprintf(header, sizeof(header),
                  "CaretakerVR UE 5.8.2 Reflection SDK Dump\r\n"
                  "========================================\r\n"
                  "scanned=%d classes=%zu structs=%zu enums=%zu\r\n\r\n",
                  scanned, classes.size(), structs.size(), enums.size());
    body += header;

    body += "=== ENUMS ===\r\n";
    for (const auto& e : enums) body += "  " + e;
    body += "\r\n=== STRUCTS ===\r\n";
    for (const auto& s : structs) body += s;
    body += "=== CLASSES ===\r\n";
    for (const auto& c : classes) body += c;

    try {
        const auto path = std::filesystem::path(cvr::log::module_dir()) / L"CaretakerVR-sdk.txt";
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f << body;
        cvr::log::info("[sdk-dump] wrote %zu bytes (classes=%zu structs=%zu enums=%zu) to %s",
                       body.size(), classes.size(), structs.size(), enums.size(), path.string().c_str());
        return true;
    } catch (...) {
        cvr::log::error("[sdk-dump] failed to write CaretakerVR-sdk.txt");
        return false;
    }
}

} // namespace cvr
