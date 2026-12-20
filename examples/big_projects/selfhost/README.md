# Kirito-in-Kirito — a Kirito interpreter written in Kirito

A complete tree-walking interpreter for the Kirito language, **written entirely in Kirito** (`.ki`).
It lexes, parses and evaluates Kirito source, and is exercised by running the main project's own
`tests/scripts/*.ki` suite through it and checking each program reproduces its recorded output.

This is the ultimate stress test for the real interpreter: every token, AST node and evaluation step
of the inner programs runs through thousands of lines of Kirito — closures, classes, exceptions,
dictionaries, recursion and string processing — all at once.

## Running

```sh
cmake --build build                                                   # build the host interpreter
ki --lib examples/big_projects/selfhost/lib examples/big_projects/selfhost/run_tests.ki
```

(run from the repository root, so the `tests/scripts` paths resolve). It prints `PASS`/`FAIL` per
program and ends with `ALL SELF-HOST TESTS PASSED`. Pass `full` to also run the slow crypto/compression
programs.

This is a **standalone big project**, deliberately **not** wired into the main CTest suite: it's the
slowest test by far (a tree-walker running on a tree-walker) and it tracks the **core language**, not
the native stdlib. Run it by hand now and then with the command above — it isn't part of every build.

To run a single program through the self-host from C++/CLI, use `run.ki`:

```sh
ki --lib examples/big_projects/selfhost/lib examples/big_projects/selfhost/run.ki path/to/program.ki
```

## Architecture

The interpreter mirrors the real one's pipeline — `source -> Lexer -> Parser -> Resolver -> Compiler ->
run` — with each stage in its own module under `lib/`:

| File | Role |
|------|------|
| `lexer.ki`    | Source text to tokens, including NEWLINE/INDENT/DEDENT. |
| `parser.ki`   | Tokens to an AST of tagged Dicts. Mirrors `src/kirito/parser.hpp`, including what it rejects. |
| `resolver.ki` | Decides what every name refers to before anything runs: an undefined name, an unknown annotation type or an assignment to a captured variable is an error up front (`resolver.hpp`). |
| `compiler.ki` | AST to host closures over a frame (a List of slots). A function body is compiled on its first call. |
| `inliner.ki`  | The compile-time rules of `InlineFunction`. |
| `values.ki`   | The run-time values the host has no equivalent for, and the protocols on them: calls, members, operators, iteration. |
| `methods.ki`  | The methods of String, List, Dict, Set, Bytes and the numbers. |
| `builtins.ki` | The builtin functions and `inspect`. |
| `graph.ki`    | The object graph behind `serialize` and `dump`, with functions and classes as source. |
| `interp.ki`   | Modules, streams, the `io`, `path` and `_os` modules, and the entry points. |

`kirito.ki` is the umbrella module, `run.ki` the command line, `harness.ki` + `run_tests.ki` the test run.

### How values are represented

The self-host runs *inside* the real interpreter, so it reuses host values wherever possible: an inner
Integer **is** a host Integer, an inner List **is** a host List. What the host has no value for (functions,
classes, instances, modules, streams) is an instance of a host class derived from `Box`. These classes
implement the host's own protocols by calling the guest's special methods, so a guest instance works inside
host containers without special cases: as a Dict key, under `==`, in `String()`, in a `for` loop.

Laziness carries over in the same way. An inner `map` holds a host `map` whose callback calls the guest
function, so elements are produced one at a time and only on demand.

A statement compiles to a closure that returns a signal: nothing, `break`, `continue`, or the value to
return. A guest `throw` is a host `throw` of the guest value, so it unwinds to the nearest guest `try`, and a
guest `try` also catches errors the host raises underneath it.

### Standard library

- Modules that are written in Kirito natively (`itertools`, `collections`, `tabular`, `xml`, ...) are run from
  **the same source**, read out of `src/kirito/stdlib_kimodules.hpp`.
- Modules that are C++ natively have a Kirito stand-in under `lib/stdmods/`, which the self-host runs through
  itself. `math.ki`, for example, computes its functions from series, and `hash.ki` implements SHA-256.
- `io`, `path` and `_os` are the boundary to the operating system.

### The irreducible substrate

An interpreter must bottom out somewhere. The self-host leans on the host for exactly:

- arithmetic, comparison and bit operations on Integer and Float;
- container storage: creation, `append`/`pop`/`add`/`discard`/`popitem`, indexing, slicing, membership,
  `len`, iteration, and stable references to objects (`id`);
- String indexing, slicing and concatenation, `ord`/`chr`, and encoding to and from Bytes;
- conversion between numbers and text, and `String()` of a value;
- system calls: files, clocks, environment, processes.

Everything else is Kirito: every builtin, every type method, and every algorithm in the standard modules.

## Three-level tower (Kirito on Kirito on Kirito)

`tower.ki` runs a program on a self-host that is *itself* running on a self-host: the C++ Kirito interprets the
self-host, which interprets the self-host, which interprets your program. Run from the repo root:

```sh
ki --lib examples/big_projects/selfhost/lib examples/big_projects/selfhost/tower.ki program.ki
```

It proves the interpreter is complete enough to host itself.

## Test coverage

The harness auto-discovers every `tests/scripts/*.ki` that has a matching `.expected` and runs
the vast majority of them, reproducing the real interpreter's output byte-for-byte. The authoritative,
always-current list of what is skipped (and why) lives in `run_tests.ki` as two sets:

- **`EXCLUDE`** — programs that can't (or shouldn't) match the native interpreter through a pure-Kirito
  self-host: `parallel` (true multiprocessing — no sequential equivalent); the native-object
  introspection format (self-host values are ordinary classes, so `inspect` shows `<Name> instance:`
  with Kirito-shaped signatures, not the native `<Name> object:`) and `net.Socket`; instances used as
  Dict/Set keys (the host Dict/Set can't key on a boxed instance); and a couple of intentional
  pure-Kirito divergences. (The `tensor`, `complex`, `gzip`/`zlib`/`hash`, `Bytes`, `matrix.vector`
  and `semver` features ARE implemented now — see the module table above.)
- **`SLOW`** — programs that **pass** but whose KB-scale crypto/compression (the pure-Kirito
  md5/sha1/sha256 + LZ77) costs minutes under the doubly-interpreted runtime, so they run only with the
  `full` argument (`spec_gzip`, `probe_compress_fuzz`).

Pass `full` (`run_tests.ki full`) to run *every* discovered program including the slow ones. The
performance ceiling is inherent to running a tree-walking interpreter on top of a tree-walking
interpreter; it is a speed limit, not a correctness one.

