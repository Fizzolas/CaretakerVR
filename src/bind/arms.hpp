// CaretakerVR -- arms rig (binding layer).
//
// Live probe v3 proved:
//   * SK_LeftArm / SK_RightArm are HIDDEN modular components leader-posed to CharacterMesh0.
//   * CharacterMesh0 (SKM_PlayerCharacter) runs ABP_Manny_New_C which resets GrabWeight back
//     to 0 whenever IsGrabbingObject() is false.
//   * Class /Script/Engine.PoseableMeshComponent IS compiled into the shipped game.
//   * FirstPersonCamera is attached to CharacterMesh0.headSocket -> NEVER touch Head on
//     CharacterMesh0!
//
// Modes ([arms] mode=...):
//   auto       -- keep body intact in flat/sim; in VR, auto-activate PoseableIk (both hands
//                 2-bone analytical IK on a collision-free UPoseableMeshComponent clone).
//   poseable   -- force PoseableMeshComponent 2-bone IK (verified by 1-frame readback
//                 self-test before setting CharacterMesh0->SetOwnerNoSee(true)).
//   ik         -- legacy ABP_Manny_New target property writes (clamped <= 85 cm).
//   follow     -- experimental wrist-offset transform follow on SK_LeftArm/SK_RightArm.
//   off        -- leave the game's arms untouched.
//
// Controls: Left Grip + Left Y in VR (or F10 on keyboard) toggles PoseableIk on/off.
#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "core/module.hpp"
#include "diag/doctor.hpp"
#include "host/Types.hpp"

namespace cvr {

class UevrHost;

enum class ArmsMode { Auto, PoseableIk, Ik, Follow, Off };

struct ArmsConfig {
    ArmsMode mode{ArmsMode::Auto};
    bool detach_leader_pose{false};
    bool ik_world_space{false};   // legacy ABP mode: false = component space, true = world space
    double ik_weight{1.0};
    double max_reach_cm{85.0};
    std::string component[2]{"SK_LeftArm", "SK_RightArm"};
    Vec3 offset[2]{};             // hand-local cm (forward, right, up)
    Rot  rot_offset[2]{};         // hand-local deg
};

class ArmsModule final : public Module {
public:
    ArmsModule(UevrHost& host, ArmsConfig cfg) : host_(host), cfg_(std::move(cfg)) {}
    const char* name() const noexcept override { return "Arms"; }
    bool init() override;
    void tick(float dt) override;
    void post_tick();             // called from on_post_engine_tick right after anim eval
    void reset() override;

    // Toggle PoseableIk on/off directly from VR (Left Grip + Left Y).
    void toggle_poseable_ik();

    // Live diagnostics & tuning accessors.
    ArmsConfig   live_config() const { return cfg_; }
    void         apply_live_config(const ArmsConfig& cfg);
    std::string  active_mode_name() const;
    bool         poseable_verified() const { return poseable_verified_; }
    double       last_ik_err_cm(int side) const { return (side == 0 || side == 1) ? last_ik_err_cm_[side] : -1.0; }
    std::string  attached_equip_name() const;

    diag::Status status() const { return status_; }
    std::string  status_detail() const { return status_detail_; }

private:
    struct Bound {
        void* comp{nullptr};
        void* orig_leader{nullptr};
        std::string leader_name;
        bool  visible{false};
        Vec3  orig_loc{};
        Rot   orig_rot{};
        bool  have_orig{false};
        Vec3  wrist_to_pivot_local{};
        bool  have_wrist_offset{false};
        bool  moved{false};
        bool  leader_detached{false};
    };

    struct ArmBones {
        std::array<uint8_t, 8> upper{};
        std::array<uint8_t, 8> lower{};
        std::array<uint8_t, 8> hand{};
        std::array<uint8_t, 8> middle{};
        std::array<uint8_t, 8> index{};
        std::array<uint8_t, 8> pinky{};
        bool have_upper{false};
        bool have_lower{false};
        bool have_hand{false};
        bool have_fingers{false};
        bool ok() const { return have_upper && have_lower && have_hand; }
    };

    struct ReattachedComp {
        void* comp{nullptr};
        void* orig_parent{nullptr};
        std::array<uint8_t, 8> orig_socket{};
        bool  have_orig_socket{false};
    };

    void bind();
    bool ensure_poseable();
    void calibrate_hand_frames();
    void attach_comp_to_poseable(void* comp, ReattachedComp& slot);
    void restore_reattached(ReattachedComp& slot);
    void sync_hand_attachments();
    void apply_poseable_ik();
    void teardown_poseable();
    void apply_ik();
    void clear_ik();
    void apply_follow();
    void restore_follow();
    void log_ik_readback();
    void update_health();

    UevrHost& host_;
    ArmsConfig cfg_;
    ArmsMode active_mode_{ArmsMode::Off};
    bool user_disabled_poseable_{false};

    Bound bound_[2]{};
    // CharacterMesh0 + ABP_Manny_New + PoseableMeshComponent handles (never kept across pawn gen).
    void* char_mesh_{nullptr};
    void* anim_inst_{nullptr};
    void* prop_target_[2]{};
    bool  has_grabbed_tf_[2]{};
    bool  has_grab_weight_{false};
    bool  ik_dirty_{false};
    int   ik_log_count_{0};

    void* poseable_{nullptr};
    bool  poseable_init_attempted_{false};
    bool  poseable_verified_{false};
    bool  poseable_failed_{false};
    int   poseable_verify_tries_{0};
    bool  poseable_head_hidden_{false};
    bool  char_mesh_hidden_{false};
    uint8_t orig_anim_tick_opt_{0};
    bool  have_orig_anim_tick_opt_{false};
    int   poseable_log_count_{0};
    double last_ik_err_cm_[2]{-1.0, -1.0};

    ArmBones arm_bones_[2]{};
    std::array<uint8_t, 8> neck_bone_raw_{};
    std::array<uint8_t, 8> head_bone_raw_{};
    bool have_neck_bone_{false};
    bool have_head_bone_{false};

    ReattachedComp attached_equip_{};
    void*          attached_equip_actor_{nullptr};
    ReattachedComp attached_melee_{};
    bool           paused_for_mount_{false};

    Quat hand_mesh_frame_[2]{};
    bool have_hand_frame_[2]{};

    unsigned long long generation_{0};
    bool prev_key_{false};
    int  log_every_{0};

    diag::Status status_{diag::Status::Unsupported};
    std::string  status_detail_{"waiting for gameplay pawn"};
};

} // namespace cvr
