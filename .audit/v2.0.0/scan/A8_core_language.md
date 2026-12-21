# Test review: core (the language itself)

All probes ran under ki (memory-capped) from the frozen release build, by default, with `--no-inline` and with
`--gc-threshold 1`. Probe files are in probe/. New and fixed tests are in new/ (same relative paths as in the repo).

Headline: control flow is solid. 2,080 randomly generated programs (nested loops, if, try/catch/finally,
break/continue/return/throw, each called from a caller loop that has its own try/finally) gave exactly the output of
the same programs run in Python 3.12. That held for Function, InlineFunction and --no-inline. The inliner showed
no difference from --no-inline in any probe. The bugs are in error reporting, in the lexer's handling of UTF-8, and
in argument counts.

## (a) Bugs, worst first

1. **A String literal may hold bytes that are not UTF-8, which breaks the String invariant.** Outside a literal the
   lexer rejects such a byte ("unexpected character '\xff'"). Inside a literal it is copied unchecked:
   ```
   var s = "a<FF>b<C3>"     # raw bytes in the source file
   len(s) -> 4;  s.encode() -> b'a\xffb\xc3'  (encode does not produce UTF-8);  ord(s[1]) -> 255  but  s[1] == "\xff" -> False
   s.upper() -> "AŸBÃ"      # 0xFF is upper-cased to U+0178
   "<ED A0 80>"  -> a 1-code-point String holding a surrogate (chr() refuses to make one)
   "<C0 80>"     -> overlong NUL accepted;   "<F4 90 80 80>" -> above U+10FFFF accepted
   ```
   Expected: an error, because the docs say "Source files are UTF-8" and a String is code points. Proposed fix:
   check the whole source once in `Lexer` (after the BOM) with the existing `validUtf8` (bytes.hpp:197; move it to
   common.hpp so one copy serves both). Report the line:col of the first bad byte, for example "invalid UTF-8 in
   source". Tests: new/tests/errors/string_literal_invalid_utf8_byte.ki and
   string_literal_overlong_and_surrogate_bytes.ki. They **fail now**, and the expected text "invalid UTF-8" is a
   proposal.

2. **An uncaught thrown value whose `_str_` fails loses the whole report.**
   ```
   class E:
       var _str_ = Function(self): throw "str failed"
   throw E()
   ```
   Output: `y.ki: error: Kirito value thrown`, exit 1. The location, the traceback and the type are all gone. If
   `_str_` raises an interpreter error instead (`return 1 / 0`), the report names the `_str_` line and "division by
   zero", which hides the real throw. Cause: runtime.hpp ~4524 calls `stringify(t.value)` inside the KiritoThrow
   handler. Whatever that call throws escapes to main's `catch (std::exception&)`. Fix: guard that stringify call
   and fall back to `<E object>` (or "<E object; its _str_ failed: …>"), keeping `t.span`, `t.file` and
   `t.traceback`. Test: new/tests/errors/uncaught_value_whose_str_throws_keeps_location.ki (**fails now**).

3. **Too many arguments to a special method count `self`, against the docs.** 12-exceptions.md:366 says "A method's
   `self` is not counted", and named methods follow that rule. Methods reached through an operator, a call or an
   index do not:
   ```
   class M:  _call_(self, a, b = 2), _getitem_(self, k), _setitem_(self, k, v), _add_(self)
   M()(1, 2, 3)  -> "'_call_' takes 3 positional argument(s) but 4 were given"   (should be 2 / 3)
   M()[1, 2]     -> "'_getitem_' takes 2 … but 3"   x[1, 2] = 3 -> "'_setitem_' takes 3 … but 4"   M() + 1 -> "'_add_' takes 1 … but 2"
   M().m(1)      -> "'m' takes 0 positional argument(s) but 1 were given"         (correct)
   ```
   Cause: `invokeOp` and `InstanceValue::callKw` (runtime.hpp ~2103–2140) call `.call(vm, full)` without
   `hiddenLeading = 1`. Fix: route both through `applyCall(vm, mh, full, named, /*hiddenLeading=*/1)` as
   runtime.hpp:1963 already does. Test: new/tests/scripts/special_method_arity_errors_do_not_count_self.ki
   (**fails now**; its expected output follows the docs). Related: "missing required argument" always says
   `function`, even where the too-many message names the method.

4. **The recursion limit that applies in practice is about 1,830 calls, not the documented 3,000.** The simplest
   `Function(n): return 0 if n == 0 else 1 + f(n - 1)` already fails at depth 2000. The ~6 MB native-stack guard
   trips first (about 3.3 KB of C++ stack per Kirito call), with or without inlining. 12-exceptions.md:412 says
   "More than 3000 nested calls, or about 6 MB … whichever comes first", which is technically true, but the count of
   3,000 can never be reached in the release build. Either state the effective depth (about 1,800) or lower the
   per-call frame. No test pins either number.

5. **A `catch` or `isinstance` with an unknown type-name String never matches, silently.** `catch "Integr" as e:`
   is a dead handler, and `isinstance(1, "integer")` returns False. An unknown name in an annotation, by contrast, is
   a compile error. This goes against "never allow failures to be silent". Proposed: an unknown type-name String
   throws "unknown type name 'Integr'".

6. **Positional-after-keyword at run time is reported as a thrown value.** `f(a = 1, 2)` on a non-inlined call
   compiles to `throw "positional argument follows keyword argument"` (compiler.hpp ~1256). When uncaught, it prints
   `error: uncaught exception: positional argument follows keyword argument`, while every other argument-binding
   error prints without that prefix. The InlineFunction form is a clean compile error. Low severity. Consider making
   it a parse error everywhere, since it is decidable from the syntax alone.

7. **Lesser diagnostics** (low; no tests baked in):
   - `<module>` traceback frame of an inlined call: it shows the line of the inlined *body*, not of the call
     (`var half = Function(x): return x // 0` on line 1, `half(4)` on line 2 → `File "p", line 1, in <module>`).
     --no-inline shows line 2.
   - The "inlining depth limit reached" error points at the innermost spliced call (inside f2's body, line 3), not at
     the `f9(0)` call that went one level too far.
   - The `_super_()` view is called `Super` by `type()`, `'super' object has no attribute 'x'` in errors and `<super>`
     by `String()`. The language guide says lookup through it covers "method/attribute", but instance attributes
     are not reachable (only class members). `D()._super_()` outside a method says "'D' object has no attribute
     '_super_'" though D does inherit.
   - `None < 1` → "type 'None' does not support this binary operator", which names neither the operator nor the
     other operand. `1e`, `1_000` and `0x1p3` report "expected ')' to close the call" rather than a bad number
     literal.
   - "expected 1 values to unpack" (plural). "duplicate switch case value" does not say which value.
   - The exit-code table (12-exceptions.md:1120) says "error: uncaught exception: <value> + traceback", but the
     traceback is printed first.

8. **Design risk, documented in one place only.** The current directory is searched first and the script's own
   directory last. So running `ki proj/main.ki` from a directory that holds a `util.ki` loads that file instead of
   `proj/util.ki`, and it beats `--lib` too (verified). The course (24-course-14:126) documents this order. The
   language guide (02:612) lists the import path without the current directory. Python puts the script's directory
   first. I pinned the documented order in a test (import_search_order.ki) so that any change is deliberate. I
   recommend reconsidering the order, or at least documenting it in the language guide.

Documented behaviours I did not call bugs: Integer literals past 2^63−1 wrap (`9223372036854775808` → `-9223372036854775808`,
`0x10000000000000000` → `0`; 09-types.md:58 says so). That conflicts with the CLAUDE.md rule against silent
narrowing, but it falls under the overflow decision the maintainer deferred. Also `sorted(xs, reverse = 1)` treats
1 as true (builtins area). And `[nan] == [nan]` is False (consistent with exact IEEE equality).

## (b) Wrong or useless existing assertions

- tests/scripts/probe_import_edges.ki:
  - It runs `sys.shell(ki … -e '…')`. `-e` is not an option of ki, the command uses POSIX single quotes, and its
    result is ignored. This is dead work that depends on the shell. Removed.
  - It has dead conditionals: `String(sys.time.timens() if False else 0)` and `sys.executable if False else
    path.executable`. Simplified.
  - The header promises "same file imported by two paths, sys.exit at module top level", and neither is tested.
    Corrected.
  - The "second import returned same module value" check compared `a.v == b.v` (42 == 42 holds even if the module
    is loaded twice). It now compares `id(a) == id(b)`.
  - Fixed copy: new/tests/scripts/probe_import_edges.ki. The .expected is unchanged.
- gaps.txt: **"dangling backslash in string" is marked UNREACHABLE, but it is reachable.** A file ending in `"\`
  with no newline produces it. "invalid \x escape (expected two hex digits)" (marked NEVER) is reachable through
  `"\x4` at the end of the file and through `f"{1}\x"`. New .experr cases cover all three.
- The other UNREACHABLE claims in my area hold. 'break'/'continue' outside a loop is rejected by the parser, also
  inside a function nested in a loop. The opcode and numeric-operator invariants have no source form.
- sus.txt in my area (r4/r5/r10_language, probe_kwargs, hasattr, spec_round3_fixes): every one throws for the
  reason its label gives.

## (c) Coverage by feature

| Feature | success | failure | edges |
|---|---|---|---|
| lexer: numbers, strings, escapes, f-strings, indentation, BOM/CRLF | checked | weak → new lexer_* / fstring_* .experr | gap (invalid UTF-8 in literals) → bug 1 tests |
| parser: statements, precedence, nesting limit | checked | checked (1063 .experr) | checked (depth 2000) |
| resolver: names, annotations (unknown type, duplicate in union) | checked | checked | checked |
| analyzer warnings | checked (test_warnings.cpp) | n/a | weak: silent on `-> Integer` with a `for` that may not run (allowed by the docs) |
| try/catch/finally: every exit combination | checked | checked | gap → try_finally_control_flow_combinations(_inlined), control_flow_*_matches_python_model |
| typed catch: class/subclass/builtin/type-name | checked | weak (unknown name, see bug 5) | lazy evaluation of the catch type: checked in probe only |
| with | checked | weak → with_statement_exit_ordering (enter throws, exit throws, missing _exit_) | checked |
| switch | checked | checked | weak → unpacking_switch_assert_edge_cases (1/1.0/True/"1", -0.0, 2^63−1, NUL label) |
| unpacking (=, var, for, star) | checked | checked | weak → unpacking_switch_assert_edge_cases |
| assert / discard / todo | checked | checked | message not evaluated when true → new |
| functions: defaults, keywords, annotations, unions | checked | checked | weak → inline_hygiene_captures_defaults_annotations |
| closures | checked | checked (rebind is a compile error) | loop-body variable is shared → recursion_limit_recovery_and_closures |
| recursion limits | checked (fires) | checked | gap: effective depth undocumented (bug 4); recovery → new |
| InlineFunction compile errors | checked (recursive, size, bound again, before decl, nested fn, default capture) | gap → inlinefn_depth_limit_nine_levels, inlinefn_keyword_repeats_positional, inlinefn_missing_required_argument | checked |
| automatic inlining + map/filter fusion + keyed sorted/min/max | checked | weak → inline_combinator_lowering_matches_builtins | snapshot, NaN keys, ties, stability with reverse → new |
| classes: inheritance, _super_, privacy | checked | checked | weak → private_member_access_rules (closure in a method, sibling class, base reads subclass private) |
| special methods | checked | weak → special_methods_contracts_and_errors; arity → bug 3 test | checked |
| exceptions / tracebacks | checked (spec_traceback, traceback_line_through_finally) | gap → uncaught_value_whose_str_throws_keeps_location | inlined frames → cli_options_and_exit_codes |
| modules / imports | checked | checked (circular, failing module, missing) | gap → import_nesting_depth_and_paths (500 vs 501, absolute path, .ki suffix, sibling not found), import_search_order |
| command line (main.cpp) | checked (test_cli_args.cpp, spec_exit_writes_files) | weak → cli_options_and_exit_codes (exact exit codes 1 vs 2, `-`, `--`, overflowing threshold, parse error has no traceback) | gap → KIRITO_NO_INLINE (none before), --no-inline, --gc-stats, flag beats a bad env value |

## (d) Paths left untested, and why

- The REPL: out of scope.
- The Windows-only parts of main.cpp (wide argv, console code page): cannot run here.
- `std::exception` escaping from a native (main's second catch): no program can trigger it without a crash-prone
  probe such as bad_alloc, which the 2 GB rule forbids.
- The 6 MB native-stack guard on a 32-bit or sanitizer build: the new recursion test stays below the sanitizer
  count of 350 on purpose.
- import_nesting_depth_and_paths.ki imports by absolute path with `/` separators. I could not check on Windows
  that `import("C:/…/nest0")` resolves. If it does not, mark that test POSIX-only.
- cli_options_and_exit_codes.ki and import_search_order.ki set `KIRITO_NO_INLINE`, `KIRITO_GC_THRESHOLD` and
  `KIRITO_PATH` for their own children and reset each to "" afterwards. Under a whole-suite `KIRITO_NO_INLINE=1`
  run, the "inline" lines of the CLI test would differ, so exclude it there.
- Suggested CMake follow-up (I did not edit the repo): add try_finally_control_flow_combinations*,
  control_flow_*_matches_python_model and inline_combinator_lowering_matches_builtins to the `--gc-threshold 1`
  soak list in tests/CMakeLists.txt. All of them passed `--gc-threshold 1` here.
- The generator for the Python-model goldens is probe/cfgen.py: `cfgen.py SEED N OUTDIR` writes the .py, Function
  and InlineFunction versions. Seeds 1–3, 10–40 and 50–75 (2,080 programs) all matched; the goldens use seed 107
  with 24 programs.
