// CaretakerVR -- binding layer: thin, defensive helpers over the UEVR plugin API.
//
// This is the ONLY place (with the rest of src/bind) allowed to include uevr/API.hpp.
// Pure logic (src/interaction, src/rig, src/math, src/introspect, src/diag) never sees it.
//
// Design rules:
//   * Every UFunction call goes through Call, which builds the parameter buffer from
//     the function's own reflected parameter offsets. Nothing here hardcodes a param
//     struct layout, so engine/game updates that move params do not corrupt memory.
//   * FVector/FRotator width (float vs double) is read from the reflected struct size.
//   * Every UObject* read from raw memory or returned from ProcessEvent is validated
//     with alive() (alignment, non-low-bit FObjectPtr check, UObjectHook::exists).
//   * Zero FMalloc calls (avoids UE 5.8 Binned3 vtable heuristics).
//   * Every helper returns a neutral value on failure instead of throwing.
#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include "uevr/API.hpp"
#include "host/Types.hpp"

namespace cvr::ue {

using API = uevr::API;
using UObject = API::UObject;
using UClass = API::UClass;
using UStruct = API::UStruct;
using UFunction = API::UFunction;
using FProperty = API::FProperty;

// ------------------------------------------------------------------ strings
std::string  narrow(std::wstring_view w);
std::wstring widen(std::string_view s);

std::string short_name(const UObject* obj);      // FName of the object, "" if null
std::string class_name(const UObject* obj);      // FName of its class
std::string full_name(const UObject* obj);       // "Class Outer.Outer.Name"
std::string prop_type(const FProperty* p);       // "DoubleProperty", "StructProperty<Vector>", ...
std::string fname_to_string(const void* fname_ptr);

// ------------------------------------------------------------------ objects
bool     alive(const UObject* obj);              // ptr alignment + UObjectHook::exists
UClass*  find_class(std::wstring_view path);     // "Class /Script/Engine.Actor"
UObject* cdo(std::wstring_view class_path);      // class default object
bool     is_a(const UObject* obj, std::wstring_view class_path);

FProperty* find_property(UStruct* s, std::wstring_view name);   // walks supers
FProperty* find_property_prefix(UStruct* s, std::wstring_view prefix); // walks supers
UFunction* find_function(const UObject* obj, std::wstring_view name);

struct Transform {
    Vec3 translation{};
    Quat rotation{};
    Vec3 scale{1.0, 1.0, 1.0};
};

// Safe reflected property reads/writes on a live UObject.
UObject* read_object(const UObject* owner, std::wstring_view name);
bool     read_bool(const UObject* owner, std::wstring_view name, bool fallback = false);
bool     write_bool(UObject* owner, std::wstring_view name, bool value);
bool     read_byte(const UObject* owner, std::wstring_view name, uint8_t& out);
bool     write_byte(UObject* owner, std::wstring_view name, uint8_t value);
bool     read_i32(const UObject* owner, std::wstring_view name, int32_t& out);
bool     read_vec(const UObject* owner, std::wstring_view name, Vec3& out);
bool     write_vec(UObject* owner, std::wstring_view name, const Vec3& v);
bool     read_rot(const UObject* owner, std::wstring_view name, Rot& out);
bool     write_rot(UObject* owner, std::wstring_view name, const Rot& r);
bool     read_real(const UObject* owner, std::wstring_view name, double& out);
bool     write_real(UObject* owner, std::wstring_view name, double value);
bool     read_transform(const UObject* owner, FProperty* prop, Transform& out);
bool     read_transform(const UObject* owner, std::wstring_view name, Transform& out);
bool     write_transform(UObject* owner, FProperty* prop, const Transform& t);
bool     write_transform(UObject* owner, std::wstring_view name, const Transform& t);
bool     has_property(const UObject* owner, std::wstring_view name);

// Resolve an FWeakObjectPtr {int32 index, int32 serial} stored at addr (no FUObjectItem layout assumption).
UObject* resolve_weak(const void* addr);

// ------------------------------------------------------------------ calls
class Call {
public:
    Call(UObject* target, std::wstring_view function);
    Call(UObject* target, UFunction* function);
    Call(const Call&) = delete;
    Call& operator=(const Call&) = delete;

    bool ok() const { return target_ != nullptr && fn_ != nullptr; }
    explicit operator bool() const { return ok(); }

    // Setters return *this; a missing parameter marks the call as bad (logged once).
    Call& vec(std::wstring_view name, const Vec3& v);
    Call& rot(std::wstring_view name, const Rot& r);
    Call& obj(std::wstring_view name, UObject* o);
    Call& b(std::wstring_view name, bool v);
    Call& real(std::wstring_view name, double v);    // Float or Double property
    Call& u8(std::wstring_view name, uint8_t v);     // Byte or Enum property
    Call& i32(std::wstring_view name, int32_t v);
    Call& tf(std::wstring_view name, const Transform& t);
    // Copy raw reflected bytes (e.g. an FName returned by GetBoneName) into a param.
    bool  set_raw(std::wstring_view name, const void* src, std::size_t bytes);

    // Resilient parameter-name lookup helpers (do not mark call as bad on miss).
    FProperty* param_any(std::initializer_list<std::wstring_view> names) const;
    bool try_obj(std::initializer_list<std::wstring_view> names, UObject* o);
    bool try_tf(std::initializer_list<std::wstring_view> names, const Transform& t);
    bool try_vec(std::initializer_list<std::wstring_view> names, const Vec3& v);
    bool try_u8(std::initializer_list<std::wstring_view> names, uint8_t v);
    bool try_b(std::initializer_list<std::wstring_view> names, bool v);
    bool try_raw(std::initializer_list<std::wstring_view> names, const void* src, std::size_t bytes);

    // Invoke via ProcessEvent. Returns false (and does nothing) if the call is bad.
    bool invoke();

    Vec3     get_vec(std::wstring_view name = L"ReturnValue") const;
    Rot      get_rot(std::wstring_view name = L"ReturnValue") const;
    Transform get_tf(std::wstring_view name = L"ReturnValue") const;
    UObject* get_obj(std::wstring_view name = L"ReturnValue") const;
    bool     get_b(std::wstring_view name = L"ReturnValue") const;
    double   get_real(std::wstring_view name = L"ReturnValue") const;
    int32_t  get_i32(std::wstring_view name = L"ReturnValue") const;
    uint8_t  get_u8(std::wstring_view name = L"ReturnValue") const;
    bool     get_raw(void* dst, std::size_t bytes, std::wstring_view name = L"ReturnValue") const;
    std::string get_fname(std::wstring_view name = L"ReturnValue") const;

    void*      data(std::wstring_view name) const;   // address of a param inside the buffer
    FProperty* param(std::wstring_view name) const;
    UFunction* function() const { return fn_; }
    int        param_count() const;                  // excluding ReturnValue
    int        props_size() const { return props_size_; }

private:
    void init();
    void bad(std::wstring_view what);

    UObject*   target_{nullptr};
    UFunction* fn_{nullptr};
    std::vector<uint8_t> storage_;
    uint8_t*   buf_{nullptr};
    int        props_size_{0};
    bool       bad_{false};
};

// FVector / FRotator stored at addr whose reflected struct size is `size` (12 or 24).
Vec3 load_vec(const void* addr, int size);
void store_vec(void* addr, int size, const Vec3& v);
Rot  load_rot(const void* addr, int size);
void store_rot(void* addr, int size, const Rot& r);
// FQuat stored at addr in UE {X,Y,Z,W} order whose reflected struct size is 16 or 32.
Quat load_quat(const void* addr, int size);
void store_quat(void* addr, int size, const Quat& q);
int  struct_size_of(const FProperty* p);   // 0 if not a struct property

// ------------------------------------------------------------------ common engine ops
UObject* player_controller();
UObject* pawn();                       // local pawn 0, or PC.Pawn
UObject* camera_manager();
bool     camera_pose(Vec3& loc, Rot& rot);

Vec3 actor_location(UObject* actor);
Rot  actor_rotation(UObject* actor);
UObject* component_owner(UObject* component);

Vec3 component_location(UObject* comp);
Rot  component_rotation(UObject* comp);
bool set_component_world(UObject* comp, const Vec3& loc, const Rot& rot);
bool set_component_relative(UObject* comp, const Vec3& loc, const Rot& rot);
bool read_relative(UObject* comp, Vec3& loc, Rot& rot);

// All components whose outer chain reaches `actor` (via ActorComponent::get_objects_matching; zero FMalloc).
std::vector<UObject*> components_of(UObject* actor);
UObject* component_named(UObject* actor, std::string_view name);

struct Hit {
    bool     hit{false};
    Vec3     impact;
    double   distance{0};
    UObject* actor{nullptr};
    UObject* component{nullptr};
};
// Visibility-channel line/sphere trace; the world-context actor is ignored (bIgnoreSelf).
Hit line_trace(UObject* world_context, const Vec3& start, const Vec3& end);
Hit sphere_trace(UObject* world_context, const Vec3& start, const Vec3& end, double radius_cm);

// Shared raw-FName bone lookup (zero FName ctor) and world-space bone transform read.
bool find_raw_bone_fname(UObject* comp, std::string_view bone_name, uint8_t out_raw[8]);
bool read_bone_world_transform(UObject* comp, const uint8_t raw_fname[8], Transform& out);

bool game_window_focused();

} // namespace cvr::ue
