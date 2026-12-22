# Language Guide

A reference for Kirito's syntax and semantics.

## Comments and layout

`#` starts a line comment. Blocks use **significant indentation**: a `:`, then a newline, then an indented
suite (the body cannot share the line with the `:`; only a [function body](#functions) can). Tabs and spaces
both work, but mixing them ambiguously is an error.

```kirito
var x = 5
if x > 0:
    io.print("positive")    # indented block
```

A statement ends at the end of its line. Inside `( )`, `[ ]` and `{ }` line breaks and comments are ignored, so
wrap a long expression in parentheses to continue it; there is no backslash continuation and no `;`. Every
comma-separated list — call arguments, parameters, literals, subscripts, union annotations, `case` labels and
unpacking targets — may end in one trailing comma (`f(a, b,)`), which helps a list written one item per line.

Source files are UTF-8 (a leading byte-order mark and Windows line endings are accepted). Names consist of
ASCII letters, digits and `_`, and do not start with a digit. These words are reserved:

```
and as assert break catch class continue discard elif else False finally for Function if in
InlineFunction None not or pass return switch throw todo True try var while with
```

`case` and `default` are special only inside a [`switch`](#switch), and any word may follow a `.`
(`s.discard(x)`).

## Variables and assignment

`var` declares a name in the current scope, always with a value; bare `=` rebinds the nearest existing
binding (the error `name 'X' is not defined` if it doesn't exist). Assignment binds a **name to a value** — it
does not copy. It is a statement, not an expression: there is no `a = b = 1`, and no `+=` family — write
`a = a + 1`.

```kirito
var a = 1
a = a + 1          # rebinds a
var b = a          # b and a are independent bindings to the same value
```

Reference semantics: `A = B` makes `A` refer to the same value as `B`; mutating a shared mutable
value (List/Dict/Set/instance) is visible through every name bound to it.

**Scoping is strict and lexical.** A name declared anywhere in a scope (with `var`, or as a
`for`/`with`/`catch`/parameter/`class` binding) is *that scope's* binding throughout — so reading or
rebinding it **before its `var` runs** is a `name 'X' is not defined` error, exactly like Python's
`UnboundLocalError`. Kirito never silently falls back to an outer variable of the same name; if you
want the outer value, use a different local name or read it before shadowing:

<!--norun (illustrative — demonstrates the error)-->
```kirito
var x = 1
var f = Function():
    var y = x        # ERROR: x names THIS function's local (declared below), read before its var ran
    var x = 2
    return y
```

**Blocks share their enclosing scope.** Only functions, the module, and class bodies introduce a
scope — `if`/`while`/`for`/`with`/`try` blocks do **not**. So a `var` inside a nested block that
reuses a name from an enclosing block of the *same* scope **rebinds that binding** (it does not create
a new block-local, unlike C/Rust/Swift). Because that is an easy trap, the analyzer warns:

<!--norun (illustrative — analyzer warning, still runs)-->
```kirito
var f = Function(n):
    var x = n
    if True:
        var x = 12   # warning: 'x' shadows an outer 'x' — this REBINDS it (use `=`), not a new local
    return x          # 12, not n
```

Write `x = 12` (a plain rebind) if that is what you mean, or pick a new name for a genuinely separate
value. (Shadowing a name from an *enclosing* function or the module is ordinary lexical shadowing and
is not warned.)

**Closures may read but not rebind a captured variable.** A nested function may freely *read* a variable
from an enclosing function — it sees the variable's current value, not a copy — but rebinding one — `n = n + 1`
on a captured `n` — is a compile error. For per-closure mutable state, capture a **container** and mutate its
element (`box[0] = box[0] + 1`) or return the new value. Assigning a module-level or class name is unaffected
(those are program/class state, not captured locals).

## Types

Dynamically typed, strongly typed. Built-in types:

| Type | Examples |
|------|----------|
| `None` | `None` |
| `Bool` | `True`, `False` |
| `Integer` | `42`, `-7` (64-bit; a result outside the range throws) |
| `Float` | `3.14`, `1.0`, `2e-3` |
| `String` | `"hi"`, Unicode, code-point indexed |
| `Bytes` | raw bytes 0–255, byte indexed — `"hi".encode()`, `Bytes([104, 105])`, `fromhex("6869")` |
| `List` | `[1, 2, 3]` (ordered, mutable) |
| `Set` | `{1, 2, 3}` (unique, insertion-ordered) — an empty one is `Set()` |
| `Dict` | `{"a": 1}` (key→value) — `{}` is an empty Dict |
| `Function` | `Function(x): return x * x`, and every built-in function |

`type(x)` returns the type name as a String. Constructors double as converters: `Integer("42")`,
`Float(3)`, `String(x)`, `Bool(x)`, and `List(iter)`, `Set(iter)`, `Dict(pairs)`. [Types](types.html) describes
each type and its methods.

A `String` is Unicode **code points** (stored UTF-8); a `Bytes` is raw **bytes** — the byte-exact
counterpart for binary data (files, network, `.gz`). Convert with `s.encode([enc])` and
`b.decode([enc])`; `b[i]` is an Integer, slicing yields `Bytes`, iteration yields Integers. See the
[Files & I/O lesson](course-13-files-io.html) for when to reach for it.

Beyond these, Kirito has a native **numeric stack** — `complex` (complex numbers), `matrix` (real
matrices/vectors), and `tensor` (N-dimensional arrays with autograd) — covered in the
[bonus lessons](bonus-04-linear-algebra.html).

## Numbers and arithmetic

Division semantics: `/` always yields a `Float` (`7 / 2 == 3.5`); `//` is floor division (rounding
toward negative infinity); `%` modulo; `**` right-associative exponentiation. `%` is paired with `//`
(`a % b == a - (a // b) * b`), so its result takes the sign of the **divisor**, not the dividend.

```kirito
7 / 2       # 3.5  (Float)
7 // 2      # 3
-7 // 2     # -4   (floors toward negative infinity)
-7 % 3      # 2    (sign follows the divisor)
7 % -3      # -2
2 ** 10     # 1024
```

Integer arithmetic is exact or it throws: a result outside −2⁶³ … 2⁶³−1 is an error (`integer overflow`), never
a wrapped value. Use [`int.BigInt`](stdlib.html#int) for exact arithmetic of any size, and the
[`bits`](stdlib.html#bits) module for fixed-width arithmetic that wraps on purpose (hashes, checksums, random
generators).
Integer literals may be written in decimal, hex (`0xFF`), octal (`0o17`), or binary (`0b1010`). A
leading zero does **not** mean octal — `007 == 7` (octal needs the `0o` prefix). A float literal has a
fraction, an exponent, or both: `3.0`, `0.5`, `2e-3`, `1.5E10`. Digits are required on both sides of the dot
(`.5` and `3.` are errors) unless an exponent follows it (`3.e5`), and `_` cannot separate digits: a letter,
digit or `_` glued to a number (`1e`, `1_000`, `0x1p3`) is an invalid literal. There is no
unary `+`.

There are no bitwise *operators*; the [`bits`](stdlib.html#bits) module has the functions `bitand`, `bitor`,
`bitxor`, `bitnot` and the shifts `shl`, `shr`. On Integers they are exact (`shl` throws when the result leaves
the Integer range); on the module's fixed-width types (`bits.u32`, `bits.Bits(12, signed = True)`, …) all
arithmetic wraps modulo 2**width:

```kirito
var bits = import("bits")
bits.bitand(0xF0, 0x3C)    # 48   (0x30)
bits.bitor(0b1000, 0b0001) # 9
bits.bitxor(5, 1)          # 4
bits.bitnot(0)             # -1
bits.shl(1, 8)             # 256
bits.shr(-8, 1)            # -4   (arithmetic, sign-preserving)
bits.u8(250) + 10          # 4    (a u8 wraps modulo 256)
bits.shl(bits.u64(1), 63)  # 9223372036854775808
```

## Operators

From the loosest to the tightest binding. Operators of one row group from left to right, except where noted.

| Meaning | Operators |
|---|---|
| [conditional expression](#conditional-expression), groups from the right | `a if c else b` |
| logical or | `or` |
| logical and | `and` |
| logical not | `not x` |
| comparison and membership, do not chain | `==` `!=` `<` `<=` `>` `>=` `in` `not in` |
| addition (and concatenation), subtraction | `+` `-` |
| multiplication (and repetition), division, floor division, modulo | `*` `/` `//` `%` |
| negation | `-x` |
| power, groups from the right; `-2 ** 2` is `-4`, `2 ** -1` is `0.5` | `**` |
| call, index or slice, member | `f(…)` `x[…]` `x.name` |

`and`/`or` short-circuit and yield one of their operands; `not` yields a `Bool`. There is no identity
operator: compare `id(a) == id(b)`.

### Comparisons

`<`, `<=`, `>`, `>=`, `==`, `!=` compare two values and yield a `Bool`. `==` and `!=` work between any two values
(values of unrelated types are unequal); the ordering operators throw on types that have no common order. On
Floats, `==` is **exact IEEE-754 equality** — `0.1 + 0.2 == 0.3` is `False`. Use
`.compare(other, reltol, abstol)` for tolerant comparison; see [Float](types.html#float) for the full contract.

Comparisons **do not chain**: Kirito rejects `1 < 2 < 3` when it parses the file (`chained comparison is not
allowed; connect the conditions with 'and'/'or'`). Write the conjunction, or parenthesize an inner comparison
whose Bool you really mean to compare (`(a == b) == c`):

```kirito
1 < 2 and 2 < 3     # True   (what you meant)
```

## Strings

Unicode strings, indexed and sliced by **code point** (not byte). Concatenate with `+`, repeat with
`*`. f-strings interpolate expressions:

```kirito
var s = "chrząszcz"
len(s)              # 9 code points
s[0]                # "c"
s[::-1]             # reversed
"ab" * 3            # "ababab"
var n = 5
f"n squared is {n * n}"
f"{n:03d} of {7.5:.1f}"     # "005 of 7.5"
```

A field may end in `:` and a [format spec](builtins.html#formatting-with-format), which is taken literally (it
cannot contain fields of its own). `{{` and `}}` stand for single braces.

### String literals

A string can be written with **single or double quotes** — pick whichever lets you embed the other
quote without escaping — and either spelling can be **tripled** (`'''`/`"""`) to make a **multiline**
string that runs across newlines and may contain lone quotes. Two **prefixes** modify how the body is
read: `r` makes a **raw** string (backslashes are literal — `\n` is a backslash then an `n`, not a
newline), and `f` makes an **f-string** (interpolates `{expr}`). They combine as `rf`/`fr`, in either case.
Adjacent literals are not joined: use `+`.

```kirito
'single quotes'                  # same as "double quotes"
"it's got an apostrophe"         # ' is just a character inside "..."
'she said "hi"'                  # and " is just a character inside '...'
"""
a multiline string
spanning several lines
"""
r"C:\Users\name\file"            # raw: no escape processing
var name = "Kirito"
f'hi {name}'                     # f-strings work with any quote style...
f"""report for {name}:
  line 2
"""                              # ...including triple-quoted, multiline
rf"raw\path\{name}"              # raw f-string: backslashes literal, {expr} still interpolated
```

Because `'...'` exists, an f-string can hold a single-quoted string key inside its braces:
`f"{d['key']}"`. Escapes in cooked (non-raw) strings: `\n \t \r \0 \\ \" \'` and `\xHH` (the code
point U+00HH from exactly two hex digits — e.g. `"\xff"` is one code point, U+00FF, not a raw byte; use
[`Bytes`](types.html#bytes) for raw bytes). A single-line string can't span a newline (use a triple-quoted form); an
unterminated string, an unknown escape, or a raw string ending in a lone backslash is an error. An f-string
accepts the same escapes as a plain one.

Strings have [methods](types.html#string-methods) for searching, splitting, trimming, case, padding and
formatting.

## Collections

```kirito
var xs = [3, 1, 2]
xs.append(4)
xs.sort()                  # in-place, stable
xs[0]                      # 1
xs[1:3]                    # [2, 3]  (slicing)
len(xs)

var d = {"a": 1, "b": 2}
d["c"] = 3
d.get("z", 0)              # default if missing
for k, v in d.items():
    io.print(f"{k}={v}")

var s = {1, 2, 3}
s.add(4)
2 in s                     # True
```

Slicing supports negative indices and steps: `xs[3:-1]`, `xs[::-1]`, `xs[::2]`. A List slice can also be
[assigned](types.html#slices-reach-getitem-setitem).

## Control flow

<!--norun (syntax skeleton with ... placeholders)-->
```kirito
if cond:
    ...
elif other:
    ...
else:
    ...

while cond:
    ...
    if done:
        break
    continue

for x in iterable:
    ...
```

A loop has no `else`. `break`/`continue` outside a loop and `return` outside a function are rejected before the
program runs.

**`for` iterates a snapshot of a collection.** A `for` loop captures the elements of a List or Set (or the keys of a
Dict) once, at loop start, then walks that fixed snapshot. So mutating the collection inside the loop is safe and
well-defined: appending never causes an infinite loop (the new items aren't visited this pass), removing
every element still visits all the originals (no skipping), and adding a dict key mid-loop does **not** throw.
In-place mutation of a nested object *is* visible, because it's the same object. A lazy source (`range`,
`map`, a [generator class](types.html#lazy-generators-iter-next)) is pulled one element at a time instead.

The loop variable is an ordinary variable of the enclosing scope and keeps its last value after the loop.

### Conditional expression

`then if cond else orelse` is an expression that yields `then` when `cond` is truthy and `orelse`
otherwise. Like `and`/`or`, it short-circuits — only the selected branch is evaluated:

<!--norun (syntax fragment, placeholder names)-->
```kirito
var label = "even" if n % 2 == 0 else "odd"
var clamped = lo if x < lo else hi if x > hi else x   # right-associative chaining
io.print("big" if x > 100 else "small")
```

It has the lowest precedence of any operator (so `a or b if c else d` parses as `(a or b) if c else
d`), the `else` is required, and it is usable anywhere a value is, including inside lists, call arguments, and
`return`. For multi-line branching use `if`/`elif`/`else`.

### `switch`

`switch` dispatches on a value against constant `case` labels — **no fallthrough**, so exactly one
arm runs:

<!--norun (syntax fragment, placeholder names)-->
```kirito
switch command:
    case "start":
        run()
    case "stop", "halt":     # multiple values per arm
        shutdown()
    case 1, 2, 3:            # cases may mix types
        handle_number()
    default:                 # optional; runs when nothing matched
        unknown()
```

Each case label must be a **constant scalar** (`Integer`/`Float`/`String`/`Bool`/`None`), matched against the
subject **exactly by type and value** — `case 1` and `case 1.0` are distinct. A constant **expression over
literals** works too: `case 3 + 4`, `case -1`, and `case "a" + "b"` mean `7` / `-1` / `"ab"`. A label that reads
runtime state — a variable (`case some_var`), a call, an index/member —, a non-scalar label (`case [1, 2]`) and a
**duplicate** value are **compile errors**: for a top-level `switch` before the program runs, for one inside a
function when that function is first called.

The whole `switch` compiles to one **O(1)** dispatch, independent of the case count. A non-scalar *subject* (e.g.
a List) and a NaN only ever reach `default`, which may stand anywhere among the arms. A second `default` and an
empty arm body are rejected at parse time. `break`/`continue`/`return` inside an arm act on the enclosing
loop/function; a `switch` with no matching case and no `default` does nothing.

### Functions

First-class values created with `Function`. Parameters take **keyword arguments**, **default
values**, and **enforced type annotations**; the return type can be annotated too. A parameter with a default
cannot precede one without. A default is evaluated at each call that needs it, so `xs = []` is a new List every
time, and it may use the parameters before it (`Function(xs, n = len(xs))`). It runs as part of its function:
a method's default may use the instance's private members and `_super_()`, and an error in it is reported from
the function's frame. In a call, keyword arguments follow the positional ones. There are no variadic parameters (`*args`): take a List. At most 1000 calls may be
nested (350 in a sanitizer build); one more throws `maximum recursion depth exceeded`, which a `catch` can handle.
A call the compiler [inlines](#inlinefunction-a-guaranteed-inline) has no frame, so it does not count: a recursion
that passes through one reaches the limit later than under `--no-inline`.

```kirito
var power = Function(base, exp = 2) -> Integer:
    return base ** exp

power(5)               # 25  (default exp)
power(exp = 3, base = 2)   # 8  (keyword args, any order)

var typed = Function(d : Dict) -> Float:
    return Float(len(d))
# typed([1, 2])  -> error: argument 'd' must be Dict, got List
```

A non-`None` return annotation also checks the **implicit** `None` a function returns by falling off
the end (or hitting a `return`-less branch): such a function annotated `-> Integer` throws `function
must return Integer, got None`. (`-> None` accepts an explicit `return`, `return None`, or fall-off.)

Annotations are checked at run time, on every call, without converting anything (`Float` rejects an Integer).
An annotation is one name, or a **union** `[T1, T2]` that accepts any of several (`Function(x: [Integer,
Float]) -> [String, None]`); no annotation accepts anything (there is no `Any` type). The name is a built-in
type — `None`, `Bool`, `Integer`, `Float`, `Number` (Integer or Float), `String`, `Bytes`, `List`, `Set`, `Dict`,
`Slice`, `Ellipsis`, `Function`, `Module`, `Class`, `Super`, the iterators `range`, `map`, `filter`, `zip`,
`enumerate` and `iterator`, `Iterator` (any of those six), or a native type (`Matrix`) — or a class, which its subclasses satisfy too: exactly
the type names [`isinstance`](builtins.html#sym-isinstance) accepts. A class annotation matches **by name**, so to
annotate with a class of another module, first bind it to the name it was declared with (`var deque =
collections.deque`); under any other name (`var Q = collections.deque`, then `x: Q`) it names no type. A
name bound nowhere, or a global that is not a class (`x: len`), is a compile error. The value of a `var` or a
parameter is known only when the program runs, so `var n = 5` then `x: n` throws `unknown type 'n' in
annotation` at the first call it refuses.

A body on the same line as the `:` is a single statement: `return`, `pass`, `todo`, `throw`, `discard`, `assert`,
an expression, or an assignment — `Function(x): return x * x`. Anything else needs an indented block.

> The **inline** body's `return` takes a single expression — an inline function does not comma-pack.
> A trailing comma in a **delimited** position belongs to the enclosing brackets: it's the next call
> argument in `map(Function(x): return x, xs)` or the next element in `[Function(): return 9, 1]`. In a
> bare packing position, though — `var f = Function(): return a, b` — the comma reads ambiguously and
> is **rejected** with a clear error (rather than silently binding `f` to `[<function>, b]`). To return
> several values from an inline function, wrap them: `Function(): return [a, b]`; or use an indented
> block body, where `return a, b` packs into a list as usual. The same holds for an inline `assert`: inside
> brackets, `apply(Function(x): assert x > 0, v)` passes `v` to `apply`; only outside them does the comma
> introduce the assert's message (`var check = Function(x): assert x > 0, "must be positive"`).

#### `InlineFunction` — a guaranteed inline

`Function` *may* be inlined by the compiler when it can (a transparent speed optimization — see
[performance](bonus-07-performance.html)). `InlineFunction` is the same literal but with a
**guarantee**: the call is compiled straight into the caller, or it is a **compile error**. There is no
silent fallback to a normal call. Use it to assert a hot helper really is being inlined.

```kirito
var sq = InlineFunction(x): return x * x     # a guaranteed-inline helper
io.print(sq(9))                              # => 81  (compiled straight in, no call frame)

io.print((InlineFunction(a, b): return a + b)(2, 3))   # => 5  (immediately-applied literal)
for v in map(InlineFunction(x): return x + 1, [10, 20]):   # a map/filter callback in a for-loop
    io.print(v)
```

```kirito
var io = import("io")
var classify = InlineFunction(x):        # a multi-statement body inlines too
    var label = "zero"
    if x > 0:
        label = "pos"
    return label
io.print(classify(7))                    # => pos
```

Parameters work as usual — **defaults, keyword arguments, and enforced type annotations** all apply,
checked identically to `Function` (a default value must be a literal, an earlier parameter, or a
builtin/global — a default that reads a *captured* or module-level name makes the call un-inlinable, a
loud "use `Function`" error):

```kirito
var io = import("io")
var power = InlineFunction(base, exp = 2) -> Integer: return base ** exp
io.print(power(5))                       # => 25  (the default, inlined)
io.print(power(exp = 3, base = 2))       # => 8  (keyword args, any order)
# power("x") -> error: argument 'base' must be Integer, got String   (same message as Function)
```

The body may be a single expression or a block of any statements but a class or a nested function: loops,
`try`/`catch`/`finally`, `with` and `switch` work as in a `Function`, a `return` inside them leaves only the body
(running the `finally` and `_exit_` it crosses), and the body's locals stay isolated from the caller's:

```kirito
var io = import("io")
var find = InlineFunction(rows, wanted):
    for i, row in enumerate(rows):
        if wanted in row:
            return i                     # leaves the loop and the body, not the caller
    return None
io.print(find([[1, 2], [3, 4]], 3))      # => 1
```

The call must be **direct and non-recursive**. Recursion, a class or a nested function in the body, nesting
more than 8 levels deep, and a call whose code grows beyond 20000 bytecode instructions with everything
inlined into it are compile errors telling you to use `Function`; each names the reason, see
[exceptions](exceptions.html#compiler-inlinefunction-the-inline-or-error-guarantee).

An `InlineFunction(...)` **literal** can be called on the spot, be the function of a `map`/`filter` that a `for`
loop iterates directly, or be the `key` of `sorted`/`min`/`max`. Anywhere else — passing, returning, storing it, or
making it a class method — it is not a first-class value, and using it as one is a compile error (use
`Function`). But **binding it to a name** —
`var sq = InlineFunction(x): return x * x` — is fine: `sq` is an ordinary function value (you can pass it,
alias it, call it from a nested function) that *additionally* inlines its **direct, same-scope** calls, and
with a one-expression body also its use as such a callback there.
A same-scope `sq(a)` that cannot be inlined is the compile error above; a call from another function is a
normal call. So that every same-scope call knows its function, the name may have only **one binding** — a
second `var`, a `sq = ...`, or a loop variable of that name is a compile error — and the call must stand
below the declaration, in the **same block** or one nested in it: after an `if` or a loop that declares the
helper, the name may not be set.

`--no-inline` (or `KIRITO_NO_INLINE`) **demotes** every `InlineFunction` to a plain `Function` for the
whole run — the guarantee and all the above restrictions lift, so a program may compile under
`--no-inline` and fail by default (or vice-versa). This is the one intentional asymmetry, provided as a
debugging escape hatch. An inlined call has no stack frame at run time, but an error inside it still shows
the frames a real call would have, in the traceback and in `sys.traceback()`.

## Packing and unpacking

A bare comma sequence packs into a List; the left side of `=`, `var`, and `for` unpacks any iterable,
with one optional starred target absorbing the surplus (a List, possibly empty). The starred target can sit
**anywhere** — at the start, middle, or end of the target list — but it takes what the other targets leave, so it
needs at least one beside it: a lone `var *a = x`, `*a = x` or `for *a in xs:` (with or without a trailing comma) is
rejected before the program runs; copy an iterable with `List(x)`. The targets of `=` may be names, `x[i]` and
`x.attr`; those of `var` and `for` are new names. Targets do not nest, and a star is not allowed in a call or a
literal. Without a starred target, unpacking a lazy iterable pulls at most one value more than there are targets.

<!--norun (syntax skeleton with ... placeholders)-->
```kirito
var t = 1, 2, 3            # t == [1, 2, 3]
var a, b = 1, 2            # a == 1, b == 2
a, b = b, a               # swap
var first, *rest = [1, 2, 3, 4]   # first == 1, rest == [2, 3, 4]
var only, = [7]            # a trailing comma unpacks exactly one value
var *init, last = [1, 2, 3, 4]    # init == [1, 2, 3], last == 4
var head, *mid, tail = [1, 2, 3, 4, 5]   # head == 1, mid == [2, 3, 4], tail == 5
row[0], row[1] = row[1], row[0]
for k, v in d.items():
    ...
```

## Classes

```kirito
class Animal:
    var _init_ = Function(self, name):
        self.name = name
        self._id = 0          # `_id` is private (only methods of this class chain can touch it)
    var speak = Function(self) -> String:
        return "..."

class Dog(Animal):            # inheritance
    var speak = Function(self) -> String:
        return f"{self.name} says woof"
```

`class Name:` or `class Name(Base):` — a class has at most one base. The body runs once, when the class statement
does; every name it binds becomes an attribute shared by the instances: a `Function` is a method, whose first
parameter receives the instance, and any other value a default that `self.x = …` overrides for one instance. A
class without an `_init_` (its own or inherited) is called without arguments. `_init_` returns nothing: a value
it returns throws `_init_() should return None, got '<T>'`, as the call returns the instance. Instances accept new attributes
at any time; a class itself cannot be read or changed through `Name.member` (assigning one throws `cannot assign
to 'x' of class 'Name' from outside it: …`). The class's variables are read when they are used, so a method that
rebinds one (`count = count + 1`) is seen through every instance and every subclass instance, unless an instance
has an attribute of that name of its own.

**Privacy.** A name with one leading underscore and no trailing one (`_id`) can only be used inside the methods of
the instance's class, its bases and its subclasses; anything else throws `cannot access private member '_id' of
'Animal' outside its class`.

Special methods use names wrapped in a **single** leading and trailing underscore: `_init_`, `_str_`,
`_add_`, `_eq_`, `_getitem_`, `_iter_`, `_call_`, … They let instances take part in operators, indexing, iteration,
calls, truth tests, `with` and hashing; [Types](types.html#special-methods-operator-overloading) lists them all.

**No finalizers.** Kirito has no `del` statement and no finalizer method: memory is reclaimed by a tracing garbage
collector, at a time nobody can predict and possibly not before the program ends, so code that must run at a known
moment cannot hang on it. A method named `_del_` is an ordinary method that the runtime never calls (and `del` is an
ordinary name). Release a resource where it stops being used: with [`with`](#context-managers) and a class's
`_enter_`/`_exit_`, or with `try`/`finally`. A file or socket that is collected unclosed does close its
operating-system handle then (a file writes what it buffered, and a write error at that point is only a warning on
stderr), but that may happen late or never, so close it yourself.

### `_super_()` — the parent view

`self._super_()` returns a **parent view of `self`** (its type is `Super`): the same instance, but lookup of
class members (methods and class variables, not the instance's own attributes) begins at the *base of the class
whose method is currently running*. Use it to extend (rather than replace) an inherited method, including the
constructor:

<!--norun (continues the Animal class above)-->
```kirito
class Dog(Animal):
    var _init_ = Function(self, name, breed):
        self._super_()._init_(name)        # run Animal's constructor
        self.breed = breed
    var describe = Function(self) -> String:
        return self._super_().describe() + " (" + self.breed + ")"
```

Because resolution starts at the *current method's* class base, each `_super_()` climbs exactly one
level, so multi-level chains (`Puppy → Dog → Animal`) compose correctly.

**Reach an inherited special method by its name, not by its operator.** The parent view resolves
*named* lookups, so operator syntax on it does not work — `self._super_()(x)` and `self._super_()[i]`
throw (`type 'Super' is not callable` / `is not indexable`), and so on for every operator. Extend the
base's version by spelling the dunder out:

<!--norun (illustrative class fragment)-->
```kirito
class Doubler(Base):
    var _call_ = Function(self, x): return self._super_()._call_(x) * 2      # not _super_()(x)
    var _getitem_ = Function(self, i): return self._super_()._getitem_(i)    # not _super_()[i]
```

This holds uniformly for every operator dunder, so there is one rule to remember rather than a list of
exceptions. Ordinary methods and attributes are unaffected — `self._super_().describe()` is a named
lookup and works normally.

`_super_()` is only meaningful when the class inherits — calling it from a class with no base throws
`_super_() called in 'X', which does not inherit from any class`.

It is technically a special method, so a class *can* define its own `_super_` and override the
default behaviour — **don't.** Overriding it discards the parent view and breaks every `_super_()`
call in that class's methods; there is no good reason to do it.

## Exceptions

`throw VALUE` throws any value; `try`/`catch`/`finally` handles it.

```kirito
class ValueError:
    var _init_ = Function(self, msg):
        self.msg = msg

try:
    throw ValueError("bad")
catch ValueError as e:
    io.print(e.msg)
finally:
    io.print("always runs")
```

`catch Type as name:` (`as name` is optional) handles a value of that type: a class matches its instances and those of
its subclasses, a built-in type or a type-name String matches as in
[`isinstance`](builtins.html#sym-isinstance). The errors of the interpreter itself arrive as their message
String, so `catch String as e` handles them too. A bare `catch:` or `catch as e:` handles everything. The first
handler that matches runs; if none does, the value travels on. `finally` always runs, also when the block is left
by `return`, `break` or `continue`.

`throw` needs a value: there is no bare `throw` — to pass an exception on, throw it again (`throw e`). See the
[exceptions reference](exceptions.html) for every message.

### `assert`

`assert CONDITION[, value]` throws when `CONDITION` is falsy, and does nothing
when it is truthy — a compact way to state an invariant at the point it must hold. The optional
`value` (any expression, usually a message) is what gets thrown; without one it is the String `"assertion
failed"`. A surrounding `try`/`catch` can intercept it.

```kirito
var withdraw = Function(balance, amount):
    assert amount > 0, "amount must be positive"
    assert amount <= balance, "insufficient funds"
    return balance - amount
```

## Context managers

`with EXPR as name:` (`as name` is optional) calls `_enter_()` on the value, binds what it returns, and calls
`_exit_()` when the block is left, normally or not. Files, sockets and locks support it; so does any class
[that defines the two methods](types.html#callable-and-context-manager-protocol).
<!--norun (reads a file that need not exist)-->
```kirito
with io.open("file.txt", "r") as f:
    for line in f:
        io.print(line)
# f is closed automatically (enter/exit protocol)
```

## Modules

`import("name")` returns a module value; access members with `.`. It is an ordinary function: bind its result, usually
at the top of the file. Modules are resolved from the bundled stdlib first — a local `json.ki` never replaces `json` —
then from `.ki` files on the import path, in this order: the directory of the program, the current directory, the
`--lib` directories, `KIRITO_PATH`, and the installed packages. Each module loads once
per VM. Every top-level name of a file is a member of its module, except the private ones (`_name`).

The name is looked up as written, then as a file. Only a bare name can be a standard module; otherwise
`import(NAME)` loads `NAME.ki` from the first directory of the import path that has it, and the name may be:

- a path below a directory of the import path, with `/`: `import("extra/util")` loads `extra/util.ki`;
- a relative path that leaves it, with `..` or `.`: `import("../shared/util")`;
- an absolute path: `import("/opt/lib/util")` loads `/opt/lib/util.ki` whatever the import path is;
- any of these with the `.ki` extension written out: `import("util.ki")` is `import("util")`. A name with `.ki` is
  never a standard module, so `import("json.ki")` loads a `json.ki` of the import path, which `import("json")`
  never does (and fails if there is none).

One file is one module, however it is named: `import("util")` and `import("./util.ki")` give the same module.
A class of a file module is named after the name the file was first imported by (`extra/util:Shape`).

A module's members are its variables, read when they are used: a function of the module that rebinds one
(`count = count + 1`) is seen through `m.count` too. They are changed only by the module's own code: assigning a
member from outside (`m.count = 0`) throws `cannot assign to 'count' of module 'm' from outside it: …`. The same
holds for the native modules of the standard library: what may change has a function for it, as `io.setstdout`.

```kirito
var math = import("math")
math.sqrt(2)

var path = import("path")             # os.path + filesystem ops: join/dirname, exists/listdir, mkdir/remove
path.join("dir", "file.ki")
```

The bundled stdlib is broad — `io`/`path` (I/O and filesystem), `math`/`random`/`statistics`,
`json`/`serialize`/`dump` (data), `net`/`gzip`/`hash`/`regex`, `time`, `parallel`, and Python-flavored
`itertools`/`functools`/`collections`/`tabular`, among others. The [stdlib reference](stdlib.html)
documents every module; the [course](course-14-stdlib-tour.html) tours the highlights.

A `class` defined in an imported module is identified by a **qualified name** `module:Class` (e.g. a
`Shape` in `shapes.ki` is `shapes:Shape`), so two same-named classes in different modules are distinct
to `isinstance`, a typed `catch`, and serialization — see
[Qualified class names](types.html#qualified-class-names-module-class). Classes in the main script and
the stdlib keep bare names.

A module's members only become visible once its body has finished running, so a **circular import**
— a module that imports itself, directly or through a chain (`a` imports `b` imports `a`) — cannot
be satisfied. Kirito detects the loop and throws a clear `circular import detected: a -> b -> a`
error naming the chain, instead of looping until the stack is exhausted. Re-importing a module that
has already finished loading is fine (a diamond `a` → {`b`, `c`} → `d` loads `d` once and shares it).
A module whose body throws is not kept: the error reaches the importer, and the next `import` of that name
runs the body again.

### `arglist` and `argmain`

Every file runs with two names already bound in its scope:

- **`arglist`** — a List of the command-line arguments the program was launched with (`arglist[0]`
  is the first; the program name is not included). Only the file **run directly** receives the
  arguments; a file loaded via `import` gets a fresh **empty** `arglist`. The arguments are Strings, so each
  must be UTF-8: one that is not stops `ki` before the program runs, with exit code 2 and `ki: 'utf-8' codec
  can't decode command-line argument <n> at byte <b>: invalid UTF-8 byte sequence` (`<n>` counts from 1).
- **`argmain`** — a Bool that is `True` when this file is the one being **run directly**, and `False`
  when it was loaded by another file via `import`. Guard a file's "run me" code with `if argmain:`
  so it stays dormant when
  the file is imported as a library.

```kirito
var io = import("io")
var greet = Function(name): return f"Hello, {name}!"
if argmain:
    io.print(greet(arglist[0] if len(arglist) > 0 else "world"))
```

For parsing flags/options rather than positional `arglist`, use the `arg` module (see the standard
library reference).

## The `discard` statement and warnings

A bare expression whose non-`None` value is dropped triggers a warning (it's probably a mistake).
Use `discard EXPR` to say "I'm intentionally ignoring this result". Calls to functions the analyzer cannot see
through (methods, module functions) are not reported.

<!--norun (syntax fragment, placeholder names)-->
```kirito
discard validate(x)    # called for its side effect / exception; result ignored on purpose
```

A non-fatal analysis pass flags several more likely mistakes: a **local variable assigned but never
used** (a name starting with `_` is exempt); a **`var` re-declared** in the same block, or **shadowing** one of an
enclosing block; **unreachable code** after a `return`/`throw`/`break`/`continue`; **self-assignment** (`x = x`); a
**duplicate keyword argument** in a call; a **self-referential initializer** (`var x = x` that reads the
unassigned new binding); **duplicate constant keys** in a dict literal; a variable **read before its
declaration** in the same scope; a **call to a builtin that cannot bind** its arguments (`len(1, 2)`); a function
**annotated to return a value that can end without returning one**; and a number literal **divided by a
literal zero**. The pass stays silent when it cannot be sure, so a missing warning proves nothing.

Warnings carry `file:line:col`, go to stderr, and never stop execution; `-w` / `--no-warn` disables them. Only
the file you run is analyzed, not the modules it imports.
[Static analysis warnings](exceptions.html#static-analysis-warnings-not-exceptions) lists every text.

## `pass` and `todo`

`pass` is the do-nothing statement — use it where the grammar needs a body but you have nothing to do:

<!--norun (syntax fragment, placeholder name)-->
```kirito
if condition:
    pass        # intentionally empty
```

`todo` is also a no-op at runtime, but it *deliberately* emits a warning at its own location to
remind you to come back and implement something. An optional trailing string is the reminder:

```kirito
var parse = Function(src):
    todo "handle escape sequences"
    return src
```

Running this prints `file.ki:2:5: warning: todo: handle escape sequences` to stderr (a bare `todo`
warns `todo: not yet implemented`), while the program keeps running. Like all warnings, `todo`
reminders are silenced with `-w`.
