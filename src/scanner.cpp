#include "ruleweave/scanner.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;

namespace ruleweave {
namespace {

bool is_source(const fs::path& p) {
    static const std::set<std::string> kExtensions = {".c", ".cc", ".cpp", ".cxx",
                                                      ".h", ".hh", ".hpp", ".hxx"};
    return kExtensions.count(p.extension().string()) > 0;
}

bool is_skipped_dir(const fs::path& p) {
    const std::string name = p.filename().string();
    return name == ".git" || name == "build" || name == "node_modules";
}

void scan_file(const std::string& path, const std::vector<Rule>& rules, ScanResult& result) {
    std::string text;
    if (!read_file(path, text)) {
        result.errors.push_back("cannot read " + path);
        return;
    }
    ++result.files_scanned;
    for (Finding& f : scan_text(path, text, rules)) result.findings.push_back(std::move(f));
}

using Tokens = std::vector<Token>;

bool is_punct(const Token& t, std::string_view text) {
    return t.kind == TokenKind::Punct && t.text == text;
}

bool is_any_punct(const Token& t, const std::set<std::string>& texts) {
    return t.kind == TokenKind::Punct && texts.count(t.text) > 0;
}

// Returns the index just past the call argument starting at i, or i if there is
// none. An argument ends at a comma or closing bracket outside nested brackets.
std::size_t skip_argument(const Tokens& t, std::size_t i) {
    static const std::set<std::string> kOpen = {"(", "[", "{"};
    static const std::set<std::string> kClose = {")", "]", "}"};
    const std::size_t start = i;
    std::size_t depth = 0;
    for (; i < t.size(); ++i) {
        if (is_any_punct(t[i], kOpen)) {
            ++depth;
        } else if (is_any_punct(t[i], kClose)) {
            if (depth == 0) return i;
            --depth;
        } else if (depth == 0 && is_punct(t[i], ",")) {
            return i;
        } else if (depth == 0 && is_punct(t[i], ";")) {
            break;
        }
    }
    return start;  // the call is never closed
}

// Could the token at i end a type name, as in "char" or "std::vector<int>"?
bool ends_type(const Tokens& t, std::size_t i) {
    static const std::set<std::string> kNotTypes = {
        "return", "else", "case", "goto", "throw", "delete", "new", "sizeof", "do", "typedef",
        "co_return", "co_await", "co_yield", "and", "or", "not"};
    if (t[i].kind == TokenKind::Identifier) return kNotTypes.count(t[i].text) == 0;
    return is_punct(t[i], ">");
}

// Guesses from the nearest declaration-like tokens before `end` whether name is
// a pointer: "char *p" says yes, "char p[8]" says no. Scopes are not tracked.
bool is_pointer_name(const Tokens& t, std::size_t end, const std::string& name) {
    static const std::set<std::string> kAfterName = {",", ";", ")", "=", "[", "{"};
    // Before "a * b" these mean an expression, not a declaration.
    static const std::set<std::string> kOperators = {"=", "+", "-", "*", "/", "%", ".", "->",
                                                     "+=", "-=", "*=", "/=", "?", "[", "=="};
    for (std::size_t i = end; i-- > 1;) {
        if (t[i].kind != TokenKind::Identifier || t[i].text != name) continue;
        if (i + 1 >= t.size() || !is_any_punct(t[i + 1], kAfterName)) continue;
        std::size_t before = i - 1;
        // "char *const p": step over the qualifier to reach the star.
        if (before > 0 && is_punct(t[before - 1], "*") &&
            (t[before].text == "const" || t[before].text == "restrict")) {
            --before;
        }
        bool star = false;
        while (before > 0 && is_punct(t[before], "*")) {
            star = true;
            --before;
        }
        if (!ends_type(t, before)) continue;
        if (!star) return false;
        if (before > 0 && (is_any_punct(t[before - 1], kOperators) ||
                           (t[before - 1].kind == TokenKind::Identifier &&
                            !ends_type(t, before - 1) && t[before - 1].text != "typedef"))) {
            continue;
        }
        return !is_punct(t[i + 1], "[");  // "char *p[4]" is an array
    }
    return false;
}

bool matches_at(const Tokens& t, std::size_t start, const Pattern& pattern) {
    std::size_t i = start;
    std::string pointer;  // the name $pointer stands for, once seen
    for (const PatternItem& item : pattern) {
        if (i >= t.size()) return false;
        if (item.match == Match::Exact) {
            if (t[i].kind != item.token.kind || t[i].text != item.token.text) return false;
            ++i;
        } else if (item.match == Match::Pointer) {
            if (t[i].kind != TokenKind::Identifier) return false;
            if (pointer.empty()) pointer = t[i].text;
            if (t[i].text != pointer) return false;
            ++i;
        } else {
            const std::size_t end = skip_argument(t, i);
            if (end == i) return false;
            if (item.match == Match::NonLiteral) {
                for (std::size_t k = i; k < end; ++k) {
                    if (t[k].kind == TokenKind::Literal) return false;
                }
            }
            i = end;
        }
    }
    // Last, because it is the only check that looks back through the file.
    return pointer.empty() || is_pointer_name(t, start, pointer);
}

// One "ruleweave-ignore" comment: the line it covers and the rule ids it names.
// No ids means every rule.
struct Suppression {
    std::size_t line;
    std::vector<std::string> ids;
};

// "ruleweave-ignore" or "ruleweave-ignore: id, id". A comment after code covers
// its own line; a comment on a line of its own covers the next line.
std::vector<Suppression> find_suppressions(const Tokens& tokens,
                                           const std::vector<Comment>& comments) {
    static const std::string kMarker = "ruleweave-ignore";
    std::vector<Suppression> out;
    std::size_t t = 0;
    for (const Comment& c : comments) {
        std::size_t at = c.text.find_first_not_of(" \t");
        if (at == std::string::npos || c.text.compare(at, kMarker.size(), kMarker) != 0) continue;
        at += kMarker.size();
        if (at < c.text.size() && (std::isalnum(static_cast<unsigned char>(c.text[at])) ||
                                   c.text[at] == '-' || c.text[at] == '_')) {
            continue;  // "ruleweave-ignored" or similar is not the marker
        }
        Suppression s{0, {}};
        if (at < c.text.size() && c.text[at] == ':') {
            std::string id;
            for (std::size_t i = at + 1; i <= c.text.size(); ++i) {
                const char ch = i < c.text.size() ? c.text[i] : ',';
                if (ch == ',' || ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
                    if (!id.empty()) s.ids.push_back(std::move(id));
                    id.clear();
                } else {
                    id += ch;
                }
            }
            if (s.ids.empty()) continue;  // "ruleweave-ignore:" with nothing after it
        }
        while (t < tokens.size() && (tokens[t].line < c.line ||
                                     (tokens[t].line == c.line && tokens[t].column < c.column))) {
            ++t;
        }
        const bool after_code = t > 0 && tokens[t - 1].line == c.line;
        s.line = after_code ? c.line : c.end_line + 1;
        out.push_back(std::move(s));
    }
    return out;
}

bool is_suppressed(const std::vector<Suppression>& sups, std::size_t line, const std::string& id) {
    return std::any_of(sups.begin(), sups.end(), [&](const Suppression& s) {
        return s.line == line &&
               (s.ids.empty() || std::find(s.ids.begin(), s.ids.end(), id) != s.ids.end());
    });
}

}  // namespace

bool read_file(const std::string& path, std::string& out) {
    std::error_code ec;
    if (fs::is_directory(path, ec)) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return !in.bad();
}

std::vector<Finding> scan_text(const std::string& file, std::string_view text,
                               const std::vector<Rule>& rules) {
    std::vector<Finding> findings;
    std::vector<Comment> comments;
    const std::vector<Token> tokens = lex(text, &comments);
    const std::vector<Suppression> sups = find_suppressions(tokens, comments);
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        for (const Rule& rule : rules) {
            const bool match =
                std::any_of(rule.patterns.begin(), rule.patterns.end(),
                            [&](const Pattern& p) { return matches_at(tokens, i, p); });
            if (match && !is_suppressed(sups, tokens[i].line, rule.id)) {
                findings.push_back({file, tokens[i].line, tokens[i].column, rule.id, rule.severity,
                                    rule.message});
            }
        }
    }
    return findings;
}

void scan_path(const std::string& path, const std::vector<Rule>& rules, ScanResult& result) {
    std::error_code ec;
    if (!fs::is_directory(path, ec)) {
        scan_file(path, rules, result);  // a file named explicitly is always scanned
        return;
    }
    std::vector<std::string> files;
    fs::recursive_directory_iterator it(path, ec);
    while (!ec && it != fs::recursive_directory_iterator()) {
        std::error_code type_ec;
        if (it->is_directory(type_ec)) {
            if (is_skipped_dir(it->path())) it.disable_recursion_pending();
        } else if (it->is_regular_file(type_ec) && is_source(it->path())) {
            files.push_back(it->path().string());
        }
        it.increment(ec);
    }
    if (ec) result.errors.push_back("cannot walk " + path + ": " + ec.message());
    std::sort(files.begin(), files.end());  // directory order differs between systems
    for (const std::string& f : files) scan_file(f, rules, result);
}

}  // namespace ruleweave
