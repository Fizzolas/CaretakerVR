// CaretakerVR -- live IIntrospect implementation over UEVR.
#include "bind/uevr_introspect.hpp"

#include "bind/ue.hpp"
#include "core/seh.hpp"

namespace cvr {

using namespace cvr::introspect;

namespace {

ObjectInfo to_info(ue::UObject* obj) {
    ObjectInfo info;
    if (!ue::alive(obj)) return info;
    info.id = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(obj));
    info.class_name = ue::class_name(obj);
    info.full_name = ue::full_name(obj);
    return info;
}

ue::UObject* from_info(const ObjectInfo& info) {
    if (!info.ok()) return nullptr;
    auto* o = reinterpret_cast<ue::UObject*>(static_cast<uintptr_t>(info.id));
    return ue::alive(o) ? o : nullptr;
}

template <typename T, typename Fn>
T safe_eval(T fallback, Fn&& fn) {
    T out = std::move(fallback);
    cvr::seh::call([&] {
        try {
            out = fn();
        } catch (...) {
        }
    });
    return out;
}

} // namespace

ObjectInfo UevrIntrospect::find_uobject(const std::string& path) {
    return safe_eval(ObjectInfo{}, [&] {
        ue::UObject* o = ue::API::get()->find_uobject<ue::UObject>(ue::widen(path));
        return to_info(o);
    });
}

ObjectInfo UevrIntrospect::engine() {
    return safe_eval(ObjectInfo{}, [&] {
        return to_info(reinterpret_cast<ue::UObject*>(ue::API::get()->get_engine()));
    });
}

ObjectInfo UevrIntrospect::player_controller(int index) {
    return safe_eval(ObjectInfo{}, [&] {
        return to_info(ue::API::get()->get_player_controller(index));
    });
}

ObjectInfo UevrIntrospect::local_pawn(int index) {
    return safe_eval(ObjectInfo{}, [&] {
        return to_info(ue::API::get()->get_local_pawn(index));
    });
}

ObjectInfo UevrIntrospect::first_instance(const std::string& class_path) {
    return safe_eval(ObjectInfo{}, [&] {
        ue::UClass* c = ue::find_class(ue::widen(class_path));
        if (c == nullptr) return ObjectInfo{};
        return to_info(c->get_first_object_matching(false));
    });
}

ObjectInfo UevrIntrospect::read_object(const ObjectInfo& owner, const std::string& property) {
    return safe_eval(ObjectInfo{}, [&] {
        ue::UObject* o = from_info(owner);
        if (o == nullptr) return ObjectInfo{};
        return to_info(ue::read_object(o, ue::widen(property)));
    });
}

ObjectInfo UevrIntrospect::component_by_class(const ObjectInfo& actor, const std::string& class_path) {
    return safe_eval(ObjectInfo{}, [&] {
        ue::UObject* a = from_info(actor);
        if (a == nullptr) return ObjectInfo{};
        const std::wstring wcls = ue::widen(class_path);
        for (ue::UObject* c : ue::components_of(a)) {
            if (ue::is_a(c, wcls)) return to_info(c);
        }
        return ObjectInfo{};
    });
}

std::vector<ComponentInfo> UevrIntrospect::components(const ObjectInfo& actor) {
    return safe_eval(std::vector<ComponentInfo>{}, [&] {
        std::vector<ComponentInfo> out;
        ue::UObject* a = from_info(actor);
        if (a == nullptr) return out;
        for (ue::UObject* c : ue::components_of(a)) {
            if (!ue::alive(c)) continue;
            ComponentInfo ci;
            ci.object = to_info(c);
            ci.name = ue::short_name(c);
            ci.class_name = ci.object.class_name;
            out.push_back(std::move(ci));
        }
        return out;
    });
}

std::vector<FunctionInfo> UevrIntrospect::functions(const ObjectInfo& obj) {
    return safe_eval(std::vector<FunctionInfo>{}, [&] {
        std::vector<FunctionInfo> out;
        ue::UObject* o = from_info(obj);
        if (o == nullptr) return out;
        ue::UClass* fn_class = ue::UFunction::static_class();
        if (fn_class == nullptr) return out;
        int depth = 0;
        for (ue::UStruct* cur = reinterpret_cast<ue::UStruct*>(o->get_class());
             cur != nullptr && depth < 12;
             cur = cur->get_super_struct(), ++depth) {
            if (!ue::alive(reinterpret_cast<const ue::UObject*>(cur))) break;
            const std::string owner_cls = ue::short_name(reinterpret_cast<const ue::UObject*>(cur));
            int guard = 0;
            for (auto* fld = cur->get_children(); fld != nullptr && guard < 2000; fld = fld->get_next(), ++guard) {
                auto* fobj = reinterpret_cast<ue::UObject*>(fld);
                if (!ue::alive(fobj)) break;
                if (fobj->is_a(fn_class)) {
                    out.push_back(FunctionInfo{ue::short_name(fobj), owner_cls});
                }
            }
        }
        return out;
    });
}

int UevrIntrospect::object_count() {
    return safe_eval(0, [&] {
        auto* arr = ue::API::get()->get_uobject_array();
        return arr ? arr->get_object_count() : 0;
    });
}

} // namespace cvr
