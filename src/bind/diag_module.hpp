// CaretakerVR -- live diagnostics module (runs Discovery + Doctor once per pawn, or on F6).
//
// Writes:
//   plugins/CaretakerVR-discovery.json  (schema cvr.discovery/1)
//   plugins/CaretakerVR-doctor.txt      (schema cvr.doctor/1)
#pragma once

#include "core/module.hpp"

namespace cvr {

class UevrHost;
class ArmsModule;
class InteractionModule;

class DiagModule final : public Module {
public:
    DiagModule(UevrHost& host, const ArmsModule& arms, const InteractionModule& interact)
        : host_(host), arms_(arms), interact_(interact) {}

    const char* name() const noexcept override { return "Diag"; }
    void tick(float dt) override;
    void reset() override { done_generation_ = 0; settle_ = 0.0; }

private:
    void run();

    UevrHost& host_;
    const ArmsModule& arms_;
    const InteractionModule& interact_;
    unsigned long long done_generation_{0};
    double settle_{0.0};
    bool prev_key_{false};
};

} // namespace cvr
