# Kirito-in-Kirito — a Kirito interpreter written in Kirito

A complete interpreter for the Kirito language, **written entirely in Kirito** (`.ki`). It lexes, parses,
resolves, compiles and runs Kirito source, and is tested by running the main project's own test programs through
it and checking that each does what the native interpreter does.

This is the ultimate stress test for the real interpreter: every token, AST node and evaluation step
of the inner programs runs through thousands of lines of Kirito — closures, classes, exceptions,
dictionaries, recursion and string processing — all at once.

## Running

From the repository root, with a `ki` built from this tree:

```sh
tools/scripts/test_selfhost.sh --ki "$PWD/build-bin/ki-release"          # the test run, several programs at a time
tools/scripts/test_selfhost.sh --ki "$PWD/build-bin/ki-release" --full   # ... with the slow programs
ki --lib examples/big_projects/selfhost/lib examples/big_projects/selfhost/run.ki program.ki [argument...]
```

`run_tests.ki` does the same test run in one process and ends with `ALL SELF-HOST TESTS PASSED`; `run_one.ki`
runs a single test program. The test run takes minutes, so it is not part of the CTest suite.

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
| `formatting.ki` | The format-spec mini-language of `format` and f-strings, Float digits, and `round`. |
| `natural.ki`  | Natural numbers of any size, for the exact arithmetic of `formatting.ki`. |
| `floats.ki`   | The bits of a Float, and its exact value as a mantissa and a power of two. |
| `graph.ki`    | The object graph behind `serialize` and `dump`, with functions and classes as source. |
| `interp.ki`   | Modules, streams, the `io`, `path`, `_os` and `_word` modules, and the entry points. |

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
- `io`, `path` and `_os` are the boundary to the operating system, and `_word` to the machine's bitwise AND, OR
  and XOR of non-negative Integers, on which the whole `bits` module is built in Kirito: the bit functions on plain
  Integers (two's complement for negative operands, the overflow of `shl`, arithmetic `shr`) in `interp.ki`, as the
  other Integer operations, and the fixed-width types in the stand-in `bits.ki` with `_bits.ki`, its patterns Lists
  of 24-bit limbs.

### The irreducible substrate

An interpreter must bottom out somewhere. The self-host leans on the host for exactly:

- arithmetic and comparison on Integer and Float, and AND, OR and XOR of non-negative Integers;
- container storage: creation, `append`/`pop`/`add`/`discard`/`popitem`, indexing, slicing, membership,
  `len`, iteration, and stable references to objects (`id`);
- String indexing, slicing and concatenation, `ord`/`chr`, the storage of byte values in a Bytes (`Bytes` of a checked
  List of byte values) and decoding Bytes to text (`Bytes(...)` and `encode` are Kirito);
- conversion of text to a number, `String()` of a value (for a Float, its shortest round-trip text) and the
  64 bits of a Float (read from the host's `dump` encoding of it);
- laziness: the host's lazy `map`, `filter`, `enumerate` and `zip` carry the guest's, because Kirito has no
  way to take one element from an iterator outside a `for` loop;
- system calls: files, clocks, environment, processes;
- the String form of `zlib` and `gzip` (a String holding compressed bytes, which are not UTF-8): a guest String
  is UTF-8 like any other, so it cannot hold them; the Bytes form is the guest's own codec.

Everything else is Kirito: every builtin, every type method, and every algorithm in the standard modules.

## Three-level tower (Kirito on Kirito on Kirito)

`tower.ki` runs a program on a self-host that is *itself* running on a self-host: the C++ Kirito interprets the
self-host, which interprets the self-host, which interprets your program. Run from the repo root:

```sh
ki --lib examples/big_projects/selfhost/lib examples/big_projects/selfhost/tower.ki program.ki
```

It proves the interpreter is complete enough to host itself.

## Test coverage

The harness takes every program of the main project's test suite: each `tests/scripts/*.ki` with a recorded output
must print exactly that, and each `tests/errors/*.ki` must fail with the recorded message. `harness.ki` names the
only exceptions, with the reason for each: programs that need OS threads (`parallel`), network sockets or OpenSSL,
which no Kirito program can provide for itself; programs that recurse deeper than a guest can (a guest call nests
about six host calls, so under the host's limit of 1000 calls a guest reaches about 160, and an expression nested
deeper than about 90 parentheses ends the parser the same way, with the native "expression nested too deeply" at
the token it had reached, where `ki` accepts 2000 levels); and the native complexity
check of the `bits` module, whose 65536-bit loops would take far longer than the time budget. `SLOW` there lists programs that take more than about a minute; they
run with `--full` and must pass as well.

An interpreter on top of an interpreter is slow: a guest operation costs some tens of host operations. That is a
limit of speed, not of correctness.
