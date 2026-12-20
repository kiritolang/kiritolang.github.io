# Audit a-core: front end, compiler, bytecode VM, command line (Kirito 2.0.0)

All reproducers were run on the current `build-bin/ki-release` (copied to `./ki-now`) and on `bin/ki-asan`.
"Expected" for an inlining finding is the output of the same program under `--no-inline`, which the docs promise to be equal.
Regression tests are in `tests/`. Every one fails today. Those for C1, C2, C3, C4, C5 and C8 pass under `--no-inline`; no fix has been built, so none was seen passing with a fix.

## Summary
| id | sev | where | defect |
|---|---|---|---|
| C0 | HIGH | compiler.hpp visit(ReturnStmt) | return in an inner `for` overridden by continue/break in `finally`: hang or wrong elements (both modes) |
| C1 | HIGH | compiler.hpp:60,183 | an inlined lambda in a parameter default shifts captured parameters |
| C2 | HIGH | locals.hpp:397,426 | module helper rebound by a function or method is inlined with the old body |
| C3 | HIGH | compiler.hpp:370,763 | helper declared in a block that did not run is inlined after it |
| C4 | MED | compiler.hpp:236 | exponential code growth from inlining |
| C5 | MED | compiler.hpp:563 | positional after keyword accepted by InlineFunction |
| C6 | MED | runtime.hpp:2434 | error in a parameter default names the wrong file |
| C7 | MED | compiler.hpp:183 | inlined module-scope call is O(module names) |
| C8 | LOW | compiler.hpp:183 | `$inl`/`$cmb` members appear in classes |
| C9 | LOW | analyzer.hpp:345,450,571 | three linter false positives |
| C10 | LOW | analyzer.hpp:532 | duplicate-key lint is quadratic |
| C11 | LOW | main.cpp:262 | `ki DIRECTORY` exits 0 |
| C12 | LOW | import path | parser stack overflow at deep recursion |

## Findings

### C0 HIGH: a `return` from an inner `for`, overridden by `continue`/`break` in a `finally`, corrupts the outer loop (hang or wrong elements)
- Where: compiler.hpp, `visit(ReturnStmt)`: `unwindUnderResult(0, /*popLoopCursors=*/false, ...)` for a return that is not inlined.
- Reproducer: `var f = Function():` / `    for i in [1, 2]:` / `        try:` / `            for j in [10, 20]:` / `                return j` / `        finally:` /
  `            continue` / `    return "end"`. `f()` never returns: the outer loop reads 20, 20, 20, ... and memory grows. Expected "end" (as in Python, and as the InlineFunction path gives).
- Cause: the return value is parked, but the inner loop's cursor stays on the operand stack while the crossed `finally` runs. Its `continue` then
  advances the INNER cursor as if it were the outer one; its `break` pops the wrong one. Both modes. 1.17.1 has the same code, so it predates 2.0.0.
- Fix: drop the cursors whenever a cleanup is crossed, as the inline path does. In the `inlineReturns_.empty()` branch:
  `const bool crossesCleanup = std::any_of(frames_.begin(), frames_.end(), [](const CFrame& f) { return static_cast<bool>(f.cleanup); });`
  `unwindUnderResult(0, /*popLoopCursors=*/crossesCleanup, s.span);`
- Found by the Python oracle: 8 of 40000 programs differed, and all 8 agree once their `for` loops are rewritten as `while` loops.
- Test: spec_return_in_inner_loop_overridden_by_finally (hangs today; the expected output was checked with Python).

### C1 HIGH: a parameter default that inlines a lambda shifts the captured parameters after it
- Where: compiler.hpp:60 (`compileSingleExpr`), :183 (`ensureHiddenSlot`), runtime.hpp:2434.
- Reproducer: `var f = Function(xs, best = max(xs, key = Function(x): return 0 - x), scale = 10):` / `    return Function(v): return v * scale + best`;
  `f([3, 1, 2])(1)` gives 3, expected 11. Same for a method: `_init_(self, xs, order = sorted(xs, key = ...), sep = "-")`.
  ki-asan aborts: `Assertion e.nameAt(ref.index) == ref.name failed` (bytecode_vm.hpp:127).
- Cause: a default is compiled with slots off, so the spliced argument is stored BY NAME (`$inl0_x`, `$cmb0_x`) in the call scope while the
  binder is still filling it. Every later parameter moves one place, and a closure reads captured parameters by fixed index.
- Fix: give the default's Proto real frame slots:
  `void compileSingleExpr(const ast::Expr& e) { slotsEnabled_ = true; compileExpr(e); emit(Op::Return); proto_.localCount = nextSlot_; }`
- Test: spec_default_with_inlined_lambda_keeps_captures.

### C2 HIGH: a module-level helper rebound by a function or method is still inlined with its old body
- Where: locals.hpp:397 `RebindScan`, :426 `mutatedOrRedeclared`.
- Reproducer: `var f = Function(x): return x`; `var patch = Function():` / `    f = Function(x): return x * 2`; `patch()`; `f(1)` gives 1, expected 2.
  Also via a method (`_enter_` of a patching context manager), and with `InlineFunction`.
- Cause: the scan does not descend into nested functions because "a nested function cannot rebind an outer local". That holds for
  function locals only; the resolver explicitly allows rebinding MODULE-level (and class-level) names.
- Fix: let `RebindScan` also visit nested function and class bodies (every expression that can hold a `FunctionExpr`, and `ClassStmt`),
  collecting assigned names. Ignoring shadowing is conservative and safe.
- Test: spec_inline_helper_rebound_by_function.

### C3 HIGH: a helper declared in a block that did not run is inlined after the block
- Where: compiler.hpp:370 `trackConstLambda`, :763 `compileBlock`.
- Reproducer: `var g = Function(f, c):` / `    if c:` / `        var f = Function(x): return x * 100` / `    return f(1)`;
  `g(Function(x): return x, False)` gives 100, expected 1 (the caller's function is silently replaced).
  Without the parameter, `f(1)` returns a value where `name 'f' is not defined` is due: `if`, `try` left by a throw, loop, `switch` arm, `finally`.
- Cause: a binding is tracked from its declaration to the end of the scope, although the declaration does not dominate the code after its block.
- Fix: in `compileBlock`, forget on exit what the block added to `constLambdaDefs_` and `constMustInlineDefs_` (keep a log of added names and
  erase back to the mark, so there is no table copy). After its own block a name is an ordinary call; for `InlineFunction` that
  must be documented, or made the must-inline error.
- Test: spec_inline_helper_declared_conditionally.

### C4 MED: exponential code growth from inlining
- Where: compiler.hpp:236 (`kMaxInlineDepth` bounds depth only).
- Measured: a chain of one-line helpers, each calling the previous one k times, never executed: k=4, 8 levels 2.4 s; k=8, 5 levels 4.5 s;
  k=8, 6 levels 58 s; `--no-inline` 0.00 s. With `InlineFunction` and `finally` (its body is duplicated per exit), 5 levels of a 10-line
  helper take 1.2 s (q/blow2.ki), and a generated 17 KB program takes 2.7 s and 924 MB (p/t13.ki).
- Fix: a per-Proto budget of spliced instructions. Over it, an automatic inline falls back to a call (transparent by contract) and an
  `InlineFunction` raises the existing "inlining depth limit" class of error.
- Test: spec_inline_code_growth_is_bounded (times out today).

### C5 MED: `f(x = 1, 2)` on an InlineFunction is accepted and overwrites `x`
- Where: compiler.hpp:563 (the positional branch checks neither an earlier keyword nor `bound[idx]`).
- Reproducer: `var h = InlineFunction(x, y = 5):` with a two-statement body; `h(x = 1, 2)` gives [2, 5]. `--no-inline` and the docs: `positional argument follows keyword argument`.
- Fix: before `idx = pos++`, throw that same message at `e.span` when a keyword argument has been seen.
- Test: errors/inlinefn_positional_after_keyword.

### C6 MED: an error in a parameter default names the wrong file
- Where: runtime.hpp:2434: the default runs outside `attributed(...)`, unlike the body.
- Reproducer: `lib.ki` line 4 `var half = Function(a, b = a / 0): return b`; `main.ki` (2 lines) calls `lib.half(1)`: `main.ki:4:30: error: division by zero`,
  expected `./lib.ki:4:30`. Both modes.
- Fix: `values[i] = rs.add(attributed([&] { return runBytecodeExpr(vm, scope, *params[i].defaultValue); }));`
- Test: errors/default_error_names_its_module + lib_default_error.ki.

### C7 MED: an inlined call at module scope costs O(module names)
- Where: compiler.hpp:183: outside a function the hidden argument is a module binding, found by linear scan, and it sits at the end.
- Measured, 300000 calls `i = f(i)`: 10 names 0.03 s, 400 names 0.09 s, 1600 names 0.39 s; `--no-inline` stays at 0.06-0.08 s.
  Compile time is quadratic too (4000/8000/16000 call sites: 0.08/0.33/0.81 s). The binding also keeps the argument alive until the program ends.
- Fix (covers C1, C7 and C8 together): let `ensureHiddenSlot` always allocate a frame slot; every frame already reserves `localCount` slots,
  and body-locals use this path at module scope today (`forceHiddenSlot`).

### C8 LOW: inlining adds `$inl0_v` / `$cmb0_x` members to a class
- Reproducer: `class C:` / `    var order = sorted([3, 1, 2], key = Function(x): return 0 - x)`; `inspect(C)` lists `$cmb0_x: Integer`.
- Cause and fix: as C7. Test: spec_class_has_no_inliner_bindings.

### C9 LOW: linter false positives
- "read before it is declared" on a valid `while n == 0 or last < 3:` whose body declares `last` (analyzer.hpp:345: the condition is analysed
  before the loop's names are pushed; the header promises "only when that read must fail"). Fix: analyse the condition inside the loop-names scope.
- "can end without returning one" on `return 1` followed by dead code (analyzer.hpp:571). Fix: `runsOffEnd` is false if any statement of the block is a terminator.
- "result of expression is unused" for a call of a PARAMETER that shares its name with an outer value-returning function (analyzer.hpp:450).
  Fix: `lookupFunc` stops at the first scope that declares the name. This rule predates 2.0.0.
- Minor, no test: `var arglist = arglist` at module level is valid but warned.
- Test: spec_lint_no_false_positives (a .ki golden that lints through a child `ki`).

### C10 LOW: the duplicate-key lint is quadratic
- Where: analyzer.hpp:532-540 (`std::find` over a vector). A Dict literal of 20000/40000/80000 constant keys: 0.31/1.44/6.93 s; with `-w` 0.05/0.09/0.19 s.
- Fix: `fum::unordered_set<std::string>`. No timing test proposed.

### C11 LOW: `ki DIRECTORY` runs an empty program and exits 0
- Where: main.cpp:262: opening a directory succeeds on Linux, reading fails, and the failure is never checked.
- Fix: after `buffer << in.rdbuf()`, reject a directory (`std::filesystem::is_directory`) or `in.bad()` with the existing "cannot open" message and exit 1.
- Test: spec_run_a_directory_fails.

### C12 LOW: native stack overflow when a deeply nested module is imported at deep recursion
- Reproducer: st/rec_import.ki + st/deepexpr.ki (1950 nested parentheses): depths up to 1900 work, 2000 and 2200 die with SIGSEGV, 2400 and up report the recursion limit.
- Cause: the parser bound (2000) assumes a nearly empty stack, the call guard allows 6 of 8 MB, and the two are not combined.
- Fix: check the VM's stack usage in the import path before parsing, with a reserve for a full-depth parse. Contrived; a test would depend on the stack size, so none is given.

## Verified correct
- Inline vs `--no-inline`, output and error line:column, names from a pool of 7 that collide. Generator: single-return and multi-statement helpers,
  defaults, keywords, unions, loops, try/catch/finally, with, switch, fused map/filter, zip/enumerate unpacking, keyed sorted/min/max.
  Release binary: 119000 programs, 111551 equal and about 7400 skipped (a must-inline compile error, the recursion limit, a timeout). 8 differed: in 6 the recursion limit
  was hit and caught, in 2 an InlineFunction compile error was caught and then hidden by a later throw. All 8 are documented differences.
  ki-asan with `--gc-threshold 1` against release `--no-inline`: 5700 programs, 5293 equal, 1 differed (recursion limit), no sanitizer report.
  The generator leaves out the shapes of C1-C3 and C5, so this says nothing about those.
- Control flow against an independent oracle, the same random program in Kirito (both modes) and in Python: 41800 programs, 41713 equal, 79 timeouts, 8 differences, all C0.
- Constant folding: 20000 random constant expressions equal the same expression over parameters, errors included (int64 wrap, -0.0, subnormals, `**`, `%`).
- Reentrancy (ki-asan, `--gc-threshold 1`): `_lt_`, `_gt_`, `_bool_` and loop bodies that clear the source of keyed sorted/min/max, filter, zip, enumerate.
- Unpacking loops: wrong arity, errors in mid-iteration, nested zip/enumerate/user iterators, starred and single-comma targets.
- Shadowed `map`/`max`, private access from spliced code, StopIteration out of fused loops, annotations and their messages, closures over changing variables.
- Compile-time scaling is linear for list, switch, elif, f-string, locals and `+` chains. Module names, attributes and methods are mildly quadratic (16000 names: 0.55 s).
- Functions inside f-strings serialize and load back, multi-line and nested included.
- Parser, resolver and linter on 500 mutated sources under ki-asan: no crash. The new warnings over all tests, examples and kpm: the ones I read were all deliberate errors in tests.
- Goldens whose names do not contain net/parallel/http/io/system/path/sys, run by me with `--no-inline`: 403 of 413 passed. The other 10, rerun on the current
  binary with their arguments: 8 pass in both modes; spec_arg_flag_value and spec_string_method_error_names differ from their goldens, identically in both modes.
  Both were uncommitted tests of another agent (the first has since been removed); I did not look into them.

## Not covered
32-bit builds, Windows, TSan, the C++ embedding API, `parallel` workers, interactive REPL beyond a short session, serialization beyond functions in f-strings.
