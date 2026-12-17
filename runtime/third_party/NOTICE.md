# Third-party C libraries

Avant wraps these; it does not reimplement HTTP or SQLite.

| Tree | Role | License | Pin |
| --- | --- | --- | --- |
| `zmij/` | Shortest and fixed float-to-string (`runtime/avant_str.c`, vitaut/zmij pure-C11 port `zmij.c` / `zmij-c.h` unmodified) | MIT (dual-licensed MIT / Boost-1.0; the MIT side is taken), copyright Victor Zverovich (see `zmij/LICENSE`) | `160a798d8f129692a1a1156d6878fe47d1fab1d6` (`zmij/PIN`: file sha256s recorded) |
| `pcre2/` | Regular expressions for `std.regex` computed patterns; literal patterns use the built-in DFA/PikeVM scanner generator | BSD-3-Clause with the PCRE2 exception, copyright University of Cambridge and the PCRE2 authors (see `pcre2/LICENCE.md`, `pcre2/AUTHORS.md`); the bundled sljit JIT compiler is BSD-2-Clause, copyright Zoltan Herczeg (`pcre2/deps/sljit/LICENSE`) | 10.49 (`pcre2/PIN`: tarball sha256 and the release signature checked) |
| `picohttpparser/` | HTTP/1 request/response parser (h2o/picohttpparser) | MIT (dual-licensed MIT/Perl; the MIT side is taken), copyright Kazuho Oku, Tokuhiro Matsuno, Daisuke Murase, and Shigeo Mitsunari (see the license header in `picohttpparser.h`) | `dd573d8` |
| `sqlite/` | Embedded SQLite database for `std.sqlite` (official SQLite amalgamation) | public domain (https://www.sqlite.org/copyright.html) | 3.54.1 (`sqlite/PIN`: amalgamation zip sha256 recorded) |
| `lz4/` | LZ4 frame and raw block compression for `std.lz4` (lz4/lz4 `lib/` only) | BSD-2-Clause, copyright Yann Collet (see `lz4/LICENSE`) | `v1.11.1` / `aa4647fad575d01a874aaaadcdbe8e6a40e072f5` (`lz4/PIN`: file sha256s recorded) |

Attribution: PCRE2 and sljit keep their license files in place (`pcre2/LICENCE.md`, `pcre2/deps/sljit/LICENSE`), as their terms require; a binary that links `std.regex` carries PCRE2, so its distributor reproduces that notice.

Do not tidy these trees except to update the pin.

## CVE and update policy

Each vendored tree has exactly one pin of record: the table above for `picohttpparser/`, `sqlite/PIN` for `sqlite/`, `zmij/PIN` for `zmij/`, `lz4/PIN` for `lz4/`, and `pcre2/PIN` for `pcre2/`. A security fix or a needed upstream fix updates the work the same way every time: replace the tree with the fixed upstream revision, update the pin in this file (and the tree's `PIN` file where it has one) in the same change, and record the reason in the commit message. There is no floating "latest" anywhere: a build always names the revision it vendored. If upstream has no fixed revision yet, the pin stays and the exposure is recorded here rather than patched silently in-tree, so the vendored tree never diverges from its named pin without this file saying so.

## PCRE2

Merit: matching speed on a computed pattern is PCRE2's and its JIT's, reached through `std.regex`; a benchmark row that leans on it says so. Avant's own share is the literal path, which the built-in DFA/PikeVM generator compiles ahead of time. Configuration: `pcre2/src/config.h` is upstream's `config.h.generic` with one block appended at its end; that block reproduces the Ubuntu `libpcre2-8` that `std.regex` linked before vendoring, so an update reviews `config.h.generic` against the new release (upstream's own advice) and keeps the block. The tree is compiled by `runtime/build.sh` into `avant_re.o` with its symbols made local. PCRE2's security reports go through its GitHub repository (`pcre2/SECURITY.md` upstream); a fixed release is taken per the policy above, its signature checked against the key upstream's `SECURITY.md` names. Condition for a pure replacement: a regex engine written in Avant replaces PCRE2 for computed patterns when it implements the same pattern language the suite and the documentation promise, passes `test_std_regex` unchanged, and matches or beats PCRE2's JIT on LangArena's regex rows (`template_regex`, `log_parser`).

## Bundled tools

Literal regular expressions are compiled in-process by the compiler's built-in DFA/PikeVM scanner generator (`compiler/regex_dfa.av`); no external `re2c` binary is shipped.
