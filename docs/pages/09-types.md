# Built-in Types

Kirito is **dynamically typed** (a name can refer to a value of any type) but **strongly typed**
(values are never silently coerced — `1 + "x"` is an error, not `"1x"`). `type(x)` returns a value's
type name as a String; [`isinstance(x, T)`](builtins.html#sym-isinstance) tests membership
(inheritance-aware), for a built-in type, a class, or a type-name String. A class from an imported module has
a [qualified name `module:Class`](#qualified-class-names-module-class).

These are the built-in types. Collections (`List`, `Set`, `Dict`) hold values by reference, so two
names can share one collection and see each other's mutations.

| Type | Literal | Mutable | Hashable | Notes |
|------|---------|---------|----------|-------|
| `None` | `None` | — | yes | the absence of a value; falsy |
| `Bool` | `True` / `False` | — | yes | a subtype of nothing; falsy when `False` |
| `Integer` | `42`, `-7`, `0xFF`, `0b101` | — | yes | 64-bit; overflow throws |
| `Float` | `3.14`, `1e10`, `2e-3` | — | yes | IEEE-754 double |
| `String` | `"hi"`, `f"{x}"` | no | yes | Unicode, indexed by code point |
| `Bytes` | `Bytes([72, 105])` | no | yes | immutable raw bytes (0–255), the binary counterpart to `String` |
| `List` | `[1, 2, 3]` | yes | no | ordered sequence |
| `Set` | `{1, 2, 3}` | yes | no | insertion-ordered unique elements |
| `Dict` | `{"a": 1}` | yes | no | insertion-ordered key→value map (hashable keys) |

The other values have a `type()` too: `Function` (a `Function(...)` literal, a built-in or a bound method),
`Module`, a class and its instances (the class name), `Super` (what `self._super_()` returns), `Slice` and
`Ellipsis` (see
[indexing](#basic-indexing-and-slicing)), and the iterators `range`, `map`, `filter`, `zip`, `enumerate` and
`iterator` (from [`iter`](builtins.html#sym-iter)), which the pseudo-type `Iterator` names together (the return type
`inspect` shows for them; `isinstance(x, "Iterator")`, an annotation `x: Iterator` and `catch "Iterator"` accept any
of the six). A function, module or class is equal only to itself, and
of all these only Ellipsis (and an [instance that opts in](#hashability-set-dict-keys)) is hashable.

Each type's constructor (e.g. `Integer(x)`, `List(iter)`) is a built-in function — see
[Built-in Functions](builtins.html#types-and-conversion).

> The examples below use `io.print`; assume `var io = import("io")` at the top of each snippet.
> When a collection is **printed or nested inside another container**, its String elements show in
> quoted *repr* form — `io.print(["a", "b"])` prints `['a', 'b']` and `io.print({"k": "v"})` prints
> `{'k': 'v'}` (so an empty String element `['']` is visibly distinct from `[]`). A *bare* String
> printed on its own is unquoted: `io.print("hi")` prints `hi`.

## None

The single value `None`, returned by functions that don't `return` anything. It is falsy, equal only
to itself, and stringifies as `"None"`.

## Bool

`True` and `False`. Produced by comparisons and the logical operators, and accepted anywhere a truth
value is needed. `Bool(x)` gives the truthiness of any value: `None`, `0`, `0.0`, `""`, and empty
collections are falsy; everything else is truthy. `Bool` is a **distinct type, not an Integer**: it
is not numeric (`True + 1` is a type error) and `True != 1`, in keeping with Kirito's strong typing.
Convert explicitly with `Integer(flag)` when you need to count or sum truth values.

## Integer

Signed 64-bit integers, −9223372036854775808 to 9223372036854775807. Arithmetic is exact or it throws: every
operation whose result lies outside that range — `+`, `-`, `*`, `//`, `**`, unary `-`, `abs`, `sum`, `divmod`,
the index of `enumerate` — throws `integer overflow: <operation> is out of the Integer range`, never wraps
silently. Literals may be decimal (`42`, `-7`), hexadecimal (`0xFF`), octal (`0o17`), or binary (`0b1010`); the
base prefix is case-insensitive. A literal outside the range is a compile error; the smallest Integer is written
`-9223372036854775808` (the minus and the literal are read as one constant), not `-2**63`, which computes
`2**63` first. For arbitrary precision use the [`int`](stdlib.html#int) module; for fixed-width arithmetic that
wraps on purpose, the [`bits`](stdlib.html#bits) module.

The arithmetic operators are `+`, `-`, `*`, the three division forms below, and `**`
(exponentiation, right-associative: `2 ** 3 ** 2 == 512`).

- `/` always produces a `Float` — even when the operands divide evenly (`7 / 2 == 3.5`,
  `4 / 2 == 2.0`); use `//` when you want an Integer result.
- `//` (floor division), `%` (modulo), and `divmod(a, b)` floor toward negative infinity, so the
  remainder takes the sign of the divisor: `divmod(-7, 3) == [-3, 2]`. A zero Float remainder does too:
  `6.0 % -3` is `-0.0`.
- `**` raises to a power (`2 ** 10 == 1024`), right-associative. A finite negative base with a
  *fractional* exponent (`(-2) ** 0.5`) has no real result and **throws** a domain error — as does zero
  to a finite negative power — rather than returning a silent `NaN`. With an infinite operand the result
  is the IEEE one: `(-math.inf) ** 0.5` and `0.0 ** -math.inf` are `inf`, `math.inf ** -1` is `0.0`, and a
  NaN passes through. `math.pow` and a tensor `**` follow the same rule.
- `bin(n)` / `oct(n)` / `hex(n)` render an Integer in base 2 / 8 / 16 as a `String`
  (`hex(255) == "0xff"`).
- Kirito has no bitwise *operators*; the functions `bitand` / `bitor` / `bitxor` / `bitnot` and
  `shl` / `shr` of the [`bits`](stdlib.html#bits) module provide bitwise and/or/xor/not and left/right
  shifts on Integers (`bits.bitand(0xFF, 0x0F) == 15`, `bits.shl(1, 8) == 256`) and on its fixed-width
  types, which wrap.
- `n.compare(other, reltol = 1e-9, abstol = 0.0) → Bool` — an approximate-equality test (the
  same relative/absolute tolerance shared with [Float](#float)); handy when comparing against a Float result.
  A negative (or NaN) tolerance throws.

```kirito
var n = 255
io.print(hex(n), bin(5))      # => 0xff 0b101
io.print(n // 10, n % 10)     # => 25 5
io.print(2 ** 10, 7 / 2)      # => 1024 3.5
```

## Float

IEEE-754 doubles ([literal forms](language-guide.html#numbers-and-arithmetic)). Mixing an Integer and a Float
promotes to Float. `round(x[, ndigits])`, `abs(x)`, and the `math` module operate on Floats. `inf` and `nan` come
from `math.inf`/`math.nan`, from `Float("inf")`/`Float("nan")`, and from a result or literal too large for a
double (`1e400`); division by zero throws instead.

### Float equality is exact — `.compare` for tolerance

`==` / `!=` on Floats (and on an Integer compared with a Float, without rounding either) are **exact IEEE-754
equality**, consistent with the ordering operators. Values that merely *round* to the same decimal can
still differ:

```kirito
io.print(0.1 + 0.2 == 0.3)        # => False     (the stored doubles differ)
io.print(0.3 == 0.3)              # => True       (the same double)
```

`NaN` is never equal to anything, including itself (`nan == nan` is `False`); `inf == inf` and
`0.0 == -0.0` are `True`. Two Floats are the same `Dict`/`Set` key iff they are `==`, and a Float
equal to an integer value hashes like that integer (`1.0` and `1` share one key). A `NaN` **cannot**
be used as a `Dict`/`Set` key (it throws): being unequal to itself, it could never be looked up,
removed, or updated, so a stored `NaN` key would silently break the container's key-uniqueness rule.

For *approximate* comparison, call `.compare(other, reltol = 1e-9, abstol = 0.0) → Bool` on either
number — `True` when `|x - other|` is within the relative tolerance (scaled to the larger magnitude)
**or** the absolute one. Defined on both `Integer` and `Float`:

```kirito
io.print((0.1 + 0.2).compare(0.3))            # => True   (close enough)
io.print((1.0).compare(1.5))                  # => False  (too far apart)
io.print((1.0).compare(1.5, abstol = 1.0))   # => True   (widened absolute tolerance)
```

`String(x)` renders a Float for **display** (up to 15 significant digits, so it is not always
round-trippable; only the four largest Floats of each sign, from `1.7976931348623151e308` up, show 17 digits,
since their 15-digit form would read back as `inf`). When you need text that parses back to the **exact** same Float — for
data serialization such as CSV — use `x.repr() → String`, the shortest decimal that round-trips
(`Float(x.repr()) == x`), the same formatter `json`/`dump`/`serialize` use:

```kirito
io.print(String(1.0 / 3.0))                   # => 0.333333333333333    (display; lossy)
io.print((1.0 / 3.0).repr())                  # => 0.3333333333333333   (round-trips exactly)
io.print(Float((1.0 / 3.0).repr()) == 1.0 / 3.0)   # => True
```

## String

Immutable Unicode text, indexed and sliced by **code point** (not byte). `+` concatenates, `*`
repeats (the Integer may stand on either side, as for `Bytes` and `List`), `len` counts code points, `in` tests
substrings, `<`/`<=`/`>`/`>=` order by code point, and iteration yields one-character Strings. Strings are
hashable (usable as Dict keys / Set elements). f-strings (`f"{expr}"`) and the `format` builtin
apply the mini-format-spec (fill/align/sign/width/precision/type); the `.format()` method does only
positional `{}`/`{N}` substitution (no format spec — see its entry below).

A String holds UTF-8. Text that comes from outside the program is checked when it becomes a String: a
text-mode file read, standard input, a BytesIO's text, a process's output without `binary = True`, an HTTP
response's `text`, status line and headers, environment variables, the names `path.listdir` and `path.walk`
return, the command-line arguments, `net.unquote` and `net.parseqs`, and Strings loaded by `dump` or `serialize`
throw `'utf-8' codec can't decode <source> at byte <n>: invalid UTF-8 byte sequence` on bytes that are not
UTF-8, as `Bytes.decode()` does (its `<source>` is `Bytes`); `<source>` says where they came from, and `<n>` is
the offset of the first byte that is not UTF-8. Read such data as [`Bytes`](#bytes) and
decode it with the encoding it is in. Nothing makes a String of other bytes: binary results, such as those of
[`zlib`](stdlib.html#zlib) and [`gzip`](stdlib.html#gzip), are Bytes.

```kirito
var s = "café"
io.print(len(s), s[3], s[::-1])     # => 4 é éfac
io.print("ab" * 3)                  # => ababab
io.print(", ".join(["a", "b", "c"])) # => a, b, c
```

### String methods

| Method | Description |
|--------|-------------|
| `s.upper()` | Upper-case (Unicode-aware for ASCII/Latin-1/Latin-Extended-A). A strict 1:1 code-point map — no 1:many folding (`"ß".upper()` stays `"ß"`); out-of-range scripts pass through unchanged. |
| `s.lower()` | Lower-case (Unicode-aware for ASCII/Latin-1/Latin-Extended-A). 1:1, like `upper`. |
| `s.strip([chars])` | Trim whitespace (or any of `chars`) from both ends. |
| `s.lstrip([chars])` | Trim whitespace (or any of `chars`) from the left. |
| `s.rstrip([chars])` | Trim whitespace (or any of `chars`) from the right. |
| `s.split([sep][, maxsplit])` | Split into a List at each `sep`, at most `maxsplit` times (the rest stays whole; a negative or `None` `maxsplit` is no limit); without `sep` (or `None`) split at whitespace runs, dropping empty parts. |
| `s.join(iterable)` | Join an iterable of Strings with `s` as the separator. A non-String element throws, and so does a result above 256 MiB (before the piece that would pass it is added). |
| `s.replace(old, new[, count])` | Replace occurrences of `old` with `new`, the first `count` only if given. An empty `old` matches between all characters. A result above 256 MiB throws before it is built. |
| `s.startswith(prefix[, start[, end]])` | Whether `s` begins with `prefix` (within an optional code-point window). |
| `s.endswith(suffix[, start[, end]])` | Whether `s` ends with `suffix` (within an optional code-point window). |
| `s.find(sub[, start[, end]])` | First index of `sub`, or `-1` if absent. Nothing, not even `""`, is found if `start` lies past the end. |
| `s.rfind(sub[, start[, end]])` | Last index of `sub`, or `-1` if absent. |
| `s.index(sub[, start[, end]])` | First index of `sub`; throws if absent. |
| `s.rindex(sub[, start[, end]])` | Last index of `sub`; throws if absent. |
| `s.count(sub[, start[, end]])` | Number of non-overlapping occurrences. |
| `s.format(...)` | Substitute `{}` (sequential) and `{0}`/`{1}` (indexed) fields with the positional arguments. Every argument must be used by some field (`"{}".format(1, 2)` throws). The two kinds of field may be mixed: each `{}` takes the argument after the one the previous `{}` took, whatever numbered fields stand between (`"{}{0}{}".format(1, 2)` is `"112"`). (Named `{x}` fields and `:format-spec` like `{:05d}` are **not** supported here — use an f-string or the `format()` builtin for those.) |
| `s.isdigit()` | Whether every character is a digit. Like the other `is…` methods it is `False` for `""`. **ASCII `0`–`9` only** (`²`, `½`, fullwidth/Arabic-Indic digits are not digits here). |
| `s.isalpha()` | Whether every character is a letter. ASCII letters, plus **any code point ≥ U+0080** counts as a letter. |
| `s.isalnum()` | Whether every character is a letter or digit (same ASCII-digit / ≥U+0080-letter rules as above). |
| `s.isspace()` | Whether every character is whitespace — the **six ASCII whitespace** characters only (space, `\t`, `\n`, `\r`, `\v`, `\f`); NBSP and other Unicode spaces do not count. |
| `s.islower()` | Whether there are cased characters and all are lower-case. |
| `s.isupper()` | Whether there are cased characters and all are upper-case. |
| `s.removeprefix(prefix)` | Drop `prefix` if present. |
| `s.removesuffix(suffix)` | Drop `suffix` if present. |
| `s.ljust(width[, fillchar])` | Left-justify to `width` characters, padding with `fillchar` (a space by default). For this and the next three, a `width` up to the length returns `s` unchanged, a negative `width` throws, and so does one above 256 MiB. |
| `s.rjust(width[, fillchar])` | Right-justify to `width`, padding with `fillchar`. |
| `s.center(width[, fillchar])` | Center within `width`, padding with `fillchar`. When the padding is uneven, the extra unit goes on the **right** (`"ab".center(5)` → `" ab  "`). |
| `s.zfill(width)` | Left-pad with zeros to `width` (after a leading sign). |
| `s.partition(sep)` | Split once at the first `sep` into `[head, sep, tail]`; `[s, "", ""]` if absent. |
| `s.rpartition(sep)` | Split once at the last `sep` into `[head, sep, tail]`; `["", "", s]` if absent. |
| `s.levenshtein(other)` | Unicode (code-point) edit distance. `other` is a String (→ `Integer`) or a List of Strings (→ a List of distances, computed in one native call). Insert/delete/substitute each cost 1. Time is O(m·n) for Strings of m and n code points, memory O(min(m, n)), so two Strings of 10⁵ characters take 10¹⁰ steps. The `string` module's `similarity`/`closest`/`fuzzymatch` build on this. |
| `s.encode([encoding])` | Encode to a [`Bytes`](#bytes). `encoding` is `utf-8` (default), `latin-1`, or `ascii`; a name ignores case, `-` and `_` (`"UTF8"`), and `iso-8859-1` is `latin-1`. |
| `s.apply(fn)` | A new String built by concatenating `fn(ch)` over each character. `fn` takes a String and returns a String of **any** length, so this is a flat-map: a 1-char return transforms, a longer return expands (`"ab".apply(Function(c): return c + c) == "aabb"`), and `""` drops the character. |

## Bytes

An **immutable sequence of raw bytes** (0–255) — the byte-exact counterpart to
the Unicode `String`. A `String` holds UTF-8 and indexes by *code point*, so it merges valid
multi-byte sequences and cannot address arbitrary binary; `Bytes` indexes by *byte*, which is what
binary data needs (network downloads, compressed streams, file contents). Iterating yields Integers,
`b[i]` is an Integer (0–255), and slicing returns a `Bytes`. `Bytes` is hashable (a Dict/Set key),
serializable, ordered lexicographically, and supports `+` (concatenate) and `*` (repeat).

```kirito
var b = Bytes([72, 105])          # from a List of byte values
b                                 # b'Hi'
b[0]                              # 72
b[0:1]                           # b'H'
"héllo".encode("utf-8")           # b'h\xc3\xa9llo'   (é is two UTF-8 bytes)
Bytes([0xc3, 0xa9]).decode("utf-8")   # "é"
```

Construct with [`Bytes(x[, encoding])`](builtins.html#types-and-conversion) — from an iterable of Integers (0–255), an
Integer `n` (`n` zero bytes), a String (encoded) or another Bytes — or with `fromhex("48 69")`.

| Method / function | Meaning |
| --- | --- |
| `b.decode([encoding])` | Decode to a `String` (`utf-8` default, or `latin-1`/`ascii`; a name ignores case, `-` and `_`, and `iso-8859-1` is `latin-1`). Throws on bytes that aren't valid for the encoding (malformed/overlong/surrogate UTF-8; a byte ≥ 0x80 for `ascii`). |
| `b.hex()` | Lowercase hex String (`b'Hi' → "4869"`). |
| `b.apply(fn)` | A new Bytes with `fn` applied to each byte (`fn` takes/returns an Integer 0–255). |
| `b._getstate_()`, `b._setstate_(state)` | The [serialization protocol](stdlib.html#serialize) that `serialize`, `dump` and `copy` use: `_getstate_` returns the bytes as a latin-1 String (one code point per byte). `_setstate_` fills only the empty Bytes a loader makes; on any other Bytes it throws, as a Bytes never changes. |
| `fromhex(s)` | Build a Bytes from a hex String. Whitespace is allowed *between* byte pairs (`fromhex("48 69")`), but not between the two nibbles of a single byte (`fromhex("4 8")` throws); an odd number of hex digits or a non-hex character throws. |
| `len(b)`, `b[i]`, `b[a:b:c]`, `x in b` | Byte length, byte at `i`, a Bytes slice, membership (Integer byte or Bytes subsequence). |

> **latin-1 is the lossless byte↔code-point bridge**: every byte 0–255 maps to exactly one code point
> and back, so `b.decode("latin-1").encode("latin-1") == b` for any Bytes — handy when you must move
> raw bytes through a String.

## List

An ordered, mutable sequence. Supports indexing (`xs[0]`, negatives count from the end), slicing
(`xs[1:3]`, `xs[::-1]`, `xs[::2]`), assignment to an index or slice, `+` concatenation, `*` repetition, `in`,
`==` (element by element), iteration, and lexicographic comparison (`<`/`<=`/`>`/`>=`, compared element-by-element, then by length when one is
a prefix of the other — which makes multi-key sorts easy via a list-returning `key`).

```kirito
var xs = [3, 1, 2]
xs.append(4)
xs.sort()                  # [1, 2, 3, 4], in place, stable
io.print(xs[0], xs[-1], xs[1:3])   # => 1 4 [2, 3]
```

### List methods

| Method | Description |
|--------|-------------|
| `xs.append(item)` | Add `item` to the end. |
| `xs.pop([index])` | Remove and return the last element (or the one at `index`). |
| `xs.insert(index, item)` | Insert `item` before `index` (clamped to the ends). |
| `xs.remove(value)` | Remove the first element equal to `value`; throws if absent. |
| `xs.index(value[, start[, end]])` | Index of the first element equal to `value` (throws if absent), within an optional window. |
| `xs.count(value)` | Number of elements equal to `value`. |
| `xs.reverse()` | Reverse in place. |
| `xs.sort([key][, reverse])` | Sort in place, **stable**; `key` is called once per element. Pass `reverse = True` by name when there is no `key`; `reverse` must be a Bool. If `key` or an element's `_lt_` changes `xs` meanwhile, `sort` throws and `xs` keeps the change. If `key` or `_lt_` throws (or two elements cannot be ordered), the error propagates and `xs` is left unchanged. |
| `xs.extend(iterable)` | Append all elements of an iterable. |
| `xs.apply(fn)` | A new List with `fn` applied to each element (like `tensor.apply`). |
| `xs.copy()` | A shallow copy. |
| `xs.clear()` | Remove all elements. |

## Set

An **insertion-ordered** collection of unique, hashable values (iteration visits elements in insertion
order, stable across deletes). Supports `in`, `len`, iteration, and the usual
set algebra. Since Kirito has no `|`/`&`/`^` operators, the operator forms are `a - b` (difference)
and `a < b`/`a <= b`/`a > b`/`a >= b` (proper-/subset, proper-/superset); union, intersection, and
symmetric difference are the methods below (`==`/`!=` compare by membership). An empty Set prints
`Set()` (`{}` is the empty Dict).

```kirito
var a = {1, 2, 3}
var b = {3, 4}
io.print(a.union(b), a.intersection(b))   # a 4-element set and {3} (a Set is insertion-ordered:
                                          # union keeps a's elements first, then b's new ones)
```

### Set methods

| Method | Description |
|--------|-------------|
| `s.add(value)` | Insert `value`. |
| `s.discard(value)` | Remove `value` if present (no error if absent). |
| `s.remove(value)` | Remove `value` (throws if `value` is absent — unlike `discard`). |
| `s.pop()` | Remove and return the element added last. Throws on an empty Set. |
| `s.contains(value)` | Membership test (also `value in s`). Like every Set method, it throws on an unhashable `value`. |
| `s.union(other)` | Elements in either set. |
| `s.intersection(other)` | Elements in both. |
| `s.difference(other)` | Elements in `s` but not `other`. |
| `s.symmetricdifference(other)` | Elements in exactly one set. |
| `s.issubset(other)` | Whether every element of `s` is in `other`. |
| `s.issuperset(other)` | Whether `s` contains every element of `other`. |
| `s.isdisjoint(other)` | True if the sets share no element. |
| `s.apply(fn)` | A new Set with `fn` applied to each element (collisions collapse). |
| `s.copy()` | A shallow copy of the set. |
| `s.clear()` | Remove all elements. |

The set-algebra **methods** (`union`/`intersection`/`difference`/`symmetricdifference`/`issubset`/
`issuperset`/`isdisjoint`) accept **any iterable** for `other` — another Set, a List, a Dict (its
keys), or a String (its characters) — e.g. `{1, 2}.union([2, 3])`. The set-algebra **operators**
(`-`, `<`, `<=`, `>`, `>=`), by contrast, require a Set on the right-hand side and throw otherwise.

## Dict

An **insertion-ordered** map from hashable keys to values — iteration (`keys()`/`values()`/`items()`,
`for k in d`, and `str`) visits keys in the order they were first inserted, and that order is stable
across deletes (updating an existing key keeps its position). Supports `d[key]` get/set, `in` (over
keys), `len`, iteration, and `==` (the same keys with equal values, in any order). Reading a missing key with
`d[key]` throws.

Keys (and Set elements) are found by value: two keys are one if they are equal, so `1` and `1.0` are the same
key, while `1` and `True` are not. An instance follows the same rule [with any value but a String or
Bytes](#hashability-set-dict-keys). A key must be hashable: `None`, a Bool, a number other than NaN, a String, a
Bytes, or an instance [that defines `_hash_`](#hashability-set-dict-keys).

```kirito
var d = {"a": 1, "b": 2}
d["c"] = 3
for k, v in d.items():
    io.print(k, v)
io.print(d.get("z", 0))    # => 0  (default)
```

### Dict methods

| Method | Description |
|--------|-------------|
| `d.keys()` | List of keys (in insertion order). |
| `d.values()` | List of values. |
| `d.items()` | List of `[key, value]` pairs. |
| `d.get(key[, default])` | Value for `key`, or `default` (or `None`) if missing. |
| `d.pop(key[, default])` | Remove and return `key`'s value; for a missing key return `default`, or throw without one. |
| `d.remove(key)` | Delete `key` (throws if absent; like `pop` but returns nothing). |
| `d.popitem()` | Remove and return the **last-inserted** `[key, value]` pair (LIFO, like Python's dict). |
| `d.setdefault(key[, default])` | Get `key`, inserting `default` first if absent. |
| `d.update(other)` | Merge another Dict (or an iterable of `[key, value]` pairs) in, overwriting existing keys. |
| `d.apply(fn)` | A new Dict with the same keys and `fn` applied to each value (like `tensor.apply`). |
| `d.copy()` | A shallow copy of the dict. |
| `d.clear()` | Remove all entries. |

## Basic indexing and slicing

Subscripting understands numpy-style *basic indexing*: each comma-separated element of `x[...]` is
either a scalar key or a **slice**, and the elements are matched to axes left-to-right.

### The `Slice` value

`a:b:c` inside a subscript builds a first-class **`Slice`** value with `.start`, `.stop`, and `.step`
attributes (any omitted bound is `None`). The same value is produced by the `slice(start, stop[,
step])` builtin, so you can store and pass one around:

```kirito
var s = slice(1, 8, 2)              # same as the a:b:c that appears in x[1:8:2]
io.print(s.start, s.stop, s.step)   # => 1 8 2
io.print(slice(None, 5, None).indices(3))   # => [0, 3, 1]  (clamped to a length)
```

A Slice prints as `slice(start, stop, step)`, its bounds shown as a List shows its elements (a String quoted:
`slice('a', None, None)`).

`s.indices(length)` resolves the (possibly open or negative) bounds against a concrete `length`,
clamping them to the sequence, and returns `[start, stop, step]` ready to drive a loop. A `step`
of `0` is rejected.

### Slices reach `_getitem_` / `_setitem_`

A slice is delivered to a user class as one `Slice` argument — there is no separate `_slice_`
method. `x[a:b]` calls `_getitem_(self, Slice(a, b, None))`; a mixed subscript `x[i, a:b]` calls
`_getitem_(self, i, Slice(a, b, None))`. Detect one with `type(key) == "Slice"` and resolve it with
`key.indices(len(...))`.

A `List`, a `String` and a `Bytes` also accept a `Slice` value as their key: `xs[slice(1, 4)]` equals `xs[1:4]`.
List slice **assignment** works with any iterable: `xs[1:3] = [...]` splices
(resizing the list; if the start lies past the stop, it inserts at the start), while an extended-step target (`xs[::2] = [...]`) requires a value of matching length or
throws `list slice assignment size mismatch`.

### Ellipsis (`...`) and newaxis (`None`)

Two special subscript elements support multi-dimensional containers such as [tensors](bonus-05-tensors.html):

- **`...` (ellipsis)** is a literal standing for "as many full slices `:` as needed to consume the
  remaining axes". `t[..., 0]` selects index `0` on the last axis of any-rank `t`. `String(...)` is
  `"..."` and `type(...)` is `"Ellipsis"`. A tensor accepts at most one ellipsis per subscript; a class's
  `_getitem_` receives whatever it is given (`e[..., ...]` passes two).
- **`None` (newaxis)** inserts a new length-1 axis at that position (`t[:, None]` turns a shape
  `[3, 4]` tensor into `[3, 1, 4]`).

Ellipsis and newaxis are inert for scalar containers — they exist for types (tensors) that define
multi-axis semantics; a plain user class simply receives them as keys.

## User-defined classes

A `class` defines a new type in the same value model as the built-ins — see the
[Language Guide](language-guide.html#classes) for syntax, inheritance, and `self._super_()`.
A class plugs into the evaluator's operator/protocol dispatch by defining **special methods** (the
single-underscore dunders below), so a user type can behave exactly like a built-in. `inspect(x)`
prints a class/instance/module's public API.

### Qualified class names (`module:Class`)

A class defined in an **imported module** is identified by its **qualified name** `module:Class`
(the module's import name, a colon, then the declared name) — so `type()` of a `Shape` defined in
`shapes.ki` returns `"shapes:Shape"`, and its `String(cls)` is `<class shapes:Shape>`. A class
defined in the **main script**, the REPL, or the built-in stdlib keeps its **bare** name (`Shape`) —
there is no module to qualify it by. The *binding* is always the bare name (you still write `Shape`,
or `shapes.Shape` through the module), only the class's own identity is qualified.

Qualification makes two same-named classes in different modules **distinct**:

<!--norun (illustrative: needs two sibling modules on the import path)-->
```kirito
var a = import("shapes_a")          # defines class Shape
var b = import("shapes_b")          # also defines class Shape
var s = a.Shape("x")
isinstance(s, a.Shape)              # True  — s is a shapes_a:Shape
isinstance(s, b.Shape)              # False — a DIFFERENT class, despite the same declared name
```

How a type is matched depends on how it is written:

- A **class value** — in `isinstance(s, a.Shape)` and `catch a.Shape` — matches that very class, by identity.
- A **qualified String** (`"shapes_a:Shape"`) matches the class of that name in that module, and a **bare
  String** (`"Shape"`) a class of that name in **any** module.
- A **type annotation** is a bare name and matches like the bare String. It must be **visible where the
  function is defined** (an unknown name is a compile error); to annotate with a class from an imported
  module, bind it locally first (`var Shape = mod.Shape`).
- Matching walks the class **chain**, so a subclass matches a base's type — even when the subclass and
  base live in different modules.

Serialization ([`dump`](stdlib.html#dump) / [`serialize`](stdlib.html#serialize)) stores the
qualified name, so a serialized instance reconstructs against **its originating module's** class; if
that exact class is absent in the loading VM, it falls back to any same-named class. The one reserved exception is
[`StopIteration`](#lazy-generators-iter-next), a built-in class that is always bare and is
matched by **object identity** — a user class named `StopIteration` in a module (`module:StopIteration`)
is a genuinely different class, so it is not caught by `catch StopIteration`, is not `isinstance` of
it, and does **not** end a generator; only the built-in sentinel and real subclasses of it do.

## Special methods (operator overloading)

Define any of these as methods on a class to control how instances respond to operators, built-ins,
and language constructs. Each takes `self` as its first parameter. A method that isn't defined means
the corresponding operator throws (`'Vec' has no operator '_add_'`), with these exceptions: `_eq_`/`_ne_` fall
back to identity, `_ne_` to `not _eq_`, `_str_` to `<Vec object>`, and `_bool_` to `True`. Names use **single** leading/trailing underscores (`_add_`, not `__add__`).

### Construction and display

| Method | Invoked by | Returns |
|--------|-----------|---------|
| `_init_(self, ...)` | `ClassName(...)` (instance creation) | nothing (initializes `self`); any value but `None` throws `_init_() should return None, got '<T>'` |
| `_str_(self)` | `String(x)`, `io.print(x)`, f-strings, nested in a collection's text | a `String` (any other value is stringified in turn) |

### Arithmetic operators

Each is invoked as `x OP y` → `x._op_(y)` (left operand's method); `self` is the left operand, the
argument is the right operand. Return the result value (any type).

| Method | Operator |
|--------|----------|
| `_add_(self, other)` | `x + y` |
| `_sub_(self, other)` | `x - y` |
| `_mul_(self, other)` | `x * y` |
| `_div_(self, other)` | `x / y` |
| `_floordiv_(self, other)` | `x // y` |
| `_mod_(self, other)` | `x % y` |
| `_pow_(self, other)` | `x ** y` |

### Comparison operators

Invoked as `x OP y` → `x._op_(y)`; return a `Bool` (or any truthy/falsy value).

| Method | Operator | Notes |
|--------|----------|-------|
| `_eq_(self, other)` | `x == y` | also drives `in`, `index`, `count`, `remove` on Lists, and equality of collections holding instances |
| `_ne_(self, other)` | `x != y` | optional — defaults to `not self._eq_(other)` |
| `_lt_(self, other)` | `x < y` | also drives `sorted()`, `sort()`, `min()`, `max()`. An inconsistent answer (`a < b` and `b < a`) gives an arbitrary order, but no element is lost |
| `_le_(self, other)` | `x <= y` | |
| `_gt_(self, other)` | `x > y` | |
| `_ge_(self, other)` | `x >= y` | |

### Unary operators

| Method | Invoked by | Returns |
|--------|-----------|---------|
| `_neg_(self)` | `-x` | the negated value (returned **raw**, any type) |
| `_not_(self)` | `not x` | whatever you return, **raw and uncoerced** (any type) |

> Without `_not_`, `not x` is the negated truth value of `x` (through `_bool_` if defined).
>
> **`_not_` and `_neg_` do not coerce their result.** Unlike `if`/`while`/`Bool(x)` (which route through
> `_bool_` and demand a `Bool`), the `not x` and `-x` operators hand back exactly what your method
> returns — a String, a List, anything. `not obj` is therefore **not** guaranteed to be a `Bool` when the
> class defines `_not_`. Return a `Bool` from `_not_` yourself if you want boolean semantics.

### Container / indexing protocol

| Method | Invoked by | Returns |
|--------|-----------|---------|
| `_getitem_(self, key)` | `x[key]` (variadic: `x[i, j]` passes `i, j`; a slice `x[a:b]` passes one `Slice`) | the element |
| `_setitem_(self, key, value)` | `x[key] = value` (variadic keys: `m[i, j] = v`; slice targets pass a `Slice`) | nothing |
| `_len_(self)` | `len(x)` | an `Integer` |
| `_contains_(self, item)` | `item in x` / `item not in x` | a truth value |
| `_iter_(self)` | `for v in x:`, and any iteration (unpacking, `List(x)`, …) | an **iterator** — a `_next_`-style object (commonly `self` or a fresh iterator instance, the lazy generator protocol below), a native iterator (`iter(collection)`, `range`/`map`/`filter`/`zip`/`enumerate`), but **not** a bare List/Set/String (wrap it: `return iter(...)`) |
| `_next_(self)` | each step of iterating a `_next_`-style iterator | the next value, or `throw StopIteration()` to end |

### Lazy generators (`_iter_` / `_next_`)

A class becomes a **lazy, pull-based generator** when `_iter_` returns an object whose `_next_(self)`
yields one value per call and raises `StopIteration` at the end. Iteration then **streams** — a `for`
loop, `sum` or `any` pulls one value at a time and never materializes the whole sequence, so an **infinite**
generator with `break` (or `any`/`all` short-circuiting) is bounded. Unpacking without a starred target pulls at
most one value more than it has targets; `List(...)`, `sorted` and a starred target need the end of the sequence.

```kirito
class Count:
    var _init_ = Function(self, start):
        self.n = start
    var _iter_ = Function(self):
        return self                 # self is the iterator
    var _next_ = Function(self):
        var v = self.n
        self.n = self.n + 1
        return v                    # never raises StopIteration -> infinite

for x in Count(0):
    if x >= 3:
        break
    io.print(x)                     # => 0 / 1 / 2
```

`StopIteration` is a built-in exception class — `throw StopIteration()` inside `_next_` ends the
iteration, and you can `catch StopIteration as e:` or `isinstance(e, StopIteration)`. **Strict
(PEP-479):** only a `StopIteration` raised at `_next_`'s own frame ends iteration; one that leaks from
a deeper call inside `_next_` surfaces as an error, so a bug can't masquerade as "iteration finished".
`throw StopIteration` (the class itself) works too.
`_iter_` **must return an iterator** — there is exactly one iteration protocol. A bare collection
(`return self.items`) is rejected with *"\_iter\_ must return an iterator"*; wrap it in
[`iter(...)`](builtins.html#sym-iter) (`return iter(self.items)`), which turns any iterable into an
iterator. Returning a native iterator (`iter(...)`, or `range`/`map`/`filter`/`zip`/`enumerate`) works
too — they are lazy on this same seam. (A pathological cyclic `_iter_`, e.g. `return iter(self)`, is
depth-guarded into a catchable error rather than crashing.)

### Callable and context-manager protocol

| Method | Invoked by | Returns |
|--------|-----------|---------|
| `_call_(self, ...)` | `x(...)` (calling an instance; accepts keyword arguments) | the call result |
| `_enter_(self)` | entering a `with x as v:` block | the value bound to `v` |
| `_exit_(self)` | leaving a `with` block (normally, via `return`/`break`/`continue`, or via an exception) | ignored |

A class used in `with` needs both: a missing `_exit_` is only noticed when the block ends.

### Truthiness

| Method | Invoked by | Returns |
|--------|-----------|---------|
| `_bool_(self)` | every conditional context — `if x:`, `while x:`, `x and y`, `x or y`, `not x`, `Bool(x)`, `filter`, `all`, `any`, the conditional expression `a if x else b` | a `Bool` |

Without `_bool_`, an instance is **always truthy**. Define
`_bool_` when your class has a natural notion of "empty" or "off" — an empty container, a disabled
feature flag, a nothing-to-do work item — so plain `if x:` reads correctly. The return **must be a
Bool** (not an Integer or truthy Non-Bool); a wrong return type throws with a clear message. A
throwing `_bool_` propagates through the surrounding `and`/`or`/`if` as an ordinary exception.

<!--norun (illustrative fragment)-->
```kirito
class Bag:
    var _init_ = Function(self, items):
        self.items = items
    var _bool_ = Function(self) -> Bool:
        return len(self.items) > 0

if Bag([]):
    io.print("truthy")             # NOT printed — Bag([]) is falsy via _bool_
else:
    io.print("falsy")              # printed
```

Subclasses inherit `_bool_` from a base class and can override it. `_bool_` is independent of
`_hash_`/`_eq_`/`_len_` — `len(x) == 0` does not affect truthiness unless the class opts in via
`_bool_`.

### Hashability (Set/Dict keys)

| Method | Invoked by | Returns |
|--------|-----------|---------|
| `_hash_(self)` | put an instance in a `Set` or use it as a `Dict` key; also `hash.hash(x)` | an `Integer` |

Defining `_hash_` opts an instance into hashability — otherwise a user-class instance is
**unhashable** (using one as a `Set` element or `Dict` key throws `unhashable type '<class>'`). Pair
it with `_eq_` so equal-by-`_eq_` instances share a bucket (Dict/Set lookup goes value-based); if
`_hash_` is defined *without* `_eq_`, Dict/Set still key by **identity** — every fresh instance is
a distinct key, even if `_hash_` returns the same value. An instance can also be the
same key as a value of another type, in both directions: `_eq_` must accept that value, and `_hash_` must return
what `hash.hash` gives for it (for an Integer, the Integer itself). Instances and other values in one Dict or Set
therefore need an `_eq_` that copes with any `other`. Strings and Bytes are the exception: an instance is never
the same key as one of them, because their place in the table depends on a random seed that protects against
crafted collisions. See
[stdlib `hash.hash`](stdlib.html#hash) for the same primitive as a callable.

<!--norun (fragment; Point is defined here)-->
```kirito
class Point:
    var _init_ = Function(self, x, y):
        self.x = x
        self.y = y
    var _hash_ = Function(self) -> Integer:
        return self.x * 73856093 + self.y * 19349663
    var _eq_ = Function(self, other) -> Bool:
        return isinstance(other, Point) and self.x == other.x and self.y == other.y

var seen = {Point(1, 2), Point(1, 2), Point(3, 4)}   # a Set of Points, size 2
```

`_hash_` **must return an Integer**; a wrong return type throws with a clear message. A `_hash_`
whose value depends on `id()` (the arena slot id) is **not serialization-stable** — a persisted-
then-loaded instance gets fresh arena slots for its attributes. For a hash that survives
`dump`/`serialize`, fold the *content* of the identifying attributes (`hash.crc32(self.email)`,
`hash.hash(self.email)`, or a mixing polynomial over the fields).

### Limitations of operator overloading

A few deliberate boundaries:

- **Left operand only — no reflected operators.** `x + y` consults `x`'s `_add_` (and `x < y` consults
  `x`'s `_lt_`), never a right-hand `_radd_`/reflected form. `3 * v` throws even if `v` defines `_mul_`;
  put the instance on the left. (`_eq_`/`_ne_` are the exception — equality is checked symmetrically.)
- **Only `_ne_` derives from `_eq_`.** The ordering operators do **not** derive from each other — define
  each of `_lt_`/`_le_`/`_gt_`/`_ge_` you need.
- **`_exit_` takes only `self`** (no exception type/value/traceback parameters), and its return value is
  **ignored** — it cannot suppress an exception propagating out of the `with` block.
- **Slices reach `_getitem_` as a `Slice` value, not a separate protocol.** There is no `_slice_`
  method: `x[a:b:c]` on a user class calls `_getitem_(self, Slice(a, b, c))`, and a mixed multi-axis
  subscript `x[i, a:b]` calls `_getitem_(self, i, Slice(a, b, None))`. Inspect a key with
  `type(key) == "Slice"` and resolve it against a length with `key.indices(n)`. See
  [Basic indexing and slicing](#basic-indexing-and-slicing).
- **`_len_` does not drive truthiness.** Kirito's built-in containers are falsy when empty (`if
  xs:` on a `List`, `Dict`, `Set` is the size test), but a user class opts into that behaviour by
  defining `_bool_` explicitly — `_len_` alone doesn't change truthiness. See
  [Truthiness](#truthiness) above.

### Serialization protocol

By default `serialize`/`dump` save an instance by its attributes. Define this pair to control it
(e.g. to drop a cache or wrap a resource); see the [stdlib reference](stdlib.html#serialize).

| Method | Invoked by | Returns |
|--------|-----------|---------|
| `_getstate_(self)` | `serialize`/`dump` serializing the instance | any serializable value capturing the state |
| `_setstate_(self, state)` | `serialize`/`dump` reconstructing the instance | ignored (restores `self` from `state`) |

### Inheritance

| Method | Invoked by | Returns |
|--------|-----------|---------|
| `_super_(self)` | `self._super_()` inside a method | a parent view of `self` whose lookup starts at the base of the current method's class |

`_super_` is provided automatically; defining it is possible but discouraged (it breaks every
`self._super_()` call in the class). See the [Language Guide](language-guide.html#super-the-parent-view).

### Worked example

```kirito
class Vec:
    var _init_ = Function(self, x, y):
        self.x = x
        self.y = y
    var _add_ = Function(self, o):
        return Vec(self.x + o.x, self.y + o.y)
    var _mul_ = Function(self, k):           # scalar multiply
        return Vec(self.x * k, self.y * k)
    var _eq_ = Function(self, o):
        return self.x == o.x and self.y == o.y
    var _lt_ = Function(self, o):            # order by magnitude², enables sorting
        return self.x ** 2 + self.y ** 2 < o.x ** 2 + o.y ** 2
    var _getitem_ = Function(self, i):
        if i == 0:
            return self.x
        return self.y
    var _len_ = Function(self):
        return 2
    var _str_ = Function(self):
        return f"Vec({self.x}, {self.y})"

var a = Vec(1, 2)
var b = Vec(3, 4)
io.print(a + b)                  # => Vec(4, 6)   (via _add_ + _str_)
io.print(a * 3)                  # => Vec(3, 6)
io.print(a == Vec(1, 2))         # => True
io.print(b[0], len(b))           # => 3 2
io.print(sorted([b, a])[0])      # => Vec(1, 2)   (smaller magnitude first, via _lt_)
```

