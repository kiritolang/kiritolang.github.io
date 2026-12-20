# Audit a-api: parallel/dispatcher, C++ embedding API, platform layers, test quality
Binaries: scratchpad/bin/ki-release, ki-asan (HEAD e1a2f3a); own embedding programs emb/e1.cpp, e3.cpp (ASan+UBSan), emb/tsan.cpp (TSan);
Windows: dist/ki-windows-x86.exe (2.0.0) under wine. Regression tests: tests/. Validated fixes for everything marked (F): fixes.diff (applies to HEAD
with `patch -d src -p1`; new file src/kirito/thread_compat.hpp). On the current tree two hunks of value.hpp (#6, #11) are rejected: they are the empty-Value
fix that is already there; everything else applies. All 13 .ki goldens in tests/ fail on the current binary and pass with the diff;
TSan is clean with the diff; 547 goldens: no regression (the failures also fail on the unpatched binary, unit_crypto needs a TLS build).

## Findings
| id | sev | where | what |
|---|---|---|---|
| A1 (F) | HIGH | vm.hpp:456 KiritoVM::stringify | heap-use-after-free: the argument is not rooted while `_str_` runs. 4 callers hit it: uncaught `throw [P(), P()]` (runtime.hpp:4430), a value thrown in a worker (dispatcher.hpp:761), a REPL result (main.cpp), the documented embedder pattern `vm.stringify(t.value)` / `vm.stringify(vm.runSource(..))`. Release, default GC: `dangling handle` replaces the real error. Fix: RootScope in stringify. Tests: gc_worker_thrown_value_rooted, gc_uncaught_value_rooted.experr |
| A2 (F) | HIGH | dispatcher.hpp:752 | a worker's return value is unrooted during dumpfmt::write; a class with an allocating `_getstate_` makes a correct join() throw `dangling handle`. Also any embedder `dumpfmt::write(vm, freshHandle)` as the docs show. Existing golden r8_parallel fails under --gc-threshold 1 for this reason. Fix: rs.add(result) and roots.add(root) in serde::flatten. Test: gc_worker_result_rooted |
| A3 (F) | HIGH | stdlib_serde.hpp flatten, List case | heap-use-after-free: iterates `elems` live while `visit` runs a user `_getstate_`; if that changes the list, the iterator dangles (p/gs.ki, ASan). Fix: rooted snapshot |
| A4 (F) | HIGH | proc_compat.hpp:247 | two workers calling sys.createprocess at once deadlock forever: pipes are not close-on-exec, so each child inherits the other's stdin write end and never sees EOF (p/e2.ki: 3 of 3 runs hang; /proc shows the crossed pipes). Fix: pipe2(O_CLOEXEC). Windows has the same shape (bInheritHandles=TRUE with inheritable ends): SUSPECTED, needs PROC_THREAD_ATTRIBUTE_HANDLE_LIST. Test: sys_createprocess_concurrent |
| A5 (F) | HIGH | net_compat.hpp:170 connectWithTimeout | any connect with a timeout (every HTTP request has one) aborts the process when the socket fd >= 1024: FD_SET overflow (`bit out of range 0 - FD_SETSIZE`, rc 134; without _FORTIFY_SOURCE a stack overwrite). Fix: poll(). Test: net_connect_many_files |
| A6 (F) | HIGH | dispatcher.hpp:593 | deep recursion (or a deep result) in a worker is a SIGSEGV under `ulimit -s unlimited`, because glibc then gives threads 2 MB while the guard allows 6 MB; macOS (512 KB) and musl (128 KB) likewise by documentation. The main thread is fine. Fix: thread_compat.hpp, at least 8 MB. Test: parallel_worker_deep_recursion_stack |
| A7 (F) | MED | dispatcher.hpp:48 waitDuration | timeouts above 292 years, including Float("inf"), overflow wait_for and time out at once: `q.get(timeout = Float("inf"))` -> "get from an empty queue". All five primitives. Fix: clamp. Test: parallel_timeout_huge |
| A8 (F) | MED | dispatcher.hpp:260 Barrier | one `brokenGen_` for all rounds: two resets (or a reset and a timeout) before a waiter wakes, and it returns an index as if all parties had met (50 of 50). Fix: per-round state. Also abort left nwaiting() stale. Test: parallel_barrier_reset_twice |
| A9 (F) | MED | dispatcher.hpp:148 Lock | owner is std::thread::id, which the OS reuses: a worker that never held the lock gets "already held by this worker" instead of False or waiting. Fix: never-reused token. Test: parallel_lock_owner_is_worker |
| A10 (F) | MED | dispatcher.hpp:728 runWorker | the worker loads a module file without its module name, so its classes lose the `mod:` qualifier. If main has a same-named class, `spawn(shapes.make).join()` returns an instance of main's class. Direct call and Queue.put are right. Test: parallel_class_identity |
| A11 (F) | MED | dispatcher.hpp:733 | the function is found by line:col in the file as it is *now*: if the file was edited after loading, another function runs silently ("paid 5" for refund; p/ed/main.ki). Fix: compare FunctionExpr::source, throw |
| A12 (F) | MED | dispatcher.hpp tasks_ | a finished task nobody joins keeps its thread: 8 MB of address space each. 32-bit stops after ~500 spawns for good ("could not start a worker thread"; ki-release32 and ulimit -v 4 GB). Fix: spawn joins finished threads. Test: parallel_unjoined_tasks_release_threads |
| A13 (F) | MED | proc_compat.hpp run | `timeout` does not cover a background child holding the pipes: shell("sleep 3 & echo hi", timeout = 1) takes 3 s and succeeds. The docs promise that the program and those it started are killed. A grandchild that leaves the process group (setsid) is still not covered. Test: sys_timeout_covers_background_child |
| A14 (F) | MED | value.hpp | Integer/Float/String cannot be passed to List::push, Set::add/contains, Dict::set (ambiguous `Value(vm, x)`, hard compile error), nor `n.compare(5)`. Fix: one constructor overload. Test: value_wrapper_overloads.cpp |
| A15 (F) | MED | value.hpp:614 List::contains | heap-use-after-free when `_eq_` changes the list (embedding API). Fix: delegate to the protocol slot, which snapshots. Same test |
| A16 | MED | net_compat.hpp:176, Windows | a refused connect waits for the whole timeout and reports 10060 (timed out): Winsock signals it in exceptfds. Seen under wine. Fix in the diff, NOT compiled for Windows |
| A17 | MED | main.cpp:262, stdlib_io.hpp:67, stdlib_dump.hpp:228/234, stdlib_serialize.hpp:258/264, dispatcher.hpp:697, Windows | streams are opened from a narrow UTF-8 string, which the CRT reads in the ANSI code page: a script with a non-ASCII name cannot be opened; io.open/dump.save create mojibake names that path.isfile and path.listdir do not find. Seen under wine with 2.0.0. Fix: open through std::filesystem::path (not in the diff) |
| A18 (F) | LOW | dispatcher.hpp:242 | Semaphore(9223372036854775807).release(): signed overflow (UBSan), then the semaphore is stuck. Test: parallel_semaphore_permit_limit |
| A19 (F) | LOW | proc_compat.hpp:247 | createprocess failing with EMFILE leaks the pipes it opened (5 free fds become 1). Test: sys_createprocess_fd_exhaustion |
| A20 (F) | LOW | net setTimeout / proc waitMs | settimeout(1e-7) becomes 0 = no limit and blocks forever; settimeout(1e30) -> "Invalid argument"; on Windows createprocess(timeout = 4294968.0) times out at once (seen under wine) |
| A21 (F) | LOW | value.hpp | Value(vm, 18446744073709551615ull) is -1 silently. Empty Value: null dereference in str() and operators (already fixed in the working tree) |
| A22 | LOW | dispatcher registries | Queue/Lock/... live until the dispatcher ends (~0.95 KB each, 600k queues = 570 MB). By design (an id may be in a blob), but undocumented |
| A23 | LOW | Queue `_setstate_` | ids start at 1 in every process, so a Queue loaded from a file written by another run binds to an unrelated queue (p/d1.ki prints "rebound to: unrelated"). Fix: a random per-dispatcher nonce in the state |
| A24 | LOW | docs 10-stdlib "Avoiding deadlock" | "a blocked worker cannot keep the process alive" is false for a worker that catches the error and retries (p/x1.ki). Also Barrier.abort() reports "dispatcher shut down" |
| A25 | LOW | createprocess children | inherit every open file and socket of the process (no CLOEXEC on sockets and files; p/fdl.ki): a background child keeps a listening port busy |

## Test quality
- T1 MED spec_net_tls.ki: prints `OK net_tls` on five skip paths, among them "the server never came up" and "harness not found"; a broken TLS setup passes.
- T2 MED probe_http_client_abuse.ki cases 2, 3, 5, 6: the flag is True in both try and catch; only a crash can fail them.
- T3 MED bytecode_stability.sh pipes into `tr` and drops the exit code: an interpreter that always exits 3 gets "0 diverged" (run).
- T4 LOW `exit "$count"` wraps at 256 (bytecode_stability.sh, test_examples.sh, test_big_projects.sh, test_docs_examples.py): 256 or 512 failures of 547 report success.
- T5 LOW tests/CMakeLists.txt: the errors/*.ki glob lacks CONFIGURE_DEPENDS, so a new error test is not registered until a reconfigure.
- T6 LOW post_work_check.sh summary greps /tmp logs of earlier runs: a variant that failed to build prints the previous "100% tests passed" (exit code and last line are right).
- T7 MED no parallel golden runs under --gc-threshold 1; r8_parallel fails there today (A2). Add the parallel goldens to the soak list.
- T8 LOW asserts with `or True` / `|| true`: spec_audit_hardening.ki:43, spec_serialization.ki:129 and 136, verify_collections.ki:46, test_adversarial.cpp:145.
- T9 LOW test_big_projects.sh counts a missing .expected as a skip, and prints "exit 0" for a failed golden ($? after `!`). tests/lang/main.ki is used by nothing. parallel_util.hpp writes fixed names ki_parallel_test_N.ki in the shared temp directory, so two suites at once overwrite each other.
- Without any test: setMaxStackBytes, C++ LazyIterator/lazyIterate/streamIterate, RootScope::addAll, packArgs, timeouts near the clock limit, concurrent createprocess.

## Verified correct
TSan, 0 reports: worker pool with bounded queue, lock, semaphore, barrier, event, setenv/getenv; nested spawn; 4 dispatchers on 4 threads using all 36 modules;
shutdown() from another thread while the main VM and workers block or spawn (10 timings), VM usable afterwards.
Recursion guard in workers at 8 MB; defaults and keyword arguments; nested-function rule; shared references and cycles through Queue and join; join idempotent;
NaN/negative/non-number timeouts; rebind errors; lock released when the holder throws; put/get on full, empty, closed queues; fork-bomb guard; unserializable results.
Embedding under ASan with threshold 1: RootScope/PinnedHandle, two VMs on one thread with `_hash_`/`_eq_` keys, VM reuse after 550 errors (no root or depth
leak), re-entrant runSource, iterate()/lazyIterate() with fresh elements in every consumer, throwing hash/equals/str/next, std::exception and bad_alloc from natives,
KiritoThrow(instance) caught by type across an allocating finally, deserializers that throw or return a wrong type, runRepl after errors, evalIn with an own
scope, overriding `len`/`range` after compilation, spawnTask with bad input. 521 of 522 error cases pass under ki-asan --gc-threshold 1 (deep_stringify only ran out of
time); 41 of 42 parallel golden runs at thresholds 1 and 64 pass (r8_parallel: A2). Every listed soak/traceback/timeout name in CMakeLists exists; every .ki/.expected/.experr has its partner.
Refuted: a native class losing a stored handle without gcWriteBarrier, PinnedHandle outliving the VM, embedder modules missing in workers: documented duties in the current docs.

## Not covered
Windows code was run only under wine for A16, A17, A20; the Windows part of fixes.diff is not compiled. macOS and musl by reading only. A4 on Windows not reproduced.
fixes.diff was not run through the full gate, and it is against HEAD, not the edited working tree. Big-O: only primitive creation and spawn were measured.
