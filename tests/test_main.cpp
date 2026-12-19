// Minimal dependency-free test runner.

#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "ruleweave/lexer.hpp"
#include "ruleweave/rules.hpp"
#include "ruleweave/scanner.hpp"

namespace fs = std::filesystem;
using ruleweave::TokenKind;

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        ++g_checks;                                                                    \
        if (!(cond)) {                                                                 \
            ++g_failures;                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
        }                                                                              \
    } while (0)

// Token texts joined by spaces; literals show as <lit>.
static std::string texts(const std::string& src) {
    std::string out;
    for (const auto& t : ruleweave::lex(src)) {
        if (!out.empty()) out += ' ';
        out += t.kind == TokenKind::Literal ? "<lit>" : t.text;
    }
    return out;
}

// Findings as "line:col:rule" joined by spaces.
static std::string scan(const std::string& src) {
    std::string out;
    for (const auto& f : ruleweave::scan_text("t.c", src, ruleweave::builtin_rules())) {
        if (!out.empty()) out += ' ';
        out += std::to_string(f.line) + ":" + std::to_string(f.column) + ":" + f.rule_id;
    }
    return out;
}

static std::string parse_error(const std::string& text) {
    try {
        ruleweave::parse_rules(text, "r");
    } catch (const std::runtime_error& e) {
        return e.what();
    }
    return "";
}

// ---- lexer ----------------------------------------------------------------
static void test_lexer_tokens_and_positions() {
    CHECK(texts("int x=a->b;") == "int x = a -> b ;");
    CHECK(texts("a<<=b::c...") == "a <<= b :: c ...");
    CHECK(texts("") == "");
    const auto t = ruleweave::lex("a\n  bc\r\n\td");
    CHECK(t.size() == 3);
    CHECK(t[1].line == 2 && t[1].column == 3);
    CHECK(t[2].line == 3 && t[2].column == 2);
}

static void test_lexer_drops_comments() {
    CHECK(texts("a // gets(x)\nb") == "a b");
    CHECK(texts("a /* gets(x)\n * / */ b") == "a b");
    CHECK(texts("a // one \\\n gets(x)\nb") == "a b");
    CHECK(texts("a /\\\n/ gets(x)\nb") == "a b");
    CHECK(texts("a /*/ b */ c") == "a c");
    CHECK(texts("a /* never closed") == "a");
    CHECK(texts("a / b") == "a / b");
}

static void test_lexer_blanks_literals() {
    CHECK(texts("f(\"gets(x)\")") == "f ( <lit> )");
    CHECK(texts("\"a\\\"b\" c") == "<lit> c");
    CHECK(texts("\"a\\\\\" c") == "<lit> c");
    CHECK(texts("\"a \\\n b\" c") == "<lit> c");
    CHECK(texts("\"/*\" c \"*/\"") == "<lit> c <lit>");
    CHECK(texts("'\"' c '\\''") == "<lit> c <lit>");
    CHECK(texts("L\"x\" u8\"y\" U'z' c") == "<lit> <lit> <lit> c");
    CHECK(texts("NAME\"x\"") == "NAME <lit>");
}

static void test_lexer_raw_strings() {
    CHECK(texts("R\"(a \" gets(x) \\)\" c") == "<lit> c");
    CHECK(texts("u8R\"xy(a )\" )x\" )xy\" c") == "<lit> c");
    const auto t = ruleweave::lex("R\"(\n\n)\" c");
    CHECK(t.size() == 2 && t[1].line == 3 && t[1].column == 4);
    // A backslash-newline inside a raw string is content, not a splice.
    CHECK(texts("R\"(a)\\\n\" b)\" c") == "<lit> c");
    CHECK(texts("R\"(never closed") == "<lit>");
}

static void test_lexer_numbers() {
    CHECK(texts("1'000'000 + x") == "1'000'000 + x");
    CHECK(texts("1.5e-3 0x1p+2 .5f") == "1.5e-3 0x1p+2 .5f");
    CHECK(texts("1-2") == "1 - 2");
}

static void test_lexer_odd_input() {
    CHECK(texts("#error don't\nb") == "# error don <lit> b");
    CHECK(texts("ge\\\nts(") == "gets (");
    CHECK(texts("ge\\\r\nts(") == "gets (");
    CHECK(texts("\xEF\xBB\xBFgets(") == "gets (");
    CHECK(texts("\\") == "\\");
    CHECK(texts("\"\\") == "<lit>");
    CHECK(ruleweave::lex(std::string("a\0b", 3)).size() == 3);
}

// ---- built-in rules -------------------------------------------------------
static void test_builtin_rules_fire() {
    CHECK(ruleweave::builtin_rules().size() == 3);
    CHECK(scan("  gets(buf);") == "1:3:banned-gets");
    CHECK(scan("strcpy (d, s);") == "1:1:unbounded-strcpy");
    CHECK(scan("x;\nstd::sprintf\n(d, \"%s\", s);") == "2:6:unbounded-sprintf");
    CHECK(scan("gets /* why */ (b); strcpy(a, b);") == "1:1:banned-gets 1:21:unbounded-strcpy");
    CHECK(scan("#define COPY(a, b) strcpy(a, b)") == "1:20:unbounded-strcpy");
}

static void test_builtin_rules_stay_quiet() {
    CHECK(scan("// gets(buf)\n/* strcpy(a, b) */\nputs(\"sprintf(x)\");").empty());
    CHECK(scan("fgets(b, n, f); strncpy(a, b, n); snprintf(a, n, b);").empty());
    CHECK(scan("int gets = 1; p = strcpy;").empty());
    CHECK(scan("gets \"x\" (b);").empty());
    CHECK(scan("gets").empty());
}

// Documents a known limitation: there is no AST, so these are reported too.
static void test_known_false_positives() {
    CHECK(scan("reader.gets(b);") == "1:8:banned-gets");
    CHECK(scan("#if 0\ngets(b);\n#endif") == "2:1:banned-gets");
}

// ---- rule files -----------------------------------------------------------
static void test_rule_file_parses() {
    const auto rules = ruleweave::parse_rules(
        "# comment\r\nrule a\r\n  severity low\r\n  message Hello  there\r\n  pattern x->y(\r\n"
        "rule b\npattern goto\nmessage m\nseverity high", "r");
    CHECK(rules.size() == 2);
    CHECK(rules[0].id == "a" && rules[0].severity == ruleweave::Severity::Low);
    CHECK(rules[0].message == "Hello  there");
    CHECK(rules[0].pattern.size() == 4);
    CHECK(rules[1].severity == ruleweave::Severity::High);
    CHECK(ruleweave::scan_text("f", "x -> y ()", rules).size() == 1);
}

static void test_rule_file_errors() {
    const std::string ok = "severity low\nmessage m\npattern p\n";
    CHECK(parse_error("rule a\n" + ok).empty());
    CHECK(parse_error("") == "r: no rules found");
    CHECK(parse_error("severity low") == "r:1: 'severity' before the first 'rule'");
    CHECK(parse_error("\nrule a\nmessage m\npattern p") == "r:2: rule 'a' has no severity");
    CHECK(parse_error("rule a\nrule b\n" + ok) == "r:1: rule 'a' has no severity");
    CHECK(parse_error("rule a\n" + ok + "rule a\n" + ok) == "r:5: duplicate rule id 'a'");
    CHECK(parse_error("rule a\n" + ok + "pattern q") == "r:5: 'pattern' given twice");
    CHECK(parse_error("rule a\nseverity huge") == "r:2: severity must be low, medium or high");
    CHECK(parse_error("rule a\ncolour red") == "r:2: unknown field 'colour'");
    CHECK(parse_error("rule a\nmessage") == "r:2: 'message' needs a value");
    CHECK(parse_error("rule a b") == "r:1: rule id must not contain spaces");
    CHECK(!parse_error("rule a\npattern f ( \"x\"").empty());
    CHECK(!parse_error("rule a\npattern f // x").empty());
}

// ---- CLI ------------------------------------------------------------------
static void write(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

// Runs the binary inside dir; returns its exit code and captures stdout.
static int cli(const fs::path& dir, const std::string& args, std::string& out) {
    const std::string cmd = "cd '" + dir.string() + "' && '" + RULEWEAVE_EXE + "' " + args +
                            " > stdout.txt 2> stderr.txt";
    const int status = std::system(cmd.c_str());
    if (!ruleweave::read_file((dir / "stdout.txt").string(), out)) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static void test_cli() {
    const fs::path dir = fs::temp_directory_path() / ("ruleweave-test-" + std::to_string(getpid()));
    fs::remove_all(dir);
    write(dir / "src/b.c", "int main() {\n    gets(b);\n}\n");
    write(dir / "src/a.hpp", "strcpy(a, b);");
    write(dir / "src/build/gen.c", "gets(b);");
    write(dir / "src/notes.txt", "gets(b);");
    write(dir / "clean.c", "// gets(b)\n");
    write(dir / "my.rules", "rule no-goto\nseverity low\nmessage avoid goto\npattern goto\n");
    write(dir / "bad.rules", "rule x\n");
    write(dir / "jump.c", "gets(b); goto end;");

    std::string out;
    CHECK(cli(dir, "scan src", out) == 1);
    CHECK(out ==
          "src/a.hpp:1:1: [MEDIUM] unbounded-strcpy strcpy() does not check the destination size; "
          "use a bounded copy\n"
          "src/b.c:2:5: [HIGH] banned-gets gets() cannot limit how much it reads; use fgets()\n");
    CHECK(cli(dir, "scan clean.c", out) == 0 && out.empty());
    CHECK(cli(dir, "scan src/notes.txt", out) == 1);
    CHECK(cli(dir, "scan --rules my.rules jump.c", out) == 1);
    CHECK(out == "jump.c:1:10: [LOW] no-goto avoid goto\n");
    CHECK(cli(dir, "rules", out) == 0 && out.find("banned-gets  [HIGH]") == 0);
    CHECK(cli(dir, "scan --rules bad.rules jump.c", out) == 2);
    CHECK(cli(dir, "scan --rules missing.rules", out) == 2);
    CHECK(cli(dir, "scan missing.c src/b.c", out) == 2 && !out.empty());
    CHECK(cli(dir, "scan --nope", out) == 2);
    CHECK(cli(dir, "scan --rules", out) == 2);
    CHECK(cli(dir, "", out) == 2);
    fs::remove_all(dir);
}

int main() {
    const std::vector<void (*)()> tests = {
        test_lexer_tokens_and_positions, test_lexer_drops_comments, test_lexer_blanks_literals,
        test_lexer_raw_strings,          test_lexer_numbers,        test_lexer_odd_input,
        test_builtin_rules_fire,         test_builtin_rules_stay_quiet,
        test_known_false_positives,      test_rule_file_parses,     test_rule_file_errors,
        test_cli};
    for (const auto test : tests) test();
    std::cout << tests.size() << " test cases, " << g_checks << " checks, " << g_failures
              << " failed\n";
    return g_failures == 0 ? 0 : 1;
}
