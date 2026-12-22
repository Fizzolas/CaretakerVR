// CaretakerVR -- binding layer helpers. See ue.hpp for the rules.
#include "bind/ue.hpp"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <set>

#include "core/log.hpp"
#include "core/seh.hpp"
#include "math/mathx.hpp"

namespace cvr::ue {

// ======================================================================= strings

std::string narrow(std::wstring_view w) {
    if (w.empty()) return {};
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s((size_t)n, '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring widen(std::string_view s) {
    if (s.empty()) return {};
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w((size_t)n, L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string short_name(const UObject* obj) {
    if (!alive(obj)) return {};
    const auto* fn = obj->get_fname();
    return fn ? narrow(fn->to_string()) : std::string{};
}

std::string class_name(const UObject* obj) {
    if (!alive(obj)) return {};
    return short_name((const UObject*)obj->get_class());
}

std::string full_name(const UObject* obj) {
    if (!alive(obj)) return {};
    return narrow(obj->get_full_name());
}

std::string fname_to_string(const void* fname_ptr) {
    if (fname_ptr == nullptr) return {};
    return narrow(((const API::FName*)fname_ptr)->to_string());
}

int struct_size_of(const FProperty* p) {
    if (p == nullptr) return 0;
    const auto* fc = p->get_class();
    if (fc == nullptr || fc->get_name() != L"StructProperty") return 0;
    const auto* st = ((const API::FStructProperty*)p)->get_struct();
    return st ? st->get_struct_size() : 0;
}

std::string prop_type(const FProperty* p) {
    if (p == nullptr) return "?";
    const auto* fc = p->get_class();
    std::string t = fc ? narrow(fc->get_name()) : std::string("?");
    if (t == "StructProperty") {
        const auto* st = ((const API::FStructProperty*)p)->get_struct();
        if (st != nullptr) t += "<" + short_name((const UObject*)st) + ">";
    }
    return t;
}

// ======================================================================= objects

static bool page_readable(const void* p) {
    if (p == nullptr) return false;
    const auto addr = reinterpret_cast<uintptr_t>(p);
    if (addr < 0x10000 || addr >= 0x0000800000000000ULL || (addr & 0x7u) != 0) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (::VirtualQuery(p, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if ((mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return false;
    const DWORD rw = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                     PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    return (mbi.Protect & rw) != 0;
}

bool alive(const UObject* obj) {
    if (!page_readable(obj)) return false;
    static bool hook_ok = [] {
        try { API::UObjectHook::activate(); return true; } catch (...) { return false; }
    }();
    if (hook_ok && API::UObjectHook::exists(const_cast<UObject*>(obj))) {
        return true;
    }
    // Fallback for objects created after UObjectHook's startup scan if UE 5.8's
    // UObjectBase constructor hook missed them: verify vtable + UClass* are readable
    // under SEH.
    bool ok = false;
    cvr::seh::call([&] {
        void* vtbl = nullptr;
        std::memcpy(&vtbl, obj, sizeof(vtbl));
        if (!page_readable(vtbl)) return;
        UClass* cls = obj->get_class();
        if (!page_readable(cls)) return;
        ok = true;
    });
    return ok;
}

UClass* find_class(std::wstring_view path) {
    UClass* c = API::get()->find_uobject<UClass>(std::wstring(path));
    return alive((const UObject*)c) ? c : nullptr;
}

UObject* cdo(std::wstring_view class_path) {
    UClass* c = find_class(class_path);
    if (c == nullptr) return nullptr;
    UObject* o = c->get_class_default_object();
    return alive(o) ? o : nullptr;
}

bool is_a(const UObject* obj, std::wstring_view class_path) {
    if (!alive(obj)) return false;
    UClass* c = find_class(class_path);
    return c != nullptr && obj->is_a(c);
}

FProperty* find_property(UStruct* s, std::wstring_view name) {
    if (!alive((const UObject*)s)) return nullptr;
    const std::wstring n(name);
    for (UStruct* cur = s; cur != nullptr; cur = cur->get_super_struct()) {
        if (FProperty* p = cur->find_property(n)) return p;
    }
    return nullptr;
}

FProperty* find_property_prefix(UStruct* s, std::wstring_view prefix) {
    if (!alive((const UObject*)s) || prefix.empty()) return nullptr;
    for (UStruct* cur = s; cur != nullptr; cur = cur->get_super_struct()) {
        if (!alive((const UObject*)cur)) break;
        int guard = 0;
        for (auto* f = cur->get_child_properties(); f != nullptr && guard < 1500; f = f->get_next(), ++guard) {
            auto* fn = f->get_fname();
            if (fn == nullptr) continue;
            const std::wstring name = fn->to_string();
            if (name.rfind(prefix, 0) == 0) {
                return static_cast<FProperty*>(f);
            }
        }
    }
    return nullptr;
}

UFunction* find_function(const UObject* obj, std::wstring_view name) {
    if (!alive(obj)) return nullptr;
    const std::wstring n(name);
    for (UStruct* cur = (UStruct*)obj->get_class(); cur != nullptr; cur = cur->get_super_struct()) {
        if (UFunction* f = cur->find_function(n)) return f;
    }
    return nullptr;
}

UObject* resolve_weak(const void* addr) {
    if (addr == nullptr) return nullptr;
    int32_t index = 0, serial = 0;
    std::memcpy(&index, addr, 4);
    std::memcpy(&serial, (const uint8_t*)addr + 4, 4);
    if (index <= 0 || serial == 0) return nullptr;
    auto* arr = API::get()->get_uobject_array();
    if (arr == nullptr || index >= arr->get_object_count()) return nullptr;
    UObject* o = arr->get_object(index);
    return alive(o) ? o : nullptr;
}

UObject* read_object(const UObject* owner, std::wstring_view name) {
    if (!alive(owner)) return nullptr;
    FProperty* p = find_property((UStruct*)owner->get_class(), name);
    if (p == nullptr) return nullptr;
    const std::string t = prop_type(p);
    const uint8_t* base = (const uint8_t*)owner + p->get_offset();
    if (t == "ObjectProperty" || t == "ClassProperty" || t == "ObjectPtrProperty") {
        UObject* o = nullptr;
        std::memcpy(&o, base, sizeof(o));
        return alive(o) ? o : nullptr;
    }
    if (t == "WeakObjectProperty" || t == "LazyObjectProperty") {
        return resolve_weak(base);
    }
    return nullptr;
}

bool read_bool(const UObject* owner, std::wstring_view name, bool fallback) {
    if (!alive(owner)) return fallback;
    FProperty* p = find_property((UStruct*)owner->get_class(), name);
    if (p == nullptr || prop_type(p) != "BoolProperty") return fallback;
    return ((API::FBoolProperty*)p)->get_value_from_object(const_cast<UObject*>(owner));
}

bool write_bool(UObject* owner, std::wstring_view name, bool value) {
    if (!alive(owner)) return false;
    FProperty* p = find_property((UStruct*)owner->get_class(), name);
    if (p == nullptr || prop_type(p) != "BoolProperty") return false;
    ((API::FBoolProperty*)p)->set_value_in_object(owner, value);
    return true;
}

bool read_byte(const UObject* owner, std::wstring_view name, uint8_t& out) {
    if (!alive(owner)) return false;
    FProperty* p = find_property((UStruct*)owner->get_class(), name);
    if (p == nullptr) return false;
    const std::string t = prop_type(p);
    if (t != "ByteProperty" && t != "EnumProperty") return false;
    out = *(reinterpret_cast<const uint8_t*>(owner) + p->get_offset());
    return true;
}

bool write_byte(UObject* owner, std::wstring_view name, uint8_t value) {
    if (!alive(owner)) return false;
    FProperty* p = find_property((UStruct*)owner->get_class(), name);
    if (p == nullptr) return false;
    const std::string t = prop_type(p);
    if (t != "ByteProperty" && t != "EnumProperty") return false;
    *(reinterpret_cast<uint8_t*>(owner) + p->get_offset()) = value;
    return true;
}

bool read_i32(const UObject* owner, std::wstring_view name, int32_t& out) {
    if (!alive(owner)) return false;
    FProperty* p = find_property((UStruct*)owner->get_class(), name);
    if (p == nullptr || prop_type(p) != "IntProperty") return false;
    std::memcpy(&out, reinterpret_cast<const uint8_t*>(owner) + p->get_offset(), sizeof(out));
    return true;
}

bool read_vec(const UObject* owner, std::wstring_view name, Vec3& out) {
    if (!alive(owner)) return false;
    FProperty* p = find_property((UStruct*)owner->get_class(), name);
    const int sz = struct_size_of(p);
    if (p == nullptr || (sz != 12 && sz != 24)) return false;
    out = load_vec((const uint8_t*)owner + p->get_offset(), sz);
    return is_finite(out);
}

bool write_vec(UObject* owner, std::wstring_view name, const Vec3& v) {
    if (!alive(owner) || !is_finite(v)) return false;
    FProperty* p = find_property((UStruct*)owner->get_class(), name);
    const int sz = struct_size_of(p);
    if (p == nullptr || (sz != 12 && sz != 24)) return false;
    store_vec((uint8_t*)owner + p->get_offset(), sz, v);
    return true;
}

bool read_rot(const UObject* owner, std::wstring_view name, Rot& out) {
    if (!alive(owner)) return false;
    FProperty* p = find_property((UStruct*)owner->get_class(), name);
    const int sz = struct_size_of(p);
    if (p == nullptr || (sz != 12 && sz != 24)) return false;
    out = load_rot((const uint8_t*)owner + p->get_offset(), sz);
    return is_finite(out);
}

bool write_rot(UObject* owner, std::wstring_view name, const Rot& r) {
    if (!alive(owner) || !is_finite(r)) return false;
    FProperty* p = find_property((UStruct*)owner->get_class(), name);
    const int sz = struct_size_of(p);
    if (p == nullptr || (sz != 12 && sz != 24)) return false;
    store_rot((uint8_t*)owner + p->get_offset(), sz, r);
    return true;
}

bool read_real(const UObject* owner, std::wstring_view name, double& out) {
    if (!alive(owner)) return false;
    FProperty* p = find_property((UStruct*)owner->get_class(), name);
    if (p == nullptr) return false;
    const std::string t = prop_type(p);
    const uint8_t* addr = (const uint8_t*)owner + p->get_offset();
    if (t == "DoubleProperty") { std::memcpy(&out, addr, 8); return std::isfinite(out); }
    if (t == "FloatProperty")  { float f = 0.0f; std::memcpy(&f, addr, 4); out = f; return std::isfinite(out); }
    return false;
}

bool write_real(UObject* owner, std::wstring_view name, double value) {
    if (!alive(owner) || !std::isfinite(value)) return false;
    FProperty* p = find_property((UStruct*)owner->get_class(), name);
    if (p == nullptr) return false;
    const std::string t = prop_type(p);
    uint8_t* addr = (uint8_t*)owner + p->get_offset();
    if (t == "DoubleProperty") { std::memcpy(addr, &value, 8); return true; }
    if (t == "FloatProperty")  { const float f = static_cast<float>(value); std::memcpy(addr, &f, 4); return true; }
    return false;
}

namespace {
struct TransformLayout {
    FProperty* rot{nullptr};
    FProperty* trans{nullptr};
    FProperty* scale{nullptr};
    int rot_sz{0};
    int trans_sz{0};
    int scale_sz{0};
    bool ok() const {
        return rot && trans && (rot_sz == 16 || rot_sz == 32) && (trans_sz == 12 || trans_sz == 24);
    }
};

TransformLayout transform_layout(const FProperty* p) {
    TransformLayout l;
    if (p == nullptr) return l;
    const auto* fc = p->get_class();
    if (fc == nullptr || fc->get_name() != L"StructProperty") return l;
    UStruct* st = ((const API::FStructProperty*)p)->get_struct();
    if (!alive((const UObject*)st)) return l;
    if (short_name((const UObject*)st) != "Transform") return l;
    l.rot = st->find_property(L"Rotation");
    l.trans = st->find_property(L"Translation");
    l.scale = st->find_property(L"Scale3D");
    l.rot_sz = struct_size_of(l.rot);
    l.trans_sz = struct_size_of(l.trans);
    l.scale_sz = struct_size_of(l.scale);
    return l;
}
} // namespace

bool read_transform(const UObject* owner, FProperty* prop, Transform& out) {
    if (!alive(owner) || prop == nullptr) return false;
    const TransformLayout l = transform_layout(prop);
    if (!l.ok()) return false;
    const uint8_t* base = reinterpret_cast<const uint8_t*>(owner) + prop->get_offset();
    out.rotation = load_quat(base + l.rot->get_offset(), l.rot_sz);
    out.translation = load_vec(base + l.trans->get_offset(), l.trans_sz);
    if (l.scale && (l.scale_sz == 12 || l.scale_sz == 24)) {
        out.scale = load_vec(base + l.scale->get_offset(), l.scale_sz);
    } else {
        out.scale = Vec3{1.0, 1.0, 1.0};
    }
    return is_finite(out.translation) && is_finite(out.rotation) && is_finite(out.scale);
}

bool read_transform(const UObject* owner, std::wstring_view name, Transform& out) {
    if (!alive(owner)) return false;
    return read_transform(owner, find_property((UStruct*)owner->get_class(), name), out);
}

bool write_transform(UObject* owner, FProperty* prop, const Transform& t) {
    if (!alive(owner) || prop == nullptr) return false;
    if (!is_finite(t.translation) || !is_finite(t.rotation) || !is_finite(t.scale)) return false;
    const TransformLayout l = transform_layout(prop);
    if (!l.ok()) return false;
    uint8_t* base = reinterpret_cast<uint8_t*>(owner) + prop->get_offset();
    store_quat(base + l.rot->get_offset(), l.rot_sz, mathx::q_normalized(t.rotation));
    store_vec(base + l.trans->get_offset(), l.trans_sz, t.translation);
    if (l.scale && (l.scale_sz == 12 || l.scale_sz == 24)) {
        store_vec(base + l.scale->get_offset(), l.scale_sz, t.scale);
    }
    return true;
}

bool write_transform(UObject* owner, std::wstring_view name, const Transform& t) {
    if (!alive(owner)) return false;
    return write_transform(owner, find_property((UStruct*)owner->get_class(), name), t);
}

bool has_property(const UObject* owner, std::wstring_view name) {
    return alive(owner) && find_property((UStruct*)owner->get_class(), name) != nullptr;
}

// ======================================================================= vectors

Vec3 load_vec(const void* addr, int size) {
    if (addr == nullptr) return {};
    if (size == 24) { double d[3]; std::memcpy(d, addr, 24); return {d[0], d[1], d[2]}; }
    if (size == 12) { float f[3]; std::memcpy(f, addr, 12); return {f[0], f[1], f[2]}; }
    return {};
}

void store_vec(void* addr, int size, const Vec3& v) {
    if (addr == nullptr) return;
    if (size == 24) { const double d[3]{v.x, v.y, v.z}; std::memcpy(addr, d, 24); }
    else if (size == 12) { const float f[3]{(float)v.x, (float)v.y, (float)v.z}; std::memcpy(addr, f, 12); }
}

// FRotator memory order is Pitch, Yaw, Roll.
Rot load_rot(const void* addr, int size) {
    const Vec3 v = load_vec(addr, size);
    return {v.x, v.y, v.z};
}

void store_rot(void* addr, int size, const Rot& r) {
    store_vec(addr, size, Vec3{r.pitch, r.yaw, r.roll});
}

// UE FQuat memory order is X, Y, Z, W.
Quat load_quat(const void* addr, int size) {
    if (addr == nullptr) return Quat{};
    if (size == 32) { double d[4]; std::memcpy(d, addr, 32); return {d[0], d[1], d[2], d[3]}; }
    if (size == 16) { float f[4]; std::memcpy(f, addr, 16); return {f[0], f[1], f[2], f[3]}; }
    return Quat{};
}

void store_quat(void* addr, int size, const Quat& q) {
    if (addr == nullptr) return;
    if (size == 32) { const double d[4]{q.x, q.y, q.z, q.w}; std::memcpy(addr, d, 32); }
    else if (size == 16) { const float f[4]{(float)q.x, (float)q.y, (float)q.z, (float)q.w}; std::memcpy(addr, f, 16); }
}

// ======================================================================= Call

namespace {
std::mutex g_warn_mutex;
std::set<std::wstring> g_warned;

void warn_once(const std::wstring& key, const char* fmt, const std::string& a, const std::string& b) {
    std::lock_guard<std::mutex> lock(g_warn_mutex);
    if (!g_warned.insert(key).second) return;
    cvr::log::warn(fmt, a.c_str(), b.c_str());
}
} // namespace

Call::Call(UObject* target, std::wstring_view function) : target_(alive(target) ? target : nullptr) {
    if (target_ != nullptr) fn_ = find_function(target_, function);
    if (target_ != nullptr && fn_ == nullptr) {
        warn_once(L"fn:" + std::wstring(function) + L"@" + widen(class_name(target_)),
                  "[ue] function %s not found on %s", narrow(function), class_name(target_));
    }
    init();
}

Call::Call(UObject* target, UFunction* function)
    : target_(alive(target) ? target : nullptr), fn_(alive((const UObject*)function) ? function : nullptr) {
    init();
}

void Call::init() {
    if (fn_ == nullptr) return;
    props_size_ = std::max(0, ((UStruct*)fn_)->get_properties_size());
    storage_.assign((size_t)props_size_ + 64, 0);
    uintptr_t p = (uintptr_t)storage_.data();
    p = (p + 15) & ~(uintptr_t)15;
    buf_ = (uint8_t*)p;
}

void Call::bad(std::wstring_view what) {
    bad_ = true;
    warn_once(L"param:" + std::wstring(what) + L"@" + widen(short_name((UObject*)fn_)),
              "[ue] parameter %s missing on %s", narrow(what), short_name((UObject*)fn_));
}

FProperty* Call::param(std::wstring_view name) const {
    if (fn_ == nullptr) return nullptr;
    return ((UStruct*)fn_)->find_property(std::wstring(name));
}

void* Call::data(std::wstring_view name) const {
    FProperty* p = param(name);
    if (!p || !buf_) return nullptr;
    const int off = p->get_offset();
    if (off < 0 || (props_size_ > 0 && off >= props_size_)) return nullptr;
    return buf_ + off;
}

int Call::param_count() const {
    if (fn_ == nullptr) return 0;
    int n = 0;
    for (auto* f = ((UStruct*)fn_)->get_child_properties(); f != nullptr; f = f->get_next()) {
        if (!((FProperty*)f)->is_return_param()) ++n;
    }
    return n;
}

Call& Call::vec(std::wstring_view name, const Vec3& v) {
    FProperty* p = param(name);
    const int sz = struct_size_of(p);
    if (!p || !buf_ || (sz != 12 && sz != 24)) { bad(name); return *this; }
    store_vec(buf_ + p->get_offset(), sz, v);
    return *this;
}

Call& Call::rot(std::wstring_view name, const Rot& r) {
    FProperty* p = param(name);
    const int sz = struct_size_of(p);
    if (!p || !buf_ || (sz != 12 && sz != 24)) { bad(name); return *this; }
    store_rot(buf_ + p->get_offset(), sz, r);
    return *this;
}

Call& Call::obj(std::wstring_view name, UObject* o) {
    FProperty* p = param(name);
    if (!p || !buf_) { bad(name); return *this; }
    std::memcpy(buf_ + p->get_offset(), &o, sizeof(o));
    return *this;
}

Call& Call::b(std::wstring_view name, bool v) {
    FProperty* p = param(name);
    if (!p || !buf_ || prop_type(p) != "BoolProperty") { bad(name); return *this; }
    ((API::FBoolProperty*)p)->set_value_in_object(buf_, v);
    return *this;
}

Call& Call::real(std::wstring_view name, double v) {
    FProperty* p = param(name);
    if (!p || !buf_) { bad(name); return *this; }
    const std::string t = prop_type(p);
    if (t == "DoubleProperty") std::memcpy(buf_ + p->get_offset(), &v, 8);
    else if (t == "FloatProperty") { const float f = (float)v; std::memcpy(buf_ + p->get_offset(), &f, 4); }
    else bad(name);
    return *this;
}

Call& Call::u8(std::wstring_view name, uint8_t v) {
    FProperty* p = param(name);
    if (!p || !buf_) { bad(name); return *this; }
    buf_[p->get_offset()] = v;
    return *this;
}

Call& Call::i32(std::wstring_view name, int32_t v) {
    FProperty* p = param(name);
    if (!p || !buf_) { bad(name); return *this; }
    std::memcpy(buf_ + p->get_offset(), &v, 4);
    return *this;
}

Call& Call::tf(std::wstring_view name, const Transform& t) {
    FProperty* p = param(name);
    const TransformLayout l = transform_layout(p);
    if (!p || !buf_ || !l.ok() || !is_finite(t.translation) || !is_finite(t.rotation) || !is_finite(t.scale)) {
        bad(name);
        return *this;
    }
    uint8_t* base = buf_ + p->get_offset();
    store_quat(base + l.rot->get_offset(), l.rot_sz, mathx::q_normalized(t.rotation));
    store_vec(base + l.trans->get_offset(), l.trans_sz, t.translation);
    if (l.scale && (l.scale_sz == 12 || l.scale_sz == 24)) {
        store_vec(base + l.scale->get_offset(), l.scale_sz, t.scale);
    }
    return *this;
}

bool Call::set_raw(std::wstring_view name, const void* src, std::size_t bytes) {
    FProperty* p = param(name);
    if (!p || !buf_ || src == nullptr || bytes == 0) { bad(name); return false; }
    const int off = p->get_offset();
    if (off < 0 || (props_size_ > 0 && static_cast<std::size_t>(off) + bytes > static_cast<std::size_t>(props_size_))) {
        bad(name);
        return false;
    }
    std::memcpy(buf_ + off, src, bytes);
    return true;
}

FProperty* Call::param_any(std::initializer_list<std::wstring_view> names) const {
    if (fn_ == nullptr) return nullptr;
    for (std::wstring_view n : names) {
        if (FProperty* p = param(n)) return p;
    }
    return nullptr;
}

bool Call::try_obj(std::initializer_list<std::wstring_view> names, UObject* o) {
    FProperty* p = param_any(names);
    if (!p || !buf_) return false;
    std::memcpy(buf_ + p->get_offset(), &o, sizeof(o));
    return true;
}

bool Call::try_tf(std::initializer_list<std::wstring_view> names, const Transform& t) {
    FProperty* p = param_any(names);
    const TransformLayout l = transform_layout(p);
    if (!p || !buf_ || !l.ok() || !is_finite(t.translation) || !is_finite(t.rotation) || !is_finite(t.scale)) {
        return false;
    }
    uint8_t* base = buf_ + p->get_offset();
    store_quat(base + l.rot->get_offset(), l.rot_sz, mathx::q_normalized(t.rotation));
    store_vec(base + l.trans->get_offset(), l.trans_sz, t.translation);
    if (l.scale && (l.scale_sz == 12 || l.scale_sz == 24)) {
        store_vec(base + l.scale->get_offset(), l.scale_sz, t.scale);
    }
    return true;
}

bool Call::try_vec(std::initializer_list<std::wstring_view> names, const Vec3& v) {
    FProperty* p = param_any(names);
    const int sz = struct_size_of(p);
    if (!p || !buf_ || (sz != 12 && sz != 24) || !is_finite(v)) return false;
    store_vec(buf_ + p->get_offset(), sz, v);
    return true;
}

bool Call::try_u8(std::initializer_list<std::wstring_view> names, uint8_t v) {
    FProperty* p = param_any(names);
    if (!p || !buf_) return false;
    buf_[p->get_offset()] = v;
    return true;
}

bool Call::try_b(std::initializer_list<std::wstring_view> names, bool v) {
    FProperty* p = param_any(names);
    if (!p || !buf_ || prop_type(p) != "BoolProperty") return false;
    ((API::FBoolProperty*)p)->set_value_in_object(buf_, v);
    return true;
}

bool Call::try_raw(std::initializer_list<std::wstring_view> names, const void* src, std::size_t bytes) {
    FProperty* p = param_any(names);
    if (!p || !buf_ || src == nullptr || bytes == 0) return false;
    const int off = p->get_offset();
    if (off < 0 || (props_size_ > 0 && static_cast<std::size_t>(off) + bytes > static_cast<std::size_t>(props_size_))) {
        return false;
    }
    std::memcpy(buf_ + off, src, bytes);
    return true;
}

bool Call::invoke() {
    if (!ok() || bad_ || buf_ == nullptr) return false;
    target_->process_event(fn_, buf_);
    return true;
}

Vec3 Call::get_vec(std::wstring_view name) const {
    FProperty* p = param(name);
    return (p && buf_) ? load_vec(buf_ + p->get_offset(), struct_size_of(p)) : Vec3{};
}

Rot Call::get_rot(std::wstring_view name) const {
    FProperty* p = param(name);
    return (p && buf_) ? load_rot(buf_ + p->get_offset(), struct_size_of(p)) : Rot{};
}

Transform Call::get_tf(std::wstring_view name) const {
    Transform out;
    FProperty* p = param(name);
    const TransformLayout l = transform_layout(p);
    if (!p || !buf_ || !l.ok()) return out;
    const uint8_t* base = buf_ + p->get_offset();
    out.rotation = load_quat(base + l.rot->get_offset(), l.rot_sz);
    out.translation = load_vec(base + l.trans->get_offset(), l.trans_sz);
    if (l.scale && (l.scale_sz == 12 || l.scale_sz == 24)) {
        out.scale = load_vec(base + l.scale->get_offset(), l.scale_sz);
    }
    return out;
}

UObject* Call::get_obj(std::wstring_view name) const {
    FProperty* p = param(name);
    if (!p || !buf_) return nullptr;
    const std::string t = prop_type(p);
    const uint8_t* addr = buf_ + p->get_offset();
    if (t == "ObjectProperty" || t == "ObjectPtrProperty" || t == "ClassProperty" || t == "InterfaceProperty") {
        UObject* o = nullptr;
        std::memcpy(&o, addr, sizeof(o));
        return alive(o) ? o : nullptr;
    }
    if (t == "WeakObjectProperty" || t == "LazyObjectProperty") {
        return resolve_weak(addr);
    }
    return nullptr;
}

bool Call::get_b(std::wstring_view name) const {
    FProperty* p = param(name);
    if (!p || !buf_ || prop_type(p) != "BoolProperty") return false;
    return ((API::FBoolProperty*)p)->get_value_from_object(buf_);
}

double Call::get_real(std::wstring_view name) const {
    FProperty* p = param(name);
    if (!p || !buf_) return 0.0;
    const std::string t = prop_type(p);
    if (t == "DoubleProperty") { double d = 0.0; std::memcpy(&d, buf_ + p->get_offset(), 8); return d; }
    if (t == "FloatProperty") { float f = 0.0f; std::memcpy(&f, buf_ + p->get_offset(), 4); return f; }
    return 0.0;
}

int32_t Call::get_i32(std::wstring_view name) const {
    void* d = data(name);
    int32_t v = 0;
    if (d) std::memcpy(&v, d, 4);
    return v;
}

uint8_t Call::get_u8(std::wstring_view name) const {
    void* d = data(name);
    return d ? *static_cast<const uint8_t*>(d) : 0;
}

bool Call::get_raw(void* dst, std::size_t bytes, std::wstring_view name) const {
    FProperty* p = param(name);
    if (!p || !buf_ || dst == nullptr || bytes == 0) return false;
    const int off = p->get_offset();
    if (off < 0 || (props_size_ > 0 && static_cast<std::size_t>(off) + bytes > static_cast<std::size_t>(props_size_))) {
        return false;
    }
    std::memcpy(dst, buf_ + off, bytes);
    return true;
}

std::string Call::get_fname(std::wstring_view name) const {
    return fname_to_string(data(name));
}

// ======================================================================= engine ops

UObject* player_controller() {
    UObject* pc = API::get()->get_player_controller(0);
    return alive(pc) ? pc : nullptr;
}

UObject* pawn() {
    UObject* p = API::get()->get_local_pawn(0);
    if (alive(p)) return p;
    return read_object(player_controller(), L"Pawn");
}

UObject* camera_manager() {
    return read_object(player_controller(), L"PlayerCameraManager");
}

bool camera_pose(Vec3& loc, Rot& rot) {
    UObject* pcm = camera_manager();
    if (pcm == nullptr) return false;
    Call l(pcm, L"GetCameraLocation");
    Call r(pcm, L"GetCameraRotation");
    if (!l.invoke() || !r.invoke()) return false;
    loc = l.get_vec();
    rot = r.get_rot();
    return is_finite(loc) && is_finite(rot);
}

Vec3 actor_location(UObject* actor) {
    Call c(actor, L"K2_GetActorLocation");
    return c.invoke() ? c.get_vec() : Vec3{};
}

Rot actor_rotation(UObject* actor) {
    Call c(actor, L"K2_GetActorRotation");
    return c.invoke() ? c.get_rot() : Rot{};
}

UObject* component_owner(UObject* component) {
    Call c(component, L"GetOwner");
    return c.invoke() ? c.get_obj() : nullptr;
}

Vec3 component_location(UObject* comp) {
    Call c(comp, L"K2_GetComponentLocation");
    return c.invoke() ? c.get_vec() : Vec3{};
}

Rot component_rotation(UObject* comp) {
    Call c(comp, L"K2_GetComponentRotation");
    return c.invoke() ? c.get_rot() : Rot{};
}

bool set_component_world(UObject* comp, const Vec3& loc, const Rot& rot) {
    if (!is_finite(loc) || !is_finite(rot)) return false;
    Call c(comp, L"K2_SetWorldLocationAndRotation");
    c.vec(L"NewLocation", loc).rot(L"NewRotation", rot).b(L"bSweep", false).b(L"bTeleport", true);
    return c.invoke();
}

bool set_component_relative(UObject* comp, const Vec3& loc, const Rot& rot) {
    if (!is_finite(loc) || !is_finite(rot)) return false;
    Call c(comp, L"K2_SetRelativeLocationAndRotation");
    c.vec(L"NewLocation", loc).rot(L"NewRotation", rot).b(L"bSweep", false).b(L"bTeleport", true);
    return c.invoke();
}

bool read_relative(UObject* comp, Vec3& loc, Rot& rot) {
    if (!alive(comp)) return false;
    return read_vec(comp, L"RelativeLocation", loc) && read_rot(comp, L"RelativeRotation", rot);
}

std::vector<UObject*> components_of(UObject* actor) {
    std::vector<UObject*> out;
    if (!alive(actor)) return out;
    UClass* comp_class = find_class(L"Class /Script/Engine.ActorComponent");
    if (comp_class == nullptr) return out;
    // Prefer UObjectHook::get_objects_matching first, then also scan FUObjectArray
    // (capped) if empty so objects spawned after UObjectHook init are never missed.
    const std::vector<UObject*> all = comp_class->get_objects_matching(false);
    auto check_and_add = [&](UObject* c) {
        if (!alive(c)) return;
        UObject* cur = c->get_outer();
        for (int hop = 0; hop < 8 && cur != nullptr; ++hop) {
            if (cur == actor) {
                out.push_back(c);
                return;
            }
            UObject* next = alive(cur) ? cur->get_outer() : nullptr;
            if (next == cur) break;
            cur = next;
        }
    };
    for (UObject* c : all) check_and_add(c);
    if (out.empty()) {
        auto* arr = API::get()->get_uobject_array();
        if (arr != nullptr) {
            const int n = std::min(arr->get_object_count(), 200000);
            for (int i = 0; i < n; ++i) {
                UObject* o = arr->get_object(i);
                if (alive(o) && o->is_a(comp_class)) check_and_add(o);
            }
        }
    }
    return out;
}

UObject* component_named(UObject* actor, std::string_view name) {
    if (!alive(actor) || name.empty()) return nullptr;
    if (UObject* o = read_object(actor, widen(name))) return o;
    for (UObject* c : components_of(actor)) {
        if (short_name(c) == name) return c;
    }
    return nullptr;
}

Hit line_trace(UObject* world_context, const Vec3& start, const Vec3& end) {
    Hit out;
    static UObject* ksl = nullptr;
    static UObject* gps = nullptr;
    if (!alive(ksl)) ksl = cdo(L"Class /Script/Engine.KismetSystemLibrary");
    if (!alive(gps)) gps = cdo(L"Class /Script/Engine.GameplayStatics");
    if (ksl == nullptr || !alive(world_context)) return out;

    Call t(ksl, L"LineTraceSingle");
    if (!t) return out;
    t.obj(L"WorldContextObject", world_context)
     .vec(L"Start", start).vec(L"End", end)
     .u8(L"TraceChannel", 0 /* TraceTypeQuery1 = Visibility */)
     .b(L"bTraceComplex", false)
     .u8(L"DrawDebugType", 0)
     .b(L"bIgnoreSelf", true);
    if (!t.invoke()) return out;
    out.hit = t.get_b();
    if (!out.hit) return out;

    // Unpack FHitResult through BreakHitResult so its layout is never assumed.
    FProperty* hit_prop = t.param(L"OutHit");
    const int hit_size = struct_size_of(hit_prop);
    if (gps != nullptr && hit_prop != nullptr && hit_size > 0) {
        Call br(gps, L"BreakHitResult");
        void* dst = br.data(L"Hit");
        void* src = t.data(L"OutHit");
        if (br && dst != nullptr && src != nullptr) {
            std::memcpy(dst, src, (size_t)hit_size);
            if (br.invoke()) {
                out.impact = br.get_vec(L"ImpactPoint");
                out.distance = br.get_real(L"Distance");
                out.actor = br.get_obj(L"HitActor");
                out.component = br.get_obj(L"HitComponent");
            }
            // The copied FHitResult holds no owning allocations; zero so nothing is
            // double-freed if the buffer is ever destructed engine-side.
            std::memset(dst, 0, (size_t)hit_size);
        }
    }
    return out;
}

Hit sphere_trace(UObject* world_context, const Vec3& start, const Vec3& end, double radius_cm) {
    Hit out;
    static UObject* ksl = nullptr;
    static UObject* gps = nullptr;
    if (!alive(ksl)) ksl = cdo(L"Class /Script/Engine.KismetSystemLibrary");
    if (!alive(gps)) gps = cdo(L"Class /Script/Engine.GameplayStatics");
    if (ksl == nullptr || !alive(world_context)) return out;
    if (find_function(ksl, L"SphereTraceSingle") == nullptr) {
        return line_trace(world_context, start, end);
    }

    Call t(ksl, L"SphereTraceSingle");
    if (!t) return line_trace(world_context, start, end);
    t.obj(L"WorldContextObject", world_context)
     .vec(L"Start", start).vec(L"End", end)
     .real(L"Radius", radius_cm > 0.5 ? radius_cm : 5.0)
     .u8(L"TraceChannel", 0 /* TraceTypeQuery1 = Visibility */)
     .b(L"bTraceComplex", false)
     .u8(L"DrawDebugType", 0)
     .b(L"bIgnoreSelf", true);
    if (!t.invoke()) return out;
    out.hit = t.get_b();
    if (!out.hit) return out;

    FProperty* hit_prop = t.param(L"OutHit");
    const int hit_size = struct_size_of(hit_prop);
    if (gps != nullptr && hit_prop != nullptr && hit_size > 0) {
        Call br(gps, L"BreakHitResult");
        void* dst = br.data(L"Hit");
        void* src = t.data(L"OutHit");
        if (br && dst != nullptr && src != nullptr) {
            std::memcpy(dst, src, (size_t)hit_size);
            if (br.invoke()) {
                out.impact = br.get_vec(L"ImpactPoint");
                out.distance = br.get_real(L"Distance");
                out.actor = br.get_obj(L"HitActor");
                out.component = br.get_obj(L"HitComponent");
            }
            std::memset(dst, 0, (size_t)hit_size);
        }
    }
    return out;
}

bool find_raw_bone_fname(UObject* comp, std::string_view bone_name, uint8_t out_raw[8]) {
    if (!alive(comp) || bone_name.empty() || out_raw == nullptr) return false;
    Call nb(comp, L"GetNumBones");
    if (!nb || !nb.invoke()) return false;
    const int n = nb.get_i32();
    for (int i = 0; i < n && i < 450; ++i) {
        Call bn(comp, L"GetBoneName");
        bn.i32(L"BoneIndex", i);
        if (!bn || !bn.invoke()) break;
        if (bn.get_fname() != bone_name) continue;
        void* raw = bn.data(L"ReturnValue");
        if (raw == nullptr) return false;
        std::memcpy(out_raw, raw, 8);
        return true;
    }
    return false;
}

bool read_bone_world_transform(UObject* comp, const uint8_t raw_fname[8], Transform& out) {
    if (!alive(comp) || raw_fname == nullptr) return false;
    // Prefer GetSocketTransform(InSocketName, RTS_World=0) on SceneComponent/SkinnedMeshComponent.
    Call st(comp, L"GetSocketTransform");
    if (st && st.try_raw({L"InSocketName", L"SocketName"}, raw_fname, 8)) {
        st.try_u8({L"TransformSpace", L"Space"}, 0 /* RTS_World */);
        if (st.invoke()) {
            out = st.get_tf();
            if (mathx::is_sane(out.translation) && mathx::is_sane(out.rotation)) {
                return true;
            }
        }
    }
    // Fallback to GetBoneTransform(BoneName, RTS_World=0) if present.
    Call bt(comp, L"GetBoneTransform");
    if (bt && bt.try_raw({L"InBoneName", L"BoneName"}, raw_fname, 8)) {
        bt.try_u8({L"TransformSpace", L"BoneSpace"}, 0 /* RTS_World */);
        if (bt.invoke()) {
            out = bt.get_tf();
            if (mathx::is_sane(out.translation) && mathx::is_sane(out.rotation)) {
                return true;
            }
        }
    }
    return false;
}

bool game_window_focused() {
    HWND fg = ::GetForegroundWindow();
    if (fg == nullptr) return false;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(fg, &pid);
    return pid == ::GetCurrentProcessId();
}

} // namespace cvr::ue
