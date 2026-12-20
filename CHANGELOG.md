# Changelog

Notable changes per release, newest first. Versions follow [semantic versioning](https://semver.org).

## 2.0.0 (unreleased)

### Breaking

- A nested function can no longer rebind a variable captured from an enclosing function; it is a compile
  error. Mutate a captured container, or return the value.
- The `Any` annotation is gone: omit the annotation to accept any value.
- Every annotation must name a real type or class; an unknown name is a compile error.
- `Complex.is_zero()` is now `iszero()`.
- NaN is rejected as a `Dict` or `Set` key, and `Set` reads (`in`, `contains`, `discard`) throw on an
  unhashable value.
- `Tensor.round()` rounds half away from zero, like the built-in `round()`.
- `copy.copy` and `copy.deepcopy` throw on a value that cannot be copied instead of returning the original.
- `csv`: a quote opens a quoted field only at the start of the field (RFC 4180).
- `itertools.permutations` and `combinations` throw on a negative `r`.
- `tabular`: `Series.astype` throws on an unknown dtype, and `DataFrame(index=...)` checks the index length.
- `int.isprobableprime` uses 40 rounds by default (was 25).

### Language

- Union annotations: `x: [Integer, Float]` and `-> [Integer, None]`, checked at run time.
- `InlineFunction(...)`: a function whose calls are inlined, or the program does not compile.
  `ki --no-inline` turns all inlining off for debugging.
- New warnings: a repeated keyword argument, `var x = x`, and a repeated constant key in a `Dict` literal.

### Library and C++ API

- New: `int.isprimeaks`, `BytesIO.writelines`. `tabular` `Series` and `DataFrame` can be serialized and copied.
- New: `KiritoVM::setInliningEnabled` / `inliningEnabled`, `KiritoDispatcher::setInliningEnabled`.
- Tensor inner loops live in `tensor::kernels`, where a SIMD or GPU backend can replace them.

### Performance

- `map`, `filter`, `zip`, `enumerate` and `iter` over a `List`, `Dict`, `Set`, `String` or `Bytes` take time
  proportional to the input. It was quadratic: enumerating 300,000 items took over a minute.
- Faster arithmetic, method calls, function calls, constant expressions, `String`-keyed lookups, f-strings,
  one-shot regex calls, and tensor elementwise, slice, concatenate and cumulative operations.
- Single-`return` functions are inlined automatically, and `for x in map(...)` / `filter(...)` over a lambda
  compiles to one loop.

### Fixed

- Constants folded at compile time could be freed while still in use under aggressive garbage collection.
- Calling a native function from C++ with too few arguments could read past the argument list.
- `d[p[1:]]` was parsed as `d[1:]`.
- `--no-inline` was ignored inside `parallel` workers.
- `Tensor` `relu`, `sign`, `maximum` and `minimum` propagate NaN.
- HTTP gzip and deflate responses are checked against their checksum.
- `collections.deque` no longer slows down quadratically when popping from alternating ends.
- `copy.deepcopy` keeps shared references and cycles that cross between containers and class instances.
- `textwrap.wrap` collapses runs of spaces.
- Clearer errors from `sys.createprocess`, `DataFrame.describe` and `GroupBy.agg`.
