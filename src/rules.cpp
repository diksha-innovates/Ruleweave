#include "ruleweave/rules.hpp"

#include <set>
#include <stdexcept>

namespace ruleweave {
namespace {

std::string trim(std::string_view s) {
    const char* ws = " \t\r";
    const std::size_t b = s.find_first_not_of(ws);
    if (b == std::string_view::npos) return "";
    return std::string(s.substr(b, s.find_last_not_of(ws) - b + 1));
}

}  // namespace

const char* to_string(Severity s) {
    switch (s) {
        case Severity::High: return "HIGH";
        case Severity::Medium: return "MEDIUM";
        case Severity::Low: break;
    }
    return "LOW";
}

std::vector<Rule> parse_rules(std::string_view text, const std::string& name) {
    std::vector<Rule> rules;
    std::set<std::string> ids;
    std::set<std::string> seen;  // fields set on the current rule
    std::size_t line_no = 0;
    std::size_t rule_line = 0;

    const auto fail = [&](std::size_t line, const std::string& why) {
        throw std::runtime_error(name + ":" + std::to_string(line) + ": " + why);
    };
    const auto finish_rule = [&] {
        if (rules.empty()) return;
        for (const char* field : {"severity", "message", "pattern"}) {
            if (!seen.count(field)) {
                fail(rule_line, "rule '" + rules.back().id + "' has no " + field);
            }
        }
    };

    while (!text.empty()) {
        const std::size_t nl = text.find('\n');
        const std::string line = trim(text.substr(0, nl));
        text.remove_prefix(nl == std::string_view::npos ? text.size() : nl + 1);
        ++line_no;
        if (line.empty() || line[0] == '#') continue;

        const std::size_t sp = line.find_first_of(" \t");
        const std::string key = line.substr(0, sp);
        const std::string value = sp == std::string::npos ? "" : trim(line.substr(sp));
        if (key != "rule" && key != "severity" && key != "message" && key != "pattern") {
            fail(line_no, "unknown field '" + key + "'");
        }
        if (value.empty()) fail(line_no, "'" + key + "' needs a value");

        if (key == "rule") {
            finish_rule();
            if (value.find_first_of(" \t") != std::string::npos) {
                fail(line_no, "rule id must not contain spaces");
            }
            if (!ids.insert(value).second) fail(line_no, "duplicate rule id '" + value + "'");
            rules.emplace_back();
            rules.back().id = value;
            rule_line = line_no;
            seen.clear();
            continue;
        }
        if (rules.empty()) fail(line_no, "'" + key + "' before the first 'rule'");
        if (!seen.insert(key).second) fail(line_no, "'" + key + "' given twice");

        Rule& rule = rules.back();
        if (key == "message") {
            rule.message = value;
        } else if (key == "severity") {
            if (value == "high") rule.severity = Severity::High;
            else if (value == "medium") rule.severity = Severity::Medium;
            else if (value == "low") rule.severity = Severity::Low;
            else fail(line_no, "severity must be low, medium or high");
        } else {
            // Reject what the lexer would drop: it could never match anything.
            if (value.find("//") != std::string::npos || value.find("/*") != std::string::npos) {
                fail(line_no, "pattern must not contain a comment");
            }
            rule.pattern = lex(value);
            for (const Token& t : rule.pattern) {
                if (t.kind == TokenKind::Literal) {
                    fail(line_no, "pattern must not contain a string or character literal");
                }
            }
        }
    }
    finish_rule();
    if (rules.empty()) throw std::runtime_error(name + ": no rules found");
    return rules;
}

std::vector<Rule> builtin_rules() { return parse_rules(builtin_rules_text(), "builtin.rules"); }

}  // namespace ruleweave
