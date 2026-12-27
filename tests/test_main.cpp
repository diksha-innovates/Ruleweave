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
    CHECK(ruleweave::builtin_rules().size() == 7);
    CHECK(scan("  gets(buf);") == "1:3:banned-gets");
    CHECK(scan("strcpy (d, s);") == "1:1:unbounded-strcpy");
    CHECK(scan("x;\nstd::sprintf\n(d, \"%s\", s);") == "2:6:unbounded-sprintf");
    CHECK(scan("gets /* why */ (b); strcpy(a, b);") == "1:1:banned-gets 1:21:unbounded-strcpy");
    CHECK(scan("#define COPY(a, b) strcpy(a, b)") == "1:20:unbounded-strcpy");
}

static void test_builtin_rules_stay_quiet() {
    CHECK(scan("// gets(buf)\n/* strcpy(a, b) */\nputs(\"sprintf(x)\");").empty());
    CHECK(scan("fgets(b, n, f); strncpy(a, b, n); snprintf(a, n, \"x\");").empty());
    CHECK(scan("int gets = 1; p = strcpy;").empty());
    CHECK(scan("gets \"x\" (b);").empty());
    CHECK(scan("gets").empty());
}

static void test_shell_and_random_rules() {
    CHECK(scan("system(cmd);\nf = popen(cmd, \"r\");") == "1:1:shell-command 2:5:shell-command");
    CHECK(scan("int k = rand() % 6; rand_r(&s);") == "1:9:weak-random 1:21:weak-random");
    CHECK(scan("std::system_error(e); srand(1); grand(); int system = 0;").empty());
}

static void test_format_rule() {
    CHECK(scan("printf(msg);") == "1:1:format-not-literal");
    CHECK(scan("printf(get(a, b), c);") == "1:1:format-not-literal");
    CHECK(scan("fprintf(open(a, b), msg);") == "1:1:format-not-literal");
    CHECK(scan("snprintf(b, sizeof(b), fmt, x);") == "1:1:format-not-literal");
    CHECK(scan("syslog(LOG_ERR, msg);") == "1:1:format-not-literal");
    CHECK(scan("sprintf(b, fmt);") == "1:1:unbounded-sprintf 1:1:format-not-literal");
    CHECK(scan("printf(\"%s\", msg); printf(_(\"hi\")); printf(PREFIX \"x\", y);").empty());
    CHECK(scan("fprintf(f, \"%s\", msg); snprintf(b, n, \"%s\", msg);").empty());
    CHECK(scan("printf(); fprintf(f); printf(").empty());
    CHECK(scan("printf(msg; printf(a").empty());
}

static void test_sizeof_pointer_rule() {
    const std::string hit = ":sizeof-pointer";
    CHECK(scan("void f(char *d, T *s) {\n memcpy(d, s, sizeof(d)); }") == "2:2" + hit);
    CHECK(scan("void f(char *d, T *s) {\n memcpy(d, s, sizeof(s)); }") == "2:2" + hit);
    CHECK(scan("char *const d = g();\nmemmove(d, a[i], sizeof d);") == "2:1" + hit);
    CHECK(scan("std::vector<int> *v;\nmemset(v, 0, sizeof(v));") == "2:1" + hit);
    CHECK(scan("char **v;\nmemset(v, 0, sizeof(v));") == "2:1" + hit);

    CHECK(scan("char *d; memcpy(d, s, sizeof(*d)); memcpy(d, s, n);").empty());
    CHECK(scan("char d[8]; memcpy(d, s, sizeof(d));").empty());
    CHECK(scan("char *d[8]; memset(d, 0, sizeof(d));").empty());
    // Copying the pointer value itself is fine.
    CHECK(scan("void *p; memcpy(&p, buf, sizeof(p));").empty());
    // The nearest declaration wins, and a product is not a declaration.
    CHECK(scan("void f(char *d); char d[8]; memcpy(d, s, sizeof(d));").empty());
    CHECK(scan("char d[8]; char *d; memset(d, 0, sizeof(d));") == "1:21" + hit);
    CHECK(scan("T d; x = a * d; memset(d, 0, sizeof(d));").empty());
    CHECK(scan("memset(d, 0, sizeof(d));").empty());
}

// Documents a known limitation: there is no AST, so these are reported too.
static void test_known_false_positives() {
    CHECK(scan("reader.gets(b);") == "1:8:banned-gets");
    CHECK(scan("int printf(const char *fmt, ...);") == "1:5:format-not-literal");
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
    CHECK(rules[0].patterns.size() == 1 && rules[0].patterns[0].size() == 4);
    CHECK(rules[1].severity == ruleweave::Severity::High);
    CHECK(ruleweave::scan_text("f", "x -> y ()", rules).size() == 1);
}

static void test_rule_file_wildcards() {
    const auto rules = ruleweave::parse_rules(
        "rule a\nseverity low\nmessage m\npattern f ( $arg , 0 )\npattern g (\npattern g\n", "r");
    const auto hits = [&](const char* src) { return ruleweave::scan_text("f", src, rules).size(); };
    CHECK(rules[0].patterns.size() == 3);
    CHECK(hits("f(h(1, {2}), 0)") == 1);
    CHECK(hits("f(x[a, b], 0)") == 1);
    CHECK(hits("f(a, b, 0)") == 0);
    CHECK(hits("f(, 0)") == 0);
    CHECK(hits("f(") == 0);
    CHECK(hits("g(1)") == 1);  // two alternatives match, one finding
}

static void test_rule_file_errors() {
    const std::string ok = "severity low\nmessage m\npattern p\n";
    CHECK(parse_error("rule a\n" + ok).empty());
    CHECK(parse_error("") == "r: no rules found");
    CHECK(parse_error("severity low") == "r:1: 'severity' before the first 'rule'");
    CHECK(parse_error("\nrule a\nmessage m\npattern p") == "r:2: rule 'a' has no severity");
    CHECK(parse_error("rule a\nrule b\n" + ok) == "r:1: rule 'a' has no severity");
    CHECK(parse_error("rule a\n" + ok + "rule a\n" + ok) == "r:5: duplicate rule id 'a'");
    CHECK(parse_error("rule a\n" + ok + "pattern q").empty());
    CHECK(parse_error("rule a\n" + ok + "message n") == "r:5: 'message' given twice");
    CHECK(parse_error("rule a\npattern f ( $args )") == "r:2: unknown wildcard '$args'");
    CHECK(parse_error("rule a\npattern $arg )") == "r:2: pattern must not start with a wildcard");
    CHECK(parse_error("rule a\nseverity huge") == "r:2: severity must be low, medium or high");
    CHECK(parse_error("rule a\ncolour red") == "r:2: unknown field 'colour'");
    CHECK(parse_error("rule a\nmessage") == "r:2: 'message' needs a value");
    CHECK(parse_error("rule a b") == "r:1: rule id must not contain spaces");
    CHECK(!parse_error("rule a\npattern f ( \"x\"").empty());
    CHECK(!parse_error("rule a\npattern f // x").empty());
}

// ---- suppression comments ------------------------------------------------
static void test_lexer_collects_comments() {
    std::vector<ruleweave::Comment> cs;
    ruleweave::lex("a; // one\n/* two\n three */ b;", &cs);
    CHECK(cs.size() == 2);
    CHECK(cs[0].text == " one" && cs[0].line == 1 && cs[0].column == 4 && cs[0].end_line == 1);
    CHECK(cs[1].text == " two\n three " && cs[1].line == 2 && cs[1].end_line == 3);
    cs.clear();
    ruleweave::lex("s = \"// not a comment\";", &cs);
    CHECK(cs.empty());
}

static void test_suppressions() {
    // Trailing comment covers its own line only.
    CHECK(scan("gets(a); // ruleweave-ignore\ngets(b);") == "2:1:banned-gets");
    // A comment on its own line covers the next line.
    CHECK(scan("// ruleweave-ignore\ngets(a);\ngets(b);") == "3:1:banned-gets");
    CHECK(scan("/* ruleweave-ignore\n   reviewed */\ngets(a);") == "");
    // Named ids only silence those rules.
    CHECK(scan("sprintf(o, f); // ruleweave-ignore: unbounded-sprintf") ==
          "1:1:format-not-literal");
    CHECK(scan("sprintf(o, f); // ruleweave-ignore: format-not-literal, unbounded-sprintf") == "");
    CHECK(scan("gets(a); // ruleweave-ignore: weak-random") == "1:1:banned-gets");
    // Near misses do not suppress.
    CHECK(scan("gets(a); // ruleweave-ignored") == "1:1:banned-gets");
    CHECK(scan("gets(a); // ruleweave-ignore:") == "1:1:banned-gets");
    CHECK(scan("gets(a); // see ruleweave-ignore") == "1:1:banned-gets");
    CHECK(scan("gets(a); s = \"// ruleweave-ignore\";") == "1:1:banned-gets");
    // A blank line between the comment and the code breaks the link.
    CHECK(scan("// ruleweave-ignore\n\ngets(a);") == "3:1:banned-gets");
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
    const int status = std::system(cmd.c_str()); // ruleweave-ignore: shell-command (fixed test command)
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

    write(dir / "q.c", "printf(\"x\");\nstrcpy(a, b);\n");
    write(dir / "dir\\\"x.c", "gets(b);");
    CHECK(cli(dir, "scan --json q.c", out) == 1);
    CHECK(out ==
          "{\"version\":\"" RULEWEAVE_VER "\",\"files_scanned\":1,\"findings\":[\n"
          "{\"file\":\"q.c\",\"line\":2,\"column\":1,\"rule\":\"unbounded-strcpy\","
          "\"severity\":\"MEDIUM\",\"message\":\"strcpy() does not check the destination size; "
          "use a bounded copy\"}],\"errors\":[]}\n");
    CHECK(cli(dir, "scan --json clean.c", out) == 0);
    CHECK(out == "{\"version\":\"" RULEWEAVE_VER "\",\"files_scanned\":1,\"findings\":[],"
                 "\"errors\":[]}\n");
    CHECK(cli(dir, "scan --json 'dir\\\"x.c' missing.c", out) == 2);
    CHECK(out.find("\"file\":\"dir\\\\\\\"x.c\"") != std::string::npos);
    CHECK(out.find("\"errors\":[\"cannot read missing.c\"]") != std::string::npos);
    fs::remove_all(dir);
}

int main() {
    const std::vector<void (*)()> tests = {
        test_lexer_tokens_and_positions, test_lexer_drops_comments, test_lexer_blanks_literals,
        test_lexer_raw_strings,          test_lexer_numbers,        test_lexer_odd_input,
        test_builtin_rules_fire,         test_builtin_rules_stay_quiet,
        test_shell_and_random_rules,     test_format_rule,          test_sizeof_pointer_rule,
        test_known_false_positives,      test_rule_file_parses,     test_rule_file_wildcards,
        test_rule_file_errors,           test_lexer_collects_comments,
        test_suppressions,               test_cli};
    for (const auto test : tests) test();
    std::cout << tests.size() << " test cases, " << g_checks << " checks, " << g_failures
              << " failed\n";
    return g_failures == 0 ? 0 : 1;
}
