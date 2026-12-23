// CaretakerVR -- interaction driver. See interaction_driver.hpp.
#include "bind/interaction_driver.hpp"

#include <windows.h>

#include <cstdio>

#include "bind/arms.hpp"
#include "bind/ue.hpp"
#include "bind/uevr_host.hpp"
#include "bind/vr_actions.hpp"
#include "core/log.hpp"
#include "core/seh.hpp"
#include "math/mathx.hpp"
#include "rig/ik.hpp"

namespace cvr {

using namespace cvr::interaction;

namespace {
bool down(int vk) { return (::GetAsyncKeyState(vk) & 0x8000) != 0; }
const char* side_name(Side s) { return s == Side::Left ? "left" : "right"; }
int side_idx(Side s) { return s == Side::Left ? 0 : 1; }
} // namespace

void InteractionModule::apply_model_params() {
    Params p = model_.params();
    p.reach_m = cfg_.reach_m > 0.2 ? cfg_.reach_m : 2.0;
    model_.set_params(p);
}

void InteractionModule::apply_live_config(const InteractionConfig& cfg) {
    cfg_ = cfg;
    apply_model_params();
    if (!cfg_.redirect_pointer_in_vr && host_.source() == PoseSource::VR) {
        restore_pointer();
    }
}

void InteractionModule::release_trigger_action(int i) {
    switch (trig_act_[i]) {
        case TriggerAction::Widget:
            host_.invoke_input_action(L"OnPrimaryActionReleased");
            break;
        case TriggerAction::PointerInteract:
            host_.end_pointer_interact();
            break;
        case TriggerAction::DirectInteract:
            host_.end_player_interaction(static_cast<ue::UObject*>(held_target_comp_[i]));
            host_.invoke_input_action(L"OnInteractOneCompleted");
            break;
        case TriggerAction::Primary:
            host_.invoke_input_action(L"OnPrimaryActionReleased");
            break;
        case TriggerAction::Secondary:
            host_.invoke_input_action(L"OnSecondaryActionReleased");
            break;
        default:
            break;
    }
    trig_act_[i] = TriggerAction::None;
    held_target_comp_[i] = nullptr;
    hold_io_comp_[i] = nullptr;
    hold_part_id_[i] = 0;
    hold_elapsed_s_[i] = 0.0;
    hold_required_s_[i] = 0.0;
    interact_one_triggered_[i] = false;
}

void InteractionModule::restore_pointer() {
    auto* c = static_cast<ue::UObject*>(ptr_comp_);
    if (ptr_moved_ && ue::alive(c)) {
        if (ptr_have_orig_) ue::set_component_relative(c, ptr_orig_loc_, ptr_orig_rot_);
        if (ptr_have_source_) ue::write_byte(c, L"InteractionSource", ptr_orig_source_);
        if (ptr_have_debug_) ue::write_bool(c, L"bShowDebug", ptr_orig_show_debug_);
    }
    ptr_moved_ = false;
}

void InteractionModule::reset() {
    release_trigger_action(0);
    release_trigger_action(1);
    restore_pointer();
    ptr_comp_ = nullptr;
    ptr_have_orig_ = false;
    ptr_have_source_ = false;
    ptr_have_debug_ = false;
    menu_pulse_ticks_ = 0;
    model_.reset();
    body_tracker_.reset();
    router_.reset();
    apply_model_params();
    generation_ = 0;
    last_focus_[0] = last_focus_[1] = 0;
    focus_summary_[0] = focus_summary_[1] = "none";
    last_context_ = rig::InputContext::Gameplay;
    last_shift_active_ = false;
    last_zones_[0] = last_zones_[1] = rig::BodyZone::None;
    last_command_ = "none";
    grab_rot_offset_ = {};
    grab_dist_offset_cm_ = 12.0;
    was_grabbing_ = false;
    interact_one_triggered_[0] = interact_one_triggered_[1] = false;
    if (bridge_ != nullptr) bridge_->set_flags(0);
}

void InteractionModule::aim_widget_pointer(Side s) {
    ue::UObject* wi = host_.widget_interaction();
    if (!ue::alive(wi)) return;
    if (wi != ptr_comp_) {
        restore_pointer();
        ptr_comp_ = wi;
        ptr_have_orig_ = ue::read_relative(wi, ptr_orig_loc_, ptr_orig_rot_);
        ptr_have_source_ = ue::read_byte(wi, L"InteractionSource", ptr_orig_source_);
        ptr_have_debug_ = ue::has_property(wi, L"bShowDebug");
        if (ptr_have_debug_) ptr_orig_show_debug_ = ue::read_bool(wi, L"bShowDebug", false);
    }
    const HandPose h = host_.hand_aim(s);
    if (!h.valid) return;

    ue::write_byte(wi, L"InteractionSource", 0 /* EWidgetInteractionSource::World */);
    ue::write_bool(wi, L"bEnableHitTesting", true);
    ue::write_real(wi, L"InteractionDistance", cfg_.reach_m * 125.0);
    ue::write_bool(wi, L"bShowDebug", cfg_.show_hand_ray);

    if (ue::set_component_world(wi, h.pos, UevrHost::hand_rotator(h))) {
        ptr_moved_ = true;
        active_pointer_hand_ = s;
    }
}

void InteractionModule::update_pointer_redirect(const bool trig_held[2]) {
    ue::UObject* wi = host_.widget_interaction();
    if (wi != ptr_comp_) {
        restore_pointer();
        ptr_comp_ = wi;
        ptr_have_orig_ = ue::alive(wi) && ue::read_relative(wi, ptr_orig_loc_, ptr_orig_rot_);
        ptr_have_source_ = ue::alive(wi) && ue::read_byte(wi, L"InteractionSource", ptr_orig_source_);
        ptr_have_debug_ = ue::alive(wi) && ue::has_property(wi, L"bShowDebug");
        if (ptr_have_debug_) ptr_orig_show_debug_ = ue::read_bool(wi, L"bShowDebug", false);
    }
    if (!ue::alive(wi)) return;

    const bool want = (host_.source() == PoseSource::VR && cfg_.redirect_pointer_in_vr) ||
                      (host_.source() == PoseSource::Sim && (cfg_.redirect_pointer_in_sim || ptr_sim_override_));
    if (!want) {
        if (ptr_moved_) restore_pointer();
        return;
    }

    Side chosen = active_pointer_hand_;
    if (trig_held[0] && !trig_held[1]) chosen = Side::Left;
    else if (trig_held[1] && !trig_held[0]) chosen = Side::Right;
    else {
        const FocusInfo& fl = model_.focus(Side::Left);
        const FocusInfo& fr = model_.focus(Side::Right);
        const bool bl = fl.active && fl.in_reach;
        const bool br = fr.active && fr.in_reach;
        if (bl && !br) chosen = Side::Left;
        else if (br && !bl) chosen = Side::Right;
        else if (bl && br) chosen = (fl.distance_m < fr.distance_m) ? Side::Left : Side::Right;
    }
    aim_widget_pointer(chosen);
}

void InteractionModule::update_bridge(bool vr_active, const rig::BridgeIntent& intent) {
    if (bridge_ == nullptr) return;
    uint32_t mask = 0;
    if (vr_active) {
        mask |= VrActionBridge::kActiveVrGameplay;
        if (intent.passthrough_all) {
            mask |= VrActionBridge::kPassThroughAll;
            bridge_->set_flags(mask);
            return;
        }
        if (host_.vr_camera_cfg().lock_right_stick_pitch) {
            mask |= VrActionBridge::kLockRightStickPitch;
        }
        if (cfg_.remap_actions) {
            mask |= VrActionBridge::kRemapEnabled;
            if (intent.suppress_raw_x)        mask |= VrActionBridge::kSuppressRawX;
            if (intent.suppress_raw_a_right)  mask |= VrActionBridge::kSuppressRawARight;
            if (intent.suppress_raw_b_right)  mask |= VrActionBridge::kSuppressRawBRight;
            if (intent.suppress_right_stick_x) mask |= VrActionBridge::kSuppressRightStickX;
            if (intent.suppress_stick_clicks) mask |= VrActionBridge::kSuppressStickClicks;

            for (int i = 0; i < 2; ++i) {
                switch (trig_act_[i]) {
                    case TriggerAction::Widget:
                    case TriggerAction::Primary:
                        mask |= VrActionBridge::kSynthPrimary;
                        break;
                    case TriggerAction::Secondary:
                        mask |= VrActionBridge::kSynthSecondary;
                        break;
                    case TriggerAction::DirectInteract:
                        mask |= VrActionBridge::kSynthInteract;
                        break;
                    default:
                        break;
                }
            }
            if (menu_pulse_ticks_ > 0) {
                mask |= VrActionBridge::kSynthMenu;
                --menu_pulse_ticks_;
            }
        }
    }
    bridge_->set_flags(mask);
}

void InteractionModule::handle_trigger_press(int i, bool is_holding) {
    const Side s = (i == 0) ? Side::Left : Side::Right;

    if (is_holding) {
        if (model_.state() == State::ReadyToConnect) {
            VerbArgs args;
            args.hand = s;
            args.target_actor = model_.ready_socket();
            host_.verb_invoke(Verb::Interact, args);
            host_.haptic(s, 0.45, 0.08);
        } else if (host_.verb_available(Verb::Throw)) {
            VerbArgs args;
            args.hand = s;
            if (host_.verb_invoke(Verb::Throw, args)) {
                host_.haptic(s, 0.40, 0.08);
            }
        }
        return;
    }

    const FocusInfo& f = model_.focus(s);
    ue::UObject* hit_comp = host_.last_hit_component(s);
    auto* hit_actor = reinterpret_cast<ue::UObject*>(static_cast<uintptr_t>(f.actor));

    // 1. Socket connect / disconnect.
    if (f.active && f.in_reach) {
        if (ue::UObject* sock = host_.find_socket_on_hit(hit_actor, hit_comp, f.point)) {
            if (host_.invoke_socket_action(sock)) {
                trig_act_[i] = TriggerAction::Socket;
                host_.haptic(s, 0.40, 0.08);
                return;
            }
        }
    }

    // 2. 3D UI widget click (aimed by THIS hand).
    aim_widget_pointer(s);
    if (host_.is_widget_hovered()) {
        host_.invoke_input_action(L"OnPrimaryActionPressed");
        trig_act_[i] = TriggerAction::Widget;
        host_.haptic(s, 0.30, 0.04);
        cvr::log::info("[vr-in] %s trigger -> Widget click", i ? "R" : "L");
        return;
    }

    // 3. Dropped pickup item.
    if (f.active && f.in_reach && host_.try_collect_actor(hit_actor)) {
        host_.haptic(s, 0.35, 0.06);
        return;
    }

    // 4. Direct InteractiveObjectComponent (doors, hatches, buttons, panels).
    if (f.active && f.in_reach) {
        const InteractiveHit ih = host_.find_interactive_on_hit(hit_actor, hit_comp, f.point);
        if (ih.valid()) {
            if (ih.hold_time_s <= 0.05) {
                host_.invoke_interactive_object(ih.comp, ih.part_id, 0);
                trig_act_[i] = TriggerAction::InteractiveDirect;
                host_.haptic(s, 0.35, 0.06);
            } else {
                hold_io_comp_[i] = ih.comp;
                hold_part_id_[i] = ih.part_id;
                hold_elapsed_s_[i] = 0.0;
                hold_required_s_[i] = ih.hold_time_s;
                trig_act_[i] = TriggerAction::InteractiveHold;
                host_.haptic(s, 0.18, 0.03);
                cvr::log::info("[vr-in] %s trigger -> InteractiveHold (%.2fs) on %s",
                               i ? "R" : "L", ih.hold_time_s, ue::short_name(ih.comp).c_str());
            }
            return;
        }
    }

    // 5. InteractiveDetectorPointerComponent hover fallback.
    if (f.active && f.in_reach && host_.has_pointer_hover() && host_.begin_pointer_interact(0)) {
        trig_act_[i] = TriggerAction::PointerInteract;
        host_.haptic(s, 0.30, 0.05);
        return;
    }

    // 6. Direct PlayerController + VoyageCharacterInputControlsComponent interact fallback.
    //    Only hijack when unarmed so holding a weapon/tool always fires/uses on Trigger.
    const bool has_equipped = (host_.active_equipped_actor() != nullptr);
    if (!has_equipped && f.active && f.in_reach) {
        host_.begin_player_interaction(hit_actor, hit_comp);
        host_.invoke_input_action(L"OnInteractOneStarted");
        held_target_comp_[i] = hit_comp;
        trig_act_[i] = TriggerAction::DirectInteract;
        interact_one_triggered_[i] = false;
        hold_elapsed_s_[i] = 0.0;
        host_.haptic(s, 0.30, 0.05);
        return;
    }

    // 7. Empty air / equipped tool or weapon.
    if (i == 1) {
        host_.invoke_input_action(L"OnPrimaryActionPressed");
        trig_act_[1] = TriggerAction::Primary;
    } else {
        host_.invoke_input_action(L"OnSecondaryActionPressed");
        trig_act_[0] = TriggerAction::Secondary;
    }
}

void InteractionModule::tick(float dt) {
    const PoseSource src = host_.source();
    // STRICT FLATSCREEN DORMANCY: touch nothing when no headset is active and sim is off.
    if (!host_.world_ready() || src == PoseSource::None) {
        if (trig_act_[0] != TriggerAction::None) release_trigger_action(0);
        if (trig_act_[1] != TriggerAction::None) release_trigger_action(1);
        if (ptr_moved_) restore_pointer();
        body_tracker_.reset();
        router_.reset();
        update_bridge(false, {});
        focus_summary_[0] = focus_summary_[1] = "none";
        last_context_ = rig::InputContext::Gameplay;
        last_shift_active_ = false;
        last_zones_[0] = last_zones_[1] = rig::BodyZone::None;
        return;
    }

    if (generation_ != host_.pawn_generation()) {
        release_trigger_action(0);
        release_trigger_action(1);
        restore_pointer();
        ptr_comp_ = nullptr;
        ptr_have_orig_ = false;
        ptr_have_source_ = false;
        ptr_have_debug_ = false;
        generation_ = host_.pawn_generation();
        model_.reset();
        body_tracker_.reset();
        router_.reset();
        apply_model_params();
        last_focus_[0] = last_focus_[1] = 0;
        focus_summary_[0] = focus_summary_[1] = "none";
        last_context_ = rig::InputContext::Gameplay;
        last_shift_active_ = false;
        last_zones_[0] = last_zones_[1] = rig::BodyZone::None;
        last_command_ = "none";
        cvr::log::info("[interact] model reset for new pawn; source=%s reach=%.1fm grab=%s interact=%s",
                       to_string(src), cfg_.reach_m,
                       host_.verb_available(Verb::Grab) ? "bound" : "off",
                       host_.verb_available(Verb::Interact) ? "bound" : "off");
    }

    const bool vr_active = (src == PoseSource::VR);
    const bool focused = ue::game_window_focused();
    const double step_dt = dt > 0.0f ? (double)dt : 1.0 / 90.0;

    FrameInput in;
    bool trig_held[2]{};
    rig::BridgeIntent bridge_intent{};

    if (!vr_active) {
        // Opt-in sim mode hotkeys only (never reached on stock flatscreen).
        if (cable_key_.fire(focused && down(VK_F7))) {
            host_.try_switch_preferred_cable();
        }
        if (ptr_key_.fire(focused && down(VK_F8))) {
            ptr_sim_override_ = !ptr_sim_override_;
            cvr::log::info("[interact] F8: WidgetInteractionComponent hand-redirect in sim=%s",
                           ptr_sim_override_ ? "on" : "off");
            if (!ptr_sim_override_) restore_pointer();
        }
        in.hands[1].grab_pressed    = grab_[1].fire(focused && down(VK_NUMPAD0));
        in.hands[1].release_pressed = release_[1].fire(focused && down(VK_DECIMAL));
        in.hands[1].connect_pressed = connect_.fire(focused && down(VK_NUMPAD1));
        in.hands[0].grab_pressed    = grab_[0].fire(focused && down(VK_DIVIDE));
        in.hands[0].release_pressed = release_[0].fire(focused && down(VK_MULTIPLY));
    } else {
        const VrButtons vb = host_.vr_buttons();
        rig::ControllerSnapshot ctrl;
        for (int i = 0; i < 2; ++i) {
            ctrl.grip[i]        = vb.grip[i];
            ctrl.trigger[i]     = vb.trigger[i];
            ctrl.a[i]           = vb.a[i];
            ctrl.b[i]           = vb.b[i];
            ctrl.stick_click[i] = vb.stick_click[i];
            ctrl.stick_x[i]     = vb.stick_x[i];
            ctrl.stick_y[i]     = vb.stick_y[i];
            trig_held[i]        = vb.trigger[i];
        }

        const bool is_holding = (model_.held_actor() != 0 || host_.is_game_grabbing());
        if (!is_holding && was_grabbing_) {
            grab_rot_offset_ = {};
            grab_dist_offset_cm_ = 12.0;
        }
        was_grabbing_ = is_holding;
        const bool has_eq = (host_.active_equipped_actor() != nullptr);

        rig::WorldInputState ws;
        ws.menu_or_radial_open     = host_.is_menu_or_radial_open();
        ws.in_vehicle              = host_.in_vehicle();
        ws.placement_active        = host_.is_placement_active();
        ws.is_grabbing             = is_holding;
        ws.can_stow_grabbed        = host_.can_stow_grabbed();
        ws.is_stowing              = host_.is_stowing();
        ws.has_equipped_weapon     = has_eq;
        ws.equipped_is_ballistic   = host_.is_equipped_ballistic();
        ws.ready_to_connect        = (model_.state() == State::ReadyToConnect);
        ws.widget_hovered          = host_.is_widget_hovered();
        ws.has_camera_widget_focus = host_.has_camera_widget_focus();
        ws.on_ladder               = host_.is_using_ladder();
        ws.is_swimming             = host_.is_swimming();
        ws.focusing_companion      = host_.is_focusing_companion(Side::Left) || host_.is_focusing_companion(Side::Right);
        ws.focusing_cable          = host_.is_focusing_cable(Side::Left) || host_.is_focusing_cable(Side::Right);
        for (int i = 0; i < 2; ++i) {
            const Side s = (i == 0) ? Side::Left : Side::Right;
            const FocusInfo& f = model_.focus(s);
            ws.has_closer_prop[i] = f.active && f.in_reach && f.distance_m < 0.30;
            ws.has_grabbable_focus[i] = f.active && f.in_reach && f.mass_kg > 0.0;
        }

        rig::BodySlotsConfig bcfg;
        bcfg.left_handed = cfg_.left_handed;
        rig::BodySlotSampleInput bin;
        bin.hmd = host_.hmd();
        bin.hands[0] = host_.hand(Side::Left);
        bin.hands[1] = host_.hand(Side::Right);
        bin.grip[0] = vb.grip[0];
        bin.grip[1] = vb.grip[1];
        bin.carrying = is_holding;
        bin.has_equipped_weapon = has_eq;
        bin.has_chest_socket_pos = host_.body_socket_world_pos(bin.chest_socket_world_pos);
        bin.dt_s = step_dt;

        const rig::BodySlotFrame bframe = body_tracker_.update(bin, bcfg);
        last_zones_[0] = bframe.zone[0];
        last_zones_[1] = bframe.zone[1];
        if (cfg_.diegetic_slots && !ws.menu_or_radial_open && !ws.in_vehicle) {
            for (int i = 0; i < 2; ++i) {
                if (bframe.zone_entered[i]) {
                    host_.haptic(i == 0 ? Side::Left : Side::Right,
                                 bframe.enter_haptic[i].amplitude,
                                 bframe.enter_haptic[i].duration_s);
                }
            }
        }

        rig::InputRouterConfig rcfg;
        rcfg.left_handed       = cfg_.left_handed;
        rcfg.diegetic_slots    = cfg_.diegetic_slots;
        rcfg.shift_chords      = cfg_.shift_chords;
        rcfg.physical_gestures = cfg_.physical_gestures;
        rcfg.physical_ads      = cfg_.physical_ads;

        const rig::RouterOutput ro = router_.tick(ctrl, ws, bframe, step_dt, rcfg);
        if (ro.context != last_context_) {
            cvr::log::info("[vr-in] context: %s -> %s (passthrough=%d)",
                           rig::to_string(last_context_), rig::to_string(ro.context),
                           (int)ro.bridge.passthrough_all);
            if (ro.context == rig::InputContext::MenuOrRadial ||
                ro.context == rig::InputContext::VehicleOrMount) {
                release_trigger_action(0);
                release_trigger_action(1);
            }
            last_context_ = ro.context;
        }
        last_shift_active_ = ro.shift_active;
        bridge_intent = ro.bridge;
        if (ro.bridge.pulse_back_menu) {
            menu_pulse_ticks_ = 4;
        }

        if (ro.context == rig::InputContext::Placement && cfg_.hand_aim_placement) {
            host_.steer_placement_aim(cfg_.left_handed ? Side::Left : Side::Right);
        }

        // Advance active hold-to-interact prompt on InteractiveObjectComponent & DirectInteract.
        for (int i = 0; i < 2; ++i) {
            const Side s = (i == 0) ? Side::Left : Side::Right;
            if (trig_act_[i] == TriggerAction::InteractiveHold && trig_held[i]) {
                hold_elapsed_s_[i] += step_dt;
                if (hold_elapsed_s_[i] >= hold_required_s_[i]) {
                    auto* io = static_cast<ue::UObject*>(hold_io_comp_[i]);
                    if (ue::alive(io)) {
                        host_.invoke_interactive_object(io, hold_part_id_[i], 0);
                        host_.haptic(s, 0.55, 0.10);
                    }
                    trig_act_[i] = TriggerAction::InteractiveDirect;
                    hold_io_comp_[i] = nullptr;
                } else {
                    const double pct = hold_required_s_[i] > 0.01 ? (hold_elapsed_s_[i] / hold_required_s_[i]) : 1.0;
                    host_.haptic(s, 0.12 + 0.25 * pct, 0.02);
                }
            } else if (trig_act_[i] == TriggerAction::DirectInteract && trig_held[i]) {
                hold_elapsed_s_[i] += step_dt;
                host_.invoke_input_action(L"OnInteractOneOngoing");
                if (!interact_one_triggered_[i] && hold_elapsed_s_[i] >= 0.50) {
                    host_.invoke_input_action(L"OnInteractOneTrigger");
                    interact_one_triggered_[i] = true;
                }
            }
        }

        // Dispatch every semantic command emitted by InputRouter.
        for (const rig::InputCommand& cmd : ro.commands) {
            const int ci = side_idx(cmd.side);
            if (cmd.kind != rig::CommandKind::GrabRotateH &&
                cmd.kind != rig::CommandKind::GrabRotateV) {
                last_command_ = rig::to_string(cmd.kind);
                if (cfg_.log_vr_buttons) {
                    cvr::log::info("[vr-in] [%s] %s (%s, arg=%d)",
                                   rig::to_string(ro.context), rig::to_string(cmd.kind),
                                   side_name(cmd.side), cmd.arg);
                }
            }

            switch (cmd.kind) {
                case rig::CommandKind::GrabPress:
                    in.hands[ci].grab_pressed = true;
                    last_grab_side_ = cmd.side;
                    break;
                case rig::CommandKind::GrabRelease:
                    in.hands[ci].release_pressed = true;
                    break;
                case rig::CommandKind::StowGrabbed:
                    if (host_.try_stow_grabbed()) host_.haptic(cmd.side, 0.55, 0.10);
                    break;
                case rig::CommandKind::UnstowToHands:
                    if (host_.try_unstow_to_hands()) host_.haptic(cmd.side, 0.50, 0.08);
                    break;
                case rig::CommandKind::ThrowOrPoke:
                    if (host_.verb_available(Verb::Throw)) {
                        VerbArgs args; args.hand = cmd.side;
                        if (host_.verb_invoke(Verb::Throw, args)) host_.haptic(cmd.side, 0.40, 0.08);
                    }
                    break;
                case rig::CommandKind::ConnectReadySocket: {
                    VerbArgs args;
                    args.hand = cmd.side;
                    args.target_actor = model_.ready_socket();
                    host_.verb_invoke(Verb::Interact, args);
                    host_.haptic(cmd.side, 0.45, 0.08);
                    break;
                }
                case rig::CommandKind::GrabRotateH:
                    grab_rot_offset_.yaw += cmd.value * 140.0 * step_dt;
                    host_.invoke_grab_rotate(cmd.value, 0.0);
                    break;
                case rig::CommandKind::GrabRotateV:
                    grab_rot_offset_.pitch = mathx::clampd(grab_rot_offset_.pitch + cmd.value * 100.0 * step_dt, -75.0, 75.0);
                    host_.invoke_grab_rotate(0.0, cmd.value);
                    break;
                case rig::CommandKind::GrabSlackInc:
                    grab_dist_offset_cm_ = mathx::clampd(grab_dist_offset_cm_ + 40.0 * step_dt, 6.0, 95.0);
                    host_.invoke_grab_slack(true);
                    break;
                case rig::CommandKind::GrabSlackDec:
                    grab_dist_offset_cm_ = mathx::clampd(grab_dist_offset_cm_ - 40.0 * step_dt, 6.0, 95.0);
                    host_.invoke_grab_slack(false);
                    break;
                case rig::CommandKind::TogglePrecisionPlacement:
                    host_.invoke_grab_placement_toggle();
                    host_.haptic(cmd.side, 0.28, 0.04);
                    break;
                case rig::CommandKind::CreateCableExtender:
                    host_.invoke_grab_cable_extender();
                    host_.haptic(cmd.side, 0.35, 0.06);
                    break;
                case rig::CommandKind::TriggerPress:
                    handle_trigger_press(ci, is_holding);
                    break;
                case rig::CommandKind::TriggerRelease:
                    release_trigger_action(ci);
                    break;
                case rig::CommandKind::InteractTwoStart:
                    host_.invoke_interact_two_phase(0, cmd.side);
                    host_.haptic(cmd.side, 0.30, 0.05);
                    break;
                case rig::CommandKind::InteractTwoOngoing:
                    host_.invoke_interact_two_phase(1, cmd.side);
                    break;
                case rig::CommandKind::InteractTwoTrigger:
                    host_.invoke_interact_two_phase(2, cmd.side);
                    host_.haptic(cmd.side, 0.45, 0.07);
                    break;
                case rig::CommandKind::InteractTwoComplete:
                    host_.invoke_interact_two_phase(3, cmd.side);
                    break;
                case rig::CommandKind::InteractTwoCancel:
                    host_.invoke_interact_two_phase(4, cmd.side);
                    break;
                case rig::CommandKind::LootAllOrInteractThree:
                    host_.invoke_loot_all();
                    host_.haptic(cmd.side, 0.38, 0.06);
                    break;
                case rig::CommandKind::HolsterSlot:
                    host_.invoke_holster_slot(cmd.arg);
                    host_.haptic(cmd.side, 0.32, 0.05);
                    break;
                case rig::CommandKind::HolsterTogglePrimary:
                    host_.invoke_holster_toggle_primary();
                    host_.haptic(cmd.side, 0.38, 0.06);
                    break;
                case rig::CommandKind::HolsterNext:
                    host_.invoke_holster_cycle(true);
                    host_.haptic(cmd.side, 0.22, 0.03);
                    break;
                case rig::CommandKind::HolsterPrev:
                    host_.invoke_holster_cycle(false);
                    host_.haptic(cmd.side, 0.22, 0.03);
                    break;
                case rig::CommandKind::UnHolster:
                    host_.invoke_unholster();
                    host_.haptic(cmd.side, 0.30, 0.05);
                    break;
                case rig::CommandKind::ActionBarSlot:
                    host_.invoke_action_bar_slot(cmd.arg);
                    break;
                case rig::CommandKind::ActionBarNext:
                    host_.invoke_action_bar_cycle(true);
                    host_.haptic(cmd.side, 0.20, 0.03);
                    break;
                case rig::CommandKind::ActionBarPrev:
                    host_.invoke_action_bar_cycle(false);
                    host_.haptic(cmd.side, 0.20, 0.03);
                    break;
                case rig::CommandKind::ActionBarActivateCurrent:
                    host_.invoke_action_bar_activate_current();
                    host_.haptic(cmd.side, 0.32, 0.05);
                    break;
                case rig::CommandKind::ChestCablePull:
                    host_.try_switch_preferred_cable();
                    host_.invoke_socket_action(host_.electric_socket());
                    host_.haptic(cmd.side, 0.45, 0.10);
                    break;
                case rig::CommandKind::SwitchPreferredCable:
                    host_.try_switch_preferred_cable();
                    host_.haptic(cmd.side, 0.28, 0.04);
                    break;
                case rig::CommandKind::CableMountToggle:
                    host_.invoke_cable_mount_toggle(cmd.side);
                    host_.haptic(cmd.side, 0.34, 0.06);
                    break;
                case rig::CommandKind::EquipmentCableToggle:
                    host_.invoke_equipment_cable_toggle();
                    host_.haptic(cmd.side, 0.30, 0.05);
                    break;
                case rig::CommandKind::EquipmentInteract:
                    host_.invoke_equipment_interact();
                    host_.haptic(cmd.side, 0.30, 0.05);
                    break;
                case rig::CommandKind::CassettePlayPause:
                    host_.invoke_cassette(0);
                    host_.haptic(cmd.side, 0.22, 0.03);
                    break;
                case rig::CommandKind::CassetteNext:
                    host_.invoke_cassette(1);
                    host_.haptic(cmd.side, 0.24, 0.03);
                    break;
                case rig::CommandKind::CassettePrev:
                    host_.invoke_cassette(2);
                    host_.haptic(cmd.side, 0.24, 0.03);
                    break;
                case rig::CommandKind::CassetteMute:
                    host_.invoke_cassette(3);
                    host_.haptic(cmd.side, 0.22, 0.03);
                    break;
                case rig::CommandKind::Reload:
                    host_.invoke_reload();
                    host_.haptic(cmd.side, 0.36, 0.06);
                    break;
                case rig::CommandKind::SwitchAmmoOrMode:
                    host_.invoke_switch_ammo_or_mode();
                    host_.haptic(cmd.side, 0.28, 0.04);
                    break;
                case rig::CommandKind::InspectStart:
                    host_.invoke_inspect(true);
                    break;
                case rig::CommandKind::InspectRelease:
                    host_.invoke_inspect(false);
                    break;
                case rig::CommandKind::AdsStart:
                    host_.invoke_ads(true);
                    break;
                case rig::CommandKind::AdsRelease:
                    host_.invoke_ads(false);
                    break;
                case rig::CommandKind::ZoomToggle:
                    host_.invoke_zoom_toggle();
                    host_.haptic(cmd.side, 0.22, 0.03);
                    break;
                case rig::CommandKind::ToggleCameraView:
                    host_.invoke_toggle_camera_view();
                    host_.haptic(cmd.side, 0.26, 0.04);
                    break;
                case rig::CommandKind::MeleeKickStart:
                    host_.invoke_melee_kick(true);
                    host_.haptic(cmd.side, 0.45, 0.08);
                    break;
                case rig::CommandKind::MeleeKickRelease:
                    host_.invoke_melee_kick(false);
                    break;
                case rig::CommandKind::DropHeldItem:
                    host_.invoke_drop();
                    host_.haptic(cmd.side, 0.32, 0.05);
                    break;
                case rig::CommandKind::DropStowed:
                    host_.invoke_drop_stowed();
                    host_.haptic(cmd.side, 0.40, 0.07);
                    break;
                case rig::CommandKind::ThrowItem:
                    host_.invoke_throw_item();
                    host_.haptic(cmd.side, 0.38, 0.06);
                    break;
                case rig::CommandKind::CameraReset:
                    host_.invoke_camera_reset();
                    break;
                case rig::CommandKind::ToggleCentralMenu:
                    if (!host_.invoke_controller_menu(L"PlayerMenu")) {
                        menu_pulse_ticks_ = 4;
                    }
                    break;
                case rig::CommandKind::ToggleBuildMenu:
                    host_.invoke_controller_menu(L"BuildMenu");
                    break;
                case rig::CommandKind::ToggleToolsMenu:
                case rig::CommandKind::OpenWristRadial:
                    host_.invoke_controller_menu(L"ToolsMenu");
                    host_.haptic(cmd.side, 0.26, 0.04);
                    break;
                case rig::CommandKind::TogglePauseMenu:
                    host_.invoke_controller_menu(L"PauseMenu");
                    break;
                case rig::CommandKind::OpenMacroRadial:
                    host_.invoke_macro_radial();
                    host_.haptic(cmd.side, 0.32, 0.05);
                    break;
                case rig::CommandKind::OpenTrackingMenu:
                    host_.invoke_controller_menu(L"TrackingMenu");
                    host_.haptic(cmd.side, 0.24, 0.04);
                    break;
                case rig::CommandKind::OpenEquipmentMenu:
                    host_.invoke_controller_menu(L"EquipmentMenu");
                    host_.haptic(cmd.side, 0.28, 0.05);
                    break;
                case rig::CommandKind::OpenCompanionRadial:
                    host_.invoke_companion_radial(cmd.side);
                    host_.haptic(cmd.side, 0.28, 0.05);
                    break;
                case rig::CommandKind::WidgetScroll:
                    host_.invoke_widget_scroll(cmd.value);
                    break;
                case rig::CommandKind::WidgetSecondaryClick:
                    host_.invoke_widget_secondary_click();
                    host_.haptic(cmd.side, 0.26, 0.04);
                    break;
                case rig::CommandKind::ReleaseWidgetFocus:
                    host_.invoke_release_widget_focus();
                    break;
                case rig::CommandKind::ExitLadder:
                    host_.invoke_exit_ladder();
                    host_.haptic(cmd.side, 0.30, 0.05);
                    break;
                case rig::CommandKind::PlacementConfirm:
                    host_.invoke_placement_action(0);
                    host_.haptic(cmd.side, 0.36, 0.06);
                    break;
                case rig::CommandKind::PlacementCancel:
                    host_.invoke_placement_action(1);
                    break;
                case rig::CommandKind::PlacementRotate:
                    host_.invoke_placement_action(cmd.arg >= 0 ? 2 : 3);
                    host_.haptic(cmd.side, 0.16, 0.02);
                    break;
                case rig::CommandKind::PlacementCycleSnap:
                    host_.invoke_placement_action(4);
                    break;
                case rig::CommandKind::PlacementNextPiece:
                    host_.invoke_placement_action(5);
                    break;
                case rig::CommandKind::PlacementPrevPiece:
                    host_.invoke_placement_action(6);
                    break;
                case rig::CommandKind::PlacementPieceRadial:
                    host_.invoke_placement_action(7);
                    break;
                case rig::CommandKind::PlacementUndo:
                    host_.invoke_placement_action(8);
                    break;
                case rig::CommandKind::PlacementRemove:
                    host_.invoke_placement_action(9);
                    break;
                case rig::CommandKind::PlacementToggleStability:
                    host_.invoke_placement_action(10);
                    break;
                case rig::CommandKind::PlacementToggleRoom:
                    host_.invoke_placement_action(11);
                    break;
                case rig::CommandKind::TogglePoseableIk:
                    if (arms_ != nullptr) arms_->toggle_poseable_ik();
                    host_.haptic(Side::Left, 0.50, 0.08);
                    host_.haptic(Side::Right, 0.50, 0.08);
                    break;
                default:
                    break;
            }
        }
    }

    update_pointer_redirect(trig_held);

    const uint64_t held = model_.held_actor();
    if (held == 0) {
        in.held_actor_present = true;
    } else {
        in.held_actor_present = host_.is_game_grabbing() ||
                                ue::alive(reinterpret_cast<ue::UObject*>(static_cast<uintptr_t>(held)));
    }

    model_.tick(host_, in, step_dt);
    update_bridge(vr_active, bridge_intent);

    for (int i = 0; i < 2; ++i) {
        const Side s = i == 0 ? Side::Left : Side::Right;
        const FocusInfo& f = model_.focus(s);
        const uint64_t a = f.active ? f.actor : 0;
        if (a != last_focus_[i]) {
            last_focus_[i] = a;
            if (a != 0) {
                char buf[256];
                std::snprintf(buf, sizeof(buf), "%s (%.2fm%s)",
                              host_.describe(a).c_str(), f.distance_m,
                              f.in_reach ? "" : ", far");
                focus_summary_[i] = buf;
                if (vr_active && f.in_reach && last_context_ != rig::InputContext::MenuOrRadial &&
                    last_context_ != rig::InputContext::VehicleOrMount) {
                    host_.haptic(s, 0.15, 0.02);
                }
                cvr::log::info("[interact] %s hand focus: %s  d=%.2fm %s%s", side_name(s),
                               host_.describe(a).c_str(), f.distance_m,
                               f.in_reach ? "in-reach" : "out-of-reach",
                               f.mass_kg > 0 ? " (physics)" : "");
            } else {
                focus_summary_[i] = "none";
                cvr::log::info("[interact] %s hand focus: none", side_name(s));
            }
        }
    }

    for (const Event& e : model_.events()) {
        if (e.kind == EventKind::FocusGained || e.kind == EventKind::FocusLost) continue;
        cvr::log::info("[interact] event %s %s hand, actor %s, value %.2f", to_string(e.kind),
                       side_name(e.side), host_.describe(e.actor).c_str(), e.value);
    }
    for (const Action& a : model_.actions()) {
        VerbArgs args;
        args.hand = a.side;
        args.target_actor = a.actor;
        args.world_point = a.point;
        const bool done = a.rung == Rung::Verb && host_.verb_invoke(a.verb, args);
        cvr::log::info("[interact] action verb=%d rung=%s -> %s", (int)a.verb, to_string(a.rung),
                       done ? "invoked" : "not invoked");
    }
    for (const Haptic& h : model_.haptics()) host_.haptic(h.side, h.amplitude, h.seconds);

    const ObjectPose& op = model_.object();
    if (op.held && op.actor != 0 && host_.is_game_grabbing()) {
        host_.steer_grab_handle(op.pos, UevrHost::hand_rotator(HandPose{op.pos, op.rot, true}));
    }
}

void InteractionModule::post_tick() {
    if (!host_.world_ready() || host_.source() == PoseSource::None || !host_.is_game_grabbing()) return;
    cvr::seh::call([&] {
        try {
            Side grab_side = last_grab_side_;
            if (model_.gripping(Side::Left) && !model_.gripping(Side::Right)) grab_side = Side::Left;
            else if (model_.gripping(Side::Right) && !model_.gripping(Side::Left)) grab_side = Side::Right;
            const HandPose h = host_.hand(grab_side);
            if (!h.valid) return;
            const Vec3 palm_pos = h.pos + mathx::q_rotate(h.rot, Vec3{grab_dist_offset_cm_, 0.0, 0.0});
            const Rot  hold_rot = mathx::q_to_rot(mathx::q_mul(h.rot, mathx::q_from_rot(grab_rot_offset_)));
            host_.steer_grab_handle(palm_pos, hold_rot);
        } catch (...) {
        }
    });
}

diag::Status InteractionModule::pointer_status() const {
    if (!host_.world_ready()) return diag::Status::Unsupported;
    if (host_.interactive_pointer() == nullptr && host_.widget_interaction() == nullptr) {
        return diag::Status::Unsupported;
    }
    if (host_.source() == PoseSource::VR && cfg_.redirect_pointer_in_vr && host_.widget_interaction() != nullptr) {
        return diag::Status::Resolved;
    }
    return diag::Status::Degraded;
}

std::string InteractionModule::pointer_detail() const {
    if (!host_.world_ready()) return "world not ready";
    if (host_.interactive_pointer() == nullptr) return "InteractiveDetectorPointerComponent not found";
    if (ptr_moved_) {
        return std::string("WidgetInteractionComponent World-aimed by active ") +
               side_name(active_pointer_hand_) + " hand (ray=" + (cfg_.show_hand_ray ? "on" : "off") + ")";
    }
    if (host_.source() == PoseSource::None) {
        return "dormant (flatscreen mode -- zero interference)";
    }
    return "InteractiveDetectorPointerComponent bound; WidgetInteractionComponent hand-redirect off in sim (F8 toggles)";
}

diag::Status InteractionModule::interaction_status() const {
    if (!host_.world_ready()) return diag::Status::Unsupported;
    if (host_.verb_available(Verb::Grab) && host_.verb_available(Verb::Release) && host_.verb_available(Verb::Interact)) {
        return host_.source() == PoseSource::VR ? diag::Status::Resolved : diag::Status::Degraded;
    }
    return diag::Status::Degraded;
}

std::string InteractionModule::interaction_detail() const {
    if (!host_.world_ready()) return "world not ready";
    if (host_.source() == PoseSource::None) {
        return "dormant (no headset active -- flatscreen controls untouched)";
    }
    const bool verbs = host_.verb_available(Verb::Grab) && host_.verb_available(Verb::Release) &&
                       host_.verb_available(Verb::Interact);
    if (!verbs) return "partial verb binding; focus-only fallback active";
    if (host_.source() == PoseSource::VR) {
        return "v0.5.0 diegetic 8-zone + Shift chord + context-aware VR (menu/vehicle passthrough)";
    }
    return "model + verbs bound on simulated hands (opt-in sim mode)";
}

} // namespace cvr
