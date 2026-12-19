# Ruleweave

A small C++17 static checker for C and C++ source. It splits each file into
tokens, ignores comments and the contents of string literals, and reports
where a token pattern from a plain text rule file matches.

**Status: v0.1.** The lexer, rule file format, three built-in rules (`gets`,
`strcpy`, `sprintf`) and the CLI are done and tested. JSON output is next (see
[Roadmap](#roadmap)).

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

### Rule file format

```
# Lines starting with # are comments.
rule no-goto
severity low
message avoid goto
pattern goto
```

Each `rule` line starts a new rule, and all three other fields are required.
`severity` is `low`, `medium` or `high`. The pattern is split by the same lexer
as the source, so `gets(` and `gets (` mean the same thing. Every pattern token
must match exactly; there are no wildcards yet. Mistakes such as an unknown
field, a missing field or a duplicate id are reported with the file name and
line number.

## Build and run

Needs CMake 3.16+ and a C++17 compiler. No other dependencies.

```bash
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build

./build/ruleweave scan .                        # scan the current directory
./build/ruleweave scan src/main.c               # scan one file
./build/ruleweave scan --rules my.rules src     # use your rules instead of the built-in ones
./build/ruleweave rules                         # list the rules
```

Exit codes: `0` clean, `1` findings, `2` usage or I/O error.

For this file:

```c
#include <stdio.h>

int main(void) {
    char name[32], line[64];
    /* gets(name) would be reported here if comments counted */
    gets(name);
    sprintf(line, "strcpy(%s)", name);
    puts(line);
}
```

the output is:

```
demo.c:6:5: [HIGH] banned-gets gets() cannot limit how much it reads; use fgets()
demo.c:7:5: [MEDIUM] unbounded-sprintf sprintf() does not check the destination size; use snprintf()
2 finding(s) in 1 file(s) scanned
```

Findings go to stdout, the summary line and errors to stderr.

## Tests

```bash
cmake -B build-asan -S . -DRULEWEAVE_SANITIZE=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build-asan
ctest --test-dir build-asan --output-on-failure
```

12 test cases, 81 checks, all passing in a Release build and under
AddressSanitizer and UBSan on macOS (Apple clang). They cover token positions,
comments, string, character and raw literals, line continuations, unterminated
input, each built-in rule with near misses such as `fgets` and `snprintf`, rule
file errors, and the real binary's output and exit codes.

As a check on the tests themselves, I disabled block comment handling in a
scratch copy and confirmed that the suite fails.

## Known limitations

* **No context.** Any token sequence that matches is reported. That includes
  unrelated member functions (`reader.gets(b)`), declarations
  (`char *strcpy(char *, ...)`) and code inside `#if 0`. A test records the
  first and last of these so the behaviour is not a surprise.
* **No data flow.** A `strcpy` whose size was checked one line earlier is
  reported just like an unchecked one.
* **Easy to avoid.** Calls through a function pointer, `(gets)(b)`, or a macro
  that renames the function are not found.
* Patterns match exact tokens only: no wildcards and no "not preceded by".
* There is no way to suppress a single finding yet.
* Raw strings are recognised in `.c` files too, although standard C has none.
  Trigraphs and digraphs are not handled.
* Columns count bytes, so they can differ from an editor's on lines with tabs
  or non-ASCII text.
* Written to be portable, but so far only built and run on macOS.

## Roadmap

- [x] Lexer that ignores comments and string literals
- [x] Rule file format, three built-in rules, CLI
- [ ] JSON output
- [ ] Wildcards in patterns and more built-in rules
- [ ] Suppression comments
- [ ] CI on Linux and macOS

## License

MIT, see [LICENSE](LICENSE).
