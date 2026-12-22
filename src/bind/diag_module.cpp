// CaretakerVR -- live diagnostics module. See diag_module.hpp.
#include "bind/diag_module.hpp"

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "bind/arms.hpp"
#include "bind/interaction_driver.hpp"
#include "bind/ue.hpp"
#include "bind/uevr_host.hpp"
#include "bind/uevr_introspect.hpp"
#include "core/log.hpp"
#include "diag/doctor.hpp"
#include "introspect/discovery.hpp"

namespace cvr {

void DiagModule::tick(float dt) {
    const bool key = ue::game_window_focused() && (::GetAsyncKeyState(VK_F6) & 0x8000) != 0;
    const bool pressed = key && !prev_key_;
    prev_key_ = key;

    if (!host_.world_ready()) { settle_ = 0.0; return; }
    if (pressed) { cvr::log::info("[diag] F6: running Discovery + Doctor"); run(); return; }
    if (done_generation_ == host_.pawn_generation()) return;
    settle_ += dt;
    if (settle_ < 6.0) return;
    done_generation_ = host_.pawn_generation();
    run();
}

void DiagModule::run() {
    UevrIntrospect io;
    introspect::Discovery discovery(io);
    const introspect::DiscoveryResult dr = discovery.run();

    diag::RuntimeSnapshot rt;
    rt.world_ready        = host_.world_ready();
    rt.pose_source        = to_string(host_.source());
    rt.arms_status        = arms_.status();
    rt.arms_detail        = arms_.status_detail();
    rt.grab_status        = host_.grab_status();
    rt.grab_detail        = host_.grab_detail();
    rt.pointer_status     = interact_.pointer_status();
    rt.pointer_detail     = interact_.pointer_detail();
    rt.cable_status       = host_.cable_status();
    rt.cable_detail       = host_.cable_detail();
    rt.interaction_status = interact_.interaction_status();
    rt.interaction_detail = interact_.interaction_detail();

    const diag::DoctorReport doc = diag::evaluate(dr, rt);

    const std::filesystem::path dir(cvr::log::module_dir());
    try {
        const std::string json = discovery.format_json(dr);
        std::ofstream fj(dir / L"CaretakerVR-discovery.json", std::ios::binary | std::ios::trunc);
        fj << json;
        cvr::log::info("[diag] wrote CaretakerVR-discovery.json (%zu bytes, components=%d, functions=%d)",
                       json.size(), dr.components_total, dr.functions_scanned);
    } catch (...) {
        cvr::log::error("[diag] failed to write CaretakerVR-discovery.json");
    }

    try {
        const std::string txt = doc.format_text();
        std::ofstream fd(dir / L"CaretakerVR-doctor.txt", std::ios::binary | std::ios::trunc);
        fd << txt;
        cvr::log::info("[diag] Doctor: resolved=%d degraded=%d unsupported=%d -> CaretakerVR-doctor.txt",
                       doc.resolved_count, doc.degraded_count, doc.unsupported_count);
    } catch (...) {
        cvr::log::error("[diag] failed to write CaretakerVR-doctor.txt");
    }

    cvr::log::to_file("diag");
}

} // namespace cvr
