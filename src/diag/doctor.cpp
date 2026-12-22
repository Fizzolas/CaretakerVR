// CaretakerVR -- Doctor diagnostics implementation (pure logic, S8).
#include "diag/doctor.hpp"

#include <sstream>

namespace cvr::diag {

const char* to_string(Status s) {
    switch (s) {
        case Status::Resolved:    return "RESOLVED";
        case Status::Degraded:    return "DEGRADED";
        case Status::Unsupported: return "UNSUPPORTED";
    }
    return "UNSUPPORTED";
}

namespace {

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char ch : s) {
        switch (ch) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (static_cast<unsigned char>(ch) >= 0x20) out.push_back(ch);
                break;
        }
    }
    return out;
}

void push(DoctorReport& r, std::string name, Status st, std::string detail) {
    switch (st) {
        case Status::Resolved:    ++r.resolved_count; break;
        case Status::Degraded:    ++r.degraded_count; break;
        case Status::Unsupported: ++r.unsupported_count; break;
    }
    r.subsystems.push_back(SubsystemHealth{std::move(name), st, std::move(detail)});
}

} // namespace

DoctorReport evaluate(const introspect::DiscoveryResult& d, const RuntimeSnapshot& rt) {
    DoctorReport r;
    r.pawn_class = d.report.pawn_class;
    r.pawn_path = d.pawn_path;

    // 1. Engine / Pawn discovery
    if (d.report.found_engine && d.report.found_pawn && d.report.found_camera) {
        push(r, "Discovery", Status::Resolved,
             "pawn=" + d.report.pawn_class + ", camera=" + d.report.camera_component +
             ", components=" + std::to_string(d.components_total) +
             ", functions=" + std::to_string(d.functions_scanned));
    } else if (d.report.found_pawn) {
        push(r, "Discovery", Status::Degraded,
             "pawn=" + d.report.pawn_class + " found, camera or engine incomplete");
    } else {
        push(r, "Discovery", Status::Unsupported,
             "no live gameplay pawn resolved (menu or unloaded world)");
    }

    // 2. Tracking / Pose source
    if (!rt.world_ready) {
        push(r, "Tracking", Status::Unsupported, "world not ready");
    } else if (rt.pose_source == "vr") {
        push(r, "Tracking", Status::Resolved, "live HMD + VR controller poses");
    } else if (rt.pose_source == "sim") {
        push(r, "Tracking", Status::Degraded,
             "no headset attached; simulated camera-relative hands active (numpad)");
    } else {
        push(r, "Tracking", Status::Unsupported, "no active pose source");
    }

    // 3. Arms rig
    push(r, "Arms", rt.arms_status, rt.arms_detail);

    // 4. Physics grabber
    push(r, "PhysicsGrabber", rt.grab_status, rt.grab_detail);

    // 5. Focus / Pointer redirect
    push(r, "InteractivePointer", rt.pointer_status, rt.pointer_detail);

    // 6. Cable / Socket system
    push(r, "CablesAndSockets", rt.cable_status, rt.cable_detail);

    // 7. Interaction model
    push(r, "InteractionModel", rt.interaction_status, rt.interaction_detail);

    return r;
}

std::string DoctorReport::format_text() const {
    std::ostringstream o;
    o << "=== CaretakerVR Doctor (schema cvr.doctor/1) ===\n";
    o << "pawn_class: " << (pawn_class.empty() ? "<none>" : pawn_class) << "\n";
    o << "pawn_path : " << (pawn_path.empty() ? "<none>" : pawn_path) << "\n";
    o << "summary   : resolved=" << resolved_count
      << " degraded=" << degraded_count
      << " unsupported=" << unsupported_count << "\n\n";
    for (const auto& s : subsystems) {
        o << "  [" << to_string(s.status) << "] " << s.name << " -- " << s.detail << "\n";
    }
    o << "=== end doctor ===\n";
    return o.str();
}

std::string DoctorReport::format_json() const {
    std::ostringstream o;
    o << "{\n";
    o << "  \"schema\": \"cvr.doctor/1\",\n";
    o << "  \"pawn_class\": \"" << json_escape(pawn_class) << "\",\n";
    o << "  \"pawn_path\": \"" << json_escape(pawn_path) << "\",\n";
    o << "  \"summary\": {\"resolved\": " << resolved_count
      << ", \"degraded\": " << degraded_count
      << ", \"unsupported\": " << unsupported_count << "},\n";
    o << "  \"subsystems\": [\n";
    for (std::size_t i = 0; i < subsystems.size(); ++i) {
        const auto& s = subsystems[i];
        o << "    {\"name\": \"" << json_escape(s.name)
          << "\", \"status\": \"" << to_string(s.status)
          << "\", \"detail\": \"" << json_escape(s.detail) << "\"}"
          << (i + 1 < subsystems.size() ? "," : "") << "\n";
    }
    o << "  ]\n";
    o << "}\n";
    return o.str();
}

} // namespace cvr::diag
