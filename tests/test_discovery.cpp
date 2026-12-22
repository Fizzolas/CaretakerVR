// test_discovery — pure tests for name ranking and the discovery orchestration.
// No engine, no headset, no framework. Own main; exit code = failure count > 0.
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "introspect/discovery.hpp"
#include "introspect/patterns.hpp"

using namespace cvr;
using namespace cvr::introspect;

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char* expr, int line) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::cout << "FAIL line " << line << ": " << expr << "\n";
    }
}

#define CHECK(cond) check((cond), #cond, __LINE__)

template <typename A, typename B>
void check_eq(const A& a, const B& b, const char* expr, int line) {
    ++g_checks;
    if (!(a == b)) {
        ++g_failures;
        std::cout << "FAIL line " << line << ": " << expr << "\n  got:      [" << a << "]\n  expected: [" << b
                  << "]\n";
    }
}

#define CHECK_EQ(a, b) check_eq((a), (b), #a " == " #b, __LINE__)

bool contains(const std::string& hay, const std::string& needle) {
    return hay.find(needle) != std::string::npos;
}

std::size_t count_of(const std::string& hay, const std::string& needle) {
    std::size_t n = 0;
    for (std::size_t p = hay.find(needle); p != std::string::npos; p = hay.find(needle, p + needle.size())) ++n;
    return n;
}

bool json_balanced(const std::string& s) {
    int  braces = 0, brackets = 0;
    bool in_str = false, esc = false;
    for (const char c : s) {
        if (in_str) {
            if (esc) {
                esc = false;
            } else if (c == '\\') {
                esc = true;
            } else if (c == '"') {
                in_str = false;
            }
            continue;
        }
        if (c == '"') {
            in_str = true;
        } else if (c == '{') {
            ++braces;
        } else if (c == '}') {
            --braces;
        } else if (c == '[') {
            ++brackets;
        } else if (c == ']') {
            --brackets;
        }
        if (braces < 0 || brackets < 0) return false;
    }
    return braces == 0 && brackets == 0 && !in_str;
}

bool has_ranked(const RankResult& r, const std::string& name) {
    for (const auto& s : r.ranked) {
        if (s.name == name) return true;
    }
    return false;
}

bool has_excluded(const RankResult& r, const std::string& name) {
    for (const auto& s : r.excluded) {
        if (s.name == name) return true;
    }
    return false;
}

const ScoredName* find_ranked(const RankResult& r, const std::string& name) {
    for (const auto& s : r.ranked) {
        if (s.name == name) return &s;
    }
    return nullptr;
}

// ------------------------------------------------------------------ patterns

void test_tokenizer() {
    CHECK_EQ(split_words("Mesh1P").size(), std::size_t{3});
    CHECK_EQ(split_words("Mesh1P")[0], std::string("mesh"));
    CHECK_EQ(split_words("Mesh1P")[1], std::string("1"));
    CHECK_EQ(split_words("Mesh1P")[2], std::string("p"));

    CHECK_EQ(split_words("FP_Arms").size(), std::size_t{2});
    CHECK_EQ(split_words("FP_Arms")[0], std::string("fp"));

    CHECK_EQ(split_words("BPLib").size(), std::size_t{2});
    CHECK_EQ(split_words("BPLib")[1], std::string("lib"));

    CHECK(split_words("").empty());
    CHECK(split_words("___").empty());

    const std::string garbage("\xff\xfeGrab", 6);
    CHECK_EQ(split_words(garbage).size(), std::size_t{1});
    CHECK_EQ(split_words(garbage)[0], std::string("grab"));

    const std::string huge(5000, 'A');
    const auto        huge_words = split_words(huge);
    CHECK_EQ(huge_words.size(), std::size_t{1});
    CHECK(huge_words[0].size() <= kMaxNameChars);

    CHECK_EQ(normalize("FP__Arms"), std::string("fp_arms"));
    CHECK_EQ(normalize("  Mesh1P  "), std::string("mesh1p"));
    CHECK_EQ(normalize(""), std::string(""));
}

void test_token_matching() {
    CHECK(has_token("Server_Interact", "Interact"));
    CHECK(!has_token("Interaction", "Interact"));
    CHECK(!has_token("Interacted", "Interact"));
    CHECK(has_token("MyMesh1PComponent", "Mesh1P"));
    CHECK(!has_token("Mesh12P", "Mesh1P"));
    CHECK(has_token("Mesh_1_P", "Mesh1P"));
    CHECK(has_token("BP_InteractDoor", "Interact"));
    CHECK(!has_token("", "Interact"));
    CHECK(!has_token("Grab", ""));
    CHECK(has_token("UIGrabButton", "Grab"));
}

void test_prefixes() {
    CHECK(classify_prefix("Server_Grab") == NamePrefix::Server);
    CHECK(classify_prefix("Client_Use") == NamePrefix::Client);
    CHECK(classify_prefix("BP_Grab") == NamePrefix::Bp);
    CHECK(classify_prefix("UI_Grab") == NamePrefix::Ui);
    CHECK(classify_prefix("Grab") == NamePrefix::None);
    CHECK(classify_prefix("") == NamePrefix::None);
    CHECK_EQ(std::string(prefix_name(NamePrefix::Bp)), std::string("BP"));
    CHECK_EQ(std::string(prefix_name(NamePrefix::None)), std::string("none"));
    CHECK(prefix_weight(NamePrefix::Server) < 0);
    CHECK(prefix_weight(NamePrefix::Ui) < 0);
    CHECK(prefix_weight(NamePrefix::Bp) > 0);
}

void test_component_ranking() {
    const std::vector<std::string> names = {
        "SkeletalMesh", "CharacterMesh0", "Mesh1P", "PreviewMesh", "CameraComponent", "CapsuleComponent",
    };
    const RankResult r = rank_components(names);

    CHECK(!r.ranked.empty());
    CHECK_EQ(r.ranked.front().name, std::string("Mesh1P"));
    CHECK(has_ranked(r, "CharacterMesh0"));
    CHECK(has_ranked(r, "SkeletalMesh"));
    CHECK(has_excluded(r, "PreviewMesh"));
    CHECK(!has_ranked(r, "CameraComponent"));   // no mesh token at all
    CHECK(r.confidence > 0.5);

    const ScoredName* mesh1p = find_ranked(r, "Mesh1P");
    CHECK(mesh1p != nullptr);
    if (mesh1p) {
        CHECK(mesh1p->score == 105);   // Mesh1P 100 + generic Mesh 5
        CHECK(mesh1p->matched.size() == 2);
    }

    // Strong evidence beats weak evidence, in that order.
    const RankResult ordered = rank_components({"SkeletalMesh", "CharacterMesh0", "FirstPersonArms", "Mesh1P"});
    CHECK_EQ(ordered.ranked.size(), std::size_t{4});
    CHECK_EQ(ordered.ranked[0].name, std::string("FirstPersonArms"));
    CHECK_EQ(ordered.ranked[1].name, std::string("Mesh1P"));
    CHECK_EQ(ordered.ranked[2].name, std::string("CharacterMesh0"));
    CHECK_EQ(ordered.ranked[3].name, std::string("SkeletalMesh"));

    const RankResult fp = rank_components({"FP_Arms_Mesh1P", "Mesh"});
    CHECK_EQ(fp.ranked.front().name, std::string("FP_Arms_Mesh1P"));
    CHECK(fp.confidence > 0.9);
    CHECK(fp.ranked.front().score > 200);

    const RankResult weak = rank_components({"Mesh"});
    CHECK(weak.confidence < 0.2);

    // Negatives disqualify, even with strong positive evidence.
    const RankResult bad = rank_components({"Server_Mesh1P", "BP_TestArmsMesh", "EditorPreviewMesh", "Mesh2P"});
    CHECK(has_excluded(bad, "Server_Mesh1P"));
    CHECK(has_excluded(bad, "BP_TestArmsMesh"));
    CHECK(has_excluded(bad, "EditorPreviewMesh"));
    CHECK_EQ(bad.ranked.size(), std::size_t{1});
    CHECK_EQ(bad.ranked.front().name, std::string("Mesh2P"));

    // Empty and garbage input: no crash, no candidates, zero confidence.
    CHECK(rank_components({}).ranked.empty());
    CHECK(rank_components({}).confidence == 0.0);
    const RankResult junk = rank_components({"", "   ", "###", std::string("\x00\x01", 2)});
    CHECK(junk.ranked.empty());
    CHECK(junk.excluded.empty());
    CHECK(junk.confidence == 0.0);

    // Duplicates survive as separate entries without breaking ordering.
    const RankResult dup = rank_components({"Mesh1P", "Mesh1P"});
    CHECK_EQ(dup.ranked.size(), std::size_t{2});
}

void test_component_determinism() {
    std::vector<std::string> names = {
        "Mesh1P", "FirstPersonArms", "CharacterMesh0", "SkeletalMesh", "PreviewMesh", "Arms", "Hands",
        "ViewModel", "Mesh2P", "FP_Mesh", "Server_Mesh1P", "UI_ArmsMesh",
    };
    const RankResult baseline = rank_components(names);

    std::vector<std::string> shuffled = names;
    for (int round = 0; round < 20; ++round) {
        std::reverse(shuffled.begin(), shuffled.end());
        std::rotate(shuffled.begin(), shuffled.begin() + (round % shuffled.size()), shuffled.end());
        const RankResult again = rank_components(shuffled);
        CHECK_EQ(again.ranked.size(), baseline.ranked.size());
        CHECK_EQ(again.excluded.size(), baseline.excluded.size());
        for (std::size_t i = 0; i < baseline.ranked.size(); ++i) {
            CHECK_EQ(again.ranked[i].name, baseline.ranked[i].name);
            CHECK_EQ(again.ranked[i].score, baseline.ranked[i].score);
        }
        CHECK(again.confidence == baseline.confidence);
    }
}

void test_verb_scoring() {
    const VerbScore interact = score_verb("Interact");
    CHECK(interact.mapped);
    CHECK(interact.verb == Verb::Interact);
    CHECK(interact.score == 100);
    CHECK(!interact.rejected);

    CHECK(score_verb("Pickup").verb == Verb::Interact);
    CHECK(score_verb("Pickup").score == 90);
    CHECK(score_verb("Use").verb == Verb::Interact);
    CHECK(score_verb("Grab").verb == Verb::Grab);
    CHECK(score_verb("Release").verb == Verb::Release);
    CHECK(score_verb("Drop").verb == Verb::Release);
    CHECK(score_verb("Throw").verb == Verb::Throw);

    // No Verb exists for these yet: surfaced as candidates, never guessed.
    const VerbScore connect = score_verb("Connect");
    CHECK(!connect.mapped);
    CHECK(!connect.rejected);
    CHECK(connect.score == 60);
    CHECK(!score_verb("Hose").mapped);
    CHECK(!score_verb("Attach").mapped);
    CHECK(!score_verb("Socket").mapped);

    // Prefix and namespace handling.
    const VerbScore server = score_verb("Server_Interact");
    CHECK(server.rejected);
    CHECK(server.prefix == "Server");
    CHECK(server.score < 0);

    const VerbScore client = score_verb("Client_Interact");
    CHECK(!client.rejected);
    CHECK(client.prefix == "Client");
    CHECK(client.score == 85);
    CHECK(client.verb == Verb::Interact);

    const VerbScore ui = score_verb("UI_Grab");
    CHECK(ui.rejected);
    CHECK(ui.prefix == "UI");
    CHECK(ui.mapped);
    CHECK(ui.verb == Verb::Grab);

    const VerbScore bp = score_verb("BP_Grab");
    CHECK(!bp.rejected);
    CHECK(bp.prefix == "BP");
    CHECK(bp.score == 100);

    // Predicates and accessors are not actions.
    CHECK(score_verb("CanGrab").rejected);
    CHECK(score_verb("SetGrabTarget").rejected);
    CHECK(score_verb("PreviewInteract").rejected);
    CHECK(score_verb("GetGrabSocket").score == 5);   // deprioritised, still callable

    // Two verbs in one name: the stronger token wins the mapping.
    CHECK(score_verb("InteractAndGrab").verb == Verb::Interact);
    CHECK(score_verb("GrabRelease").verb == Verb::Grab);

    // Empty / garbage never crashes.
    CHECK(score_verb("").rejected);
    CHECK(score_verb("").score == 0);
    CHECK(!score_verb("").mapped);
    CHECK(score_verb(std::string("\xff\x00", 2)).rejected);
    CHECK(score_verb("Sprint").score == 0);
    CHECK(!score_verb("Sprint").mapped);
}

void test_verb_ranking() {
    const std::vector<VerbScore> ranked =
        rank_verbs({"Grab", "Server_Grab", "Client_Grab", "CanGrab", "Connect", "Jump"});
    CHECK_EQ(ranked.size(), std::size_t{5});   // Jump has no verb token
    CHECK_EQ(ranked[0].name, std::string("Grab"));
    CHECK_EQ(ranked[1].name, std::string("Client_Grab"));
    CHECK_EQ(ranked[2].name, std::string("Connect"));
    CHECK(ranked[3].rejected);
    CHECK(ranked[4].rejected);
    CHECK_EQ(ranked[3].name, std::string("CanGrab"));   // -15 beats -205
    CHECK_EQ(ranked[4].name, std::string("Server_Grab"));

    CHECK(rank_verbs({}).empty());
    CHECK(rank_verbs({"", "###"}).empty());

    CHECK_EQ(std::string(verb_name(Verb::Grab)), std::string("Grab"));
    CHECK_EQ(std::string(verb_name(Verb::Count)), std::string("unknown"));
    CHECK(verb_index(Verb::Grab) == 1);
    CHECK(verb_index(Verb::Count) == -1);

    Verb out = Verb::Count;
    CHECK(parse_verb("grab", out));
    CHECK(out == Verb::Grab);
    CHECK(parse_verb("Release", out));
    CHECK(out == Verb::Release);
    CHECK(!parse_verb("Pickup", out));   // token, not an enum name
    CHECK(!parse_verb("", out));
}

void test_dump_parsing() {
    const NameRef ref = parse_object_line("SkeletalMeshComponent BP_Caretaker_C.CharacterMesh0");
    CHECK_EQ(ref.class_name, std::string("SkeletalMeshComponent"));
    CHECK_EQ(ref.object_path, std::string("BP_Caretaker_C.CharacterMesh0"));

    const NameRef empty = parse_object_line("");
    CHECK(empty.class_name.empty());
    CHECK(empty.object_path.empty());

    const NameRef no_space = parse_object_line("NoSpaceHere");
    CHECK_EQ(no_space.class_name, std::string("NoSpaceHere"));
    CHECK(no_space.object_path.empty());

    const NameRef spaced = parse_object_line("  leading spaces ");
    CHECK_EQ(spaced.class_name, std::string("leading"));
    CHECK_EQ(spaced.object_path, std::string("spaces"));

    CHECK_EQ(short_name("SkeletalMeshComponent BP_Caretaker_C.CharacterMesh0"), std::string("CharacterMesh0"));
    CHECK_EQ(short_name("CameraComponent BP.Pawn.CameraComponent"), std::string("CameraComponent"));
    CHECK_EQ(short_name("NoDots"), std::string("NoDots"));
    CHECK_EQ(short_name(""), std::string(""));
}

// ---------------------------------------------------------------- fake host

class FakeIntrospect : public IIntrospect {
public:
    ObjectInfo eng{1, "Engine", "Engine /Script/Engine.Engine"};
    ObjectInfo world{2, "World", "World /Game/Maps/Power.Power"};
    ObjectInfo pc{3, "BP_PlayerController_C", "BP_PlayerController_C Power.PersistentLevel.BP_PlayerController_C_0"};
    ObjectInfo pawn{4, "BP_Caretaker_C", "BP_Caretaker_C Power.PersistentLevel.Caretaker_C_0"};
    ObjectInfo camera{5, "CameraComponent", "CameraComponent BP_Caretaker_C.CameraComponent"};

    std::vector<ComponentInfo> comps;
    std::vector<FunctionInfo>  funcs;

    int  objects{120000};
    bool engine_by_find{true};
    bool pc_by_api{true};
    bool camera_property{true};
    bool camera_by_class{true};
    bool throw_all{false};
    bool throw_components{false};
    bool throw_functions{false};

    int find_calls{0};
    int first_instance_calls{0};
    int component_calls{0};
    int function_calls{0};

    ObjectInfo find_uobject(const std::string& path) override {
        if (throw_all) throw std::runtime_error("find_uobject failed");
        ++find_calls;
        if (engine_by_find && path == "Class /Script/Engine.Engine") return eng;
        return {};
    }
    ObjectInfo engine() override {
        if (throw_all) throw std::runtime_error("get_engine failed");
        return eng;
    }
    ObjectInfo player_controller(int) override {
        if (throw_all) throw std::runtime_error("get_player_controller failed");
        return pc_by_api ? pc : ObjectInfo{};
    }
    ObjectInfo local_pawn(int) override {
        if (throw_all) throw std::runtime_error("get_local_pawn failed");
        return pawn;
    }
    ObjectInfo first_instance(const std::string& path) override {
        if (throw_all) throw std::runtime_error("first_instance failed");
        ++first_instance_calls;
        if (path.find("World") != std::string::npos) return world;
        if (path.find("PlayerController") != std::string::npos) return pc;
        return {};
    }
    ObjectInfo read_object(const ObjectInfo&, const std::string& property) override {
        if (throw_all) throw std::runtime_error("get_property_data failed");
        if (property == "World") return world;
        if (property == "Pawn") return pawn;
        if (property == "CameraComponent") return camera_property ? camera : ObjectInfo{};
        return {};
    }
    ObjectInfo component_by_class(const ObjectInfo&, const std::string&) override {
        if (throw_all) throw std::runtime_error("component_by_class failed");
        return camera_by_class ? camera : ObjectInfo{};
    }
    std::vector<ComponentInfo> components(const ObjectInfo&) override {
        if (throw_all) throw std::runtime_error("component walk failed");
        if (throw_components) throw std::runtime_error("component walk failed");
        ++component_calls;
        return comps;
    }
    std::vector<FunctionInfo> functions(const ObjectInfo&) override {
        if (throw_all || throw_functions) throw std::runtime_error("function walk failed");
        ++function_calls;
        return funcs;
    }
    int object_count() override {
        if (throw_all) throw std::runtime_error("object_count failed");
        return objects;
    }
};

ComponentInfo comp(int id, const char* name, const char* cls) {
    ComponentInfo c;
    c.object.id         = static_cast<uint64_t>(id);
    c.object.class_name = cls;
    c.object.full_name  = std::string(cls) + " BP_Caretaker_C." + name;
    c.name              = name;
    c.class_name        = cls;
    return c;
}

FakeIntrospect make_happy() {
    FakeIntrospect f;
    f.comps = {
        comp(1000, "CharacterMesh0", "SkeletalMeshComponent"),
        comp(1001, "FirstPersonArms", "SkeletalMeshComponent"),
        comp(1002, "Mesh", "SkeletalMeshComponent"),
        comp(1003, "PreviewMesh", "SkeletalMeshComponent"),
        comp(1004, "CameraComponent", "CameraComponent"),
        comp(1005, "CapsuleComponent", "CapsuleComponent"),
    };
    f.funcs = {
        {"Grab", "BP_Caretaker_C"},
        {"Interact", "BP_Caretaker_C"},
        {"Server_Grab", "BP_Caretaker_C"},
        {"Pickup", "BP_Caretaker_C"},
        {"Release", "BP_Caretaker_C"},
        {"CanGrab", "BP_Caretaker_C"},
        {"SetGrabTarget", "BP_Caretaker_C"},
        {"PreviewInteract", "BP_Caretaker_C"},
        {"ConnectHose", "BP_Caretaker_C"},
        {"Grab", "BP_Caretaker_C"},   // duplicate: must be deduped
        {"Throw", "BP_Caretaker_C"},
        {"Sprint", "BP_PlayerController_C"},
        {"Crouch", "BP_PlayerController_C"},
        {"Jump", "BP_PlayerController_C"},
    };
    return f;
}

// --------------------------------------------------------------- discovery

void test_discovery_happy() {
    FakeIntrospect f = make_happy();
    Discovery      d(f);
    const DiscoveryResult r = d.run();

    CHECK(r.report.found_engine);
    CHECK(r.report.found_world);
    CHECK(r.report.found_player_controller);
    CHECK(r.report.found_pawn);
    CHECK(r.report.found_camera);
    CHECK(!r.failed);

    CHECK_EQ(r.report.pawn_class, std::string("BP_Caretaker_C"));
    CHECK_EQ(r.report.camera_component, std::string("CameraComponent"));
    CHECK_EQ(r.report.components_scanned, 6);
    CHECK_EQ(r.components.size(), std::size_t{6});
    CHECK_EQ(r.functions_scanned, 13);   // 14 listed, one duplicate

    // Components are sorted, so the dump is stable regardless of engine order.
    CHECK_EQ(r.components[0].name, std::string("CameraComponent"));
    CHECK_EQ(r.components[2].name, std::string("CharacterMesh0"));

    CHECK_EQ(r.report.fp_mesh_count, 3);
    CHECK_EQ(std::string(r.report.fp_mesh_candidates[0]), std::string("FirstPersonArms"));
    CHECK_EQ(std::string(r.report.fp_mesh_candidates[1]), std::string("CharacterMesh0"));
    CHECK(r.fp_mesh.confidence > 0.8);
    CHECK(has_excluded(r.fp_mesh, "PreviewMesh"));

    CHECK(r.has(Verb::Interact));
    CHECK(r.has(Verb::Grab));
    CHECK(r.has(Verb::Release));
    CHECK(r.has(Verb::Throw));
    CHECK(!r.has(Verb::Crouch));
    CHECK(!r.has(Verb::Sprint));
    CHECK(!r.has(Verb::Count));

    const VerbBinding* grab = r.binding(Verb::Grab);
    CHECK(grab != nullptr);
    if (grab) {
        CHECK_EQ(grab->function, std::string("Grab"));
        CHECK_EQ(grab->owner_class, std::string("BP_Caretaker_C"));
        CHECK(grab->score == 95);
    }
    const VerbBinding* interact = r.binding(Verb::Interact);
    CHECK(interact != nullptr);
    if (interact) CHECK_EQ(interact->function, std::string("Interact"));

    CHECK(r.binding(Verb::Crouch) == nullptr);
    CHECK_EQ(r.verb_map.count, 4);

    // Every step resolved; nothing missing on the happy path.
    CHECK_EQ(r.steps.size(), std::size_t{8});
    for (const auto& s : r.steps) CHECK(s.status != StepStatus::Missing);

    // The dump names the things the rest of the mod needs.
    const std::string text = d.format_text(r);
    CHECK(contains(text, "components on pawn (6 scanned, 6 listed)"));
    CHECK(contains(text, "FirstPersonArms"));
    CHECK(contains(text, "BP_Caretaker_C"));
    CHECK(contains(text, "confidence 0.89"));
    CHECK(contains(text, "Grab"));
    CHECK(contains(text, "unsupported: Crouch, Sprint"));
    CHECK(contains(text, "=== end discovery ==="));

    const std::string json = d.format_json(r);
    CHECK(contains(json, "\"schema\": \"cvr.discovery/1\""));
    CHECK(contains(json, "\"components\": ["));
    CHECK(contains(json, "\"FirstPersonArms\""));
    CHECK(contains(json, "\"supported\": [\"Interact\", \"Grab\", \"Release\", \"Throw\"]"));
    CHECK(json_balanced(json));
    CHECK_EQ(json.back(), '\n');

    // Deterministic: same host, same bytes.
    FakeIntrospect f2 = make_happy();
    Discovery      d2(f2);
    const DiscoveryResult r2 = d2.run();
    CHECK_EQ(d.format_text(r2), text);
    CHECK_EQ(d.format_json(r2), json);
}

void test_discovery_order_independence() {
    FakeIntrospect f = make_happy();
    std::reverse(f.comps.begin(), f.comps.end());
    std::reverse(f.funcs.begin(), f.funcs.end());
    Discovery d(f);
    const DiscoveryResult r = d.run();

    FakeIntrospect g = make_happy();
    Discovery dg(g);
    const DiscoveryResult rg = dg.run();

    CHECK_EQ(d.format_text(r), dg.format_text(rg));
    CHECK_EQ(d.format_json(r), dg.format_json(rg));
}

void test_discovery_degraded() {
    FakeIntrospect f;
    f.eng  = {};
    f.pc   = {};
    f.pawn = {};
    f.camera = {};
    f.engine_by_find = false;
    f.comps.clear();
    f.funcs.clear();

    Discovery d(f);
    const DiscoveryResult r = d.run();

    CHECK(!r.report.found_engine);
    CHECK(!r.report.found_player_controller);
    CHECK(!r.report.found_pawn);
    CHECK(!r.report.found_camera);
    CHECK(r.failed);
    CHECK(!r.warnings.empty());
    CHECK_EQ(r.components.size(), std::size_t{0});
    CHECK_EQ(r.verb_map.count, 0);

    const std::string text = d.format_text(r);
    CHECK(contains(text, "(not found)"));
    CHECK(contains(text, "no pawn"));
    const std::string json = d.format_json(r);
    CHECK(json_balanced(json));
    CHECK(contains(json, "\"found\": false"));
}

void test_discovery_engine_fallback() {
    FakeIntrospect f = make_happy();
    f.engine_by_find = false;   // find_uobject misses, get_engine() works
    Discovery d(f);
    const DiscoveryResult r = d.run();
    CHECK(r.report.found_engine);
    CHECK_EQ(r.steps[0].name, std::string("engine"));
    CHECK(r.steps[0].status == StepStatus::Degraded);
    CHECK(contains(r.steps[0].detail, "get_engine()"));
}

void test_discovery_pawn_fallback() {
    FakeIntrospect f = make_happy();
    // local_pawn returns nothing; the controller's Pawn property saves us.
    struct NoLocalPawn : FakeIntrospect {
        ObjectInfo local_pawn(int) override { return {}; }
    } g;
    g.comps = f.comps;
    g.funcs = f.funcs;
    Discovery d(g);
    const DiscoveryResult r = d.run();
    CHECK(r.report.found_pawn);
    CHECK(contains(r.steps[2].detail, "PC.Pawn"));
    CHECK(r.steps[2].status == StepStatus::Degraded);
}

void test_discovery_camera_fallbacks() {
    {
        FakeIntrospect f = make_happy();
        f.camera_property = false;   // property misses, GetComponentByClass works
        Discovery d(f);
        const DiscoveryResult r = d.run();
        CHECK(r.report.found_camera);
        CHECK_EQ(r.report.camera_component, std::string("CameraComponent"));
        CHECK(r.steps[5].status == StepStatus::Degraded);
    }
    {
        FakeIntrospect f = make_happy();
        f.camera_property = false;
        f.camera_by_class = false;   // only the component-name scan can find it
        Discovery d(f);
        const DiscoveryResult r = d.run();
        CHECK(r.report.found_camera);
        CHECK(contains(r.steps[5].detail, "component scan"));
    }
    {
        FakeIntrospect f = make_happy();
        f.camera_property = false;
        f.camera_by_class = false;
        f.comps.erase(std::remove_if(f.comps.begin(), f.comps.end(),
                                     [](const ComponentInfo& c) { return c.name == "CameraComponent"; }),
                      f.comps.end());
        Discovery d(f);
        const DiscoveryResult r = d.run();
        CHECK(!r.report.found_camera);
        CHECK(r.steps[5].status == StepStatus::Missing);
        CHECK(contains(d.format_text(r), "camera component not found"));
    }
}

void test_discovery_caps() {
    {
        FakeIntrospect f = make_happy();
        f.objects = 500000;
        DiscoveryConfig cfg;
        cfg.max_objects = 1000;
        Discovery d(f, cfg);
        const DiscoveryResult r = d.run();
        CHECK(r.objects_seen == 500000);
        CHECK(contains(d.format_text(r), "above the 1000 cap"));
    }
    {
        // Over the object cap, array-scanning fallbacks are skipped.
        FakeIntrospect f = make_happy();
        f.objects = 500000;
        f.pc = {};
        f.world = {};
        DiscoveryConfig cfg;
        cfg.max_objects = 1000;
        Discovery d(f, cfg);
        const DiscoveryResult r = d.run();
        CHECK_EQ(f.first_instance_calls, 0);
        CHECK(!r.report.found_player_controller);
    }
    {
        FakeIntrospect f = make_happy();
        DiscoveryConfig cfg;
        cfg.max_components = 3;
        Discovery d(f, cfg);
        const DiscoveryResult r = d.run();
        CHECK_EQ(r.components.size(), std::size_t{3});
        CHECK_EQ(r.report.components_scanned, 6);
        CHECK(contains(d.format_text(r), "component dump truncated"));
    }
    {
        FakeIntrospect f = make_happy();
        DiscoveryConfig cfg;
        cfg.max_functions = 5;
        Discovery d(f, cfg);
        const DiscoveryResult r = d.run();
        CHECK_EQ(r.functions_scanned, 5);
        CHECK(contains(d.format_text(r), "function cap"));
    }
    {
        FakeIntrospect f = make_happy();
        f.comps.clear();
        for (int i = 0; i < 10; ++i) {
            f.comps.push_back(comp(2000 + i, ("Mesh1P_" + std::to_string(i)).c_str(), "SkeletalMeshComponent"));
        }
        Discovery d(f);
        const DiscoveryResult r = d.run();
        CHECK_EQ(r.report.fp_mesh_count, 6);
        CHECK(r.fp_mesh.ranked.size() >= 6);
    }
}

void test_discovery_failures_are_logged() {
    {
        FakeIntrospect f = make_happy();
        f.throw_all = true;
        Discovery d(f);
        const DiscoveryResult r = d.run();   // must not throw
        CHECK(r.failed);
        CHECK(!r.warnings.empty());
        CHECK(contains(d.format_text(r), "threw"));
        CHECK(json_balanced(d.format_json(r)));
    }
    {
        FakeIntrospect f = make_happy();
        f.throw_components = true;
        Discovery d(f);
        const DiscoveryResult r = d.run();
        CHECK(r.report.found_pawn);
        CHECK_EQ(r.components.size(), std::size_t{0});
        CHECK(contains(d.format_text(r), "threw"));
        CHECK(r.steps[4].status != StepStatus::Ok);
    }
    {
        FakeIntrospect f = make_happy();
        f.throw_functions = true;
        Discovery d(f);
        const DiscoveryResult r = d.run();
        CHECK_EQ(r.functions_scanned, 0);
        CHECK_EQ(r.verb_map.count, 0);
        CHECK(contains(d.format_text(r), "no verb candidates"));
    }
    {
        FakeIntrospect f = make_happy();
        f.funcs.clear();
        Discovery d(f);
        const DiscoveryResult r = d.run();
        CHECK(r.verb_hits.empty());
        CHECK(r.steps[7].status == StepStatus::Missing);
    }
}

void test_json_escaping() {
    FakeIntrospect f = make_happy();
    f.comps.push_back(comp(3000, "Weird \"Name\"\\Path", "SkeletalMeshComponent"));
    Discovery d(f);
    const DiscoveryResult r = d.run();
    const std::string json = d.format_json(r);
    CHECK(contains(json, R"(Weird \"Name\"\\Path)"));
    CHECK(json_balanced(json));
    CHECK(!contains(json, "Weird \"Name\""));
}

void test_report_does_not_throw_on_empty() {
    DiscoveryResult empty;
    FakeIntrospect  f;
    Discovery       d(f);
    const std::string text = d.format_text(empty);
    const std::string json = d.format_json(empty);
    CHECK(!text.empty());
    CHECK(json_balanced(json));
    CHECK(contains(text, "(none)"));
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "--dump") {
        FakeIntrospect f = make_happy();
        Discovery      d(f);
        const DiscoveryResult r = d.run();
        std::cout << d.format_text(r) << "\n" << d.format_json(r);
        return 0;
    }

    test_tokenizer();
    test_token_matching();
    test_prefixes();
    test_component_ranking();
    test_component_determinism();
    test_verb_scoring();
    test_verb_ranking();
    test_dump_parsing();
    test_discovery_happy();
    test_discovery_order_independence();
    test_discovery_degraded();
    test_discovery_engine_fallback();
    test_discovery_pawn_fallback();
    test_discovery_camera_fallbacks();
    test_discovery_caps();
    test_discovery_failures_are_logged();
    test_json_escaping();
    test_report_does_not_throw_on_empty();

    std::cout << "test_discovery: " << (g_checks - g_failures) << "/" << g_checks << " checks passed\n";
    return g_failures == 0 ? 0 : 1;
}
