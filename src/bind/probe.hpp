// CaretakerVR -- in-game probe v3 (part of the real plugin, not a separate DLL).
//
// Answers the questions the design is blocked on, with no headset:
//   * Arms: are SK_LeftArm/SK_RightArm leader-posed to the body? What are they attached
//     to, are they visible to the owner, what bones do they have?
//   * Grab/interact/hose: what functions (with parameter lists) and properties do the
//     PhysicsGrabber, InteractiveDetectorPointerComponent, ElectricSocket, equipment and
//     cable objects actually expose?
// Runs once per pawn (and again on F9). Writes plugins/CaretakerVR-probe.txt.
#pragma once

#include "core/module.hpp"

namespace cvr {

class UevrHost;

class ProbeModule final : public Module {
public:
    explicit ProbeModule(UevrHost& host) : host_(host) {}
    const char* name() const noexcept override { return "Probe"; }
    void tick(float dt) override;
    void reset() override { done_generation_ = 0; settle_ = 0.0; }
    void run();

private:
    void run_menu_census();
    UevrHost& host_;
    unsigned long long done_generation_{0};
    double settle_{0.0};
    bool menu_done_{false};
    double menu_settle_{0.0};
    bool prev_key_{false};
};

} // namespace cvr
