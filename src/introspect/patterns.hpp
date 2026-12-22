// CaretakerVR — pure name matching and ranking for runtime discovery.
//
// No engine headers, no Windows headers, no mutable globals. Given only strings
// (UClass names, UFunction names, component names) this decides what matters:
// which mesh looks like the first-person arms, which UFunction looks like a
// verb, and which names are noise (Server_/Replicate/Preview/Test/...).
//
// Rules are case-insensitive and token-based. A token matches only at a word
// boundary, where boundaries are separators (_, -, ., space, /) and camel-case
// transitions. So "Interact" matches "Server_Interact" and "BP_InteractDoor"
// but never "Interaction", and "Mesh1P" matches "Mesh_1_P" and
// "MyMesh1PComponent" but not "Mesh12P".
#pragma once

#include <cmath>   // host/Types.hpp uses std::sqrt/isfinite without including it
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "host/Types.hpp"   // Verb

namespace cvr::introspect {

// ---------------------------------------------------------------- tokenising

// Lowercase words of a name. Splits on non-alphanumerics, camel case, ACRONYMWord
// and letter/digit transitions. Non-ASCII bytes are separators. Input is capped
// (see kMaxNameChars) so a corrupt name cannot allocate unbounded memory.
std::vector<std::string> split_words(std::string_view text);

struct Tokenized {
    std::vector<std::string> words;
};

Tokenized tokenize(std::string_view text);

// Token-boundary containment. Empty needle never matches.
bool has_token(const Tokenized& haystack, std::string_view token);
bool has_token(std::string_view haystack, std::string_view token);

// Lowercase, non-alphanumerics collapsed to '_', trimmed. Used as a stable sort
// key and for log output.
std::string normalize(std::string_view text);

// ------------------------------------------------------------------- rules

struct TokenRule {
    std::string token;
    int         weight{0};   // positive = evidence, negative = disqualifying
};

struct VerbRule {
    std::string token;
    int         weight{0};
    Verb        verb{Verb::Count};   // Verb::Count = candidate but not mappable yet
};

// First-person mesh / hand evidence, strongest first. Includes a weak generic
// "Mesh" term so any skeletal mesh is at least ranked rather than lost.
const std::vector<TokenRule>& component_rules();

// Noise. Applied to both component and verb names.
// Server/Replicate: RPC stubs that are not callable as local actions.
const std::vector<TokenRule>& negative_tokens();

// Verb-shaped tokens. Connect/Attach/Hose/Socket are real candidates but have no
// Verb in Types.hpp yet, so they rank unmapped instead of being guessed at.
const std::vector<VerbRule>& verb_rules();

// Accessor/predicate guard for verbs: CanGrab, SetGrabTarget and GetGrabSocket
// are not actions. Kept separate from negative_tokens because "Test" etc. are
// disqualifying while these are merely deprioritising.
const std::vector<TokenRule>& query_tokens();

// --------------------------------------------------------------- prefixes

enum class NamePrefix { None, Server, Client, Bp, Ui };

NamePrefix  classify_prefix(std::string_view name);
const char* prefix_name(NamePrefix p);
int         prefix_weight(NamePrefix p);

// ------------------------------------------------------------------ ranking

struct ScoredName {
    std::string              name;
    std::string              key;          // normalize(name), for total ordering
    int                      score{0};
    std::vector<std::string> matched;      // positive rule tokens, rule order
    std::vector<std::string> negative_hits;
    int                      index{0};     // input position, last-resort tiebreak
};

struct RankResult {
    std::vector<ScoredName> ranked;     // score > 0, best first
    std::vector<ScoredName> excluded;   // matched something but scored <= 0
    double                  confidence{0.0};   // 0..1, see patterns.cpp
};

// Deterministic for identical input, and independent of input order: ordering is
// (score desc, normalized name asc, raw name asc, input index asc). Never throws.
RankResult rank_components(const std::vector<std::string>& names);

struct VerbScore {
    std::string              name;
    std::string              prefix{"none"};
    Verb                     verb{Verb::Count};
    bool                     mapped{false};    // named Verb exists in Types.hpp
    bool                     rejected{false};  // score <= 0: do not call it
    int                      score{0};
    std::vector<std::string> matched;
    std::vector<std::string> negative_hits;
};

VerbScore score_verb(std::string_view name);

// All names that matched at least one positive verb token, best first:
// usable (not rejected) before rejected, then score desc, name asc.
std::vector<VerbScore> rank_verbs(const std::vector<std::string>& names);

const char* verb_name(Verb v);
int         verb_index(Verb v);                         // -1 for Count/invalid
bool        parse_verb(std::string_view text, Verb& out); // enum names only

// ------------------------------------------------------------- dump lines

// "SkeletalMeshComponent BP_Caretaker_C.CharacterMesh0" ->
//   {class_name="SkeletalMeshComponent", object_path="BP_Caretaker_C.CharacterMesh0"}
// Tolerates empty input, missing class, stray whitespace and no separator.
struct NameRef {
    std::string class_name;
    std::string object_path;
};

NameRef parse_object_line(std::string_view line);

// Last dot-separated segment of a UE full name; falls back to the text after the
// first space, then to the whole string. "" for "".
std::string short_name(std::string_view full_name);

// Hard input caps (garbage hardening, not a game limit).
constexpr std::size_t kMaxNameChars  = 1024;
constexpr std::size_t kMaxNameTokens = 96;

} // namespace cvr::introspect
