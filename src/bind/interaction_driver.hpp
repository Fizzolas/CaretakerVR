// CaretakerVR -- interaction driver (S6, binding side).
//
// Strict Flatscreen Dormancy:
//   When PoseSource == None (no headset active and [sim] enabled=false), this
//   module releases any held actions, restores WidgetInteractionComponent,
//   clears XInput remap flags, resets body-slot/router state, and returns
//   immediately without polling keys or calling any game functions.
//
// v0.5.0 Diegetic + Chorded + Context-Aware VR Control Rig:
//   * BodySlotTracker detects 8 yaw-locked torso/HMD-relative zones (BackRight,
//     BackLeft, HipRight, HipLeft, ChestCenter, ChestLeft, TempleRight,
//     WristLeft) plus melee-swing, throw-release, and raise-to-eye ADS gestures.
//   * InputRouter selects context automatically (MenuOrRadial / VehicleOrMount
//     / Placement / Carrying / Gameplay), handles the off-hand Grip Shift chord
//     layer, and drives VrActionBridge with 100% XInput passthrough inside menus,
//     radials, dialogs, and vehicles.
#pragma once

#include <cstdint>
#include <string>

#include "core/module.hpp"
#include "diag/doctor.hpp"
#include "host/Types.hpp"
#include "interaction/model.hpp"
#include "rig/body_slots.hpp"
#include "rig/input_router.hpp"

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
    bool   left_handed{false};
    bool   diegetic_slots{true};
    bool   shift_chords{true};
    bool   physical_gestures{true};
    bool   physical_ads{true};
    bool   hand_aim_placement{true};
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
    rig::InputContext input_context() const { return last_context_; }
    bool              shift_active() const { return last_shift_active_; }
    rig::BodyZone     body_zone(Side s) const { return last_zones_[s == Side::Left ? 0 : 1]; }
    std::string       last_command() const { return last_command_; }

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
    void handle_trigger_press(int i, bool is_holding);
    void update_bridge(bool vr_active, const rig::BridgeIntent& intent);

    UevrHost& host_;
    InteractionConfig cfg_;
    ArmsModule* arms_{nullptr};
    VrActionBridge* bridge_{nullptr};
    interaction::Model model_{};
    rig::BodySlotTracker body_tracker_{};
    rig::InputRouter router_{};
    unsigned long long generation_{0};
    uint64_t last_focus_[2]{};
    std::string focus_summary_[2]{"none", "none"};
    rig::InputContext last_context_{rig::InputContext::Gameplay};
    bool              last_shift_active_{false};
    rig::BodyZone     last_zones_[2]{rig::BodyZone::None, rig::BodyZone::None};
    std::string       last_command_{"none"};
    Edge grab_[2], release_[2], connect_, cable_key_, ptr_key_;

    TriggerAction trig_act_[2]{};
    void*   held_target_comp_[2]{};
    void*   hold_io_comp_[2]{};
    int32_t hold_part_id_[2]{};
    double  hold_elapsed_s_[2]{};
    double  hold_required_s_[2]{};
    bool    interact_one_triggered_[2]{};
    Rot     grab_rot_offset_{};
    double  grab_dist_offset_cm_{12.0};
    bool    was_grabbing_{false};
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
