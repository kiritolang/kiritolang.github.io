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

## General workloads

All times in milliseconds (mean ± stddev, 10 runs).

| category | workload | Kirito 2.0.0 | Kirito 1.17.1 | Lua 5.1 | Python 3 |
|---|---|---|---|---|---|
| recursion | `fib(30)` | 352.5 ± 9.63 | 415.3 ± 9.08 | 48.00 ± 3.57 | 62.68 ± 0.61 |
| recursion | `ackermann(3,6)` | 37.25 ± 0.29 | 46.73 ± 0.52 | 3.21 ± 0.05 | 18.58 ± 0.24 |
| loops | `sum_loop` | 167.8 ± 4.90 | 189.1 ± 4.10 | 13.32 ± 0.29 | 47.00 ± 3.26 |
| loops | `float_loop` | 258.6 ± 11.22 | 338.2 ± 4.37 | 16.52 ± 0.09 | 64.69 ± 0.53 |
| loops | `nested_loop` | 63.09 ± 1.42 | 72.24 ± 0.72 | 4.26 ± 0.07 | 17.75 ± 0.24 |
| loops | `collatz` | 323.2 ± 5.01 | 492.9 ± 18.52 | 78.58 ± 0.77 | 104.8 ± 1.01 |
| loops | `gcd_loop` | 145.8 ± 1.16 | 194.8 ± 1.11 | 22.91 ± 0.57 | 39.83 ± 0.29 |
| algorithms | `sieve` | 659.9 ± 4.29 | 715.5 ± 2.73 | 58.34 ± 0.46 | 109.2 ± 1.05 |
| algorithms | `quicksort` | 1345 ± 9.19 | 1321 ± 14.15 | 417.7 ± 2.91 | 194.1 ± 4.15 |
| algorithms | `matmul_manual` | 345.2 ± 8.28 | 384.5 ± 2.11 | 43.09 ± 0.24 | 83.37 ± 0.88 |
| lists | `list_build` | 498.6 ± 94.82 | 473.9 ± 3.95 | 52.45 ± 0.88 | 40.37 ± 1.21 |
| lists | `list_sum` | 853.4 ± 34.27 | 917.0 ± 5.42 | 139.9 ± 1.78 | 336.9 ± 163.84 |
| lists | `list_sort` | 846.4 ± 3.51 | 930.3 ± 7.37 | 220.7 ± 3.40 | 252.5 ± 1.71 |
| dicts/sets | `dict_build` | 213.5 ± 1.88 | 258.7 ± 2.19 | 55.24 ± 0.27 | 73.94 ± 0.90 |
| dicts/sets | `dict_lookup_int` | 161.2 ± 1.40 | 188.6 ± 0.90 | 15.98 ± 0.19 | 59.05 ± 0.68 |
| dicts/sets | `dict_lookup_str` | 370.7 ± 5.64 | 382.3 ± 5.50 | 211.4 ± 3.79 | 150.9 ± 18.91 |
| dicts/sets | `set_ops` | 421.0 ± 3.54 | 450.6 ± 34.94 | 34.39 ± 0.59 | 82.54 ± 17.50 |
| strings | `str_concat` | 147.3 ± 1.83 | 151.9 ± 0.79 | 33.97 ± 0.24 | 21.66 ± 0.25 |
| strings | `str_split_join` | 93.41 ± 0.68 | 97.30 ± 1.31 | 99.70 ± 0.49 | 17.89 ± 0.12 |
| strings | `str_search` | 61.31 ± 0.41 | 64.47 ± 3.70 | 83.94 ± 0.39 | 6.27 ± 0.06 |
| OO | `method_call` | 142.9 ± 4.31 | 202.9 ± 2.74 | 21.52 ± 1.41 | 29.44 ± 0.16 |
| OO | `attr_rw` | 104.3 ± 3.40 | 102.9 ± 1.18 | 13.93 ± 0.31 | 23.61 ± 0.20 |
| OO | `object_create` | 179.7 ± 3.03 | 189.9 ± 1.18 | 31.67 ± 0.19 | 36.13 ± 2.81 |
| OO | `poly_dispatch` | 76.32 ± 2.43 | 114.5 ± 2.73 | 11.01 ± 0.12 | 16.26 ± 0.26 |
| functional | `map_filter` | 51.07 ± 1.73 | 733.9 ± 6.26 | 5.95 ± 0.13 | 12.28 ± 0.11 |
| functional | `zip_loop` | 22.39 ± 0.32 | 961.9 ± 6.91 | 4.14 ± 0.12 | 9.59 ± 0.40 |
| functional | `enumerate_loop` | 23.83 ± 0.79 | 293.1 ± 8.04 | 5.22 ± 0.46 | 10.64 ± 0.21 |
| functional | `min_key` | 16.18 ± 0.33 | 42.43 ± 1.00 | 6.69 ± 0.11 | 8.61 ± 0.44 |

`map_filter`, `zip_loop` and `enumerate_loop` improved most because iterating lazily over a container took
time quadratic in its length in 1.17.1; it is linear now. Their ratio therefore grows with the size of the
input (here 1000 to 2000 items). Across all 32 workloads of this and the next table, 2.0.0 is 1.57 times
faster than 1.17.1 (geometric mean).

## Class scaling (fixed attribute/method access, N members)

Access cost is O(1) in every runtime — flat from 1000 to 10000 members.

| workload | N | Kirito 2.0.0 | Kirito 1.17.1 | Lua 5.1 | Python 3 |
|---|---|---|---|---|---|
| `class_attr` (400k reads) | 1000 | 52.01 ± 0.28 | 67.72 ± 0.66 | 8.52 ± 0.09 | 31.08 ± 0.90 |
| `class_attr` (400k reads) | 10000 | 55.35 ± 1.36 | 73.23 ± 8.57 | 12.02 ± 1.15 | 34.14 ± 2.22 |
| `class_method` (400k calls) | 1000 | 137.7 ± 3.90 | 203.8 ± 1.91 | 18.41 ± 0.22 | 45.50 ± 1.07 |
| `class_method` (400k calls) | 10000 | 142.9 ± 2.44 | 217.3 ± 15.80 | 19.85 ± 0.55 | 49.32 ± 2.17 |

## Numeric / stdlib workloads (Kirito only)

These exercise Kirito-native features (tensors, the regex engine, primality) with no direct Python/Lua
equivalent, so only the two Kirito versions are shown (default GC cadence).

| workload | Kirito 2.0.0 | Kirito 1.17.1 |
|---|---|---|
| `tensor_add` (20k elems, ×800) | 67.47 ± 0.44 | 93.14 ± 0.65 |
| `tensor_sum` (20k elems, ×2000) | 24.18 ± 0.20 | 24.63 ± 0.20 |
| `tensor_slice` (100×100, ×1500) | 44.66 ± 0.44 | 176.7 ± 1.37 |
| `tensor_matmul` (64×64, ×150) | 5.88 ± 0.11 | 7.42 ± 0.06 |
| `tensor_solve` (64×64, one right-hand side, ×300) | 7.20 ± 0.20 | 22.95 ± 0.27 |
| `regex_match` (one-shot, ×30000) | 77.81 ± 3.51 | 89.75 ± 19.49 |
| `isprime` (2‥199, ×20) | 0.48 ± 0.01 | 0.51 ± 0.02 |

## What is optimized

None of this changes the result of a program, only its speed, so you need no code changes to profit from it. The
exception is `InlineFunction`, which you ask for.

### Calls that are compiled into the caller

An inlined call costs no frame and no scope. The compiler inlines a `Function` call by itself when all of this holds:

- The body is a single `return` of an expression without a nested function.
- The call binds: its positional and keyword arguments and the defaults fill every parameter. Defaults are evaluated and
  annotations checked at each call, as always. A default may use literals, built-ins and the parameters before it; a
  function whose default reads any other variable is called normally. So is a call that cannot bind, which throws when it
  runs.
- The function is called directly, `(Function(x): return x + 1)(a)`, or through a name that is declared once with `var`
  and never assigned again, not even by another function: `var sq = Function(x): return x * x`. The call has to be in
  the same function body (or module top level) as that `var`, below it, and in the same block or one nested in it. A
  call from inside another function, or after the `if` or loop that declares the helper, is an ordinary call.
- It is not recursive, and inlined calls are nested at most 8 deep.
- The outermost call it is inlined into has not yet grown beyond 2000 bytecode instructions. Helpers that call each other
  several times multiply; without a limit, eight calls at each of eight levels would copy the innermost body 16 million
  times. An inlined operation is about one instruction, so ordinary helpers stay far below the limit.

The body may read its parameters, globals, and variables it captures. A captured variable is read at the call, so a
closure over a changing variable stays correct. A name the run time looks up by name (one an embedder's `evalIn` scope
or a scope above it binds, or a `registerGlobal` name) is read by name at the call, as the call would read it. The
inlined body never sees the caller's other variables.

Three kinds of built-in calls take a function that meets the same conditions into their own loop. It may be a literal, or
a name that could be called inline at that point; its parameters after the first need defaults:

- **`for x in map(f, xs):` and `for x in filter(p, xs):`** become one loop over `xs`, without a `map` or `filter` object.
  The loop must have a single target.
- **`sorted(xs, key = f)`, `min(xs, key = f)` and `max(xs, key = f)`** with one iterable compute the keys in line. The
  comparisons and the stable sort are the usual ones. A `min`/`max` with a `default`, or a `sorted` whose `reverse` is not
  a literal, is an ordinary call.
- A callback that cannot be inlined, or a `map`, `min`, … that you have redefined, means an ordinary call.

### `InlineFunction`: inlining you can rely on

`InlineFunction` turns the optimization into a promise: a direct call in the scope that declares the function is inlined,
or the program **does not compile**. It accepts more than the automatic form: a body of several statements, including
loops, `try`, `with` and `switch`. A one-expression body runs equally fast either way.

It cannot be recursive, be a class method, or contain a class or a nested function; a default may not read a captured or
module-level variable; the nesting limit of 8 applies, and one call may grow to 20000 instructions; its name may have no
other binding, and a call in the same scope must stand below the declaration, in its block; and a bare literal cannot be
passed or stored. Called from another function or passed on as a value, a named `InlineFunction` is an ordinary function. See the
[language guide](language-guide.html#functions).

### Other compile-time work

- **Constant expressions** such as `60 * 60 * 24` or `"a" + "b"` are computed once. One that fails, like `1 / 0`, still
  fails only when it runs, and a String of more than 4096 bytes is built at run time.
- **`switch`** jumps straight to the matching case: its cost does not depend on the number of cases.
- **`obj.method(args)`** calls the method without creating a bound-method object.
- **Names** are resolved before the program runs, so reading a variable or a built-in does not search for it.

### At run time

- **`for a, b in zip(xs, ys):` and `for i, x in enumerate(xs):`** fill the loop variables without building a List for each
  pair. A starred target needs the List.
- **Integer and Float arithmetic and comparisons**, when both operands have the same type, take a short path through the
  interpreter: `+ - *` and `< <= > >=` for both, and `== != // %` for Integers. It is the same computation as the
  general one, which still reports every error (an overflow, a division by zero) with its place. Integers from -256 to
  256 exist once and are never allocated.
- **String keys** remember their hash, so looking up the same String object again does not read the text again.
- **Tensors** run their inner loops over plain contiguous memory. Operands of the same shape are fastest; broadcasting
  costs extra work for each element. `matmul` takes four rows at a time, and `tensor.solve` factorizes the matrix
  instead of inverting it. Sums are always added in the same order, so a result does not depend on the optimization.

Before it starts a script, `ki` also reads it once for warnings; `-w` skips that.

### Turning inlining off

`ki --no-inline`, or the environment variable `KIRITO_NO_INLINE` (set to any non-empty value), disables inlining in the main program
and in `parallel` workers. An inlined call shows the same frames in a traceback and in `sys.traceback()` as a real call,
so the switch is rarely needed for debugging; it makes a step-by-step comparison possible. It also turns every `InlineFunction` into a plain `Function`, without its restrictions.
An embedding program turns it off with [`setInliningEnabled(false)`](cpp-api.html#the-inlining-switch) on the VM, or on
the `KiritoDispatcher`, which passes it to its workers.
The language rules that make inlining possible hold either way, above all that a nested function cannot
[rebind a captured variable](language-guide.html#functions).
