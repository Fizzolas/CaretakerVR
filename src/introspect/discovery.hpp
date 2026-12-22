// CaretakerVR — discovery orchestration.
//
// This file knows *what to ask in what order* and *how to report it*. It knows
// nothing about UEVR: every engine touch goes through IIntrospect, which the
// binding layer implements over API::get() and the test suite implements over a
// scripted fake. That is what makes the probe reviewable before the game runs.
//
// The pass is deliberately instance-first: the game's own class names are
// unknown, so we start from the live engine/controller/pawn and read names off
// the objects we find instead of guessing /Script paths.
#pragma once

#include <cmath>   // host/Types.hpp uses std::sqrt/isfinite without including it
#include <cstdint>
#include <string>
#include <vector>

#include "host/Types.hpp"
#include "introspect/patterns.hpp"

namespace cvr::introspect {

// A live UObject, reduced to what discovery needs. id == 0 means "not found".
// The binding must fill class_name (UObject::get_class()->get_fname()) and
// full_name (UObject::get_full_name()).
struct ObjectInfo {
    uint64_t    id{0};
    std::string class_name;
    std::string full_name;
    bool ok() const { return id != 0; }
};

struct ComponentInfo {
    ObjectInfo  object;      // id may be 0 in a degraded host; name/class still usable
    std::string name;        // short name, e.g. "CharacterMesh0"
    std::string class_name;  // e.g. "SkeletalMeshComponent"
};

struct FunctionInfo {
    std::string name;         // UFunction name, e.g. "Server_Grab"
    std::string owner_class;  // class that declares it
};

// The one seam between discovery and the engine. Implementations must not throw;
// Discovery guards every call anyway, because a UEVR call can fail in ways the
// type system cannot express.
class IIntrospect {
public:
    virtual ~IIntrospect() = default;

    // Exact UE path lookup, e.g. "Class /Script/Engine.Engine". Returns the class
    // object for class paths; use first_instance() to get an instance.
    virtual ObjectInfo find_uobject(const std::string& path) = 0;

    // GEngine (API::get_engine()).
    virtual ObjectInfo engine() = 0;

    virtual ObjectInfo player_controller(int index) = 0;
    virtual ObjectInfo local_pawn(int index) = 0;

    // First live instance of a class path (UClass::get_first_object_matching()).
    virtual ObjectInfo first_instance(const std::string& class_path) = 0;

    // Read an object-typed property, e.g. PC "Pawn" or "World".
    virtual ObjectInfo read_object(const ObjectInfo& owner, const std::string& property) = 0;

    // Actor component by class, the GetComponentByClass equivalent.
    virtual ObjectInfo component_by_class(const ObjectInfo& actor, const std::string& class_path) = 0;

    // Every component whose Outer is the actor, in engine order.
    virtual std::vector<ComponentInfo> components(const ObjectInfo& actor) = 0;

    // Every UFunction reachable on the object's class, including inherited ones.
    // The binding walks UStruct::get_super_struct() and UStruct::get_children().
    virtual std::vector<FunctionInfo> functions(const ObjectInfo& obj) = 0;

    // FUObjectArray::get_object_count(), for the safety cap and the report.
    virtual int object_count() = 0;
};

struct DiscoveryConfig {
    int controller_index{0};
    int max_objects{200000};    // refuse to walk a bigger object graph
    int max_components{256};    // listed components (all are counted)
    int max_functions{4000};    // UFunctions inspected across all owner classes
};

// A verb candidate plus the class that owns the UFunction.
struct VerbHit {
    VerbScore   score;
    std::string owner_class;
};

// What the interaction layer needs to call a verb. This is the discovery-side
// shape of the interaction layer's VerbMap: one binding per Verb.
struct VerbBinding {
    Verb        verb{Verb::Count};
    bool        mapped{false};
    std::string function;
    std::string owner_class;
    int         score{0};
    std::string prefix;
    std::vector<std::string> negative_hits;
};

struct DiscoveredVerbMap {
    bool        supported[static_cast<int>(Verb::Count)]{};
    VerbBinding bindings[static_cast<int>(Verb::Count)]{};
    int         count{0};

    bool has(Verb v) const {
        const int i = verb_index(v);
        return i >= 0 && supported[i];
    }
    const VerbBinding* get(Verb v) const {
        const int i = verb_index(v);
        return (i >= 0 && supported[i]) ? &bindings[i] : nullptr;
    }
};

enum class StepStatus { Ok, Degraded, Missing };

struct Step {
    std::string name;
    StepStatus  status{StepStatus::Missing};
    std::string detail;   // which lookup worked, or why nothing did
};

struct DiscoveryResult {
    DiscoveryReport     report;
    DiscoveredVerbMap   verb_map;

    std::vector<ComponentInfo> components;   // listed, sorted, capped
    std::vector<VerbHit>       verb_hits;    // best first, rejected last
    RankResult                 fp_mesh;

    std::vector<Step>        steps;
    std::vector<std::string> warnings;

    std::string engine_class, engine_path;
    std::string world_class, world_path;
    std::string controller_class, controller_path;
    std::string pawn_path;
    std::string camera_path;

    int  components_total{0};
    int  functions_scanned{0};
    int  objects_seen{0};
    bool failed{false};   // no pawn: nothing downstream can work

    bool has(Verb v) const { return verb_map.has(v); }
    const VerbBinding* binding(Verb v) const { return verb_map.get(v); }
};

class Discovery {
public:
    explicit Discovery(IIntrospect& io, DiscoveryConfig cfg = DiscoveryConfig{});

    // Runs the whole pass. Never throws; failures become steps/warnings.
    DiscoveryResult run();

    // Pasteable into a bug report. Deterministic for a given result.
    std::string format_text(const DiscoveryResult& r) const;

    // Valid JSON (schema cvr.discovery/1), same content as format_text.
    std::string format_json(const DiscoveryResult& r) const;

private:
    IIntrospect&    m_io;
    DiscoveryConfig m_cfg;
};

} // namespace cvr::introspect
