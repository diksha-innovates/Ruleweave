# Ruleweave

A small C++17 static checker for C and C++ source. It splits each file into
tokens, ignores comments and the contents of string literals, and reports
where a token pattern from a plain text rule file matches.

**Status: v0.3.** The lexer, rule files with wildcards, seven built-in rules,
suppression comments, JSON output and CI on Linux and macOS are done and
tested. See the [Roadmap](#roadmap) for what is next.

## Problem it solves

`grep -n 'strcpy('` is the quick way to look for risky calls, but it also
reports comments, log messages and documentation, and it misses `strcpy (` or a
call split over two lines. Full analyzers solve this properly but usually need
a working build of the code. Ruleweave sits in between: it needs no build setup
for the code it reads, and a new rule is four lines of text.

**This is token matching, not an AST.** Ruleweave does not parse C++, expand
macros, resolve names or follow data. A finding means "these tokens appear here
in this order", not "this is a bug".

## How it works

```
  file / directory
        |
        v
  scan_path()  -- walks .c .cc .cpp .cxx .h .hh .hpp .hxx files,
        |         skips .git, build, node_modules
        v
  lex()        -- drops whitespace and comments, replaces each string or
        |         character literal with an empty placeholder token
        v
  scan_text()  -- at every token, compares each rule's pattern with the
        |         tokens that follow
        v
  Finding { file, line, column, rule id, severity, message }
```

* **Lexer** (`src/lexer.cpp`): handles line and block comments, escapes, raw
  strings (`R"x(...)x"`), encoding prefixes (`u8"..."`), digit separators
  (`1'000`) and backslash-newline continuations. Malformed input never stops a
  scan. An unterminated quote ends at the end of its line.
* **Placeholder tokens**: a literal's contents are thrown away but its position
  is kept, so `gets "x" (` is not mistaken for `gets (`.
* **Rules** (`src/rules.cpp`): the built-in rules live in
  `rules/builtin.rules`, which CMake embeds into the binary. They go through the
  same parser as your own files.

### Built-in rules

| Rule | Severity | Reports |
| --- | --- | --- |
| `banned-gets` | high | `gets(` |
| `format-not-literal` | high | `printf`, `fprintf`, `sprintf`, `snprintf` or `syslog` with no literal in the format argument |
| `sizeof-pointer` | high | `memcpy`, `memmove` or `memset` sized by `sizeof(p)`, where `p` is also the source or destination and looks like a pointer |
| `unbounded-strcpy` | medium | `strcpy(` |
| `unbounded-sprintf` | medium | `sprintf(` |
| `shell-command` | medium | `system(` and `popen(` |
| `weak-random` | low | `rand(` and `rand_r(`, whatever the value is used for |

One call can break two rules: `sprintf(out, fmt)` is reported by both
`unbounded-sprintf` and `format-not-literal`.

### Rule file format

```
# Lines starting with # are comments.
rule no-goto
severity low
message avoid goto
pattern goto

# Several patterns are alternatives.
rule bounded-copy
severity low
message check that the result is terminated
pattern strncpy ( $arg , $arg ,
pattern stpncpy (
```

Each `rule` line starts a new rule, and all three other fields are required.
Only `pattern` may be repeated.
`severity` is `low`, `medium` or `high`. The pattern is split by the same lexer
as the source, so `gets(` and `gets (` mean the same thing. Pattern tokens match
exactly, apart from three wildcards:

* `$arg`: one whole call argument, including nested brackets.
* `$nonliteral`: an argument with no string or character literal anywhere in it.
* `$pointer`: a name whose nearest earlier declaration in the file looks like
  `type *name`. Every `$pointer` in a pattern must be the same name.

A pattern cannot start with a wildcard. Mistakes such as an unknown field or
wildcard, a missing field or a duplicate id are reported with the file name and
line number.

### Suppression comments

```c
strcpy(dst, src);  // ruleweave-ignore
// ruleweave-ignore: shell-command, weak-random
system(cmd);
```

A comment that starts with `ruleweave-ignore` silences findings on one line:
its own line if code comes before it, otherwise the line right after it ends.
With `: id, id` only those rules are silenced; without ids, all of them are.
Both `//` and `/* */` comments work. The marker must be the first word of the
comment, so `// see ruleweave-ignore` does nothing. The lexer collects comments
for this, so a marker inside a string literal is ignored too.

## Build and run

Needs CMake 3.16+ and a C++17 compiler. No other dependencies.

```bash
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build

./build/ruleweave scan .                        # scan the current directory
./build/ruleweave scan src/main.c               # scan one file
./build/ruleweave scan --rules my.rules src     # use your rules instead of the built-in ones
./build/ruleweave scan --json src               # one JSON object on stdout
./build/ruleweave rules                         # list the rules
```

Exit codes: `0` clean, `1` findings, `2` usage or I/O error.

For this file:

```c
#include <stdio.h>
#include <string.h>

void greet(const char *name, char *out) {
    char line[64];
    /* gets(line) would be reported here if comments counted */
    gets(line);
    sprintf(line, "strcpy(%s)", name);
    printf(line);
    memset(out, 0, sizeof(out));
    memset(line, 0, sizeof(line));
}
```

the output is:

```
demo.c:7:5: [HIGH] banned-gets gets() cannot limit how much it reads; use fgets()
demo.c:8:5: [MEDIUM] unbounded-sprintf sprintf() does not check the destination size; use snprintf()
demo.c:9:5: [HIGH] format-not-literal the format is not a string literal; use "%s" if it can hold untrusted text
demo.c:10:5: [HIGH] sizeof-pointer sizeof gives the size of the pointer, not of the memory it points to
4 finding(s) in 1 file(s) scanned
```

The second `memset` is not reported, because `line` is declared as an array.

Findings go to stdout, the summary line and errors to stderr.

With `--json`, stdout gets a single object instead, and nothing is written to
stderr. Exit codes are the same.

```json
{"version":"0.3.0","files_scanned":1,"findings":[
{"file":"demo.c","line":7,"column":5,"rule":"banned-gets","severity":"HIGH","message":"..."}],"errors":[]}
```

Each finding is on its own line, so `grep` still works on the output.

### Speed

On an Apple M1 (macOS 27, Release build), scanning the macOS SDK headers in
`MacOSX.sdk/usr/include` (3,127 files, about 600,000 lines and 23.6 MB of
source) took 0.51 to 0.52 s wall time over three runs and reported 26 findings.
These are mostly the declarations of `gets`, `sprintf` and friends, the
declaration false positive described under Known limitations.

## Tests

```bash
cmake -B build-asan -S . -DRULEWEAVE_SANITIZE=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build-asan
ctest --test-dir build-asan --output-on-failure
```

18 test cases, 140 checks, all passing in a Release build and under
AddressSanitizer and UBSan on macOS (Apple clang). They cover token positions,
comments, string, character and raw literals, line continuations, unterminated
input, each built-in rule with near misses such as `fgets` and `sizeof(*p)`,
wildcards, rule file errors, suppression comments and their near misses, JSON
escaping, and the real binary's output and exit codes.

CI (`.github/workflows/ci.yml`) runs both builds on Ubuntu and macOS and then
scans Ruleweave's own source. The test runner's one `system()` call carries a
suppression comment.

As a check on the tests themselves, I disabled block comment handling, and
separately the "declared as an array" check behind `$pointer`, in scratch copies
and confirmed that the suite fails each time.

## Known limitations

* **No context.** Any token sequence that matches is reported. That includes
  unrelated member functions (`reader.gets(b)`), declarations
  (`char *strcpy(char *, ...)`) and code inside `#if 0`. A test records the
  first and last of these so the behaviour is not a surprise.
* **No data flow.** A `strcpy` whose size was checked one line earlier is
  reported just like an unchecked one.
* **Easy to avoid.** Calls through a function pointer, `(gets)(b)`, or a macro
  that renames the function are not found.
* **`$pointer` is a guess.** It ignores scopes and types, so it misses members
  (`s->buf`), typedef'd pointers, array parameters (`char buf[64]`) and the `p`
  in `char a, *p;`. A statement such as `a * b;` looks like a declaration.
* **`$nonliteral` only looks for literals.** `printf(FMT)` is reported even if
  `FMT` is a macro for a literal, and `printf(table["key"])` is not reported.
  Wrappers such as `vprintf` are not covered.
* `$arg` splits at every comma outside `()`, `[]` and `{}`, so `f<a, b>(x)`
  counts as two arguments.
* Patterns cannot say "not preceded by".
* A suppression covers exactly one line, so a call split over several lines
  is silenced only from the line where its first token is. There is no
  file-wide or block-wide suppression, and an id that names no rule is
  accepted without a warning.
* JSON output has no schema file and no SARIF variant.
* Raw strings are recognised in `.c` files too, although standard C has none.
  Trigraphs and digraphs are not handled.
* Columns count bytes, so they can differ from an editor's on lines with tabs
  or non-ASCII text.
* Built and tested locally only on macOS. Linux is covered by the CI workflow,
  which has not yet run at the time of this commit.

## Roadmap

- [x] Lexer that ignores comments and string literals
- [x] Rule file format, three built-in rules, CLI
- [x] Wildcards in patterns, alternatives, seven built-in rules
- [x] JSON output
- [x] Suppression comments
- [x] CI on Linux and macOS
- [ ] SARIF output
- [ ] Warn about suppressions that name unknown rules or silence nothing

## License

MIT, see [LICENSE](LICENSE).
