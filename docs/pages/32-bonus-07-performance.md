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
| recursion | `fib(30)` | 331.5 ± 11.72 | 421.0 ± 6.73 | 45.53 ± 0.60 | 62.74 ± 0.60 |
| recursion | `ackermann(3,6)` | 37.17 ± 1.65 | 47.17 ± 1.33 | 3.37 ± 0.10 | 18.97 ± 0.60 |
| loops | `sum_loop` | 180.6 ± 84.37 | 193.8 ± 1.70 | 13.33 ± 0.26 | 46.34 ± 0.66 |
| loops | `float_loop` | 266.7 ± 10.31 | 342.3 ± 4.43 | 16.48 ± 0.13 | 61.73 ± 0.39 |
| loops | `nested_loop` | 51.69 ± 1.13 | 70.03 ± 1.88 | 4.40 ± 0.28 | 17.16 ± 1.19 |
| loops | `collatz` | 310.5 ± 2.61 | 479.8 ± 3.69 | 78.34 ± 0.67 | 105.2 ± 0.77 |
| loops | `gcd_loop` | 137.5 ± 0.72 | 194.5 ± 3.42 | 22.52 ± 0.07 | 39.55 ± 0.40 |
| algorithms | `sieve` | 659.2 ± 6.29 | 710.3 ± 9.04 | 58.57 ± 1.12 | 114.1 ± 6.38 |
| algorithms | `quicksort` | 1329 ± 15.78 | 1353 ± 21.01 | 418.9 ± 2.85 | 193.6 ± 2.98 |
| algorithms | `matmul_manual` | 337.5 ± 4.55 | 386.0 ± 1.38 | 42.98 ± 0.29 | 84.15 ± 1.52 |
| lists | `list_build` | 473.1 ± 6.78 | 475.2 ± 1.82 | 52.14 ± 1.21 | 40.20 ± 0.29 |
| lists | `list_sum` | 803.4 ± 28.30 | 962.1 ± 38.02 | 139.0 ± 0.60 | 290.9 ± 9.91 |
| lists | `list_sort` | 888.6 ± 29.73 | 945.8 ± 21.57 | 219.4 ± 1.90 | 263.8 ± 3.93 |
| dicts/sets | `dict_build` | 208.6 ± 3.43 | 241.2 ± 9.20 | 54.84 ± 0.15 | 73.86 ± 0.81 |
| dicts/sets | `dict_lookup_int` | 155.4 ± 1.14 | 188.0 ± 1.46 | 15.86 ± 0.02 | 57.90 ± 0.62 |
| dicts/sets | `dict_lookup_str` | 364.3 ± 6.54 | 375.3 ± 3.54 | 212.5 ± 1.49 | 148.1 ± 6.36 |
| dicts/sets | `set_ops` | 413.6 ± 11.45 | 440.5 ± 4.73 | 34.29 ± 0.23 | 76.07 ± 0.35 |
| strings | `str_concat` | 146.4 ± 2.07 | 154.2 ± 3.94 | 34.15 ± 0.43 | 21.79 ± 0.11 |
| strings | `str_split_join` | 100.1 ± 3.49 | 97.11 ± 1.01 | 100.1 ± 0.38 | 18.19 ± 0.15 |
| strings | `str_search` | 62.97 ± 0.50 | 62.81 ± 0.80 | 84.73 ± 1.00 | 6.29 ± 0.10 |
| OO | `method_call` | 139.1 ± 2.03 | 206.0 ± 4.66 | 21.21 ± 0.52 | 29.20 ± 0.50 |
| OO | `attr_rw` | 96.77 ± 1.74 | 102.6 ± 2.07 | 13.61 ± 0.11 | 23.96 ± 0.79 |
| OO | `object_create` | 177.3 ± 2.40 | 190.8 ± 1.31 | 32.17 ± 1.06 | 34.74 ± 1.00 |
| OO | `poly_dispatch` | 76.21 ± 0.73 | 117.3 ± 2.52 | 11.03 ± 0.16 | 15.97 ± 0.16 |
| functional | `map_filter` | 49.11 ± 1.11 | 743.8 ± 9.71 | 5.94 ± 0.18 | 13.10 ± 1.64 |
| functional | `zip_loop` | 23.55 ± 0.15 | 995.5 ± 14.97 | 4.07 ± 0.05 | 9.99 ± 0.52 |
| functional | `enumerate_loop` | 24.75 ± 0.39 | 299.2 ± 1.16 | 5.06 ± 0.09 | 11.10 ± 0.92 |
| functional | `min_key` | 16.65 ± 1.49 | 44.15 ± 1.55 | 6.57 ± 0.30 | 9.20 ± 1.59 |

`map_filter`, `zip_loop` and `enumerate_loop` improved most because iterating lazily over a container took
time quadratic in its length in 1.17.1; it is linear now. Their ratio therefore grows with the size of the
input (here 1000 to 2000 items). Across all 32 workloads of this and the next table, 2.0.0 is 1.60 times
faster than 1.17.1 (geometric mean).

## Class scaling (fixed attribute/method access, N members)

Access cost is O(1) in every runtime — flat from 1000 to 10000 members.

| workload | N | Kirito 2.0.0 | Kirito 1.17.1 | Lua 5.1 | Python 3 |
|---|---|---|---|---|---|
| `class_attr` (400k reads) | 1000 | 57.75 ± 8.88 | 69.46 ± 0.14 | 8.53 ± 0.07 | 31.38 ± 1.82 |
| `class_attr` (400k reads) | 10000 | 57.13 ± 1.24 | 73.16 ± 2.27 | 12.14 ± 0.68 | 33.10 ± 1.26 |
| `class_method` (400k calls) | 1000 | 137.3 ± 8.30 | 208.1 ± 1.18 | 18.25 ± 0.19 | 47.37 ± 2.22 |
| `class_method` (400k calls) | 10000 | 137.9 ± 2.55 | 219.8 ± 7.58 | 19.66 ± 0.16 | 48.52 ± 1.16 |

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
closure over a changing variable stays correct. The inlined body never sees the caller's other variables.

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
