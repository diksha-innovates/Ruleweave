#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "ruleweave/lexer.hpp"

namespace ruleweave {

enum class Severity { Low, Medium, High };

enum class Match {
    Exact,       // this token and no other
    Arg,         // $arg: one whole call argument
    NonLiteral,  // $nonliteral: an argument with no string or character literal in it
    Pointer,     // $pointer: a name last declared as a pointer, the same one throughout
};

struct PatternItem {
    Match match;
    Token token;  // only meaningful for Match::Exact
};

using Pattern = std::vector<PatternItem>;

struct Rule {
    std::string id;
    Severity severity = Severity::Low;
    std::string message;
    std::vector<Pattern> patterns;  // alternatives; any one of them is a match
};

const char* to_string(Severity s);

// Parses the rule file format described in the README. Throws
// std::runtime_error with "name:line: reason" on the first problem.
std::vector<Rule> parse_rules(std::string_view text, const std::string& name);

const char* builtin_rules_text();
std::vector<Rule> builtin_rules();

}  // namespace ruleweave
