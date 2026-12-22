// CaretakerVR -- in-game probe v3. See probe.hpp.
//
// Every section runs inside cvr::seh::call() + try/catch so a bad pointer or
// engine quirk can never abort the report or escape into UEVR's APIProxy.
#include "bind/probe.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include "bind/ue.hpp"
#include "bind/uevr_host.hpp"
#include "core/log.hpp"
#include "core/seh.hpp"
#include "math/mathx.hpp"

namespace cvr {

using namespace cvr::ue;
using namespace cvr::mathx;

namespace {

struct Out {
    std::string s;
    void line(const std::string& t = {}) { s += t; s += "\r\n"; }
};

std::string fmt(const char* f, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof(buf), f, ap);
    va_end(ap);
    return buf;
}

template <typename Fn>
void run_section(Out& o, const char* label, Fn&& fn) {
    std::uint32_t code = 0;
    std::string cpp_err;
    const bool ok = cvr::seh::call([&] {
        try {
            fn();
        } catch (const std::exception& e) {
            cpp_err = e.what();
        } catch (...) {
            cpp_err = "unknown C++ exception";
        }
    }, &code);
    if (!ok) {
        o.line(fmt("  [FAULT in %s: SEH 0x%08X]", label, static_cast<unsigned>(code)));
        cvr::log::error("[probe] SEH 0x%08X in section %s", static_cast<unsigned>(code), label);
    } else if (!cpp_err.empty()) {
        o.line(fmt("  [FAULT in %s: %s]", label, cpp_err.c_str()));
        cvr::log::error("[probe] C++ exception in section %s: %s", label, cpp_err.c_str());
    }
}

bool is_engine_class(const UObject* cls) {
    const std::string n = full_name(cls);
    return n.find("/Script/Engine.") != std::string::npos ||
           n.find("/Script/CoreUObject.") != std::string::npos ||
           n.find("/Script/UMG.") != std::string::npos ||
           n.find("/Script/EnhancedInput.") != std::string::npos;
}

std::string vec_str(const Vec3& v) { return fmt("(%.1f, %.1f, %.1f)", v.x, v.y, v.z); }
std::string rot_str(const Rot& r) { return fmt("(p %.1f, y %.1f, r %.1f)", r.pitch, r.yaw, r.roll); }

std::string function_signature(UFunction* fn) {
    std::string args, ret;
    for (auto* f = ((UStruct*)fn)->get_child_properties(); f != nullptr; f = f->get_next()) {
        auto* p = (FProperty*)f;
        const std::string pname = fname_to_string(p->get_fname());
        const std::string t = prop_type(p);
        if (p->is_return_param()) { ret = t; continue; }
        if (!args.empty()) args += ", ";
        if (p->is_out_param() && !p->is_reference_param()) args += "out ";
        else if (p->is_reference_param()) args += "ref ";
        args += t + " " + pname;
    }
    std::string s = short_name((UObject*)fn) + "(" + args + ")";
    if (!ret.empty()) s += " -> " + ret;
    return s;
}

bool is_object_prop_type(const std::string& t) {
    return t == "ObjectProperty" || t == "ObjectPtrProperty" || t == "ClassProperty" || t == "InterfaceProperty";
}

// Type-safe value formatter working on either an instance or a Call parameter buffer.
std::string format_prop_value(const void* base_ptr, FProperty* p, UObject** out_live_obj = nullptr) {
    if (out_live_obj != nullptr) *out_live_obj = nullptr;
    if (base_ptr == nullptr || p == nullptr) return {};
    const std::string t = prop_type(p);
    const uint8_t* addr = static_cast<const uint8_t*>(base_ptr) + p->get_offset();
    if (is_object_prop_type(t)) {
        UObject* o = nullptr;
        std::memcpy(&o, addr, sizeof(o));
        if (o == nullptr) return "= null";
        if (!alive(o)) return fmt("= <non-live ptr 0x%llx>", (unsigned long long)(uintptr_t)o);
        if (out_live_obj != nullptr) *out_live_obj = o;
        return "= " + class_name(o) + " " + short_name(o);
    }
    if (t == "WeakObjectProperty" || t == "LazyObjectProperty") {
        UObject* o = resolve_weak(addr);
        if (o == nullptr) return "= null";
        if (out_live_obj != nullptr) *out_live_obj = o;
        return "= " + class_name(o) + " " + short_name(o);
    }
    if (t == "BoolProperty") {
        return ((API::FBoolProperty*)p)->get_value_from_object(const_cast<void*>(base_ptr)) ? "= true" : "= false";
    }
    if (t == "FloatProperty")  { float f = 0.0f; std::memcpy(&f, addr, 4); return fmt("= %g", f); }
    if (t == "DoubleProperty") { double d = 0.0; std::memcpy(&d, addr, 8); return fmt("= %g", d); }
    if (t == "IntProperty")    { int32_t i = 0; std::memcpy(&i, addr, 4); return fmt("= %d", i); }
    if (t == "ByteProperty" || t == "EnumProperty") { return fmt("= %u", (unsigned)addr[0]); }
    if (t == "NameProperty")   { return "= " + fname_to_string(addr); }
    if (t == "StructProperty<Vector>") {
        const int sz = struct_size_of(p);
        if (sz == 12 || sz == 24) return "= " + vec_str(load_vec(addr, sz));
    }
    if (t == "StructProperty<Rotator>") {
        const int sz = struct_size_of(p);
        if (sz == 12 || sz == 24) return "= " + rot_str(load_rot(addr, sz));
    }
    if (t == "ArrayProperty")  { int32_t n = 0; std::memcpy(&n, addr + 8, 4); return fmt("(count %d)", n); }
    return {};
}

// Dump a class chain. Members are listed for game classes; engine classes are named
// but not expanded unless `expand_engine`.
void dump_class(Out& o, UObject* instance, UClass* cls, bool expand_engine, int max_levels = 8) {
    if (!alive((const UObject*)cls)) return;
    int level = 0;
    for (UStruct* cur = (UStruct*)cls; cur != nullptr && level < max_levels; cur = cur->get_super_struct(), ++level) {
        if (!alive((const UObject*)cur)) break;
        const bool engine = is_engine_class((UObject*)cur);
        o.line("    class " + full_name((UObject*)cur));
        if (engine && !expand_engine) {
            o.line("      (engine class, members not expanded)");
            break;
        }
        int guard = 0;
        for (auto* f = cur->get_child_properties(); f != nullptr && guard < 1000; f = f->get_next(), ++guard) {
            auto* p = (FProperty*)f;
            std::string l = "      prop " + prop_type(p) + " " + fname_to_string(p->get_fname());
            if (alive(instance)) {
                const std::string v = format_prop_value(instance, p);
                if (!v.empty()) l += " " + v;
            }
            o.line(l);
        }
        UClass* fn_class = UFunction::static_class();
        guard = 0;
        for (auto* fld = cur->get_children(); fld != nullptr && guard < 2000; fld = fld->get_next(), ++guard) {
            if (!alive((const UObject*)fld)) break;
            if (fn_class != nullptr && ((UObject*)fld)->is_a(fn_class)) {
                o.line("      fn   " + function_signature((UFunction*)fld));
            }
        }
    }
}

void dump_component_line(Out& o, UObject* c, const Vec3& cam_loc, const Quat& cam_q) {
    if (!alive(c)) return;
    std::string l = "  " + class_name(c) + " " + short_name(c);
    if (is_a(c, L"Class /Script/Engine.SceneComponent")) {
        Call parent(c, L"GetAttachParent");
        if (parent.invoke()) {
            UObject* p = parent.get_obj();
            l += "  parent=" + (p ? short_name(p) : std::string("-"));
        }
        Call sock(c, L"GetAttachSocketName");
        if (sock.invoke()) {
            const std::string s = sock.get_fname();
            if (!s.empty() && s != "None") l += " socket=" + s;
        }
        const Vec3 rel = q_rotate(q_inverse(cam_q), component_location(c) - cam_loc);
        l += "  camspace=" + vec_str(rel);
    }
    if (is_a(c, L"Class /Script/Engine.PrimitiveComponent")) {
        Call vis(c, L"IsVisible");
        if (vis.invoke()) l += vis.get_b() ? " visible" : " HIDDEN";
        if (read_bool(c, L"bHiddenInGame")) l += " bHiddenInGame";
        if (read_bool(c, L"bOwnerNoSee")) l += " bOwnerNoSee";
        if (read_bool(c, L"bOnlyOwnerSee")) l += " bOnlyOwnerSee";
    }
    if (is_a(c, L"Class /Script/Engine.SkinnedMeshComponent")) {
        UObject* leader = read_object(c, L"LeaderPoseComponent");
        UObject* master = read_object(c, L"MasterPoseComponent");
        l += "  leader=" + (leader ? short_name(leader) : std::string("-"));
        if (master != nullptr) l += " master=" + short_name(master);
        UObject* mesh = read_object(c, L"SkeletalMeshAsset");
        if (mesh == nullptr) mesh = read_object(c, L"SkeletalMesh");
        if (mesh != nullptr) l += " mesh=" + short_name(mesh);
    }
    o.line(l);
}

struct RawBone {
    std::string name;
    std::array<uint8_t, 8> raw_fname{};
};

void dump_bones_and_anim(Out& o, UObject* c, const Vec3& cam_loc, const Quat& cam_q) {
    if (!alive(c)) return;

    // Check key skeletal/IK UFunctions presence.
    const wchar_t* skel_fns[] = {
        L"SetLeaderPoseComponent", L"SetMasterPoseComponent",
        L"SetBoneRotationByName", L"SetBoneTransformByName",
        L"GetBoneTransform", L"GetSocketLocation", L"GetAnimInstance"
    };
    std::string caps;
    for (const wchar_t* fn : skel_fns) {
        if (find_function(c, fn) != nullptr) {
            if (!caps.empty()) caps += ", ";
            caps += narrow(fn);
        }
    }
    o.line("    skel fns: " + (caps.empty() ? std::string("(none)") : caps));

    Call nb(c, L"GetNumBones");
    if (!nb.invoke()) {
        o.line("    (GetNumBones unavailable)");
    } else {
        const int n = nb.get_i32();
        o.line(fmt("    bones: %d", n));
        std::string row;
        std::vector<RawBone> interesting;
        for (int i = 0; i < n && i < 160; ++i) {
            Call bn(c, L"GetBoneName");
            bn.i32(L"BoneIndex", i);
            if (!bn.invoke()) break;
            const std::string name = bn.get_fname();
            row += (row.empty() ? "      " : ", ") + name;
            if (row.size() > 110) { o.line(row); row.clear(); }

            std::string lower = name;
            for (auto& ch : lower) ch = (char)std::tolower((unsigned char)ch);
            if ((lower.find("hand") != std::string::npos || lower.find("lowerarm") != std::string::npos ||
                 lower.find("upperarm") != std::string::npos || lower.find("clavicle") != std::string::npos) &&
                interesting.size() < 16) {
                if (void* ret_ptr = bn.data(L"ReturnValue")) {
                    RawBone rb;
                    rb.name = name;
                    std::memcpy(rb.raw_fname.data(), ret_ptr, rb.raw_fname.size());
                    interesting.push_back(rb);
                }
            }
        }
        if (!row.empty()) o.line(row);

        // Copy raw FName bytes from GetBoneName directly into GetSocketLocation (no FName ctor).
        for (const auto& rb : interesting) {
            Call sl(c, L"GetSocketLocation");
            if (!sl || !sl.set_raw(L"InSocketName", rb.raw_fname.data(), rb.raw_fname.size())) break;
            if (!sl.invoke()) continue;
            const Vec3 rel = q_rotate(q_inverse(cam_q), sl.get_vec() - cam_loc);
            o.line("    bone " + rb.name + " camspace=" + vec_str(rel));
        }
    }

    // Check AnimInstance for Approach 3a (exposed IK targets / hand properties).
    Call ai(c, L"GetAnimInstance");
    if (ai && ai.invoke()) {
        UObject* anim = ai.get_obj();
        o.line("    anim_instance = " + (anim ? full_name(anim) : std::string("null")));
        if (anim != nullptr) {
            auto log_tf = [&](const char* label, FProperty* p) {
                Transform tf;
                if (p != nullptr && read_transform(anim, p, tf)) {
                    o.line(fmt("    ik %s = pos(%.1f, %.1f, %.1f) rot(p %.1f, y %.1f, r %.1f)",
                               label, tf.translation.x, tf.translation.y, tf.translation.z,
                               q_to_rot(tf.rotation).pitch, q_to_rot(tf.rotation).yaw, q_to_rot(tf.rotation).roll));
                }
            };
            auto* cls = (UStruct*)anim->get_class();
            log_tf("GrabbedTransformLeft", find_property(cls, L"GrabbedTransformLeft"));
            log_tf("GrabbedTransformRight", find_property(cls, L"GrabbedTransformRight"));
            log_tf("__CustomProperty_TargetLeft_*", find_property_prefix(cls, L"__CustomProperty_TargetLeft_"));
            log_tf("__CustomProperty_TargetRight_*", find_property_prefix(cls, L"__CustomProperty_TargetRight_"));
            double gw = 0.0;
            if (read_real(anim, L"GrabWeight", gw)) o.line(fmt("    ik GrabWeight = %g", gw));
            dump_class(o, anim, anim->get_class(), false, 4);
        }
    }
}

const char* kTargets[] = {
    "SK_RightArm", "SK_LeftArm", "CharacterMesh0", "SK_Head", "SK_Foot",
    "PhysicsGrabber", "InteractiveDetectorPointerComponent", "WidgetInteractionComponent",
    "ElectricSocket", "EquipmentComponent", "RightHandTransform", "FirstPersonCamera",
    "LocationFabricatorPlacementComponent",
};

const wchar_t* kPawnGetters[] = {
    L"GetPreferredCable", L"CanSwitchPreferredCable", L"GetGrabbedObject", L"IsGrabbingObject",
    L"GetEquippedActor", L"GetEquipmentComponent", L"GetFirstPersonCameraComponent",
};

bool matches_census(const std::string& name) {
    static const char* kNeedles[] = {
        "PhysicsGrab", "InteractiveDetector", "InteractiveObject", "InputControls",
        "ModuleSocket", "SnapSocket", "ModuleCable", "MountedCable",
        "EquipmentComponent", "PoseableMesh", "VoyageCharacter", "VoyageBaseCharacter"
    };
    for (const char* needle : kNeedles) {
        if (name.find(needle) != std::string::npos) return true;
    }
    return false;
}

void dump_census(Out& o, int max_classes) {
    o.line();
    o.line("=== voyage interaction/cable/socket classes ===");
    UClass* cls_meta = UClass::static_class();
    auto* arr = API::get()->get_uobject_array();
    if (cls_meta == nullptr || arr == nullptr) {
        o.line("  (uobject array unavailable)");
        return;
    }
    const int count = std::min(arr->get_object_count(), 200000);
    int dumped = 0;
    std::set<std::string> seen;
    for (int i = 0; i < count && dumped < max_classes; ++i) {
        UObject* obj = arr->get_object(i);
        if (!alive(obj) || !obj->is_a(cls_meta)) continue;
        const std::string sname = short_name(obj);
        if (!matches_census(sname) || !seen.insert(sname).second) continue;
        auto* ucls = static_cast<UClass*>(obj);
        UObject* sample = ucls->get_first_object_matching(false);
        if (!alive(sample)) sample = nullptr;
        o.line();
        o.line("  [census] " + full_name(obj) + (sample ? ("  live=" + short_name(sample)) : "  live=none"));
        dump_class(o, sample, ucls, false, 3);
        ++dumped;
    }
    o.line(fmt("  -- census matched %d class(es) out of %d objects scanned", dumped, count));
}

} // namespace

void ProbeModule::tick(float dt) {
    const bool key = ue::game_window_focused() && (::GetAsyncKeyState(VK_F9) & 0x8000) != 0;
    const bool pressed = key && !prev_key_;
    prev_key_ = key;

    if (!host_.world_ready()) {
        settle_ = 0.0;
        if (!menu_done_ && ue::player_controller() != nullptr) {
            menu_settle_ += dt;
            if (menu_settle_ >= 3.0) {
                menu_done_ = true;
                run_menu_census();
            }
        }
        return;
    }
    if (pressed) { cvr::log::info("[probe] F9: re-running"); run(); return; }
    if (done_generation_ == host_.pawn_generation()) return;
    // Skip redundant auto-probe on hot-reload if a probe file already exists;
    // F9 or POST /probe always forces a fresh capture.
    std::error_code ec;
    const auto existing = std::filesystem::path(cvr::log::module_dir()) / L"CaretakerVR-probe.txt";
    if (std::filesystem::exists(existing, ec) && std::filesystem::file_size(existing, ec) > 1024) {
        done_generation_ = host_.pawn_generation();
        return;
    }
    settle_ += dt;
    if (settle_ < 5.0) return;   // let the level and equipment finish spawning
    done_generation_ = host_.pawn_generation();
    run();
}

void ProbeModule::run_menu_census() {
    Out o;
    o.line("CaretakerVR menu census probe");
    o.line("=============================");

    run_section(o, "game_instance", [&] {
        UClass* gi_cls = find_class(L"Class /Script/Engine.GameInstance");
        UObject* gi = gi_cls ? gi_cls->get_first_object_matching(false) : nullptr;
        o.line();
        o.line("=== GameInstance ===");
        if (!alive(gi)) { o.line("  not found"); return; }
        o.line("  " + full_name(gi));
        dump_class(o, gi, gi->get_class(), false, 4);
    });

    run_section(o, "menu_controller", [&] {
        UObject* pc = ue::player_controller();
        o.line();
        o.line("=== Menu PlayerController ===");
        if (!alive(pc)) { o.line("  not found"); return; }
        o.line("  " + full_name(pc));
        dump_class(o, pc, pc->get_class(), false, 4);
    });

    run_section(o, "menu_widgets", [&] {
        o.line();
        o.line("=== Menu UserWidgets ===");
        UClass* uw_cls = find_class(L"Class /Script/UMG.UserWidget");
        if (uw_cls == nullptr) { o.line("  UserWidget class not found"); return; }
        int shown = 0;
        for (UObject* w : uw_cls->get_objects_matching(false)) {
            if (!alive(w) || shown >= 10) continue;
            const std::string cn = class_name(w);
            const std::string sn = short_name(w);
            if (cn.find("Menu") == std::string::npos && cn.find("Title") == std::string::npos &&
                cn.find("Continue") == std::string::npos && sn.find("Menu") == std::string::npos) {
                continue;
            }
            o.line();
            o.line("  [widget] " + full_name(w));
            dump_class(o, w, w->get_class(), false, 3);
            ++shown;
        }
        o.line(fmt("  -- widgets matched: %d", shown));
    });

    run_section(o, "class_census", [&] {
        dump_census(o, 25);
    });

    o.line();
    o.line("--- end ---");
    try {
        const std::filesystem::path path = std::filesystem::path(cvr::log::module_dir()) / L"CaretakerVR-menu-probe.txt";
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f << o.s;
        cvr::log::info("[probe] wrote menu census (%zu bytes) to %s", o.s.size(), path.string().c_str());
    } catch (...) {
        cvr::log::error("[probe] could not write menu census");
    }
    cvr::log::to_file("menu-probe");
}

void ProbeModule::run() {
    UObject* pawn = host_.pawn_object();
    if (!alive(pawn)) return;

    Out o;
    const Vec3 cam = host_.camera_location();
    const Quat cam_q = q_from_rot(host_.camera_rotation());

    run_section(o, "header", [&] {
        o.line("CaretakerVR probe v3");
        o.line("====================");
        o.line("pawn       : " + full_name(pawn));
        o.line("controller : " + full_name(host_.controller()));
        o.line("pose source: " + std::string(to_string(host_.source())));
        o.line("camera     : " + vec_str(cam) + " " + rot_str(host_.camera_rotation()));
        o.line("pawn loc   : " + vec_str(host_.pawn_location()) + " " + rot_str(host_.pawn_rotation()));
        o.line("camspace = component position in camera space, cm: (forward, right, up)");
        o.line();
    });

    std::vector<UObject*> comps;
    run_section(o, "components", [&] {
        comps = components_of(pawn);
        o.line(fmt("=== components (%zu) ===", comps.size()));
        for (UObject* c : comps) {
            dump_component_line(o, c, cam, cam_q);
        }
    });

    for (const char* t : kTargets) {
        run_section(o, t, [&] {
            o.line();
            o.line(std::string("=== target ") + t + " ===");
            UObject* c = component_named(pawn, t);
            if (!alive(c)) { o.line("  not found"); return; }
            dump_component_line(o, c, cam, cam_q);
            if (is_a(c, L"Class /Script/Engine.SkinnedMeshComponent")) {
                dump_bones_and_anim(o, c, cam, cam_q);
            }
            dump_class(o, c, c->get_class(), false);
        });
    }

    std::set<UObject*> follow;
    run_section(o, "pawn_getters", [&] {
        o.line();
        o.line("=== pawn getters ===");
        for (const wchar_t* g : kPawnGetters) {
            Call c(pawn, g);
            if (!c) { o.line("  " + narrow(g) + ": not found"); continue; }
            if (c.param_count() != 0) { o.line("  " + narrow(g) + ": takes params, skipped"); continue; }
            if (!c.invoke()) { o.line("  " + narrow(g) + ": call failed"); continue; }
            FProperty* rp = c.param(L"ReturnValue");
            if (rp == nullptr) { o.line("  " + narrow(g) + ": void"); continue; }
            const std::string t = prop_type(rp);
            UObject* live_obj = nullptr;
            // Call::data(L"ReturnValue") is buf_ + rp->get_offset(), so base_ptr is buf_ = data - offset.
            const uint8_t* ret_addr = static_cast<const uint8_t*>(c.data(L"ReturnValue"));
            const void* base_buf = ret_addr ? (ret_addr - rp->get_offset()) : nullptr;
            const std::string preview = format_prop_value(base_buf, rp, &live_obj);
            o.line("  " + narrow(g) + " " + (preview.empty() ? std::string("= <unformatted>") : preview) + "  [" + t + "]");
            if (live_obj != nullptr && is_object_prop_type(t)) {
                follow.insert(live_obj);
            }
        }
        for (UObject* r : follow) {
            if (!alive(r)) continue;
            o.line();
            o.line("=== object " + full_name(r) + " ===");
            dump_class(o, r, r->get_class(), false);
        }
    });

    run_section(o, "pawn_class", [&] {
        o.line();
        o.line("=== pawn class (game levels, with values) ===");
        dump_class(o, pawn, pawn->get_class(), false, 6);
    });

    run_section(o, "controller_class", [&] {
        UObject* pc = host_.controller();
        if (!alive(pc)) return;
        o.line();
        o.line("=== controller class (game levels) ===");
        dump_class(o, pc, pc->get_class(), false, 4);
    });

    run_section(o, "poseable_and_widget_api", [&] {
        o.line();
        o.line("=== poseable_and_widget_api ===");
        if (UClass* pmc = find_class(L"Class /Script/Engine.PoseableMeshComponent")) {
            o.line("  [PoseableMeshComponent]");
            dump_class(o, nullptr, pmc, true, 3);
        } else {
            o.line("  PoseableMeshComponent class not found");
        }
        o.line();
        if (UClass* wic = find_class(L"Class /Script/UMG.WidgetInteractionComponent")) {
            o.line("  [WidgetInteractionComponent]");
            UObject* live_wi = component_named(pawn, "WidgetInteractionComponent");
            dump_class(o, live_wi, wic, true, 2);
        } else {
            o.line("  WidgetInteractionComponent class not found");
        }
    });

    run_section(o, "class_census", [&] {
        dump_census(o, 25);
    });

    o.line();
    o.line("--- end ---");

    try {
        const std::filesystem::path path = std::filesystem::path(cvr::log::module_dir()) / L"CaretakerVR-probe.txt";
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f << o.s;
        cvr::log::info("[probe] wrote %zu bytes to %s", o.s.size(), path.string().c_str());
    } catch (...) {
        cvr::log::error("[probe] could not write report");
    }
    cvr::log::to_file("probe");
}

} // namespace cvr
