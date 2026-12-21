# infra: test runners, C++ unit tests, GC soak, parallel, fuzzers

All runs used the 2.0.0 `ki` and python3, each under a 2 GB memory cap, with the review directory as the working directory. Nothing
was compiled and cmake was not run, so the CMake runner findings come from reading the code. The shell runners were
run for real against fake interpreters (fake/), inside a copy of the repository layout (fakerepo/) that holds 3
goldens and 2 error cases.
The C++ unit-test review (part 1) was done by a read-only sub-review. I re-checked 6 of its claims against the
source and all 6 held (check.hpp:20-33, test_cppref_deep.cpp:85-90, test_net_primitives.cpp:117-132,
test_resolver.cpp:88-107, test_net_tls.cpp:15, test_parallel_deep.cpp:30/52).

## (a) Bugs, worst first

1. **The error suite passes when the interpreter crashes after printing the right message.**
   - `tests/run_ki_error.cmake` only requires `rc != 0`. A crash leaves rc as a text such as "Segmentation fault",
     which is not `EQUAL 0`, so the case passes. `tools/scripts/test_release.sh` check_error does the same.
   - Measured: the fake `fake/crash_after` runs the real ki and then sends itself SIGSEGV. Against it,
     test_release.sh reports `2 passed` for the 2 error cases.
   - Every one of the 531 error cases exits exactly 1 with the real ki. Fix: require rc == 1. Done in
     new/tests/run_ki_error.cmake and new/tools/scripts/test_release.sh. Verified: crash_after now fails 5/5.
2. **bytecode_stability.sh and test_release.sh do not see a lost or extra final newline, or extra blank lines at
   the end.**
   - Both compare `$(...)` captures, and command substitution strips trailing newlines from both sides.
   - Measured: `fake/notrail` (no final newline, CRLF) and `fake/extrablank` (3 extra `\n`) pass 3/3 and 5/5.
   - The CTest runner (run_ki_script.cmake) compares exactly and is not affected.
   - Fix: write to a file, strip only `\r`, then `cmp`. Done in new/tools/scripts/{bytecode_stability,test_release}.sh.
     Verified: both fakes now fail.
3. **test_selfhost.sh counts any host exit 0 as a pass.**
   - Measured: `test_selfhost.sh --ki fake/silent0 arithmetic errors/abs_non_number` prints
     `2 passed, 0 failed`. The fake prints the right `--version` and otherwise exits 0 without output.
   - run_one.ki prints `PASS NAME`, but nobody reads it. Fix: require that last line. Done in
     new/tools/scripts/test_selfhost.sh. Verified: silent0 now fails 2/2 and the real ki still passes 2/2.
4. **Several runners have no timeout per program, so a hang blocks forever:** bytecode_stability.sh, test_release.sh,
   test_examples.sh, test_big_projects.sh (its kgrad runs).
   - The CTest error cases and most goldens have no TIMEOUT, so the CTest default of 1500 s applies.
   - Fix: `timeout ${KI_TIMEOUT:-300}` in the two scripts above, and TIMEOUT 60 on `error_*` in
     new/tests/CMakeLists.txt. Verified with `KI_TIMEOUT=2` and `fake/hang`.
5. **bytecode_stability.sh exits 0 when it finds no fixtures** (measured on an empty tests/scripts:
   `0 fixtures, 0 diverged`, rc=0). Fixed in the copy.
6. **Exit status is the only check in test_examples.sh, the kgrad entries of test_big_projects.sh and
   test_docs_examples.py.**
   - test_examples.sh with `--ki fake/silent0` gives `12 passed, 0 failed`.
   - The docs runner never compares the ~513 `io.print(...)  # value` comments in docs/pages.
   - Heuristic probe (doccmp.py) on the 345 straight-line lines it could map found 6 differences. All 6 are
     notation (`"0xff"` against `0xff`, `1.414...`), with no wrong value. So today's docs are right, but nothing
     keeps them right.
   - Not fixed: it needs recorded outputs or a `# ->` convention.
7. **`with lock:` ignores a failed release (the interpreter, stdlib_parallel.hpp:291-295).**
   - `LockVal::_exit_` drops `Lock::release()`'s result.
   - The docs (10-stdlib.md parallel: "`l.release()` … throws if it is not held") and Semaphore's `_exit_`, which
     throws through releasePermit, both say it must not pass silently.
   - Reproducer:
     ```
     var l = import("parallel").Lock()
     with l:
         l.release()
     ```
     This runs silently. Expected: `parallel.Lock: release of an unlocked lock`.
   - A worse case: if another worker acquired the lock in between, `_exit_` releases *their* lock.
   - Fix: `if (!lk(vm, self).release()) throw KiritoError("parallel.Lock: release of an unlocked lock");`
   - Test: new/tests/scripts/parallel_lock_with_exit_reports_unheld_release.ki. **It fails today, by design.**
8. **Native bound methods silently ignore extra positional arguments.** Module functions reject them.
   - `"a".upper(1)` gives `A`. `parallel.Lock().release(1, 2)`, `Event.wait(0, 9)` and `Queue.get(True, 0, 1)`
     all run.
   - By contrast `parallel.cpucount(1)` gives `cpucount() takes at most 0 positional argument(s) but 1 given`.
   - The arity check is in m.fn and missing from makeMethod. This crosses every type's methods, so the types
     reviewer may report it as well. Proposed: makeMethod checks `a.size() <= params.size()` with the same message.
9. **A worker's parse error has no file and no line.**
   - When the spawned function's file no longer parses, join throws
     `parallel: worker thrown: expected a type name after ':'`, which does not say which file or where.
   - Pinned (as-is) in parallel_spawn_source_changed_or_gone.expected. Change that line when it is fixed.
10. **Hand-written name lists in tests/CMakeLists.txt skip silently.** This covers the soak list, the
    `_noinl` traceback list and the TIMEOUT list.
    - Each uses `if(EXISTS …)` or `if(TEST …)`, so renaming a golden silently drops its gc1 / noinl / timeout
      variant. All names exist today (checked).
    - Fix: FATAL_ERROR, in new/tests/CMakeLists.txt.
11. **`test_net_tls` compiles to `int main(){return 0;}` without TLS, so asan-notls reports it as PASSED.**
    Use `SKIP_RETURN_CODE 77` and `return 77`.
12. **Fuzzers (see c).**
    - `fuzz_libfuzzer.cpp` returns 1 "to let libFuzzer treat it as a crash". libFuzzer reserves return values other
      than 0 and -1; it does not document 1 as a crash. Use `__builtin_trap()` or `abort()`.
    - Both fuzzers treat any non-`KiritoError` `std::exception` as a bug. An uncaught user `throw 5` is a
      `KiritoThrow`, which is not a KiritoError (exceptions.hpp:30/57). So a valid program that throws reports a
      false bug. Catch `KiritoThrow`.
    - The comment says to save reproducers under `tools/tests/errors/`. The real directory is `tests/errors/`.

## (b) Wrong or useless existing assertions (fix in brief)

- `CHECK_THROWS` (check.hpp:20-33) catches `...`, about 230 uses. So do the local `throws()` helpers in
  test_r5_internals:37, test_r6_internals:49, test_zlib:15 and test_hardening:13. A typo in the snippet passes as
  "threw". Add `CHECK_THROWS_MSG(expr, needle)` on `KiritoError::what()` and convert the commented ones first
  (test_r7_embed_api.cpp:185,220,224).
- test_cppref_deep.cpp:85-90: `terminated` is set on both paths, so the CHECK is vacuous. Check that it threw the
  depth error or returned true.
- test_net_primitives.cpp:117-132: the IPv6 block turns any failure into "skip" and accepts it. Skip only when
  `bind` fails.
- test_resolver.cpp:88-107: only "did not throw". Check `counter` == 42 and `injected + 1` == 43.
- test_audit_v112.cpp:27-33: `errLine` gives 0 both for "no error" and for "foreign exception".
- test_parallel_deep.cpp:30: `assert True` after a dump round-trip. Check that it is the same object (use it
  across a worker).
- test_parallel_deep.cpp:52: "Barrier.reset re-arm" uses Barrier(1), which never blocks. Covered properly now by
  `both parties meet after a break` in the new golden.
- test_parallel.cpp:121-150: worker throw and recursion guard accept any error. Check for "kaboom" and for the depth
  message.
- test_net.cpp:500-510 and test_net_tls.cpp:594-611: the timeout tests pass even with the timeout ignored, because
  the server closes anyway. Assert elapsed time below the server's stall.
- test_parallel_edge.cpp:74: "get timeout throws" does not check that it waited.
- test_time.cpp:41: "real sleep" checks only that it returns None.
- test_parallel_deadlock.cpp:17-62: `shutdown()` races the thread that is supposed to be blocked (no handshake), so
  the "wakes a blocked waiter" path is not reliably the one tested. Wait on `nwaiting()` or a flag first.
- tests/kpm_integration.py: 34 negative checks (`not os.path.exists`) only mean something after the preceding
  positive check. They do today, but a fake ki that does nothing passes "remove deleted dir".
- parallel_spawn_edited_file.ki prints only `True` for the "has changed" message. Weak but correct.

## (c) Coverage table

**parallel** (docs 10-stdlib.md#parallel; source stdlib_parallel.hpp, dispatcher.hpp). "new" means
new/tests/scripts/parallel_primitives_edge_cases.ki (P), parallel_spawn_source_changed_or_gone.ki (S) or
parallel_lock_with_exit_reports_unheld_release.ki (L).

| API | success | failure | edges |
|---|---|---|---|
| Queue(maxsize) | checked | gap → P (-1, Float, Bool, 2 args) | gap → P (2**62) |
| put / putnowait | checked | weak → P (missing item, full + nowait / timeout / block False, closed) | P (keyword item) |
| get / getnowait | checked | weak → P (empty, closed + drained) | P (timeout 0, -0.0, 1e-300, NaN, -inf, -1, Bool, String; block False ignores timeout) |
| qsize/empty/full/close | checked | – | P (close twice, unbounded never full) |
| _setstate_ | via dump | gap → P (unknown id, String) | P (object usable after a failed rebind) |
| Lock acquire/release/locked | checked | weak → P (release unlocked, reentrant with block False and timeout) | P (worker times out; worker releases main's lock) |
| Lock with | checked | **bug → L** | – |
| Semaphore | checked | gap → P (-1, 2**63-1 release) | P (over-release raises count) |
| Event | checked | – | P (set twice, wait 0) |
| Barrier | checked | weak → P (0, missing, timeout breaks) | P (reuse after a break with 2 parties; reset does not undo abort) |
| spawn | checked | weak → P (none, non-function, builtin, bad kw, missing arg) / S (function gone, file unparsable, file removed) | P (cyclic argument, keyword) |
| Task.join/done | checked | P (join twice re-throws, Task not serializable) | – |
| cpucount | checked | P (extra arg) | – |
| no dispatcher | – | gap → new/tests/unit/test_parallel_without_dispatcher.cpp (C++, not compiled) | – |

Unreachable from a program (verified by reading the code):
- `uninitialized queue/lock/event/semaphore/barrier`: the deserializer always runs `_setstate_`, and a failed one
  discards the object.
- `<*>: timed out` and `unexpected wait result`: no caller passes TimedOut to throwWait. Queue maps TimedOut itself;
  Lock, Semaphore and Event return False; Barrier returns Broken.
- `could not load '<*>'`: evalIn throws first.
- `no OS randomness`, `could not start a worker thread`.
- `the dispatcher is shutting down`: needs a spawn racing teardown.
- `invalid task handle`: a Task cannot be forged or serialized.

These should go on check_exception_docs' ALLOWED or the UNREACHABLE list.

**GC soak** (`--gc-threshold 1`, tests/CMakeLists.txt). Today: 19 named goldens + 17 parallel ones.

I ran 30 more lazy-iterator, generator, sort, dunder and serializer goldens at threshold 1. All passed, with no
diverging output:

probe_gc_stress, spec_lazy, spec_generators, spec_iter_mutation, spec_v1161_iter, verify_itertools,
spec_tensor_stack_lazy_source, spec_sort_{changes_own_list,inconsistent_comparison,matches_insertion_sort},
setstate_members_in_cycles, serialize_getstate_mutates_container, spec_serialization, unit_dump,
spec_iter_returns_native_object, spec_dict_set_match_a_model, cov_containers_dunders,
spec_unpack_infinite_iterator, itertools_islice_eats_one_element, spec_finally_control, spec_copy_unserializable,
unit_with, labx_dunders, probe_dunders, spec_bool_dunder, gc_worker_thrown_value_rooted (1 s),
gc_worker_result_rooted (22 s), spec_gc_adversarial (16 s, left out as slow).

They are added in the copy of CMakeLists.txt together with the 2 new parallel goldens. spec_gc_generational and
spec_lazy_iter_returns_nested_combinator exceed 55 s at threshold 1; the second takes 0.28 s normally, so the
soak is 200× slower. Missing still:
- most of the suite never runs at threshold 1 (about 650 goldens);
- `gcWriteBarrier` from a native type (C++ gap, see below).

**Runners**

| script | exit code | exact output | timeout | empty set | skips |
|---|---|---|---|---|---|
| run_ki_script.cmake | checked | checked | CTest 1500 s default | n/a | .ki without .expected skipped (all 36 such files are imported by another golden; checked) |
| run_ki_error.cmake | weak → fixed (rc==1) | substrings | gap → TIMEOUT 60 | empty .experr would pass (none today) | errors/lib_default_error.ki is a helper (checked) |
| test_release.sh | weak → fixed | weak → fixed | gap → fixed | checked | unit_sys_binary skipped for .exe |
| bytecode_stability.sh | checked | weak → fixed | gap → fixed | gap → fixed | – |
| test_selfhost.sh | weak → fixed | exact (inside harness.ki) | checked | checked | EXCLUDED list (+ anything importing parallel) |
| test_examples.sh | only check | gap | gap | n/a | hard-coded list; examples/deep_learning, http_client not run |
| test_big_projects.sh | checked | golden projects checked; kgrad and python harnesses rely on their own exit | gap | n/a | selfhost opt-in |
| test_docs_examples.py | only check | gap (513 documented outputs) | 30 s (aborts the whole run on TimeoutExpired) | checked | `<!--norun-->` (40 of 292); no regex mis-span today |
| check_exception_docs.py | static | – | – | self_check minimums | low-letter thrown patterns (`sign<*>`, `<*> failed: <*>`) match broadly |
| kpm_integration.py | checked (aborts loudly on first exception) | per check | 60 s per call, last probe has none | – | – |
| install_integration.py | checked | – | the installed `ki --version` and `kpm help` calls have none | – | x64 and x86 assets are the same file, so architecture selection is untested |

**C++ embedding API** (from the sub-review): see (d). The exercised parts are Value accessors and wrong types,
empty Value, containers, operators, try*V, stale and ABA handles, RootScope, pushTemp, pushAuxRoots, PinnedHandle
(copy/move/self-assign/reset/GC), NativeClass slots, install, makeMethod keyword errors, registerDeserializer
overwrite and isolation, registerSourceModule, KiritoThrow.value, e.span and e.file, setMaxCallDepth,
setMaxStackBytes, setInliningEnabled, runRepl, evalIn, setArgs, and the dispatcher primitives.

**Unit tests that should be .ki** (CLAUDE.md), worst first. Each would save about 1.7 GB × compile time:
- test_audit_v1151 (~95%), test_audit_fixes (~97%);
- test_parallel, test_parallel_deep, test_parallel_edge, test_parallel_random (≈100%; ki already runs under a dispatcher);
- test_kpm, test_net_primitives (100%);
- test_eval_arith, test_eval_vars, test_stdlib, test_time, test_sys, test_io, test_io_path_deep, test_path (≈100%);
  test_stdlib's "no filesystem writes in goldens" reason is out of date, since 71 goldens write files;
- test_r5_internals and test_r6_internals (~50%), test_adversarial, test_hardening and test_hardening2 (~90%),
  test_audit_1141 and test_audit_hardening (GC soaks map to `--gc-threshold 1`).

**Fuzzers.**
- `fuzz_eval` uses a fixed seed (mt19937 12345) and about 14k programs: random expressions, prefix truncations,
  byte soup, statement templates and class templates, at GC threshold 64 and depth 200.
- Its oracle is only "no crash and no non-KiritoError exception". It compares no results, against no model, and
  does not compare `--no-inline` with inlining on or threshold 1 with the default.
- The grammar has no loops over generators, no closures over loops, no strings beyond templates, and no imports
  beyond a fixed handful.
- `fuzz_libfuzzer` has no corpus or dictionary in the tree and is opt-in only.
- Fuzz-like goldens (probe_parallel_fuzz, serialize_random_graphs and similar) carry their own seeds; reviewed only
  by name, so that part is not covered by this review.

## (d) Left untested, and why

- **C++ API gaps:**
  - `gcWriteBarrier` from a native type storing a young handle into an old object. This is the most important one,
    and I did not write it: it needs the generational internals.
  - `AuxRoots<N>`, `popAuxRootsTo`, `Value::adopting`, `CallGuard`/`callDepth`.
  - C++-side `KiritoError::traceback`, `formatTraceback`, `lastTraceback`.
  - Dispatcher setters forwarded to workers; spawnTask/joinTask from C++ (including joining twice);
    `shutdown()` while a worker computes.
  - Value or PinnedHandle outliving its VM, or used across VMs; `install<T>()` twice; deserializing an unregistered
    type name; nested GcPauseScope.
  - All C++, and not written for lack of time and compile ability.
- **Not run at all:**
  - test_docs_examples.py, run_ki_script.cmake and run_ki_error.cmake (cmake and the full docs run are outside the
    rules); I read them instead.
  - test_big_projects.sh and the python harnesses (they start servers), and install_integration.py.
  - kpm_integration.py ran only against fakes. It aborts loudly at its first missing `.kpm.json`.
- `parallel: the dispatcher is shutting down` needs a deterministic spawn-during-teardown hook. There is none.
- Windows: the new parallel goldens use `path.gettempdir()` and replace the module path in the message. Whether the
  worker reports the same path spelling on Windows is unverified.

## Files

- new/tests/scripts/parallel_primitives_edge_cases.{ki,expected}: passes normally, with `--no-inline` and with
  `--gc-threshold 1` (identical output).
- new/tests/scripts/parallel_spawn_source_changed_or_gone.{ki,expected}: passes in all three modes.
- new/tests/scripts/parallel_lock_with_exit_reports_unheld_release.{ki,expected}: **fails until bug 7 is fixed.**
- new/tests/unit/test_parallel_without_dispatcher.cpp: not compiled; needs a `kirito_test(...)` line.
- new/tests/run_ki_error.cmake, new/tests/CMakeLists.txt (soak additions, loud lists, error TIMEOUT), and
  new/tools/scripts/{bytecode_stability,test_release,test_selfhost}.sh: fixed copies. The shell ones are verified
  against the fakes in fake/.
