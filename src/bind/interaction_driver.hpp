// CaretakerVR -- interaction driver (S6, binding side).
//
// Strict Flatscreen Dormancy:
//   When PoseSource == None (no headset active and [sim] enabled=false), this
//   module releases any held actions, restores WidgetInteractionComponent,
//   clears XInput remap flags, and returns immediately without polling keys
//   or calling any game functions.
//
// Symmetric both-hand VR control scheme (OpenXR actions from actions.json):
//   L/R Grip press/release   -> Body chest socket cable switch (if near chest) OR
//                               PhysicsGrabber Grab / Release (HandleTargetNew steered in post_tick)
//   L/R Trigger press & hold -> Literal PC-click action on THAT hand's target:
//                                 1. Held prop: ReadyToConnect -> Connect, else Throw/Poke
//                                 2. Socket: ConnectCableToSocket / BreakConnection
//                                 3. 3D UI widget: hold primary click (WidgetInteractionComponent + OnPrimaryAction)
//                                 4. Dropped item: CollectActor
//                                 5. InteractiveObjectComponent: direct InteractAction_Implementation
//                                    (instant or hold for RequiredHoldTime with ramping haptics!)
//                                 6. InteractiveDetectorPointerComponent hover -> OnInteractStart/Release
//                                 7. Fallback: OnPlayerInteraction + OnInteractOneStarted + XInput X
//                                 8. Empty air / weapon: R -> Primary, L -> Secondary
//   Left X (AButtonLeft)     -> SwitchPreferredCable(ElectricSocket)
//   Left Y (BButtonLeft)     -> Inventory/Menu (or with Left Grip held: toggle PoseableIk arms)
//   Right A/B                -> Jump / Crouch (pass-through XInput)
#pragma once

#include <cstdint>
#include <string>

#include "core/module.hpp"
#include "diag/doctor.hpp"
#include "host/Types.hpp"
#include "interaction/model.hpp"

namespace cvr {

class ArmsModule;
class UevrHost;
class VrActionBridge;

struct InteractionConfig {
    bool   redirect_pointer_in_vr{true};
    bool   redirect_pointer_in_sim{false};
    bool   show_hand_ray{true};
    bool   remap_actions{true};
    bool   log_vr_buttons{true};
    double reach_m{2.0};
};

class InteractionModule final : public Module {
public:
    InteractionModule(UevrHost& host, InteractionConfig cfg = {},
                      ArmsModule* arms = nullptr, VrActionBridge* bridge = nullptr)
        : host_(host), cfg_(cfg), arms_(arms), bridge_(bridge) {
        apply_model_params();
    }
    const char* name() const noexcept override { return "Interaction"; }
    bool init() override { apply_model_params(); return true; }
    void tick(float dt) override;
    void post_tick();             // steers PhysicsGrabber.HandleTargetNew after PhysicsGrabber ticks
    void reset() override;

    // Live diagnostics & tuning accessors.
    InteractionConfig live_config() const { return cfg_; }
    void              apply_live_config(const InteractionConfig& cfg);
    std::string       focus_summary(Side s) const { return focus_summary_[s == Side::Left ? 0 : 1]; }

    diag::Status pointer_status() const;
    std::string  pointer_detail() const;
    diag::Status interaction_status() const;
    std::string  interaction_detail() const;

private:
    struct Edge {
        bool prev{false};
        bool fire(bool now) { const bool f = now && !prev; prev = now; return f; }
        bool fall(bool now) { const bool f = !now && prev; prev = now; return f; }
    };

    enum class TriggerAction {
        None,
        Socket,
        Widget,
        InteractiveDirect,
        InteractiveHold,
        PointerInteract,
        DirectInteract,
        Primary,
        Secondary
    };

    void apply_model_params();
    void update_pointer_redirect(const bool trig_held[2]);
    void aim_widget_pointer(Side s);
    void restore_pointer();
    void release_trigger_action(int i);
    void update_bridge(bool vr_active, bool suppress_raw_x);

    UevrHost& host_;
    InteractionConfig cfg_;
    ArmsModule* arms_{nullptr};
    VrActionBridge* bridge_{nullptr};
    interaction::Model model_{};
    unsigned long long generation_{0};
    uint64_t last_focus_[2]{};
    std::string focus_summary_[2]{"none", "none"};
    Edge grab_[2], release_[2], connect_, cable_key_, ptr_key_;
    Edge vr_grip_[2], vr_trigger_[2], vr_a_[2], vr_b_[2];

    TriggerAction trig_act_[2]{};
    void*   held_target_comp_[2]{};
    void*   hold_io_comp_[2]{};
    int32_t hold_part_id_[2]{};
    double  hold_elapsed_s_[2]{};
    double  hold_required_s_[2]{};
    int     menu_pulse_ticks_{0};
    Side    active_pointer_hand_{Side::Right};
    Side    last_grab_side_{Side::Right};

    void*   ptr_comp_{nullptr};
    Vec3    ptr_orig_loc_{};
    Rot     ptr_orig_rot_{};
    uint8_t ptr_orig_source_{0};
    bool    ptr_orig_show_debug_{false};
    bool    ptr_have_orig_{false};
    bool    ptr_have_source_{false};
    bool    ptr_have_debug_{false};
    bool    ptr_moved_{false};
    bool    ptr_sim_override_{false};
};

} // namespace cvr
