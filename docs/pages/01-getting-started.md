# Getting Started

## Installing (prebuilt)

If you just want to *use* Kirito, the one-line installers fetch the `ki` interpreter and the `kpm`
package manager, put launchers on your `PATH`, and create `~/.kirito/packages` (which `ki` searches
automatically):

```sh
# Linux (installs to ~/.local/bin, no root)
curl -fsSL https://raw.githubusercontent.com/kiritolang/kiritolang.github.io/main/tools/scripts/install.sh | sh
```

```powershell
# Windows (PowerShell): installs under %LOCALAPPDATA%\Programs\Kirito and updates your user PATH
irm https://raw.githubusercontent.com/kiritolang/kiritolang.github.io/main/tools/scripts/install.ps1 | iex
```

Prebuilt binaries are also attached to each GitHub Release for manual download: `ki-linux-x64` and
`ki-windows-x64.exe`, and `ki-linux-x86` and `ki-windows-x86.exe` for [32-bit systems](#32-bit-systems).
On any other platform the Linux script [builds from source](#building-from-source).

## Running

```
ki                                # REPL (interactive)
ki script.ki                      # run a file
ki script.ki a b c                # run a file; a b c become arglist
ki --lib path/to/libs script.ki   # add an import search directory
```

Options come before the script name; everything after it belongs to the script.

| Option | Meaning |
|---|---|
| `--lib DIR`, `--lib=DIR` | add a directory to the module import path (repeatable) |
| `-w`, `--no-warn` | do not print static-analysis warnings |
| `--no-inline` | do not inline function calls, to compare step by step; results and tracebacks are the same (an inlined call shows its frame too), except that an inlined call does not count towards the limit of nested calls |
| `--gc-stats` | print garbage-collection statistics to stderr at exit |
| `--gc-threshold N`, `--gc-threshold=N` | collect garbage every `N` allocations instead of adaptively; `1` is a stress test of native code. The memory values own still triggers collections (every 32 MB), so a huge `N` does not turn collection off |
| `-v`, `--version` | print the version and exit |
| `-h`, `--help` | print a summary of the options and exit |

| Environment variable | Meaning |
|---|---|
| `KIRITO_PATH` | more import directories, separated by `:` (`;` on Windows) |
| `KIRITO_NO_INLINE` | if set and not empty, the same as `--no-inline` |
| `KIRITO_GC_THRESHOLD` | the same as `--gc-threshold`, which takes precedence |
| `KIRITO_HASH_SEED` | fixes the internal hash seed, to reproduce a memory layout when debugging: a decimal or `0x` hex number from 0 to 2⁶⁴ − 1 (a leading `0` is still decimal); if empty, the same as unset |

An empty `--lib` directory, one that does not exist or one that names a file (a `KIRITO_PATH` entry that does not
exist is skipped instead), or a `KIRITO_GC_THRESHOLD` (unless `--gc-threshold` is given, which replaces it) or
`KIRITO_HASH_SEED` that is not a valid number, is a bad option (exit code `2`), and so is an argument for the script that is not UTF-8 (it would become a String in
`arglist`).

`import("name")` looks for a [standard-library module](stdlib.html) first, then for `name.ki` in: the directory
of the script, the current directory, the `--lib` directories, the `KIRITO_PATH` directories, and
`~/.kirito/packages` and each package in it.

Warnings and errors go to stderr. An uncaught error prints its traceback and location
(`file:line:column: error: ...`, the column counted in characters). The exit code is `0` on success, `1` after an error, when output
cannot be written or when the script is a directory or cannot be opened, `2` for a bad option, or whatever the
script passes to `sys.exit`.

### The REPL

With no file, `ki` starts a Read-Eval-Print Loop. Type an expression to see its value (`None` is not shown);
type a statement to run it. An error is reported and the session goes on. When a line ends with `:` (opening
an indented block), the prompt switches to `...` and keeps reading until you enter a blank line. A line that ends
inside an open bracket or a triple-quoted string continues on the next lines too, until it closes (a blank line
there is part of the input). Ctrl-D exits, on Windows Ctrl-Z then Enter.

```
>>> var x = 41
>>> x + 1
42
>>> var f = Function():
...     return "hi"
...
>>> f()
hi
>>> var xs = [1,
...           2]
>>> xs
[1, 2]
```

## Your first script

Create `hello.ki`:

```kirito
var io = import("io")
var name = io.input("What's your name? ")
io.print(f"Hello, {name}!")
```

Run it:

```
ki hello.ki
```

From here, the **[Course](course-01-hello.html)** walks you from your first line to a full program in
sixteen short lessons, and the **[Language Guide](language-guide.html)** is a one-page tour of the whole
language.

## Packages (`kpm`)

Kirito ships a package manager, **`kpm`**, that installs packages straight from GitHub or GitLab (no central
index — you name an `owner/repo`) with semantic-version constraints, and can update both itself and
the `ki` interpreter. It has its own page: **[Packages & kpm](packages.html)** — installing,
versioning, and publishing.

## Building from source

### Requirements

- A C++20 compiler (GCC 13+ or Clang 18+).
- CMake 3.28+ and Ninja.
- The OpenSSL headers (`libssl-dev` on Debian/Ubuntu), for every preset except `asan-notls`.

`tools/scripts/check_env.sh` compares your tools with the pinned versions. The interpreter core is
**header-only**; CMake builds only the `ki` executable and the tests. The project is built and tested on
Linux, and its Windows binaries are cross-compiled from there with mingw-w64
(`tools/scripts/build_all.sh`).

### Building

```
cmake --preset release
cmake --build build-release --target ki
./build-release/ki hello.ki
```

Leave out `--target ki` to build the tests as well. Every test includes the whole interpreter, so each
compile job takes about 2 GB of memory (4 GB with a sanitizer): limit the jobs with `-j`.

Presets (`CMakePresets.json`), each building into `build-<preset>/`:

| Preset | What it is |
|--------|-----------|
| `release` | `-O3`; the build to benchmark and ship |
| `debug` | `-O0`, for fast compiles while developing |
| `asan` | AddressSanitizer + UBSan at `-O1` (memory errors and undefined behaviour) |
| `asan-notls` | `asan` without OpenSSL: the fallbacks of a build with no TLS |
| `tsan` | ThreadSanitizer at `-O1`: data races and lock-order inversions in the multiprocessing dispatcher |
| `release32`, `asan32` | `release` and `asan` for 32-bit x86 Linux; run `tools/scripts/setup_x86_openssl.sh` once first |

All presets treat the same set of warnings as errors. The options, for a build without a preset:

| Option | Default | Meaning |
|--------|---------|---------|
| `KIRITO_ENABLE_TLS` | `OFF` (`ON` in every preset but `asan-notls`) | link OpenSSL: HTTPS and TLS sockets in `net`, and the `crypto` module |
| `KIRITO_FAST_LINKER` | `ON` | link with mold, or else lld, when one is installed |
| `KIRITO_ENABLE_LIBFUZZER` | `OFF` | also build `ki_fuzz`, a coverage-guided fuzzer (needs Clang) |

The C++ runtime is linked statically. A build without TLS is fully static; one with TLS uses the system's
glibc and OpenSSL libraries, except the published binaries, which contain OpenSSL. Sanitizer builds are
dynamic.

All the test executables share **one precompiled header**, so they need not each parse the header-only core;
`ki` itself is compiled without it, because a compiler reports no warnings from inside a precompiled header.

> Embedding Kirito in your own C++ program? The [C++ API](cpp-api.html#compiling-precompile-kirito-hpp)
> page shows how to share that same precompiled header (and why `-Winvalid-pch` matters) in your build.

### Tests

Kirito has an extensive CTest suite (golden `.ki` scripts, error-message tests, C++ unit and embedding
tests, and fuzzers). Run it with:

```
ctest --test-dir build-release --output-on-failure
```

`tools/scripts/post_work_check.sh` builds and tests `release`, `asan`, `asan-notls`, `tsan`, `release32` and
`asan32` from scratch, one after another, with a job count that fits the available memory. A change is done
when all six pass.

### 32-bit systems

Kirito runs on 32-bit x86 Linux and Windows with the same language, standard library and results:
`Integer` is 64-bit everywhere, and an oversized index or count gives the same error. The transcendental
functions of `math` and `complex` are the exception on any system: they follow the platform's C math library,
which can differ in the last digits and for huge arguments (the Windows builds use MinGW's; see
[math](stdlib.html#math)). The differences of 32-bit systems:

- The processor needs **SSE2** (any x86 made since about 2004).
- One process can use at most 4 GB of memory (2 to 3 GB on some systems), so a very large container fails
  sooner, with a catchable error.
- On Linux, every thread reserves as much address space as the stack limit (`ulimit -s`). With that raised
  far above the usual 8 MB, `parallel.spawn` can report that it could not start a worker thread.
- 64-bit arithmetic takes more instructions. Ordinary code runs up to about 1.5 times slower; code that does
  little else suffers more: SHA-512 is 3 to 4 times slower, and `int.isprimeaks` 10 to 15 times.

Building it on 64-bit Debian or Ubuntu needs no root: `tools/scripts/setup_x86_openssl.sh` unpacks the 32-bit
compilers into `.deps/x86` (through `setup_x86.sh`) and builds OpenSSL for them. `g++-13`, `mingw-w64` and
`wine64` must already be installed, the first and the last in exactly the versions that `tools/versions.env`
pins. To compile for 32-bit x86 by hand, pass
`-msse2 -mfpmath=sse -D_FILE_OFFSET_BITS=64 -D_TIME_BITS=64`, as CMake does; without the first three the
build stops with a message saying so.
