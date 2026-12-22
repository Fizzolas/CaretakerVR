#include "introspect/discovery.hpp"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <set>
#include <utility>

namespace cvr::introspect {
namespace {

// ------------------------------------------------------------------ helpers

std::string class_of(const ObjectInfo& o) {
    if (!o.class_name.empty()) return o.class_name;
    return parse_object_line(o.full_name).class_name;
}

std::string pad(std::string s, std::size_t width) {
    if (s.size() < width) s.append(width - s.size(), ' ');
    return s;
}

std::string join(const std::vector<std::string>& v, const char* sep) {
    std::string out;
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i) out += sep;
        out += v[i];
    }
    return out;
}

std::string fixed(double v, int digits) {
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "%.*f", digits, v);
    return buf;
}

const char* status_tag(StepStatus s) {
    switch (s) {
        case StepStatus::Ok: return "ok";
        case StepStatus::Degraded: return "degraded";
        default: return "missing";
    }
}

const char* bool_text(bool b) { return b ? "true" : "false"; }

void add_step(DiscoveryResult& r, std::string name, StepStatus st, std::string detail) {
    r.steps.push_back(Step{std::move(name), st, std::move(detail)});
}

void add_warning(DiscoveryResult& r, std::string w) {
    for (const auto& existing : r.warnings) {
        if (existing == w) return;
    }
    r.warnings.push_back(std::move(w));
}

// Every engine call goes through this. A throwing or half-broken host produces a
// warning and a fallback value, never an exception across the plugin boundary.
template <typename T, typename Fn>
T guarded(DiscoveryResult& r, const char* what, T fallback, Fn&& fn) {
    try {
        return fn();
    } catch (const std::exception& e) {
        add_warning(r, std::string(what) + " threw: " + e.what());
    } catch (...) {
        add_warning(r, std::string(what) + " threw: unknown exception");
    }
    return fallback;
}

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (const char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (c < 0x20) {
                    char buf[8]{};
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(ch);
                }
                break;
        }
    }
    return out;
}

std::string jstr(std::string_view s) { return "\"" + json_escape(s) + "\""; }

std::string jstr_array(const std::vector<std::string>& v) {
    std::string out = "[";
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i) out += ", ";
        out += jstr(v[i]);
    }
    out += "]";
    return out;
}

bool better_hit(const VerbHit& a, const VerbHit& b) {
    if (a.score.rejected != b.score.rejected) return !a.score.rejected;
    if (a.score.score != b.score.score) return a.score.score > b.score.score;
    if (a.score.name != b.score.name) return a.score.name < b.score.name;
    return a.owner_class < b.owner_class;
}

bool better_component_info(const ComponentInfo& a, const ComponentInfo& b) {
    if (a.name != b.name) return a.name < b.name;
    return a.class_name < b.class_name;
}

} // namespace

Discovery::Discovery(IIntrospect& io, DiscoveryConfig cfg) : m_io(io), m_cfg(cfg) {}

// ---------------------------------------------------------------------- run

DiscoveryResult Discovery::run() {
    DiscoveryResult r;

    const int ctrl          = m_cfg.controller_index;
    const int max_objects   = m_cfg.max_objects > 0 ? m_cfg.max_objects : 0;
    const int max_components = m_cfg.max_components > 0 ? m_cfg.max_components : 0;
    const int max_functions  = m_cfg.max_functions > 0 ? m_cfg.max_functions : 0;

    // 0. Object graph size. This is the cap that makes a raw walk safe; when the
    //    graph is bigger than the budget we refuse the array-scanning fallbacks.
    r.objects_seen = guarded<int>(r, "object_count", 0, [&] { return m_io.object_count(); });
    if (r.objects_seen < 0) r.objects_seen = 0;
    const bool over_cap = max_objects > 0 && r.objects_seen > max_objects;
    if (over_cap) {
        add_warning(r, "object graph has " + std::to_string(r.objects_seen) + " objects, above the " +
                           std::to_string(max_objects) + " cap; array-scanning fallbacks were skipped");
    }

    // 1. Engine: find_uobject first (exact, cheap), GEngine second.
    ObjectInfo eng = guarded<ObjectInfo>(r, "find_uobject(engine)", {},
                                         [&] { return m_io.find_uobject("Class /Script/Engine.Engine"); });
    std::string eng_how = "find_uobject(Class /Script/Engine.Engine)";
    StepStatus  eng_st  = StepStatus::Ok;
    if (!eng.ok()) {
        eng    = guarded<ObjectInfo>(r, "get_engine", {}, [&] { return m_io.engine(); });
        eng_how = "get_engine()";
        eng_st  = StepStatus::Degraded;
    }
    if (eng.ok()) {
        r.report.found_engine = true;
        r.engine_class        = class_of(eng);
        r.engine_path         = eng.full_name;
        add_step(r, "engine", eng_st, r.engine_class + " via " + eng_how);
    } else {
        add_step(r, "engine", StepStatus::Missing, "no engine from find_uobject or get_engine()");
        add_warning(r, "engine not found; discovery cannot continue reliably");
    }

    // 2. Player controller.
    ObjectInfo pc = guarded<ObjectInfo>(r, "get_player_controller", {},
                                        [&] { return m_io.player_controller(ctrl); });
    std::string pc_how = "get_player_controller(" + std::to_string(ctrl) + ")";
    StepStatus  pc_st  = StepStatus::Ok;
    if (!pc.ok() && !over_cap) {
        pc    = guarded<ObjectInfo>(r, "first_instance(PlayerController)", {},
                                    [&] { return m_io.first_instance("Class /Script/Engine.PlayerController"); });
        pc_how = "first_instance(Class /Script/Engine.PlayerController)";
        pc_st  = StepStatus::Degraded;
        if (pc.ok()) {
            add_warning(r, "player controller came from a class lookup; split-screen may bind the wrong one");
        }
    }
    if (pc.ok()) {
        r.report.found_player_controller = true;
        r.controller_class               = class_of(pc);
        r.controller_path                = pc.full_name;
        add_step(r, "player_controller", pc_st, r.controller_class + " via " + pc_how);
    } else {
        add_step(r, "player_controller", StepStatus::Missing, "no player controller at index " + std::to_string(ctrl));
        add_warning(r, "no player controller; pawn and world lookups have no starting point");
    }

    // 3. Pawn: local_pawn, then the controller's own properties.
    ObjectInfo pawn = guarded<ObjectInfo>(r, "get_local_pawn", {},
                                          [&] { return m_io.local_pawn(ctrl); });
    std::string pawn_how = "get_local_pawn(" + std::to_string(ctrl) + ")";
    StepStatus  pawn_st  = StepStatus::Ok;
    if (!pawn.ok() && pc.ok()) {
        pawn     = guarded<ObjectInfo>(r, "PC.Pawn", {}, [&] { return m_io.read_object(pc, "Pawn"); });
        pawn_how = "PC.Pawn";
        pawn_st  = StepStatus::Degraded;
    }
    if (!pawn.ok() && pc.ok()) {
        pawn     = guarded<ObjectInfo>(r, "PC.AcknowledgedPawn", {},
                                       [&] { return m_io.read_object(pc, "AcknowledgedPawn"); });
        pawn_how = "PC.AcknowledgedPawn";
        pawn_st  = StepStatus::Degraded;
    }
    if (pawn.ok()) {
        r.report.found_pawn = true;
        r.report.pawn_class = class_of(pawn);
        r.pawn_path         = pawn.full_name;
        add_step(r, "pawn", pawn_st, r.report.pawn_class + " via " + pawn_how);
    } else {
        r.failed = true;
        add_step(r, "pawn", StepStatus::Missing, "no pawn from get_local_pawn, PC.Pawn or PC.AcknowledgedPawn");
        add_warning(r, "no pawn; is a level loaded? component, camera and verb discovery were skipped");
    }

    // 4. World.
    ObjectInfo world;
    std::string world_how = "PC.World";
    StepStatus  world_st  = StepStatus::Ok;
    if (pc.ok()) world = guarded<ObjectInfo>(r, "PC.World", {}, [&] { return m_io.read_object(pc, "World"); });
    if (!world.ok() && !over_cap) {
        world     = guarded<ObjectInfo>(r, "first_instance(World)", {},
                                        [&] { return m_io.first_instance("Class /Script/Engine.World"); });
        world_how = "first_instance(Class /Script/Engine.World)";
        world_st  = StepStatus::Degraded;
    }
    if (world.ok()) {
        r.report.found_world = true;
        r.world_class        = class_of(world);
        r.world_path         = world.full_name;
        add_step(r, "world", world_st, r.world_class + " via " + world_how);
    } else {
        add_step(r, "world", StepStatus::Missing, "no world from PC.World or a World instance");
        add_warning(r, "world not found; level-change handling will have nothing to compare");
    }

    // 5. Components on the pawn.
    if (pawn.ok()) {
        std::vector<ComponentInfo> all = guarded<std::vector<ComponentInfo>>(
            r, "components(pawn)", {}, [&] { return m_io.components(pawn); });

        std::vector<ComponentInfo> clean;
        std::set<std::string>      seen;
        for (auto& c : all) {
            if (c.name.empty()) c.name = short_name(c.object.full_name);
            if (c.class_name.empty()) c.class_name = class_of(c.object);
            if (c.name.empty()) continue;
            const std::string key = c.name + "\x1f" + c.class_name;
            if (!seen.insert(key).second) continue;
            clean.push_back(std::move(c));
        }
        std::sort(clean.begin(), clean.end(), better_component_info);

        r.components_total       = static_cast<int>(clean.size());
        r.report.components_scanned = r.components_total;

        if (clean.empty()) {
            add_step(r, "components", StepStatus::Degraded, "pawn has no enumerable components");
            add_warning(r, "pawn has no enumerable components; check the Outer-based component walk");
        } else if (max_components > 0 && static_cast<int>(clean.size()) > max_components) {
            add_warning(r, "component dump truncated: " + std::to_string(clean.size()) + " scanned, " +
                               std::to_string(max_components) + " listed");
            clean.resize(static_cast<std::size_t>(max_components));
            add_step(r, "components", StepStatus::Degraded,
                     std::to_string(r.components_total) + " components, dump truncated");
        } else {
            add_step(r, "components", StepStatus::Ok, std::to_string(r.components_total) + " components");
        }
        r.components = std::move(clean);
    } else {
        add_step(r, "components", StepStatus::Missing, "no pawn to enumerate");
    }

    // 6. Camera: property, then GetComponentByClass, then the listed components.
    bool        cam_found = false;
    std::string cam_name;
    std::string cam_how;
    StepStatus  cam_st = StepStatus::Ok;
    ObjectInfo  cam;
    if (pawn.ok()) {
        cam = guarded<ObjectInfo>(r, "pawn.CameraComponent", {},
                                  [&] { return m_io.read_object(pawn, "CameraComponent"); });
        if (cam.ok()) {
            cam_found = true;
            cam_how   = "pawn.CameraComponent";
            cam_name  = short_name(cam.full_name);
        }
    }
    if (!cam_found && pawn.ok()) {
        cam = guarded<ObjectInfo>(r, "GetComponentByClass(CameraComponent)", {},
                                  [&] { return m_io.component_by_class(pawn, "Class /Script/Engine.CameraComponent"); });
        if (cam.ok()) {
            cam_found = true;
            cam_how   = "GetComponentByClass(CameraComponent)";
            cam_st    = StepStatus::Degraded;
            cam_name  = short_name(cam.full_name);
        }
    }
    if (!cam_found && pawn.ok()) {
        for (const auto& c : r.components) {
            if (!has_token(c.class_name, "Camera")) continue;
            cam_found = true;
            cam_how   = "component scan";
            cam_st    = StepStatus::Degraded;
            cam_name  = c.name;
            cam       = c.object;
            break;
        }
    }
    if (cam_found) {
        if (cam_name.empty()) cam_name = cam.class_name;
        r.report.found_camera    = true;
        r.report.camera_component = cam_name;
        r.camera_path            = cam.full_name;
        add_step(r, "camera", cam_st, cam_name + " via " + cam_how);
    } else {
        add_step(r, "camera", StepStatus::Missing, "no CameraComponent property, class match or camera-named component");
        add_warning(r, "camera component not found; rig offsets will need a fallback");
    }

    // 7. First-person mesh ranking over the component names.
    std::vector<std::string> comp_names;
    comp_names.reserve(r.components.size());
    for (const auto& c : r.components) comp_names.push_back(c.name);
    r.fp_mesh = rank_components(comp_names);

    const int keep = std::min<int>(6, static_cast<int>(r.fp_mesh.ranked.size()));
    for (int i = 0; i < keep; ++i) r.report.fp_mesh_candidates[i] = r.fp_mesh.ranked[static_cast<std::size_t>(i)].name;
    r.report.fp_mesh_count = keep;

    if (r.fp_mesh.ranked.empty()) {
        add_step(r, "fp_mesh", StepStatus::Missing, "no component name matched the mesh token set");
        add_warning(r, "no first-person mesh candidate; the rig cannot attach hands");
    } else {
        const ScoredName& top = r.fp_mesh.ranked.front();
        const StepStatus  st  = r.fp_mesh.confidence < 0.35 ? StepStatus::Degraded : StepStatus::Ok;
        add_step(r, "fp_mesh", st,
                 top.name + " score " + std::to_string(top.score) + " confidence " + fixed(r.fp_mesh.confidence, 2));
        if (st == StepStatus::Degraded) {
            add_warning(r, "first-person mesh confidence is low (" + fixed(r.fp_mesh.confidence, 2) +
                               "); confirm the component by hand in the dump");
        }
    }

    // 8. Verbs: every UFunction on the pawn, its components and the controller.
    std::vector<FunctionInfo> funcs;
    std::set<std::string>     func_seen;
    bool                      func_cap_hit = false;

    auto collect = [&](const ObjectInfo& obj, const char* what) {
        if (!obj.ok() || func_cap_hit) return;
        std::vector<FunctionInfo> list = guarded<std::vector<FunctionInfo>>(
            r, what, {}, [&] { return m_io.functions(obj); });
        for (auto& f : list) {
            if (f.name.empty()) continue;
            if (f.owner_class.empty()) f.owner_class = class_of(obj);
            const std::string key = f.name + "\x1f" + f.owner_class;
            if (!func_seen.insert(key).second) continue;
            if (static_cast<int>(funcs.size()) >= max_functions) {
                func_cap_hit = true;
                break;
            }
            funcs.push_back(std::move(f));
        }
    };

    if (pawn.ok()) {
        collect(pawn, "functions(pawn)");
        for (const auto& c : r.components) collect(c.object, "functions(component)");
        collect(pc, "functions(player_controller)");
    }
    r.functions_scanned = static_cast<int>(funcs.size());
    if (func_cap_hit) {
        add_warning(r, "function scan stopped at the " + std::to_string(max_functions) +
                           " function cap; raise DiscoveryConfig::max_functions to see more");
    }

    for (const auto& f : funcs) {
        VerbScore s = score_verb(f.name);
        if (s.matched.empty()) continue;
        r.verb_hits.push_back(VerbHit{std::move(s), f.owner_class});
    }
    std::sort(r.verb_hits.begin(), r.verb_hits.end(), better_hit);

    bool unmapped_candidate = false;
    for (const auto& h : r.verb_hits) {
        if (!h.score.mapped && !h.score.rejected) unmapped_candidate = true;
        if (!h.score.mapped || h.score.rejected) continue;
        const int vi = verb_index(h.score.verb);
        if (vi < 0 || r.verb_map.supported[vi]) continue;

        r.verb_map.supported[vi] = true;
        VerbBinding& b           = r.verb_map.bindings[vi];
        b.verb                   = h.score.verb;
        b.mapped                 = true;
        b.function               = h.score.name;
        b.owner_class            = h.owner_class;
        b.score                  = h.score.score;
        b.prefix                 = h.score.prefix;
        b.negative_hits          = h.score.negative_hits;
        ++r.verb_map.count;
        r.report.verb_supported[vi] = true;
    }

    if (r.verb_hits.empty()) {
        add_step(r, "verbs", StepStatus::Missing,
                 "no UFunction matched the verb tokens (" + std::to_string(r.functions_scanned) + " scanned)");
        add_warning(r, "no verb candidates; interaction falls back to synthetic input");
    } else if (r.verb_map.count == 0) {
        add_step(r, "verbs", StepStatus::Degraded,
                 std::to_string(r.verb_hits.size()) + " candidates, none callable");
        add_warning(r, "verb candidates exist but none is locally callable");
    } else {
        add_step(r, "verbs", StepStatus::Ok,
                 std::to_string(r.verb_map.count) + " bound of " + std::to_string(r.verb_hits.size()) +
                     " candidates (" + std::to_string(r.functions_scanned) + " functions scanned)");
    }

    std::vector<std::string> missing_verbs;
    for (int i = 0; i < static_cast<int>(Verb::Count); ++i) {
        if (!r.report.verb_supported[i]) missing_verbs.push_back(verb_name(static_cast<Verb>(i)));
    }
    if (!missing_verbs.empty()) {
        add_warning(r, "unsupported verbs: " + join(missing_verbs, ", "));
    }
    if (unmapped_candidate) {
        add_warning(r, "Connect/Attach/Hose/Socket matched a UFunction but have no Verb in Types.hpp; "
                       "they are listed as candidates only");
    }

    r.failed = !r.report.found_pawn;
    return r;
}

// ---------------------------------------------------------------- text dump

std::string Discovery::format_text(const DiscoveryResult& r) const {
    std::string o;
    o += "=== CaretakerVR discovery (schema cvr.discovery/1) ===\n";

    o += "\nsteps\n";
    for (const auto& s : r.steps) {
        o += "  [" + pad(status_tag(s.status), 8) + "] " + pad(s.name, 18) + s.detail + "\n";
    }

    o += "\nobject graph\n";
    auto object_line = [&](const char* label, const std::string& cls, const std::string& path) {
        o += "  " + pad(label, 18) + ": ";
        o += cls.empty() ? std::string("(not found)") : cls;
        if (!path.empty()) o += "  " + path;
        o += "\n";
    };
    object_line("engine", r.engine_class, r.engine_path);
    object_line("world", r.world_class, r.world_path);
    object_line("player_controller", r.controller_class, r.controller_path);
    object_line("pawn", r.report.pawn_class, r.pawn_path);
    object_line("camera", r.report.camera_component, r.camera_path);

    o += "\ncomponents on pawn (" + std::to_string(r.components_total) + " scanned, " +
         std::to_string(r.components.size()) + " listed)\n";
    if (r.components.empty()) {
        o += "  (none)\n";
    } else {
        for (const auto& c : r.components) {
            o += "  " + pad(c.name, 32) + c.class_name + "\n";
        }
    }

    o += "\nfp mesh ranking (confidence " + fixed(r.fp_mesh.confidence, 2) + ", " +
         std::to_string(r.fp_mesh.ranked.size()) + " ranked, " +
         std::to_string(r.fp_mesh.excluded.size()) + " excluded)\n";
    for (std::size_t i = 0; i < r.fp_mesh.ranked.size(); ++i) {
        const ScoredName& s = r.fp_mesh.ranked[i];
        o += "  " + std::to_string(i + 1) + ". " + pad(s.name, 32) + pad(std::to_string(s.score), 6) +
             " [" + join(s.matched, ", ") + "]\n";
    }
    for (const auto& s : r.fp_mesh.excluded) {
        o += "  -  " + pad(s.name, 32) + pad(std::to_string(s.score), 6) +
             " [excluded: " + join(s.negative_hits, ", ") + "]\n";
    }

    o += "\nverb candidates (" + std::to_string(r.verb_hits.size()) + " of " +
         std::to_string(r.functions_scanned) + " functions)\n";
    if (r.verb_hits.empty()) o += "  (none)\n";
    for (const auto& h : r.verb_hits) {
        std::string line = "  " + pad(h.score.name, 30) + pad(h.owner_class, 28) +
                           pad(std::to_string(h.score.score), 7) + "prefix " + h.score.prefix + "  -> " +
                           (h.score.mapped ? verb_name(h.score.verb) : "unknown");
        if (h.score.rejected) line += "  [rejected]";
        o += line + "\n";
    }

    o += "\nverb map\n";
    if (r.verb_map.count == 0) o += "  (empty)\n";
    for (int i = 0; i < static_cast<int>(Verb::Count); ++i) {
        if (!r.verb_map.supported[i]) continue;
        const VerbBinding& b = r.verb_map.bindings[i];
        o += "  " + pad(verb_name(static_cast<Verb>(i)), 10) + "<- " + b.function + " (" + b.owner_class +
             ", score " + std::to_string(b.score) + ")\n";
    }
    o += "  unsupported: ";
    {
        std::vector<std::string> missing;
        for (int i = 0; i < static_cast<int>(Verb::Count); ++i) {
            if (!r.verb_map.supported[i]) missing.push_back(verb_name(static_cast<Verb>(i)));
        }
        o += missing.empty() ? std::string("(none)") : join(missing, ", ");
    }
    o += "\n";

    o += "\nwarnings\n";
    if (r.warnings.empty()) o += "  (none)\n";
    for (const auto& w : r.warnings) o += "  ! " + w + "\n";

    o += "=== end discovery ===\n";
    return o;
}

// ---------------------------------------------------------------- json dump

std::string Discovery::format_json(const DiscoveryResult& r) const {
    std::string o;
    o += "{\n";
    o += "  \"schema\": \"cvr.discovery/1\",\n";
    o += "  \"probe\": {\"controller_index\": " + std::to_string(m_cfg.controller_index) +
         ", \"object_cap\": " + std::to_string(m_cfg.max_objects) +
         ", \"objects_seen\": " + std::to_string(r.objects_seen) +
         ", \"functions_scanned\": " + std::to_string(r.functions_scanned) + "},\n";

    auto object_block = [&](const char* key, bool found, const std::string& cls, const std::string& path) {
        o += "  \"" + std::string(key) + "\": {\"found\": " + bool_text(found) + ", \"class\": " + jstr(cls) +
             ", \"path\": " + jstr(path) + "},\n";
    };
    object_block("engine", r.report.found_engine, r.engine_class, r.engine_path);
    object_block("world", r.report.found_world, r.world_class, r.world_path);
    object_block("player_controller", r.report.found_player_controller, r.controller_class, r.controller_path);

    o += "  \"pawn\": {\"found\": " + std::string(bool_text(r.report.found_pawn)) + ", \"class\": " +
         jstr(r.report.pawn_class) + ", \"path\": " + jstr(r.pawn_path) + ", \"components\": [";
    for (std::size_t i = 0; i < r.components.size(); ++i) {
        if (i) o += ", ";
        o += "{\"name\": " + jstr(r.components[i].name) + ", \"class\": " + jstr(r.components[i].class_name) + "}";
    }
    o += "]},\n";

    o += "  \"camera\": {\"found\": " + std::string(bool_text(r.report.found_camera)) +
         ", \"component\": " + jstr(r.report.camera_component) + ", \"path\": " + jstr(r.camera_path) + "},\n";

    o += "  \"fp_mesh\": {\"confidence\": " + fixed(r.fp_mesh.confidence, 3) + ", \"candidates\": [";
    for (std::size_t i = 0; i < r.fp_mesh.ranked.size(); ++i) {
        if (i) o += ", ";
        const ScoredName& s = r.fp_mesh.ranked[i];
        o += "{\"name\": " + jstr(s.name) + ", \"score\": " + std::to_string(s.score) +
             ", \"matched\": " + jstr_array(s.matched) + "}";
    }
    o += "], \"excluded\": [";
    for (std::size_t i = 0; i < r.fp_mesh.excluded.size(); ++i) {
        if (i) o += ", ";
        const ScoredName& s = r.fp_mesh.excluded[i];
        o += "{\"name\": " + jstr(s.name) + ", \"score\": " + std::to_string(s.score) +
             ", \"negative\": " + jstr_array(s.negative_hits) + "}";
    }
    o += "]},\n";

    o += "  \"verbs\": {\"supported\": [";
    {
        bool first = true;
        for (int i = 0; i < static_cast<int>(Verb::Count); ++i) {
            if (!r.verb_map.supported[i]) continue;
            if (!first) o += ", ";
            first = false;
            o += jstr(verb_name(static_cast<Verb>(i)));
        }
    }
    o += "], \"bindings\": [";
    {
        bool first = true;
        for (int i = 0; i < static_cast<int>(Verb::Count); ++i) {
            if (!r.verb_map.supported[i]) continue;
            const VerbBinding& b = r.verb_map.bindings[i];
            if (!first) o += ", ";
            first = false;
            o += "{\"verb\": " + jstr(verb_name(static_cast<Verb>(i))) + ", \"function\": " + jstr(b.function) +
                 ", \"owner\": " + jstr(b.owner_class) + ", \"score\": " + std::to_string(b.score) +
                 ", \"prefix\": " + jstr(b.prefix) + "}";
        }
    }
    o += "], \"candidates\": [";
    for (std::size_t i = 0; i < r.verb_hits.size(); ++i) {
        if (i) o += ", ";
        const VerbHit& h = r.verb_hits[i];
        o += "{\"function\": " + jstr(h.score.name) + ", \"owner\": " + jstr(h.owner_class) +
             ", \"verb\": " + jstr(h.score.mapped ? verb_name(h.score.verb) : "unknown") +
             ", \"mapped\": " + bool_text(h.score.mapped) + ", \"rejected\": " + bool_text(h.score.rejected) +
             ", \"score\": " + std::to_string(h.score.score) + ", \"prefix\": " + jstr(h.score.prefix) +
             ", \"negative\": " + jstr_array(h.score.negative_hits) + "}";
    }
    o += "]},\n";

    o += "  \"warnings\": [";
    for (std::size_t i = 0; i < r.warnings.size(); ++i) {
        if (i) o += ", ";
        o += jstr(r.warnings[i]);
    }
    o += "],\n";

    o += "  \"steps\": [";
    for (std::size_t i = 0; i < r.steps.size(); ++i) {
        if (i) o += ", ";
        o += "{\"name\": " + jstr(r.steps[i].name) + ", \"status\": " + jstr(status_tag(r.steps[i].status)) +
             ", \"detail\": " + jstr(r.steps[i].detail) + "}";
    }
    o += "]\n";
    o += "}\n";
    return o;
}

} // namespace cvr::introspect
