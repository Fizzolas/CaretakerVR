// CaretakerVR -- Doctor diagnostics (pure logic, S8).
//
// No Windows headers, no UEVR headers, no globals. Produces a structured,
// deterministic health report classifying every subsystem as resolved, degraded,
// or unsupported, with a concrete reason.
#pragma once

#include <string>
#include <vector>

#include "introspect/discovery.hpp"

namespace cvr::diag {

enum class Status { Resolved, Degraded, Unsupported };

const char* to_string(Status s);

struct SubsystemHealth {
    std::string name;
    Status      status{Status::Unsupported};
    std::string detail;
};

struct RuntimeSnapshot {
    std::string pose_source{"none"};   // "vr", "sim", "none"
    bool        world_ready{false};

    Status      arms_status{Status::Unsupported};
    std::string arms_detail{"not evaluated"};

    Status      grab_status{Status::Unsupported};
    std::string grab_detail{"not bound"};

    Status      pointer_status{Status::Unsupported};
    std::string pointer_detail{"not bound"};

    Status      cable_status{Status::Unsupported};
    std::string cable_detail{"not evaluated"};

    Status      interaction_status{Status::Degraded};
    std::string interaction_detail{"focus-only (verbs unbound)"};
};

struct DoctorReport {
    std::string pawn_class;
    std::string pawn_path;
    std::vector<SubsystemHealth> subsystems;
    int resolved_count{0};
    int degraded_count{0};
    int unsupported_count{0};

    std::string format_text() const;
    std::string format_json() const;
};

DoctorReport evaluate(const introspect::DiscoveryResult& discovery,
                      const RuntimeSnapshot& runtime);

} // namespace cvr::diag
