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
| recursion | `fib(30)` | 363.8 ± 2.78 | 417.2 ± 5.73 | 46.49 ± 2.77 | 63.34 ± 3.12 |
| recursion | `ackermann(3,6)` | 37.45 ± 0.21 | 46.93 ± 0.76 | 3.32 ± 0.25 | 17.78 ± 0.46 |
| loops | `sum_loop` | 178.2 ± 2.21 | 186.7 ± 1.53 | 13.19 ± 0.16 | 45.06 ± 0.56 |
| loops | `float_loop` | 260.0 ± 14 | 328.9 ± 0.95 | 16.57 ± 0.08 | 59.83 ± 1.55 |
| loops | `nested_loop` | 53.56 ± 1.08 | 67.04 ± 1.01 | 4.37 ± 0.18 | 16.63 ± 0.58 |
| loops | `collatz` | 334.9 ± 3.28 | 471.3 ± 17.4 | 79.07 ± 0.95 | 104.6 ± 0.33 |
| loops | `gcd_loop` | 148.3 ± 0.89 | 194.0 ± 4.32 | 22.70 ± 0.21 | 39.81 ± 1.63 |
| algorithms | `sieve` | 672.6 ± 7.45 | 703.1 ± 15.2 | 59.03 ± 1.36 | 108.7 ± 1.1 |
| algorithms | `quicksort` | 1316 ± 20.4 | 1300 ± 20.1 | 419.1 ± 2.35 | 189.2 ± 2.46 |
| algorithms | `matmul_manual` | 379.0 ± 7.92 | 376.4 ± 1.61 | 43.30 ± 0.32 | 82.66 ± 0.48 |
| lists | `list_build` | 501.6 ± 95.5 | 467.3 ± 7.17 | 55.13 ± 2.87 | 41.82 ± 4.38 |
| lists | `list_sum` | 747.0 ± 6.28 | 891.9 ± 10.3 | 139.7 ± 0.29 | 298.5 ± 43.9 |
| lists | `list_sort` | 838.2 ± 14.4 | 927.2 ± 3.29 | 221.1 ± 0.56 | 241.3 ± 2.11 |
| dicts/sets | `dict_build` | 218.7 ± 6.22 | 256.7 ± 1.54 | 55.56 ± 0.39 | 73.46 ± 0.84 |
| dicts/sets | `dict_lookup_int` | 162.9 ± 0.72 | 188.0 ± 1.53 | 15.94 ± 0.21 | 58.07 ± 0.61 |
| dicts/sets | `dict_lookup_str` | 383.2 ± 18.7 | 390.3 ± 40.4 | 212.2 ± 3.2 | 145.9 ± 1.31 |
| dicts/sets | `set_ops` | 420.3 ± 2.98 | 427.1 ± 3.86 | 34.36 ± 0.15 | 76.08 ± 1.32 |
| strings | `str_concat` | 148.9 ± 2.46 | 148.0 ± 1.75 | 34.08 ± 0.46 | 21.47 ± 0.25 |
| strings | `str_split_join` | 92.97 ± 1.8 | 94.22 ± 0.96 | 100.3 ± 0.96 | 17.77 ± 0.4 |
| strings | `str_search` | 59.64 ± 0.42 | 61.27 ± 0.95 | 83.98 ± 0.27 | 6.14 ± 0.1 |
| OO | `method_call` | 143.9 ± 0.64 | 204.3 ± 4.05 | 21.01 ± 0.12 | 30.82 ± 3.87 |
| OO | `attr_rw` | 82.55 ± 0.46 | 101.7 ± 1.18 | 13.75 ± 0.3 | 23.35 ± 0.21 |
| OO | `object_create` | 179.0 ± 1.48 | 188.2 ± 4.09 | 31.89 ± 0.54 | 34.46 ± 1.57 |
| OO | `poly_dispatch` | 74.29 ± 0.83 | 109.2 ± 1.26 | 11.10 ± 0.27 | 15.84 ± 0.44 |
| functional | `map_filter` | 51.68 ± 0.63 | 713.5 ± 6.32 | 6.27 ± 0.27 | 12.31 ± 0.43 |
| functional | `zip_loop` | 22.24 ± 0.43 | 952.8 ± 5.67 | 4.42 ± 0.21 | 9.55 ± 0.35 |
| functional | `enumerate_loop` | 23.64 ± 0.71 | 289.7 ± 3.15 | 5.23 ± 0.25 | 10.67 ± 0.35 |
| functional | `min_key` | 17.83 ± 0.26 | 42.09 ± 0.47 | 6.58 ± 0.26 | 8.33 ± 0.08 |

`map_filter`, `zip_loop` and `enumerate_loop` improved most because iterating lazily over a container took
time quadratic in its length in 1.17.1; it is linear now. Their ratio therefore grows with the size of the
input (here 1000 to 2000 items). Across all 32 workloads of this and the next table, 2.0.0 is 1.55 times
faster than 1.17.1 (geometric mean).

## Class scaling (fixed attribute/method access, N members)

Access cost is O(1) in every runtime — flat from 1000 to 10000 members.

| workload | N | Kirito 2.0.0 | Kirito 1.17.1 | Lua 5.1 | Python 3 |
|---|---|---|---|---|---|
| `class_attr` (400k reads) | 1000 | 51.83 ± 0.67 | 67.58 ± 0.69 | 8.53 ± 0.06 | 30.88 ± 1.77 |
| `class_attr` (400k reads) | 10000 | 53.81 ± 0.3 | 67.85 ± 0.89 | 11.86 ± 0.76 | 31.68 ± 0.64 |
| `class_method` (400k calls) | 1000 | 144.4 ± 1.15 | 201.4 ± 0.82 | 18.88 ± 1.37 | 45.83 ± 2.2 |
| `class_method` (400k calls) | 10000 | 147.9 ± 2.25 | 203.1 ± 2.52 | 19.76 ± 0.34 | 46.93 ± 2.07 |

## Numeric / stdlib workloads (Kirito only)

These exercise Kirito-native features (tensors, the regex engine, primality) with no direct Python/Lua
equivalent, so only the two Kirito versions are shown (default GC cadence).

| workload | Kirito 2.0.0 | Kirito 1.17.1 |
|---|---|---|
| `tensor_add` (20k elems, ×800) | 22.44 ± 0.151 | 90.67 ± 1.11 |
| `tensor_sum` (20k elems, ×2000) | 23.65 ± 0.119 | 23.78 ± 0.242 |
| `tensor_slice` (100×100, ×1500) | 14.48 ± 0.637 | 171.4 ± 1.95 |
| `tensor_matmul` (64×64, ×150) | 3.388 ± 0.081 | 7.238 ± 0.177 |
| `tensor_solve` (64×64, one right-hand side, ×300) | 6.973 ± 0.069 | 23.51 ± 0.639 |
| `regex_match` (one-shot, ×30000) | 69.48 ± 0.687 | 81.13 ± 2.45 |
| `isprime` (2‥199, ×20) | 0.491 ± 0.01 | 0.495 ± 0.013 |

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
