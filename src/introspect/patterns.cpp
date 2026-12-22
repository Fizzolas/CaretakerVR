#include "introspect/patterns.hpp"

#include <algorithm>

namespace cvr::introspect {
namespace {

inline bool is_alpha(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
inline bool is_digit(unsigned char c) { return c >= '0' && c <= '9'; }
inline bool is_upper(unsigned char c) { return c >= 'A' && c <= 'Z'; }
inline bool is_lower(unsigned char c) { return c >= 'a' && c <= 'z'; }
inline char to_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}
inline bool is_sep(char c) {
    const unsigned char u = static_cast<unsigned char>(c);
    return !is_alpha(u) && !is_digit(u);
}

std::string_view trim(std::string_view s) {
    std::size_t b = 0;
    std::size_t e = s.size();
    while (b < e && is_sep(s[b])) ++b;
    while (e > b && is_sep(s[e - 1])) --e;
    return s.substr(b, e - b);
}

int rule_weight(const std::vector<TokenRule>& rules, const Tokenized& name) {
    int total = 0;
    for (const auto& r : rules) {
        if (has_token(name, r.token)) total += r.weight;
    }
    return total;
}

bool better_component(const ScoredName& a, const ScoredName& b) {
    if (a.score != b.score) return a.score > b.score;
    if (a.key != b.key) return a.key < b.key;
    if (a.name != b.name) return a.name < b.name;
    return a.index < b.index;
}

bool better_verb(const VerbScore& a, const VerbScore& b) {
    if (a.rejected != b.rejected) return !a.rejected;
    if (a.score != b.score) return a.score > b.score;
    if (a.name != b.name) return a.name < b.name;
    return a.prefix < b.prefix;
}

double clamp01(double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }

} // namespace

// ---------------------------------------------------------------- tokenising

std::vector<std::string> split_words(std::string_view text) {
    std::vector<std::string> out;
    std::string              cur;
    cur.reserve(24);

    const std::size_t n = text.size() < kMaxNameChars ? text.size() : kMaxNameChars;

    auto flush = [&] {
        if (!cur.empty() && out.size() < kMaxNameTokens) out.push_back(cur);
        cur.clear();
    };

    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (!is_alpha(c) && !is_digit(c)) {
            flush();
            continue;
        }
        if (out.size() >= kMaxNameTokens) break;

        if (!cur.empty()) {
            // cur is non-empty, so text[i-1] is alphanumeric.
            const unsigned char p = static_cast<unsigned char>(text[i - 1]);
            bool brk = false;
            if (is_digit(p) && is_alpha(c)) {
                brk = true;   // 1P -> 1 | P
            } else if (is_alpha(p) && is_digit(c)) {
                brk = true;   // Mesh1 -> Mesh | 1
            } else if (is_alpha(p) && is_alpha(c)) {
                const bool p_up = is_upper(p);
                const bool c_up = is_upper(c);
                if (!p_up && c_up) {
                    brk = true;   // camelCase
                } else if (p_up && c_up && i + 1 < n) {
                    const unsigned char nx = static_cast<unsigned char>(text[i + 1]);
                    if (is_lower(nx)) brk = true;   // BPLib -> BP | Lib
                }
            }
            if (brk) flush();
            if (out.size() >= kMaxNameTokens) break;
        }
        cur.push_back(to_lower(static_cast<char>(c)));
    }
    flush();
    return out;
}

Tokenized tokenize(std::string_view text) {
    Tokenized t;
    t.words = split_words(text);
    return t;
}

bool has_token(const Tokenized& haystack, std::string_view token) {
    const std::vector<std::string> needle = split_words(token);
    if (needle.empty() || needle.size() > haystack.words.size()) return false;
    const std::size_t last = haystack.words.size() - needle.size();
    for (std::size_t i = 0; i <= last; ++i) {
        std::size_t j = 0;
        for (; j < needle.size(); ++j) {
            if (haystack.words[i + j] != needle[j]) break;
        }
        if (j == needle.size()) return true;
    }
    return false;
}

bool has_token(std::string_view haystack, std::string_view token) {
    return has_token(tokenize(haystack), token);
}

std::string normalize(std::string_view text) {
    std::string out;
    out.reserve(text.size() < 64 ? text.size() : 64);
    const std::size_t n = text.size() < kMaxNameChars ? text.size() : kMaxNameChars;
    bool last_sep = true;   // drop leading separators
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (is_alpha(c) || is_digit(c)) {
            out.push_back(to_lower(static_cast<char>(c)));
            last_sep = false;
        } else if (!last_sep) {
            out.push_back('_');
            last_sep = true;
        }
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out;
}

// ------------------------------------------------------------------- rules

const std::vector<TokenRule>& component_rules() {
    static const std::vector<TokenRule> rules = {
        {"Mesh1P", 100},        // the arms mesh, overwhelmingly the one that matters
        {"FP_", 90},            // FP_Arms / FP_Mesh (matches the "fp" word)
        {"FirstPerson", 80},
        {"Mesh2P", 70},
        {"Arms", 60},
        {"Hands", 58},
        {"ViewModel", 55},
        {"CharacterMesh", 40},
        {"SkeletalMesh", 30},
        {"Mesh", 5},            // tie-shaper: anything mesh-like beats nothing
    };
    return rules;
}

const std::vector<TokenRule>& negative_tokens() {
    static const std::vector<TokenRule> rules = {
        {"Server", -150},       // RPC stub, not callable locally
        {"Replicate", -150},
        {"BPLib", -120},        // shared blueprint function library
        {"Preview", -110},
        {"Test", -110},
        {"Debug", -100},
        {"Editor", -100},
        {"Default", -20},       // class default objects
        {"Template", -20},
    };
    return rules;
}

const std::vector<VerbRule>& verb_rules() {
    static const std::vector<VerbRule> rules = {
        {"Interact", 100, Verb::Interact},
        {"Grab", 95, Verb::Grab},
        {"Pickup", 90, Verb::Interact},
        {"Release", 80, Verb::Release},
        {"Hose", 70, Verb::Count},        // no Verb yet — surfaced, not guessed
        {"Drop", 70, Verb::Release},
        {"Throw", 65, Verb::Throw},
        {"Connect", 60, Verb::Count},
        {"Socket", 60, Verb::Count},
        {"Attach", 55, Verb::Count},
        {"Use", 40, Verb::Interact},
    };
    return rules;
}

const std::vector<TokenRule>& query_tokens() {
    static const std::vector<TokenRule> rules = {
        {"Get", -150},     // accessor
        {"Set", -150},     // setter
        {"Find", -150},    // lookup
        {"Can", -110},     // predicate
        {"Is", -110},
        {"Has", -110},
        {"Should", -110},
    };
    return rules;
}

// --------------------------------------------------------------- prefixes

NamePrefix classify_prefix(std::string_view name) {
    const std::vector<std::string> w = split_words(name);
    if (w.empty()) return NamePrefix::None;
    const std::string& first = w.front();
    if (first == "server") return NamePrefix::Server;
    if (first == "client") return NamePrefix::Client;
    if (first == "bp") return NamePrefix::Bp;
    if (first == "ui") return NamePrefix::Ui;
    return NamePrefix::None;
}

const char* prefix_name(NamePrefix p) {
    switch (p) {
        case NamePrefix::Server: return "Server";
        case NamePrefix::Client: return "Client";
        case NamePrefix::Bp: return "BP";
        case NamePrefix::Ui: return "UI";
        default: return "none";
    }
}

int prefix_weight(NamePrefix p) {
    switch (p) {
        case NamePrefix::Server: return -150;   // stacks with the Server token
        case NamePrefix::Client: return -15;    // callable, but ownership-dependent
        case NamePrefix::Bp: return 5;          // blueprint event, usually callable
        case NamePrefix::Ui: return -120;       // menu logic, not world interaction
        default: return 0;
    }
}

// ------------------------------------------------------------------ ranking

RankResult rank_components(const std::vector<std::string>& names) {
    RankResult result;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const std::string& nm = names[i];
        if (nm.empty() || nm.size() > kMaxNameChars) continue;
        const Tokenized tk = tokenize(nm);
        if (tk.words.empty()) continue;

        ScoredName s;
        s.name = nm;
        s.key = normalize(nm);
        s.index = static_cast<int>(i);

        for (const auto& rule : component_rules()) {
            if (!has_token(tk, rule.token)) continue;
            s.score += rule.weight;
            if (rule.weight > 0) {
                s.matched.push_back(rule.token);
            } else {
                s.negative_hits.push_back(rule.token);
            }
        }
        for (const auto& rule : negative_tokens()) {
            if (!has_token(tk, rule.token)) continue;
            s.score += rule.weight;
            s.negative_hits.push_back(rule.token);
        }
        // UI_ meshes are menu art, not held props.
        const NamePrefix p = classify_prefix(nm);
        if (p == NamePrefix::Ui || p == NamePrefix::Server) s.score += prefix_weight(p);

        if (s.score > 0) {
            result.ranked.push_back(s);
        } else if (!s.matched.empty() || !s.negative_hits.empty() || p != NamePrefix::None) {
            result.excluded.push_back(s);
        }
    }

    std::sort(result.ranked.begin(), result.ranked.end(), better_component);
    std::sort(result.excluded.begin(), result.excluded.end(), better_component);

    if (result.ranked.empty()) {
        result.confidence = 0.0;
        return result;
    }

    const int    top    = result.ranked.front().score;
    const int    second = result.ranked.size() > 1 ? std::max(0, result.ranked[1].score) : 0;
    const double base   = clamp01(static_cast<double>(top) / 140.0);
    const double margin = top > 0 ? clamp01(static_cast<double>(top - second) / static_cast<double>(top)) : 0.0;
    result.confidence   = base * (0.65 + 0.35 * margin);
    return result;
}

VerbScore score_verb(std::string_view name) {
    VerbScore v;
    v.name = std::string(name);
    if (name.empty() || name.size() > kMaxNameChars) {
        v.rejected = true;
        return v;
    }
    const Tokenized tk = tokenize(name);
    if (tk.words.empty()) {
        v.rejected = true;
        return v;
    }

    const NamePrefix prefix = classify_prefix(name);
    v.prefix = prefix_name(prefix);
    v.score  = prefix_weight(prefix);

    int  best_weight = -1;
    Verb best_verb   = Verb::Count;
    for (const auto& rule : verb_rules()) {
        if (!has_token(tk, rule.token)) continue;
        v.score += rule.weight;
        v.matched.push_back(rule.token);
        if (rule.verb != Verb::Count && rule.weight > best_weight) {
            best_weight = rule.weight;
            best_verb   = rule.verb;
        }
    }
    for (const auto& rule : negative_tokens()) {
        if (!has_token(tk, rule.token)) continue;
        v.score += rule.weight;
        v.negative_hits.push_back(rule.token);
    }
    for (const auto& rule : query_tokens()) {
        if (!has_token(tk, rule.token)) continue;
        v.score += rule.weight;
        v.negative_hits.push_back(rule.token);
    }

    v.verb     = best_verb;
    v.mapped   = best_verb != Verb::Count;
    v.rejected = v.score <= 0;
    return v;
}

std::vector<VerbScore> rank_verbs(const std::vector<std::string>& names) {
    std::vector<VerbScore> out;
    out.reserve(names.size());
    for (const auto& nm : names) {
        VerbScore v = score_verb(nm);
        if (v.matched.empty()) continue;   // not a verb candidate at all
        out.push_back(std::move(v));
    }
    std::sort(out.begin(), out.end(), better_verb);
    return out;
}

const char* verb_name(Verb v) {
    switch (v) {
        case Verb::Interact: return "Interact";
        case Verb::Grab: return "Grab";
        case Verb::Release: return "Release";
        case Verb::Throw: return "Throw";
        case Verb::Crouch: return "Crouch";
        case Verb::Sprint: return "Sprint";
        default: return "unknown";
    }
}

int verb_index(Verb v) {
    const int i = static_cast<int>(v);
    return (i >= 0 && i < static_cast<int>(Verb::Count)) ? i : -1;
}

bool parse_verb(std::string_view text, Verb& out) {
    const std::string s = normalize(text);
    if (s.empty()) return false;
    for (int i = 0; i < static_cast<int>(Verb::Count); ++i) {
        const Verb v = static_cast<Verb>(i);
        if (s == normalize(verb_name(v))) {
            out = v;
            return true;
        }
    }
    return false;
}

// ------------------------------------------------------------- dump lines

NameRef parse_object_line(std::string_view line) {
    NameRef ref;
    const std::string_view t = trim(line);
    if (t.empty()) return ref;

    std::size_t sp = 0;
    while (sp < t.size()) {
        const unsigned char c = static_cast<unsigned char>(t[sp]);
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') break;
        ++sp;
    }
    ref.class_name = std::string(t.substr(0, sp));
    if (sp < t.size()) {
        std::string_view rest = t.substr(sp);
        while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t' ||
                                 rest.front() == '\r' || rest.front() == '\n')) {
            rest.remove_prefix(1);
        }
        ref.object_path = std::string(rest);
    }
    return ref;
}

std::string short_name(std::string_view full_name) {
    if (full_name.empty()) return {};
    const std::size_t dot = full_name.rfind('.');
    if (dot != std::string_view::npos && dot + 1 < full_name.size()) {
        return std::string(full_name.substr(dot + 1));
    }
    const std::size_t sp = full_name.find(' ');
    if (sp != std::string_view::npos && sp + 1 < full_name.size()) {
        return std::string(full_name.substr(sp + 1));
    }
    return std::string(full_name);
}

} // namespace cvr::introspect
