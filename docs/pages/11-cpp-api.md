# C++ API

Everything a C++ program needs to **embed** or **extend** Kirito. Namespace: `kirito`; one umbrella
header pulls the whole (header-only) interpreter in:

```cpp
#include "kirito.hpp"
```

There is no library to link and no `main()` in the headers; the standalone interpreter's `main` lives
only in `main.cpp`. A `KiritoVM` owns all interpreter state, so VMs never share values.

The page goes from **high level to low level**: the top is what you need to embed and extend, the bottom
is the raw protocol reference. Stop at the layer that answers your question.

---

## 1. Overview and quick start

Kirito's C++ side has two jobs:

- **Embed** the interpreter in your own program — construct a VM, run source, read the result.
- **Extend** the interpreter with your own functions, modules, and value types — the evaluator treats
  them exactly like built-ins.

Both go through the same objects. The minimum:

```cpp
#include "kirito.hpp"
using namespace kirito;

int main() {
    KiritoDispatcher dispatcher;                       // recommended entry point
    KiritoVM& vm = dispatcher.mainVM();                 // fully-configured interpreter
    Handle result = vm.runSource("6 * 7\n");
    std::printf("%s\n", vm.stringify(result).c_str()); // 42
}                                                       // ~KiritoDispatcher joins workers
```

That's the whole shape: **construct → run → stringify → destruct**.

### Compiling — precompile `kirito.hpp`

Kirito needs a **C++20** compiler (g++ 13 and clang++ 18 are the tested ones) and the threads library:

```sh
g++ -std=c++20 -I kirito/src -pthread main.cpp -o myapp
```

`kirito.hpp` contains the **entire** interpreter, so parsing it dominates compile time: about 1.7 GB of
memory for each translation unit at `-O3`, so limit parallel compile jobs accordingly. In a multi-file
program, **precompile it once and reuse it**, and pass **`-Winvalid-pch`**: without that flag the compiler
silently ignores a precompiled header built with different flags and parses everything again. With
`-Werror` the mismatch stops the build.

With raw `g++`:

```sh
# 1. build the precompiled header once; use the same flags as in step 2
g++ -std=c++20 -pthread -I kirito/src -x c++-header kirito/src/kirito.hpp -o kirito.hpp.gch
# 2. reuse it in every translation unit (-include finds ./kirito.hpp.gch)
g++ -std=c++20 -pthread -I kirito/src -Winvalid-pch -Werror -include kirito.hpp *.cpp -o myapp
```

With CMake, one precompiled header serves the whole target:

```cmake
add_library(kirito INTERFACE)
target_include_directories(kirito INTERFACE path/to/kirito/src)
target_compile_features(kirito INTERFACE cxx_std_20)
find_package(Threads REQUIRED)
target_link_libraries(kirito INTERFACE Threads::Threads)

# Precompile the umbrella header ONCE (pch_carrier.cpp is a one-liner: #include "kirito.hpp").
add_library(kirito_pch STATIC pch_carrier.cpp)
target_link_libraries(kirito_pch PRIVATE kirito)
target_compile_options(kirito_pch PRIVATE -Winvalid-pch)
target_precompile_headers(kirito_pch PRIVATE path/to/kirito/src/kirito.hpp)

add_executable(myapp main.cpp policy.cpp report.cpp)
target_link_libraries(myapp PRIVATE kirito)
target_compile_options(myapp PRIVATE -Winvalid-pch)
target_precompile_headers(myapp REUSE_FROM kirito_pch)     # parse kirito.hpp once, reuse everywhere
```

Kirito's own build shares one precompiled header across all its tests in the same way.

### Build flags and libraries

| Setting | Effect |
|---|---|
| `-DKIRITO_ENABLE_TLS` with `-lssl -lcrypto` | HTTPS and TLS sockets in [`net`](stdlib.html#net), and the [`crypto`](stdlib.html#crypto) functions. Needs the OpenSSL headers. Without it those functions throw. Define it in every translation unit or in none. |
| `-lws2_32 -lbcrypt` | required on Windows (add `-lcrypt32` for a static OpenSSL) |
| `-msse2 -mfpmath=sse -D_FILE_OFFSET_BITS=64 -D_TIME_BITS=64` | required on 32-bit x86, see below |
| `KIRITO_SANITIZER_BUILD` | defined by `common.hpp` when Address- or ThreadSanitizer is on: it lowers the depth limits and bypasses the object pool. Never define it yourself. |
| `KIRITO_GCOV_DUMP` | internal to Kirito's coverage build (`coverage.sh`): flushes the coverage counters before `sys.exit`. Never define it yourself. |

A few usage rules that cannot be reported by throwing, such as [adding to a non-innermost
`RootScope`](#the-rooting-rule), are checked in every build, `-DNDEBUG` included: a violation prints `kirito: invariant
violated: <rule>` to standard error and aborts the process, since going on would corrupt the roots.

The library reads no environment variable of its own. `KIRITO_PATH`, `KIRITO_GC_THRESHOLD`,
`KIRITO_NO_INLINE` and `KIRITO_HASH_SEED` belong to the `ki` program: an embedder calls `addLibPath`,
`setGcThreshold` and `setInliningEnabled` instead, and fixes the seed of `Dict` and `Set` bucket placement by
constructing `KiritoVM(seed)` or `KiritoDispatcher(seed)` (every VM of that dispatcher, workers included, uses
it). Without a seed, each VM draws its own from the operating system.

### 32-bit targets

Kirito runs on 32-bit x86 Linux and Windows with the same results as on 64-bit. Your C++ code has to
respect a few differences:

- **Flags.** `-msse2 -mfpmath=sse` gives IEEE double arithmetic and `-D_FILE_OFFSET_BITS=64` gives 64-bit
  file offsets; on Linux the build stops on a `static_assert` without them. `-D_TIME_BITS=64` is not checked: without
  it, 32-bit glibc times end in 2038. Kirito's CMake build passes all four, on Windows too.
- **`Integer` is 64-bit, `size_t` is not.** Read with `int64_t n = v.asInt()`. To use it as a size or an
  index, convert with `toSize(n)` (`common.hpp`), which saturates, so that the bounds check after it still
  rejects an oversized value. A plain cast turns 2³² + 1 into 1.
- **`hash()` returns `HashValue`, not `std::size_t`.** `HashValue` is 64 bits everywhere; on a 64-bit target
  it *is* `std::size_t`, so an override declared with `std::size_t` compiles there and fails on 32-bit.
- **Memory and stack.** One process has 2 to 4 GB of address space, and every thread reserves its whole stack
  from it. See [Stack and recursion limits](#stack-and-recursion-limits).

Serialized data, `hash.hash` values and seeded `Random` sequences are the same on both kinds of target.

### Naming convention

Names you expose to Kirito code should follow its style, **all lowercase, no underscores** (`gettempdir`,
`startswith`, `symmetricdifference`), so a user can't tell your extension from a built-in. C++ identifiers
follow ordinary C++ style.

---

## 2. Entry points

### `KiritoDispatcher` (in `dispatcher.hpp`) — the recommended way

Owns the main VM plus the machinery for worker VMs (the [`parallel`](stdlib.html#parallel) module)
and cross-VM primitives. It starts no thread until Kirito calls `parallel.spawn`, so use it
even for a single-threaded embed and get `parallel` for free.

```cpp
class KiritoDispatcher {
public:
    KiritoDispatcher();
    explicit KiritoDispatcher(std::optional<std::uint64_t> hashSeed);   // one bucket seed for every VM; nullopt: each its own
    ~KiritoDispatcher();                            // calls shutdown()
    KiritoDispatcher(const KiritoDispatcher&) = delete;
    KiritoDispatcher& operator=(const KiritoDispatcher&) = delete;

    KiritoVM&        mainVM();                       // constructed + configured on first use

    // settings for the main VM and every worker spawned afterwards
    void             addLibPath(const std::string& d);
    void             setMaxCallDepth(std::size_t n); // 0 = the VM default (1000); never passed to a VM as 0
    void             setGcThreshold(std::size_t n);  // 0 = pin nothing; else checked like the VM's
    void             setInliningEnabled(bool on);

    void             shutdown();                     // idempotent; wakes blocked workers, joins all
    static unsigned  cpuCount();                     // hardware threads (min 1)

    // the rest serves the `parallel` module: see Section 17
};
```

What it does beyond a plain `KiritoVM`:

- **It configures the VM.** `mainVM()` installs the `parallel` module, which a bare `KiritoVM` lacks.
- **It forwards settings.** Set import paths, the depth limit, the GC threshold and inlining on the
  *dispatcher*, not on the VM, and worker VMs get them too.
- **Its teardown cannot deadlock.** `shutdown()` first aborts every blocked queue, lock, event, semaphore and
  barrier, then joins the threads. It does not stop a worker that is computing: it waits for it to finish.

> **Worker VMs have only the standard library.** What you register on the main VM (`install<T>()`,
> `registerModule`, `registerGlobal`) does not exist in a worker. A spawned function's *whole file* is
> loaded again in the worker, so a file that uses your C++ module or global cannot contain functions passed to
> `parallel.spawn`. Keep those functions in a file that uses only the standard library and `.ki` modules.

The `ki` program runs every script this way. The cross-VM primitives themselves are in
[Section 17](#17-multiprocessing-internals).

### `KiritoVM` (in `vm.hpp`) — the interpreter you drive

You drive Kirito through the `KiritoVM&` returned by `dispatcher.mainVM()`. The most commonly used
methods, grouped by role:

| Role | Method | Purpose |
|------|--------|---------|
| **Run code** | `runSource(src, chunkName = "<main>")` | Run a chunk in a **fresh** module scope; returns the value of its last expression, or `None`. |
| | `runRepl(src)` | The same, in one scope that persists across `runRepl` calls. |
| | `stringify(h)` | The `String()` of any value — what `io.print` shows. |
| **Build values** | `makeInt(int64_t)` / `makeFloat(double)` / `makeBool(bool)` / `makeString(std::string)` | Make a Kirito value from a C++ scalar. `makeString` takes UTF-8 only: other bytes throw `'utf-8' codec can't decode the bytes of a new String at byte <n>: invalid UTF-8 byte sequence`. |
| | `none()` | The interned `None` handle. |
| | `alloc(std::unique_ptr<Object>)` | Hand any `Object` to the VM; used for your own types. For built-in types prefer `Value(vm, x)` and the wrappers `List`/`Dict`/`Set`/`String`/… ([Section 5](#5-working-with-values-the-value-api)). |
| **Register** | `registerGlobal(name, handle)` | Bind a name visible in all code, like a built-in. |
| | `install<T>()` | Install a `NativeModule` subclass ([Section 7](#7-extending-adding-a-module)). |
| | `registerSourceModule(name, src)` | Install a module whose body is Kirito source. |
| | `addLibPath(dir)` | Add an import search directory (prefer the dispatcher's version). |
| | `setArgs(argv)` | Set `arglist` for a directly-run file. An argument that is not UTF-8 throws `'utf-8' codec can't decode command-line argument <n> at byte <b>: ...` (`<n>` from 1) and leaves `arglist` as it was. |
| **Introspect** | `arena()` | The `ObjectArena` ([Section 16](#16-objectarena-in-arena-hpp)). |
| | `dispatcher()` | The owning `KiritoDispatcher*`, or `nullptr` for a bare VM. |

Because every `runSource` call starts with a fresh module scope, a `var` from one call is not visible in the
next. Share values with `registerGlobal`, return them, or use `runRepl`. The full surface is in
[Section 15](#15-kiritovm-full-surface).

`runSource` reports errors by throwing ([Section 4](#4-errors)). It does not print static-analysis warnings;
[run the analyzer](#static-analysis-in-analyzer-hpp) if you want them.

### A bare `KiritoVM`

Without `parallel` and worker threads, construct a `KiritoVM` directly and use the same surface:

```cpp
KiritoVM vm;                                            // no `parallel` module
vm.install<StatsModule>();                              // your own modules still work
Handle r = vm.runSource("import(\"stats\").mean([2, 4, 6, 8])\n");
```

The constructor already registers the built-ins and the standard library. Only `import("parallel")` fails,
because the dispatcher provides it. The test `tests/integration/embed_demo.cpp` uses this form.

### Threads

- **One thread per VM.** Nothing in a `KiritoVM` is synchronized. Create, use and destroy a VM on the same
  thread. With a dispatcher, the main VM is created by the first call of `mainVM()` or `addLibPath()`.
- **Never pass a `Handle` or a `Value` to another thread or another VM.** Send plain C++ data, or bytes made
  by `dumpfmt::write(vm, handle)` and read back by `dumpfmt::read(vm, blob)` (the [`dump`](stdlib.html#dump)
  format). A `Value` knows its VM, so every `Value` operation that takes a second `Value` (an operator,
  `equals`, `contains`, `setAttr`, `call({...})`, `Value(vm, value)`, a `List` / `Dict` / `Set` constructor,
  insertion or lookup) throws `<operation>: the Value belongs to another KiritoVM` when the two VMs differ. A
  raw `Handle` is only an index into one VM's arena and carries no VM, so another VM's `Handle` cannot be
  detected: it names an unrelated object there, or a stale slot (`dangling handle`).
- Several VMs on *one* thread are fine, and they may be destroyed in any order.
- Several dispatchers in one process are independent, each with its own main VM and workers.

### Isolation is not a sandbox

VMs share no Kirito state, but a script has all the rights of your process: `io`, `path`, `net` and `sys` reach
the files, the network and other programs, and `sys.exit()` ends your whole process without running destructors.
You can replace a module before its first import, for example to
disable it:

```cpp
vm.registerModule("sys", [](KiritoVM&) -> Handle {
    throw KiritoError("module 'sys' is disabled in this application");
});
```

There is no limit on run time or memory, and no call to stop a running script. Run untrusted code in a separate
process with operating-system limits.

### Stack and recursion limits

Deep Kirito recursion uses the native stack. Two limits turn it into the catchable error
`maximum recursion depth exceeded`, whichever is reached first:

| Setter | Default | Under a sanitizer |
|---|---|---|
| `setMaxCallDepth(n)`: nested calls | 1000 | 350 |
| `setMaxStackBytes(n)`: native stack used since the outermost call | 6 MB | 6 MB |

Both setters take a limit of at least 1: 0 would refuse every call, so it throws `setMaxCallDepth: the limit must be
at least 1, got 0` (or `setMaxStackBytes: ...`) and keeps the limit in force. The dispatcher's `setMaxCallDepth(0)`
means the default instead, on the main VM and on every worker alike.

Parsing a module or a deserialized function may only start while half of the byte limit is free: source text nested to
the parser's limit needs up to 4 MB.

The defaults suit an 8 MB stack, the usual size on Linux. **On a smaller stack the program crashes before
the limit is reached**: the main thread on Windows has 1 to 2 MB, and the threads you create on some systems have
less. (`parallel` workers get at least 8 MB, except on Windows, where they get the size the program is linked
with.) Either give the thread more stack (`ki` links with 64 MB on 64-bit Windows and 16 MB on 32-bit), or lower
the byte limit to leave about 2 MB free:

```cpp
vm.setMaxStackBytes(2 * 1024 * 1024);   // for a 4 MB stack
```

The parser has its own fixed limit of 2000 nested levels (250 under a sanitizer), which needs a few MB of stack.
`setMaxStackBytes` exists only on the VM; the dispatcher does not forward it to workers.

### The `parallel` embedding pattern

**A function passed to `parallel.spawn` must be defined in a loadable `.ki` file**, because a worker VM reads
that file again and finds the function by its position. Its arguments and its result must be serializable. So run
the script *from a file* and give `runSource` the real path:

```cpp
// worker.ki on disk:
//   var parallel = import("parallel")
//   var square = Function(x): return x * x
//   if argmain:                               # a worker loads this file too: it must not spawn again
//       var tasks = []
//       for i in range(8):
//           tasks.append(parallel.spawn(square, i))
//       var total = 0
//       for t in tasks:
//           total = total + t.join()
//       import("io").print(total)             # 140

KiritoDispatcher dispatcher;
KiritoVM& vm = dispatcher.mainVM();
dispatcher.addLibPath(".");                        // workers inherit the import path
std::ifstream in("worker.ki");
std::stringstream ss;
ss << in.rdbuf();
vm.runSource(ss.str(), "worker.ki");                // the real path lets a worker re-read `square`
```

A program in an inline string can still use every other feature. See the [`parallel`](stdlib.html#parallel)
reference and the [Concurrency](bonus-06-concurrency.html) lesson for the full model.

---

## 3. Handles and GC lifetime

**Understand this section before anything else in the extension API** — every value the C++ side
sees is a `Handle`, and the garbage collector has one rule you have to follow to use
them safely.

### What a `Handle` is

```cpp
struct Handle {                                     // handle.hpp
    uint32_t slot = 0;
    uint32_t generation = 0;
    bool operator==(const Handle&) const = default;
};
```

An **opaque reference** to a value living in a `KiritoVM`'s `ObjectArena`. Trivially copyable, 8 bytes. The
arena owns the actual `Object`; you reach it through `vm.arena().deref(h)`, which throws when the handle is
stale. `std::hash<kirito::Handle>` is defined, so a `Handle` can be a key of an unordered map or set.

Two Kirito names for one value (`var b = a`) hold the same `Handle`. That's why mutating a shared List through
one name is visible through the other.

### The `Handle{}` sentinel

A default-constructed `Handle{}` means **"no handle"** (for example `ClassValue::base` of a class without a
base). The arena never gives generation 0 to a live object, so `h == Handle{}` or `h.generation == 0` is a
reliable test. Slot 0 alone is not: it holds a real object. Dereferencing the sentinel throws.

### Stale handles are detected

Every arena slot carries a **generation counter**, bumped when the collector frees the slot. Dereferencing a
handle with an old generation throws `KiritoError("dangling handle (stale generation)")` instead of
returning a wrong value. If you see this error, the fix is always the same: root the handle across the
allocating call that reclaimed it (see [the rooting rule](#the-rooting-rule)).

A call that stores a `Handle` you pass, or hands it on, checks it first, so the mistake shows where it is made:
`List::push` / `List::set`, `Dict::set`, `Set::add`, `Value::setAttr`, the `List` / `Dict` / `Set` constructors,
`Value::call({...})`, `registerGlobal`, `registerClass` and `ModuleBuilder::value` throw `<operation>: the Handle is
empty or stale` for `Handle{}` or a collected handle, and store nothing. `vm.arena().requireLive(h, "op")` is that
check, for your own code. The raw classes (`ListVal::append`, `DictVal::set`, `ModuleValue::setMember`, …) do not
check.

### The collector

Kirito's GC is a **non-moving generational mark-sweep**. New values are *young*; a cheap **minor** collection
scans only the young ones and turns the survivors *old* in place. A rarer **major** collection scans
everything. Objects never move, so a `Handle` stays valid for as long as its object lives.

Collections start inside `vm.alloc` and everything that allocates, so **any allocating call may collect**. What
you must do is small:

- **Root** every handle you hold across an allocating call, as described below. The root kinds protect against
  both kinds of collection.
- **The write barrier is automatic** for the built-in containers: `list.push(v)`, `dict.set(k, v)`,
  `instance.setAttr(...)` and the raw `ListVal::append` / `DictVal::set` / `SetVal::add` all record the store.
  Only [your own types that store handles](#types-that-hold-kirito-values) must report their stores themselves.

`vm.gcMinorCount()`, `vm.gcMajorCount()` and the other [statistics](#15-kiritovm-full-surface) show the
cadence. To find rooting mistakes, run your tests with `vm.setGcThreshold(1)`, which collects at every
allocation.

### Handle equality is identity

`h1 == h2` is true **iff both name the same object**. Two Strings built separately from the same text have
different handles. Compare their *values* with `Value(vm, h1) == Value(vm, h2)`, which is Kirito's `==`.

Some values are interned, so equal values do share one handle: `None`, `True`, `False`, `...` (the Ellipsis)
and the Integers from -256 to 256.

### Handle vs Value — when to use which

Use **`Handle`** to pass a value on: it is the return type of every native function and the argument of
`registerGlobal`, `ModuleBuilder::value`, `ListVal::append` and similar functions.

Use **`Value`** ([Section 5](#5-working-with-values-the-value-api)) to read a value or build one:
`Args a(vm, raw, "myFn"); a.at(0).asInt("count")` instead of a cast around `vm.arena().deref(h)`.

`Value` converts implicitly to `Handle`, and `Value(vm, h)` wraps a stored `Handle` for reading.

### The rooting rule

The one thing you have to remember about GC lifetime:

> **A Handle held in a C++ local is NOT itself a GC root.** If you keep one across a later call that can
> allocate — `runSource`, `alloc`, `makeString`, calling any Kirito function — the object may be reclaimed, and
> the next dereference throws the dangling-handle error.

Root the handle for the window you need it. `RootScope` is the standard idiom:

```cpp
struct RootScope {                              // vm.hpp
    explicit RootScope(KiritoVM& v);
    ~RootScope();                                // drops every handle added
    Handle add(Handle h);                        // add & return, so it fits inline
    void addAll(const std::vector<Handle>& hs);
};
```

```cpp
RootScope rs(vm);
Handle preserved = rs.add(vm.runSource("[1, 2, 3]\n"));   // survives the next line's allocations
vm.runSource("List(range(100000))\n");
vm.registerGlobal("prev", preserved);                      // still live
```

Add only to the **innermost** open scope. All scopes share one stack, so a handle added to an outer scope
from inside an inner one (a callback of an iteration helper, say) goes when the inner scope ends. Every build checks
this and aborts (`kirito: invariant violated: add to the innermost RootScope only`). An accumulator updated from such a
callback belongs in an `AuxRoots<N>`, a fixed set of root slots: `AuxRoots<1> best(vm); ... best[0] = h;`.

The arguments of a native function are rooted by its caller until it returns, and the value you return needs no
root either. A handle that you *create* inside and keep across another allocation does.

**Choose the root by how long the value must live:**

| The value… | Root it with |
|---|---|
| is an argument of your native function, or is created and immediately returned | *nothing* |
| is held across another allocating call **within one function** | **`RootScope`** — `rs.add(h)` |
| is updated from **inside a callback** or nested scope | **`AuxRoots<N>`** — `roots[0] = h` |
| is a container you're building | the **`List` / `Dict` / `Set` / `String` / …** wrappers root themselves (see [Constructing values](#constructing-values)) |
| is **stored** in a long-lived C++ object (a member, a `std::vector`, a registry) | **`PinnedHandle`** (value.hpp) |
| is held by a Kirito object of your own type | its `children()` ([Section 8](#types-that-hold-kirito-values)) |
| is bound for the program's use | **`registerGlobal(name, h)`** |

`PinnedHandle` is the one to reach for the moment a handle outlives the call that made it: a `RootScope`
can't be a class member, and the collector does not see a bare `Handle` member. It is an owning root: copies
hold independent pins and moves transfer the pin.

```cpp
class PinnedHandle {                      // value.hpp
public:
    PinnedHandle();                       // empty
    PinnedHandle(KiritoVM& vm, Handle h); // pins h
    explicit PinnedHandle(const Value& v);
    // copyable (each copy pins again) and movable (the pin moves)
    void      reset();                    // release the pin now; idempotent
    bool      pinned() const;
    Handle    handle() const;   operator Handle() const;
    KiritoVM& vm() const;                 // throws on an empty one
    Value     value() const;              // a view; this PinnedHandle keeps the object alive
};
```

```cpp
class Engine {
    KiritoVM&    vm_;
    PinnedHandle policy_;                 // a compiled Function, kept across MANY calls — safe
public:
    Engine(KiritoVM& vm, Handle policy) : vm_(vm), policy_(vm, policy) {}
    Value run(Value arg) { return policy_.value().call({arg}); }
};
```

`value()` gives a `Value` view, `handle()` (or the implicit conversion) the `Handle`, `pinned()` tells whether
it holds anything, and `reset()` releases the pin early. On an empty `PinnedHandle` (default-constructed,
reset or moved from), `handle()` is the empty `Handle{}` (never the handle it released), and `value()` and `vm()`
throw `empty PinnedHandle (no VM)`. **Destroy every `PinnedHandle`
and every `Value` before the VM**: both call into it when they release their pin.

`GcPauseScope` (vm.hpp) switches automatic collection off for its lifetime and then restores the previous
setting. Use it for a batch of allocations where rooting each value would be impractical.

### Never keep raw pointers

Hold `Handle`s and dereference at the point of use. An `Object&` is valid only while something roots its handle,
and it has none of the generation check's protection. The same goes for references *into* a value: a call into
Kirito code may append to the List whose `elems` you are walking.

---

## 4. Errors

Two exception types cross the C++/Kirito boundary. Both derive from `std::exception`, so
`catch (const std::exception&)` catches everything when the message is all you need.

```
std::exception
  └── KiritoThrow          (Handle value; the raw Kirito `throw <value>`)
        └── KiritoError    (adds std::string message; the C++-side diagnostic)
```

Because `KiritoError` **is-a** `KiritoThrow`, list `catch (KiritoError&)` **before**
`catch (KiritoThrow&)` at any site that treats them differently.

```cpp
class KiritoThrow : public std::exception {    // exceptions.hpp
public:
    KiritoThrow(Handle v, SourceSpan s = {});
    Handle value{};                             // the value the user threw
    SourceSpan span{};                          // throw / assert site
    std::string file;                           // defining chunk of the throwing function
    std::vector<TraceFrame> traceback;          // filled as the throw unwinds
    int depth = -1;                             // call depth of the throw (used by iterators)
    const void* tracedFrame = nullptr;          // the VM frame last added to traceback (a finally re-raises it there)
    const char* what() const noexcept override; // returns "Kirito value thrown"
};

class KiritoError : public KiritoThrow {       // exceptions.hpp
public:
    explicit KiritoError(std::string message, SourceSpan sp = {});
    const char* what() const noexcept override; // returns the message
    const std::string& message() const noexcept; // the same, also if it contains a NUL
};
```

- **`KiritoError`** is what the C++ side throws for parse and compile errors, type mismatches, division by
  zero, out-of-range indices and bad arguments. Its `value` is the empty `Handle{}`. `span` is 1-based;
  line 0 means "no position", as in an error thrown outside Kirito code. `file` is the chunk name the
  position belongs to, which may be an imported module rather than the chunk you ran.
- **`KiritoThrow`** is a Kirito `throw <value>` on its way up. `what()` is a fixed label; show the
  payload with `vm.stringify(t.value)`. Root `t.value` before you allocate.
- **`runSource` converts** an uncaught Kirito `throw` into a `KiritoError` with the message
  `uncaught exception: <value>`, keeping span, file and traceback. A plain `KiritoThrow` reaches you only from
  direct calls (`Value::call`, operators, attribute access, `applyCall`).
- Any other `std::exception` thrown by a native function passes through `runSource` **unchanged**, so always
  keep a `catch (const std::exception&)`.

`e.traceback` holds the call chain, innermost frame first; `formatTraceback(e.traceback)` renders it.
`vm.lastTraceback()` is a different thing: the chain of the last error that Kirito code *caught*, which is what
`sys.traceback()` shows.

### The single-arm minimum

```cpp
try {
    vm.runSource(source, "<embedded>");
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
}
```

### The full pattern — separate arms for detail

```cpp
try {
    engine.runUserQuery(...);
} catch (const KiritoError& e) {                       // parse / type / native errors
    std::fprintf(stderr, "%s%s:%u:%u: %s\n", formatTraceback(e.traceback).c_str(), e.file.c_str(),
                 unsigned(e.span.line), unsigned(e.span.col), e.what());
} catch (const KiritoThrow& t) {                        // Kirito `throw <value>` mid-call
    std::fprintf(stderr, "user throw: %s\n", vm.stringify(t.value).c_str());
} catch (const std::exception& e) {                     // any other native failure
    std::fprintf(stderr, "%s\n", e.what());
}
```

### Kirito catching your `std::exception`

A Kirito `try`/`catch` catches anything derived from `std::exception` that a native throws. A `KiritoError`
arrives as a `String` with its `message()` (whole, also past a NUL byte in it), any other C++ exception with its
`what()` text; bytes in either that are not UTF-8 show as `\xhh`:

<!--norun (boom is a native function that throws std::runtime_error("native boom"))-->
```kirito
try:
    boom()
catch String as e:
    io.print("failed: " + e)            # failed: native boom
```

To let a script select the handler by type, throw a Kirito value instead:
`throw KiritoThrow(instance)`, where `instance` is the handle of any value, such as an instance of a Kirito class.

---

## 5. Working with values — the `Value` API

The ergonomic layer, and where most extension code lives. Every Kirito builtin has a matching C++
wrapper — `Bool`, `Integer`, `Float`, `String`, `Bytes`, `List`, `Dict`, `Set` — all derived from a
polymorphic `Value` base. Two habits carry the whole API:

- **Peek then wrap**: `arg.isDict()` then `Dict d = arg.asDict()` gives you a thin
  `(vm, handle)` view over the same object — no copy of the data.
- **Construct through constructors**: `Value(vm, 42)`, `String(vm, "hi")`,
  `List(vm, {1, "a", 3.14})`, `Dict(vm, {{"k", 1}, {"n", "s"}})`, `Set(vm, {1, 2, 3})`,
  `Value::None(vm)`.

Every wrapper converts implicitly to `Handle` (via `operator Handle()`), so this API interoperates
with the raw protocol without conversions. This section is itself high → low: the [`Value`
base](#the-value-base) is the one surface every value shares; the [type
reference](#type-reference) is the per-builtin extras; [`Args`](#args-reading-a-native-function-s-positional-arguments)
and the [walkthrough](#end-to-end-walkthrough) are how it comes together in a native function.

### When to hold a Kirito value in C++

The built-in Kirito types — the collections `ListVal` / `DictVal` / `SetVal`, the sequences `StrVal`
/ `BytesVal`, and the scalars `IntVal` / `FloatVal` / `BoolVal` / `NoneVal` — are not just what
Kirito code sees; each is a perfectly good general-purpose value for any C++ code that lives
alongside the interpreter. Reach for them (through the `Value` / `List` / `Dict` / `Set` API) when:

- **The data will cross the boundary later.** Storing it as a Kirito value from the start means no
  `std::…` → Kirito conversion when you cross.
- **You want structural equality, hashing, and stringification for free.** Every container's
  `equals` and `str` walks the tree correctly (cycle-guarded, depth-bounded), so nested
  Dicts compare and print with no extra code. Scalars also hash.
- **You want the code-point-aware String.** `String` holds UTF-8 but `s[i]` indexes by **code
  point** — the right unit for anything user-facing. `std::string` gives you bytes, which
  mishandles every non-ASCII character. `.size()` counts code points; raw UTF-8 bytes still
  available via `.utf8()` / `.asStringRef()`; free UTF-8 helpers in `builtins.hpp`
  (`utf8Length` / `utf8Starts` / `utf8DecodeAt` / `utf8Encode` / `utf8ToUpperCp` / `utf8ToLowerCp`)
  let you do the same code-point work on any `std::string`.
- **`Bytes`** is the byte-exact counterpart to `String` — the right type for binary I/O.
- **GC-managed ownership.** No `unique_ptr` / `shared_ptr` bookkeeping.

Fall back to `std::vector` / `std::unordered_map` / `std::string` / raw scalars only when the
value stays purely on the C++ side.

> **Storing one across time?** A **freshly-built** wrapper (`List(vm, …)`, `String(vm, …)`, `Value(vm,
> 42)`) self-pins, so keeping it as a member is safe. But a wrapper that merely **views** an existing
> handle (`Value(vm, h)`, `arg.asDict()`) does *not* pin — and a bare `Handle` never does. To hold
> either in a long-lived C++ object, wrap it in a **`PinnedHandle`** (the RAII GC root); see
> [The rooting rule](#the-rooting-rule).

### The `Value` base

`Value` is the polymorphic base of every wrapper, so **everything below works on a `Bool`, a
`String`, a `List`, a `Dict` — any of them.** Ask "what kind am I?", read a scalar out, peek-and-wrap
into a typed view, apply an operator, hash it, call it, get/set an attribute. The [per-type
extras](#type-reference) are layered on top of exactly this.

```cpp
class Value {                                  // value.hpp
public:
    Value();                                    // empty view (unusable — for slot init)
    Value(KiritoVM& vm, Handle h);              // view an existing, already rooted handle
    Value(KiritoVM& vm, T x);                   // new value from bool / int / … / double / text / nullptr
    Value(KiritoVM& vm, const W& wrapper);      // a wrapper (String, List, …) of this VM, as a Value
    static Value None(KiritoVM& vm);
    static Value adopting(KiritoVM& vm, Handle fresh);   // view a new, unrooted handle AND root it

    // conversions
    operator Handle() const;
    Handle       handle() const;
    KiritoVM&    vm() const;

    // introspection
    ValueKind    kind() const;
    std::string  typeName() const;
    bool         truthy() const;
    std::string  str() const;                    // via vm.stringify

    // type tests
    bool isNone() const;    bool isBool() const;     bool isInt() const;
    bool isFloat() const;   bool isNumber() const;   bool isString() const;
    bool isBytes() const;   bool isList() const;     bool isDict() const;   bool isSet() const;

    // scalar reads — `who` names the caller in the error message
    int64_t             asInt      (const char* who = "value") const;
    double              asFloat    (const char* who = "value") const;   // Integer or Float
    bool                asBool     (const char* who = "value") const;
    const std::string&  asStringRef(const char* who = "value") const;   // raw UTF-8 bytes

    // peek + wrap into a typed view — throws on wrong kind; the tryX form returns std::nullopt
    Bool    asBoolV  (const char* who = "value") const;   std::optional<Bool>    tryBoolV()   const;
    Integer asInteger(const char* who = "value") const;   std::optional<Integer> tryInteger()const;
    Float   asFloatV (const char* who = "value") const;   std::optional<Float>   tryFloatV() const;
    String  asString (const char* who = "value") const;   std::optional<String>  tryString() const;
    Bytes   asBytes  (const char* who = "value") const;   std::optional<Bytes>   tryBytes()  const;
    List    asList   (const char* who = "value") const;   std::optional<List>    tryList()   const;
    Dict    asDict   (const char* who = "value") const;   std::optional<Dict>    tryDict()   const;
    Set     asSet    (const char* who = "value") const;   std::optional<Set>     trySet()    const;

    // universal reads
    std::size_t         len() const;                                 // any type with a length
    std::vector<Value>  items() const;                               // iterate any iterable
    bool                equals(const Value& other) const;            // Kirito's ==, like operator==

    // operators — delegate to applyBinaryOp / applyUnaryOp so semantics match Kirito EXACTLY
    // (the same overflow error, true-division /, exact IEEE-754 ==, per-type dispatch).
    Value  operator+ (const Value&) const;   Value  operator- (const Value&) const;
    Value  operator* (const Value&) const;   Value  operator/ (const Value&) const;
    Value  operator% (const Value&) const;   Value  operator- ()             const;   // unary neg
    Value  floordiv  (const Value&) const;   Value  pow       (const Value&) const;   // `//` and `**`

    bool   operator==(const Value&) const;   bool   operator!=(const Value&) const;
    bool   operator< (const Value&) const;   bool   operator<=(const Value&) const;
    bool   operator> (const Value&) const;   bool   operator>=(const Value&) const;

    explicit operator bool()        const;   bool   operator!()             const;   // truthiness
    bool   contains  (const Value&) const;                            // the `in` operator
    HashValue hash() const;                                           // 64-bit; throws on unhashable

    // callable & attribute access — through the object protocol
    Value  call    (std::span<const Handle> args) const;
    Value  call    (std::initializer_list<detail::Anything> args) const;  // call({1, "x", …})
    Value  getAttr (std::string_view name) const;
    void   setAttr (std::string_view name, const Value& v) const;

    // convenience shortcuts — read a container directly without an explicit .asList()/.asDict()
    // (they throw if the value isn't the right container). `bound()` tests for the empty view.
    Value  at   (std::ptrdiff_t i) const;                          // any indexable value (negatives OK)
    bool   has  (std::string_view key) const;                      // dict has key
    Value  get  (std::string_view key) const;                      // dict get (throws if absent)
    Value  get  (std::string_view key, Value dflt) const;          // dict get with default
    std::vector<std::pair<Value, Value>> pairs() const;            // dict [key, value] pairs
    bool   bound() const;                                          // false for a default-constructed Value
};
```

Calling any accessor of an empty (default-constructed) `Value` is an error; check `bound()` first.

**Operators match Kirito bit-for-bit.** `a + b`, `a < b`, `a == b` in C++ route through the same
`applyBinaryOp` / `applyUnaryOp` the bytecode VM uses, so you inherit the Integer overflow error, true-division
`/`, exact IEEE-754 `==`, Set algebra on `-`/`<`/`<=`, list concatenation on `+`, and every user
`_add_` / `_lt_` override — no separate code path to keep in sync. `//` and `**` have no C++ operator,
so they are the named members `floordiv` / `pow`. `explicit operator bool()` means `if (v)` and `!v`
work (mirroring Kirito's `if v:` / `not v`) but a `Value` never *implicitly* decays to `bool` in
arithmetic.

**`.items()` gotcha.** On a **String**, `.items()` iterates code point by code point (each element
is a single-character `Value`); on a **Dict**, it yields the **keys**, not the pairs. If your
native expects a *List*, check `.isList()` before iterating — a Kirito caller passing a bare
String otherwise silently unpacks into its characters:

```cpp
if (!r.isList()) throw KiritoError("rule must return a List, got '" + r.typeName() + "'");
```

### Constructing values

Three routes, no free functions:

```cpp
// 1. Primitives — Value(vm, x) picks the Kirito type from the C++ type.
Value  n   (vm, 42);              // Integer      (also long / unsigned / … )
Value  pi  (vm, 3.14159);         // Float
Value  yes (vm, true);            // Bool
Value  name(vm, "Ada");           // String       (const char* / std::string / std::string_view)
Value  nil = Value::None(vm);     // None          (Value(vm, nullptr) also works)

// 2. Typed constructors — when you want the typed view straight away.
Integer i(vm, 42);   Float f(vm, 2.5);   Bool b(vm, true);   String s(vm, "hi");   Bytes raw(vm, blob);

// 3. Collections — from an initializer list mixing any C++ primitive or existing Value.
List nums(vm, {1, 2, 3});                             // List of Integer
Set  tags(vm, {"blue", "fast"});                      // Set of String
Dict cfg (vm, {{"name", "Ada"}, {"nums", nums}});     // Dict {String: Value}
```

The initializer list can't see the container's VM, so each element is a `detail::Anything` — a tiny
deferred holder that materialises into a `Handle` (via `vm.makeInt` / `makeString` / … or straight
through for an existing `Value`/`Handle`) inside the constructor, which does have the VM. That is why
`{1, "a", 3.14, someValue}` type-checks with mixed element types. A `Handle` or `Value` in the list is rooted before
the first element is made, so one handle fresh from `vm.makeString(...)` may stand anywhere in it. Two such calls in
one list are not safe: C++ evaluates both before the constructor runs, and the second may collect the first. The same
goes for the arguments of any call: in `d.set(String(vm, "k"), vm.makeString("v"))` C++ may make the raw handle
first and then the `String`, whose allocation collects it. Make the other argument first (`String key(vm, "k");
d.set(key, vm.makeString("v"));`) or root the handle.

Integers are converted to `int64_t`: an unsigned value above 2⁶³ - 1 throws `KiritoError` (`integer overflow`)
instead of becoming a negative `Integer`.

**New values root themselves; views don't.** A constructor that ALLOCATES (`List(vm)`, `Dict(vm, {…})`,
`String(vm, "hi")`, `Integer(vm, 42)`, …) roots the object for as long as the wrapper or any copy of it lives. So
do the results of operators, `call`, `getAttr`, `Value::at(i)`, `pop`, and the elements of the snapshots `items()`
(of a Value or a Set) and a Dict's `keys()`, `values()` and `pairs()`: they stay valid after the container is
changed or cleared. You can return such a
wrapper from a function, store it in a `std::vector`, or keep it across another `runSource`.

A constructor that merely VIEWS a handle (`Value(vm, h)`, `Dict(vm, h)`, `arg.asDict()`, `xs[i]`, `d["k"]`,
`d.at(key)`, `get(key)`) does not:
the object must be reachable some other way, as an argument, a container element or a global is. For a **new** handle
from a raw function, such as `runSource` or `applyCall`, write `Value::adopting(vm, h)`.

> **A typed view does not share the root of the Value it came from.** `v.asBytes()`, `v.asDict()`, `v.asList()`, …
> are views: they keep nothing alive. While `v` lives, its own root covers them; once `v` is gone (a local that went
> out of scope, a temporary), the view dangles at the next collection. Keep the owning `Value`, not the view:

```cpp
// WRONG: `r` roots the result; the returned Bytes is a view of it, and `r` dies at the closing brace.
Bytes encode(const Value& encoder, const Value& msg) {
    Value r = encoder.call({msg});
    return r.asBytes("encode");
}
// RIGHT: return the owning Value; the caller takes the view while it holds it.
Value encode(const Value& encoder, const Value& msg) { return encoder.call({msg}); }
Value blob = encode(encoder, msg);
Bytes b = blob.asBytes("encode");          // valid as long as `blob` lives
// RIGHT, for a member that must outlive the call: pin it.
PinnedHandle state_{blob};                 // state_.value().asBytes() each time you read it
```

The same goes for `ctx_ = next.asDict()` kept in a member: store a `PinnedHandle` (or the owning `Value`)
instead, and take `asDict()` when you read it.

### Type reference

Each wrapper **is-a `Value`**, so it carries the entire surface above; the declarations below show only
what each type *adds*. Where a wrapper declares a member of the same name, the `Value` forms stay available
beside it: `d.at(0)` indexes a Dict by the Integer key 0 and `d.get("k")` reads like `d["k"]`, while
`s.contains(v)` on a String takes text or a `Value`. Copying one is O(1) and never copies the data. A wrapping
constructor takes an optional third argument `const char* who` and throws `<who> expected <T>, got '<actual>'` on a
kind mismatch (`who` defaults to the type name, `Dict(vm, h, "config")`). Each wrapper also has a default constructor that makes an
empty view.

#### `Bool`

Kirito's boolean. `if (b)` / `!b` / `static_cast<bool>(b)` work (the `operator bool` is `explicit`,
like `Value`'s), but a `Bool` never silently decays to `bool`/`int` in arithmetic — read the raw
value with `.value()`.

```cpp
class Bool : public Value {
    explicit Bool(KiritoVM& vm, bool v);
    Bool(KiritoVM& vm, Handle h);          // wrap; throws if not a Bool
    bool value() const;
    explicit operator bool() const;        // contextual only (if/!/&&); use .value() for a raw bool
};
```
```cpp
Bool b = arg.asBoolV();
if (b) use(b.value());                     // uses operator bool()
```

#### `Integer`

64-bit signed on every target. Carries `.compare` — the same tolerance predicate as Kirito's `n.compare(m, …)` —
because `==` on numbers is exact.

```cpp
class Integer : public Value {
    explicit Integer(KiritoVM& vm, int64_t v);   // also int / long / unsigned variants
    Integer(KiritoVM& vm, Handle h);              // wrap; throws if not an Integer
    int64_t value() const;
    operator int64_t() const;                     // implicit -> int64_t
    bool compare(const Value& other, double reltol = 1e-9, double abstol = 0.0) const;
};                                                // other may also be a plain double or int64_t
```
```cpp
Integer n = arg.asInteger("count");
int64_t x = n;                             // implicit
Integer sum = (n + Value(vm, 1)).asInteger();   // operators live on the base
```

#### `Float`

IEEE-754 double, with the same tolerant `.compare` as `Integer`.

```cpp
class Float : public Value {
    explicit Float(KiritoVM& vm, double v);       // also float
    Float(KiritoVM& vm, Handle h);
    double value() const;
    operator double() const;
    bool compare(const Value& other, double reltol = 1e-9, double abstol = 0.0) const;
};
```
```cpp
Float f = arg.asFloatV();
if (f.compare(Value(vm, 0.1) + Value(vm, 0.2))) use(f.value());   // tolerant; `==` would be exact
```

#### `String`

Unicode text. Indexes and counts by **code point**; the raw UTF-8 is still one call away. Constructing one from
bytes that are not UTF-8 throws (see [`StrVal`](#strval-in-builtins-hpp)).

```cpp
class String : public Value {
    explicit String(KiritoVM& vm, std::string_view utf8);   // also const char* / std::string
    String(KiritoVM& vm, Handle h);
    const std::string& utf8() const;              // raw bytes — zero-copy (alias: value())
    std::size_t        size() const;              // code-point count (Kirito's len(s))
    bool               empty() const;
    String  operator[](std::ptrdiff_t i) const;   // 1-code-point String; negatives from the end
    bool    contains(std::string_view sub) const;   // also contains(const Value&), Kirito's `in`
    bool    startsWith(std::string_view p) const;
    bool    endsWith(std::string_view p) const;
    String  operator+(const String& rhs) const;   // concat (fast path; base + also works)
    bool    operator==(std::string_view rhs) const;   // compare to a literal; also (const char*), and !=
    operator std::string_view() const;                // implicit -> string_view
};
```
```cpp
String s(vm, "café");
s.size();          // 4 code points  (s.utf8().size() is 5 bytes)
s[-1].utf8();      // "é"
s.startsWith("ca");
```

#### `Bytes`

The byte-exact counterpart to `String` — for binary I/O. `b[i]` is the byte as an `int` (0–255).

```cpp
class Bytes : public Value {                      // methods defined in bytes.hpp
    explicit Bytes(KiritoVM& vm, std::string_view raw);   // also std::string
    Bytes(KiritoVM& vm, Handle h);
    const std::string& data() const;              // raw bytes — zero-copy
    std::size_t        size() const;
    bool               empty() const;
    int operator[](std::ptrdiff_t i) const;       // 0..255; negatives from the end
};
```
```cpp
Bytes b = arg.asBytes("data");
int first = b[0];
```

#### `List`

Ordered, mutable sequence. `xs[i]` reads (negatives from the end), `push`/`pop` mutate, range-for
iterates. The loop walks the live list: it checks the length at every step, so an element appended in the body is
visited and a list that gets shorter ends the loop. To walk a fixed, rooted snapshot, loop over `xs.items()`.

```cpp
class List : public Value {
    explicit List(KiritoVM& vm);                              // fresh empty
    List(KiritoVM& vm, std::initializer_list<detail::Anything> items);
    List(KiritoVM& vm, const std::vector<Handle>& handles);   // bulk
    List(KiritoVM& vm, Handle h);                             // wrap

    std::size_t size() const;   bool empty() const;
    Value  operator[](std::ptrdiff_t i) const;    // negatives from the end; throws out of range
    void   set (std::ptrdiff_t i, const Value& v);
    List&  push(const Value& v);                  // chainable append (also push(handle) / push(x))
    Value  pop();                                 // throws on empty
    bool   contains(const Value& v) const;        // by value-protocol equality
    void   clear();
    // range-for: for (Value e : xs) …
};
```
```cpp
List xs(vm, {10, 20, 30});
xs.push(40);
xs[-1].asInt();                    // 40
for (Value e : xs) total += e.asInt();
```

#### `Dict`

Hash map in insertion order. `d[k]` reads (throws if absent), `d.get(k, dflt)` substitutes, `d.set(k, v)` writes
chainably, `d.contains(k)` peeks, range-for yields `(key, value)` pairs.

```cpp
class Dict : public Value {
    explicit Dict(KiritoVM& vm);                              // fresh empty
    Dict(KiritoVM& vm, std::initializer_list<
             std::pair<detail::Anything, detail::Anything>> entries);
    Dict(KiritoVM& vm, Handle h);                             // wrap

    std::size_t size() const;   bool empty() const;
    Value  operator[](const Value& k)      const; // read; throws `Dict has no key '<k>'` if absent, as every
                                                  // read below and Kirito's d[k] (also (std::string_view))
    Value  at    (const Value& k)          const; // the same read as d[k]; at(i) is Value's (Integer key)
    Value  get   (const Value& k, Value dflt) const;          // also (std::string_view, dflt); get(sk) is Value's
    std::optional<Value> tryGet(const Value& k) const;        // also (std::string_view)
    Dict&  set   (const Value& k, const Value& v);            // chainable; also set(k, x) templated
    bool   contains(const Value& k) const;                    // also (std::string_view)
    bool   has   (std::string_view sk) const;                 // Kirito-style alias for contains
    bool   remove(const Value& k);                            // true if it was present; also (std::string_view)
    void   clear();
    std::vector<Value> keys()   const;                        // snapshots; each element rooted
    std::vector<Value> values() const;
    std::vector<std::pair<Value, Value>> pairs() const;
    // range-for: for (auto [k, v] : d) … over a rooted snapshot, so the body may change the Dict
};
```
```cpp
Dict d(vm, {{"x", 1}, {"y", 2}});
d["x"].asInt();                        // 1
d.get("z", Value(vm, 0)).asInt();      // 0  — default on miss
d.set("z", 3).set("w", 4);             // chainable
for (auto [k, v] : d) use(k.str());    // (key, value) pairs, from a snapshot
```

#### `Set`

Hash set of unique values in insertion order. `add` inserts, `contains` peeks, `discard` removes silently.

```cpp
class Set : public Value {
    explicit Set(KiritoVM& vm);                               // fresh empty
    Set(KiritoVM& vm, std::initializer_list<detail::Anything> items);
    Set(KiritoVM& vm, Handle h);                              // wrap

    std::size_t size() const;   bool empty() const;
    Set&   add(const Value& v);                   // chainable insert (also add(x) templated)
    bool   contains(const Value& v) const;
    void   discard(const Value& v);               // silent if absent; Value only (no templated form)
    void   clear();
    std::vector<Value> items() const;             // a snapshot; each element rooted
    // range-for: for (Value e : s) … over a rooted snapshot, so the body may change the Set
};
```
```cpp
Set s(vm, {1, 2, 3});
s.add(2);                              // no-op — already present
s.contains(2);                         // true
Value diff = s - other;                // set algebra via the base `-` operator; diff.asSet() views it
```

### `Args` — reading a native function's positional arguments

```cpp
class Args {                                     // value.hpp
public:
    Args(KiritoVM& vm, std::span<const Handle> a, const char* fn = "function");
    std::size_t size() const;
    bool empty() const;
    Value operator[](std::size_t i) const;       // same as at(i)
    Value at(std::size_t i) const;               // throws "fn missing argument N"
    Value opt(std::size_t i, Value dflt) const;  // substitutes a default
    void  require(std::size_t n) const;          // throws "fn() takes at least N positional argument(s) but M given"
    std::span<const Handle> raw() const;         // pass-through to the low-layer protocol
};
```

`a[i]` and `at(i)` both bounds-check, so reading past the arguments the caller passed throws instead of
reading stale memory; `opt(i, dflt)` substitutes when absent. The `fn` label is spliced into the
error message so a bad argument reports the function name (`"demo missing argument 1"`,
`"x expected Integer, got 'Float'"`).

### End-to-end walkthrough

Build every collection from C++, hand it to Kirito, read the mutated result back — one line of
construction per type, and the read side mirrors Kirito's own methods:

```cpp
#include "kirito.hpp"
using namespace kirito;

KiritoVM vm;

// 1. Build every collection type from C++ — one line each -----------------
List nums(vm, {1, 2, 3});                             // List of Integer
Set  tags(vm, {"blue", "fast"});                      // Set of String
Dict cfg(vm, {                                        // Dict {String: Value}
    {"name", "Ada"},
    {"nums", nums},
    {"tags", tags},
});

// 2. Hand it to Kirito ----------------------------------------------------
vm.registerGlobal("cfg", cfg);

Handle out = vm.runSource(
    "cfg[\"nums\"].append(4)\n"
    "cfg[\"tags\"].add(\"hot\")\n"
    "cfg[\"length\"] = len(cfg[\"nums\"])\n"
    "cfg\n");

// 3. Read the result back -------------------------------------------------
Dict res(vm, out);
std::printf("name   = %s\n", res["name"].asString().utf8().c_str());
std::printf("length = %lld\n", (long long)res["length"].asInt());
std::printf("nums   = ");
for (Value n : res["nums"].asList()) std::printf("%lld ", (long long)n.asInt());
std::printf("\ntags   = ");
for (Value t : res["tags"].asSet()) std::printf("'%s' ", t.asString().utf8().c_str());
std::printf("\n");
```

Output:

```
name   = Ada
length = 4
nums   = 1 2 3 4
tags   = 'blue' 'fast' 'hot'
```

Patterns worth remembering:

- **A List/Dict/Set is held by reference across the boundary.** After `registerGlobal("cfg", cfg)`,
  Kirito's `cfg["nums"].append(4)` mutates the same List your C++ code built, so the local `nums` wrapper
  already shows the appended element.
- **Bytes vs code points on a String.** `s[i]` is a 1-code-point String (Kirito semantics),
  `s.size()` is the code-point count, `s.utf8()` (or `.asStringRef()` on the base `Value`) is the raw
  UTF-8 buffer for byte-oriented I/O:

  ```cpp
  String s(vm, "café日");
  std::printf("%zu %zu\n", s.utf8().size(), s.size());   // 8 UTF-8 bytes, 5 code points
  for (std::size_t i = 0; i < s.size(); ++i) use(s[i]);   // c, a, f, é, 日
  std::size_t n = utf8Length("naïve");                    // 5: the free helper works on any std::string
  ```
- **Rooting is automatic for the wrappers you build.** Only a bare `Handle`, or a view of a new handle, needs
  help: see [Constructing values](#constructing-values).

The bundled native modules (`stdlib_*.hpp`) are written against this API and double as worked examples;
`stdlib_matrix.hpp` and `stdlib_random.hpp` are good places to start.

---

## 6. Extending: adding a function

The lightest extension. A `NativeFunction` wraps a
`std::function<Handle(KiritoVM&, std::span<const Handle>)>`. Reach through `Args` + `Value` so a
bad argument becomes a clear `KiritoError` instead of a cast crash:

```cpp
vm.registerGlobal("clamp", vm.alloc(std::make_unique<NativeFunction>(
    "clamp",
    std::vector<NativeParam>{{"x", "Integer"}, {"lo", "Integer"}, {"hi", "Integer"}},
    "Integer",
    [](KiritoVM& vm, std::span<const Handle> raw) -> Handle {
        Args a(vm, raw, "clamp");                       // arity + labelled errors
        int64_t x  = a.at(0).asInt("x");
        int64_t lo = a.at(1).asInt("lo");
        int64_t hi = a.at(2).asInt("hi");
        return Value(vm, std::max(lo, std::min(x, hi)));
    })));
// Kirito:  clamp(12, lo=0, hi=9)   ->   9
```

### Declaring a signature — keyword arguments + `inspect`

The signatured constructor overload gives your function exactly what Kirito functions have:
**keyword arguments**, **defaults**, and an accurate `inspect()`. Construct `NativeParam`s as
`{"name"}`, `{"name", "Type"}`, or `{"name", "Type", defaultHandle}`:

```cpp
vm.registerGlobal("greet", vm.alloc(std::make_unique<NativeFunction>(
    "greet",
    std::vector<NativeParam>{{"name", "String"}, {"loud", "Bool", vm.makeBool(false)}},
    "String",
    [](KiritoVM& vm, std::span<const Handle> raw) -> Handle {
        Args a(vm, raw, "greet");
        std::string msg = "Hello, " + a.at(0).asStringRef("name");
        return Value(vm, a.at(1).asBool("loud") ? msg + "!" : msg);
    })));
// Kirito:  greet("Ada")  /  greet(name="Ada", loud=True)  /  inspect(greet)
```

The impl still receives a flat positional `span` — the runtime binds keywords and fills defaults
before calling it, so the span always has one entry per declared parameter. The same binding happens when C++
calls the function through `Value::call`.

**The annotations of a native are documentation**: `inspect` shows them, but the runtime does not check the
arguments against them. Your `asInt("x")` / `asBool("loud")` calls do the checking.

**Root a heap-allocated default.** `vm.makeBool` and `vm.none()` return interned values, but a String or
Float default is a new object that nothing holds until the function exists, so root it first (inside
`NativeModule::setup` collection is paused, and this is not needed):

```cpp
RootScope rs(vm);
Handle sep = rs.add(vm.makeString(", "));
vm.registerGlobal("joined", vm.alloc(std::make_unique<NativeFunction>(
    "joined", std::vector<NativeParam>{{"xs", "List"}, {"sep", "String", sep}}, "String",
    [](KiritoVM& vm, std::span<const Handle> raw) -> Handle {
        Args a(vm, raw, "joined");
        std::string out;
        for (Value x : a.at(0).items()) out += (out.empty() ? "" : a.at(1).asStringRef("sep")) + x.str();
        return Value(vm, out);
    })));
// Kirito:  joined([1, 2, 3])   ->   "1, 2, 3"
```

### The three `NativeFunction` shapes

```cpp
class NativeFunction : public Object {           // function.hpp
public:
    // 1) Positional-only: no keyword args, `...` under inspect.
    NativeFunction(std::string name, NativeFn fn, std::vector<Handle> captures = {});

    // 2) Signatured: keyword args + defaults; `inspect` shows the signature.
    NativeFunction(std::string name, std::vector<NativeParam> sig, std::string returnType,
                   NativeFn fn, std::vector<Handle> captures = {});

    // 3) Variadic AND keyword-aware (impl receives named args itself).
    NativeFunction(std::string name, NativeFnKw kwfn, std::vector<Handle> captures = {});
};
```

- **Shape 1** — no signature and no keyword arguments. The impl must check the number of arguments itself
  (`Args::at`, `Args::require`).
- **Shape 2** — one `NativeParam` per positional slot with an optional type annotation and
  default. Use this for anything a Kirito user might call with keyword arguments.
- **Shape 3** — for functions that are both variadic **and** accept named options
  (`io.print(..., stream=f)`). Positional and named arguments arrive as they were written.

Each constructor throws for an empty callable (a default-constructed or moved-from `std::function`):
`NativeFunction '<name>': the C++ callable is empty`. A signature that names a parameter twice throws
`NativeFunction '<name>': parameter '<p>' is declared twice`.

`captures` is an auxiliary root vector so a bound-method closure's captured handles stay GC-alive
for the function's lifetime — the mechanism `makeMethod` uses to bind `self` (see
[Section 8](#8-extending-adding-a-value-type)). The function traces them only once `vm.alloc` has stored it, so
root a capture that nothing else holds across that call, as you root a default; `makeMethod` does this itself.

Full class details (`bindArgs`, the read-only surface, `NativeFn`/`NativeFnKw` typedefs,
`NativeParam` struct) are in [Section 14](#14-functions-native).

---

## 7. Extending: adding a module

Subclass `NativeModule`, override `name()` and `setup()`, register with one `install<T>()`. Inside
`setup`, declare members through the `ModuleBuilder` — `fn` for functions, `value` for constants,
`alias` for a second public name. This is a complete `stats` module
(`tests/integration/embed_demo.cpp` runs it):

```cpp
struct StatsModule : NativeModule {
    std::string name() const override { return "stats"; }

    void setup(ModuleBuilder& m) override {
        // mean(xs: List) -> Float — iterate any iterable, read each element as a number.
        m.fn("mean", {{"xs", "List"}}, "Float",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                 Args args(vm, a, "mean");
                 double sum = 0; int64_t n = 0;
                 for (Value x : args.at(0).items()) { sum += x.asFloat("mean element"); ++n; }
                 if (n == 0) throw KiritoError("mean of empty list");
                 return Value(vm, sum / static_cast<double>(n));
             });

        // clamp(x, lo, hi) -> Integer — signatured, so it accepts keyword arguments and defaults.
        m.fn("clamp", {{"x", "Integer"}, {"lo", "Integer"}, {"hi", "Integer"}}, "Integer",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                 Args args(vm, a, "clamp");
                 int64_t x = args.at(0).asInt("x"), lo = args.at(1).asInt("lo"), hi = args.at(2).asInt("hi");
                 return Value(vm, std::max(lo, std::min(x, hi)));
             });

        m.value("VERSION", Value(m.vm(), "1.0"));   // a plain constant member
    }
};

vm.install<StatsModule>();   // register once; then import("stats") works from Kirito
```

<!--norun (uses the stats module defined in C++ above)-->
```kirito
var stats = import("stats")
stats.mean([2, 4, 6, 8])      # 5.0
stats.clamp(12, lo=0, hi=9)   # 9   — keyword args come straight from the signature
stats.VERSION                 # "1.0"
inspect(stats)                # lists mean/clamp with their parameter types and returns
```

The bundled standard library is installed the same way. `setup` runs once per VM, on the first `import`. The
VM keeps the `NativeModule` object, so members can refer to its C++ data. A later `install` or
`registerModule` with the same name replaces the module, unless it has already been imported. A
`registerModule` factory must return a module (a `ModuleValue`). Anything else is reported at the import, as
`module '<name>': its registered factory returned a value of type '<T>', not a module` or, for `Handle{}` or a
collected handle, `module '<name>': its registered factory returned an empty or stale Handle`; nothing is
cached, so a later import calls the factory again.

A member function can reach its siblings through `m.moduleHandle()`. If the function can outlive the module,
capture the handle in the function's `captures` too; `fn` and `kwfn` take no captures, so build that member
yourself and add it with `value`:

```cpp
m.value("reload", m.vm().alloc(std::make_unique<NativeFunction>("reload", impl,
                                                                 std::vector<Handle>{m.moduleHandle()})));
```

`alias` throws if the existing name is not registered.

State that only your C++ reads back (a cache, a mode flag) does not belong in a member: Kirito code can rebind any
member (`mod.cache = 5`), and a `static_cast` of what it finds there is then undefined behaviour. Derive it from
`NativeModuleState`, hand it over with `m.state(std::make_unique<MyState>())`, and fetch it with
`nativeModuleState<MyState>(vm, "mymod")`, which imports the module if no code has yet. Kirito code cannot see or
replace it. The collector does not trace it, so it must hold no `Handle`. The standard library keeps regex's pattern
cache and tensor's grad mode this way.

`ModuleBuilder`'s full surface:

```cpp
class ModuleBuilder {                            // native.hpp
public:
    ModuleBuilder(KiritoVM& vm, Handle module, ModuleValue& mod);
    Handle    moduleHandle() const;              // for capturing into a member's closure
    KiritoVM& vm();

    ModuleBuilder& fn   (std::string name, NativeFn impl);                       // positional-only
    ModuleBuilder& fn   (std::string name, std::vector<NativeParam> sig,         // signatured
                         std::string returnType, NativeFn impl);
    ModuleBuilder& kwfn (std::string name, NativeFnKw impl);                     // variadic + kwargs
    ModuleBuilder& value(const std::string& name, Handle h);
    ModuleBuilder& alias(const std::string& name, const std::string& existing);  // second public name
    ModuleBuilder& state(std::unique_ptr<NativeModuleState> s);                   // C++-only state
};

template <class State> State& nativeModuleState(KiritoVM& vm, const char* moduleName);
```

### Freezing a Kirito-source module

If your module is pure logic (no new C++ primitives), it is often cleaner to write it in Kirito
and freeze the source into the binary:

```cpp
inline constexpr std::string_view mymod = R"KI(
var double = Function(x):
    return x * 2
)KI";

vm.registerSourceModule("mymod", mymod);
```

The source is copied, compiled on the first `import("mymod")` of each VM, and its top-level variables are the
module's members, read live (names with a leading and no trailing `_` stay private). Errors inside it are reported in the file
`<mymod>`. The bundled `itertools`, `collections`, `statistics`, `tabular`, `xml`, and others are built this way —
see `stdlib_kimodules.hpp`.

---

## 8. Extending: adding a value type

When returning built-in values isn't enough — you need a value with its own identity, methods, and
operators — subclass **`NativeClass<Derived>`**. The CRTP base fills in `kind` / `typeName` /
`truthy` (always true) / `str` (`<Vec2>`) / `equals` (identity); you define `static constexpr const char* kTypeName` and override only the
protocol slots your type uses.

Here is a complete 2-D vector — attributes, methods, an overloaded `+`, and a custom `str`:

```cpp
struct Vec2 : NativeClass<Vec2> {
    static constexpr const char* kTypeName = "Vec2";
    double x, y;
    Vec2(double x, double y) : x(x), y(y) {}

    std::string str(StringifyCtx&) const override {
        return "Vec2(" + std::to_string(x) + ", " + std::to_string(y) + ")";
    }

    // Attribute reads return values directly; a method name returns a callable with `self` bound,
    // so v.length() / v.dot(o) arrive with the receiver already in hand.
    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override {
        if (name == "x") return Value(vm, x);
        if (name == "y") return Value(vm, y);
        if (name == "length")
            return makeMethod(vm, "length", {},                            // no params
                [self](KiritoVM& vm, std::span<const Handle>) -> Handle {
                    auto& v = static_cast<Vec2&>(vm.arena().deref(self));
                    return Value(vm, std::sqrt(v.x * v.x + v.y * v.y));
                }, std::vector<Handle>{self});                              // bind self
        if (name == "dot")
            return makeMethod(vm, "dot", {"other"},                        // v.dot(o) or v.dot(other=o)
                [self](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                    Args args(vm, a, "dot");
                    auto& v = static_cast<Vec2&>(vm.arena().deref(self));
                    auto* o = dynamic_cast<const Vec2*>(&vm.arena().deref(args.at(0)));
                    if (!o) throw KiritoError("dot expects a Vec2");
                    return Value(vm, v.x * o->x + v.y * o->y);
                }, std::vector<Handle>{self});
        return Object::getAttr(vm, self, name);                             // unknown -> clear error
    }

    // Operator overloading: Vec2 + Vec2 -> Vec2; anything else falls back to the default error.
    Handle binary(KiritoVM& vm, BinOp op, Handle self, Handle rhs) override {
        if (op == BinOp::Add)
            if (auto* o = dynamic_cast<const Vec2*>(&vm.arena().deref(rhs)))
                return vm.alloc(std::make_unique<Vec2>(x + o->x, y + o->y));
        return Object::binary(vm, op, self, rhs);
    }
};

// A constructor name so `Vec2(x, y)` builds one from Kirito (signatured -> kwargs + inspect).
vm.registerGlobal("Vec2", vm.alloc(std::make_unique<NativeFunction>(
    "Vec2", std::vector<NativeParam>{{"x", "Number"}, {"y", "Number"}}, "Vec2",
    [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        Args args(vm, a, "Vec2");
        return vm.alloc(std::make_unique<Vec2>(args.at(0).asFloat("x"), args.at(1).asFloat("y")));
    })));
```

<!--norun (uses the Vec2 native type defined in C++ above)-->
```kirito
var a = Vec2(3, 4)
a.x                       # 3.0
a.length()                # 5.0
a.dot(Vec2(1, 0))         # 3.0
a.dot(other = Vec2(1, 0)) # 3.0   — methods built with makeMethod accept keyword arguments
String(a + Vec2(1, 1))    # "Vec2(4.000000, 5.000000)"
```

`vm.alloc(std::make_unique<T>(...))` boxes any `Object` (a built-in *or* a `NativeClass`) into the
arena and returns a `Handle`.

### `makeMethod` — member functions that also accept keyword arguments

```cpp
inline Handle makeMethod(KiritoVM& vm,
                         std::string name,
                         std::vector<std::string> params,
                         NativeFn impl,
                         std::vector<Handle> captures = {},
                         std::size_t minArgs = 0,
                         Arity arity = Arity::Fixed);
```

Wraps a positional impl so it also accepts keyword arguments. `params` names the positional slots. A keyword
call binds by name, fills skipped slots with `None` and drops unset trailing ones, so the impl receives a flat
positional span **of varying length**. `minArgs` is the number of leading parameters every call must supply:
a call with fewer, positional or by keyword, throws `<name>() missing required argument '<param>'`, so the impl
may index `a[0]` … `a[minArgs - 1]` without a check; check any later slot with `Args` before you index it. More
positional arguments than `params` throw, unless `arity` is `Arity::Variadic`. A variadic method missing a slot
that has no name in `params` says `<name>() takes at least <minArgs> positional argument(s) but <m> given`.
`captures` keeps `self` (and other handles the closure uses) alive as long as the method object; `makeMethod` roots
them while it allocates the method, so a capture made just for it (`{self, vm.makeString("...")}`) is safe.

The binding itself is `bindKeywordSlots(vm, name, params, minArgs, positional, named) → std::vector<Handle>`,
for a type whose own `callKw` takes keyword arguments (a `bits` type binds `value` with it); it throws as above
for an unknown, repeated or missing argument, but leaves the count of positional arguments to the caller.

Use it for anything reachable as `obj.method`. To give a method real defaults, build a signatured
`NativeFunction` with `{self}` as `captures` instead. Either way, `inspect(obj)` lists what
[`inspectMembers()`](#10-the-object-protocol) returns.

### The protocol slots

Override only what your type supports; every slot defaults to a clear "unsupported" `KiritoError`.

| Slot | Triggered by |
|------|-------------|
| `binary(vm, op, self, rhs)` | arithmetic and ordering with your object on the **left**: `a + b`, `a < b`, … (`BinOp::Add/Sub/Mul/Div/FloorDiv/Mod/Pow/Lt/Le/Gt/Ge`). There is no reflected form: `3 * v` does not reach `v`. |
| `unary(vm, op, self)` | `-a` (`UnOp::Neg`) |
| `truthy()` | `if a:`, `not a`, `and`, `or` |
| `equals(arena, other)` | `==` and `!=`, `in` a List, Dict and Set lookup. Must not throw on a foreign type. |
| `contains(vm, value)` | `x in obj`, `x not in obj` |
| `call(vm, args)` | `obj(...)`, positional arguments only |
| `getAttr(vm, self, name)` | `obj.field` |
| `setAttr(vm, name, value)` | `obj.field = v` |
| `getItem(vm, keys)` | `obj[i]` / `obj[i, j]` (one or more keys; a slice inside a multi-axis index arrives as a `SliceVal`, `...` as the Ellipsis). For `obj[s]` with a Slice *value*, `sliceByValue(vm, *this, key)` (`native.hpp`) forwards to `slice` |
| `setItem(vm, keys, value)` | `obj[i] = v` / `obj[i, j] = v` / `obj[a:b] = v` (slices always arrive as `SliceVal` keys) |
| `slice(vm, start, stop, step)` | reading `obj[a:b:c]`; an omitted bound is `None` |
| `iterate(vm)` | iteration: return all elements at once, as a vector of `Handle` |
| `lazyIterate(vm, self)` | iteration one element at a time, preferred over `iterate` ([below](#lazy-iteration)) |
| `length(vm)` | `len(obj)` |
| `str(ctx)` | `String(obj)`, printing, f-strings |
| `hashable()`, `hash()` | use as a Set element / Dict key ([below](#hashable-types)) |
| `children(out)` | garbage collection ([next](#types-that-hold-kirito-values)) |
| `inspectMembers()` | `inspect(obj)` |

### Types that hold Kirito values

If your object stores a `Handle`, the garbage collector must know about it. Two duties:

1. **`children(out)`** pushes every handle the object holds. It must not allocate.
2. **Call `gcWriteBarrier(vm.arena(), this, h)` whenever you store a handle into an object that already lives in
   the arena.** A minor collection does not look inside old objects, so without the barrier a new value stored in
   an old object is freed while you still hold it. Storing in the constructor, before `vm.alloc`, needs no barrier.

```cpp
struct Box : NativeClass<Box> {
    static constexpr const char* kTypeName = "Box";
    Handle value;
    explicit Box(Handle v) : value(v) {}

    void children(std::vector<Handle>& out) const override { out.push_back(value); }

    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override {
        if (name == "value") return value;
        return Object::getAttr(vm, self, name);
    }
    void setAttr(KiritoVM& vm, std::string_view name, Handle v) override {
        if (name != "value") return Object::setAttr(vm, name, v);
        gcWriteBarrier(vm.arena(), this, v);
        value = v;
    }
};

vm.registerGlobal("Box", vm.alloc(std::make_unique<NativeFunction>(
    "Box", std::vector<NativeParam>{{"value"}}, "Box",
    [](KiritoVM& vm, std::span<const Handle> a) -> Handle { return vm.alloc(std::make_unique<Box>(a[0])); })));
```

The simplest alternative is to hold one `Handle` to a Kirito List or Dict and change only its contents: their
own mutators carry the barrier.

### Lazy iteration

`lazyIterate` returns an object that produces one element per call, so a stream or an endless sequence needs no
List in memory. `for`, `map`, `zip`, `List(...)`, `sum` and the rest prefer it over `iterate`.

```cpp
struct Countdown : NativeClass<Countdown> {
    static constexpr const char* kTypeName = "Countdown";
    int64_t from;
    explicit Countdown(int64_t n) : from(n) {}

    struct Cursor : LazyIterator {
        int64_t n;
        explicit Cursor(int64_t start) : n(start) {}
        std::optional<Handle> next(KiritoVM& vm) override {
            if (n <= 0) return std::nullopt;              // exhausted
            return vm.makeInt(n--);
        }
    };
    std::unique_ptr<LazyIterator> lazyIterate(KiritoVM&, Handle) override {
        return std::make_unique<Cursor>(from);
    }
    // for C++ callers such as Value::items(), which need all elements at once
    std::optional<std::vector<Handle>> iterate(KiritoVM& vm) override {
        RootScope rs(vm);
        Cursor all(from);
        return drainLazy(vm, all, rs);
    }
};
```

```cpp
enum class PullResult { Exhausted, Filled, Unsupported };

struct LazyIterator {                            // object.hpp
    virtual std::optional<Handle> next(KiritoVM& vm) = 0;             // nullopt == exhausted
    virtual PullResult nextUnpacked(KiritoVM&, std::span<Handle> out);  // default: Unsupported
    virtual void roots(std::vector<Handle>& out);                     // default: none
    virtual void pushRoots(KiritoVM& vm);                             // default: registers roots()
};
```

- **`roots(out)`** pushes every handle the iterator holds. The iterable itself (`self`) is rooted for you when Kirito
  code iterates it; a C++ caller of `streamIterate`, `rootedIterate` or `drainLazy` roots the iterable it passes, as it
  roots any handle it holds.
  Override it if you keep a function, another iterator or buffered elements.
- **`pushRoots(vm)`** registers the same handles for one pull. The default copies what `roots` reports, so
  override it only for an iterator with a large buffer: `vm.pushAuxRoots(&buffer)` registers the vector itself.
- **`nextUnpacked(vm, out)`** lets `for a, b in obj:` skip the List around each element: write the parts to
  `out` and return `Filled`, or return `Unsupported` before pulling anything if `out.size()` is not the number
  of parts you produce.
- A C++ consumer of an iterable calls `streamIterate(vm, h, "not iterable message", fn)`, which picks the lazy
  or the eager form and roots every element while `fn(Handle) -> bool` runs (return `false` to stop).

### Hashable types

Override `hashable()`, `hash()` and `equals()` together, and only for a value that never changes:

```cpp
struct Cell : NativeClass<Cell> {
    static constexpr const char* kTypeName = "Cell";
    int64_t row, col;
    Cell(int64_t r, int64_t c) : row(r), col(c) {}

    bool equals(const ObjectArena&, const Object& other) const override {
        auto* o = dynamic_cast<const Cell*>(&other);
        return o && o->row == row && o->col == col;
    }
    bool hashable() const override { return true; }
    HashValue hash() const override { return hashmix::hashInt(row) * 1000003 + hashmix::hashInt(col); }
};
```

`hash()` is the stable value that `hash.hash(obj)` returns. Dict and Set do not use it directly: they call
`bucketHash(seed)`, which mixes in a random seed of the VM, so that a program fed hostile keys cannot be slowed down
by collisions. Override `bucketHash` only if an attacker can choose your bytes freely, as with `String`:
`return hashmix::seededBytes(seed, data, size);`.

### Argument helpers (in `native.hpp`)

Lower-level, when the full `Value` wrapper is more than you need in a hot native impl:

```cpp
inline const std::string& argString(KiritoVM& vm, Handle h, const char* who);   // requires String
inline int64_t            argInt   (KiritoVM& vm, Handle h, const char* who);   // requires Integer
[[noreturn]] inline void  throwArgExpects(std::string_view who, const char* want, const Object& got);
inline void               requireArgs(std::span<const Handle> a, std::size_t n, const char* who);
inline std::vector<int64_t> sliceIndices(KiritoVM& vm, int64_t len,
                                          Handle startH, Handle stopH, Handle stepH);
```

- **`argString` / `argInt`** — throw `"<who> expects a String, got '<T>'"` / `"<who> expects an Integer, got
  '<T>'"` on a type mismatch. Let `who` name the function, and the parameter when there are several (`"hmac
  key"`).
- **`throwArgExpects(who, want, got)`** — the same message for a type of your own: `throwArgExpects("frob mode",
  "a Bool or None", obj)` throws `frob mode expects a Bool or None, got 'Bytes'`.
- **`requireArgs`** — for methods whose fast path indexes a fixed `a[i]`, guard first with a clean
  "takes at least N positional argument(s) but M given" message rather than reading past the span.
- **`sliceIndices`** — resolve `[start:stop:step]` to a concrete index list. Handles `None` bounds,
  negative indices, out-of-range clamping, and a negative step. Throws on a zero step. String, Bytes and List
  slicing use it.
- **`argStringOrBytes`** (`bytes.hpp`) — read the raw bytes of a String (its UTF-8) or a Bytes; anything else
  throws `<who> expects a String or Bytes, got '<T>'`.
  **`requireNoNulPath`** rejects a path with an embedded NUL byte.
- **`toleranceSig(vm, rs)`** — the `(other, reltol = 1e-9, abstol = 0.0)` signature shared by every `compare`
  method; pair it with `floatClose`.

### Serialization support for a native type

Return `_getstate_` and `_setstate_` methods from `getAttr`: the first returns a serializable snapshot, the second
receives it in a new object. Then register a factory for that new object under your `kTypeName`:

```cpp
struct Tally : NativeClass<Tally> {
    static constexpr const char* kTypeName = "Tally";
    int64_t total = 0;

    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override {
        if (name == "total") return vm.makeInt(total);
        if (name == "_getstate_")
            return makeMethod(vm, "_getstate_", {}, [self](KiritoVM& vm, std::span<const Handle>) -> Handle {
                return vm.makeInt(static_cast<Tally&>(vm.arena().deref(self)).total);
            }, {self});
        if (name == "_setstate_")
            return makeMethod(vm, "_setstate_", {"state"}, [self](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                static_cast<Tally&>(vm.arena().deref(self)).total = Args(vm, a, "_setstate_").at(0).asInt("state");
                return vm.none();
            }, {self}, 1);
        return Object::getAttr(vm, self, name);
    }
};

vm.registerDeserializer("Tally", [](KiritoVM& vm, Handle) -> Handle {
    return vm.alloc(std::make_unique<Tally>());   // _setstate_ then fills it in
});
```

`serialize`, `dump` and `copy` then handle the type. The reading VM needs the same registration; without it
it throws `cannot deserialize 'Tally': no class or registered deserializer in this VM`. A type without
`_getstate_`, such as one that wraps an open file or socket, is rejected when saved, and so is one with `_getstate_`
but no `_setstate_` (`cannot serialize '<T>': it defines _getstate_ but no _setstate_`), which could be written but
never read back. `Bytes`, `Matrix`, `Complex`,
`ComplexMatrix`, `DateTime`, `Random`, `BigInt`, the `bits` values and types and gradient-free `Tensor` work this way.

The state is stored under `serialTypeName()`, which is also the name the deserializer is registered under; it
defaults to `typeName()` (the `bits` types store `bits.Bits` and `bits.BitsType`). The saved record marks the
value as native, so on load only the registered deserializer rebuilds it: a Kirito class that happens to be
named `Tally` cannot stand in for your type.

The [`parallel`](stdlib.html#parallel) primitives use the same protocol to cross between VMs **by identity**: their
state is only the id of an object owned by the dispatcher, and `_setstate_` finds that object again through
`vm.dispatcher()`. Your own type cannot do this yet, because worker VMs do not know the types that you register
(see [Entry points](#2-entry-points)).

---

## 9. Design rules

- **No global mutable state.** Everything is VM-scoped, so multiple VMs stay isolated. Do not
  keep a `Handle`, a `Value` or per-VM data in a `static` variable.
- **Hold `Handle`s, not references.** See [Section 3](#3-handles-and-gc-lifetime).
- **Header-only code**: `inline` or templated, with `#ifndef` include guards.
- **Throw `KiritoError`** with a message that names the function and the offending value.
- **Assume that user code can do anything.** A callback, an `_eq_` or a `_str_` may throw, change the container you
  are walking, or allocate: copy what you iterate, and root the copy.

---

## 10. The `Object` protocol

Every Kirito value derives from `Object`. The evaluator only ever talks to this interface, so
built-ins, native (C++) types, and user `class` instances are indistinguishable at the call site.

```cpp
class Object {                                   // object.hpp
public:
    virtual ~Object() = default;

    // required (NativeClass<T> supplies all five)
    virtual ValueKind    kind() const = 0;
    virtual std::string  typeName() const = 0;
    virtual bool         truthy() const = 0;
    virtual std::string  str(StringifyCtx&) const = 0;
    virtual bool         equals(const ObjectArena&, const Object& other) const = 0;

    // optional
    virtual bool                     hashable() const;                       // default false
    virtual HashValue                hash() const;                           // throws by default
    virtual std::size_t              bucketHash(std::uint64_t seed) const;   // Dict/Set placement
    virtual void                     children(std::vector<Handle>&) const;   // handles held; default none
    virtual std::size_t              nativeBytes() const;                    // bytes owned outside the object; default 0
    virtual std::vector<std::string> inspectMembers() const;                 // one line per member, for `inspect`
    virtual std::string              serialTypeName() const;                 // serialized name; default typeName()

    // operation slots — each defaults to a clear "unsupported" KiritoError, except iterate (nullopt: the
    // caller says `type '<T>' is not iterable`) and lazyIterate (nullptr); length may also return nullopt
    virtual Handle binary (KiritoVM&, BinOp, Handle self, Handle rhs);
    virtual Handle unary  (KiritoVM&, UnOp, Handle self);
    virtual Handle call   (KiritoVM&, std::span<const Handle> args);
    virtual Handle callKw (KiritoVM&, std::span<const Handle> args,   // a call with keywords; default:
                           std::span<const NamedArg> named);           // call() if none, else refuses them
    virtual Handle getAttr(KiritoVM&, Handle self, std::string_view name);
    virtual void   setAttr(KiritoVM&, std::string_view name, Handle value);
    virtual Handle getItem(KiritoVM&, std::span<const Handle> keys);
    virtual void   setItem(KiritoVM&, std::span<const Handle> keys, Handle value);
    virtual Handle slice  (KiritoVM&, Handle start, Handle stop, Handle step); // None handles = omitted
    virtual std::optional<std::vector<Handle>> iterate(KiritoVM&);
    virtual std::unique_ptr<LazyIterator>      lazyIterate(KiritoVM&, Handle self);   // default: nullptr
    virtual std::optional<int64_t>             length(KiritoVM&);
    virtual bool                               contains(KiritoVM&, Handle value);     // the `in` operator
};
```

`len(obj)` and `Value::len()` report a `length` of `nullopt` as `type '<T>' has no length`, and a negative one as
`type '<T>' reported a negative length <n>`.

A type that overrides `call` and takes keyword arguments overrides `callKw` too; every call with keywords
(`applyCall`, a Kirito call) reaches it. The default refuses them with `type '<T>' is not callable with keyword
arguments`.

`inspectMembers()` describes the members as one-line strings such as `"randint(a, b) -> Integer"` or
`"year: Integer"`.

`nativeBytes()` is the size of the buffers the object owns outside itself, such as its elements, text or pixel data.
The collector weighs it (see [the cadence](#the-garbage-collector-s-cadence)), so override it in a type that can
hold a large buffer, or a few discarded values of the type can exhaust memory before a collection runs. It must be
O(1); an estimate such as a vector's `capacity()` is enough. A method that makes an existing value larger without
allocating a new one reports it, then gives the collector a chance to run:

```cpp
const std::size_t before = buf.nativeBytes();
buf.append(data);                                   // the object grew in place
vm.arena().notePayloadGrowth(buf, before);
vm.collectIfDue();                                  // every handle still needed must be rooted, as around alloc()
```

`Object` also has public members whose names start with `gc`, `childrenInDirtyCards()`, the constant `kGcOldAge` and
`isBytesValue()`. They belong to the collector and the built-in types: don't override or call them. In particular, `gcNeedsRootRescan()` is only for objects that live
exclusively on an operand stack; returning `true` for any other object does not replace the write barrier.

Objects up to 224 bytes come from a free list private to the thread (`pool.hpp`), which the last VM of a thread
returns to the system.

### Recursion guards — `StringifyCtx`, `EqualsGuard`, `singleKey`

```cpp
struct StringifyCtx {                            // object.hpp
    const ObjectArena&                 arena;
    fum::unordered_set<const Object*>  active;   // cycle guard
    KiritoVM*                          vm = nullptr;
    int                                depth = 0;
};

struct EqualsGuard {                             // object.hpp
    static constexpr int kMaxDepth = 1000;
    EqualsGuard();                                // throws KiritoError past kMaxDepth
    ~EqualsGuard();
};

inline Handle singleKey(const Object& self, std::span<const Handle> keys);
```

- **`StringifyCtx`** is threaded through `Object::str()`. A container type writes itself with
  `stringifyGuarded(this, ctx, "Box(", ")", [&] { return stringifyChild(ctx, value); })`, which prints `...` for a
  cycle and throws past a nesting depth of 1000.
- **`EqualsGuard`** is a depth counter to instantiate inside a recursive `equals()`.
- **`singleKey`** returns the only index of a `getItem`/`setItem` call and throws if there are several.

---

## 11. Built-in value classes

Every one derives from `Object`. Construct and read through the `KiritoVM` helpers and the
`Value` API from [Section 5](#5-working-with-values-the-value-api); use the raw classes for direct
access to the data.

### Scalars

| Class | Kind | Construct in C++ | Read back |
|-------|------|------------------|-----------|
| `NoneVal` | interned unit value | `vm.none()` | `.isNone()` |
| `BoolVal` | interned `True`/`False` | `vm.makeBool(b)` | `.asBool()` |
| `IntVal` | 64-bit signed integer (-256 to 256 interned) | `vm.makeInt(v)` | `.asInt()` |
| `FloatVal` | IEEE-754 double; equality is **exact** | `vm.makeFloat(v)` | `.asFloat()` (also accepts Integer) |
| `EllipsisVal` | interned `...` | `vm.ellipsis()` | `kind() == ValueKind::Ellipsis` |
| `SliceVal` | `a:b:c` inside an index | `vm.alloc(std::make_unique<SliceVal>(start, stop, step))` | `startH()` / `stopH()` / `stepH()` |

`BoolVal`, `IntVal` and `FloatVal` have an `explicit T(v)` constructor and a `value()` accessor.
`Bool` is **not** a subtype of `Integer`: `True == 1` is `False`. Integer arithmetic throws on overflow (`integer overflow: …`).

### `StrVal` (in `builtins.hpp`)

```cpp
class StrVal : public Object {
public:
    explicit StrVal(std::string v);                          // UTF-8 only; other bytes throw
    const std::string& value() const;
    bool isAscii() const;
    const std::vector<std::size_t>& codePointStarts() const; // lazy, cached
};
```

Immutable UTF-8 text, indexed and sliced by **code point**. An ASCII string needs no table, so its length and
indexing are O(1). Any other string builds a table of code-point offsets on first use, once. The constructor
checks that the bytes are well-formed UTF-8 (no stray continuation bytes, overlong forms, surrogates or code points
above U+10FFFF), so no String holds anything else: every public way to make one (`makeString`, `Value(vm, text)`,
`String(vm, text)`, a string in a `List` / `Dict` / `Set` initializer or in `call({...})`) goes through it and
throws `'utf-8' codec can't decode the bytes of a new String at byte <n>: invalid UTF-8 byte sequence`, allocating
nothing. The check costs one pass over a non-ASCII string. The interpreter's own Strings built from other Strings
skip it through an internal factory in namespace `detail`, which is not part of the API. Keep bytes that are not
UTF-8 in a [`Bytes`](#bytesval-in-bytes-hpp).

### `BytesVal` (in `bytes.hpp`)

```cpp
class BytesVal : public NativeClass<BytesVal> {
public:
    std::string data;                            // read it, but never change an existing value
    bool initialized_ = false;                   // true once built; `_setstate_` refuses a built value
    BytesVal();                                  // an empty shell, only for the deserializer to fill
    explicit BytesVal(std::string d);            // a finished value
};
```

Immutable sequence of raw bytes (0–255). Construct with `Bytes(vm, raw)` or
`vm.alloc(std::make_unique<BytesVal>(std::string(raw)))`.

### `ListVal` (in `collections.hpp`)

```cpp
class ListVal : public Object {
public:
    std::vector<Handle> elems;                            // read freely
    void append    (ObjectArena& arena, Handle h);        // write through these: they carry the barrier
    void setElem   (ObjectArena& arena, std::size_t i, Handle h);
    void insertElem(ObjectArena& arena, std::size_t i, Handle h);
    void clearElems();
    void gcReorderShift();                                // call after moving elements of `elems` yourself
};
```

Ordered, mutable sequence. You may fill `elems` directly only before the list goes into `vm.alloc`.

### `DictVal` and `SetVal` (in `collections.hpp`)

```cpp
class DictVal : public Object {
public:
    std::size_t count = 0;                                                // number of entries
    void          set   (ObjectArena& arena, Handle key, Handle value);   // insert or overwrite
    const Handle* find  (const ObjectArena& arena, Handle key) const;     // nullptr if absent
    std::optional<Handle> take(ObjectArena& arena, Handle key);           // remove; its value, or nullopt
    bool          remove(ObjectArena& arena, Handle key);                 // true iff removed
    void          clear();
    std::pair<Handle, Handle>              popArbitrary();                // the last entry
    std::vector<Handle>                    keys() const;
    std::vector<std::pair<Handle, Handle>> pairs() const;
};

class SetVal : public Object {
public:
    std::size_t count = 0;
    bool   add     (ObjectArena& arena, Handle value);                    // false if already present
    bool   remove  (ObjectArena& arena, Handle value);
    bool   contains(const ObjectArena& arena, Handle value) const;
    void   clear();
    Handle popArbitrary();                                                // the last element
    std::vector<Handle> items() const;
};
```

Both iterate in **insertion order** and find a key in O(1) on average. The entries live in one dense array with an
open-addressing index beside it; treat the other public members (`entries`, `index`, `tombstones`, `cards`) as
internal. The pointer returned by `find` is valid until the next change.

A key must be hashable (`unhashable type '...'`) and must not be NaN. Comparing keys can run a user's `_eq_`;
if that code changes the same container, the change throws `Dict changed size during a key comparison` (`Set changed
size during a value comparison` for a Set). An empty one throws on `popitem` (`popitem: dictionary is empty`) and on
a Set's `pop` (`pop from an empty Set`).

### Auxiliary helpers

Stringification (in `builtins.hpp` / `collections.hpp`):

- `floatToString(double)` — what Kirito displays: up to 15 significant digits, with `.0` on a whole number.
- `floatToRoundtrip(double)` — the shortest form that parses back to the same double.
- `reprString(const std::string&)` — quote + escape a String.
- `stringifyChild(StringifyCtx&, Handle)` — an element inside a container: a String is quoted, anything else is
  shown as by itself.
- `stringifyGuarded(this, ctx, open, close, emit)` — the cycle and depth guard for containers.

UTF-8 (in `common.hpp`): `firstInvalidUtf8(bytes)` — the offset of the first byte that starts no character, or
`nullopt`; `requireUtf8(bytes, source, start)` and `outsideText(bytes, source, start)` — throw `'utf-8' codec can't
decode <source> at byte <start + offset>: invalid UTF-8 byte sequence` for such bytes, or `... at byte <offset> of
the text read ...` when `start` is `nullopt` (`outsideText` returns the bytes otherwise), the check for text a native reads from a file, socket or the system; `readUtf8Chars(n, readRaw)` —
the bytes of up to `n` characters of a byte source, completing a character its reads split; `utf8Width(lead)`.
In `builtins.hpp`: `utf8Length(s)`, `utf8Starts(s)` (byte offset of each code point),
`utf8DecodeAt(s, byteIndex)`, `utf8Encode(cp, out)` (appends), and `utf8ToUpperCp(cp)` / `utf8ToLowerCp(cp)` for
ASCII, Latin-1 and Latin Extended-A letters. The readers accept invalid UTF-8 without reading out of bounds.
`utf8Encode` throws `utf8Encode: U+<hex> is not a Unicode scalar value (above U+10FFFF or a surrogate)` for a
code point that has no UTF-8 form, and leaves `out` unchanged.

Keys (in `collections.hpp`): `requireHashable(object)` and `requireUsableKey(arena, object)` throw for a value
that cannot be a key; `keysEqual(arena, stored, key)` is the equality of two handles
that lookups use.

Conversions (in `builtins.hpp`): `toInt64Checked(double, who)` throws for NaN, infinity and values out of range;
`doubleFitsInt64(double)` only tests.

---

## 12. User classes and Kirito functions

A Kirito `class` is just another value, so you drive one from C++ with the ordinary
[`Value` API](#5-working-with-values-the-value-api).

### Using a Kirito class from C++

A script's **final expression is what `runSource` returns**, so define the class and hand its value
back to C++:

```cpp
Value Point = Value::adopting(vm, vm.runSource(R"KI(
class Point:
    var _init_ = Function(self, x, y):
        self.x = x
        self.y = y
    var _add_ = Function(self, o): return Point(self.x + o.x, self.y + o.y)
    var _str_ = Function(self): return f"Point({self.x}, {self.y})"
    var norm = Function(self): return (self.x * self.x + self.y * self.y) ** 0.5
Point
)KI"));

// Instantiate — calling the class value runs _init_.
Value p = Point.call({3, 4});
Value q = Point.call({1, 1});

// Read / write instance attributes.
std::printf("x = %lld\n", (long long)p.getAttr("x").asInt("x"));      // x = 3

// Call a method: getAttr returns the *bound* method, then .call it.
std::printf("norm = %g\n", p.getAttr("norm").call({}).asFloat("norm"));   // norm = 5
p.setAttr("y", Value(vm, 10));

// Operators dispatch through the special methods, exactly as in Kirito.
Value sum = p + q;
std::printf("%s\n", sum.str().c_str());                               // Point(4, 11)
```

`Value::call({...})` forwards **positional** arguments and binds them as a call from Kirito source does: omitted
parameters take their **defaults**, and an omitted *required* parameter throws. For **keyword** arguments use the
free function `applyCall`:

```cpp
std::vector<NamedArg> kw{{"x", Value(vm, 1)}, {"y", Value(vm, 2)}};
Value p2 = Value::adopting(vm, applyCall(vm, Point, /*positional=*/{}, kw));
```

The initializer-list form of `call` roots its arguments. `call(std::span)` and `applyCall` do not: the Handles you
pass must be rooted already, unless they are interned like the small Integers here.

To keep a class or instance in a **long-lived** C++ object, hold a
[`PinnedHandle`](#the-rooting-rule):

```cpp
class Plane {
    PinnedHandle pointClass_;
public:
    explicit Plane(const Value& pointClass) : pointClass_(pointClass) {}
    Value make(double x, double y) { return pointClass_.value().call({x, y}); }
};
```

Built-in functions such as `isinstance` are values as well: `Value(vm, vm.runSource("isinstance"))`.

### `ClassValue`, `InstanceValue`, `SuperValue` (in `class_value.hpp`)

```cpp
class ClassValue : public Object {
public:
    std::string name;                            // "module:Class" for a class from a module file; bare for one
                                                 // from registerSourceModule or the bundled library
    fum::unordered_map<std::string, Handle> methods;
    Handle base{};
    bool   hasBase = false;
    const Handle* findMethod(const ObjectArena&, const std::string& n) const;   // walks base chain
    Handle callFull(KiritoVM&, std::span<const Handle> pos,
                    std::span<const NamedArg> named);                           // instantiate + kwargs
};

class InstanceValue : public Object {
public:
    Handle cls{};
    std::string className;
    AttrMap attrs;                               // name -> Handle
    Handle callKw(KiritoVM&, std::span<const Handle> args, std::span<const NamedArg> named) override;
    const Handle* findMethod(const ObjectArena&, const std::string& n) const;
};
```

Both are read-only views for you: write attributes with `setAttr`, which carries the write barrier. A
`NativeClass` also reports `ValueKind::Instance`, so recognise a Kirito instance with
`dynamic_cast<InstanceValue*>`, not by its kind. `SuperValue` is the proxy behind `self._super_()`.

### `KiFunction` (in `function.hpp`)

The value of a `Function(...)` literal. Call it like any other callable, through `Value::call` or `applyCall`.

### Naming helpers

`binOpMethod(BinOp)` and `unOpMethod(UnOp)` give the special-method name of an operator (`"_add_"`, `"_lt_"`,
`"_neg_"`; `""` for `in`). `isPrivateName(name)` is true for a single leading underscore without a trailing one.
`classBareName("module:Class")` gives `Class`.

---

## 13. Scopes and modules

### `EnvValue` (in `environment.hpp`)

```cpp
class EnvValue : public Object {
public:
    EnvValue();
    explicit EnvValue(Handle parent);
    bool          hasParent() const;
    Handle        parent() const;
    void          define(ObjectArena&, const std::string& name, Handle h);        // set or overwrite
    bool          assignLocal(ObjectArena&, const std::string& name, Handle h);   // rebind if present
    const Handle* findLocal(const std::string& name) const;
    const auto&   locals() const;                                     // (name, Handle) pairs, in order
};
```

A lexical scope: names in order of definition plus an optional parent scope. `envLookup(arena, scope, name)` walks
the chain. Lookup is linear in the size of a scope, because function scopes are small and module names are resolved
at compile time.

The scope of `evalIn` and the parent of `newScope` must be `vm.global()` or a handle that `newScope` or
`newModuleScope` returned; both throw `KiritoError` for a handle of any other kind. Code that `evalIn` runs sees
the names of its scope and of every scope above it, up to `global()`, as the run time does: a name bound in a
`newScope` parent resolves (the nearest binding wins, and shadows a built-in of the same name), and only a name bound
nowhere on that chain is the compile-time `name '…' is not defined`. A name found in a parent is read by name when
the code runs, so a later rebinding of it is seen; a name the chain gains after the code was compiled is seen by
code compiled afterwards. To run code in a scope that you control, and read its variables afterwards, combine
`newModuleScope` with `evalIn`:

```cpp
RootScope rs(vm);
Handle scope = rs.add(vm.newModuleScope());
vm.evalIn("var width = 640\nvar height = width // 2\n", scope, "settings.ki", /*indexTopLevel=*/true);
const Handle* height = static_cast<EnvValue&>(vm.arena().deref(scope)).findLocal("height");
std::printf("%s\n", height ? vm.stringify(*height).c_str() : "missing");   // 320
```

### `ModuleValue` (in `module.hpp`)

```cpp
class ModuleValue : public Object {
public:
    explicit ModuleValue(std::string name);
    fum::unordered_map<std::string, Handle> members;                       // a native module's: read freely
    void setMember(ObjectArena&, const std::string& name, Handle h);       // write through this
    bool isLive() const;                                                   // made from Kirito source
    std::optional<Handle> member(KiritoVM&, const std::string& name) const;   // any module; nullopt: none
    std::vector<std::pair<std::string, Handle>> memberList(KiritoVM&) const;  // every member
    const std::string& name() const;
};
```

The value of `import(...)`: a namespace reached by `.` access. A native module keeps its members in `members`, which
C++ sets through `setMember` (while building it, or from one of its functions, as `io.setstdout` does). A module made
from Kirito source (a `.ki` file, `registerSourceModule`) is *live*: its members are its top-level variables, read at
each access, so a module function that rebinds one is seen from outside; its `members` stays empty. Kirito code
cannot assign a member of either kind: `m.x = v` throws.
`member` and `memberList` read either kind. `vm.importModule("math")` returns one from C++, and
`Value(vm, module).getAttr("sqrt")` reads a member.

---

## 14. Functions (native)

### Callable typedefs

```cpp
using NativeFn   = std::function<Handle(KiritoVM&, std::span<const Handle>)>;
using NativeFnKw = std::function<Handle(KiritoVM&,
                                        std::span<const Handle>,
                                        std::span<const NamedArg>)>;

struct NamedArg { std::string name; Handle value; };      // handle.hpp: one `name = value` argument
```

### `NativeParam`

```cpp
struct NativeParam {
    std::string name;
    std::string annotation;                      // "" if unannotated; shown by inspect, not checked
    bool   hasDefault = false;
    Handle defaultValue{};

    NativeParam(std::string n, std::string ann = "");
    NativeParam(std::string n, std::string ann, Handle def);
};
```

### `NativeFunction` — full surface

```cpp
class NativeFunction : public Object {
public:
    // Constructors — the three shapes are shown in Section 6.

    const std::string&              name() const;
    bool                            acceptsKwargs() const;        // shape 3
    bool                            hasSignature() const;         // shape 2
    const std::vector<NativeParam>& params() const;
    const std::string&              returnType() const;

    Handle call  (KiritoVM&, std::span<const Handle> args) override;                     // binds defaults
    Handle callKw(KiritoVM&, std::span<const Handle> args, std::span<const NamedArg>) override;  // as Kirito

    // Bind positional + named against the declared signature into a flat positional vector
    // (fills defaults, throws on unknown / duplicate / missing arguments). Shape 2 only.
    std::vector<Handle> bindArgs(std::span<const Handle> positional,
                                 std::span<const NamedArg> named) const;
};
```

`callKw` follows the rule of a Kirito call: shape 3 receives the keywords, shape 2 binds them with `bindArgs`,
and shape 1 accepts none (`<name>() got an unexpected keyword argument '<k>'`); without keywords it is `call`.

Its Kirito type name is `Function`, the same as a Kirito function's. `applyCall` is the simplest way to call any
callable with keyword arguments.

---

## 15. `KiritoVM` — full surface

The subset in [Section 2](#2-entry-points) is what most embedders use. The rest is for direct arena
access and GC control:

```cpp
class KiritoVM {                                 // vm.hpp
public:
    KiritoVM();                                  // built-ins and standard library included
    explicit KiritoVM(std::uint64_t hashSeed);   // a fixed Dict/Set bucket seed, to reproduce a layout
    ~KiritoVM();
    static KiritoVM* activeVM();                 // the newest live VM of this thread, or nullptr

    // arena + allocation
    ObjectArena&       arena();
    const ObjectArena& arena() const;
    Handle             alloc(std::unique_ptr<Object> obj);   // may collect first

    // interned singletons + primitive construction
    Handle none() const;
    Handle ellipsis() const;
    Handle undefined() const;                    // internal marker; never let it reach Kirito code
    Handle makeBool(bool v) const;
    Handle makeInt   (int64_t v);
    Handle makeFloat (double v);
    Handle makeString(std::string v);            // UTF-8 only; other bytes throw

    // scopes
    Handle global() const;                       // the built-ins and your registerGlobal names
    Handle newScope(Handle parent);
    Handle newModuleScope(bool isMain = true);   // binds `arglist` and `argmain`
    void   setArgs(const std::vector<std::string>& args);

    // running code
    Handle runSource(std::string_view source, std::string_view chunkName = "<main>");
    Handle runRepl  (std::string_view source);
    Handle evalIn   (std::string_view source, Handle scope, std::string_view chunkName = {},
                     bool indexTopLevel = false,             // pass true for a module scope
                     std::string_view moduleName = {});      // qualifies its classes as `moduleName:Class`
    std::string stringify(Handle h) const;

    // registering
    void        registerGlobal(const std::string& name, Handle value);   // also replaces a built-in
    using ModuleFactory = std::function<Handle(KiritoVM&)>;              // returns a ModuleValue's handle
    void        registerModule(std::string name, ModuleFactory factory);
    template<class T> void install();                                    // T : NativeModule
    void        registerSourceModule(std::string name, std::string_view source);
    Handle      importModule(const std::string& name);
    void        addLibPath(std::string dir);
    const std::vector<std::string>& libPaths() const;

    // class + deserializer registries (for serialize, dump, copy)
    void          registerClass(const std::string& name, Handle cls);    // automatic for a `class` statement
    const Handle* findClass     (const std::string& name) const;         // exact name
    const Handle* findClassFuzzy(const std::string& name) const;         // else the same name in any module
    Handle        stopIterationClass() const;
    void          registerDeserializer(std::string name, std::function<Handle(KiritoVM&, Handle)> factory);
    const std::function<Handle(KiritoVM&, Handle)>* findDeserializer(const std::string& name) const;

    // GC roots: prefer the RAII guards below
    void        pushTemp(Handle h);              // RootScope
    std::size_t tempMark() const;                //   "
    void        popTempTo(std::size_t mark);     //   "
    void        pinHandle(Handle h);             // PinnedHandle, and every wrapper that allocates
    void        unpinHandle(Handle h);           //   "
    void        pushAuxRoots(const std::vector<Handle>* v);   // AuxRoots; the vector must outlive the pop
    void        popAuxRoots();                                 //   "  throws when none is registered
    std::size_t auxRootMark() const;                           //   "
    void        popAuxRootsTo(std::size_t mark);               //   "  throws for a mark above the stack

    // GC control and statistics
    void        collectGarbage();                // a major collection now
    void        minorCollect();
    void        collectIfDue();                  // the collection payload growth asks for, if any (a safe point)
    void        setGcThreshold(std::size_t n);   // collect every n allocations, every 8th time fully
    static constexpr std::size_t maxGcThreshold();          // SIZE_MAX / 8
    static void requireGcThreshold(std::size_t n);          // throws unless 1 <= n <= maxGcThreshold()
    void        setGcEnabled(bool on);           // GcPauseScope
    bool        gcEnabled() const;
    std::size_t liveCount() const;               // O(capacity)
    std::size_t youngCount() const;
    std::size_t arenaCapacity() const;
    std::size_t gcMinorCount() const;   std::size_t gcMajorCount() const;
    uint64_t    gcMinorNanos() const;   uint64_t    gcMajorNanos() const;     // time spent collecting

    // limits and the inlining switch
    void        setMaxCallDepth(std::size_t n);  // n >= 1, else throws
    void        setMaxStackBytes(std::size_t n); // n >= 1, else throws
    static constexpr std::size_t kDefaultMaxCallDepth;   // 1000 (350 under a sanitizer)
    std::size_t callDepth() const;
    void        enterCall();                     // CallGuard
    void        leaveCall();                     //   "
    void        setInliningEnabled(bool on);
    bool        inliningEnabled() const;

    // errors and diagnostics
    const std::vector<TraceFrame>& lastTraceback() const;     // of the last error Kirito code caught
    void                           setLastTraceback(std::vector<TraceFrame> tb);
    const std::string&             currentChunkFile() const;  // of the code being run, or ""
    const std::string&             currentModuleName() const; // "" in the main script

    // multiprocessing hookup
    KiritoDispatcher* dispatcher() const;                      // nullptr for a bare VM
    void              setDispatcher(KiritoDispatcher* d);      // called by the dispatcher
};
```

Public members not listed here (`acquireStack`, `protoGet`, `pinConst`, `internChunkName`, `programForFile`,
`setBootstrapping`, `buildBuiltinIndex`, …) serve the compiler and the dispatcher, and may change at any time.
`evalIn`'s `moduleName` gives the classes the source defines the identity an imported module's classes have
(`module:Class`), which `isinstance` with a class value, `serialize` and `dump` go by; the dispatcher passes it when a
worker loads a spawned function's file.

### The garbage collector's cadence

By default a minor collection runs every 32,768 allocations. The first major one runs after 100,000
allocations; each later one after 4 times as many allocations as there were live objects after the previous one,
but at least 131,072. The cost of collecting
thus stays a constant factor per allocation, however large the heap is. `setGcThreshold(n)` fixes both
intervals and turns the adaptation off: a minor collection every `n` allocations, a major one every `8 * n`.
`n` must be from 1 to `maxGcThreshold()` (`SIZE_MAX / 8`, so that `8 * n` fits); 0 or a larger value throws
`setGcThreshold: the threshold must be from 1 to <max>, got <n>` and keeps the threshold in force. The
dispatcher's `setGcThreshold(0)` is different: it means "pin nothing" (see
[`KiritoDispatcher`](#kiritodispatcher-in-dispatcher-hpp-the-recommended-way)).

The built-ins and the standard library are registered by the constructor, once. There is no call to register them
again (`installBuiltins` and `installStandardLibrary` are private): that would replace a global you replaced with
`registerGlobal`, or a module you registered under a standard name, such as a `sys` you disabled.

The bytes values own outside themselves (`Object::nativeBytes()`: a Matrix's numbers, a String's text, a List's
elements) are a second trigger, since a single object can own hundreds of megabytes. A minor collection also runs once
32 MB of them have been allocated, or grown in place, since the last collection, and a major one once the bytes that
reached the old generation since the last major (promoted by minor collections, or grown in place by old values) equal
what the last major found live, but at least 64 MB. Memory in use thus stays within about twice the live data plus
those amounts, and a major collection, which costs O(live objects), still comes at most once per as many bytes
allocated as are live. This trigger is active under `setGcThreshold(n)` too; with collection paused, nothing
runs.

### The inlining switch

Kirito inlines certain calls at compile time (see the [performance reference](bonus-07-performance.html)).
Inlining never changes results, and an error inside an inlined call shows the same traceback frames either way, so the
switch exists only for debugging, as `ki --no-inline` does.

```cpp
vm.setInliningEnabled(false);   // before running any code
```

The flag is read when a function is compiled, on its first call, so set it before you run anything. Turning it
off also turns every `InlineFunction` into a plain `Function`, so a program that fails to compile because a call
cannot be inlined runs with inlining off. All other language rules stay the same.

### RAII guards

```cpp
struct RootScope {                          // roots for a C++ scope (the rooting rule, Section 3)
    KiritoVM&   vm;                         // public data, read-only by convention
    std::size_t mark;                       // the root stack's height at construction
    explicit RootScope(KiritoVM& v);
    ~RootScope();
    Handle add(Handle h);
    void   addAll(const std::vector<Handle>& hs);
};

template <std::size_t N> class AuxRoots {   // N root slots that nested RootScopes cannot drop
public:
    explicit AuxRoots(KiritoVM& vm);
    Handle& operator[](std::size_t i);      // throws `AuxRoots: slot <i> is out of range for <N> slots`
};

struct GcPauseScope { KiritoVM& vm; bool prev;                                   // prev: the setting to restore
                      explicit GcPauseScope(KiritoVM& v); ~GcPauseScope(); };   // no automatic GC
struct CallGuard    { KiritoVM& vm; explicit CallGuard(KiritoVM& v); ~CallGuard(); };   // one nested call
```

`AuxRoots` registers its slots on a stack shared with the interpreter, so destroy them in reverse order of construction
(locals do this by themselves); another order aborts with `kirito: invariant violated: destroy AuxRoots in reverse order only`, in every build, as
`RootScope` does for its rule. The raw
pops refuse a misuse instead of corrupting that stack: `popAuxRoots()` with nothing registered throws `popAuxRoots: no
auxiliary root region is registered`, and `popAuxRootsTo(mark)` with a mark above `auxRootMark()` throws
`popAuxRootsTo: mark <m> is above the <n> registered auxiliary root regions`; neither changes anything then.

Use a `CallGuard` in a native function that recurses by itself, so that the recursion limit covers it.
`PinnedHandle` (value.hpp) is the root to *store*: see [the rooting rule](#the-rooting-rule).

---

## 16. `ObjectArena` (in `arena.hpp`)

The single owner of every Kirito value of a VM.

```cpp
class ObjectArena {
public:
    Object&       deref(Handle h);               // throws "dangling handle (...)" on a bad handle
    const Object& deref(Handle h) const;
    bool          holds(Handle h) const;         // whether deref(h) would succeed: h names a live object here
    Handle        requireLive(Handle h, const char* op) const;   // h, or throws "<op>: the Handle is empty or stale"
    std::size_t   liveCount() const;
    std::size_t   youngCount() const;
    std::size_t   capacity() const;              // slots allocated so far; never shrinks
    std::uint64_t hashSeed() const;              // per-VM seed of Dict/Set bucket placement
    template <class Fn> void forEachLive(Fn fn); // fn(Object&) for every live object; must not allocate
    void notePayloadGrowth(const Object& o, std::size_t before);  // o grew in place from `before` nativeBytes
};
```

`deref` is O(1). Allocate with `vm.alloc(...)`, never with `arena().alloc(...)`, which skips the collection
schedule. `holds` is the check that does not throw: an importer, say, tests a handle a factory returned with it. The
remaining public members are the collector's.

---

## 17. Multiprocessing internals

The cross-VM primitives that the `parallel` module hands to Kirito. C++ code in the same process can use them too,
for example to feed a worker from a C++ thread: they are the only part of the API that is safe to share between
threads.

```cpp
class KiritoDispatcher {                         // continued from Section 2
    std::shared_ptr<ConcurrentQueue> createQueue(std::size_t maxsize);   // 0 = unbounded
    std::shared_ptr<Lock>            createLock();
    std::shared_ptr<Event>           createEvent();
    std::shared_ptr<Semaphore>       createSemaphore(int64_t permits);
    std::shared_ptr<Barrier>         createBarrier(int64_t parties);
    std::shared_ptr<ConcurrentQueue> queueById(uint64_t id);             // also lockById, eventById,
                                                                         // semaphoreById, barrierById
    uint64_t    spawnTask(std::string sourceFile, uint32_t line, uint32_t col, std::string argsBlob,
                          std::string moduleName = {}, std::string functionSource = {});
    bool        taskDone(uint64_t id);
    std::string joinTask(uint64_t id, bool& hasError, std::string& errorText);
    void        forgetTask(uint64_t id);         // nobody will join it: drop its result
    void        configureVM(KiritoVM& vm);       // installs `parallel` and the settings into a VM
};

class Waitable {                                 // dispatcher.hpp
public:
    virtual ~Waitable() = default;
    virtual void abort() = 0;                    // wake blocked callers so shutdown can join
};

enum class WaitResult { Ok, TimedOut, Closed, Aborted, Reentrant, Broken };
```

Every blocking operation returns a `WaitResult`; the `parallel` module turns it into an exception. `timeout` is a
`std::optional<double>` in seconds: `nullopt` or `+inf` waits without limit, `0` polls, and NaN or a negative value
throws `parallel: timeout must be >= 0 (use None to wait forever)` before the operation changes anything.

- **`ConcurrentQueue`** — `put(blob, block, timeout)`, `get(block, timeout, out)`, `close()`, `closed()`, `size()`,
  `empty()`, `full()`. It carries `dump` blobs. After `close()`, `put` returns `Closed`, and `get` first drains the
  queue and then returns `Closed`.
- **`Lock`** — `acquire(block, timeout)`, `release()`, `locked()`. Not reentrant: a second `acquire` by the same thread
  returns `Reentrant`. Another thread may release it. `release` returns `false` if the lock was not held.
- **`Event`** — `set()`, `clear()`, `isset()`, `wait(timeout)`.
- **`Semaphore`** — `acquire(block, timeout)`, `release()`. Releasing more than was acquired adds permits; `release`
  returns `false` only when the count cannot grow.
- **`Barrier`** — `wait(timeout, indexOut)`, `resetBarrier()`, `parties()`, `nwaiting()`. A timeout or a reset makes
  every waiter of that round return `Broken`.

Like the Kirito constructors, `createSemaphore` with a negative count throws `parallel.Semaphore: value must
be >= 0` and `createBarrier` with fewer than 1 party `parallel.Barrier: parties must be >= 1`.

`id()` identifies each object; the `xById` lookups find it again, or return null. Ids start at a random number, so
an id from another dispatcher is unknown. The dispatcher keeps every primitive until it is destroyed.

`spawnTask` finds the function at `line:col` of the file. Pass `KiFunction::moduleName`, so that its classes have the
names they have after `import`, and the `source` of its `FunctionExpr`, so that a file edited since is an error.

`packArgs(vm, positional, named)` makes the argument blob for `spawnTask`, `unpackArgs(vm, packed, pos, named)`
undoes it, and `findFunctionBySpan(program, line, col, depthOut)` finds a function literal by its position. The
result of `joinTask` is a `dump` blob, valid when `hasError` is false. `joinTask` may be called once per task.
`taskDone` is `true` for a finished task and also for an id it does not know, such as one already joined. A task
that will never be joined must be forgotten with `forgetTask`, or the dispatcher keeps its result until it is
destroyed; the `parallel` module does this when the garbage collector frees a Task that was not joined.
A VM you pass to `configureVM` refers to the dispatcher from then on: destroy it before the dispatcher.

```cpp
KiritoDispatcher dispatcher;
auto queue = dispatcher.createQueue(0);
std::thread producer([queue] {                   // a thread with a VM of its own
    KiritoVM worker;
    Handle h = worker.runSource("{\"answer\": 6 * 7}\n");
    queue->put(dumpfmt::write(worker, h), true, std::nullopt);
});
std::string blob;
queue->get(true, std::nullopt, blob);
producer.join();
KiritoVM& vm = dispatcher.mainVM();
std::printf("%s\n", vm.stringify(dumpfmt::read(vm, blob)).c_str());   // {'answer': 42}
```

---

## 18. Enums, structs, and numeric helpers

### `ValueKind` (in `object.hpp`)

```cpp
enum class ValueKind {
    None, Bool, Integer, Float, String,
    Array, List, Set, Dict,
    Function, NativeFunction, Module, Class, Instance,
    Environment,
    Iterator,             // range, map, filter, zip, enumerate, iter
    Slice, Ellipsis,      // a:b:c and ... inside an index
};
```

`Object::kind()` returns one of these. `Array` is reserved and no value has it. `Instance` covers instances of
Kirito classes *and* every `NativeClass<T>`, `Bytes` included.

### `BinOp` / `UnOp` (in `common.hpp`)

```cpp
enum class BinOp { Add, Sub, Mul, Div, FloorDiv, Mod, Pow,
                   Eq, Ne, Lt, Le, Gt, Ge, In, NotIn };
enum class UnOp  { Neg, Not };
```

### Kirito's operations from C++ (in `runtime.hpp`)

The interpreter's own implementations, for code that works with raw handles:

| Function | Does |
|---|---|
| `applyCall(vm, callee, positional, named, hiddenLeading = 0)` | call anything, with keyword arguments; `hiddenLeading` leading arguments (a bound receiver) are left out of the counts an arity error reports |
| `applyBinaryOp(vm, op, a, b)` / `applyUnaryOp(vm, op, a)` | an operator, with user overloads |
| `kiEquals(vm, a, b)` / `kiLessThan(vm, a, b)` | `==` and `<` as a C++ `bool` |
| `isInstanceOf(vm, value, class)` / `typeMatches(vm, value, "Name")` | the test behind `isinstance` and annotations |
| `streamIterate(vm, src, err, fn)` | visit each element of an iterable; `fn(Handle)` returns `false` to stop |
| `rootedIterate(vm, src, rootScope, err)` | all elements as a vector, rooted in the given scope |
| `drainLazy(vm, lazyIterator, rootScope, limit = SIZE_MAX)` | at most `limit` elements of a `LazyIterator`, each rooted in `rootScope`; a `LazyRootScope` keeps what the iterator holds alive during each pull |
| `isStopIteration(vm, h)` | whether `h` is the built-in `StopIteration` class or an instance of it |
| `inspectValue(vm, h)` | the text of `inspect(value)` |

The results are new handles: root them, or wrap them with `Value::adopting`.

### Error messages of the interpreter, for your natives

A native that fails the way a built-in does should say so in the same words. These build the `KiritoError` (throw it):

| Function | Message |
|---|---|
| `missingArgumentError(callee, param)` (function.hpp) | `<callee>() missing required argument '<param>'` |
| `unexpectedKeywordError(callee, keyword)` | `<callee>() got an unexpected keyword argument '<keyword>'` |
| `repeatedArgumentError(callee, param)` | `<callee>() got multiple values for argument '<param>'` |
| `tooManyPositionalError(callee, declared, given)` / `tooFewPositionalError(callee, required, given)` | `<callee>() takes at most/at least <n> positional argument(s) but <m> given` |
| `unsupportedBinaryError(left, op, right)` / `unsupportedUnaryError(type, op)` (exceptions.hpp) | `type '<L>' does not support the binary operator '<op>' with '<R>'` / `... the unary operator ...` |
| `notIterableError(context, type)` | `<context>, got '<T>'` |
| `unhashableError(type)` | `unhashable type '<T>'` |

`calleeLabel(name)` gives `name()`, or `function` for an empty name. For Integer arithmetic that must throw on overflow
as Kirito's does, `common.hpp` has `checkedAdd`, `checkedSub`, `checkedMul`, `checkedNeg`, `checkedAbs`,
`checkedFloorDiv`, `checkedPow` and `checkedShl` (each throws `integer overflow: <expression> is out of the Integer
range`), `floorMod` (Kirito's `%`) and `integerFromUnsigned(v)` (an unsigned value, throwing above 2⁶³ − 1).

Free functions and types that this page does not name (`binaryText`, `decodeCookedEscape`, `envAssign`, the
`bytesutil` helpers, …) are internal, like the unlisted members of `KiritoVM`, and may change at any time.

### `SourceSpan`, `TraceFrame`, `formatTraceback` (in `common.hpp`)

```cpp
struct SourceSpan {
    uint32_t line = 0;                            // 1-based; 0 means "no position"
    uint32_t col = 0;                             // 1-based, in characters (code points), not UTF-8 bytes
    uint32_t length = 0;                          // a token's extent, in bytes
};

struct TraceFrame {
    std::string function;                         // the name, "<function>" (anonymous) or "<module>"
    std::string file;                             // source chunk
    uint32_t    line = 0;
};

std::string formatTraceback(const std::vector<TraceFrame>&);   // "Traceback (most recent call last): ..."; "" if empty
```

The frames of an error are innermost first; `formatTraceback` prints the outermost first. An inlined call contributes the
frame a real call would have.

### Numeric helpers (in `common.hpp`)

- `toSize(n)` — an integer as `std::size_t`, saturating where `size_t` is 32-bit.
- `parseDouble(s, consumed = nullptr)` — like `std::stod`, but accepts underflow; an overflow gives ±inf, and a
  `nan(...)` with a payload throws `std::invalid_argument`.
- `floatClose(a, b, relTol, absTol)` — `|a - b| ≤ max(relTol · max(|a|, |b|), absTol)`, the rule behind
  `.compare(...)`. NaN is never close; equal infinities are.
- `hexDigitValue(char)` — 0–15, or -1. `toHexLower(bytes)` — lowercase hex.
- `kMaxRepeat` (256 Mi) — the largest String, Bytes or List that repetition or padding may build.

### Static analysis (in `analyzer.hpp`)

`ki` prints warnings before it runs a script. To get them in your program, parse the source and run the analyzer:

```cpp
std::string source = "var a = 1 / 0\nlen(1, 2, 3)\n";
Lexer lexer(source);
Parser parser(lexer.tokenize());
ast::Program program = parser.parseProgram();          // throws KiritoError on a syntax error
Analyzer analyzer(builtinCallCheck(vm));               // the VM must outlive the analyzer
for (const std::string& line : formatWarnings(analyzer.analyze(program), "script.ki"))
    std::printf("%s\n", line.c_str());
```

```
script.ki:1:11: warning: this division always fails (the divisor is zero)
script.ki:2:4: warning: this call always fails: len() takes at most 1 positional argument(s) but 3 given
```

`analyze` returns `std::vector<Warning>`, each with a `span` and a `message`. Without `builtinCallCheck` the
analyzer does not check calls of built-in functions.

### Version

`kVersion` (`version.hpp`) is the version string, such as `"2.0.0"`.

---

## 19. The tensor engine

`kirito::tensor` (`tensor.hpp`) is the N-dimensional array engine under the `tensor`, `matrix` and `complex`
modules. It does not depend on the rest of Kirito, so C++ code can include it alone. Autograd is not part of it: that
is in the `tensor` module.

```cpp
namespace ts = kirito::tensor;
ts::Tensor<double> a(ts::Shape{2, 2}, std::vector<double>{4, 3, 6, 3});
ts::Tensor<double> b(ts::Shape{2}, std::vector<double>{10, 12});
ts::Tensor<double> x = ts::solve(a, b);
std::printf("%g %g\n", x.data[0], x.data[1]);      // 1 2
```

```cpp
using Shape = std::vector<std::size_t>;
struct TensorError : std::runtime_error { … };      // every error of the engine

template <class T> class Tensor {
public:
    Shape shape;
    std::vector<T> data;                         // contiguous, row-major
    Tensor() = delete;                            // say which: Tensor(Shape{}) is the scalar 0, Tensor(Shape{0}) empty
    explicit Tensor(Shape s, T fill = T{});
    Tensor(Shape s, std::vector<T> d);           // throws if the sizes disagree
    std::size_t ndim() const;   std::size_t size() const;   Shape strides() const;   bool isScalar() const;
    T& at(const Shape& idx);    T at(const Shape& idx) const;                        // bounds-checked
};
```

| Group | Functions |
|---|---|
| Shape | `reshape`, `flatten`, `permute`, `transpose`, `flip`, `sliceAxis`, `concatenate`, `takeAxis0`; `numel`, `checkedNumel`, `rowMajorStrides`, `broadcastShapes`, `unravel`, `slicePicks` |
| Elementwise | `mapUnary(t, fn)`, `elementwise(a, b, op)` (broadcasting), `add`, `sub`, `mul`, `div`, `negate`, `scalarOp(a, s, op)` (`op` one of `+ - * /`, else `scalarOp: unknown operator '<c>'`); `nanpropMax(a, b)` / `nanpropMin(a, b)` (a NaN wins) |
| Products | `matmul` (rank ≥ 2, batched), `dot`, `outer`, `kron` |
| Reductions | `sumAll`, `prodAll`, `minAll`, `maxAll`, `reduceAxis(t, axis, comb, identity)`, `cumulative(t, axis, op)` |
| Linear algebra | `solve`, `luFactor` / `luSolve`, `determinant`, `inverse`, `trace`, `maxAbsElem` |

`T` is `double` or `std::complex<double>` in Kirito itself. Every function returns a new tensor. A tensor has at
most 64 dimensions (`kMaxRank`) and 67,108,864 elements (`kMaxElems`); a larger result throws `TensorError`. A
Kirito `Tensor` value is a `TensorVal` (`stdlib_tensor.hpp`) whose `store` is a
`std::variant<Tensor<double>, Tensor<cdouble>>`.

`sliceAxis(t, axis, start, stop, step)` takes resolved bounds, as Kirito's slicing produces them after clamping:
for a positive `step` `0 ≤ start, stop ≤ len`, for a negative one `-1 ≤ start, stop ≤ len − 1` (`-1` is before the
first element); `stop` is exclusive. Other bounds throw `slice bounds out of range: …`, and a zero `step` throws.
`slicePicks(start, stop, step)` lists the indices of such a walk for any `int64` bounds, without overflow; more
than `kMaxElems` of them throw.

`solve` factorizes with partial pivoting, O(n³) once and O(n²) for each right-hand side. Its two halves are public:
`luFactor(a)` returns an `LU<T>` (its `singular` flag set for a singular matrix), and `luSolve(lu, b)` solves for
each column of `b`. They check nothing: `a` must be square and 2-D, `lu` not singular, and `b` 2-D with `lu.n`
rows; `solve`, `inverse` and `determinant` check these first. `solve` and `inverse` throw
on a matrix that is singular, judged relative to its largest element, or not finite; `determinant` returns 0 for a
singular one.

### Kernels (in `tensor_kernels.hpp`)

The inner loops are templates in `kirito::tensor::kernels` over plain pointers and sizes. This is the place to put a
SIMD or GPU version: replace a body, or add an overload for your element type.

| Kernel | Contract |
|---|---|
| `mapUnaryContig`, `ewiseBinaryContig`, `ewiseTernaryContig` | independent elements: any order is allowed, except that an operation that throws must throw for the first offending element |
| `reduceContig`, `reduceStrided`, `dotContig` | fold strictly from left to right |
| `matmulIKJ(A, B, O, m, k, n)` | `O += A · B`; `O` must start as zeros; each output element adds its products in ascending order of the shared index |
| `gatherStrided` | copies a strided selection into a contiguous buffer |

Keep the order in the order-sensitive kernels: the tests compare results bit for bit.

---

## 20. Header layout

`#include "kirito.hpp"` includes every header below. The internal headers of the interpreter core are:

| Header | Purpose |
|--------|---------|
| `common.hpp` | `SourceSpan`, `TraceFrame`, `BinOp`/`UnOp`, `formatTraceback`, `toSize`, `parseDouble`, `floatClose`, limits, the UTF-8 checks (`firstInvalidUtf8`, `requireUtf8`, `outsideText`, `readUtf8Chars`) |
| `exceptions.hpp` | `KiritoThrow`, `KiritoError`, `unhashableError` |
| `handle.hpp` | `Handle`, `NamedArg`, `std::hash<Handle>` |
| `hashmix.hpp` | `HashValue`, `hashInt`, `hashDouble`, `hashBytes`, the seeded bucket hashes |
| `object.hpp` | `Object`, `ValueKind`, `LazyIterator`, `PullResult`, `StringifyCtx`, `EqualsGuard`, `singleKey` |
| `arena.hpp`, `pool.hpp` | `ObjectArena`; the small-object pool |
| `builtins.hpp` | scalar values, `StrVal`, `SliceVal`, UTF-8 and stringify helpers |
| `collections.hpp` | `ListVal`, `DictVal`, `SetVal`, `requireHashable`, `requireUsableKey`, `stringifyGuarded` |
| `bytes.hpp` | `BytesVal`, `argStringOrBytes`, `base64Encode` |
| `class_value.hpp` | `ClassValue`, `InstanceValue`, `SuperValue`, `binOpMethod`, `unOpMethod`, `isPrivateName` |
| `environment.hpp`, `module.hpp` | `EnvValue`, `envLookup`; `ModuleValue` |
| `function.hpp` | `NativeFn`, `NativeFnKw`, `NativeParam`, `NativeFunction`, `KiFunction` |
| `native.hpp` | argument helpers, `sliceIndices`, `ModuleBuilder`, `NativeModule`, `NativeClass`, `makeMethod` |
| `value.hpp` | `Value` and its typed wrappers, `Args`, `PinnedHandle` |
| `vm.hpp` | `KiritoVM`, `RootScope`, `AuxRoots`, `CallGuard`, `GcPauseScope` |
| `runtime.hpp` | operators, calls, iteration helpers, the built-in functions and methods |
| `decimal_round.hpp` | `decimalround`: the exact decimal rounding behind `round(x, n)` and Float formatting |
| `dispatcher.hpp` | `KiritoDispatcher`, `Waitable`, `ConcurrentQueue`, `Lock`, `Event`, `Semaphore`, `Barrier` |
| `tensor.hpp`, `tensor_kernels.hpp` | the [tensor engine](#19-the-tensor-engine); usable alone |
| `analyzer.hpp` | `Analyzer`, `Warning`, `formatWarnings`, `builtinCallCheck` |
| `version.hpp` | `kVersion` |
| `stdlib_*.hpp` | the standard-library modules, one `NativeModule` each; `stdlib_kimodules.hpp` holds those written in Kirito |

The hash map and set of the public types (`ClassValue::methods`, `ModuleValue::members`, `StringifyCtx::active`) are
`fum::unordered_map` and `fum::unordered_set` from `src/fum/`, in the global namespace `fum`; they behave like the
`std::` ones.

The compiler front and back end (`lexer.hpp`, `ast.hpp`, `parser.hpp`, `resolver.hpp`, `locals.hpp`, `bytecode.hpp`,
`compiler.hpp`, `bytecode_vm.hpp`) and the algorithm and platform headers (`hashing.hpp`, `deflate.hpp`,
`regex_engine.hpp`, `wide_int.hpp`, `*_compat.hpp`) are internal.

On Windows, `kirito.hpp` includes `<winsock2.h>` and `<windows.h>` with `WIN32_LEAN_AND_MEAN`. Include it before any
header of yours that includes `<windows.h>`.

---

## 21. Names taken after `using namespace kirito`

A type of yours with one of these names then fails with `error: reference to 'X' is ambiguous`. Use a prefix
(`AppEvent`), put your types in a namespace of their own and write `kirito::` in front of Kirito's, or import only the
names you use (`using kirito::Value;`).

- **Values and API**: `Value`, `Bool`, `Integer`, `Float`, `String`, `Bytes`, `List`, `Dict`, `Set`, `Args`, `Handle`,
  `HashValue`, `NamedArg`, `PinnedHandle`, `RootScope`, `AuxRoots`, `CallGuard`, `GcPauseScope`, `NativeFn`, `NativeFnKw`,
  `NativeParam`, `NativeFunction`, `NativeModule`, `NativeModuleState`, `NativeClass`, `ModuleBuilder`, `Arity`, `KiFunction`, `KiritoVM`,
  `KiritoDispatcher`, `KiritoError`, `KiritoThrow`, `Object`, `ObjectArena`, `ValueKind`, `BinOp`, `UnOp`, `LazyIterator`,
  `PullResult`, `SourceCursor`, `LazyRootScope`, `SourceSpan`, `TraceFrame`, `StringifyCtx`, `EqualsGuard`, `CardTable`, `AttrMap`,
  `TransparentStrHash`, `EntryIndex`, `Tolerances`
- **Concurrency**: `Event`, `Lock`, `Semaphore`, `Barrier`, `Task`, `ConcurrentQueue`, `Waitable`, `WaitResult`
- **Compiler**: `Lexer`, `Token`, `TokenType`, `Parser`, `Resolver`, `Compiler`, `Analyzer`, `Warning`, `CallCheck`,
  `NameSet`, `Op`, `Instr`, `Proto`, `CallSpec`, `MethodCallSpec`,
  `EnvVarRef`, `AnnotationCheck`, `UnpackSpec`, `FormatSpec`, `SwitchTable`, `BytecodeVM`, `IterCursor`,
  `ProbeScope`, `InlineSite`, `IntegerOpResult`, `BindingSites`, `NameBindings`
- **Standard library**: `DateTime`, `DateFormatter`, `BytesIO`, `IoStream`, `StdStream`, `RandomState`, `NoGradCtx`,
  `TensorGradMode`, `RegexCache`, `TensorGradNode`, `MathOp`, `Flow`, `cdouble`, `HttpOptions`, `HttpOptionSpec`, `Multipart`,
  `TextPairs`, `TempDirectoryCandidate`, `WaitArgs`
- **Every name that ends in** `Val`, `Value`, `Module` or `LazyIterator`: `StrVal`, `MatrixVal`, `SocketVal`,
  `EnvValue`, `MathModule`, `MapLazyIterator`, …
- **Namespaces**: `ast`, `tensor`, `hashing`, `hashmix`, `deflate`, `kimod`, `pool`, `wide`, `detail`, `net`, `json`, `mat`,
  `cpx`, `tns`, `bigint`, `reng`, `serial`, `serde`, `dumpfmt`, `bytesutil`, `gzipfmt`, `redetail`, `cryptossl`, `bits`,
  `decimalround`, `dispatch_detail` and the `*compat` ones
- Outside `kirito`, the headers also declare the namespace `fum` (see [Section 20](#20-header-layout)).

Kirito's own type names do not clash: the C++ classes behind `Matrix`, `Tensor`, `Complex`, `Socket`, `Response`, `Match`
and `Queue` have other names (`MatrixVal`, …, `QueueVal`).
