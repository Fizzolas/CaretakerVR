// CaretakerVR -- pure-logic context-aware & chorded VR input router.
//
// Zero OS or engine dependencies. Maps raw OpenXR controller states, live game
// context, and diegetic BodySlotFrame readings into semantic InputCommands and
// XInput BridgeIntent flags. Automatically passes through 100% of native input
// whenever a menu, radial, dialog, or vehicle/mount is active.
#pragma once

#include <cstdint>
#include <vector>

#include "../host/Types.hpp"
#include "body_slots.hpp"

namespace cvr::rig {

enum class InputContext {
    Gameplay,
    Carrying,
    Placement,
    MenuOrRadial,
    VehicleOrMount
};

const char* to_string(InputContext c);

struct ControllerSnapshot {
    bool   grip[2]{};
    bool   trigger[2]{};
    bool   a[2]{};           // Left = X, Right = A
    bool   b[2]{};           // Left = Y, Right = B
    bool   stick_click[2]{}; // 0 = L3, 1 = R3
    double stick_x[2]{};
    double stick_y[2]{};
};

struct WorldInputState {
    bool menu_or_radial_open{false};
    bool in_vehicle{false};
    bool placement_active{false};
    bool is_grabbing{false};
    bool can_stow_grabbed{false};
    bool is_stowing{false};
    bool has_equipped_weapon{false};
    bool equipped_is_ballistic{false};
    bool has_closer_prop[2]{false, false};
    bool has_grabbable_focus[2]{false, false};
    bool ready_to_connect{false};
    bool widget_hovered{false};
    bool has_camera_widget_focus{false};
    bool on_ladder{false};
    bool is_swimming{false};
    bool focusing_companion{false};
    bool focusing_cable{false};
};

InputContext resolve_input_context(const WorldInputState& w);

struct InputRouterConfig {
    bool   left_handed{false};
    bool   diegetic_slots{true};
    bool   shift_chords{true};
    bool   physical_gestures{true};
    bool   physical_ads{true};
    double stick_edge_threshold{0.60};
    double stick_repeat_s{0.28};
    double long_press_s{0.45};
    double double_tap_s{0.40};
    double interact_hold_s{0.50};
};

enum class CommandKind {
    None,
    GrabPress,
    GrabRelease,
    StowGrabbed,
    UnstowToHands,
    ThrowOrPoke,
    ConnectReadySocket,
    GrabRotateH,
    GrabRotateV,
    GrabSlackInc,
    GrabSlackDec,
    TogglePrecisionPlacement,
    CreateCableExtender,
    TriggerPress,
    TriggerRelease,
    InteractTwoStart,
    InteractTwoOngoing,
    InteractTwoTrigger,
    InteractTwoComplete,
    InteractTwoCancel,
    LootAllOrInteractThree,
    HolsterSlot,
    HolsterTogglePrimary,
    HolsterNext,
    HolsterPrev,
    UnHolster,
    ActionBarSlot,
    ActionBarNext,
    ActionBarPrev,
    ActionBarActivateCurrent,
    ChestCablePull,
    SwitchPreferredCable,
    CableMountToggle,
    EquipmentCableToggle,
    EquipmentInteract,
    CassettePlayPause,
    CassetteNext,
    CassettePrev,
    CassetteMute,
    Reload,
    SwitchAmmoOrMode,
    InspectStart,
    InspectRelease,
    AdsStart,
    AdsRelease,
    ZoomToggle,
    ToggleCameraView,
    MeleeKickStart,
    MeleeKickRelease,
    DropHeldItem,
    DropStowed,
    ThrowItem,
    CameraReset,
    ToggleCentralMenu,
    ToggleBuildMenu,
    ToggleToolsMenu,
    TogglePauseMenu,
    OpenWristRadial,
    OpenMacroRadial,
    OpenTrackingMenu,
    OpenEquipmentMenu,
    OpenCompanionRadial,
    WidgetScroll,
    WidgetSecondaryClick,
    ReleaseWidgetFocus,
    ExitLadder,
    PlacementConfirm,
    PlacementCancel,
    PlacementRotate,
    PlacementCycleSnap,
    PlacementNextPiece,
    PlacementPrevPiece,
    PlacementPieceRadial,
    PlacementUndo,
    PlacementRemove,
    PlacementToggleStability,
    PlacementToggleRoom,
    TogglePoseableIk
};

const char* to_string(CommandKind k);

struct InputCommand {
    CommandKind kind{CommandKind::None};
    Side        side{Side::Right};
    int         arg{0};
    double      value{0.0};
};

struct BridgeIntent {
    bool passthrough_all{false};
    bool suppress_raw_x{false};
    bool suppress_raw_a_right{false};
    bool suppress_raw_b_right{false};
    bool suppress_right_stick_x{false};
    bool suppress_stick_clicks{false};
    bool pulse_back_menu{false};
};

struct RouterOutput {
    InputContext              context{InputContext::Gameplay};
    bool                      shift_active{false};
    BridgeIntent              bridge{};
    std::vector<InputCommand> commands;
};

class InputRouter {
public:
    void reset();

    RouterOutput tick(const ControllerSnapshot& ctrl, const WorldInputState& world,
                      const BodySlotFrame& body, double dt_s,
                      const InputRouterConfig& cfg = {});

private:
    struct StickEdge {
        int    dir{0}; // -1, 0, +1
        double hold_s{0.0};
        int    update(double val, double thresh, double repeat_s, double dt);
        void   reset() { dir = 0; hold_s = 0.0; }
    };

    void release_active_holds(std::vector<InputCommand>& cmds, Side dom);

    ControllerSnapshot prev_{};
    InputContext       prev_context_{InputContext::Gameplay};
    bool               grip_started_as_shift_{false};
    bool               grip_consumed_by_zone_[2]{false, false};
    bool               grip_carrying_[2]{false, false};
    bool               trigger_consumed_[2]{false, false};

    bool   shift_y_held_{false};
    bool   shift_y_long_fired_{false};
    double shift_y_hold_s_{0.0};

    bool   shift_rb_held_{false};
    bool   shift_rb_long_fired_{false};
    double shift_rb_hold_s_{0.0};
    bool   shift_rb_has_weapon_{false};

    bool   shift_rgrip_held_{false};
    bool   shift_rgrip_long_fired_{false};
    double shift_rgrip_hold_s_{0.0};

    bool   shift_lx_held_{false};
    bool   shift_lx_long_fired_{false};
    double shift_lx_hold_s_{0.0};
    bool   shift_lx_cable_{false};

    bool   chest_left_trig_held_{false};
    bool   chest_left_trig_long_fired_{false};
    double chest_left_trig_hold_s_{0.0};
    Side   chest_left_trig_side_{Side::Right};

    bool   back_right_hold_active_{false};
    bool   back_right_long_fired_{false};
    double back_right_hold_s_{0.0};
    Side   back_right_hold_side_{Side::Right};

    double clock_s_{0.0};
    double last_chest_left_grip_s_{-10.0};

    bool   inspect_held_{false};
    bool   interact_two_held_{false};
    bool   interact_two_triggered_{false};
    double interact_two_hold_s_{0.0};
    bool   ads_held_{false};
    bool   melee_held_{false};
    double melee_auto_release_s_{0.0};

    StickEdge stick_x_edge_[2]{};
    StickEdge stick_y_edge_[2]{};
};

} // namespace cvr::rig
