# Built-in Functions

These names are available everywhere without an `import`. Each entry lists a signature
(`name(args) → ReturnType`), what it takes, and what it does.

**Keyword arguments everywhere.** Every fixed-arity builtin declares a **signature**, so it accepts
its parameters by name and in any order, with defaults — e.g. `Integer(x = "42")`,
`round(3.14159, ndigits = 2)`, `sorted(xs, reverse = True)`, `pow(2, 10, mod = 1000)`. `inspect(fn)`
prints those parameter names, types, and return type. The **variadic** builtins (`min`, `max`, `zip`,
`range`) show as `name(...)` under `inspect`; `zip` takes no keywords, the others those listed below.
The names are ordinary bindings of the global scope: a `var` of the same name hides one in its own scope.

A leading `*args` below denotes a variadic positional list; `[arg]` denotes an optional argument.

## Types and conversion

The type constructors double as converters and are keyword-callable by their
parameter name.

- `type(x) → String` — the type name of `x` (e.g. `"Integer"`, `"List"`, a user class's name, which is
  `"module:Class"` for a class of an imported file). Note a
  **class value and its instances share one name** — `type(Foo)` and `type(Foo())` are both `"Foo"` — so
  `type()` alone can't tell a class from its instance, and `isinstance(v, type(v))`, which holds for
  instances and for every type with a constructor, is `False` when `v` is itself a class value.
- `Integer(x) → Integer` — convert to a 64-bit integer. Accepts `Bool` (`True`→`1`), `Float`
  (truncates toward zero; rejects NaN/∞/out-of-range), or a `String` in decimal or `0x`/`0o`/`0b`
  form (the base prefix is case-insensitive — `0X`/`0O`/`0B` also work; surrounding whitespace and a
  single leading sign allowed). A string outside the signed 64-bit range throws in every base
  (`Integer("0xFFFFFFFFFFFFFFFF")` throws; that bit pattern is `bits.u64.fromhex("ffffffffffffffff")`). Throws on
  anything else or an unparseable String — including a
  doubled sign or a space after the sign/prefix (`"--5"`, `"+ 5"`, `"0x-5"`).
- `Float(x) → Float` — convert to a double. Accepts `Integer`, `Bool`, or a numeric `String`
  (decimal/scientific notation, plus the special values `"inf"`/`"infinity"`/`"nan"`, case-insensitive
  and sign-prefixable). A String beyond the largest Float gives `inf` (as the literal `1e400` does).
  Throws if a String doesn't parse; a C99 hex-float literal (`"0x1p4"`) and `"nan(...)"` are rejected too.
- `String(x) → String` — the string form of any value (the same text `io.print` would emit).
- `Bool(x) → Bool` — the truthiness of `x` (empty collections/`0`/`""`/`None` are `False`).
- `List([iterable]) → List` — an empty list, or a new list built from any iterable. `List(iterable = xs)`.
- `Set([iterable]) → Set` — an empty set, or a set of the distinct elements of an iterable.
- `Dict([iterable]) → Dict` — an empty dict, a copy of a Dict, or a dict from an iterable of `[key, value]`
  pairs.
- `Bytes([x][, encoding]) → Bytes` — build a [`Bytes`](types.html#bytes) from an iterable of Integers
  (0–255), an Integer `n` (`n` zero bytes), a `String` (encoded; default `utf-8`, also `latin-1`/`ascii`),
  or another `Bytes`. An encoding name ignores case, `-` and `_` (`"UTF8"`, `"latin_1"`), and `iso-8859-1` is
  `latin-1`. No argument (or `None`) gives empty `Bytes`. An `encoding` with anything but a String
  throws.
- `fromhex(s) → Bytes` — parse a hex `String` (spaces allowed) into `Bytes` (the inverse of the
  `b.hex()` method). E.g. `fromhex("48 69").decode() == "Hi"`.
- `isinstance(value, type) → Bool` — whether `value` is an instance of `type`. `type` may be a
  **built-in type constructor** (`isinstance(1, Integer)`, `isinstance("x", String)`), a user class
  value, or the equivalent type-name `String` (`isinstance(x, "Integer")`) — all three forms work.
  Inheritance-aware: a subclass instance satisfies a base type. (A typed `catch` accepts the same
  forms: `catch String as e`, `catch SomeClass as e`.) Note `Bool` is its **own** type, not a subtype
  of `Integer`: `isinstance(True, Integer)` is `False` (and `isinstance(1, Bool)` is `False`).
  The type-name `String` form also accepts the **pseudo-types** `"Number"` (Integer or Float), `"Iterator"` (any
  lazy iterator a builtin returns: a `range`, `map`, `filter`, `zip` or `enumerate`, or what `iter` returns — not a
  List, a String or a class with `_iter_`/`_next_`, which are iterable but no Iterator),
  `"Function"`, `"Module"`, `"Class"` (a class value), `"None"`, and the type name of a native object
  (e.g. `isinstance(m, "Matrix")`), and the names `type(x)` gives the other built-in values: `"range"`, `"map"`,
  `"filter"`, `"zip"`, `"enumerate"`, `"iterator"` (what `iter` returns), `"Slice"`, `"Ellipsis"` and `"Super"`.
  A type name that names no built-in or native type and no class defined so far throws `unknown type '<name>' in
  isinstance`, as a typo would otherwise never match; a qualified `"module:Class"` must name a class that module
  defined (a module not imported, or a class it lacks, throws too).

  > **A class value matches by identity, a String by name.** `isinstance(x, Foo)` walks the class chain of
  > `x` and looks for that very class: a same-named class of another module does not match, and neither does
  > a class redefined after `x` was made. `isinstance(x, "Foo")` matches any class with that name, in any
  > module; `isinstance(x, "shapes:Foo")` names one module's class. A typed `catch` follows the same rules; a
  > [type annotation](language-guide.html#functions) matches by name.
- `hasattr(obj, name: String) → Bool` — whether `obj.name` resolves to an attribute or method. It is
  **existence**, not value: an attribute set to `None` still exists, so `hasattr` returns `True` for it
  (this is the whole point — it tells a present-but-`None` attribute apart from a missing one). Works
  uniformly on every value: instances (own + inherited attributes and methods, including private
  `_members` and shared class attributes), the built-in types and their methods (`hasattr("x", "upper")`,
  `hasattr([1], "append")`, `hasattr(5, "compare")`), native and `.ki` **modules** (`hasattr(math,
  "sqrt")`), and native objects. Apart from privacy, `hasattr(obj, name)` is exactly `True` iff `obj.name`
  would evaluate without throwing — so on a **class value** (which exposes no member access) it is always
  `False`, and on a plain function it is `False`. Privacy is not checked: outside its class, `hasattr(p, "_x")`
  is `True` for a private member `_x` that `p._x` refuses to read. A non-String `name` throws.
- `id(x) → Integer` — a stable identity number for `x`, unique among live objects and equal for two
  references to the same object (`id(a) == id(b)` iff `a` and `b` are the same object). Used to tell
  shared references apart from equal-but-distinct values.

## Sequences and iteration

- `len(x) → Integer` — number of elements of a collection, or code points of a String.
- `range(stop) → range` / `range(start, stop[, step]) → range` — integers from `start` (default `0`)
  up to but excluding `stop`, stepping by `step` (default `1`, may be negative). A **lazy** sequence:
  iterating it is O(1) memory (it never builds the list), yet it stays backward-compatible — it prints
  list-style (`range(3)` → `[0, 1, 2]`), equals a List of equal numbers (`range(3) == [0, 1, 2]`), and supports O(1) `len(r)`, `r[i]`, and
  `x in r` (for a number `x`). A step of `0` throws, and a length past the 32M-element cap (2^25) throws `range too large`
  **at construction** — so both materializing uses and plain iteration are bounded by the cap. (The
  arguments may also be given by the keywords `start`, `stop` (or `end`) and `step`: `range(start = 2, end = 4)`.)
- `slice(start, stop[, step]) → Slice` — build a first-class **`Slice`** value, the same object the
  `a:b:c` subscript syntax produces. Has `.start`/`.stop`/`.step` (any may be `None`) and
  `.indices(length) → [start, stop, step]`, which resolves the bounds against a concrete length
  (Python clamping rules; a `step` of `0` throws). See
  [Basic indexing and slicing](types.html#basic-indexing-and-slicing).
- `enumerate(iterable[, start]) → Iterator` — a **lazy** iterator of `[index, value]` pairs, indices
  starting at `0` (or at `start`, e.g. `enumerate(xs, start = 1)`). Wrap in `List(...)` to materialize.
- `zip(*iterables) → Iterator` — a **lazy** iterator of `[a, b, …]` tuples drawn position-wise from the
  inputs, ending at the shortest. Variadic.
- `map(function, iterable) → Iterator` — a **lazy** iterator applying `function` to every element.
- `filter(function, iterable) → Iterator` — a **lazy** iterator of the elements for which `function(x)`
  is truthy.
- `iter(iterable) → Iterator` — the explicit iterator over any iterable. Its main use is the iteration
  protocol: a class becomes iterable by returning `iter(<its backing collection>)` from
  [`_iter_`](types.html#lazy-generators-iter-next) — a bare List from `_iter_` is **not** accepted. Like
  `map`/`filter`, the view is **lazy** (streams a lazy source instead of materializing it) and
  re-iterable. `iter` of a non-iterable throws when it is consumed. A user `_next_` signals exhaustion by
  raising `StopIteration`.
- `StopIteration` — the built-in exception class that ends a user-defined iterator: `throw
  StopIteration()` from [`_next_`](types.html#lazy-generators-iter-next). It can be subclassed and caught like
  any class.

  > **Lazy note.** `map`/`filter`/`zip`/`enumerate`/`iter` return an **iterator**, not a List:
  > `type(map(f, xs))` is `"map"`, the result has no length, cannot be indexed or tested with `in`, and is not
  > equal to a List. The function runs, and a non-iterable/non-callable argument throws, when the result is
  > *iterated*, not when it is created. Each iteration starts over from the source (and calls the function
  > again), so the same `map` can be walked twice. Feed it to a `for` loop or an eager consumer (`List(...)`,
  > `sorted`, unpacking) to use it. `sum`/`min`/`max`/`all`/`any` and `String.join`/`List.extend` **stream** it
  > without a temporary List, so `any(...)`/`all(...)` stop early even over an infinite generator.
- `reversed(iterable) → List` — the elements in reverse order.
- `sorted(iterable[, key][, reverse]) → List` — a new **stable**-sorted list. `key` is an optional
  function mapping each element to its comparison key (computed once per element; `None` for no key); `reverse = True`
  sorts descending; `reverse` must be a Bool. `sorted(xs, key = len, reverse = True)`. A Float NaN, which no `<`
  orders, sorts after every other number here (and in `List.sort`, `min`, `max` and the ordering of Lists), so
  `sorted([2.0, nan, 1.0])` is `[1.0, 2.0, nan]`, `max([1.0, nan])` is `nan` and `[1.0] < [nan]` is `True`.
- `sum(iterable[, start]) → Number` — the sum of a sequence of numbers, added onto `start` (default `0`). Pure
  `Integer`/`Float` scalars use a fast accumulator (an `Integer` if every element and `start` are
  Integers, else a `Float`); instances (`BigInt`, `Complex`, a class with `_add_`) fold via their own `+`, giving a
  value of that type. Any other element or `start` (a Bool too) throws — `sum` does **not** concatenate Strings
  or Lists. `sum([])` is `start` (`0` by default). Only the final Integer total must fit the Integer range, not each
  partial sum: `sum([9223372036854775807, 1, -1])` is `9223372036854775807`. With a Float among the elements the
  result is that of `start + x1 + x2 + …`: the Integers before the first Float add up exactly, and their total joins
  that Float rounded once (`sum([10**18, 1, -10**18, 0.5])` is `1.5`).
- `min(*args[, key][, default]) → value` / `max(*args[, key][, default]) → value` — the smallest /
  largest of a single iterable (`min(xs)`) or of several positional values (`min(a, b, c)`). `key` is
  an optional function producing the comparison key (`None` for no key); `default` is returned when the (single) iterable
  is empty — without it, an empty sequence throws. `default` with several positional values throws, and so
  does a call without any. Of equal candidates the first wins.
  `max(words, key = len)`.
- `all(iterable) → Bool` — `True` if every element is truthy (vacuously `True` when empty).
- `any(iterable) → Bool` — `True` if at least one element is truthy.

## Numbers

These functions take the built-in numbers; `abs` and `round` do not accept a `BigInt`, a `Complex` or a user
class — use the module's own functions for those. `divmod(a, b)` and the two-argument `pow(base, exp)` are the
operators `//`, `%` and `**`, so they take whatever those take: `pow(int.BigInt(2), 100)`, `divmod(int.BigInt(7),
2)` and a class with `_pow_` work. The three-argument `pow` takes Integers only.

- `abs(x) → Number` — absolute value of an Integer or Float; `abs(-9223372036854775808)` throws, its result
  does not fit an Integer.
- `round(x[, ndigits]) → Number` — with `ndigits` omitted (or `None`), round to the nearest
  `Integer`; with `ndigits` given, round to that many decimal places, yielding a `Float`.
  `round(pi, ndigits = 2)`. Ties round **half away from zero** (`round(0.5) == 1`, `round(-1.5) == -2`),
  not round-half-to-even. The tie is judged on the exact binary value of `x`: `2.675` is stored as
  `2.67499999999999982236431605997495353221893310546875`, so `round(2.675, 2)` is `2.67`. With `ndigits` the result is
  the Float nearest to that exact rounding, the same on every platform; one beyond the largest Float is `inf`
  (`round(1.7976931348623157e308, -308)`). A `NaN`/infinite `x` throws in the `→ Integer` form (no `ndigits`)
  but passes through unchanged when `ndigits` is given (`round(nan, 2)` is `nan`).
- `divmod(a, b) → List` — `[a // b, a % b]` in one step. Both round toward negative infinity, so the
  remainder takes the sign of the divisor: `divmod(-7, 3) == [-3, 2]`.
- `pow(base, exp[, mod]) → Number` — exponentiation; the 3-argument form is modular,
  `(base ** exp) % mod`, computed without overflow for Integers (`mod` must be positive and
  `exp` non-negative; both throw otherwise). `pow(2, 10, mod = 1000)`.
- `bin(n) → String` — the base-2 text of an Integer with a `0b` prefix (sign-aware).
- `oct(n) → String` — the base-8 text of an Integer with a `0o` prefix (sign-aware).
- `hex(n) → String` — the base-16 text of an Integer with a `0x` prefix (sign-aware).
- The bitwise functions `bitand`, `bitor`, `bitxor`, `bitnot`, `shl` and `shr` are not builtins: they live in
  the [`bits`](stdlib.html#bits) module (`bits.bitand(6, 3) == 2`), beside the fixed-width types that wrap.
- `ord(char) → Integer` — the Unicode code point of a single-character String.
- `chr(codepoint) → String` — the single-character String for a code point (0–0x10FFFF, no surrogates).
- `format(value[, spec]) → String` — format a value with a mini-format-spec (see below).

> Float `==` is exact IEEE-754 equality (`0.0 == -0.0`, NaN equals nothing); use `.compare` for tolerance —
> see [Float](types.html#float).

## Formatting with `format`

`format(value, spec)` applies a spec of the form `[[fill]align][sign][#][0][width][,][.precision][type]`; an
f-string takes the same spec after a colon (`f"{x:.2f}"`). Without a spec, `format(value)` is `String(value)`.

| Part | Meaning |
|------|---------|
| fill | any one ASCII character, a space too; needs an `align` after it. It takes the place of the zeros of `0` (`format(7, " <05")` is `"7    "`) |
| align | `<` left, `>` right, `^` center, `=` pad between the sign and the digits. Default: left for text, right for numbers |
| sign | `+` always, a space for a blank before non-negative numbers, `-` (default) only negatives |
| alternate form `#` | put `0b`/`0o`/`0x` before a `b`/`o`/`x` number (other types throw) |
| zero padding `0` | pad with zeros after the sign; with `,` the zeros are grouped too (`format(1234, "08,d")` is `"0,001,234"`). An explicit `0` fill with `=` alignment is the same padding: `format(1234, "0=8,d")` is `"0,001,234"` as well; a `0` fill with another alignment pads plainly (`format(1234, "0>8,d")` is `"0001,234"`) |
| width | minimum width in characters |
| grouping `,` | group thousands (decimal types only) |
| precision | digits after the point (`f`, `e`, `%`), significant digits (`g`), or the maximum length (text) |
| type | Integer: `d` (default) `b` `o` `x` `X`. Any number: `f` `e` `g` (the default of a Float) `%` (times 100). Any value: `s` (the default of everything else) |

```kirito
format(42, "05d")        # "00042"
format(255, "x")         # "ff"        (also X, b, o, d)
format(255, "#x")        # "0xff"      (# adds the base prefix)
format(3.14159, ".2f")   # "3.14"      (also e, g, %)
format(1234567, ",")     # "1,234,567" (thousands separator)
format(0.25, ".1%")      # "25.0%"
format("hi", "^6")       # "  hi  "    (< left, > right, ^ center)
format("x", "*^7")       # "***x***"   (custom fill)
format(-42, "+06d")      # "-00042"    (sign + zero-pad)
```

Combinations that make no sense throw instead of being ignored: a sign, `#`, `=`, `,` or the `0` flag without an
alignment on text (any value that is not a number, or a number with type `s`; `"<05"` and `"0<5"` pad with zeros),
`#` with any type but `b`/`o`/`x`/`X`, a precision on an Integer type, `,` with `b`/`o`/`x`, an Integer type for
a Float, and any number type for a Bool (a Bool is not a number; it formats as text). A Float without a type and
precision shows six significant digits (`format(3.14159265, "10")`), unlike `String(x)`.

## Introspection and modules

- `import(name) → Module` — load and return the named module (cached per VM). `import(name = "io")`.
  A circular import (a module that imports itself directly or through a chain `a → b → a`) throws
  `circular import detected: ...` naming the cycle. See [Modules](language-guide.html#modules).
- `inspect(x) → String` — a human-readable description of the public methods/attributes (with
  signatures, type annotations, and defaults) of a class, instance, module, function, built-in value or
  native object (a `Random`, `Matrix`, `Socket`, …). Defaults of Kirito functions show as `...`.

> `print` and `input` are **not** builtins — they live in the `io` module:
> `import("io").print(...)`. See the [standard library](stdlib.html#io) reference.
