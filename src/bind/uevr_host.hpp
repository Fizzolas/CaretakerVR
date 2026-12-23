// CaretakerVR -- the real IHost: the game, through UEVR.
//
// Pose source is chosen every frame:
//   * VR   -- UEVR reports an active HMD: head/hands come from the tracked devices,
//             anchored to the true rendered HMD pose from on_post_calculate_stereo_view_offset
//             so turning your head never counter-rotates your hands.
//   * Sim  -- no headset: head = the game camera, hands = fixed offsets in front of the
//             camera, nudgeable from the numpad.
//
// Verbs are bound strictly to UFunctions confirmed by live Probe v3 (CaretakerVR-probe.txt):
//   * Grab    -> PhysicsGrabber.GrabSelected / GrabObject
//   * Release -> PhysicsGrabber.ReleaseObject(AllowCableConnect=true) / GrabRelease
//   * Throw   -> PhysicsGrabber.Poke
//   * Interact-> ModuleSocketComponent.ConnectCableToSocket / BreakConnection,
//                InteractiveDetectorPointerComponent.OnInteractStart(0), or pawn.CollectActor
//   * Cable   -> pawn.CanSwitchPreferredCable / SwitchPreferredCable / GetPreferredCable(ElectricSocket)
#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <string>

#include "bind/ue.hpp"
#include "diag/doctor.hpp"
#include "host/IHost.hpp"
#include "rig/virtual_hmd.hpp"

namespace cvr {

enum class PoseSource { None, Sim, VR };
const char* to_string(PoseSource s);

struct SimHandsConfig {
    bool enabled{false};                   // opt-in only for headless testing; stock flatscreen stays 100% dormant
    Vec3 right_offset{40.0, 22.0, -28.0};  // camera space cm: forward, right, up
    Vec3 left_offset{40.0, -22.0, -28.0};
    bool keys{true};                       // numpad nudges (only while the game window is focused)
    double nudge_cm_per_s{30.0};
};

struct InteractiveHit {
    ue::UObject* comp{nullptr};
    int32_t part_id{0};
    double  hold_time_s{0.0};
    bool    valid() const { return comp != nullptr; }
};

struct VrCameraConfig {
    bool decouple_hand_from_camera{true};
    bool lock_right_stick_pitch{true};
    bool hide_uevr_gui{true};
};

struct VrButtons {
    bool   grip[2]{};        // 0 = Left, 1 = Right
    bool   trigger[2]{};
    bool   a[2]{};           // Left = X on Quest Touch, Right = A
    bool   b[2]{};           // Left = Y on Quest Touch, Right = B
    bool   stick_click[2]{}; // 0 = L3, 1 = R3
    double stick_x[2]{};
    double stick_y[2]{};
};

class UevrHost final : public IHost {
public:
    explicit UevrHost(SimHandsConfig sim = {}, VrCameraConfig vr_cam = {});

    // Thread-safe capture from Plugin::on_post_calculate_stereo_view_offset.
    void record_stereo_view(int view_index, float world_to_meters, const Vec3& pos, const Rot& rot);

    // Called once per engine tick before any module uses the host.
    void refresh(double dt);

    // ---- IHost
    bool     world_ready() const override { return world_ready_; }
    double   world_to_metres() const override { return world_to_meters_ > 1.0 ? (1.0 / world_to_meters_) : 0.01; }
    HandPose hand(Side s) const override { return hands_[idx(s)]; }
    HandPose hand_aim(Side s) const { return aim_hands_[idx(s)].valid ? aim_hands_[idx(s)] : hands_[idx(s)]; }
    HandPose hmd() const override { return hmd_; }
    Vec3     shoulder(Side s) const override;
    Vec3     pawn_location() const override { return pawn_loc_; }
    Rot      pawn_rotation() const override { return pawn_rot_; }
    Vec3     camera_location() const override { return cam_loc_; }
    TraceResult trace_hand(Side s, double reach_m) const override;
    bool     trace_clear(Vec3 from, Vec3 to) const override;
    bool     verb_available(Verb v) const override;
    bool     verb_invoke(Verb v, const VerbArgs& a) override;
    bool     set_actor_transform(uint64_t actor_id, const Vec3& pos, const Rot& rot) override;
    void     haptic(Side s, double amplitude, double seconds) override;
    void     log(Level level, const char* text) override;

    // ---- VR input & diagnostics
    VrButtons vr_buttons() const;
    bool      stereo_anchored() const { return stereo_active_; }
    bool      runtime_ready() const { return runtime_ready_; }
    bool      hmd_active() const { return hmd_active_; }
    bool      no_hmd_failsafe_active() const { return no_hmd_failsafe_applied_; }
    bool      camera_decoupled_applied() const { return camera_decoupled_applied_; }
    bool      uevr_gui_open() const;
    std::string runtime_state() const { return runtime_state_; }

    // Virtual HMD & 6DoF controller augmentation simulator (runtime-only, never persisted).
    void set_virtual_hmd(const rig::VirtualHmdConfig& cfg);
    rig::VirtualHmdConfig virtual_hmd() const { return virtual_hmd_; }
    bool virtual_hmd_active() const { return virtual_hmd_.active; }

    // ---- binding-layer extras
    ue::UObject* pawn_object() const { return pawn_; }
    ue::UObject* controller() const { return pc_; }
    ue::UObject* physics_grabber() const { return ue::alive(grabber_) ? grabber_ : nullptr; }
    ue::UObject* interactive_pointer() const { return ue::alive(pointer_) ? pointer_ : nullptr; }
    ue::UObject* widget_interaction() const { return ue::alive(widget_inter_) ? widget_inter_ : nullptr; }
    ue::UObject* electric_socket() const { return ue::alive(electric_socket_) ? electric_socket_ : nullptr; }
    ue::UObject* input_controls() const { return ue::alive(input_controls_) ? input_controls_ : nullptr; }
    ue::UObject* weapon_holster() const { return ue::alive(weapon_holster_) ? weapon_holster_ : nullptr; }
    ue::UObject* equipment_comp() const { return ue::alive(equipment_comp_) ? equipment_comp_ : nullptr; }
    ue::UObject* action_bar() const { return ue::alive(action_bar_) ? action_bar_ : nullptr; }
    ue::UObject* placement_comp() const { return ue::alive(placement_comp_) ? placement_comp_ : nullptr; }
    ue::UObject* controller_input_controls() const { return ue::alive(controller_input_controls_) ? controller_input_controls_ : nullptr; }
    ue::UObject* melee_weapon_mesh() const { return ue::alive(melee_mesh_) ? melee_mesh_ : nullptr; }
    ue::UObject* active_equipped_actor() const;
    ue::UObject* last_hit_component(Side s) const;

    VrCameraConfig vr_camera_cfg() const { return vr_cam_; }
    void           set_vr_camera_cfg(const VrCameraConfig& cfg);
    bool         is_game_grabbing() const;
    ue::UObject* game_grabbed_object() const;
    bool         steer_grab_handle(const Vec3& pos, const Rot& rot);
    bool         try_switch_preferred_cable();
    bool         hand_near_body_socket(Side s, double radius_cm = 28.0) const;
    bool         body_socket_world_pos(Vec3& out) const;
    bool         is_using_ladder() const;
    bool         is_swimming() const;
    bool         in_vehicle() const;
    bool         is_menu_or_radial_open() const;
    bool         has_camera_widget_focus() const;
    bool         is_placement_active() const;
    bool         is_equipped_ballistic() const;
    bool         is_focusing_companion(Side s) const;
    bool         is_focusing_cable(Side s) const;
    bool         can_stow_grabbed() const;
    bool         is_stowing() const;
    bool         try_stow_grabbed();
    bool         try_unstow_to_hands();

    // Direct hand-target PC-equivalent interaction helpers.
    ue::UObject*   find_socket_on_hit(ue::UObject* actor, ue::UObject* comp, const Vec3& hit_point) const;
    bool           invoke_socket_action(ue::UObject* socket_comp);
    InteractiveHit find_interactive_on_hit(ue::UObject* actor, ue::UObject* comp, const Vec3& hit_point) const;
    bool           invoke_interactive_object(ue::UObject* interactive_comp, int32_t part_id, int32_t interact_index = 0);
    bool           invoke_input_action(std::wstring_view fn_name);
    bool           simulate_input_action(ue::UObject* input_action, double x = 1.0, double y = 0.0, uint8_t value_type = 0);
    bool           is_widget_hovered() const;
    bool           has_pointer_hover() const;
    bool           begin_pointer_interact(int interact_index = 0);
    void           end_pointer_interact();
    bool           begin_player_interaction(ue::UObject* target_actor, ue::UObject* target_comp);
    void           end_player_interaction(ue::UObject* target_comp);
    bool           try_collect_actor(ue::UObject* target_actor);

    // Full v0.5.0 native UE action dispatchers.
    bool invoke_holster_slot(int slot);
    bool invoke_holster_toggle_primary();
    bool invoke_holster_cycle(bool next);
    bool invoke_unholster();
    bool invoke_action_bar_slot(int slot);
    bool invoke_action_bar_cycle(bool next);
    bool invoke_action_bar_activate_current();
    bool invoke_interact_two(bool started, Side s);
    bool invoke_interact_two_phase(int phase, Side s); // 0=start,1=ongoing,2=trigger,3=complete,4=cancel
    bool invoke_loot_all();
    bool invoke_reload();
    bool invoke_switch_ammo_or_mode();
    bool invoke_equipment_interact();
    bool invoke_melee_kick(bool started);
    bool invoke_inspect(bool started);
    bool invoke_ads(bool started);
    bool invoke_zoom_toggle();
    bool invoke_toggle_camera_view();
    bool invoke_drop();
    bool invoke_drop_stowed();
    bool invoke_throw_item();
    bool invoke_camera_reset();
    bool invoke_cassette(int op); // 0=play/pause, 1=next, 2=prev, 3=mute
    bool invoke_controller_menu(std::wstring_view prop_name);
    bool invoke_macro_radial();
    bool invoke_companion_radial(Side s);
    bool invoke_widget_scroll(double delta);
    bool invoke_widget_secondary_click();
    bool invoke_release_widget_focus();
    bool invoke_exit_ladder();
    bool invoke_cable_mount_toggle(Side s);
    bool invoke_equipment_cable_toggle();
    bool invoke_grab_rotate(double h, double v);
    bool invoke_grab_slack(bool inc);
    bool invoke_grab_placement_toggle();
    bool invoke_grab_cable_extender();
    bool steer_placement_aim(Side s);
    bool invoke_placement_action(int op); // 0=confirm,1=cancel,2=rot+,3=rot-,4=snap,5=next,6=prev,7=radial,8=undo,9=remove,10=stability,11=room

    // Diagnostics for Doctor
    diag::Status grab_status() const;
    std::string  grab_detail() const;
    diag::Status cable_status() const;
    std::string  cable_detail() const;

    Rot          camera_rotation() const { return cam_rot_; }
    PoseSource   source() const { return source_; }
    std::string  runtime_name() const { return runtime_name_; }
    uint64_t     pawn_generation() const { return generation_; }   // bumps on pawn change
    std::string  describe(uint64_t actor_id) const;
    SimHandsConfig& sim() { return sim_; }
    void set_sim_override(bool on) { sim_override_ = on; }
    bool sim_override() const { return sim_override_; }
    static Rot   hand_rotator(const HandPose& h);

private:
    static int idx(Side s) { return s == Side::Left ? 0 : 1; }
    void bind_pawn_components();
    void update_sim(double dt);
    void update_virtual_vr(double dt);
    void update_vr();
    void enforce_uevr_gui_hidden();
    void ensure_action_handles() const;

    SimHandsConfig sim_;
    VrCameraConfig vr_cam_{};
    bool camera_decoupled_applied_{false};
    bool runtime_ready_{false};
    bool hmd_active_{false};
    bool no_hmd_failsafe_applied_{false};
    bool saved_desktop_rec_fix_{true};
    bool have_saved_desktop_rec_fix_{false};
    int  physical_vr_lost_ticks_{0};
    bool gui_cfg_applied_{false};
    int  gui_startup_ticks_{0};
    int  gui_dismiss_attempts_{0};
    int  gui_last_dismiss_tick_{-100};
    int  last_vr_state_bits_{-1};
    std::string runtime_state_{"DORMANT_MENU"};
    rig::VirtualHmdConfig virtual_hmd_{};
    double virtual_elapsed_s_{0.0};
    bool world_ready_{false};
    PoseSource source_{PoseSource::None};
    std::string runtime_name_{"none"};

    // Stereo view snapshot written from on_post_calculate_stereo_view_offset.
    mutable std::mutex stereo_mutex_;
    Vec3  eye_pos_[2]{};
    Rot   eye_rot_[2]{};
    bool  eye_valid_[2]{};
    float stereo_w2m_{100.0f};
    uint64_t stereo_seq_{0};
    bool  stereo_active_{false};
    bool  sim_override_{false};
    double world_to_meters_{100.0};

    // Cached VR action handles (resolved lazily once VR runtime is ready).
    mutable bool actions_init_{false};
    mutable UEVR_ActionHandle h_grip_{nullptr};
    mutable UEVR_ActionHandle h_trigger_{nullptr};
    mutable UEVR_ActionHandle h_a_left_{nullptr};
    mutable UEVR_ActionHandle h_b_left_{nullptr};
    mutable UEVR_ActionHandle h_a_right_{nullptr};
    mutable UEVR_ActionHandle h_b_right_{nullptr};
    mutable UEVR_ActionHandle h_stick_click_{nullptr};

    ue::UObject* pc_{nullptr};
    ue::UObject* pawn_{nullptr};
    ue::UObject* grabber_{nullptr};
    ue::UObject* pointer_{nullptr};
    ue::UObject* widget_inter_{nullptr};
    ue::UObject* electric_socket_{nullptr};
    ue::UObject* input_controls_{nullptr};
    ue::UObject* weapon_holster_{nullptr};
    ue::UObject* equipment_comp_{nullptr};
    ue::UObject* action_bar_{nullptr};
    ue::UObject* placement_comp_{nullptr};
    ue::UObject* controller_input_controls_{nullptr};
    ue::UObject* melee_mesh_{nullptr};
    uint64_t generation_{0};

    mutable std::array<ue::UObject*, 2> last_hit_comp_{};

    Vec3 pawn_loc_{}, cam_loc_{};
    Rot  pawn_rot_{}, cam_rot_{};
    HandPose hmd_{};
    std::array<HandPose, 2> hands_{};
    std::array<HandPose, 2> aim_hands_{};
    int  active_sim_hand_{1};
    bool prev_toggle_{false};
    bool logged_vr_enter_{false};
    bool zoom_in_{false};
    int  vr_log_tick_{0};
};

} // namespace cvr
