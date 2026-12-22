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
    apply_model_params();
    generation_ = 0;
    last_focus_[0] = last_focus_[1] = 0;
    focus_summary_[0] = focus_summary_[1] = "none";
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

void InteractionModule::update_bridge(bool vr_active, bool suppress_raw_x) {
    if (bridge_ == nullptr) return;
    uint32_t mask = 0;
    if (vr_active) {
        mask |= VrActionBridge::kActiveVrGameplay;
        if (host_.vr_camera_cfg().lock_right_stick_pitch) {
            mask |= VrActionBridge::kLockRightStickPitch;
        }
        if (cfg_.remap_actions) {
            mask |= VrActionBridge::kRemapEnabled;
            if (suppress_raw_x) mask |= VrActionBridge::kSuppressRawX;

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

void InteractionModule::tick(float dt) {
    const PoseSource src = host_.source();
    // STRICT FLATSCREEN DORMANCY: touch nothing when no headset is active and sim is off.
    if (!host_.world_ready() || src == PoseSource::None) {
        if (trig_act_[0] != TriggerAction::None) release_trigger_action(0);
        if (trig_act_[1] != TriggerAction::None) release_trigger_action(1);
        if (ptr_moved_) restore_pointer();
        update_bridge(false, false);
        focus_summary_[0] = focus_summary_[1] = "none";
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
        apply_model_params();
        last_focus_[0] = last_focus_[1] = 0;
        focus_summary_[0] = focus_summary_[1] = "none";
        cvr::log::info("[interact] model reset for new pawn; source=%s reach=%.1fm grab=%s interact=%s",
                       to_string(src), cfg_.reach_m,
                       host_.verb_available(Verb::Grab) ? "bound" : "off",
                       host_.verb_available(Verb::Interact) ? "bound" : "off");
    }

    const bool vr_active = (src == PoseSource::VR);
    const bool focused = ue::game_window_focused();
    const double step_dt = dt > 0.0f ? (double)dt : 1.0 / 90.0;

    FrameInput in;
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
    }

    bool trig_held[2]{};
    bool trig_rise[2]{};
    bool trig_fall[2]{};
    bool suppress_raw_x = false;

    if (vr_active) {
        const VrButtons vb = host_.vr_buttons();
        suppress_raw_x = vb.a[0];
        for (int i = 0; i < 2; ++i) {
            const Side s = (i == 0) ? Side::Left : Side::Right;
            const bool g_prev = vr_grip_[i].prev;
            const bool g_rise = vb.grip[i] && !g_prev;
            const bool g_fall = !vb.grip[i] && g_prev;
            vr_grip_[i].prev = vb.grip[i];

            const bool t_prev = vr_trigger_[i].prev;
            trig_rise[i] = vb.trigger[i] && !t_prev;
            trig_fall[i] = !vb.trigger[i] && t_prev;
            vr_trigger_[i].prev = vb.trigger[i];
            trig_held[i] = vb.trigger[i];

            const bool a_rise = vr_a_[i].fire(vb.a[i]);
            const bool b_rise = vr_b_[i].fire(vb.b[i]);

            if (cfg_.log_vr_buttons) {
                if (g_rise) cvr::log::info("[vr-in] %s GRIP pressed", i ? "R" : "L");
                if (g_fall) cvr::log::info("[vr-in] %s GRIP released", i ? "R" : "L");
                if (trig_rise[i]) cvr::log::info("[vr-in] %s TRIGGER pressed", i ? "R" : "L");
                if (a_rise) cvr::log::info("[vr-in] %s A/X pressed", i ? "R" : "L");
                if (b_rise) cvr::log::info("[vr-in] %s B/Y pressed", i ? "R" : "L");
            }

            if (g_rise) {
                // Physical chest cable pull when hand grabs near ElectricSocket and no closer prop is focused.
                const FocusInfo& f = model_.focus(s);
                const bool closer_prop = f.active && f.in_reach && f.distance_m < 0.30;
                if (!closer_prop && host_.hand_near_body_socket(s, 28.0)) {
                    host_.try_switch_preferred_cable();
                    host_.invoke_socket_action(host_.electric_socket());
                    host_.haptic(s, 0.45, 0.10);
                    cvr::log::info("[vr-in] %s GRIP near chest ElectricSocket -> cable pull/switch", i ? "R" : "L");
                } else if (!closer_prop && !host_.is_game_grabbing() &&
                           rig::is_in_shoulder_stow_zone(host_.hmd(), host_.hand(s).pos) &&
                           host_.try_unstow_to_hands()) {
                    host_.haptic(s, 0.50, 0.08);
                    cvr::log::info("[vr-in] %s GRIP over shoulder -> UnstowToHands()", i ? "R" : "L");
                } else {
                    in.hands[i].grab_pressed = true;
                    last_grab_side_ = s;
                }
            }
            if (g_fall) {
                if (host_.is_game_grabbing() && host_.can_stow_grabbed() &&
                    rig::is_in_shoulder_stow_zone(host_.hmd(), host_.hand(s).pos) &&
                    host_.try_stow_grabbed()) {
                    host_.haptic(s, 0.55, 0.10);
                    cvr::log::info("[vr-in] %s GRIP released over shoulder -> StowGrabbed()", i ? "R" : "L");
                } else {
                    in.hands[i].release_pressed = true;
                }
            }
            if (i == 0 && a_rise) {
                host_.try_switch_preferred_cable();
            }
            if (i == 0 && b_rise) {
                if (vb.grip[0] && arms_ != nullptr) {
                    arms_->toggle_poseable_ik();
                    host_.haptic(Side::Left, 0.5, 0.08);
                    host_.haptic(Side::Right, 0.5, 0.08);
                } else {
                    menu_pulse_ticks_ = 4;
                }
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

    // Symmetric VR trigger press / hold / release -> native Voyage & PC actions.
    if (vr_active) {
        const bool is_holding = (model_.held_actor() != 0 || host_.is_game_grabbing());
        for (int i = 0; i < 2; ++i) {
            const Side s = (i == 0) ? Side::Left : Side::Right;

            // Advance active hold-to-interact prompt on InteractiveObjectComponent.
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
            }

            if (trig_fall[i]) {
                release_trigger_action(i);
            }
            if (!trig_rise[i]) continue;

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
                continue;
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
                        continue;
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
                continue;
            }

            // 3. Dropped pickup item.
            if (f.active && f.in_reach && host_.try_collect_actor(hit_actor)) {
                host_.haptic(s, 0.35, 0.06);
                continue;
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
                    continue;
                }
            }

            // 5. InteractiveDetectorPointerComponent hover fallback.
            if (f.active && f.in_reach && host_.has_pointer_hover() && host_.begin_pointer_interact(0)) {
                trig_act_[i] = TriggerAction::PointerInteract;
                host_.haptic(s, 0.30, 0.05);
                continue;
            }

            // 6. Direct PlayerController + VoyageCharacterInputControlsComponent interact fallback.
            if (f.active && f.in_reach) {
                host_.begin_player_interaction(hit_actor, hit_comp);
                host_.invoke_input_action(L"OnInteractOneStarted");
                held_target_comp_[i] = hit_comp;
                trig_act_[i] = TriggerAction::DirectInteract;
                host_.haptic(s, 0.30, 0.05);
                continue;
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
    }

    update_bridge(vr_active, suppress_raw_x);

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
                if (vr_active && f.in_reach) {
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
            const Vec3 palm_pos = h.pos + mathx::q_rotate(h.rot, Vec3{12.0, 0.0, 0.0});
            host_.steer_grab_handle(palm_pos, UevrHost::hand_rotator(h));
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
        return "native both-hand VR (InteractiveObject + InputControls + Socket + Widget + PhysicsGrabber)";
    }
    return "model + verbs bound on simulated hands (opt-in sim mode)";
}

} // namespace cvr
