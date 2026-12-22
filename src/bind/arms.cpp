// CaretakerVR -- arms rig. See arms.hpp.
#include "bind/arms.hpp"

#include <windows.h>

#include <cstring>

#include "bind/ue.hpp"
#include "bind/uevr_host.hpp"
#include "core/log.hpp"
#include "core/seh.hpp"
#include "math/mathx.hpp"
#include "rig/ik.hpp"

namespace cvr {

using namespace cvr::mathx;

namespace {

const char* mode_name(ArmsMode m) {
    switch (m) {
        case ArmsMode::Auto:       return "auto";
        case ArmsMode::PoseableIk: return "poseable";
        case ArmsMode::Ik:         return "ik";
        case ArmsMode::Follow:     return "follow";
        case ArmsMode::Off:        return "off";
    }
    return "auto";
}

bool bone_world_location(ue::UObject* comp, const std::array<uint8_t, 8>& raw_fname, Vec3& out_world) {
    if (!ue::alive(comp)) return false;
    ue::Call sl(comp, L"GetSocketLocation");
    if (!sl || !sl.set_raw(L"InSocketName", raw_fname.data(), raw_fname.size())) return false;
    if (!sl.invoke()) return false;
    out_world = sl.get_vec();
    return is_sane(out_world);
}

bool poseable_bone_world_location(ue::UObject* pmc, const std::array<uint8_t, 8>& raw_fname, Vec3& out_world) {
    if (!ue::alive(pmc)) return false;
    ue::Call bl(pmc, L"GetBoneLocationByName");
    if (bl && bl.try_raw({L"BoneName", L"InBoneName"}, raw_fname.data(), raw_fname.size())) {
        bl.try_u8({L"BoneSpace", L"TransformSpace"}, 0 /* WorldSpace */);
        if (bl.invoke()) {
            out_world = bl.get_vec();
            if (is_sane(out_world)) return true;
        }
    }
    return bone_world_location(pmc, raw_fname, out_world);
}

bool write_poseable_bone_world(ue::UObject* pmc, const std::array<uint8_t, 8>& raw_fname,
                               const Vec3& pos, const Quat& rot) {
    if (!ue::alive(pmc) || !is_sane(pos) || !is_sane(rot)) return false;
    ue::Transform tf;
    tf.translation = pos;
    tf.rotation = q_normalized(rot);
    tf.scale = Vec3{1.0, 1.0, 1.0};

    ue::Call c(pmc, L"SetBoneTransformByName");
    if (!c) return false;
    if (!c.try_raw({L"BoneName", L"InBoneName"}, raw_fname.data(), raw_fname.size())) return false;
    if (!c.try_tf({L"InTransform", L"Transform", L"NewTransform"}, tf)) return false;
    c.try_u8({L"BoneSpace", L"TransformSpace"}, 0 /* EBoneSpaces::WorldSpace */);
    return c.invoke();
}

void set_owner_no_see(ue::UObject* comp, bool hide) {
    if (!ue::alive(comp)) return;
    ue::Call c(comp, L"SetOwnerNoSee");
    if (c && c.try_b({L"bNewOwnerNoSee", L"NewOwnerNoSee"}, hide)) {
        c.invoke();
    } else {
        ue::write_bool(comp, L"bOwnerNoSee", hide);
    }
}

void set_component_visible(ue::UObject* comp, bool visible) {
    if (!ue::alive(comp)) return;
    ue::Call c(comp, L"SetVisibility");
    if (c && c.try_b({L"bNewVisibility", L"NewVisibility"}, visible)) {
        c.try_b({L"bPropagateToChildren"}, false);
        c.invoke();
    }
}

bool compute_wrist_to_pivot_local(ue::UObject* comp, const std::array<uint8_t, 8>& raw_fname, Vec3& out_local) {
    Vec3 hand_world;
    if (!bone_world_location(comp, raw_fname, hand_world)) return false;
    const Vec3 comp_world = ue::component_location(comp);
    const Quat comp_q = q_from_rot(ue::component_rotation(comp));
    const Vec3 local = q_rotate(q_inverse(comp_q), comp_world - hand_world);
    if (!is_sane(local) || length(local) > 300.0) return false;
    out_local = local;
    return true;
}

} // namespace

bool ArmsModule::init() {
    if (cfg_.mode == ArmsMode::PoseableIk) active_mode_ = ArmsMode::PoseableIk;
    else if (cfg_.mode == ArmsMode::Ik) active_mode_ = ArmsMode::Ik;
    else if (cfg_.mode == ArmsMode::Follow) active_mode_ = ArmsMode::Follow;
    else active_mode_ = ArmsMode::Off;

    cvr::log::info("[arms] mode=%s, ik_space=%s, ik_weight=%.2f, detach_leader=%s (VR: Left Grip+Y toggles IK arms, F10 cycles)",
                   mode_name(cfg_.mode),
                   cfg_.ik_world_space ? "world" : "component",
                   cfg_.ik_weight,
                   cfg_.detach_leader_pose ? "true" : "false");
    return true;
}

void ArmsModule::toggle_poseable_ik() {
    if (active_mode_ == ArmsMode::PoseableIk) {
        teardown_poseable();
        user_disabled_poseable_ = true;
        active_mode_ = ArmsMode::Off;
        cvr::log::info("[arms] PoseableIk toggled OFF (CharacterMesh0 restored)");
    } else {
        clear_ik();
        restore_follow();
        user_disabled_poseable_ = false;
        poseable_failed_ = false;
        poseable_init_attempted_ = false;
        poseable_verified_ = false;
        poseable_verify_tries_ = 0;
        active_mode_ = ArmsMode::PoseableIk;
        cvr::log::info("[arms] PoseableIk toggled ON");
    }
    update_health();
}

void ArmsModule::apply_live_config(const ArmsConfig& cfg) {
    const ArmsMode prev_cfg_mode = cfg_.mode;
    cfg_ = cfg;
    if (cfg_.mode != prev_cfg_mode) {
        user_disabled_poseable_ = false;
        poseable_failed_ = false;
        if (cfg_.mode == ArmsMode::Off) {
            teardown_poseable();
            clear_ik();
            restore_follow();
            active_mode_ = ArmsMode::Off;
        } else if (cfg_.mode == ArmsMode::PoseableIk) {
            clear_ik();
            restore_follow();
            active_mode_ = ArmsMode::PoseableIk;
        } else if (cfg_.mode == ArmsMode::Ik) {
            teardown_poseable();
            restore_follow();
            active_mode_ = ArmsMode::Ik;
        } else if (cfg_.mode == ArmsMode::Follow) {
            teardown_poseable();
            clear_ik();
            active_mode_ = ArmsMode::Follow;
        } else if (cfg_.mode == ArmsMode::Auto) {
            active_mode_ = (host_.source() == PoseSource::VR && arm_bones_[0].ok() && arm_bones_[1].ok())
                ? ArmsMode::PoseableIk : ArmsMode::Off;
            if (active_mode_ == ArmsMode::Off) teardown_poseable();
        }
        update_health();
    }
}

std::string ArmsModule::active_mode_name() const {
    return mode_name(active_mode_);
}

std::string ArmsModule::attached_equip_name() const {
    auto* eq = static_cast<ue::UObject*>(attached_equip_actor_);
    return ue::alive(eq) ? ue::short_name(eq) : "none";
}

void ArmsModule::attach_comp_to_poseable(void* raw_comp, ReattachedComp& slot) {
    auto* comp = static_cast<ue::UObject*>(raw_comp);
    auto* pmc = static_cast<ue::UObject*>(poseable_);
    auto* cm = static_cast<ue::UObject*>(char_mesh_);
    if (!ue::alive(comp) || !ue::alive(pmc) || !arm_bones_[1].have_hand) return;

    slot = {};
    ue::Call gp(comp, L"GetAttachParent");
    ue::UObject* parent = (gp && gp.invoke()) ? gp.get_obj() : nullptr;
    slot.orig_parent = ue::alive(parent) ? static_cast<void*>(parent) : static_cast<void*>(cm);

    ue::Call gs(comp, L"GetAttachSocketName");
    if (gs && gs.invoke() && gs.get_raw(slot.orig_socket.data(), slot.orig_socket.size())) {
        slot.have_orig_socket = true;
    }

    std::array<uint8_t, 8> target_socket = arm_bones_[1].hand;
    if (slot.have_orig_socket) {
        ue::Call dse(pmc, L"DoesSocketExist");
        if (dse && dse.try_raw({L"InSocketName", L"SocketName"}, slot.orig_socket.data(), slot.orig_socket.size()) &&
            dse.invoke() && dse.get_b()) {
            target_socket = slot.orig_socket;
        }
    }

    ue::Call att(comp, L"K2_AttachToComponent");
    if (att) {
        att.try_obj({L"Parent"}, pmc);
        att.try_raw({L"SocketName"}, target_socket.data(), target_socket.size());
        att.try_u8({L"LocationRule"}, 0 /* KeepRelativeTransform */);
        att.try_u8({L"RotationRule"}, 0);
        att.try_u8({L"ScaleRule"}, 0);
        att.try_b({L"bWeldSimulatedBodies"}, false);
        if (att.invoke()) {
            slot.comp = comp;
        }
    }
}

void ArmsModule::restore_reattached(ReattachedComp& slot) {
    auto* comp = static_cast<ue::UObject*>(slot.comp);
    auto* orig_parent = static_cast<ue::UObject*>(slot.orig_parent);
    if (ue::alive(comp) && ue::alive(orig_parent)) {
        ue::Call att(comp, L"K2_AttachToComponent");
        if (att) {
            att.try_obj({L"Parent"}, orig_parent);
            if (slot.have_orig_socket) {
                att.try_raw({L"SocketName"}, slot.orig_socket.data(), slot.orig_socket.size());
            }
            att.try_u8({L"LocationRule"}, 0 /* KeepRelativeTransform */);
            att.try_u8({L"RotationRule"}, 0);
            att.try_u8({L"ScaleRule"}, 0);
            att.try_b({L"bWeldSimulatedBodies"}, false);
            att.invoke();
        }
    }
    slot = {};
}

void ArmsModule::sync_hand_attachments() {
    if (!poseable_verified_ || !ue::alive(static_cast<ue::UObject*>(poseable_))) return;

    ue::UObject* eq = host_.active_equipped_actor();
    if (static_cast<void*>(eq) != attached_equip_actor_) {
        restore_reattached(attached_equip_);
        attached_equip_actor_ = static_cast<void*>(eq);
        if (ue::alive(eq)) {
            ue::Call k2root(eq, L"K2_GetRootComponent");
            ue::UObject* root = (k2root && k2root.invoke()) ? k2root.get_obj() : nullptr;
            if (!ue::alive(root)) root = ue::read_object(eq, L"Root");
            if (ue::alive(root)) {
                attach_comp_to_poseable(root, attached_equip_);
                cvr::log::info("[arms-ik] attached equipped actor %s to tracked VR right hand",
                               ue::short_name(eq).c_str());
            }
        }
    }

    if (attached_melee_.comp == nullptr) {
        ue::UObject* melee = host_.melee_weapon_mesh();
        if (ue::alive(melee)) {
            attach_comp_to_poseable(melee, attached_melee_);
            if (attached_melee_.comp != nullptr) {
                cvr::log::info("[arms-ik] attached MeleeWeaponMesh to tracked VR right hand");
            }
        }
    }
}

void ArmsModule::update_health() {
    const bool have_ik = ue::alive(static_cast<ue::UObject*>(anim_inst_)) &&
                         (has_grabbed_tf_[0] || prop_target_[0] != nullptr ||
                          has_grabbed_tf_[1] || prop_target_[1] != nullptr);
    const bool any_arm = (bound_[0].comp != nullptr || bound_[1].comp != nullptr);

    if (active_mode_ == ArmsMode::PoseableIk) {
        if (poseable_verified_ && ue::alive(static_cast<ue::UObject*>(poseable_))) {
            status_ = diag::Status::Resolved;
            status_detail_ = "UPoseableMeshComponent both-hand 2-bone IK verified and active (CharacterMesh0 owner-hidden)";
        } else if (arm_bones_[0].ok() && arm_bones_[1].ok()) {
            status_ = diag::Status::Degraded;
            status_detail_ = "UPoseableMeshComponent 2-bone IK initializing / awaiting readback verification";
        } else {
            status_ = diag::Status::Unsupported;
            status_detail_ = "PoseableIk requested but upperarm/lowerarm/hand bones missing on CharacterMesh0";
        }
        return;
    }

    if (active_mode_ == ArmsMode::Ik) {
        if (have_ik) {
            status_ = diag::Status::Resolved;
            status_detail_ = std::string("ABP_Manny_New IK driving active (space=") +
                             (cfg_.ik_world_space ? "world" : "component") +
                             ", weight=" + std::to_string(cfg_.ik_weight) + ")";
        } else {
            status_ = diag::Status::Unsupported;
            status_detail_ = "IK mode requested but ABP_Manny_New hand target properties were not found";
        }
        return;
    }

    if (active_mode_ == ArmsMode::Follow) {
        const bool any_leader = (bound_[0].orig_leader != nullptr) || (bound_[1].orig_leader != nullptr);
        status_ = (any_arm && !(any_leader && !cfg_.detach_leader_pose))
                  ? diag::Status::Resolved
                  : diag::Status::Degraded;
        status_detail_ = any_arm ? "experimental wrist-offset follow active on SK_LeftArm/SK_RightArm"
                                 : "follow mode active but arm meshes missing";
        return;
    }

    if (!any_arm && !have_ik && !arm_bones_[0].ok()) {
        status_ = diag::Status::Unsupported;
        status_detail_ = "no arm meshes or CharacterMesh0 arm bones found";
        return;
    }

    status_ = diag::Status::Degraded;
    status_detail_ = poseable_failed_
        ? "PoseableMeshComponent IK self-test failed; CharacterMesh0 kept visible (check CaretakerVR.log)"
        : "arms left intact (auto-enables PoseableIk in VR; Left Grip+Y or F10 toggles)";
}

void ArmsModule::bind() {
    teardown_poseable();
    clear_ik();
    restore_follow();
    generation_ = host_.pawn_generation();
    ue::UObject* pawn = host_.pawn_object();
    const char* hand_bones[2]{"hand_l", "hand_r"};

    bool any_leader = false;
    bool any_visible = false;

    for (int i = 0; i < 2; ++i) {
        bound_[i] = {};
        ue::UObject* c = ue::component_named(pawn, cfg_.component[i]);
        if (!ue::alive(c)) continue;
        bound_[i].comp = c;
        bound_[i].have_orig = ue::read_relative(c, bound_[i].orig_loc, bound_[i].orig_rot);

        ue::UObject* leader = ue::read_object(c, L"LeaderPoseComponent");
        if (leader == nullptr) leader = ue::read_object(c, L"MasterPoseComponent");
        bound_[i].orig_leader = leader;
        if (leader != nullptr) {
            bound_[i].leader_name = ue::short_name(leader);
            any_leader = true;
        }

        ue::Call vis(c, L"IsVisible");
        bound_[i].visible = vis.invoke() && vis.get_b();
        if (bound_[i].visible) any_visible = true;

        std::array<uint8_t, 8> raw{};
        if (ue::find_raw_bone_fname(c, hand_bones[i], raw.data())) {
            bound_[i].have_wrist_offset = compute_wrist_to_pivot_local(c, raw, bound_[i].wrist_to_pivot_local);
        }
    }

    // Resolve CharacterMesh0 + bone FNames + ABP_Manny_New IK properties.
    char_mesh_ = nullptr;
    anim_inst_ = nullptr;
    poseable_ = nullptr;
    poseable_init_attempted_ = false;
    poseable_verified_ = false;
    poseable_failed_ = false;
    poseable_verify_tries_ = 0;
    poseable_head_hidden_ = false;
    char_mesh_hidden_ = false;
    have_orig_anim_tick_opt_ = false;
    poseable_log_count_ = 0;

    prop_target_[0] = prop_target_[1] = nullptr;
    has_grabbed_tf_[0] = has_grabbed_tf_[1] = false;
    has_grab_weight_ = false;
    ik_log_count_ = 0;
    arm_bones_[0] = {};
    arm_bones_[1] = {};
    have_neck_bone_ = false;
    have_head_bone_ = false;
    have_hand_frame_[0] = have_hand_frame_[1] = false;

    ue::UObject* cm = ue::component_named(pawn, "CharacterMesh0");
    if (ue::alive(cm)) {
        char_mesh_ = cm;
        const char* sfx[2]{"_l", "_r"};
        for (int i = 0; i < 2; ++i) {
            ArmBones& ab = arm_bones_[i];
            ab.have_upper = ue::find_raw_bone_fname(cm, std::string("upperarm") + sfx[i], ab.upper.data());
            ab.have_lower = ue::find_raw_bone_fname(cm, std::string("lowerarm") + sfx[i], ab.lower.data());
            ab.have_hand  = ue::find_raw_bone_fname(cm, std::string("hand") + sfx[i], ab.hand.data());
            const bool m = ue::find_raw_bone_fname(cm, std::string("middle_01") + sfx[i], ab.middle.data());
            const bool ix = ue::find_raw_bone_fname(cm, std::string("index_01") + sfx[i], ab.index.data());
            const bool pk = ue::find_raw_bone_fname(cm, std::string("pinky_01") + sfx[i], ab.pinky.data());
            ab.have_fingers = m && ix && pk;
        }
        have_neck_bone_ = ue::find_raw_bone_fname(cm, "neck_01", neck_bone_raw_.data());
        have_head_bone_ = ue::find_raw_bone_fname(cm, "Head", head_bone_raw_.data());

        ue::Call ga(cm, L"GetAnimInstance");
        if (ga && ga.invoke()) {
            ue::UObject* ai = ga.get_obj();
            if (ue::alive(ai)) {
                anim_inst_ = ai;
                auto* cls = reinterpret_cast<ue::UStruct*>(ai->get_class());
                prop_target_[0] = ue::find_property_prefix(cls, L"__CustomProperty_TargetLeft_");
                prop_target_[1] = ue::find_property_prefix(cls, L"__CustomProperty_TargetRight_");
                has_grabbed_tf_[0] = ue::has_property(ai, L"GrabbedTransformLeft");
                has_grabbed_tf_[1] = ue::has_property(ai, L"GrabbedTransformRight");
                has_grab_weight_ = ue::has_property(ai, L"GrabWeight");
            }
        }
    }

    cvr::log::info("[arms] CharacterMesh0=%s anim=%s armBones(L/R)=%d/%d fingers(L/R)=%d/%d neck/head=%d/%d",
                   char_mesh_ ? "ok" : "missing",
                   anim_inst_ ? ue::class_name(static_cast<ue::UObject*>(anim_inst_)).c_str() : "null",
                   (int)arm_bones_[0].ok(), (int)arm_bones_[1].ok(),
                   (int)arm_bones_[0].have_fingers, (int)arm_bones_[1].have_fingers,
                   (int)have_neck_bone_, (int)have_head_bone_);

    if (cfg_.mode == ArmsMode::Auto) {
        if (host_.source() == PoseSource::VR && !user_disabled_poseable_ && arm_bones_[0].ok() && arm_bones_[1].ok()) {
            active_mode_ = ArmsMode::PoseableIk;
            cvr::log::info("[arms] auto mode: VR active -> enabling PoseableIk for both arms");
        } else if (!any_leader && any_visible) {
            active_mode_ = ArmsMode::Follow;
        } else {
            active_mode_ = ArmsMode::Off;
            cvr::log::info("[arms] auto mode: body left intact (auto-activates PoseableIk in VR)");
        }
    } else {
        active_mode_ = cfg_.mode;
    }
    update_health();
}

void ArmsModule::calibrate_hand_frames() {
    auto* cm = static_cast<ue::UObject*>(char_mesh_);
    if (!ue::alive(cm)) return;
    for (int i = 0; i < 2; ++i) {
        if (have_hand_frame_[i]) continue;
        const ArmBones& ab = arm_bones_[i];
        if (!ab.have_hand || !ab.have_fingers) continue;
        ue::Transform htf;
        Vec3 mp, ip, pp;
        if (ue::read_bone_world_transform(cm, ab.hand.data(), htf) &&
            bone_world_location(cm, ab.middle, mp) &&
            bone_world_location(cm, ab.index, ip) &&
            bone_world_location(cm, ab.pinky, pp)) {
            bool ok = false;
            const Quat frame = rig::compute_hand_mesh_frame(htf.translation, htf.rotation, mp, ip, pp, &ok);
            if (ok) {
                hand_mesh_frame_[i] = frame;
                have_hand_frame_[i] = true;
                cvr::log::info("[arms-ik] calibrated %s hand finger basis", i == 0 ? "L" : "R");
            }
        }
    }
}

bool ArmsModule::ensure_poseable() {
    if (ue::alive(static_cast<ue::UObject*>(poseable_))) {
        return true;
    }
    if (poseable_init_attempted_ || poseable_failed_) return false;
    poseable_init_attempted_ = true;

    auto* cm = static_cast<ue::UObject*>(char_mesh_);
    ue::UObject* pawn = host_.pawn_object();
    if (!ue::alive(cm) || !ue::alive(pawn)) {
        poseable_failed_ = true;
        return false;
    }

    ue::UClass* pmc_cls = ue::find_class(L"Class /Script/Engine.PoseableMeshComponent");
    if (pmc_cls == nullptr) {
        cvr::log::error("[arms-ik] Class /Script/Engine.PoseableMeshComponent not found");
        poseable_failed_ = true;
        return false;
    }

    ue::UObject* pmc = nullptr;
    cvr::seh::call([&] {
        try {
            pmc = ue::API::get()->add_component_by_class(pawn, pmc_cls, false);
        } catch (...) {
            pmc = nullptr;
        }
    });
    if (!ue::alive(pmc)) {
        cvr::log::error("[arms-ik] add_component_by_class(PoseableMeshComponent) returned null");
        poseable_failed_ = true;
        return false;
    }

    // Attach to CharacterMesh0 with SnapToTarget (Location=2, Rotation=2, Scale=2).
    ue::Call att(pmc, L"K2_AttachToComponent");
    if (att) {
        att.try_obj({L"Parent"}, cm);
        att.try_u8({L"LocationRule"}, 2);
        att.try_u8({L"RotationRule"}, 2);
        att.try_u8({L"ScaleRule"}, 2);
        att.try_b({L"bWeldSimulatedBodies"}, false);
        att.invoke();
    }

    // Mirror skeletal mesh asset from CharacterMesh0.
    ue::UObject* mesh_asset = ue::read_object(cm, L"SkeletalMeshAsset");
    if (mesh_asset == nullptr) mesh_asset = ue::read_object(cm, L"SkeletalMesh");
    bool mesh_set = false;
    if (ue::alive(mesh_asset)) {
        ue::Call sa(pmc, L"SetSkinnedAssetAndUpdate");
        if (sa && sa.try_obj({L"NewMesh", L"NewSkinnedAsset", L"InSkinnedAsset"}, mesh_asset)) {
            sa.try_b({L"bReinitPose"}, true);
            mesh_set = sa.invoke();
        }
        if (!mesh_set) {
            ue::Call sm(pmc, L"SetSkeletalMesh");
            if (sm && sm.try_obj({L"NewMesh"}, mesh_asset)) {
                sm.try_b({L"bReinitPose"}, true);
                mesh_set = sm.invoke();
            }
        }
    }

    // Copy all materials from CharacterMesh0 so armor/gloves look identical.
    ue::Call nm(cm, L"GetNumMaterials");
    int mat_count = 0;
    if (nm && nm.invoke()) {
        mat_count = nm.get_i32();
        for (int i = 0; i < mat_count && i < 32; ++i) {
            ue::Call gm(cm, L"GetMaterial");
            if (!gm) break;
            gm.i32(L"ElementIndex", i);
            if (!gm.invoke()) continue;
            ue::UObject* mat = gm.get_obj();
            if (!ue::alive(mat)) continue;
            ue::Call setm(pmc, L"SetMaterial");
            if (setm) {
                setm.i32(L"ElementIndex", i).obj(L"Material", mat);
                setm.invoke();
            }
        }
    }

    // Disable collision & shadows so visual IK arms never block traces or cast duplicate shadows.
    ue::Call col(pmc, L"SetCollisionEnabled");
    if (col) {
        col.try_u8({L"NewType"}, 0 /* NoCollision */);
        col.invoke();
    }
    ue::Call shd(pmc, L"SetCastShadow");
    if (shd) {
        shd.try_b({L"NewCastShadow"}, false);
        shd.invoke();
    }

    // Keep CharacterMesh0 ticking bones even when bOwnerNoSee is enabled later.
    if (!have_orig_anim_tick_opt_) {
        have_orig_anim_tick_opt_ = ue::read_byte(cm, L"VisibilityBasedAnimTickOption", orig_anim_tick_opt_);
    }
    ue::write_byte(cm, L"VisibilityBasedAnimTickOption", 0 /* AlwaysTickPoseAndRefreshBones */);

    poseable_ = pmc;
    poseable_head_hidden_ = false;
    poseable_verified_ = false;
    poseable_verify_tries_ = 0;
    cvr::log::info("[arms-ik] spawned UPoseableMeshComponent %s (mesh_set=%s, materials=%d)",
                   ue::short_name(pmc).c_str(), mesh_set ? "true" : "false", mat_count);
    if (!mesh_set) {
        poseable_failed_ = true;
        return false;
    }
    return true;
}

void ArmsModule::teardown_poseable() {
    restore_reattached(attached_equip_);
    attached_equip_actor_ = nullptr;
    restore_reattached(attached_melee_);

    auto* cm = static_cast<ue::UObject*>(char_mesh_);
    if (char_mesh_hidden_ && ue::alive(cm)) {
        set_owner_no_see(cm, false);
        if (have_orig_anim_tick_opt_) {
            ue::write_byte(cm, L"VisibilityBasedAnimTickOption", orig_anim_tick_opt_);
        }
    }
    char_mesh_hidden_ = false;

    auto* pmc = static_cast<ue::UObject*>(poseable_);
    if (ue::alive(pmc)) {
        set_component_visible(pmc, false);
    }
    poseable_verified_ = false;
    poseable_verify_tries_ = 0;
}

void ArmsModule::apply_poseable_ik() {
    auto* cm = static_cast<ue::UObject*>(char_mesh_);
    if (!ue::alive(cm)) return;
    if (!arm_bones_[0].ok() || !arm_bones_[1].ok()) return;

    // Vehicle / ladder safety guard: keep native mount & climb rigs untouched.
    const bool mounted = host_.in_vehicle() || host_.is_using_ladder();
    if (mounted) {
        if (poseable_verified_ || char_mesh_hidden_ || ue::alive(static_cast<ue::UObject*>(poseable_))) {
            teardown_poseable();
        }
        if (!paused_for_mount_) {
            paused_for_mount_ = true;
            cvr::log::info("[arms-ik] paused PoseableIk while mounted/climbing");
        }
        return;
    }
    if (paused_for_mount_) {
        paused_for_mount_ = false;
        cvr::log::info("[arms-ik] resumed PoseableIk after exiting vehicle/ladder");
    }

    if (!ensure_poseable()) {
        if (poseable_failed_) {
            teardown_poseable();
            active_mode_ = ArmsMode::Off;
            update_health();
        }
        return;
    }

    auto* pmc = static_cast<ue::UObject*>(poseable_);
    set_component_visible(pmc, true);

    // 1. Mirror CharacterMesh0's freshly evaluated pose (legs/torso/idle).
    ue::Call cp(pmc, L"CopyPoseFromSkeletalComponent");
    if (!cp || !cp.try_obj({L"InComponentToCopy", L"SkeletalMeshComponent"}, cm) || !cp.invoke()) {
        if (++poseable_verify_tries_ >= 5) {
            cvr::log::error("[arms-ik] CopyPoseFromSkeletalComponent failed; reverting to CharacterMesh0");
            poseable_failed_ = true;
            teardown_poseable();
            active_mode_ = ArmsMode::Off;
            update_health();
        }
        return;
    }

    // 2. Calibrate finger bases once from the live animated pose.
    if (!have_hand_frame_[0] || !have_hand_frame_[1]) {
        calibrate_hand_frames();
    }

    // 3. Hide head/neck ONLY on the poseable clone (never touch CharacterMesh0's Head!).
    if (have_neck_bone_) {
        ue::Call sc(pmc, L"SetBoneScaleByName");
        if (sc && sc.try_raw({L"BoneName", L"InBoneName"}, neck_bone_raw_.data(), 8) &&
            sc.try_vec({L"InScale3D", L"Scale3D"}, Vec3{0.0, 0.0, 0.0})) {
            sc.try_u8({L"BoneSpace", L"TransformSpace"}, 1 /* ComponentSpace */);
            sc.invoke();
        }
        if (!poseable_head_hidden_) {
            ue::Call hb(pmc, L"HideBoneByName");
            if (hb && hb.try_raw({L"BoneName", L"InBoneName"}, neck_bone_raw_.data(), 8)) {
                hb.try_u8({L"PhysBodyOption"}, 0 /* PBO_None */);
                hb.invoke();
            }
            poseable_head_hidden_ = true;
        }
    }
    if (have_head_bone_) {
        ue::Call sc(pmc, L"SetBoneScaleByName");
        if (sc && sc.try_raw({L"BoneName", L"InBoneName"}, head_bone_raw_.data(), 8) &&
            sc.try_vec({L"InScale3D", L"Scale3D"}, Vec3{0.0, 0.0, 0.0})) {
            sc.try_u8({L"BoneSpace", L"TransformSpace"}, 1 /* ComponentSpace */);
            sc.invoke();
        }
    }

    // 4. Yaw-only body frame for natural outward/downward elbow pole hints.
    const HandPose hmd = host_.hmd();
    const double body_yaw_deg = hmd.valid ? q_to_rot(hmd.rot).yaw : host_.pawn_rotation().yaw;
    const Quat body_q = q_from_rot(Rot{0.0, body_yaw_deg, 0.0});
    const Vec3 body_fwd = q_forward(body_q);
    const Vec3 body_right = q_right(body_q);
    const Vec3 body_up{0.0, 0.0, 1.0};

    // 5. Solve and write both arms in strict parent-to-child order.
    rig::ArmIkOutput sols[2]{};
    bool written_ok[2]{};
    for (int i = 0; i < 2; ++i) {
        const Side s = i == 0 ? Side::Left : Side::Right;
        const HandPose h = host_.hand(s);
        if (!h.valid) continue;

        const ArmBones& ab = arm_bones_[i];
        ue::Transform utf, ltf, htf;
        if (!ue::read_bone_world_transform(cm, ab.upper.data(), utf) ||
            !ue::read_bone_world_transform(cm, ab.lower.data(), ltf) ||
            !ue::read_bone_world_transform(cm, ab.hand.data(), htf)) {
            continue;
        }

        const Quat target_rot = q_normalized(q_mul(h.rot, q_from_rot(cfg_.rot_offset[i])));
        const Vec3 target_pos = h.pos + q_rotate(target_rot, cfg_.offset[i]);

        rig::ArmIkInput in;
        in.side = s;
        in.upper_pos = utf.translation;
        in.lower_pos = ltf.translation;
        in.hand_pos  = htf.translation;
        in.upper_rot = utf.rotation;
        in.lower_rot = ltf.rotation;
        in.hand_rot  = htf.rotation;
        in.target_pos = target_pos;
        in.target_rot = target_rot;
        in.body_fwd   = body_fwd;
        in.body_right = body_right;
        in.body_up    = body_up;
        in.hand_mesh_frame = hand_mesh_frame_[i];
        in.has_hand_mesh_frame = have_hand_frame_[i];

        sols[i] = rig::solve_two_bone_arm_world(in);
        if (!sols[i].valid) continue;

        const bool ok1 = write_poseable_bone_world(pmc, ab.upper, sols[i].upper_pos, sols[i].upper_rot);
        const bool ok2 = write_poseable_bone_world(pmc, ab.lower, sols[i].lower_pos, sols[i].lower_rot);
        const bool ok3 = write_poseable_bone_world(pmc, ab.hand,  sols[i].hand_pos,  sols[i].hand_rot);
        written_ok[i] = ok1 && ok2 && ok3;
    }

    // 6. Self-test gate before hiding CharacterMesh0 for owner.
    if (!poseable_verified_ && sols[1].valid && written_ok[1]) {
        Vec3 rb_r;
        if (poseable_bone_world_location(pmc, arm_bones_[1].hand, rb_r)) {
            const double err_r = distance(rb_r, sols[1].hand_pos);
            if (err_r < 15.0) {
                poseable_verified_ = true;
                set_owner_no_see(cm, true);
                char_mesh_hidden_ = true;
                cvr::log::info("[arms-ik] PoseableMeshComponent 2-bone IK VERIFIED (R_err=%.1fcm); hiding CharacterMesh0 for owner", err_r);
                update_health();
            } else if (++poseable_verify_tries_ >= 5) {
                cvr::log::error("[arms-ik] self-test FAILED after 5 tries (R_err=%.1fcm rb=(%.1f,%.1f,%.1f) target=(%.1f,%.1f,%.1f)); keeping CharacterMesh0 visible",
                                err_r, rb_r.x, rb_r.y, rb_r.z,
                                sols[1].hand_pos.x, sols[1].hand_pos.y, sols[1].hand_pos.z);
                poseable_failed_ = true;
                teardown_poseable();
                active_mode_ = ArmsMode::Off;
                update_health();
            }
        } else if (++poseable_verify_tries_ >= 5) {
            cvr::log::error("[arms-ik] self-test readback unavailable after 5 tries; keeping CharacterMesh0 visible");
            poseable_failed_ = true;
            teardown_poseable();
            active_mode_ = ArmsMode::Off;
            update_health();
        }
    }

    // 7. Keep active equipped weapon/tool & melee mesh attached to tracked VR right hand.
    sync_hand_attachments();

    // 8. Periodic error telemetry (always update cached error for dashboard).
    for (int i = 0; i < 2; ++i) {
        if (!sols[i].valid) { last_ik_err_cm_[i] = -1.0; continue; }
        Vec3 rb;
        if (poseable_bone_world_location(pmc, arm_bones_[i].hand, rb)) {
            last_ik_err_cm_[i] = distance(rb, sols[i].hand_pos);
        }
    }
    if (poseable_log_count_ < 5 || (poseable_log_count_ % 300) == 0) {
        cvr::log::info("[arms-ik] poseable L_err=%.1fcm R_err=%.1fcm verified=%d",
                       last_ik_err_cm_[0], last_ik_err_cm_[1], (int)poseable_verified_);
    }
    ++poseable_log_count_;
}

void ArmsModule::clear_ik() {
    auto* ai = static_cast<ue::UObject*>(anim_inst_);
    if (ik_dirty_ && has_grab_weight_ && ue::alive(ai)) {
        ue::write_real(ai, L"GrabWeight", 0.0);
    }
    ik_dirty_ = false;
    ik_log_count_ = 0;
}

void ArmsModule::apply_ik() {
    auto* cm = static_cast<ue::UObject*>(char_mesh_);
    auto* ai = static_cast<ue::UObject*>(anim_inst_);
    if (!ue::alive(cm) || !ue::alive(ai)) return;

    const Vec3 cm_loc = ue::component_location(cm);
    const Quat cm_q   = q_from_rot(ue::component_rotation(cm));
    const Quat cm_inv = q_inverse(cm_q);

    bool any_written = false;
    const wchar_t* grabbed_names[2]{L"GrabbedTransformLeft", L"GrabbedTransformRight"};

    for (int i = 0; i < 2; ++i) {
        const Side s = i == 0 ? Side::Left : Side::Right;
        const HandPose h = host_.hand(s);
        if (!h.valid) continue;

        const Vec3 sh = host_.shoulder(s);
        const Vec3 target_world = sh + clamp_length(h.pos - sh, cfg_.max_reach_cm);
        const Quat rot_world = q_mul(h.rot, q_from_rot(cfg_.rot_offset[i]));

        ue::Transform tf;
        if (cfg_.ik_world_space) {
            tf.translation = target_world + q_rotate(rot_world, cfg_.offset[i]);
            tf.rotation = rot_world;
        } else {
            tf.translation = q_rotate(cm_inv, (target_world + q_rotate(rot_world, cfg_.offset[i])) - cm_loc);
            tf.rotation = q_normalized(q_mul(cm_inv, rot_world));
        }
        tf.scale = Vec3{1.0, 1.0, 1.0};

        if (has_grabbed_tf_[i]) {
            any_written |= ue::write_transform(ai, grabbed_names[i], tf);
        }
        if (prop_target_[i] != nullptr) {
            any_written |= ue::write_transform(ai, static_cast<ue::FProperty*>(prop_target_[i]), tf);
        }
    }

    if (any_written) {
        if (has_grab_weight_) ue::write_real(ai, L"GrabWeight", cfg_.ik_weight);
        ik_dirty_ = true;
    }
}

void ArmsModule::log_ik_readback() {
    if (ik_log_count_ >= 5 && (ik_log_count_ % 300) != 0) {
        ++ik_log_count_;
        return;
    }
    ++ik_log_count_;
    auto* cm = static_cast<ue::UObject*>(char_mesh_);
    auto* ai = static_cast<ue::UObject*>(anim_inst_);
    if (!ue::alive(cm) || !ue::alive(ai)) return;

    double err[2]{-1.0, -1.0};
    for (int i = 0; i < 2; ++i) {
        if (!arm_bones_[i].have_hand) continue;
        const HandPose h = host_.hand(i == 0 ? Side::Left : Side::Right);
        if (!h.valid) continue;
        Vec3 bw;
        if (bone_world_location(cm, arm_bones_[i].hand, bw)) {
            err[i] = length(bw - h.pos);
        }
    }
    double gw = -1.0;
    ue::read_real(ai, L"GrabWeight", gw);
    cvr::log::info("[arms-ik] abp space=%s L_err=%.1fcm R_err=%.1fcm GrabWeight_readback=%.2f",
                   cfg_.ik_world_space ? "world" : "component", err[0], err[1], gw);
}

void ArmsModule::apply_follow() {
    for (int i = 0; i < 2; ++i) {
        Bound& b = bound_[i];
        auto* c = static_cast<ue::UObject*>(b.comp);
        if (c == nullptr) continue;
        if (!ue::alive(c)) { b.comp = nullptr; continue; }

        if (cfg_.detach_leader_pose && b.orig_leader != nullptr && !b.leader_detached) {
            ue::Call slp(c, L"SetLeaderPoseComponent");
            if (slp) {
                slp.obj(L"NewLeaderBoneComponent", nullptr);
                if (slp.invoke()) b.leader_detached = true;
            }
        }

        const HandPose h = host_.hand(i == 0 ? Side::Left : Side::Right);
        if (!h.valid) continue;
        const Quat q = q_mul(h.rot, q_from_rot(cfg_.rot_offset[i]));
        const Vec3 local_pivot = cfg_.offset[i] + (b.have_wrist_offset ? b.wrist_to_pivot_local : Vec3{});
        const Vec3 pos = h.pos + q_rotate(q, local_pivot);
        if (ue::set_component_world(c, pos, q_to_rot(q))) {
            b.moved = true;
        }
    }
}

void ArmsModule::restore_follow() {
    for (auto& b : bound_) {
        auto* c = static_cast<ue::UObject*>(b.comp);
        if (ue::alive(c)) {
            if (b.leader_detached && b.orig_leader != nullptr && ue::alive(static_cast<ue::UObject*>(b.orig_leader))) {
                ue::Call slp(c, L"SetLeaderPoseComponent");
                if (slp) {
                    slp.obj(L"NewLeaderBoneComponent", static_cast<ue::UObject*>(b.orig_leader));
                    slp.invoke();
                }
                b.leader_detached = false;
            }
            if (b.moved && b.have_orig) {
                ue::set_component_relative(c, b.orig_loc, b.orig_rot);
            }
        }
        b.moved = false;
    }
}

void ArmsModule::reset() {
    teardown_poseable();
    clear_ik();
    restore_follow();
    for (auto& b : bound_) b = {};
    char_mesh_ = nullptr;
    anim_inst_ = nullptr;
    poseable_ = nullptr;
    poseable_init_attempted_ = false;
    poseable_verified_ = false;
    poseable_failed_ = false;
    poseable_verify_tries_ = 0;
    poseable_head_hidden_ = false;
    char_mesh_hidden_ = false;
    have_orig_anim_tick_opt_ = false;
    paused_for_mount_ = false;
    attached_equip_actor_ = nullptr;
    prop_target_[0] = prop_target_[1] = nullptr;
    arm_bones_[0] = {};
    arm_bones_[1] = {};
    have_hand_frame_[0] = have_hand_frame_[1] = false;
    generation_ = 0;
    status_ = diag::Status::Unsupported;
    status_detail_ = "reset (waiting for gameplay pawn)";
}

void ArmsModule::tick(float) {
    // Keep PoseableIk dormant on flatscreen in auto mode, while allowing explicit
    // runtime arms_mode=poseable tests via telemetry sim_override.
    if (cfg_.mode == ArmsMode::Auto && host_.source() != PoseSource::VR) {
        if (active_mode_ == ArmsMode::PoseableIk) {
            teardown_poseable();
            active_mode_ = ArmsMode::Off;
            cvr::log::info("[arms] VR inactive -> tore down PoseableIk, returned dormant");
            update_health();
        } else if (host_.world_ready() && status_detail_ != "dormant (flatscreen mode -- zero interference)") {
            status_ = diag::Status::Degraded;
            status_detail_ = "dormant (flatscreen mode -- zero interference)";
        }
        prev_key_ = false;
        return;
    }
    if (cfg_.mode == ArmsMode::PoseableIk && host_.source() == PoseSource::None) {
        return;
    }

    const bool key = ue::game_window_focused() && (::GetAsyncKeyState(VK_F10) & 0x8000) != 0;
    if (key && !prev_key_) {
        if (active_mode_ == ArmsMode::Off) {
            user_disabled_poseable_ = false;
            poseable_failed_ = false;
            poseable_init_attempted_ = false;
            active_mode_ = ArmsMode::PoseableIk;
        } else if (active_mode_ == ArmsMode::PoseableIk) {
            teardown_poseable();
            active_mode_ = ArmsMode::Ik;
        } else if (active_mode_ == ArmsMode::Ik) {
            clear_ik();
            active_mode_ = ArmsMode::Follow;
        } else {
            restore_follow();
            active_mode_ = ArmsMode::Off;
        }
        cvr::log::info("[arms] F10: active_mode=%s", mode_name(active_mode_));
        update_health();
    }
    prev_key_ = key;

    if (!host_.world_ready()) return;
    if (generation_ != host_.pawn_generation()) bind();

    // Auto-enable PoseableIk as soon as VR becomes active on an already-bound pawn.
    if (cfg_.mode == ArmsMode::Auto && host_.source() == PoseSource::VR &&
        active_mode_ == ArmsMode::Off && !user_disabled_poseable_ && !poseable_failed_ &&
        arm_bones_[0].ok() && arm_bones_[1].ok()) {
        active_mode_ = ArmsMode::PoseableIk;
        cvr::log::info("[arms] VR became active -> enabling PoseableIk for both arms");
        update_health();
    }

    if (active_mode_ == ArmsMode::Ik) {
        apply_ik();
        log_ik_readback();
    } else if (active_mode_ == ArmsMode::Follow) {
        apply_follow();
    }

    if (++log_every_ >= 600) {
        log_every_ = 0;
        const HandPose r = host_.hand(Side::Right);
        cvr::log::info("[arms] mode=%s source=%s verified=%d R=(%.1f,%.1f,%.1f)",
                       mode_name(active_mode_), to_string(host_.source()),
                       (int)poseable_verified_, r.pos.x, r.pos.y, r.pos.z);
    }
}

void ArmsModule::post_tick() {
    if (!host_.world_ready()) return;
    cvr::seh::call([&] {
        try {
            if (active_mode_ == ArmsMode::PoseableIk) {
                apply_poseable_ik();
            } else if (active_mode_ == ArmsMode::Ik) {
                apply_ik();
            }
        } catch (...) {
        }
    });
}

} // namespace cvr
