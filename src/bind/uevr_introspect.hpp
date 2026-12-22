// CaretakerVR -- live IIntrospect implementation over UEVR (binding layer).
#pragma once

#include "introspect/discovery.hpp"

namespace cvr {

class UevrIntrospect final : public introspect::IIntrospect {
public:
    introspect::ObjectInfo find_uobject(const std::string& path) override;
    introspect::ObjectInfo engine() override;
    introspect::ObjectInfo player_controller(int index) override;
    introspect::ObjectInfo local_pawn(int index) override;
    introspect::ObjectInfo first_instance(const std::string& class_path) override;
    introspect::ObjectInfo read_object(const introspect::ObjectInfo& owner, const std::string& property) override;
    introspect::ObjectInfo component_by_class(const introspect::ObjectInfo& actor, const std::string& class_path) override;
    std::vector<introspect::ComponentInfo> components(const introspect::ObjectInfo& actor) override;
    std::vector<introspect::FunctionInfo>  functions(const introspect::ObjectInfo& obj) override;
    int object_count() override;
};

} // namespace cvr
