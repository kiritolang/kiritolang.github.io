# Area `types`: built-in functions (08-builtins.md) and built-in types (09-types.md)

Method: about 900 probe expressions run through `ki` (memory-capped) and, where the semantics coincide, through CPython 3
(python3 (memory-capped)) as the independent reference; every difference was checked against the docs. The ones the docs
explain (64-bit wrap, Bool is no number, half-away rounding, 1:1 case mapping, ASCII-only whitespace, insertion-ordered
Set, reversed() returns a List, ...) were kept as expected values; the rest are listed under (a).

## (a) Bugs, worst first

1. **Built-in methods silently drop extra positional arguments** (medium; nearly every method of String, List, Dict, Set, Bytes, Slice).
   `"a b".split(" ", 1, 2)` gives `['a', 'b']`, `{1: 2}.get(1, 2, 3)` gives 2, `[1].pop(0, 1)` gives 1, `"a".upper(1)` gives "A",
   `{1}.pop(1)` gives 1. Builtin functions reject the same thing (`len(1, 2)`), and so do keyword arguments to methods (`"a".upper(x = 1)`).
   Cause: `makeMethod` (src/kirito/native.hpp:206) has a positional fast path, `if (named.empty()) return impl(v, pos);`, with no
   check of `pos.size()` against `params.size()`, and the keyword path also sizes its slots as `max(nparams, pos.size())`.
   Fix: reject `pos.size() > params.size()` in both paths with "<name>() takes at most N positional argument(s) but M given".
   `String.format` is the one variadic method (bound with `{}`) and needs an explicit variadic flag. Audit the other `makeMethod`
   callers (the stdlib native objects) for the same flag.
   Test: `builtin_methods_reject_extra_positional_arguments.ki` (57 lines fail today).
2. **`Dict(d)` of a Dict splits its keys** (medium-low, wrong result with no error). `Dict({"ab": 1, "cd": 2})` gives `{'a': 'b', 'c': 'd'}`, and
   `Dict({1: 2})` throws "type 'Integer' is not iterable". The `Dict` constructor (runtime.hpp:3971) treats every key as a [key, value] pair.
   `d.update(dict)` accepts a Dict, `List(list)` and `Set(set)` copy, and CPython's `dict(d)` copies. Proposed fix: copy when the argument is a Dict;
   if instead it should always throw, say so for every Dict. Test: `dict_of_a_dict_does_not_split_its_keys.ki`. See (b) for the existing test that hides this.
3. **`String.format` accepts a lone `}`, and mixes `{}` with `{N}`** (low). `"}".format()` gives "}", `"{}}".format(1)` gives "1}", `"{}{0}".format(1, 2)` gives "11".
   A lone `{` throws, and so does a lone `}` in an f-string; CPython rejects all three. runtime.hpp:1600: the `}` branch copies a single `}`
   instead of throwing "single '}' in format string". Test: `silently_ignored_arguments_are_rejected.ki`.
4. **`min`/`max` ignore `default` when it cannot apply** (low). `min(1, 2, default = 0)` gives 1, and `min(default = 5)` with no values gives 5.
   CPython rejects both. runtime.hpp:4156 `extremum` should throw when `default` comes with more than one positional argument, and when
   there are no positional arguments at all ("min expected at least 1 argument"; today `min()` says "min() arg is an empty sequence").
5. **`Bytes(x, encoding)` ignores the encoding unless x is a String** (low). `Bytes([1], "utf-8")` and `Bytes(3, "ascii")` succeed; CPython:
   "encoding without a string argument". Throw instead.
6. **`.compare` accepts negative tolerances** (low). `(1.0).compare(1.0, abs_tol = -1.0)` gives True and `rel_tol = -1.0` gives False; `math.isclose`
   raises "tolerances must be non-negative".
7. **`format()` drops `#` for f/e/g/%** (low). `format(12.5, "#.0f")` gives "12" (CPython gives "12."), and `#g` gives "12.5" (CPython "12.5000").
   The docs say `#` is for b/o/x only and "combinations that make no sense throw instead of being ignored", so this should throw.
   Tests 4-7: `silently_ignored_arguments_are_rejected.ki` (18 lines fail today).
8. **Zero padding together with `,` grouping leaves the zeros ungrouped** (low). `format(1234, "08,d")` gives "0001,234"; CPython "0,001,234".
   `formatWithSpec` (runtime.hpp:3166) groups the digits, then pads with fill. Fix: when `zero && comma`, pad the digit string with zeros
   up to `width - sign - prefix`, then group. Test: `format_zero_padding_groups_the_zeros.ki`.
9. **`range(...)[slice(a, b, c)]` throws "range indices must be Integers"** (low), although `r[a:b:c]` works and List/String/Bytes take a Slice value.
   `RangeVal::getItem` (runtime.hpp:3484) lacks `if (auto s = sliceByValue(vm, *this, k)) return *s;`. Tensor's getItem lacks it too (another area).
   Test: `range_subscript_accepts_a_slice_value.ki`.
10. **A zero Float remainder keeps the dividend's sign** (low). `-0.0 % 5`, `-6.0 % 3` and `divmod(-6.0, 3)[1]` give -0.0; `6.0 % -3` gives 0.0.
    The docs say the remainder takes the divisor's sign; CPython gives 0.0 / 0.0 / -0.0. Fix: when the fmod result is 0, return `copysign(0.0, divisor)`.
    Test: `float_modulo_zero_takes_the_divisor_sign.ki`.
11. **`Float.repr()` is not the shortest round-trip for subnormals** (low). `(5e-324).repr()` gives "4.94065645841247e-324" and `(1e-310).repr()` gives
    "9.99999999999997e-311"; the docs promise the shortest. `floatToRoundtrip` (builtins.hpp:119) starts at precision 15. Start at 1, or use
    `std::to_chars(first, last, d)`, which is shortest. This affects json/dump/serialize too. Test: `float_repr_is_the_shortest_round_trip.ki`.
12. Decisions for the maintainer, not baked into any test:
    - `Float("1e400")` throws, while the literal `1e400` is inf and `Float("inf")` works. CPython gives inf. `parseDouble` (common.hpp:113) rejects
      overflow on purpose; the docs ("throws if a String doesn't parse") don't say so.
    - `Float("nan(123)")` is accepted (strtod syntax); the docs list only nan/inf/infinity.
    - `format()` accepts Bool as a number (`format(True, "b")` gives "1", `format(True, ".1f")` gives "1.0"), but `bin(True)`, `abs(True)`, `round(True)`
      and `sum([True])` throw. This is inconsistent with "Bool is not numeric".
    - An empty Set prints `{}`, the same text as an empty Dict (`String(Set()) == String({})`).
    - An invalid spec in an f-string (`f"{1:zz}"`) is only reported when the line runs, not at compile time, though the spec is a constant.
    - Error texts are inconsistent: "count expected 1 argument" next to "replace() expected at least 2 argument(s)" and the signature form
      "len() missing required argument 'x'". `Bytes(-1)` says only "negative count", and `{1, 2} - [2]` says "type 'Set' does not support this
      binary operator" (the docs: the right side must be a Set).
    - Dead diagnostics: in my area no `iterate()` returns nullopt (only `stdlib_io` does), so every `rootedIterate`/`streamIterate` `err` text is
      unreachable: "List() argument must be iterable", "Set() ...", "Dict() argument must be iterable of pairs", "sum() argument is not iterable",
      "min() argument is not iterable", "join expects an iterable", "cannot unpack non-iterable" (runtime.hpp:3748). The user always gets the
      generic "type 'X' is not iterable", which does not name the call. Every "X expected 1 argument" in a `defSig` builtin (len, Integer, Float,
      String, Bool, inspect, all, any, reversed, ord, chr, import) is unreachable too, because the signature binder rejects first. The
      `UserLazyIterator` text "iterator has no _next_ method" is unreachable: `_iter_`'s result is checked for `_next_` first, and members
      cannot be deleted.

## (b) Wrong or useless existing assertions

- `tests/scripts/r9_builtins_err.ki:120`, `throws(Dict({"a":1}))`, labelled "Dict(dict) throws (expects list of pairs, not dict)". It throws only
  because the 1-character key "a" is not a 2-element pair; `Dict({"ab": 1})` does not throw and gives garbage (bug 2). The label states a rule
  the code does not have. Fixed copy: `new/tests/scripts/r9_builtins_err.ki` (pinned to the proposed copy behaviour; the check count is unchanged, so
  the `.expected` file is the same).
- `r4_builtins.ki`, "min no args throws": it passes, but for the message "min() arg is an empty sequence" (see bug 4), not for a missing argument.
- The scans for self-comparisons, `or True`, `len(x) >= 0` and `type(x) == type(...)` in the types/builtins goldens found nothing else.
  sus.txt entries for this area are deliberate "no such member" or wrong-arity checks whose messages match their labels.

## (c) Coverage by public function

"checked" = a wrong result would fail some golden (existing, or new in `new/tests/scripts/`). New files: SMR = string_methods_reference,
FSR = format_spec_reference, CR = collections_reference, NBR = numeric_builtins_reference, BR = bytes_reference, RSR = range_slice_reference,
HEK = hash_eq_user_class_keys, SFM = string_format_method, LIE = lazy_iterators_edge_cases, MAM = builtin_methods_missing_argument_messages,
XPA = builtin_methods_reject_extra_positional_arguments, SIA = silently_ignored_arguments_are_rejected.

| Function / feature | success | failure | edges |
|---|---|---|---|
| Integer() | checked | checked | checked (spec_int_convert_ssot, NBR); 2^63 and 2^64 hex/decimal limits checked |
| Float() | checked | checked | weak: overflow/`nan(...)` policy undecided (a.12) |
| String(), Bool() | checked | n/a | checked (Bool of NaN, -0.0, Ellipsis, Slice in my probes, b1) |
| List()/Set() | checked | checked | checked |
| Dict() | checked | weak (message is generic) | gap -> dict_of_a_dict_does_not_split_its_keys |
| Bytes(), fromhex | checked | checked | gap (encoding ignored) -> SIA; BR adds overlong/surrogate/>U+10FFFF decode |
| isinstance/type/hasattr/id | checked | checked | checked |
| len | checked | checked | checked |
| range | checked | checked | gap -> range_subscript_accepts_a_slice_value; RSR (int64 limits, cap) |
| slice / Slice.indices | checked | checked | checked (RSR: INT64_MIN step) |
| enumerate/zip/map/filter/iter | checked | checked (deferred errors) | checked (LIE: re-walk, consumed generator, mutation, INT64_MAX start wraps) |
| reversed, sorted | checked | checked | checked (stability under reverse, mutation in key) |
| sum | checked | checked | checked (wrap at INT64_MAX in CR; Bool rejected) |
| min/max | checked | weak | gap -> SIA (default misuse) |
| all/any | checked | checked | checked (short-circuit on infinite generator, LIE) |
| abs/round/divmod/pow | checked | checked | checked (NBR: half-away at 0.125/1250/25, INT64_MIN, modulus 1, huge pow-mod) |
| bin/oct/hex/bit*/shl/shr | checked | checked | checked (NBR: shifts 63/64/1000, negative counts) |
| ord/chr | checked | checked | checked (surrogate ends D800/DFFF, MAM) |
| format / f-string spec | checked | checked | gaps -> format_zero_padding_groups_the_zeros, SIA (`#` on floats); FSR (inf/nan padding, width/precision overflow, Unicode width) |
| String methods (all 34) | checked | checked | checked (SMR: windows past end, empty sep/old, astral, NUL); extra args gap -> XPA |
| String.format | checked | checked | gap -> SIA (lone `}`, auto/manual mix); SFM |
| String slicing/compare/`in`/`*` | checked | checked | checked (RSR, SMR) |
| Bytes methods/operators | checked | checked | checked (BR) |
| List methods/operators | checked | checked | checked (CR, my probes l1); extra args gap -> XPA |
| Dict methods | checked | checked | checked (CR); extra args gap -> XPA |
| Set methods/operators | checked | checked | checked (CR); extra args gap -> XPA |
| Float.compare / .repr | checked | weak (negative tolerance) | gaps -> SIA, float_repr_is_the_shortest_round_trip |
| ==/hash/ordering with user `_eq_`/`_hash_`/`_lt_` | checked | checked | checked (HEK: cross-type keys, String exception, raising, resizing in `_eq_`/`_hash_`/`_lt_`) |
| Float % and // signs | checked | checked | gap -> float_modulo_zero_takes_the_divisor_sign |
| mutation during iteration | checked (spec_iter_mutation) | n/a | checked (LIE: lazy wrappers over a mutated List/Dict) |
| copy semantics (`.copy`, constructors) | checked (spec_copy_all_types) | n/a | checked (CR) |

## (d) Paths left untested, and why

- Out-of-memory caps (`repeated List too large` at full size, `join result too large`, a 32M-element range materialized): each run needs
  hundreds of MB, more than a golden should use. `range too large` and the String/List repeat caps are tested by count only.
- `UNREACHABLE` claims in gaps.txt: `_bool_`/`_hash_` "requires an active interpreter context" and "unsupported numeric operator" are VM
  invariants with no program path. I agree; the extra dead texts are listed in a.12.
- Self-host: the new goldens were not run through `test_selfhost.sh` (not allowed to build). They use only core builtins and no files,
  network or OS text, so they should also hold on Windows and 32-bit; the self-hosted interpreter may phrase errors differently.
- Text formats owned by other areas (json/dump use `floatToRoundtrip`; tensor's missing `sliceByValue`) are only mentioned, not tested.
