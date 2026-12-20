# Bonus 07 — Performance reference

Measured wall-clock timings for a broad micro-benchmark suite across four runtimes:
**Kirito 2.0.0**, **Kirito 1.17.1**, **Lua 5.1**, and **Python 3**. These are the raw timer results —
**mean ± sample standard deviation over 10 runs** — for one fixed amount of work per workload. Every
runtime runs the *same* algorithm with the *same* iteration counts.

**Methodology.** Each row runs a single self-contained workload (fixed iteration counts) and times it:
Kirito with `time.monotonic()`, Python with `time.perf_counter()` (both wall clock), Lua with
`os.clock()` (CPU time — effectively equal here since the workloads are single-threaded and
CPU-bound). Each cell is the mean ± stddev of 10 runs on one reference machine; absolute numbers are
hardware-dependent, so read them as *ratios between workloads*, not as portable constants. The exact
workloads live in `tests/bench/xlang/bench.{ki,py,lua}` and `tests/bench/churn_bench.ki`, and are
reproducible with `tests/bench/xlang_compare.py --markdown` and `tests/bench/churn_compare.py`.

<!--norun-->
## General workloads

All times in milliseconds (mean ± stddev, 10 runs).

| category | workload | Kirito 2.0.0 | Kirito 1.17.1 | Lua 5.1 | Python 3 |
|---|---|---|---|---|---|
| recursion | `fib(30)` | 321.7 ± 6.89 | 416.9 ± 7.17 | 45.56 ± 0.46 | 63.29 ± 0.46 |
| recursion | `ackermann(3,6)` | 40.50 ± 0.46 | 46.94 ± 0.52 | 3.31 ± 0.12 | 19.34 ± 0.76 |
| loops | `sum_loop` | 140.3 ± 3.45 | 193.2 ± 1.84 | 13.08 ± 0.03 | 46.06 ± 0.24 |
| loops | `float_loop` | 255.4 ± 0.58 | 341.0 ± 5.85 | 16.67 ± 0.26 | 60.08 ± 0.95 |
| loops | `nested_loop` | 48.73 ± 1.15 | 66.51 ± 0.54 | 4.24 ± 0.08 | 16.59 ± 0.26 |
| loops | `collatz` | 455.8 ± 14.49 | 478.7 ± 12.78 | 77.50 ± 0.19 | 105.6 ± 1.65 |
| loops | `gcd_loop` | 184.5 ± 2.21 | 196.2 ± 1.28 | 22.73 ± 0.41 | 39.65 ± 0.54 |
| algorithms | `sieve` | 643.7 ± 7.42 | 724.3 ± 2.55 | 58.68 ± 1.83 | 112.1 ± 6.83 |
| algorithms | `quicksort` | 1295 ± 21.58 | 1298 ± 8.75 | 419.0 ± 2.32 | 194.3 ± 2.08 |
| algorithms | `matmul_manual` | 333.4 ± 9.74 | 384.4 ± 2.25 | 43.17 ± 0.23 | 83.05 ± 1.11 |
| lists | `list_build` | 462.9 ± 4.21 | 462.9 ± 1.22 | 54.33 ± 2.89 | 40.43 ± 0.14 |
| lists | `list_sum` | 728.8 ± 7.25 | 923.4 ± 6.25 | 139.0 ± 0.47 | 312.1 ± 57.83 |
| lists | `list_sort` | 915.9 ± 12.71 | 935.5 ± 8.41 | 216.3 ± 1.74 | 253.2 ± 8.24 |
| dicts/sets | `dict_build` | 207.3 ± 4.07 | 259.5 ± 0.67 | 57.87 ± 0.12 | 74.08 ± 0.72 |
| dicts/sets | `dict_lookup_int` | 150.4 ± 0.62 | 189.8 ± 1.64 | 15.81 ± 0.03 | 59.03 ± 0.82 |
| dicts/sets | `dict_lookup_str` | 348.8 ± 2.06 | 385.2 ± 9.04 | 212.8 ± 18.05 | 146.1 ± 0.91 |
| dicts/sets | `set_ops` | 391.0 ± 3.97 | 440.2 ± 5.05 | 34.23 ± 0.11 | 77.75 ± 0.60 |
| strings | `str_concat` | 141.2 ± 2.74 | 153.0 ± 1.14 | 33.88 ± 0.23 | 21.84 ± 0.24 |
| strings | `str_split_join` | 93.66 ± 0.65 | 94.57 ± 0.98 | 99.65 ± 0.63 | 17.89 ± 0.10 |
| strings | `str_search` | 62.04 ± 0.50 | 61.60 ± 0.49 | 83.63 ± 0.21 | 6.34 ± 0.10 |
| OO | `method_call` | 142.6 ± 10.26 | 204.8 ± 2.18 | 20.91 ± 0.18 | 29.79 ± 0.57 |
| OO | `attr_rw` | 92.62 ± 1.52 | 102.3 ± 0.61 | 13.59 ± 0.18 | 23.60 ± 0.42 |
| OO | `object_create` | 169.8 ± 1.70 | 185.9 ± 0.88 | 31.45 ± 0.18 | 34.66 ± 0.46 |
| OO | `poly_dispatch` | 73.58 ± 1.01 | 112.5 ± 1.44 | 10.92 ± 0.16 | 16.12 ± 0.17 |
| functional | `map_filter` | 54.41 ± 0.58 | 734.6 ± 2.08 | 5.95 ± 0.21 | 12.88 ± 0.57 |
| functional | `zip_loop` | 22.26 ± 0.36 | 969.4 ± 13.28 | 4.12 ± 0.11 | 9.74 ± 0.37 |
| functional | `enumerate_loop` | 23.56 ± 0.17 | 295.1 ± 3.67 | 5.13 ± 0.15 | 10.80 ± 0.23 |
| functional | `min_key` | 15.48 ± 0.23 | 42.72 ± 1.29 | 6.50 ± 0.05 | 8.57 ± 0.14 |

`map_filter`, `zip_loop` and `enumerate_loop` improved most because iterating lazily over a container took
time quadratic in its length in 1.17.1; it is linear now. Their ratio therefore grows with the size of the
input (here 1000 to 2000 items). Across all 32 workloads of this and the next table, 2.0.0 is 1.60 times
faster than 1.17.1 (geometric mean).

## Class scaling (fixed attribute/method access, N members)

Access cost is O(1) in every runtime — flat from 1000 to 10000 members.

| workload | N | Kirito 2.0.0 | Kirito 1.17.1 | Lua 5.1 | Python 3 |
|---|---|---|---|---|---|
| `class_attr` (400k reads) | 1000 | 53.93 ± 0.46 | 68.22 ± 0.86 | 8.70 ± 0.61 | 30.66 ± 1.35 |
| `class_attr` (400k reads) | 10000 | 56.35 ± 0.29 | 70.82 ± 0.36 | 12.17 ± 0.48 | 33.64 ± 1.71 |
| `class_method` (400k calls) | 1000 | 130.2 ± 0.87 | 203.7 ± 1.23 | 21.60 ± 10.08 | 45.66 ± 1.17 |
| `class_method` (400k calls) | 10000 | 135.3 ± 0.37 | 212.3 ± 5.17 | 19.65 ± 0.17 | 49.43 ± 2.32 |

## Numeric / stdlib workloads (Kirito only)

These exercise Kirito-native features (tensors, the regex engine, primality) with no direct Python/Lua
equivalent, so only the two Kirito versions are shown (default GC cadence).

| workload | Kirito 2.0.0 | Kirito 1.17.1 |
|---|---|---|
| `tensor_add` (20k elems, ×800) | 65.48 ± 0.89 | 92.36 ± 2.74 |
| `tensor_sum` (20k elems, ×2000) | 23.98 ± 0.32 | 24.53 ± 0.33 |
| `tensor_slice` (100×100, ×1500) | 46.49 ± 3.78 | 181.1 ± 4.84 |
| `tensor_matmul` (64×64, ×150) | 6.77 ± 1.00 | 8.31 ± 0.95 |
| `tensor_solve` (64×64, one right-hand side, ×300) | 8.88 ± 0.24 | 22.80 ± 0.27 |
| `regex_match` (one-shot, ×30000) | 75.62 ± 2.86 | 81.84 ± 1.86 |
| `isprime` (2‥199, ×20) | 0.47 ± 0.02 | 0.52 ± 0.01 |

## Compile-time optimizations

These are transparent — they change **speed, not results** — so they need no code changes on your part.

- **Cheap calls.** A function call reuses a pooled operand-stack buffer (no per-call allocation), pushes
  interned chunk-name indices instead of copying strings, and reads its compiled body straight off the
  AST node (no per-call cache lookup). Every call — recursion, a `map`/`filter` callback, a method —
  benefits.
- **Function inlining.** A single-`return` lambda — called directly (`(Function(x): return …)(a)`),
  passed as a `map`/`filter` callback, or bound to an immutable local helper (`var sq = Function(x):
  return x * x` then `sq(i)`) — is compiled straight into the caller, with no call frame or scope
  allocation. It may read its own parameters, globals, and **variables it captures** from an enclosing
  scope (those are read in place at the call site, so a closure over a changing variable stays correct).
  Inlining is hygienic — the inlined body never sees the caller's *other* locals and its parameters
  never leak out — so a program's results are identical to a normal call. One visible consequence: an
  inlined call does not appear as its own frame in a traceback (including `sys.traceback()`); use
  `--no-inline` when you need every call to show a frame.
  - **`InlineFunction` — an explicit inline you can rely on.** Automatic `Function` inlining above is
    *transparent*: the compiler decides, and whether it happens changes speed, not results. `InlineFunction`
    is the opposite in one respect — it is an **assertion by you** that a call inlines, and unlike the
    transparent optimization it **can fail at compile time**: if the call cannot be inlined (it is
    recursive, a bare literal used as a value, a class method, or its body defines a class or a
    nested function) that is a loud compile error, not a silent normal call. Defaults, keyword arguments, type
    annotations, and multi-statement bodies (loops, `try`, `with`, `switch`) are all supported. Same runtime behaviour
    as `Function` when it inlines (annotation checks included, via the same predicate); the
    difference is the guarantee. See the [language guide](02-language-guide.md#functions). `--no-inline`
    demotes every `InlineFunction` back to a plain `Function` (guarantee and restrictions both lifted).
- **Combinator fusion.** A `for x in map(f, xs):` or `for x in filter(p, xs):` loop whose callback is an
  inline-eligible lambda literal is fused into a single loop that inlines the callback per element — no
  intermediate `map`/`filter` view and no per-element call. Laziness/semantics are unchanged; a shadowed
  builtin or a non-literal callback keeps the ordinary (lazy) path.
- **Keyed `sorted`, `min`, `max`.** With a lambda literal as `key` (and one iterable), the key is inlined into
  the loop in the same way; the comparisons and the stable sort are the builtins' own. A `min`/`max` with a
  `default`, or a `reverse` that is not a literal, is an ordinary call.
- **Unpacking loops.** `for a, b in zip(xs, ys):` and `for i, x in enumerate(xs):` hand the parts straight to
  the loop variables, without building a List for each pair.

Run `ki --no-inline` (or set `KIRITO_NO_INLINE`) to disable the inlining transform for debugging — it
restores per-call traceback frames and never changes a program's output. The language rules that keep
inlining sound (notably: a closure may read a captured variable and mutate a captured *container*, but
may not rebind a captured variable) are always enforced, with or without the flag.
