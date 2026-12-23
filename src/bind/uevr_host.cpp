// CaretakerVR -- the real IHost. See uevr_host.hpp.
#include "bind/uevr_host.hpp"

#include <windows.h>

#include <cmath>
#include <cstdio>

#include "core/log.hpp"
#include "core/seh.hpp"
#include "math/mathx.hpp"

namespace cvr {

using namespace cvr::mathx;

const char* to_string(PoseSource s) {
    switch (s) {
        case PoseSource::Sim: return "sim";
        case PoseSource::VR:  return "vr";
        default:              return "none";
    }
}

UevrHost::UevrHost(SimHandsConfig sim, VrCameraConfig vr_cam) : sim_(sim), vr_cam_(vr_cam) {}

namespace {

bool key_down(int vk) { return (::GetAsyncKeyState(vk) & 0x8000) != 0; }

bool quat_nonzero(const UEVR_Quaternionf& q) {
    const double n2 = (double)q.x * q.x + (double)q.y * q.y + (double)q.z * q.z + (double)q.w * q.w;
    return std::isfinite(n2) && n2 > 1e-6;
}

bool safe_get_pose(UEVR_TrackedDeviceIndex id, ue::API::VR::Pose& out, int kind /*0=pose,1=grip,2=aim*/) {
    if (id < 0) return false;
    bool ok = false;
    cvr::seh::call([&] {
        try {
            if (kind == 1) out = ue::API::VR::get_grip_pose(id);
            else if (kind == 2) out = ue::API::VR::get_aim_pose(id);
            else out = ue::API::VR::get_pose(id);
            ok = quat_nonzero(out.rotation);
        } catch (...) {
            ok = false;
        }
    });
    return ok;
}

struct FindWndCtx {
    DWORD pid{0};
    HWND  hwnd{nullptr};
};

BOOL CALLBACK find_process_window_cb(HWND hwnd, LPARAM lp) {
    auto* ctx = reinterpret_cast<FindWndCtx*>(lp);
    DWORD wpid = 0;
    ::GetWindowThreadProcessId(hwnd, &wpid);
    if (wpid == ctx->pid && ::IsWindowVisible(hwnd) && ::GetWindow(hwnd, GW_OWNER) == nullptr) {
        ctx->hwnd = hwnd;
        return FALSE;
    }
    return TRUE;
}

HWND find_game_hwnd() {
    FindWndCtx ctx;
    ctx.pid = ::GetCurrentProcessId();
    ::EnumWindows(find_process_window_cb, reinterpret_cast<LPARAM>(&ctx));
    return ctx.hwnd;
}

} // namespace

bool UevrHost::uevr_gui_open() const {
    bool open = false;
    cvr::seh::call([&] {
        try {
            const auto* p = ue::API::get()->param();
            if (p && p->functions && p->functions->is_drawing_ui) {
                open = p->functions->is_drawing_ui();
            }
        } catch (...) {
            open = false;
        }
    });
    return open;
}

void UevrHost::set_virtual_hmd(const rig::VirtualHmdConfig& cfg) {
    const bool was = virtual_hmd_.active;
    virtual_hmd_ = cfg;
    if (cfg.active && !was) {
        virtual_elapsed_s_ = 0.0;
        cvr::log::info("[virtual-vr] Virtual HMD ENABLED (preset=%s, runtime-only)",
                       rig::to_string(cfg.preset));
    } else if (!cfg.active && was) {
        cvr::log::info("[virtual-vr] Virtual HMD DISABLED -> pulling back to flat");
    }
}

void UevrHost::enforce_uevr_gui_hidden() {
    if (!vr_cam_.hide_uevr_gui) return;

    if (!gui_cfg_applied_) {
        gui_cfg_applied_ = true;
        cvr::seh::call([&] {
            try {
                ue::API::VR::set_mod_value("FrameworkConfig_RememberMenuState", true);
                ue::API::VR::set_mod_value("FrameworkConfig_MenuOpen", false);
                ue::API::VR::set_mod_value("FrameworkConfig_AlwaysShowCursor", false);
            } catch (...) {
            }
        });
        cvr::log::info("[uevr-gui] suppressed UEVR overlay defaults (RememberMenuState=true, MenuOpen=false)");
    }

    // Only auto-dismiss during the startup window so users can still press Insert / L3+R3 later.
    if (gui_startup_ticks_ < 180) {
        ++gui_startup_ticks_;
        if (gui_startup_ticks_ >= 10 && gui_dismiss_attempts_ < 2 &&
            (gui_startup_ticks_ - gui_last_dismiss_tick_) >= 30 && uevr_gui_open()) {
            HWND hwnd = find_game_hwnd();
            if (hwnd != nullptr) {
                int menu_vk = VK_INSERT;
                cvr::seh::call([&] {
                    try {
                        const int v = ue::API::VR::get_mod_value<int>("FrameworkConfig_MenuKey");
                        if (v > 0 && v < 256) menu_vk = v;
                    } catch (...) {
                    }
                });
                ::PostMessageW(hwnd, WM_KEYDOWN, static_cast<WPARAM>(menu_vk), 0x00520001);
                ::PostMessageW(hwnd, WM_KEYUP,   static_cast<WPARAM>(menu_vk), 0xC0520001);
                gui_last_dismiss_tick_ = gui_startup_ticks_;
                ++gui_dismiss_attempts_;
                cvr::log::info("[uevr-gui] auto-dismissed UEVR overlay on startup (attempt %d, vk=%d)",
                               gui_dismiss_attempts_, menu_vk);
            }
        }
    }
}

void UevrHost::record_stereo_view(int view_index, float world_to_meters, const Vec3& pos, const Rot& rot) {
    if (view_index < 0 || view_index > 1) return;
    if (!is_finite(pos) || !is_finite(rot)) return;
    std::lock_guard<std::mutex> lock(stereo_mutex_);
    eye_pos_[view_index] = pos;
    eye_rot_[view_index] = rot;
    eye_valid_[view_index] = true;
    if (std::isfinite(world_to_meters) && world_to_meters > 1.0f && world_to_meters < 10000.0f) {
        stereo_w2m_ = world_to_meters;
    }
    ++stereo_seq_;
}

void UevrHost::bind_pawn_components() {
    grabber_ = nullptr;
    pointer_ = nullptr;
    widget_inter_ = nullptr;
    electric_socket_ = nullptr;
    input_controls_ = nullptr;
    weapon_holster_ = nullptr;
    equipment_comp_ = nullptr;
    action_bar_ = nullptr;
    placement_comp_ = nullptr;
    controller_input_controls_ = nullptr;
    melee_mesh_ = nullptr;
    last_hit_comp_ = {};

    if (!ue::alive(pawn_)) return;

    grabber_ = ue::component_named(pawn_, "PhysicsGrabber");
    pointer_ = ue::component_named(pawn_, "InteractiveDetectorPointerComponent");
    widget_inter_ = ue::component_named(pawn_, "WidgetInteractionComponent");
    electric_socket_ = ue::component_named(pawn_, "ElectricSocket");
    input_controls_ = ue::component_named(pawn_, "PlayerInputComponent");
    weapon_holster_ = ue::component_named(pawn_, "WeaponHolsterComponent");
    equipment_comp_ = ue::component_named(pawn_, "EquipmentComponent");
    if (!ue::alive(equipment_comp_) && ue::alive(pc_)) {
        ue::Call c(pc_, L"GetEquipmentComponent");
        if (c && c.invoke()) equipment_comp_ = c.get_obj();
    }
    if (ue::alive(pc_)) {
        ue::Call c(pc_, L"GetActionBarComponent");
        if (c && c.invoke()) action_bar_ = c.get_obj();
    }
    placement_comp_ = ue::component_named(pawn_, "LocationFabricatorPlacementComponent");
    controller_input_controls_ = ue::component_named(pawn_, "ActionInputControls");
    if (!ue::alive(controller_input_controls_) && ue::alive(pc_)) {
        controller_input_controls_ = ue::component_named(pc_, "ActionInputControls");
    }
    melee_mesh_ = ue::component_named(pawn_, "MeleeWeaponMesh");

    cvr::log::info("[host] components: PhysicsGrabber=%s InteractivePointer=%s WidgetInter=%s ElectricSocket=%s InputControls=%s Holster=%s Equip=%s ActionBar=%s Placement=%s CtrlInput=%s MeleeMesh=%s",
                   grabber_ ? "ok" : "missing",
                   pointer_ ? "ok" : "missing",
                   widget_inter_ ? "ok" : "missing",
                   electric_socket_ ? "ok" : "missing",
                   input_controls_ ? "ok" : "missing",
                   weapon_holster_ ? "ok" : "missing",
                   equipment_comp_ ? "ok" : "missing",
                   action_bar_ ? "ok" : "missing",
                   placement_comp_ ? "ok" : "missing",
                   controller_input_controls_ ? "ok" : "missing",
                   melee_mesh_ ? "ok" : "missing");
}

void UevrHost::refresh(double dt) {
    // Suppress UEVR ImGui overlay on startup (keeps the game's own Slate HUD enabled).
    enforce_uevr_gui_hidden();

    // Poll VR runtime state on tick 1 (even on main menu) so the no-HMD flatscreen
    // failsafe protects the desktop window immediately and smoothly pulls to flat
    // when a headset disconnects (edge-triggered, debounced by 30 ticks).
    bool physical_vr = false;
    bool rt_ready = false;
    bool hmd_on = false;
    bool is_oxr = false;
    bool is_ovr = false;
    cvr::seh::call([&] {
        try {
            rt_ready = ue::API::VR::is_runtime_ready();
            hmd_on = ue::API::VR::is_hmd_active();
            is_oxr = ue::API::VR::is_openxr();
            is_ovr = ue::API::VR::is_openvr();
            if (rt_ready && hmd_on) {
                physical_vr = true;
                if (is_oxr) runtime_name_ = "OpenXR";
                else if (is_ovr) runtime_name_ = "OpenVR";
                else runtime_name_ = "VR";
            }
        } catch (...) {
            physical_vr = false;
        }
    });
    runtime_ready_ = rt_ready;
    hmd_active_ = hmd_on;
    const int vr_bits = (rt_ready ? 1 : 0) | (hmd_on ? 2 : 0) | (is_oxr ? 4 : 0) | (is_ovr ? 8 : 0);
    if (vr_bits != last_vr_state_bits_) {
        last_vr_state_bits_ = vr_bits;
        cvr::log::info("[vr-state] ready=%d hmd=%d openxr=%d openvr=%d",
                       (int)rt_ready, (int)hmd_on, (int)is_oxr, (int)is_ovr);
    }

    const bool virtual_vr = virtual_hmd_.active;

    if (!physical_vr) {
        if (no_hmd_failsafe_applied_) {
            physical_vr_lost_ticks_ = 0;
        } else {
            // Immediate protection if OpenXR runtime is not ready at all;
            // debounce 30 ticks (~0.5 s) on mid-session HMD loss to avoid stutter.
            const bool need_immediate = !rt_ready;
            if (need_immediate || ++physical_vr_lost_ticks_ >= 30) {
                physical_vr_lost_ticks_ = 0;
                cvr::seh::call([&] {
                    try {
                        saved_desktop_rec_fix_ = ue::API::VR::get_mod_value<bool>("VR_DesktopRecordingFix_V2");
                        have_saved_desktop_rec_fix_ = true;
                    } catch (...) {
                        saved_desktop_rec_fix_ = false;
                        have_saved_desktop_rec_fix_ = false;
                    }
                    try {
                        ue::API::VR::set_mod_value("VR_2DScreenMode", true);
                        ue::API::VR::set_mod_value("VR_DesktopRecordingFix_V2", false);
                        ue::API::VR::set_mod_value("VR_EnableGUI", true);
                    } catch (...) {
                    }
                });
                no_hmd_failsafe_applied_ = true;
                cvr::log::info("[vr-failsafe] pulled to flat 2D screen mode (no physical HMD; zero stutter)");
            }
        }
    } else {
        physical_vr_lost_ticks_ = 0;
        if (no_hmd_failsafe_applied_) {
            cvr::seh::call([&] {
                try {
                    ue::API::VR::set_mod_value("VR_2DScreenMode", false);
                    if (have_saved_desktop_rec_fix_) {
                        ue::API::VR::set_mod_value("VR_DesktopRecordingFix_V2", saved_desktop_rec_fix_);
                    }
                } catch (...) {
                }
            });
            no_hmd_failsafe_applied_ = false;
            cvr::log::info("[vr-runtime] headset active -> stereo VR engaged");
        }
    }

    ue::UObject* pc = ue::player_controller();
    ue::UObject* raw_pawn = pc ? ue::pawn() : nullptr;
    ue::UObject* pawn = raw_pawn;

    // The main menu runs a placeholder pawn; nothing here should touch it.
    if (pawn != nullptr && ue::class_name(pawn).find("MenuPawn") != std::string::npos) {
        static ue::UObject* logged_menu = nullptr;
        if (logged_menu != pawn) {
            logged_menu = pawn;
            cvr::log::info("[host] on menu pawn: %s (waiting for gameplay pawn)", ue::full_name(pawn).c_str());
        }
        pawn = nullptr;
    }

    if (pawn == nullptr) {
        static int wait_log = 0;
        if (wait_log == 0 || wait_log == 300) {
            cvr::log::info("[host] waiting for pawn: pc=%s raw_pawn=%s",
                           pc ? ue::class_name(pc).c_str() : "<null>",
                           raw_pawn ? ue::class_name(raw_pawn).c_str() : "<null>");
        }
        if (wait_log < 301) ++wait_log;
    }

    const bool changed = (pawn != pawn_);
    pc_ = pc;
    pawn_ = pawn;
    if (changed) {
        ++generation_;
        cvr::log::info("[host] pawn changed: %s (generation %llu)",
                       pawn ? ue::full_name(pawn).c_str() : "<none>",
                       (unsigned long long)generation_);
        bind_pawn_components();
    }

    world_ready_ = false;
    if (pawn_ == nullptr) {
        source_ = PoseSource::None;
        hmd_ = {};
        hands_ = {};
        aim_hands_ = {};
        logged_vr_enter_ = false;
        runtime_state_ = (physical_vr || virtual_vr) ? "MENU_WAIT" : "DORMANT_MENU";
        return;
    }

    pawn_loc_ = ue::actor_location(pawn_);
    pawn_rot_ = ue::actor_rotation(pawn_);
    if (!ue::camera_pose(cam_loc_, cam_rot_)) {
        source_ = PoseSource::None;
        runtime_state_ = (physical_vr || virtual_vr) ? "MENU_WAIT" : "DORMANT_MENU";
        return;
    }
    world_ready_ = true;

    if (physical_vr) {
        runtime_state_ = "VR_ACTIVE";
        update_vr();
    } else if (virtual_vr) {
        runtime_state_ = "VIRTUAL_VR";
        update_virtual_vr(dt);
    } else {
        logged_vr_enter_ = false;
        camera_decoupled_applied_ = false;
        runtime_name_ = "none";
        stereo_active_ = false;
        if (sim_.enabled || sim_override_) {
            runtime_state_ = "SIM";
            update_sim(dt);
        } else {
            source_ = PoseSource::None;
            hmd_ = {};
            hands_ = {};
            aim_hands_ = {};
            runtime_state_ = no_hmd_failsafe_applied_ ? "FLAT_PULLBACK" : "DORMANT_FLAT";
        }
    }
}

void UevrHost::update_virtual_vr(double dt) {
    source_ = PoseSource::VR;
    runtime_name_ = "VirtualXR";
    stereo_active_ = false;
    world_to_meters_ = 100.0;
    virtual_elapsed_s_ += clampd(dt, 0.0, 0.1);

    if (vr_cam_.decouple_hand_from_camera && !camera_decoupled_applied_) {
        camera_decoupled_applied_ = true;
        cvr::log::info("[virtual-vr] camera decoupled (simulated VR mode; VR_2DScreenMode kept ON for crisp flat monitor)");
    }

    const rig::VirtualRigSample s = rig::sample_virtual_rig(cam_loc_, cam_rot_, virtual_hmd_, virtual_elapsed_s_);
    hmd_ = s.hmd;
    hands_[0] = s.hands[0];
    hands_[1] = s.hands[1];
    aim_hands_[0] = s.aim_hands[0];
    aim_hands_[1] = s.aim_hands[1];
}

void UevrHost::update_sim(double dt) {
    source_ = PoseSource::Sim;
    const Quat cam_q = q_from_rot(cam_rot_);
    hmd_ = HandPose{cam_loc_, cam_q, true};

    if (sim_.keys && ue::game_window_focused()) {
        const bool toggle = key_down(VK_NUMPAD5);
        if (toggle && !prev_toggle_) {
            active_sim_hand_ ^= 1;
            cvr::log::info("[sim] numpad now moves the %s hand", active_sim_hand_ ? "right" : "left");
        }
        prev_toggle_ = toggle;

        Vec3& off = active_sim_hand_ ? sim_.right_offset : sim_.left_offset;
        const double step = sim_.nudge_cm_per_s * clampd(dt, 0.0, 0.1);
        if (key_down(VK_NUMPAD8)) off.x += step;
        if (key_down(VK_NUMPAD2)) off.x -= step;
        if (key_down(VK_NUMPAD6)) off.y += step;
        if (key_down(VK_NUMPAD4)) off.y -= step;
        if (key_down(VK_NUMPAD9)) off.z += step;
        if (key_down(VK_NUMPAD3)) off.z -= step;
        if (key_down(VK_NUMPAD7)) {
            sim_.right_offset = SimHandsConfig{}.right_offset;
            sim_.left_offset = SimHandsConfig{}.left_offset;
        }
        off.x = clampd(off.x, 5.0, 90.0);
        off.y = clampd(off.y, -70.0, 70.0);
        off.z = clampd(off.z, -90.0, 40.0);
    }

    hands_[0] = HandPose{cam_loc_ + q_rotate(cam_q, sim_.left_offset), cam_q, true};
    hands_[1] = HandPose{cam_loc_ + q_rotate(cam_q, sim_.right_offset), cam_q, true};
    aim_hands_[0] = hands_[0];
    aim_hands_[1] = hands_[1];
}

void UevrHost::update_vr() {
    source_ = PoseSource::VR;
    using VR = ue::API::VR;

    if (vr_cam_.decouple_hand_from_camera && !camera_decoupled_applied_) {
        cvr::seh::call([&] {
            try {
                VR::set_aim_method(VR::AimMethod::GAME);
                VR::set_decoupled_pitch_enabled(true);
                VR::set_mod_value("VR_AimModifyPlayerControlRotation", false);
                VR::set_mod_value("VR_MovementOrientation", 1);
            } catch (...) {
            }
        });
        camera_decoupled_applied_ = true;
        cvr::log::info("[vr-camera] decoupled hand from camera: AimMethod=GAME AimModifyPCR=false DecoupledPitch=true MoveOrient=HEAD");
    }

    // 1. Anchor to the true rendered HMD pose from on_post_calculate_stereo_view_offset.
    // Averaging left (0) and right (1) eyes cancels IPD offset. Fall back to PCM only
    // before the first stereo callback arrives.
    Vec3 hmd_world_pos = cam_loc_;
    Quat hmd_world_q = q_from_rot(cam_rot_);
    double w2m = 100.0;
    bool have_stereo = false;
    {
        std::lock_guard<std::mutex> lock(stereo_mutex_);
        if (stereo_seq_ > 0 && eye_valid_[0]) {
            have_stereo = true;
            w2m = (stereo_w2m_ > 1.0f) ? static_cast<double>(stereo_w2m_) : 100.0;
            hmd_world_pos = eye_valid_[1] ? ((eye_pos_[0] + eye_pos_[1]) * 0.5) : eye_pos_[0];
            hmd_world_q = q_from_rot(eye_rot_[0]);
        }
    }
    stereo_active_ = have_stereo;
    world_to_meters_ = w2m;
    hmd_ = HandPose{hmd_world_pos, hmd_world_q, true};

    UEVR_TrackedDeviceIndex hmd_idx = -1, idx_l = -1, idx_r = -1;
    cvr::seh::call([&] {
        try {
            hmd_idx = VR::get_hmd_index();
            idx_l = VR::get_left_controller_index();
            idx_r = VR::get_right_controller_index();
        } catch (...) {
        }
    });

    VR::Pose hmd_pose{};
    if (!safe_get_pose(hmd_idx, hmd_pose, 0)) {
        hands_ = {};
        aim_hands_ = {};
        return;
    }

    const Vec3 hmd_track_ue = openxr_pos_to_ue(hmd_pose.position.x, hmd_pose.position.y, hmd_pose.position.z, w2m);
    const Quat hmd_track_q  = openxr_quat_to_ue(hmd_pose.rotation.x, hmd_pose.rotation.y, hmd_pose.rotation.z, hmd_pose.rotation.w);

    const UEVR_TrackedDeviceIndex ids[2]{idx_l, idx_r};
    Vec3 rel_dbg[2]{};
    for (int i = 0; i < 2; ++i) {
        VR::Pose grip{};
        const bool got_grip = safe_get_pose(ids[i], grip, 1) || safe_get_pose(ids[i], grip, 0);
        if (!got_grip) {
            hands_[i] = {};
            aim_hands_[i] = {};
            continue;
        }
        const Vec3 grip_ue = openxr_pos_to_ue(grip.position.x, grip.position.y, grip.position.z, w2m);
        const Quat grip_q  = openxr_quat_to_ue(grip.rotation.x, grip.rotation.y, grip.rotation.z, grip.rotation.w);
        rel_dbg[i] = grip_ue - hmd_track_ue;
        hands_[i] = anchor_vr_device(hmd_world_pos, hmd_world_q, hmd_track_ue, hmd_track_q, grip_ue, grip_q);

        VR::Pose aim{};
        if (safe_get_pose(ids[i], aim, 2)) {
            const Vec3 aim_ue = openxr_pos_to_ue(aim.position.x, aim.position.y, aim.position.z, w2m);
            const Quat aim_q  = openxr_quat_to_ue(aim.rotation.x, aim.rotation.y, aim.rotation.z, aim.rotation.w);
            aim_hands_[i] = anchor_vr_device(hmd_world_pos, hmd_world_q, hmd_track_ue, hmd_track_q, aim_ue, aim_q);
        } else {
            aim_hands_[i] = hands_[i];
        }
    }

    if (!logged_vr_enter_ || ++vr_log_tick_ >= 600) {
        logged_vr_enter_ = true;
        vr_log_tick_ = 0;
        const Rot hr = q_to_rot(hmd_world_q);
        cvr::log::info("[vr] runtime=%s stereo=%s hmd=%d L=%d R=%d w2m=%.1f "
                       "hmd_rot=(p%.0f,y%.0f,r%.0f) L_rel=(%.0f,%.0f,%.0f)cm R_rel=(%.0f,%.0f,%.0f)cm",
                       runtime_name_.c_str(), have_stereo ? "anchored" : "pcm-fallback",
                       (int)hmd_idx, (int)idx_l, (int)idx_r, w2m,
                       hr.pitch, hr.yaw, hr.roll,
                       rel_dbg[0].x, rel_dbg[0].y, rel_dbg[0].z,
                       rel_dbg[1].x, rel_dbg[1].y, rel_dbg[1].z);
    }
}

void UevrHost::ensure_action_handles() const {
    if (actions_init_ || source_ != PoseSource::VR) return;
    actions_init_ = true;
    cvr::seh::call([&] {
        try {
            using VR = ue::API::VR;
            h_grip_    = VR::get_action_handle("/actions/default/in/Grip");
            h_trigger_ = VR::get_action_handle("/actions/default/in/Trigger");
            h_a_left_  = VR::get_action_handle("/actions/default/in/AButtonLeft");
            h_b_left_  = VR::get_action_handle("/actions/default/in/BButtonLeft");
            h_a_right_     = VR::get_action_handle("/actions/default/in/AButtonRight");
            h_b_right_     = VR::get_action_handle("/actions/default/in/BButtonRight");
            h_stick_click_ = VR::get_action_handle("/actions/default/in/JoystickClick");
            cvr::log::info("[vr] actions resolved: grip=%s trigger=%s A(L/R)=%s/%s B(L/R)=%s/%s stick_click=%s",
                           h_grip_ ? "ok" : "null", h_trigger_ ? "ok" : "null",
                           h_a_left_ ? "ok" : "null", h_a_right_ ? "ok" : "null",
                           h_b_left_ ? "ok" : "null", h_b_right_ ? "ok" : "null",
                           h_stick_click_ ? "ok" : "null");
        } catch (...) {
            cvr::log::warn("[vr] failed to resolve OpenXR action handles");
        }
    });
}

VrButtons UevrHost::vr_buttons() const {
    VrButtons out;
    if (source_ != PoseSource::VR) return out;
    if (virtual_hmd_.active && !(runtime_ready_ && hmd_active_)) {
        for (int i = 0; i < 2; ++i) {
            out.grip[i] = virtual_hmd_.buttons.grip[i];
            out.trigger[i] = virtual_hmd_.buttons.trigger[i];
            out.a[i] = virtual_hmd_.buttons.a[i];
            out.b[i] = virtual_hmd_.buttons.b[i];
            out.stick_click[i] = virtual_hmd_.buttons.stick_click[i];
            out.stick_x[i] = virtual_hmd_.buttons.stick_x[i];
            out.stick_y[i] = virtual_hmd_.buttons.stick_y[i];
        }
        return out;
    }
    ensure_action_handles();
    cvr::seh::call([&] {
        try {
            using VR = ue::API::VR;
            const auto left_src  = VR::get_left_joystick_source();
            const auto right_src = VR::get_right_joystick_source();
            if (h_grip_) {
                out.grip[0] = VR::is_action_active(h_grip_, left_src);
                out.grip[1] = VR::is_action_active(h_grip_, right_src);
            }
            if (h_trigger_) {
                out.trigger[0] = VR::is_action_active(h_trigger_, left_src);
                out.trigger[1] = VR::is_action_active(h_trigger_, right_src);
            }
            if (h_a_left_)  out.a[0] = VR::is_action_active_any_joystick(h_a_left_);
            if (h_b_left_)  out.b[0] = VR::is_action_active_any_joystick(h_b_left_);
            if (h_a_right_) out.a[1] = VR::is_action_active_any_joystick(h_a_right_);
            if (h_b_right_) out.b[1] = VR::is_action_active_any_joystick(h_b_right_);
            if (h_stick_click_) {
                out.stick_click[0] = VR::is_action_active(h_stick_click_, left_src);
                out.stick_click[1] = VR::is_action_active(h_stick_click_, right_src);
            }
            const UEVR_Vector2f l_ax = VR::get_joystick_axis(left_src);
            const UEVR_Vector2f r_ax = VR::get_joystick_axis(right_src);
            if (std::isfinite(l_ax.x)) out.stick_x[0] = l_ax.x;
            if (std::isfinite(l_ax.y)) out.stick_y[0] = l_ax.y;
            if (std::isfinite(r_ax.x)) out.stick_x[1] = r_ax.x;
            if (std::isfinite(r_ax.y)) out.stick_y[1] = r_ax.y;
        } catch (...) {
        }
    });
    return out;
}

Vec3 UevrHost::shoulder(Side s) const {
    // Yaw-only body frame under the head: 18 cm lateral, 15 cm down.
    const double yaw_deg = q_to_rot(hmd_.rot).yaw;
    const Quat yaw = q_from_rot(Rot{0.0, yaw_deg, 0.0});
    const double lateral = s == Side::Left ? -18.0 : 18.0;
    return hmd_.pos + q_rotate(yaw, Vec3{0.0, lateral, -15.0});
}

Rot UevrHost::hand_rotator(const HandPose& h) {
    return q_to_rot(h.rot);
}

void UevrHost::set_vr_camera_cfg(const VrCameraConfig& cfg) {
    const bool re_apply = cfg.decouple_hand_from_camera && !vr_cam_.decouple_hand_from_camera;
    vr_cam_ = cfg;
    if (re_apply) camera_decoupled_applied_ = false;
}

TraceResult UevrHost::trace_hand(Side s, double reach_m) const {
    TraceResult r;
    const int si = idx(s);
    last_hit_comp_[si] = nullptr;
    const HandPose h = hand_aim(s);
    if (!world_ready_ || !h.valid || !ue::alive(pawn_)) return r;

    const double w2m = world_to_meters_ > 1.0 ? world_to_meters_ : 100.0;
    const Vec3 dir = q_forward(h.rot);

    // 1. Hand proximity touch sphere trace (10 cm radius, right at/in front of the palm).
    ue::Hit hit = ue::sphere_trace(pawn_, h.pos - dir * 4.0, h.pos + dir * 18.0, 10.0);
    // 2. Hand aim ray up to reach_m.
    if (!hit.hit) {
        hit = ue::line_trace(pawn_, h.pos, h.pos + dir * (reach_m * w2m));
    }
    // 3. Forgiving sphere-ray fallback (8 cm radius) for small switches, buttons, and sockets.
    if (!hit.hit) {
        hit = ue::sphere_trace(pawn_, h.pos, h.pos + dir * (reach_m * w2m), 8.0);
    }
    if (!hit.hit) return r;

    r.hit = true;
    r.distance_m = hit.distance / w2m;
    r.actor_id = (uint64_t)(uintptr_t)hit.actor;
    r.size_hint = 0.5;
    r.blocked = false;
    last_hit_comp_[si] = hit.component;

    if (ue::alive(hit.component)) {
        ue::Call sim(hit.component, L"IsSimulatingPhysics");
        if (sim && sim.invoke() && sim.get_b()) {
            ue::Call m(hit.component, L"GetMass");
            if (m && m.invoke()) r.mass_kg = m.get_real();
        }
    }
    return r;
}

bool UevrHost::hand_near_body_socket(Side s, double radius_cm) const {
    Vec3 sloc{};
    if (!body_socket_world_pos(sloc)) return false;
    const HandPose h = hand(s);
    if (!h.valid) return false;
    return distance(h.pos, sloc) <= radius_cm;
}

bool UevrHost::body_socket_world_pos(Vec3& out) const {
    if (!world_ready_ || !ue::alive(electric_socket_)) return false;
    const Vec3 sloc = ue::component_location(electric_socket_);
    if (!is_sane(sloc)) return false;
    out = sloc;
    return true;
}

bool UevrHost::trace_clear(Vec3 from, Vec3 to) const {
    if (!ue::alive(pawn_)) return true;
    return !ue::line_trace(pawn_, from, to).hit;
}

ue::UObject* UevrHost::last_hit_component(Side s) const {
    ue::UObject* c = last_hit_comp_[idx(s)];
    return ue::alive(c) ? c : nullptr;
}

bool UevrHost::steer_grab_handle(const Vec3& pos, const Rot& rot) {
    if (!is_game_grabbing() || !ue::alive(grabber_)) return false;
    ue::UObject* handle_target = ue::read_object(grabber_, L"HandleTargetNew");
    if (!ue::alive(handle_target)) return false;
    return ue::set_component_world(handle_target, pos, rot);
}

ue::UObject* UevrHost::find_socket_on_hit(ue::UObject* actor, ue::UObject* comp, const Vec3& hit_point) const {
    if (ue::alive(comp) && ue::is_a(comp, L"Class /Script/Voyage.ModuleSocketComponent")) {
        return comp;
    }
    if (!ue::alive(actor)) return nullptr;
    ue::UClass* sock_cls = ue::find_class(L"Class /Script/Voyage.ModuleSocketComponent");
    if (sock_cls == nullptr) return nullptr;
    ue::UObject* best = nullptr;
    double best_d = 45.0; // cm proximity threshold
    for (ue::UObject* c : ue::components_of(actor)) {
        if (!ue::alive(c) || !c->is_a(sock_cls)) continue;
        const double d = distance(ue::component_location(c), hit_point);
        if (d < best_d) {
            best_d = d;
            best = c;
        }
    }
    return best;
}

bool UevrHost::invoke_socket_action(ue::UObject* socket_comp) {
    if (!ue::alive(socket_comp) || !ue::alive(pawn_)) return false;
    ue::Call is_conn(socket_comp, L"IsSocketConnected");
    const bool connected = is_conn && is_conn.invoke() && is_conn.get_b();
    if (connected) {
        ue::Call brk(socket_comp, L"BreakConnection");
        if (brk && brk.try_obj({L"Character"}, pawn_) && brk.invoke()) {
            cvr::log::info("[host] %s.BreakConnection(pawn)", ue::short_name(socket_comp).c_str());
            return true;
        }
        return false;
    }
    ue::Call conn(socket_comp, L"ConnectCableToSocket");
    if (conn && conn.try_obj({L"Character"}, pawn_) && conn.invoke()) {
        cvr::log::info("[host] %s.ConnectCableToSocket(pawn) -> %u",
                       ue::short_name(socket_comp).c_str(), (unsigned)conn.get_u8());
        return true;
    }
    return false;
}

InteractiveHit UevrHost::find_interactive_on_hit(ue::UObject* actor, ue::UObject* comp, const Vec3& hit_point) const {
    InteractiveHit out;
    ue::UClass* io_cls = ue::find_class(L"Class /Script/Voyage.InteractiveObjectComponent");
    if (io_cls == nullptr) return out;

    ue::UObject* chosen = nullptr;
    if (ue::alive(comp) && comp->is_a(io_cls)) {
        chosen = comp;
    } else if (ue::alive(actor)) {
        double best_d = 60.0;
        for (ue::UObject* c : ue::components_of(actor)) {
            if (!ue::alive(c) || !c->is_a(io_cls)) continue;
            const double d = distance(ue::component_location(c), hit_point);
            if (d < best_d) {
                best_d = d;
                chosen = c;
            }
        }
    }
    if (!ue::alive(chosen)) return out;
    out.comp = chosen;
    ue::read_i32(chosen, L"PartId", out.part_id);
    ue::read_real(chosen, L"RequiredHoldTime", out.hold_time_s);
    if (!std::isfinite(out.hold_time_s) || out.hold_time_s < 0.0) out.hold_time_s = 0.0;
    return out;
}

bool UevrHost::invoke_interactive_object(ue::UObject* interactive_comp, int32_t part_id, int32_t interact_index) {
    if (!ue::alive(interactive_comp) || !ue::alive(pawn_)) return false;
    // If holding a prop/cable, prefer InteractiveInterface::InteractWithGrab when implemented.
    if (is_game_grabbing()) {
        ue::Call wg(interactive_comp, L"InteractWithGrab");
        if (wg && wg.try_obj({L"MyCharacter"}, pawn_) && wg.try_u8({L"OutValue"}, 0)) {
            wg.i32(L"PartId", part_id);
            if (wg.invoke()) {
                cvr::log::info("[host] %s.InteractWithGrab(part=%d) -> ok",
                               ue::short_name(interactive_comp).c_str(), (int)part_id);
                return true;
            }
        }
    }
    ue::Call c(interactive_comp, L"InteractAction_Implementation");
    if (!c) return false;
    c.obj(L"MyCharacter", pawn_).i32(L"InPartId", part_id).i32(L"InteractIndex", interact_index);
    const bool ok = c.invoke();
    cvr::log::info("[host] %s.InteractAction_Implementation(part=%d idx=%d) -> %s",
                   ue::short_name(interactive_comp).c_str(), (int)part_id, (int)interact_index,
                   ok ? "ok" : "false");
    return ok;
}

bool UevrHost::invoke_input_action(std::wstring_view fn_name) {
    if (!ue::alive(input_controls_)) return false;
    ue::Call c(input_controls_, fn_name);
    if (!c || c.param_count() != 0) return false;
    return c.invoke();
}

bool UevrHost::is_widget_hovered() const {
    if (!ue::alive(widget_inter_)) return false;
    ue::Call ov(widget_inter_, L"IsOverInteractableWidget");
    if (ov && ov.invoke() && ov.get_b()) return true;
    ue::Call hv(widget_inter_, L"IsOverHitTestVisibleWidget");
    return hv && hv.invoke() && hv.get_b();
}

bool UevrHost::has_pointer_hover() const {
    if (!ue::alive(pointer_)) return false;
    ue::Call hr(pointer_, L"GetHoverReference");
    if (hr && hr.invoke() && ue::alive(hr.get_obj())) return true;
    ue::Call ihr(pointer_, L"GetInteractiveHoverReference");
    return ihr && ihr.invoke() && ue::alive(ihr.get_obj());
}

bool UevrHost::begin_pointer_interact(int interact_index) {
    if (!ue::alive(pointer_)) return false;
    ue::Call st(pointer_, L"OnInteractStart");
    if (!st) return false;
    st.i32(L"InteractIndex", interact_index);
    const bool ok = st.invoke() && st.get_b();
    cvr::log::info("[host] InteractiveDetectorPointerComponent.OnInteractStart(%d) -> %s",
                   interact_index, ok ? "true" : "false");
    return ok;
}

void UevrHost::end_pointer_interact() {
    if (!ue::alive(pointer_)) return;
    ue::Call rel(pointer_, L"OnInteractRelease");
    if (rel) rel.invoke();
}

bool UevrHost::begin_player_interaction(ue::UObject* target_actor, ue::UObject* target_comp) {
    if (!ue::alive(pc_) || (!ue::alive(target_actor) && !ue::alive(target_comp))) return false;
    ue::Call c(pc_, L"OnPlayerInteraction");
    if (!c) return false;
    c.obj(L"InteractTarget", target_actor).obj(L"InteractTargetComponent", target_comp);
    const bool ok = c.invoke();
    cvr::log::info("[host] pc.OnPlayerInteraction(%s, %s) -> %s",
                   target_actor ? ue::short_name(target_actor).c_str() : "null",
                   target_comp ? ue::short_name(target_comp).c_str() : "null",
                   ok ? "ok" : "false");
    return ok;
}

void UevrHost::end_player_interaction(ue::UObject* target_comp) {
    if (!ue::alive(pc_)) return;
    ue::Call c(pc_, L"OnPlayerInteractionReleased");
    if (!c) return;
    c.obj(L"InteractTargetComponent", target_comp).obj(L"SourceObject", pawn_);
    c.invoke();
}

bool UevrHost::try_collect_actor(ue::UObject* target_actor) {
    if (!ue::alive(pawn_) || !ue::alive(target_actor)) return false;
    ue::Call col(pawn_, L"CollectActor");
    if (!col) return false;
    col.obj(L"DroppedActor", target_actor);
    const bool ok = col.invoke() && col.get_b();
    if (ok) {
        cvr::log::info("[host] pawn.CollectActor(%s) -> true", ue::short_name(target_actor).c_str());
    }
    return ok;
}

ue::UObject* UevrHost::active_equipped_actor() const {
    if (!ue::alive(weapon_holster_)) return nullptr;
    ue::Call has_act(weapon_holster_, L"HasActiveSlotActor");
    if (has_act && has_act.invoke() && !has_act.get_b()) return nullptr;
    ue::Call get_act(weapon_holster_, L"GetActiveSlotActor");
    if (!get_act) return nullptr;
    get_act.try_b({L"IgnoreDuck"}, true);
    if (!get_act.invoke()) return nullptr;
    ue::UObject* act = get_act.get_obj();
    return ue::alive(act) ? act : nullptr;
}

bool UevrHost::is_using_ladder() const {
    if (!ue::alive(pawn_)) return false;
    ue::Call c(pawn_, L"IsUsingLadder");
    return c && c.invoke() && c.get_b();
}

bool UevrHost::is_swimming() const {
    if (!ue::alive(pawn_)) return false;
    ue::Call c(pawn_, L"IsSwimming");
    return c && c.invoke() && c.get_b();
}

bool UevrHost::has_camera_widget_focus() const {
    if (!ue::alive(pc_)) return false;
    ue::Call c(pc_, L"HasCameraWidgetFocus");
    return c && c.invoke() && c.get_b();
}

bool UevrHost::is_focusing_companion(Side s) const {
    ue::UObject* c = last_hit_component(s);
    if (!ue::alive(c)) return false;
    ue::UObject* owner = ue::component_owner(c);
    return ue::alive(owner) && ue::is_a(owner, L"Class /Script/Voyage.VoyageCompanionCharacter");
}

bool UevrHost::is_focusing_cable(Side s) const {
    ue::UObject* c = last_hit_component(s);
    if (!ue::alive(c)) return false;
    if (ue::is_a(c, L"Class /Script/Voyage.ModuleSocketComponent")) return true;
    ue::UObject* owner = ue::component_owner(c);
    return ue::alive(owner) && ue::is_a(owner, L"Class /Script/Voyage.ModulesConnectCable");
}

bool UevrHost::in_vehicle() const {
    if (!ue::alive(pawn_)) return false;
    if (ue::is_a(pawn_, L"Class /Script/Voyage.VoyageVehiclePawn") ||
        ue::is_a(pawn_, L"Class /Script/Voyage.VoyageMountablePawn") ||
        ue::is_a(pawn_, L"Class /Script/Voyage.VoyageModuleOperatorPawn")) {
        return true;
    }
    ue::Call c(pawn_, L"GetPossessedVehicle");
    return c && c.invoke() && ue::alive(c.get_obj());
}

bool UevrHost::is_menu_or_radial_open() const {
    if (!ue::alive(pc_)) return false;
    bool open = false;
    cvr::seh::call([&] {
        try {
            if (ue::read_bool(pc_, L"bShowMouseCursor", false)) { open = true; return; }
            {
                ue::Call c(pc_, L"HasActiveDialog");
                if (c && c.invoke() && c.get_b()) { open = true; return; }
            }
            {
                ue::Call c(pc_, L"HasCameraWidgetFocus");
                if (c && c.invoke() && c.get_b()) { open = true; return; }
            }
            {
                ue::Call c(pc_, L"HasIntroWidgetFocus");
                if (c && c.invoke() && c.get_b()) { open = true; return; }
            }
            {
                ue::Call c(pc_, L"GetPlayerFocusWidget");
                if (c && c.invoke() && ue::alive(c.get_obj())) { open = true; return; }
            }
            {
                ue::Call c(pc_, L"GetTopInputStack");
                if (c && c.invoke() && c.get_b()) {
                    void* data = c.data(L"OutInputState");
                    ue::FProperty* sp = c.param(L"OutInputState");
                    if (data && sp) {
                        auto* us = static_cast<ue::API::FStructProperty*>(sp)->get_struct();
                        if (us) {
                            auto check_flag = [&](std::wstring_view nm) {
                                ue::FProperty* fp = ue::find_property(us, nm);
                                if (fp && ue::prop_type(fp) == "BoolProperty") {
                                    return static_cast<ue::API::FBoolProperty*>(fp)->get_value_from_object(data);
                                }
                                return false;
                            };
                            if (check_flag(L"bFocusWidget") ||
                                check_flag(L"WidgetConsumesInputs") ||
                                check_flag(L"bShowMouseCursor")) {
                                open = true;
                            }
                        }
                    }
                }
            }
        } catch (...) {
        }
    });
    return open;
}

bool UevrHost::is_placement_active() const {
    if (!ue::alive(placement_comp_)) return false;
    return ue::alive(ue::read_object(placement_comp_, L"CurrentItem"));
}

bool UevrHost::is_equipped_ballistic() const {
    ue::UObject* eq = active_equipped_actor();
    return ue::alive(eq) && ue::is_a(eq, L"Class /Script/Voyage.VoyageWeaponBallistic");
}

bool UevrHost::simulate_input_action(ue::UObject* input_action, double x, double y, uint8_t value_type) {
    if (!ue::alive(pc_) || !ue::alive(input_action)) return false;
    ue::UObject* lib = ue::cdo(L"Class /Script/Voyage.VoyageBlueprintUIFunctionLibrary");
    if (!ue::alive(lib)) return false;
    bool ok = false;
    cvr::seh::call([&] {
        try {
            ue::Call c(lib, L"SimulatePlayerInputAction");
            if (!c) return;
            c.obj(L"InPlayerController", pc_).obj(L"InputAction", input_action);
            if (ue::FProperty* av = c.param(L"ActionValue")) {
                const int sz = ue::struct_size_of(av);
                if (sz >= 25) {
                    uint8_t raw[32]{};
                    double dvals[3]{x, y, 0.0};
                    std::memcpy(raw, dvals, sizeof(dvals));
                    raw[24] = value_type;
                    c.set_raw(L"ActionValue", raw, static_cast<std::size_t>(sz <= 32 ? sz : 32));
                } else if (sz >= 13) {
                    uint8_t raw[16]{};
                    float fvals[3]{static_cast<float>(x), static_cast<float>(y), 0.0f};
                    std::memcpy(raw, fvals, sizeof(fvals));
                    raw[12] = value_type;
                    c.set_raw(L"ActionValue", raw, static_cast<std::size_t>(sz <= 16 ? sz : 16));
                }
            }
            ok = c.invoke() && c.get_b();
        } catch (...) {
            ok = false;
        }
    });
    return ok;
}

bool UevrHost::invoke_holster_slot(int slot) {
    if (slot < 0 || slot > 3) return false;
    static constexpr const wchar_t* kFns[4] = {L"OnHolsterBar0", L"OnHolsterBar1", L"OnHolsterBar2", L"OnHolsterBar3"};
    if (invoke_input_action(kFns[slot])) return true;
    if (ue::alive(weapon_holster_)) {
        ue::Call c(weapon_holster_, L"DrawFromHolster");
        if (c) {
            c.i32(L"SlotIndex", slot);
            return c.invoke() && c.get_b();
        }
    }
    return false;
}

bool UevrHost::invoke_holster_toggle_primary() {
    int chosen = 0;
    if (ue::alive(weapon_holster_)) {
        ue::Call c(weapon_holster_, L"GetChosenSlot");
        if (c && c.invoke()) {
            const int v = c.get_i32();
            if (v == 0) chosen = 1;
            else chosen = 0;
        }
    }
    return invoke_holster_slot(chosen);
}

bool UevrHost::invoke_holster_cycle(bool next) {
    if (invoke_input_action(next ? L"OnHolsterNext" : L"OnHolsterPrev")) return true;
    if (ue::alive(weapon_holster_)) {
        ue::Call c(weapon_holster_, L"ShiftActiveSlot");
        if (c) {
            c.b(L"bForward", next);
            return c.invoke() && c.get_b();
        }
    }
    return false;
}

bool UevrHost::invoke_unholster() {
    return invoke_input_action(L"OnUnHolster");
}

bool UevrHost::invoke_action_bar_slot(int slot) {
    if (slot < 0 || slot > 7) return false;
    static constexpr const wchar_t* kFns[8] = {
        L"OnBar0", L"OnBar1", L"OnBar2", L"OnBar3", L"OnBar4", L"OnBar5", L"OnBar6", L"OnBar7"
    };
    if (invoke_input_action(kFns[slot])) return true;
    if (ue::alive(action_bar_)) {
        ue::Call c(action_bar_, L"ActivateSlot");
        if (c) {
            c.i32(L"SlotIndex", slot);
            return c.invoke();
        }
    }
    return false;
}

bool UevrHost::invoke_action_bar_cycle(bool next) {
    if (invoke_input_action(next ? L"OnBarNext" : L"OnBarPrev")) return true;
    if (ue::alive(action_bar_)) {
        ue::Call c(action_bar_, L"ShiftActiveSlot");
        if (c) {
            c.b(L"bForward", next);
            return c.invoke() && c.get_b();
        }
    }
    return false;
}

bool UevrHost::invoke_action_bar_activate_current() {
    if (!ue::alive(action_bar_)) return false;
    ue::Call g(action_bar_, L"GetActiveSlot");
    if (!g || !g.invoke()) return false;
    const int idx_slot = g.get_i32();
    return idx_slot >= 0 ? invoke_action_bar_slot(idx_slot) : false;
}

bool UevrHost::invoke_interact_two(bool started, Side s) {
    return invoke_interact_two_phase(started ? 0 : 3, s);
}

bool UevrHost::invoke_interact_two_phase(int phase, Side s) {
    switch (phase) {
        case 0: { // Start
            const HandPose aim = hand_aim(s);
            const double w2m = world_to_meters_ > 1.0 ? world_to_meters_ : 100.0;
            const TraceResult tr = trace_hand(s, 2.5);
            ue::UObject* hit_comp = last_hit_component(s);
            auto* hit_actor = tr.hit ? reinterpret_cast<ue::UObject*>(static_cast<uintptr_t>(tr.actor_id)) : nullptr;
            const Vec3 hit_pt = tr.hit ? (aim.pos + q_forward(aim.rot) * (tr.distance_m * w2m)) : Vec3{};
            if (tr.hit && ue::alive(hit_actor)) {
                const InteractiveHit ih = find_interactive_on_hit(hit_actor, hit_comp, hit_pt);
                if (ih.valid() && invoke_interactive_object(ih.comp, ih.part_id, 1)) return true;
            }
            if (has_pointer_hover() && begin_pointer_interact(1)) return true;
            return invoke_input_action(L"OnInteractTwoStarted");
        }
        case 1: // Ongoing
            return invoke_input_action(L"OnInteractTwoOngoing");
        case 2: // Trigger
            return invoke_input_action(L"OnInteractTwoTrigger");
        case 3: // Complete
            end_pointer_interact();
            return invoke_input_action(L"OnInteractTwoCompleted");
        case 4: // Cancel
            end_pointer_interact();
            return invoke_input_action(L"OnInteractTwoCancel");
        default:
            return false;
    }
}

bool UevrHost::invoke_loot_all() {
    if (ue::alive(pointer_)) {
        if (ue::UObject* act = ue::read_object(pointer_, L"LootAllInputAction")) {
            if (simulate_input_action(act, 1.0, 0.0, 0)) return true;
        }
        if (begin_pointer_interact(2)) return true;
    }
    return false;
}

bool UevrHost::invoke_reload() {
    ue::UObject* eq = active_equipped_actor();
    if (ue::alive(eq) && ue::is_a(eq, L"Class /Script/Voyage.VoyageWeaponBallistic")) {
        ue::Call c(eq, L"HandleReloadInput");
        if (c && ue::alive(pc_)) {
            c.obj(L"InController", pc_);
            if (c.invoke()) return true;
        }
        if (ue::UObject* act = ue::read_object(eq, L"ReloadAction")) {
            if (simulate_input_action(act, 1.0, 0.0, 0)) return true;
        }
    }
    return false;
}

bool UevrHost::invoke_switch_ammo_or_mode() {
    ue::UObject* eq = active_equipped_actor();
    if (!ue::alive(eq)) return false;
    if (ue::is_a(eq, L"Class /Script/Voyage.VoyageWeaponBallistic")) {
        if (ue::UObject* act = ue::read_object(eq, L"SwitchAmmoAction")) {
            if (simulate_input_action(act, 1.0, 0.0, 0)) return true;
        }
    }
    ue::Call n(eq, L"GetNumActivations");
    if (n && n.invoke()) {
        const int count = n.get_i32();
        if (count > 1) {
            int cur = 0;
            ue::Call g(eq, L"GetActivationIndex");
            if (g && g.invoke()) cur = g.get_i32();
            ue::Call s(eq, L"SetActivationIndex");
            if (s) {
                s.i32(L"NewIndex", (cur + 1) % count);
                return s.invoke();
            }
        }
    }
    return false;
}

bool UevrHost::invoke_equipment_interact() {
    if (!ue::alive(equipment_comp_) || !ue::alive(pc_)) return false;
    for (int slot = 0; slot < 3; ++slot) {
        ue::Call g(equipment_comp_, L"GetEquippedSlotActor");
        if (!g) break;
        g.i32(L"SlotIndex", slot);
        if (!g.invoke()) continue;
        ue::UObject* eq = g.get_obj();
        if (!ue::alive(eq)) continue;
        ue::Call c(equipment_comp_, L"OnEquipmentInteractPressed");
        if (c) {
            c.obj(L"Controller", pc_).obj(L"Equipment", eq).i32(L"InteractIndex", 0);
            if (c.invoke()) return true;
        }
        ue::Call ec(eq, L"EquipmentInteractPressed");
        if (ec) {
            ec.obj(L"InController", pc_).i32(L"InteractIndex", 0);
            if (ec.invoke() && ec.get_b()) return true;
        }
    }
    return false;
}

bool UevrHost::invoke_melee_kick(bool started) {
    if (started) {
        if (invoke_input_action(L"OnKickActionStarted")) return true;
        if (ue::alive(pawn_)) {
            ue::Call c(pawn_, L"ShootMeleeAbility");
            if (c) return c.invoke();
        }
        return false;
    }
    return invoke_input_action(L"OnKickActionReleased");
}

bool UevrHost::invoke_inspect(bool started) {
    return invoke_input_action(started ? L"OnInspectStarted" : L"OnInspectReleased");
}

bool UevrHost::invoke_ads(bool started) {
    return invoke_input_action(started ? L"OnADSActionStarted" : L"OnADSActionReleased");
}

bool UevrHost::invoke_zoom_toggle() {
    zoom_in_ = !zoom_in_;
    if (ue::alive(input_controls_)) {
        if (ue::UObject* asset = ue::read_object(input_controls_, L"InputAsset")) {
            if (ue::UObject* zact = ue::read_object(asset, L"ZoomAction")) {
                if (simulate_input_action(zact, zoom_in_ ? 1.0 : -1.0, 0.0, 1)) return true;
            }
        }
    }
    return invoke_input_action(L"OnCameraPressedAction");
}

bool UevrHost::invoke_toggle_camera_view() {
    if (invoke_input_action(L"OnCameraPressedAction")) return true;
    if (invoke_input_action(L"OnCameraAction")) return true;
    if (ue::alive(pawn_)) {
        ue::Call c(pawn_, L"ToggleThirdPerson");
        if (c) return c.invoke();
    }
    return false;
}

bool UevrHost::invoke_drop() {
    if (invoke_input_action(L"OnDropAction")) return true;
    ue::UObject* eq = active_equipped_actor();
    if (ue::alive(eq) && ue::alive(pc_)) {
        ue::Call c(eq, L"EquipmentDrop");
        if (c) {
            c.obj(L"InController", pc_);
            return c.invoke();
        }
    }
    return false;
}

bool UevrHost::invoke_drop_stowed() {
    if (!ue::alive(grabber_)) return false;
    ue::Call c(grabber_, L"DropStowed");
    const bool ok = c && c.invoke() && c.get_b();
    cvr::log::info("[host] PhysicsGrabber.DropStowed() -> %s", ok ? "true" : "false");
    return ok;
}

bool UevrHost::invoke_throw_item() {
    return invoke_input_action(L"OnThrowAction");
}

bool UevrHost::invoke_camera_reset() {
    return invoke_input_action(L"OnCameraReset");
}

bool UevrHost::invoke_cassette(int op) {
    switch (op) {
        case 0: return invoke_input_action(L"OnCassettePlayAction") || invoke_input_action(L"OnCassettePauseAction");
        case 1: return invoke_input_action(L"OnCassetteForwardAction");
        case 2: return invoke_input_action(L"OnCassetteBackwardAction");
        case 3: return invoke_input_action(L"OnCassetteMuteAction");
        default: return false;
    }
}

bool UevrHost::invoke_controller_menu(std::wstring_view prop_name) {
    if (!ue::alive(controller_input_controls_)) return false;
    ue::UObject* asset = ue::read_object(controller_input_controls_, L"InputAsset");
    if (!ue::alive(asset)) return false;
    ue::UObject* action = ue::read_object(asset, prop_name);
    if (!ue::alive(action)) return false;
    const bool ok = simulate_input_action(action, 1.0, 0.0, 0);
    cvr::log::info("[host] controller menu %s -> %s", ue::narrow(prop_name).c_str(), ok ? "ok" : "false");
    return ok;
}

bool UevrHost::invoke_macro_radial() {
    if (!ue::alive(pc_)) return false;
    bool ok = false;
    cvr::seh::call([&] {
        try {
            ue::UObject* gi = nullptr;
            ue::Call ggi(pc_, L"GetGameInstance");
            if (ggi && ggi.invoke()) gi = ggi.get_obj();
            if (!ue::alive(gi)) {
                ue::UObject* statics = ue::cdo(L"Class /Script/Engine.GameplayStatics");
                if (ue::alive(statics)) {
                    ue::Call sgi(statics, L"GetGameInstance");
                    if (sgi) { sgi.obj(L"WorldContextObject", pc_); if (sgi.invoke()) gi = sgi.get_obj(); }
                }
            }
            if (ue::alive(gi)) {
                ue::UClass* cls = ue::find_class(L"Class /Script/Voyage.VoyageMacroSubsystem");
                ue::Call gs(gi, L"GetSubsystem");
                if (gs && cls) {
                    gs.obj(L"Class", static_cast<ue::UObject*>(cls));
                    if (gs.invoke()) {
                        ue::UObject* sub = gs.get_obj();
                        if (ue::alive(sub)) {
                            ue::UObject* act = ue::read_object(sub, L"MacroRadialInputAction");
                            if (ue::alive(act)) ok = simulate_input_action(act, 1.0, 0.0, 0);
                        }
                    }
                }
            }
        } catch (...) {
            ok = false;
        }
    });
    return ok;
}

bool UevrHost::invoke_companion_radial(Side s) {
    ue::UObject* c = last_hit_component(s);
    if (!ue::alive(c) || !ue::alive(pc_)) return false;
    ue::UObject* owner = ue::component_owner(c);
    if (!ue::alive(owner) || !ue::is_a(owner, L"Class /Script/Voyage.VoyageCompanionCharacter")) return false;
    ue::Call can(owner, L"CanOpenRadial");
    if (can && can.invoke() && !can.get_b()) return false;
    ue::Call open(owner, L"OpenRadial");
    if (open) {
        open.obj(L"InPC", pc_);
        return open.invoke() && open.get_b();
    }
    return false;
}

bool UevrHost::invoke_widget_scroll(double delta) {
    if (!ue::alive(widget_inter_)) return false;
    ue::Call c(widget_inter_, L"ScrollWheel");
    if (!c) return false;
    c.real(L"ScrollDelta", delta * 1.5);
    return c.invoke();
}

bool UevrHost::invoke_widget_secondary_click() {
    if (!ue::alive(widget_inter_)) return false;
    const bool p = invoke_input_action(L"OnSecondaryActionPressed");
    const bool r = invoke_input_action(L"OnSecondaryActionReleased");
    return p || r;
}

bool UevrHost::invoke_release_widget_focus() {
    if (!ue::alive(pc_)) return false;
    ue::Call c(pc_, L"ReleaseCameraWidgetFocus");
    return c && c.invoke() && c.get_b();
}

bool UevrHost::invoke_exit_ladder() {
    if (!ue::alive(pawn_)) return false;
    ue::Call c(pawn_, L"ExitLadderIfUsing");
    return c && c.invoke();
}

bool UevrHost::invoke_cable_mount_toggle(Side s) {
    ue::UObject* c = last_hit_component(s);
    if (!ue::alive(c)) return false;
    ue::UObject* owner = ue::component_owner(c);
    if (!ue::alive(owner) || !ue::is_a(owner, L"Class /Script/Voyage.ModulesConnectCable")) return false;
    if (ue::UObject* act = ue::read_object(owner, L"MountCableAction")) {
        if (simulate_input_action(act, 1.0, 0.0, 0)) return true;
    }
    if (ue::UObject* act = ue::read_object(owner, L"UnmountCableAction")) {
        return simulate_input_action(act, 1.0, 0.0, 0);
    }
    return false;
}

bool UevrHost::invoke_equipment_cable_toggle() {
    ue::UObject* eq = active_equipped_actor();
    if (!ue::alive(eq)) return false;
    if (ue::UObject* act = ue::read_object(eq, L"ConnectCableAction")) {
        if (simulate_input_action(act, 1.0, 0.0, 0)) return true;
    }
    if (ue::UObject* act = ue::read_object(eq, L"DisconnectCableAction")) {
        return simulate_input_action(act, 1.0, 0.0, 0);
    }
    return false;
}

bool UevrHost::invoke_grab_rotate(double h, double v) {
    if (!ue::alive(grabber_)) return false;
    bool ok = false;
    if (std::fabs(h) > 0.35 || std::fabs(v) > 0.35) {
        if (ue::UObject* ract = ue::read_object(grabber_, L"RotateAction")) {
            ok = simulate_input_action(ract, 1.0, 0.0, 0) || ok;
        }
    }
    if (std::fabs(h) > 0.35) {
        if (ue::UObject* act = ue::read_object(grabber_, L"RotateActionHorizontal")) {
            ok = simulate_input_action(act, h, 0.0, 1) || ok;
        }
    }
    if (std::fabs(v) > 0.35) {
        if (ue::UObject* act = ue::read_object(grabber_, L"RotateActionVertical")) {
            ok = simulate_input_action(act, v, 0.0, 1) || ok;
        }
    }
    return ok;
}

bool UevrHost::invoke_grab_slack(bool inc) {
    if (!ue::alive(grabber_)) return false;
    ue::UObject* act = ue::read_object(grabber_, inc ? L"AdjustSlackIncrease" : L"AdjustSlackDecrease");
    return simulate_input_action(act, 1.0, 0.0, 0);
}

bool UevrHost::invoke_grab_placement_toggle() {
    if (!ue::alive(grabber_)) return false;
    ue::UObject* act = ue::read_object(grabber_, L"PlacementAction");
    return simulate_input_action(act, 1.0, 0.0, 0);
}

bool UevrHost::invoke_grab_cable_extender() {
    if (!ue::alive(grabber_)) return false;
    ue::UObject* act = ue::read_object(grabber_, L"CreateCableExtenderAction");
    return simulate_input_action(act, 1.0, 0.0, 0);
}

bool UevrHost::steer_placement_aim(Side s) {
    if (!is_placement_active() || !ue::alive(pawn_)) return false;
    const HandPose aim = hand_aim(s);
    if (!aim.valid) return false;
    double max_dist = 500.0;
    ue::read_real(placement_comp_, L"MaxPlacementDistance", max_dist);
    if (!std::isfinite(max_dist) || max_dist < 50.0) max_dist = 500.0;
    const Vec3 dir = q_forward(aim.rot);
    const ue::Hit hit = ue::line_trace(pawn_, aim.pos, aim.pos + dir * max_dist);
    const Vec3 loc = hit.hit ? hit.impact : (aim.pos + dir * std::min(max_dist, 260.0));
    return ue::write_vec(placement_comp_, L"PlacementLocation", loc);
}

bool UevrHost::invoke_placement_action(int op) {
    if (!ue::alive(placement_comp_)) return false;
    ue::UObject* item = ue::read_object(placement_comp_, L"CurrentItem");
    ue::UObject* gen = nullptr;
    if (ue::alive(item)) {
        ue::Call gg(placement_comp_, L"GetGenerator");
        if (gg) {
            gg.obj(L"InItem", item);
            if (gg.invoke()) gen = gg.get_obj();
        }
    }
    auto call_gen = [&](std::wstring_view fn) -> bool {
        if (!ue::alive(gen)) return false;
        ue::Call c(gen, fn);
        return c && c.invoke();
    };
    auto sim_gen_action = [&](std::wstring_view prop) -> bool {
        if (!ue::alive(gen)) return false;
        ue::UObject* act = ue::read_object(gen, prop);
        return ue::alive(act) && simulate_input_action(act, 1.0, 0.0, 0);
    };

    switch (op) {
        case 0: // confirm
            return sim_gen_action(L"PlaceAction") || invoke_input_action(L"OnPrimaryActionPressed");
        case 1: // cancel
            if (sim_gen_action(L"CancelAction")) return true;
            {
                ue::Call cg(placement_comp_, L"ClearGhost");
                return cg && cg.invoke();
            }
        case 2: // rotate +
        case 3: // rotate -
            return call_gen(L"Rotate") || sim_gen_action(L"RotatePieceAction");
        case 4: // snap
            return call_gen(L"CycleSnap") || sim_gen_action(L"SnapAction");
        case 5: // next piece
            if (ue::alive(gen)) {
                ue::Call c(gen, L"CyclePiece");
                if (c) { c.i32(L"InDirection", 1); if (c.invoke()) return true; }
            }
            return sim_gen_action(L"NextPieceAction");
        case 6: // prev piece
            if (ue::alive(gen)) {
                ue::Call c(gen, L"CyclePiece");
                if (c) { c.i32(L"InDirection", -1); if (c.invoke()) return true; }
            }
            return sim_gen_action(L"PreviousPieceAction");
        case 7: // radial
            return sim_gen_action(L"PieceRadialAction");
        case 8: // undo
            return sim_gen_action(L"UndoAction");
        case 9: // remove
            return sim_gen_action(L"RemoveAction");
        case 10: // stability
            return sim_gen_action(L"StabilityViewAction");
        case 11: // room
            return sim_gen_action(L"RoomAction");
        default:
            return false;
    }
}

bool UevrHost::can_stow_grabbed() const {
    if (!ue::alive(grabber_)) return false;
    ue::Call c(grabber_, L"CanStowGrabbed");
    return c && c.invoke() && c.get_b();
}

bool UevrHost::is_stowing() const {
    if (!ue::alive(grabber_)) return false;
    ue::Call c(grabber_, L"IsStowing");
    return c && c.invoke() && c.get_b();
}

bool UevrHost::try_stow_grabbed() {
    if (!ue::alive(grabber_)) return false;
    ue::Call c(grabber_, L"StowGrabbed");
    const bool ok = c && c.invoke() && c.get_b();
    cvr::log::info("[host] PhysicsGrabber.StowGrabbed() -> %s", ok ? "true" : "false");
    return ok;
}

bool UevrHost::try_unstow_to_hands() {
    if (!ue::alive(grabber_)) return false;
    ue::Call c(grabber_, L"UnstowToHands");
    const bool ok = c && c.invoke() && c.get_b();
    cvr::log::info("[host] PhysicsGrabber.UnstowToHands() -> %s", ok ? "true" : "false");
    return ok;
}

bool UevrHost::is_game_grabbing() const {
    if (ue::alive(grabber_)) {
        ue::Call c(grabber_, L"IsGrabbing");
        if (c && c.invoke()) return c.get_b();
    }
    if (ue::alive(pawn_)) {
        ue::Call c(pawn_, L"IsGrabbingObject");
        if (c && c.invoke()) return c.get_b();
    }
    return false;
}

ue::UObject* UevrHost::game_grabbed_object() const {
    if (!ue::alive(pawn_)) return nullptr;
    ue::Call c(pawn_, L"GetGrabbedObject");
    return (c && c.invoke()) ? c.get_obj() : nullptr;
}

bool UevrHost::try_switch_preferred_cable() {
    if (!ue::alive(pawn_) || !ue::alive(electric_socket_)) {
        cvr::log::warn("[cable] pawn or ElectricSocket not ready");
        return false;
    }
    ue::Call before(pawn_, L"GetPreferredCable");
    ue::UObject* prev_cable = nullptr;
    if (before) {
        before.obj(L"Socket", electric_socket_);
        if (before.invoke()) prev_cable = before.get_obj();
    }

    ue::Call can(pawn_, L"CanSwitchPreferredCable");
    if (!can) return false;
    can.obj(L"Socket", electric_socket_);
    const bool can_switch = can.invoke() && can.get_b();
    if (!can_switch) {
        cvr::log::info("[cable] CanSwitchPreferredCable(ElectricSocket)=false (current=%s)",
                       prev_cable ? ue::short_name(prev_cable).c_str() : "null");
        return false;
    }

    ue::Call sw(pawn_, L"SwitchPreferredCable");
    sw.obj(L"Socket", electric_socket_);
    const bool ok = sw.invoke() && sw.get_b();

    ue::Call after(pawn_, L"GetPreferredCable");
    ue::UObject* next_cable = nullptr;
    if (after) {
        after.obj(L"Socket", electric_socket_);
        if (after.invoke()) next_cable = after.get_obj();
    }
    cvr::log::info("[cable] SwitchPreferredCable(ElectricSocket)=%s: %s -> %s",
                   ok ? "true" : "false",
                   prev_cable ? ue::short_name(prev_cable).c_str() : "null",
                   next_cable ? ue::short_name(next_cable).c_str() : "null");
    return ok;
}

bool UevrHost::verb_available(Verb v) const {
    if (!world_ready_ || !ue::alive(pawn_)) return false;
    switch (v) {
        case Verb::Grab:
            return ue::alive(grabber_) &&
                   (ue::find_function(grabber_, L"GrabSelected") != nullptr ||
                    ue::find_function(grabber_, L"GrabObject") != nullptr);
        case Verb::Release:
            return ue::alive(grabber_) &&
                   (ue::find_function(grabber_, L"ReleaseObject") != nullptr ||
                    ue::find_function(grabber_, L"GrabRelease") != nullptr);
        case Verb::Throw:
            return ue::alive(grabber_) && ue::find_function(grabber_, L"Poke") != nullptr;
        case Verb::Interact:
            return (ue::alive(pointer_) && ue::find_function(pointer_, L"OnInteractStart") != nullptr) ||
                   (ue::alive(electric_socket_) && ue::find_function(electric_socket_, L"ConnectCableToSocket") != nullptr) ||
                   ue::find_function(pawn_, L"CollectActor") != nullptr;
        default:
            return false;
    }
}

bool UevrHost::verb_invoke(Verb v, const VerbArgs& a) {
    if (!world_ready_ || !ue::alive(pawn_)) return false;
    const int si = idx(a.hand);

    if (v == Verb::Grab && ue::alive(grabber_)) {
        // Avoid double-calling GrabSelected when the game is already holding something.
        if (is_game_grabbing()) return true;
        ue::UObject* hit_comp = last_hit_comp_[si];
        if (ue::alive(hit_comp)) {
            ue::UObject* grabbable = hit_comp;
            ue::Call gg(grabber_, L"GetGrabbableComponent");
            if (gg) {
                gg.obj(L"ComponentToGrab", hit_comp);
                if (gg.invoke()) {
                    ue::UObject* resolved = gg.get_obj();
                    if (ue::alive(resolved)) grabbable = resolved;
                }
            }
            ue::Call gs(grabber_, L"GrabSelected");
            if (gs) {
                gs.obj(L"ComponentToGrab", grabbable).vec(L"HandlePosition", a.world_point);
                if (gs.invoke() && gs.get_b()) {
                    cvr::log::info("[host] PhysicsGrabber.GrabSelected(%s) -> true", ue::short_name(grabbable).c_str());
                    return true;
                }
            }
        }
        ue::Call cg(grabber_, L"CanGrab");
        if (cg && cg.invoke() && cg.get_b()) {
            ue::Call go(grabber_, L"GrabObject");
            if (go && go.invoke() && go.get_b()) {
                cvr::log::info("[host] PhysicsGrabber.GrabObject() -> true");
                return true;
            }
        }
        return false;
    }

    if (v == Verb::Release && ue::alive(grabber_)) {
        ue::Call ro(grabber_, L"ReleaseObject");
        if (ro) {
            ro.b(L"AllowCableConnect", true);
            if (ro.invoke() && ro.get_b()) {
                cvr::log::info("[host] PhysicsGrabber.ReleaseObject(AllowCableConnect=true) -> true");
                return true;
            }
        }
        ue::Call gr(grabber_, L"GrabRelease");
        if (gr && gr.invoke() && gr.get_b()) {
            cvr::log::info("[host] PhysicsGrabber.GrabRelease() -> true");
            return true;
        }
        return false;
    }

    if (v == Verb::Throw && ue::alive(grabber_)) {
        if (!is_game_grabbing()) return false;
        ue::Call pk(grabber_, L"Poke");
        if (pk && pk.invoke() && pk.get_b()) {
            cvr::log::info("[host] PhysicsGrabber.Poke() -> true");
            return true;
        }
        return false;
    }

    if (v == Verb::Interact) {
        // 1. Direct socket connect/disconnect when pointing at a ModuleSocketComponent.
        auto* target = reinterpret_cast<ue::UObject*>(static_cast<uintptr_t>(a.target_actor));
        if (ue::UObject* sock = find_socket_on_hit(target, last_hit_comp_[si], a.world_point)) {
            if (invoke_socket_action(sock)) return true;
        }
        // 2. Dropped actor pickup.
        if (try_collect_actor(target)) return true;
        // 3. Game's InteractiveDetectorPointerComponent primary interact.
        if (has_pointer_hover() && begin_pointer_interact(0)) return true;
        // 4. Direct PC-style player interaction.
        if (begin_player_interaction(target, last_hit_comp_[si])) return true;
        return false;
    }

    return false;
}

bool UevrHost::set_actor_transform(uint64_t, const Vec3& pos, const Rot& rot) {
    // Only steer PhysicsGrabber.HandleTargetNew while actively grabbing.
    // Never teleport arbitrary world actors (e.g. boats/doors/walls).
    return steer_grab_handle(pos, rot);
}

void UevrHost::haptic(Side s, double amplitude, double seconds) {
    if (source_ != PoseSource::VR) return;
    cvr::seh::call([&] {
        try {
            using VR = ue::API::VR;
            const auto src = s == Side::Left ? VR::get_left_joystick_source() : VR::get_right_joystick_source();
            VR::trigger_haptic_vibration(0.0f, (float)amplitude, 160.0f, (float)seconds, src);
        } catch (...) {
        }
    });
}

void UevrHost::log(Level level, const char* text) {
    switch (level) {
        case Error: cvr::log::error("%s", text); break;
        case Warn:  cvr::log::warn("%s", text); break;
        case Debug: cvr::log::debug("%s", text); break;
        default:    cvr::log::info("%s", text); break;
    }
}

std::string UevrHost::describe(uint64_t actor_id) const {
    auto* o = reinterpret_cast<ue::UObject*>(static_cast<uintptr_t>(actor_id));
    if (o == nullptr) return "<none>";
    if (!ue::alive(o)) return "<dead>";
    return ue::class_name(o) + " " + ue::short_name(o);
}

diag::Status UevrHost::grab_status() const {
    if (!world_ready_) return diag::Status::Unsupported;
    if (verb_available(Verb::Grab) && verb_available(Verb::Release)) return diag::Status::Resolved;
    return diag::Status::Unsupported;
}

std::string UevrHost::grab_detail() const {
    if (!world_ready_) return "world not ready";
    if (!ue::alive(grabber_)) return "PhysicsGrabber component not found on pawn";
    return "PhysicsGrabber bound (GrabSelected/GrabObject, ReleaseObject(AllowCableConnect=true), Poke, HandleTargetNew)";
}

diag::Status UevrHost::cable_status() const {
    if (!world_ready_) return diag::Status::Unsupported;
    if (ue::alive(electric_socket_) &&
        ue::find_function(electric_socket_, L"ConnectCableToSocket") != nullptr &&
        ue::find_function(pawn_, L"SwitchPreferredCable") != nullptr) {
        return diag::Status::Resolved;
    }
    return diag::Status::Degraded;
}

std::string UevrHost::cable_detail() const {
    if (!world_ready_) return "world not ready";
    if (!ue::alive(electric_socket_)) return "ElectricSocket (VoyageModuleSocketViewComponent) not found";
    return "ElectricSocket bound (ConnectCableToSocket/BreakConnection + SwitchPreferredCable on X/F7)";
}

} // namespace cvr
