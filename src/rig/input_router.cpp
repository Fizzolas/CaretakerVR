// CaretakerVR -- pure-logic context-aware & chorded VR input router.
#include "input_router.hpp"

#include <cmath>

namespace cvr::rig {

namespace {

Side idx_side(int i) { return i == 0 ? Side::Left : Side::Right; }

void emit(std::vector<InputCommand>& out, CommandKind k, Side s = Side::Right,
          int arg = 0, double value = 0.0) {
    out.push_back(InputCommand{k, s, arg, value});
}

} // namespace

const char* to_string(InputContext c) {
    switch (c) {
        case InputContext::Gameplay:       return "gameplay";
        case InputContext::Carrying:       return "carrying";
        case InputContext::Placement:      return "placement";
        case InputContext::MenuOrRadial:   return "menu_or_radial";
        case InputContext::VehicleOrMount: return "vehicle_or_mount";
    }
    return "gameplay";
}

InputContext resolve_input_context(const WorldInputState& w) {
    if (w.menu_or_radial_open) return InputContext::MenuOrRadial;
    if (w.in_vehicle)          return InputContext::VehicleOrMount;
    if (w.placement_active)    return InputContext::Placement;
    if (w.is_grabbing)         return InputContext::Carrying;
    return InputContext::Gameplay;
}

const char* to_string(CommandKind k) {
    switch (k) {
        case CommandKind::None:                     return "none";
        case CommandKind::GrabPress:                return "grab_press";
        case CommandKind::GrabRelease:              return "grab_release";
        case CommandKind::StowGrabbed:              return "stow_grabbed";
        case CommandKind::UnstowToHands:            return "unstow_to_hands";
        case CommandKind::ThrowOrPoke:              return "throw_or_poke";
        case CommandKind::ConnectReadySocket:       return "connect_ready_socket";
        case CommandKind::GrabRotateH:              return "grab_rotate_h";
        case CommandKind::GrabRotateV:              return "grab_rotate_v";
        case CommandKind::GrabSlackInc:             return "grab_slack_inc";
        case CommandKind::GrabSlackDec:             return "grab_slack_dec";
        case CommandKind::TogglePrecisionPlacement: return "toggle_precision_placement";
        case CommandKind::CreateCableExtender:      return "create_cable_extender";
        case CommandKind::TriggerPress:             return "trigger_press";
        case CommandKind::TriggerRelease:           return "trigger_release";
        case CommandKind::InteractTwoStart:         return "interact_two_start";
        case CommandKind::InteractTwoOngoing:       return "interact_two_ongoing";
        case CommandKind::InteractTwoTrigger:       return "interact_two_trigger";
        case CommandKind::InteractTwoComplete:      return "interact_two_complete";
        case CommandKind::InteractTwoCancel:        return "interact_two_cancel";
        case CommandKind::LootAllOrInteractThree:   return "loot_all_or_interact_three";
        case CommandKind::HolsterSlot:              return "holster_slot";
        case CommandKind::HolsterTogglePrimary:     return "holster_toggle_primary";
        case CommandKind::HolsterNext:              return "holster_next";
        case CommandKind::HolsterPrev:              return "holster_prev";
        case CommandKind::UnHolster:                return "unholster";
        case CommandKind::ActionBarSlot:            return "action_bar_slot";
        case CommandKind::ActionBarNext:            return "action_bar_next";
        case CommandKind::ActionBarPrev:            return "action_bar_prev";
        case CommandKind::ActionBarActivateCurrent: return "action_bar_activate_current";
        case CommandKind::ChestCablePull:           return "chest_cable_pull";
        case CommandKind::SwitchPreferredCable:     return "switch_preferred_cable";
        case CommandKind::CableMountToggle:         return "cable_mount_toggle";
        case CommandKind::EquipmentCableToggle:     return "equipment_cable_toggle";
        case CommandKind::EquipmentInteract:        return "equipment_interact";
        case CommandKind::CassettePlayPause:        return "cassette_play_pause";
        case CommandKind::CassetteNext:             return "cassette_next";
        case CommandKind::CassettePrev:             return "cassette_prev";
        case CommandKind::CassetteMute:             return "cassette_mute";
        case CommandKind::Reload:                   return "reload";
        case CommandKind::SwitchAmmoOrMode:         return "switch_ammo_or_mode";
        case CommandKind::InspectStart:             return "inspect_start";
        case CommandKind::InspectRelease:           return "inspect_release";
        case CommandKind::AdsStart:                 return "ads_start";
        case CommandKind::AdsRelease:               return "ads_release";
        case CommandKind::ZoomToggle:               return "zoom_toggle";
        case CommandKind::ToggleCameraView:         return "toggle_camera_view";
        case CommandKind::MeleeKickStart:           return "melee_kick_start";
        case CommandKind::MeleeKickRelease:         return "melee_kick_release";
        case CommandKind::DropHeldItem:             return "drop_held_item";
        case CommandKind::DropStowed:               return "drop_stowed";
        case CommandKind::ThrowItem:                return "throw_item";
        case CommandKind::CameraReset:              return "camera_reset";
        case CommandKind::ToggleCentralMenu:        return "toggle_central_menu";
        case CommandKind::ToggleBuildMenu:          return "toggle_build_menu";
        case CommandKind::ToggleToolsMenu:          return "toggle_tools_menu";
        case CommandKind::TogglePauseMenu:          return "toggle_pause_menu";
        case CommandKind::OpenWristRadial:          return "open_wrist_radial";
        case CommandKind::OpenMacroRadial:          return "open_macro_radial";
        case CommandKind::OpenTrackingMenu:         return "open_tracking_menu";
        case CommandKind::OpenEquipmentMenu:        return "open_equipment_menu";
        case CommandKind::OpenCompanionRadial:      return "open_companion_radial";
        case CommandKind::WidgetScroll:             return "widget_scroll";
        case CommandKind::WidgetSecondaryClick:     return "widget_secondary_click";
        case CommandKind::ReleaseWidgetFocus:       return "release_widget_focus";
        case CommandKind::ExitLadder:               return "exit_ladder";
        case CommandKind::PlacementConfirm:         return "placement_confirm";
        case CommandKind::PlacementCancel:          return "placement_cancel";
        case CommandKind::PlacementRotate:          return "placement_rotate";
        case CommandKind::PlacementCycleSnap:       return "placement_cycle_snap";
        case CommandKind::PlacementNextPiece:       return "placement_next_piece";
        case CommandKind::PlacementPrevPiece:       return "placement_prev_piece";
        case CommandKind::PlacementPieceRadial:     return "placement_piece_radial";
        case CommandKind::PlacementUndo:            return "placement_undo";
        case CommandKind::PlacementRemove:          return "placement_remove";
        case CommandKind::PlacementToggleStability: return "placement_toggle_stability";
        case CommandKind::PlacementToggleRoom:      return "placement_toggle_room";
        case CommandKind::TogglePoseableIk:         return "toggle_poseable_ik";
    }
    return "none";
}

int InputRouter::StickEdge::update(double val, double thresh, double repeat_s, double dt) {
    const int d = (val >= thresh) ? 1 : (val <= -thresh ? -1 : 0);
    if (d == 0) {
        dir = 0;
        hold_s = 0.0;
        return 0;
    }
    if (d != dir) {
        dir = d;
        hold_s = 0.0;
        return d;
    }
    if (repeat_s > 0.0) {
        hold_s += dt;
        if (hold_s >= repeat_s) {
            hold_s = 0.0;
            return d;
        }
    }
    return 0;
}

void InputRouter::reset() {
    prev_ = {};
    prev_context_ = InputContext::Gameplay;
    grip_started_as_shift_ = false;
    grip_consumed_by_zone_[0] = grip_consumed_by_zone_[1] = false;
    grip_carrying_[0] = grip_carrying_[1] = false;
    trigger_consumed_[0] = trigger_consumed_[1] = false;
    shift_y_held_ = false;
    shift_y_long_fired_ = false;
    shift_y_hold_s_ = 0.0;
    shift_rb_held_ = false;
    shift_rb_long_fired_ = false;
    shift_rb_hold_s_ = 0.0;
    shift_rb_has_weapon_ = false;
    shift_rgrip_held_ = false;
    shift_rgrip_long_fired_ = false;
    shift_rgrip_hold_s_ = 0.0;
    shift_lx_held_ = false;
    shift_lx_long_fired_ = false;
    shift_lx_hold_s_ = 0.0;
    shift_lx_cable_ = false;
    chest_left_trig_held_ = false;
    chest_left_trig_long_fired_ = false;
    chest_left_trig_hold_s_ = 0.0;
    chest_left_trig_side_ = Side::Right;
    back_right_hold_active_ = false;
    back_right_long_fired_ = false;
    back_right_hold_s_ = 0.0;
    back_right_hold_side_ = Side::Right;
    clock_s_ = 0.0;
    last_chest_left_grip_s_ = -10.0;
    inspect_held_ = false;
    interact_two_held_ = false;
    interact_two_triggered_ = false;
    interact_two_hold_s_ = 0.0;
    ads_held_ = false;
    melee_held_ = false;
    melee_auto_release_s_ = 0.0;
    stick_x_edge_[0].reset();
    stick_x_edge_[1].reset();
    stick_y_edge_[0].reset();
    stick_y_edge_[1].reset();
}

void InputRouter::release_active_holds(std::vector<InputCommand>& cmds, Side dom) {
    if (inspect_held_) {
        emit(cmds, CommandKind::InspectRelease, dom);
        inspect_held_ = false;
    }
    if (interact_two_held_) {
        emit(cmds, CommandKind::InteractTwoCancel, Side::Left);
        interact_two_held_ = false;
        interact_two_triggered_ = false;
        interact_two_hold_s_ = 0.0;
    }
    if (ads_held_) {
        emit(cmds, CommandKind::AdsRelease, dom);
        ads_held_ = false;
    }
    if (melee_held_) {
        emit(cmds, CommandKind::MeleeKickRelease, dom);
        melee_held_ = false;
        melee_auto_release_s_ = 0.0;
    }
    shift_y_held_ = shift_y_long_fired_ = false;
    shift_y_hold_s_ = 0.0;
    shift_rb_held_ = shift_rb_long_fired_ = false;
    shift_rb_hold_s_ = 0.0;
    shift_rgrip_held_ = shift_rgrip_long_fired_ = false;
    shift_rgrip_hold_s_ = 0.0;
    shift_lx_held_ = shift_lx_long_fired_ = false;
    shift_lx_hold_s_ = 0.0;
    chest_left_trig_held_ = chest_left_trig_long_fired_ = false;
    chest_left_trig_hold_s_ = 0.0;
    back_right_hold_active_ = back_right_long_fired_ = false;
    back_right_hold_s_ = 0.0;
}

RouterOutput InputRouter::tick(const ControllerSnapshot& ctrl, const WorldInputState& world,
                               const BodySlotFrame& body, double dt_s,
                               const InputRouterConfig& cfg) {
    RouterOutput out;
    const double dt = (std::isfinite(dt_s) && dt_s > 0.0 && dt_s <= 0.1) ? dt_s : (1.0 / 90.0);
    clock_s_ += dt;

    const int off = cfg.left_handed ? 1 : 0;
    const int dom = 1 - off;
    const Side dom_side = idx_side(dom);
    const Side off_side = idx_side(off);

    bool grip_rise[2]{}, grip_fall[2]{};
    bool trig_rise[2]{}, trig_fall[2]{};
    bool a_rise[2]{}, a_fall[2]{};
    bool b_rise[2]{}, b_fall[2]{};
    bool click_rise[2]{}, click_fall[2]{};
    for (int i = 0; i < 2; ++i) {
        grip_rise[i]  = ctrl.grip[i] && !prev_.grip[i];
        grip_fall[i]  = !ctrl.grip[i] && prev_.grip[i];
        trig_rise[i]  = ctrl.trigger[i] && !prev_.trigger[i];
        trig_fall[i]  = !ctrl.trigger[i] && prev_.trigger[i];
        a_rise[i]     = ctrl.a[i] && !prev_.a[i];
        a_fall[i]     = !ctrl.a[i] && prev_.a[i];
        b_rise[i]     = ctrl.b[i] && !prev_.b[i];
        b_fall[i]     = !ctrl.b[i] && prev_.b[i];
        click_rise[i] = ctrl.stick_click[i] && !prev_.stick_click[i];
        click_fall[i] = !ctrl.stick_click[i] && prev_.stick_click[i];
    }

    const InputContext ctx = resolve_input_context(world);
    out.context = ctx;

    // ------------------------------------------------------------------ Menu / Vehicle: 100% passthrough
    if (ctx == InputContext::MenuOrRadial || ctx == InputContext::VehicleOrMount) {
        if (prev_context_ != ctx) {
            release_active_holds(out.commands, dom_side);
            grip_started_as_shift_ = false;
            grip_consumed_by_zone_[0] = grip_consumed_by_zone_[1] = false;
            grip_carrying_[0] = grip_carrying_[1] = false;
            trigger_consumed_[0] = trigger_consumed_[1] = false;
            stick_x_edge_[0].reset();
            stick_x_edge_[1].reset();
            stick_y_edge_[0].reset();
            stick_y_edge_[1].reset();
        }
        out.bridge.passthrough_all = true;
        if (ctrl.grip[0] && ctrl.grip[1] && b_rise[0]) {
            emit(out.commands, CommandKind::TogglePoseableIk, Side::Left);
        }
        prev_context_ = ctx;
        prev_ = ctrl;
        return out;
    }

    // Track carrying hand ownership when entering/exiting Carrying.
    if (world.is_grabbing && prev_context_ != InputContext::Carrying) {
        if (ctrl.grip[dom]) grip_carrying_[dom] = true;
        else if (ctrl.grip[off]) grip_carrying_[off] = true;
    } else if (!world.is_grabbing) {
        grip_carrying_[0] = grip_carrying_[1] = false;
    }

    // Auto-release timed melee gesture pulse.
    if (melee_auto_release_s_ > 0.0) {
        melee_auto_release_s_ -= dt;
        if (melee_auto_release_s_ <= 0.0 && melee_held_) {
            emit(out.commands, CommandKind::MeleeKickRelease, dom_side);
            melee_held_ = false;
        }
    }

    // Latch Shift strictly when off-hand Grip starts empty-handed in neutral space
    // with NO grabbable focus on that hand and NOT on a ladder.
    if (grip_rise[off] && cfg.shift_chords &&
        (ctx == InputContext::Gameplay || ctx == InputContext::Placement) &&
        !world.is_grabbing && !world.on_ladder &&
        (!cfg.diegetic_slots || body.zone[off] == BodyZone::None) &&
        !world.has_closer_prop[off] && !world.has_grabbable_focus[off]) {
        grip_started_as_shift_ = true;
    }
    if (!ctrl.grip[off] || world.is_grabbing || world.on_ladder) {
        grip_started_as_shift_ = false;
    }
    const bool shift_active = cfg.shift_chords &&
                              (ctx == InputContext::Gameplay || ctx == InputContext::Placement) &&
                              !world.is_grabbing && !world.on_ladder &&
                              ctrl.grip[off] && grip_started_as_shift_;
    out.shift_active = shift_active;

    // Flush tap-only Shift holds if Shift ends before long press fires.
    if (!shift_active) {
        if (shift_y_held_) {
            if (!shift_y_long_fired_) emit(out.commands, CommandKind::ToggleBuildMenu, Side::Left);
            shift_y_held_ = shift_y_long_fired_ = false;
            shift_y_hold_s_ = 0.0;
        }
        if (shift_rb_held_) {
            if (!shift_rb_long_fired_) {
                emit(out.commands, shift_rb_has_weapon_ ? CommandKind::DropHeldItem : CommandKind::UnHolster, dom_side);
            }
            shift_rb_held_ = shift_rb_long_fired_ = false;
            shift_rb_hold_s_ = 0.0;
        }
        if (shift_rgrip_held_) {
            if (!shift_rgrip_long_fired_) emit(out.commands, CommandKind::ToggleToolsMenu, dom_side);
            shift_rgrip_held_ = shift_rgrip_long_fired_ = false;
            shift_rgrip_hold_s_ = 0.0;
        }
        if (shift_lx_held_) {
            if (!shift_lx_long_fired_) {
                emit(out.commands, shift_lx_cable_ ? CommandKind::EquipmentCableToggle : CommandKind::SwitchPreferredCable, Side::Left);
            }
            shift_lx_held_ = shift_lx_long_fired_ = false;
            shift_lx_hold_s_ = 0.0;
        }
    }

    // ------------------------------------------------------------------ Placement Context
    if (ctx == InputContext::Placement) {
        out.bridge.suppress_raw_x = true;
        out.bridge.suppress_raw_b_right = true;
        out.bridge.suppress_right_stick_x = true;

        if (!shift_active) {
            if (trig_rise[dom]) emit(out.commands, CommandKind::PlacementConfirm, dom_side);
            if (b_rise[1])      emit(out.commands, CommandKind::PlacementCancel, Side::Right);
            const int rx = stick_x_edge_[1].update(ctrl.stick_x[1], cfg.stick_edge_threshold, cfg.stick_repeat_s, dt);
            if (rx != 0)        emit(out.commands, CommandKind::PlacementRotate, Side::Right, rx);
            if (a_rise[0])      emit(out.commands, CommandKind::PlacementCycleSnap, Side::Left);
            if (b_rise[0])      emit(out.commands, CommandKind::PlacementPieceRadial, Side::Left);
        } else {
            out.bridge.suppress_raw_a_right = true;
            const int rx = stick_x_edge_[1].update(ctrl.stick_x[1], cfg.stick_edge_threshold, cfg.stick_repeat_s, dt);
            if (rx < 0)    emit(out.commands, CommandKind::PlacementPrevPiece, Side::Right, -1);
            if (rx > 0)    emit(out.commands, CommandKind::PlacementNextPiece, Side::Right, 1);
            if (b_rise[1]) emit(out.commands, CommandKind::PlacementUndo, Side::Right);
            if (a_rise[1]) emit(out.commands, CommandKind::PlacementToggleStability, Side::Right);
            if (a_rise[0]) emit(out.commands, CommandKind::PlacementRemove, Side::Left);
            if (b_rise[0]) emit(out.commands, CommandKind::PlacementToggleRoom, Side::Left);
            if (ctrl.grip[dom] && b_rise[0]) emit(out.commands, CommandKind::TogglePoseableIk, Side::Left);
        }

        prev_context_ = ctx;
        prev_ = ctrl;
        return out;
    }

    // ------------------------------------------------------------------ Carrying Context
    if (ctx == InputContext::Carrying) {
        out.bridge.suppress_raw_x = true;

        const bool stick_rot = (std::fabs(ctrl.stick_x[1]) > 0.35 || std::fabs(ctrl.stick_y[1]) > 0.35);
        if (stick_rot) {
            out.bridge.suppress_right_stick_x = true;
            if (ctrl.grip[off] && !grip_carrying_[off]) {
                if (ctrl.stick_y[1] > 0.35)       emit(out.commands, CommandKind::GrabSlackInc, off_side, 1, ctrl.stick_y[1]);
                else if (ctrl.stick_y[1] < -0.35) emit(out.commands, CommandKind::GrabSlackDec, off_side, -1, ctrl.stick_y[1]);
            } else {
                if (std::fabs(ctrl.stick_x[1]) > 0.35) emit(out.commands, CommandKind::GrabRotateH, Side::Right, 0, ctrl.stick_x[1]);
                if (std::fabs(ctrl.stick_y[1]) > 0.35) emit(out.commands, CommandKind::GrabRotateV, Side::Right, 0, ctrl.stick_y[1]);
            }
        }

        if (a_rise[0]) emit(out.commands, CommandKind::TogglePrecisionPlacement, Side::Left);
        if (b_rise[0]) {
            if (ctrl.grip[0] && ctrl.grip[1]) {
                emit(out.commands, CommandKind::TogglePoseableIk, Side::Left);
            } else {
                emit(out.commands, CommandKind::ToggleCentralMenu, Side::Left);
                out.bridge.pulse_back_menu = true;
            }
        }

        for (int i = 0; i < 2; ++i) {
            const Side s = idx_side(i);
            if (trig_rise[i]) {
                if (world.ready_to_connect) {
                    emit(out.commands, CommandKind::ConnectReadySocket, s);
                } else if (ctrl.grip[1 - i] && !grip_carrying_[1 - i]) {
                    emit(out.commands, CommandKind::CreateCableExtender, s);
                } else {
                    emit(out.commands, CommandKind::ThrowOrPoke, s);
                }
            }
            if (grip_fall[i]) {
                const bool in_back = (body.zone[i] == BodyZone::BackRight || body.zone[i] == BodyZone::BackLeft);
                if (cfg.diegetic_slots && world.can_stow_grabbed && in_back) {
                    emit(out.commands, CommandKind::StowGrabbed, s);
                } else if (cfg.physical_gestures && body.throw_release[i]) {
                    emit(out.commands, CommandKind::ThrowOrPoke, s);
                    emit(out.commands, CommandKind::GrabRelease, s);
                } else {
                    emit(out.commands, CommandKind::GrabRelease, s);
                }
            }
        }

        prev_context_ = ctx;
        prev_ = ctrl;
        return out;
    }

    // ------------------------------------------------------------------ Shift Chord Layer (Gameplay)
    if (shift_active) {
        out.bridge.suppress_raw_x = true;
        out.bridge.suppress_raw_a_right = true;
        out.bridge.suppress_raw_b_right = true;
        out.bridge.suppress_right_stick_x = true;
        out.bridge.suppress_stick_clicks = true;

        // Dom trigger: Reload if ballistic/unarmed, ThrowItem if non-ballistic equipped tool/weapon.
        if (trig_rise[dom]) {
            if (world.has_equipped_weapon && !world.equipped_is_ballistic) {
                emit(out.commands, CommandKind::ThrowItem, dom_side);
            } else {
                emit(out.commands, CommandKind::Reload, dom_side);
            }
        }
        if (trig_rise[off]) {
            if (world.has_equipped_weapon && world.focusing_cable) {
                emit(out.commands, CommandKind::EquipmentCableToggle, off_side);
            } else {
                emit(out.commands, CommandKind::SwitchAmmoOrMode, off_side);
            }
        }

        if (a_rise[1]) {
            emit(out.commands, CommandKind::InspectStart, dom_side);
            inspect_held_ = true;
        }
        if (a_fall[1] && inspect_held_) {
            emit(out.commands, CommandKind::InspectRelease, dom_side);
            inspect_held_ = false;
        }

        // Right B: short tap -> DropHeldItem / UnHolster; long hold -> DropStowed.
        if (b_rise[1]) {
            shift_rb_held_ = true;
            shift_rb_long_fired_ = false;
            shift_rb_hold_s_ = 0.0;
            shift_rb_has_weapon_ = world.has_equipped_weapon;
        }
        if (shift_rb_held_ && ctrl.b[1]) {
            shift_rb_hold_s_ += dt;
            if (!shift_rb_long_fired_ && shift_rb_hold_s_ >= cfg.long_press_s) {
                emit(out.commands, CommandKind::DropStowed, dom_side);
                shift_rb_long_fired_ = true;
            }
        }
        if (b_fall[1] && shift_rb_held_) {
            if (!shift_rb_long_fired_) {
                emit(out.commands, shift_rb_has_weapon_ ? CommandKind::DropHeldItem : CommandKind::UnHolster, dom_side);
            }
            shift_rb_held_ = shift_rb_long_fired_ = false;
            shift_rb_hold_s_ = 0.0;
        }

        // Left X: short tap -> SwitchPreferredCable / EquipmentCableToggle; long hold -> LootAllOrInteractThree.
        if (a_rise[0]) {
            shift_lx_held_ = true;
            shift_lx_long_fired_ = false;
            shift_lx_hold_s_ = 0.0;
            shift_lx_cable_ = world.focusing_cable;
        }
        if (shift_lx_held_ && ctrl.a[0]) {
            shift_lx_hold_s_ += dt;
            if (!shift_lx_long_fired_ && shift_lx_hold_s_ >= cfg.long_press_s) {
                emit(out.commands, CommandKind::LootAllOrInteractThree, Side::Left);
                shift_lx_long_fired_ = true;
            }
        }
        if (a_fall[0] && shift_lx_held_) {
            if (!shift_lx_long_fired_) {
                emit(out.commands, shift_lx_cable_ ? CommandKind::EquipmentCableToggle : CommandKind::SwitchPreferredCable, Side::Left);
            }
            shift_lx_held_ = shift_lx_long_fired_ = false;
            shift_lx_hold_s_ = 0.0;
        }

        // Left Y: with dom grip -> TogglePoseableIk; short tap -> BuildMenu; long hold -> PauseMenu.
        if (b_rise[0] && ctrl.grip[dom]) {
            emit(out.commands, CommandKind::TogglePoseableIk, Side::Left);
            shift_y_held_ = false;
            shift_y_long_fired_ = true;
            shift_rgrip_held_ = false;
            shift_rgrip_long_fired_ = true;
        } else if (b_rise[0]) {
            shift_y_held_ = true;
            shift_y_long_fired_ = false;
            shift_y_hold_s_ = 0.0;
        }
        if (shift_y_held_ && ctrl.b[0]) {
            shift_y_hold_s_ += dt;
            if (!shift_y_long_fired_ && shift_y_hold_s_ >= cfg.long_press_s) {
                emit(out.commands, CommandKind::TogglePauseMenu, Side::Left);
                shift_y_long_fired_ = true;
            }
        }
        if (b_fall[0] && shift_y_held_) {
            if (!shift_y_long_fired_) emit(out.commands, CommandKind::ToggleBuildMenu, Side::Left);
            shift_y_held_ = shift_y_long_fired_ = false;
            shift_y_hold_s_ = 0.0;
        }

        // Right Grip (while Shift held, !ctrl.b[0]): short tap -> ToolsMenu; long hold -> OpenMacroRadial.
        if (grip_rise[dom] && !ctrl.b[0]) {
            shift_rgrip_held_ = true;
            shift_rgrip_long_fired_ = false;
            shift_rgrip_hold_s_ = 0.0;
        }
        if (shift_rgrip_held_ && ctrl.grip[dom] && !ctrl.b[0]) {
            shift_rgrip_hold_s_ += dt;
            if (!shift_rgrip_long_fired_ && shift_rgrip_hold_s_ >= cfg.long_press_s) {
                emit(out.commands, CommandKind::OpenMacroRadial, dom_side);
                shift_rgrip_long_fired_ = true;
            }
        }
        if (grip_fall[dom] && shift_rgrip_held_) {
            if (!shift_rgrip_long_fired_) emit(out.commands, CommandKind::ToggleToolsMenu, dom_side);
            shift_rgrip_held_ = shift_rgrip_long_fired_ = false;
            shift_rgrip_hold_s_ = 0.0;
        }

        const int rx = stick_x_edge_[1].update(ctrl.stick_x[1], cfg.stick_edge_threshold, cfg.stick_repeat_s, dt);
        if (rx < 0) emit(out.commands, CommandKind::HolsterPrev, Side::Right, -1);
        if (rx > 0) emit(out.commands, CommandKind::HolsterNext, Side::Right, 1);

        const int ry = stick_y_edge_[1].update(ctrl.stick_y[1], cfg.stick_edge_threshold, cfg.stick_repeat_s, dt);
        if (ry > 0) emit(out.commands, CommandKind::ActionBarNext, Side::Right, 1);
        if (ry < 0) emit(out.commands, CommandKind::ActionBarPrev, Side::Right, -1);

        if (click_rise[1] && !ctrl.stick_click[0]) {
            emit(out.commands, CommandKind::ActionBarActivateCurrent, Side::Right);
        }

        const int lx = stick_x_edge_[0].update(ctrl.stick_x[0], cfg.stick_edge_threshold, cfg.stick_repeat_s, dt);
        if (lx < 0) emit(out.commands, CommandKind::CassettePrev, Side::Left, -1);
        if (lx > 0) emit(out.commands, CommandKind::CassetteNext, Side::Left, 1);

        const int ly = stick_y_edge_[0].update(ctrl.stick_y[0], cfg.stick_edge_threshold, 0.0, dt);
        if (ly > 0) emit(out.commands, CommandKind::CassettePlayPause, Side::Left);
        if (ly < 0) emit(out.commands, CommandKind::CassetteMute, Side::Left);

        if (click_rise[0] && !ctrl.stick_click[1]) {
            emit(out.commands, CommandKind::MeleeKickStart, Side::Left);
            melee_held_ = true;
            melee_auto_release_s_ = 0.0;
        }
        if (click_fall[0] && melee_held_) {
            emit(out.commands, CommandKind::MeleeKickRelease, Side::Left);
            melee_held_ = false;
        }

        prev_context_ = ctx;
        prev_ = ctrl;
        return out;
    }

    // ------------------------------------------------------------------ Base Gameplay + Diegetic Slots
    if (a_fall[1] && inspect_held_) {
        emit(out.commands, CommandKind::InspectRelease, dom_side);
        inspect_held_ = false;
    }
    if (click_fall[0] && melee_held_) {
        emit(out.commands, CommandKind::MeleeKickRelease, Side::Left);
        melee_held_ = false;
    }

    // Ladder safety: B exits ladder cleanly; skip diegetic hijacks & grabs.
    if (world.on_ladder) {
        if (b_rise[1]) {
            out.bridge.suppress_raw_b_right = true;
            emit(out.commands, CommandKind::ExitLadder, Side::Right);
        }
        if (b_rise[0]) {
            emit(out.commands, CommandKind::ToggleCentralMenu, Side::Left);
            out.bridge.pulse_back_menu = true;
        }
        prev_context_ = ctx;
        prev_ = ctrl;
        return out;
    }

    // 3D world widget hovered: scroll, secondary click, release camera focus.
    if (world.widget_hovered) {
        if (std::fabs(ctrl.stick_y[1]) > 0.30) {
            emit(out.commands, CommandKind::WidgetScroll, Side::Right, 0, ctrl.stick_y[1]);
        }
        if (world.has_camera_widget_focus && b_rise[1]) {
            out.bridge.suppress_raw_b_right = true;
            emit(out.commands, CommandKind::ReleaseWidgetFocus, Side::Right);
        }
    }

    // Left X: widget secondary click / companion radial / cable mount / full InteractTwo lifecycle.
    out.bridge.suppress_raw_x = ctrl.a[0];
    if (a_rise[0]) {
        if (world.widget_hovered) {
            emit(out.commands, CommandKind::WidgetSecondaryClick, Side::Left);
        } else if (world.focusing_companion) {
            emit(out.commands, CommandKind::OpenCompanionRadial, Side::Left);
        } else if (world.focusing_cable) {
            emit(out.commands, CommandKind::CableMountToggle, Side::Left);
        } else {
            emit(out.commands, CommandKind::InteractTwoStart, Side::Left);
            interact_two_held_ = true;
            interact_two_triggered_ = false;
            interact_two_hold_s_ = 0.0;
        }
    }
    if (interact_two_held_ && ctrl.a[0]) {
        interact_two_hold_s_ += dt;
        emit(out.commands, CommandKind::InteractTwoOngoing, Side::Left, 0, interact_two_hold_s_);
        if (!interact_two_triggered_ && interact_two_hold_s_ >= cfg.interact_hold_s) {
            emit(out.commands, CommandKind::InteractTwoTrigger, Side::Left);
            interact_two_triggered_ = true;
        }
    }
    if (a_fall[0] && interact_two_held_) {
        emit(out.commands, CommandKind::InteractTwoComplete, Side::Left);
        interact_two_held_ = false;
        interact_two_triggered_ = false;
        interact_two_hold_s_ = 0.0;
    }

    if (b_rise[0]) {
        emit(out.commands, CommandKind::ToggleCentralMenu, Side::Left);
        out.bridge.pulse_back_menu = true;
    }
    if (click_rise[1] && !ctrl.stick_click[0]) {
        emit(out.commands, CommandKind::CameraReset, Side::Right);
    }

    // Update BackRight long-hold -> UnHolster.
    if (back_right_hold_active_) {
        const int bi = (back_right_hold_side_ == Side::Left) ? 0 : 1;
        if (ctrl.grip[bi] && body.zone[bi] == BodyZone::BackRight) {
            back_right_hold_s_ += dt;
            if (!back_right_long_fired_ && world.has_equipped_weapon && back_right_hold_s_ >= cfg.long_press_s) {
                emit(out.commands, CommandKind::UnHolster, back_right_hold_side_);
                back_right_long_fired_ = true;
            }
        } else {
            back_right_hold_active_ = back_right_long_fired_ = false;
            back_right_hold_s_ = 0.0;
        }
    }

    // Update ChestLeft trigger hold (short tap -> EquipmentInteract; long hold -> OpenEquipmentMenu).
    if (chest_left_trig_held_) {
        const int ci = (chest_left_trig_side_ == Side::Left) ? 0 : 1;
        if (ctrl.trigger[ci]) {
            chest_left_trig_hold_s_ += dt;
            if (!chest_left_trig_long_fired_ && chest_left_trig_hold_s_ >= cfg.long_press_s) {
                emit(out.commands, CommandKind::OpenEquipmentMenu, chest_left_trig_side_);
                chest_left_trig_long_fired_ = true;
            }
        } else {
            if (!chest_left_trig_long_fired_) {
                emit(out.commands, CommandKind::EquipmentInteract, chest_left_trig_side_);
            }
            chest_left_trig_held_ = chest_left_trig_long_fired_ = false;
            chest_left_trig_hold_s_ = 0.0;
        }
    }

    for (int i = 0; i < 2; ++i) {
        const Side s = idx_side(i);
        const BodyZone z = (cfg.diegetic_slots && !world.has_closer_prop[i]) ? body.zone[i] : BodyZone::None;

        if (grip_rise[i]) {
            grip_consumed_by_zone_[i] = false;
            bool consumed = false;
            if (z == BodyZone::BackRight) {
                emit(out.commands, CommandKind::HolsterTogglePrimary, s);
                back_right_hold_active_ = true;
                back_right_long_fired_ = false;
                back_right_hold_s_ = 0.0;
                back_right_hold_side_ = s;
                consumed = true;
            } else if (z == BodyZone::BackLeft) {
                if (world.is_stowing) emit(out.commands, CommandKind::UnstowToHands, s);
                else                  emit(out.commands, CommandKind::HolsterSlot, s, 1);
                consumed = true;
            } else if (z == BodyZone::HipRight) {
                emit(out.commands, CommandKind::HolsterSlot, s, 2);
                consumed = true;
            } else if (z == BodyZone::HipLeft) {
                emit(out.commands, CommandKind::HolsterSlot, s, 3);
                consumed = true;
            } else if (z == BodyZone::ChestCenter) {
                emit(out.commands, CommandKind::ChestCablePull, s);
                consumed = true;
            } else if (z == BodyZone::ChestLeft) {
                if ((clock_s_ - last_chest_left_grip_s_) <= cfg.double_tap_s) {
                    emit(out.commands, CommandKind::CassetteNext, s, 1);
                    last_chest_left_grip_s_ = -10.0;
                } else {
                    emit(out.commands, CommandKind::CassettePlayPause, s);
                    last_chest_left_grip_s_ = clock_s_;
                }
                consumed = true;
            } else if (z == BodyZone::TempleRight) {
                emit(out.commands, CommandKind::ToggleCameraView, s);
                consumed = true;
            } else if (z == BodyZone::WristLeft) {
                emit(out.commands, CommandKind::OpenTrackingMenu, s);
                consumed = true;
            }

            if (consumed) {
                grip_consumed_by_zone_[i] = true;
            } else {
                // Only emit GrabPress if not reserved as off-hand Shift modifier in empty space.
                const bool is_shift_latch = (i == off && grip_started_as_shift_);
                if (!is_shift_latch) {
                    emit(out.commands, CommandKind::GrabPress, s);
                }
            }
        }

        if (grip_fall[i]) {
            if (!grip_consumed_by_zone_[i]) {
                emit(out.commands, CommandKind::GrabRelease, s);
            }
            grip_consumed_by_zone_[i] = false;
        }

        if (trig_rise[i]) {
            trigger_consumed_[i] = false;
            bool consumed = false;
            if (z == BodyZone::HipRight) {
                emit(out.commands, CommandKind::HolsterNext, s, 1);
                consumed = true;
            } else if (z == BodyZone::HipLeft) {
                if (world.equipped_is_ballistic) {
                    if (ctrl.grip[1 - i]) emit(out.commands, CommandKind::SwitchAmmoOrMode, s);
                    else                   emit(out.commands, CommandKind::Reload, s);
                } else {
                    emit(out.commands, CommandKind::ActionBarNext, s, 1);
                }
                consumed = true;
            } else if (z == BodyZone::ChestLeft) {
                chest_left_trig_held_ = true;
                chest_left_trig_long_fired_ = false;
                chest_left_trig_hold_s_ = 0.0;
                chest_left_trig_side_ = s;
                consumed = true;
            } else if (z == BodyZone::TempleRight) {
                emit(out.commands, CommandKind::ZoomToggle, s);
                consumed = true;
            } else if (z == BodyZone::WristLeft) {
                emit(out.commands, CommandKind::OpenWristRadial, s);
                consumed = true;
            }

            if (consumed) {
                trigger_consumed_[i] = true;
            } else {
                emit(out.commands, CommandKind::TriggerPress, s);
            }
        }

        if (trig_fall[i]) {
            if (!trigger_consumed_[i]) {
                emit(out.commands, CommandKind::TriggerRelease, s);
            }
            trigger_consumed_[i] = false;
        }

        if (cfg.physical_gestures && body.melee_swing[i]) {
            emit(out.commands, CommandKind::MeleeKickStart, s);
            melee_held_ = true;
            melee_auto_release_s_ = 0.15;
        }
    }

    // Physical raise-to-eye ADS.
    if (cfg.physical_gestures && cfg.physical_ads && world.equipped_is_ballistic) {
        if (body.raise_ads_active && !ads_held_) {
            emit(out.commands, CommandKind::AdsStart, dom_side);
            ads_held_ = true;
        } else if (!body.raise_ads_active && ads_held_) {
            emit(out.commands, CommandKind::AdsRelease, dom_side);
            ads_held_ = false;
        }
    } else if (ads_held_) {
        emit(out.commands, CommandKind::AdsRelease, dom_side);
        ads_held_ = false;
    }

    prev_context_ = ctx;
    prev_ = ctrl;
    return out;
}

} // namespace cvr::rig
