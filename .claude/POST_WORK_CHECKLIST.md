# Post-work checklist

The routine to run **after every change, before declaring it done**. The mechanics live in
`tools/scripts/post_work_check.sh`; this file is the human-readable contract.

## The routine

1. **Write tests for what changed.** Every new feature or fixed bug gets a focused test in the same
   change (CLAUDE.md rule). Prefer many small tests over one big one. **`.ki` tests are the default**
   (CLAUDE.md "Testing Rules"): if the behaviour is reachable from a Kirito program, it MUST be a `.ki`
   test, not a C++ TU — a C++ TU recompiles the whole interpreter and adds nothing a golden doesn't.
   - End-to-end `.ki` behaviour with known output → `tests/scripts/NAME.ki` + `NAME.expected` (a runtime
     error folds in via `try:/catch as e:/io.print(e)`; `io.print(x)` == the C++ `vm.stringify(x)`).
   - Code that *should fail* at compile time → `tests/errors/NAME.ki` + `NAME.experr` (each `.experr` line
     is a required substring of stderr; the script must exit non-zero). Cover the bad path, not just the
     good one.
   - GC-rooting under pressure → a `.ki` golden also registered to run under `--gc-threshold 1` (see the
     soak `foreach` in `tests/CMakeLists.txt`); no C++ `setGcThreshold` driver needed.
   - ONLY when the behaviour genuinely can't be written in Kirito → a `tests/unit/test_*.cpp` (register it
     in `tests/CMakeLists.txt`) with a comment saying why: the C++ embedding/Value API itself, VM knobs
     with no Kirito surface (`setGcThreshold`/`setMaxCallDepth`), GC/arena internals, the parallel
     dispatcher, lexer/parser/resolver classes, `KiritoError`/traceback field inspection, or a same-source
     two-VM-config differential. Such a TU MUST `return RUN_TESTS();` (else `CHECK` failures exit 0 and
     ctest silently passes).
   - **Regression-per-bug.** A fix for a specific bug ships an executable test the bug would have
     failed. Name it after what it covers, not the bug's ID — `spec_dict_iter_after_delete.ki`,
     not `fix_pr47.ki` — so a reader who trips it three years from now sees the *symptom* and can
     read the fixture to understand it. The `r4_`/`r5_`/`r6_`/`r10_`/`r11_` families collect
     these round-by-round; the newer `probe_*` files hold the property-based / doc-as-test /
     conformance flavours. This turns the bug tracker into an executable diary that can never
     silently rot.

2. **Build the variants and run the WHOLE suite — SEQUENTIALLY, in order** (`tools/scripts/post_work_check.sh`).
   The order is the workflow gate, not just a list:

   **SEQUENTIALLY is a memory constraint, not a preference.** Every test TU includes the whole
   header-only interpreter: one compile peaks at ~1.7 GB RSS at `-O3` and ~3.2 GB under asan, so peak
   build RAM is `jobs × that` and scales with CORE COUNT rather than with the box's RAM. A 24-core
   `-j24` wants ~41 GB (release) / ~78 GB (asan); two variants at once want ~82 GB. On the WSL2 dev box
   (24 cores / 47 GB, booted `panic=-1`) that OOMs the kernel and reboots the whole distro — you lose
   the VM, not just the build. The script sizes `-j` from MemAvailable (cap `PW_MAX_JOBS`, default 16;
   `PW_SANITIZER_JOBS` overrides asan/tsan) and **refuses to start** if another instance holds its lock
   or if a stray `cc1plus`/`ninja` is already running. Don't background a second variant to save time,
   and don't run a bare `cmake --build -j$(nproc)` beside it — the script can only budget the jobs it
   knows about.

   The presets cover three axes — the sanitizer axis (none/`-O3`, ASan+UBSan, TSan), the TLS axis (OpenSSL
   on/off) and the word size (64/32-bit) — so **both the OpenSSL-linked paths and the no-OpenSSL fallbacks are sanitized
   by default**. (A `debug` preset, g++ `-O0`, exists for local iteration but is **not** in the gate: its
   only unique value is `-O0`, and its hardened warnings are already carried by the gated presets.)

   1. **`release`** — g++ `-O3` with the **hardened** warnings-as-errors set (incl. `-Wconversion
      -Wshadow -Wreorder -Wunused`), TLS **on**. The build users run (validates
      the real optimized codegen and optimizer-only warnings the `-O1`+instrumented sanitizers do not),
      and the strict warning gate. (binaryDir `build-release`)
   2. **Commit and push to `claude-branch`** — **once `release` is green.** It is the sole non-sanitized
      functional build, so it is the pre-push gate. This is the durability point: push *before* the long
      sanitizer runs so a crash, preemption, or container rollback can never lose the work. (Every commit
      and push goes to `claude-branch` only; see CLAUDE.md and the `enforce_claude_branch` hook.)
   3. **`asan`** — AddressSanitizer + UBSan (`-fno-sanitize-recover=all`), hardened warnings, TLS **on**;
      the memory/UB gate over the OpenSSL + HTTPS/TLS glue (the highest-value surface). Slow. **Fix any
      error it surfaces, then re-run and push the fix.** (binaryDir `build-asan`)
   4. **`asan-notls`** — the SAME ASan+UBSan gate with TLS **off**; sanitizes the no-OpenSSL build (the
      `#else` fallbacks) and proves nothing accidentally hard-depends on OpenSSL. (binaryDir `build-asan-notls`)
   5. **`tsan`** — ThreadSanitizer, hardened warnings, TLS **on**; the data-race + lock-order-inversion
      gate for the `parallel` multiprocessing dispatcher (the only concurrent code — TLS-independent, so
      TLS on merely also compiles the OpenSSL glue under TSan). **Fix any error it surfaces, then re-run
      and push the fix.** (binaryDir `build-tsan`)
   6. **`release32`**, then **`asan32`** — the `release` and `asan` builds for 32-bit x86 Linux, TLS **on**.
      With a 32-bit `size_t`, a size narrowed before its range check is a wrong result or an overflow that no
      64-bit variant can show. ThreadSanitizer does not exist for 32-bit. The first run provisions the
      toolchain and OpenSSL under `.deps/` (`tools/scripts/setup_x86.sh`, `setup_x86_openssl.sh`).
      `asan32` runs with a 64 MB ASan quarantine instead of 256 MB: a 32-bit process has about 3 GB of address
      space, which the default exhausts on the larger goldens. (binaryDirs `build-release32`, `build-asan32`)

   Each variant is a clean reconfigure + build + `ctest`. The suite is **auto-discovered**: unit
   executables register in `tests/CMakeLists.txt`, and the `tests/scripts/` and `tests/errors/` directories are
   globbed, so the routine never enumerates test files and stays correct as tests come and go.

   OpenSSL (libssl-dev) is a prerequisite for release/asan/tsan (all TLS-on); only asan-notls builds
   without it, and the 32-bit variants link the one built for them. LeakSanitizer reports "definitely lost",
   not OpenSSL's "still reachable" globals (freed by `OPENSSL_cleanup`'s atexit handler), so a TLS-linked asan run is clean; if a future OpenSSL genuinely
   leaks or trips TSan on its own internal locking, add a NARROW suppression scoped to libcrypto/libssl
   (external code) rather than dropping TLS from the sanitizers.

   > Disk hygiene: the four 64-bit build dirs together are large (~1.3 GB release + ~12 GB asan + ~12 GB
   > asan-notls + ~9 GB tsan ≈ 34 GB) and have filled a small disk mid-run (`No space left on device`).
   > The routine therefore **deletes each variant's build dir as soon as that variant's tests pass**, so
   > peak footprint is one variant at a time, and keeps its interpreter as `build-bin/ki-<variant>`; a *failed*
   > variant keeps its dir for debugging, and the `/tmp/pw_<v>.*.log` logs are always retained. Pass `--keep-builds` to retain every build dir.

   > Why push right after release? The sanitizers are slow, and this environment has rolled the container
   > back to an earlier commit mid-run before. Pushing the green release state first means the work
   > survives regardless; the sanitizer passes then only ever *add* a fix on top.

3. **Update the documentation — always, in the same change.** The docs must reflect reality:
   - Language, standard library, C++ API or command line: edit the relevant `docs/pages/*.md` (error texts are
     in the exceptions page) and regenerate the site with `python3 docs/build_docs.py`.
   - Anything a user would notice: add it to the section of the next release in `CHANGELOG.md`.
   - Workflow or rules: update `CLAUDE.md`.
   A feature without matching documentation is **not done**.

## Run it

```sh
tools/scripts/post_work_check.sh           # release -> (commit gate) -> asan -> asan-notls -> tsan -> release32 -> asan32
tools/scripts/post_work_check.sh --no-asan # release only (the commit gate), for a fast inner loop
tools/scripts/post_work_check.sh --only asan,asan32   # just these variants, to re-check a fix; not the full gate
```

After `release` passes, the script prints `READY TO PUSH` — that's the cue to commit and push. It then
runs the other five. Exit status is non-zero if any variant fails to build or has a
failing test; a full run is "done" only when it prints `ALL GREEN`.

## Notes

- The Windows builds are not part of the gate. `tools/scripts/build_all.sh` cross-compiles them and
  `tools/scripts/test_release.sh` runs the golden and error suites on them; do both before a release.
- The self-hosted interpreter and the example programs are not part of it either: run
  `tools/scripts/test_selfhost.sh`, `test_examples.sh` and `test_big_projects.sh` with `--ki PATH` when a change
  touches the language or the standard library, and `test_docs_examples.py` when it touches the docs.
- Coverage is not part of it: `tools/scripts/coverage.sh` builds an instrumented `ki` (preset `coverage`) alone,
  runs the golden and error suites through it and lists the interpreter lines no test executes. Run it before a
  release and give each listed line a test or a recorded reason it cannot be reached.
- Before building, the script also compares the error messages in `src/` with the exceptions page
  (`tools/scripts/check_exception_docs.py`, needs python3).
- The codebase is `-Wconversion`-clean; the deliberate native-binding idiom (bound-method lambdas
  whose `vm`/`self` parameters shadow the enclosing `getAttr`/`setup` — same VM by design) is silenced
  with a scoped `#pragma GCC diagnostic ignored "-Wshadow"` in the stdlib glue + runtime type-methods,
  so `-Wshadow` stays active and meaningful in the evaluator/parser/lexer/GC core.
- The optional libFuzzer target (`-DKIRITO_ENABLE_LIBFUZZER=ON`, needs clang) is not part of the gate; build it
  explicitly when a change touches that code path.
