// CaretakerVR -- architectural contract checks + Doctor unit tests (headless).
//
// Proves:
//   1. Pure-logic translation units (src/host, src/math, src/rig, src/interaction,
//      src/introspect, src/diag) never include Windows or UEVR headers or touch API::get.
//   2. cvr::diag::evaluate() classifies resolved / degraded / unsupported cleanly and
//      emits deterministic text and JSON output.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "diag/doctor.hpp"
#include "loader/core_abi.hpp"

namespace {

int g_checks = 0;
int g_failed = 0;

void check(bool cond, const char* what, const std::string& extra = {}) {
    ++g_checks;
    if (!cond) {
        ++g_failed;
        std::fprintf(stderr, "FAIL: %s%s%s\n", what, extra.empty() ? "" : " -- ", extra.c_str());
    }
}

std::string read_all(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

std::string strip_comments(const std::string& src) {
    std::string out;
    out.reserve(src.size());
    bool in_line = false;
    bool in_block = false;
    for (std::size_t i = 0; i < src.size(); ++i) {
        const char c = src[i];
        const char next = (i + 1 < src.size()) ? src[i + 1] : '\0';
        if (in_line) {
            if (c == '\n') { in_line = false; out.push_back(c); }
            continue;
        }
        if (in_block) {
            if (c == '*' && next == '/') { in_block = false; ++i; }
            continue;
        }
        if (c == '/' && next == '/') { in_line = true; ++i; continue; }
        if (c == '/' && next == '*') { in_block = true; ++i; continue; }
        out.push_back(c);
    }
    return out;
}

void test_pure_logic_boundaries() {
#ifdef CVR_SOURCE_DIR
    const std::filesystem::path root(CVR_SOURCE_DIR);
#else
    const std::filesystem::path root = std::filesystem::current_path();
#endif
    const std::vector<std::string> pure_dirs = {
        "src/host", "src/math", "src/rig", "src/interaction", "src/introspect", "src/diag"
    };
    const std::vector<std::string> forbidden = {
        "windows.h", "Windows.h", "winsock2.h", "ws2tcpip.h", "uevr/", "API::get", "UEVR_"
    };

    int files_checked = 0;
    for (const auto& rel : pure_dirs) {
        const auto dir = root / rel;
        check(std::filesystem::exists(dir), "pure-logic directory exists", dir.string());
        if (!std::filesystem::exists(dir)) continue;

        for (const auto& entry : std::filesystem::recursive_directory_iterator(dir)) {
            if (!entry.is_regular_file()) continue;
            const auto ext = entry.path().extension().string();
            if (ext != ".hpp" && ext != ".cpp" && ext != ".h") continue;
            ++files_checked;
            const std::string raw = read_all(entry.path());
            check(!raw.empty(), "file readable", entry.path().string());
            const std::string text = strip_comments(raw);
            for (const auto& token : forbidden) {
                const bool found = text.find(token) != std::string::npos;
                check(!found, "forbidden token absent from pure logic",
                      entry.path().filename().string() + " contains '" + token + "'");
            }
        }
    }
    check(files_checked >= 12, "scanned expected pure-logic files", std::to_string(files_checked));
}

void test_doctor_resolved() {
    cvr::introspect::DiscoveryResult d;
    d.report.found_engine = true;
    d.report.found_pawn = true;
    d.report.found_camera = true;
    d.report.pawn_class = "BP_FirstPersonCharacter_New_C";
    d.report.camera_component = "FirstPersonCamera";
    d.pawn_path = "/Game/Maps/VoyageWorld2.BP_FirstPersonCharacter_New_C1";
    d.components_total = 42;
    d.functions_scanned = 149;

    cvr::diag::RuntimeSnapshot rt;
    rt.world_ready = true;
    rt.pose_source = "vr";
    rt.arms_status = cvr::diag::Status::Resolved;
    rt.arms_detail = "wrist-offset follow active";
    rt.grab_status = cvr::diag::Status::Resolved;
    rt.grab_detail = "PhysicsGrabber bound";
    rt.pointer_status = cvr::diag::Status::Resolved;
    rt.pointer_detail = "InteractiveDetectorPointerComponent aimed by hand";
    rt.cable_status = cvr::diag::Status::Resolved;
    rt.cable_detail = "SwitchPreferredCable bound";
    rt.interaction_status = cvr::diag::Status::Resolved;
    rt.interaction_detail = "model + verbs active";

    const auto rep = cvr::diag::evaluate(d, rt);
    check(rep.resolved_count == 7, "all 7 subsystems resolved");
    check(rep.degraded_count == 0, "0 degraded");
    check(rep.unsupported_count == 0, "0 unsupported");
    const std::string txt = rep.format_text();
    const std::string js = rep.format_json();
    check(txt.find("[RESOLVED] Tracking") != std::string::npos, "text contains resolved tracking");
    check(js.find("\"schema\": \"cvr.doctor/1\"") != std::string::npos, "json has schema");
    check(txt == rep.format_text(), "text deterministic");
    check(js == rep.format_json(), "json deterministic");
}

void test_doctor_degraded_sim() {
    cvr::introspect::DiscoveryResult d;
    d.report.found_engine = true;
    d.report.found_pawn = true;
    d.report.found_camera = true;
    d.report.pawn_class = "BP_FirstPersonCharacter_New_C";
    d.report.camera_component = "FirstPersonCamera";
    d.components_total = 35;
    d.functions_scanned = 120;

    cvr::diag::RuntimeSnapshot rt;
    rt.world_ready = true;
    rt.pose_source = "sim";
    rt.arms_status = cvr::diag::Status::Degraded;
    rt.arms_detail = "leader-posed to CharacterMesh0";
    rt.grab_status = cvr::diag::Status::Degraded;
    rt.grab_detail = "read-only status";
    rt.pointer_status = cvr::diag::Status::Degraded;
    rt.pointer_detail = "off in sim until F8";
    rt.cable_status = cvr::diag::Status::Degraded;
    rt.cable_detail = "preferred cable switch only";
    rt.interaction_status = cvr::diag::Status::Degraded;
    rt.interaction_detail = "focus-only";

    const auto rep = cvr::diag::evaluate(d, rt);
    check(rep.resolved_count == 1, "discovery resolved");
    check(rep.degraded_count == 6, "6 subsystems degraded in sim mode");
    check(rep.unsupported_count == 0, "0 unsupported");
}

void test_doctor_unsupported() {
    cvr::introspect::DiscoveryResult d;
    cvr::diag::RuntimeSnapshot rt;
    rt.world_ready = false;
    rt.pose_source = "none";

    const auto rep = cvr::diag::evaluate(d, rt);
    check(rep.resolved_count == 0, "0 resolved when world not ready");
    check(rep.unsupported_count >= 5, "unsupported count reflects missing world/pawn");
    check(rep.format_text().find("[UNSUPPORTED] Discovery") != std::string::npos, "discovery unsupported");
    check(rep.format_text().find("[UNSUPPORTED] Tracking") != std::string::npos, "tracking unsupported");
}

} // namespace

int main() {
    test_pure_logic_boundaries();
    test_doctor_resolved();
    test_doctor_degraded_sim();
    test_doctor_unsupported();
    check(CVR_CORE_ABI_VERSION == 1, "core ABI version matches v1");
    std::printf("test_contracts: %d/%d checks passed\n", g_checks - g_failed, g_checks);
    return g_failed == 0 ? 0 : 1;
}
