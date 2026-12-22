# Standard Library

Import a module with `import("name")`; each module loads once per VM. An entry gives the signature, the return
type after `→`, and what it does; an entry without `→` can return any value. `[arg]` marks an optional
argument, `*args` a variable number of them, and `name = value` a default. Functions and methods accept
**keyword arguments**. `inspect(module)` and `inspect(value)` print the same signatures live, except that a
default value in a module written in Kirito, such as `statistics` or `tabular`, shows as `...`.

A failure throws a catchable error unless the entry says otherwise; the
[exceptions reference](exceptions.html) lists the messages.

---

## arg

A small command-line argument parser. Build a `Parser`, declare the arguments, then call `parse` on a List of
Strings, normally the main file's `arglist` (which is empty in an imported module).

- `Parser(description = "") → Parser` — create a parser.

### Parser object

The declaration methods return the parser, so they chain.

- `p.positional(name, help = "") → Parser` — a required positional argument, filled in declaration order.
- `p.option(name, default = None, help = "") → Parser` — a `--name VALUE` option. An Integer or Float
  `default` converts the value to that type (a bad value throws); with any other default the value stays a
  String.
- `p.flag(name, help = "") → Parser` — a boolean `--name` flag: `False` unless present.
- `p.usage() → String` — the generated help text.
- `p.parse(args) → Dict` — parse `args` into a Dict keyed by argument name, or return **`None`** after
  printing `usage()` if `-h` or `--help` is present.

`parse` accepts `--name value`, `--name=value`, and the short forms `-n value` and `-f`, where the letter is
the first letter of a name (flags are matched before options, each in declaration order). After a bare `--`
every token is positional. A token such as `-5` is a positional too, so negative numbers need no `--`. Surplus
positionals are collected under the `"rest"` key, which is always present, so no argument may have that name
(declaring one throws, as does an empty name or a name declared twice). `-h` and `--help` always ask for help,
so a flag or option named `help` throws when declared (a positional may have that name), and so does one
whose name contains `=`, which separates `--name=value`, and a flag or option
whose name starts with `h`, such as `--host`, has no short form. Short forms do not combine (`-n5` and `-xy` are positionals),
and a value attached to a flag is ignored with a warning on standard error (`--loud=0` still sets it).

An unknown option, a missing positional, an option without its value, and a value that cannot be converted
throw.

```kirito
var io = import("io")
var arg = import("arg")

var p = arg.Parser("greet someone")
discard p.positional("name")
discard p.option("count", 1)        # --count N  (parsed as an Integer, because the default is one)
discard p.flag("loud")              # --loud

var opts = p.parse(["Ada", "--loud"])   # normally you pass `arglist` (the real CLI args)
if opts != None:              # None means --help was shown
    var greeting = f"Hello, {opts['name']}!"
    if opts["loud"]:
        greeting = greeting.upper()
    for i in range(opts["count"]):
        io.print(greeting)
```

Run as `ki greet.ki Ada --count 2 --loud` → prints `HELLO, ADA!` twice.

---

## base64

- `encode(data: List | Bytes | String) → String` — Base64-encode `data`: a List of Integers 0–255, a
  [`Bytes`](types.html#bytes), or a String (its UTF-8 bytes). A List element that is not a byte throws.
- `decode(s: String) → List` — decode to a List of byte values; `Bytes(...)` turns it into a `Bytes`. Spaces,
  tabs, CR and LF are ignored (other control characters are invalid) and the `=` padding may be missing. An
  invalid character, a lone trailing character, non-zero leftover bits, and data after the padding throw.
- `urlsafeencode(data: List | Bytes | String) → String` — encode with the URL-safe alphabet (`-` and `_`).
- `urlsafedecode(s: String) → List` — decode either alphabet.

---

## bits

Fixed-width integers that wrap: the module for machine arithmetic, hashing, checksums and binary formats. An
Integer throws when a result leaves its 64-bit range; a `Bits` value never does, because all of its arithmetic
is modulo 2**width.

`Bits(width, signed)` makes a **type**; calling the type makes a **value** of it. The width is any number of bits
from 1 to 65536. An unsigned type `uN` holds 0 to 2**N − 1; a signed type `iN` holds −2**(N−1) to 2**(N−1) − 1
in two's complement.

- `Bits(width: Integer, signed: Bool = False) → BitsType` — `bits.Bits(32)` is u32 (unsigned),
  `bits.Bits(32, signed = True)` is i32. `signed` must be a Bool. Two calls with the same width and signedness
  give equal types.
- `u8 u16 u32 u64 u128` and `i8 i16 i32 i64 i128` — the common types, ready made.
- `bitand(a, b)`, `bitor(a, b)`, `bitxor(a, b)` — bitwise AND, OR and XOR (Kirito has no `& | ^` operators).
- `bitnot(a)` — bitwise NOT. On an Integer that is `-a - 1`.
- `shl(a, n)` — shift `a` left by `n` bits.
- `shr(a, n)` — shift `a` right by `n` bits.
- `rotl(x, n)`, `rotr(x, n)` — rotate a Bits value left or right; `n` is an Integer ≥ 0, taken modulo the
  width (a negative `n` throws `rotl: negative shift count`).
- `popcount(x) → Integer` — the number of 1 bits of a Bits value.
- `clz(x) → Integer`, `ctz(x) → Integer` — the number of leading and of trailing zero bits; both are the width
  for 0.

The six bit functions take two Integers, or a Bits value together with a Bits value of the same type or an
Integer or BigInt in that type's range; the result is of that type. A shift count `n` is an Integer ≥ 0.

- **On Integers** they are exact: `shl` throws `integer overflow` when the result leaves the Integer range
  (`shl(1, 63)`; use `int.BigInt` for a larger exact result, or a Bits type to wrap), and `shr` is arithmetic,
  giving 0 or −1 from 64 bits on.
- **On Bits** they follow the type: `shl` drops the bits shifted out, `shr` is logical for an unsigned and
  arithmetic for a signed type, and a count ≥ the width gives 0 (or −1 for a negative signed `shr`).

### BitsType object

A type `T` is called as `T(value)` or `T(value = v)`. It is immutable and hashable, equal to another type of
the same width and signedness, and `String(T)` is its name.

- `T(value) → Bits` — from an Integer, a BigInt, or a Bits value of type `T`, which must be in range: `u8(300)`
  throws `bits: 300 is out of the range of u8 (0 to 255); use u8.wrap(300)`. A Bool, Float, String or a value
  of another Bits type throws; convert one with `x.cast(T)`.
- `T.wrap(value) → Bits` — an Integer or BigInt reduced modulo 2**width (`u8.wrap(300)` is 44,
  `i8.wrap(255)` is −1).
- `T.frombytes(b: Bytes, order: String = "little") → Bits` — from exactly `T.size` bytes, least significant
  first for `"little"`, most significant first for `"big"`. The unused high bits of the top byte must be 0 for
  an unsigned type and copies of the sign bit for a signed one, else it throws.
- `T.fromhex(s: String) → Bits` — the bit pattern written as 1 to ⌈width/4⌉ hex digits, without a prefix or a
  sign; it must fit in the width. For a signed type the pattern is taken as two's complement
  (`i8.fromhex("ff")` is −1).
- `T.width → Integer`, `T.signed → Bool`, `T.size → Integer` (⌈width/8⌉, the byte count), `T.name → String`
  (`"u8"`, `"i12"`).
- `T.min`, `T.max` — the smallest and largest value, an Integer if it fits, else a BigInt.

### Bits object

- `x.type → BitsType` — the value's type. `type(x)` is `"Bits"`.
- `x.toint() → Integer` — the value; throws if it does not fit in an Integer.
- `x.tobig() → BigInt` — the value as a BigInt.
- `x.cast(t: BitsType) → Bits` — the same bits in type `t`: truncated to a narrower width, extended to a wider
  one with copies of the sign bit if `x` is signed and with zeros if not.
- `x.bit(i: Integer) → Bool` — bit `i`, counted from 0 at the least significant end.
- `x.withbit(i: Integer, on: Bool) → Bits` — a copy with bit `i` set or cleared.
- `x.field(lo: Integer, width: Integer) → Bits` — the `width` bits from bit `lo` upward, as an unsigned value of
  that width; `lo` must be ≥ 0, `width` ≥ 1, and `lo + width` must not exceed `x.type.width`.
- `x.tobytes(order: String = "little") → Bytes` — `T.size` bytes; for a signed type the unused high bits of the
  top byte are copies of the sign bit. `T.frombytes(x.tobytes(o), o) == x`.
- `x.hex() → String` — exactly ⌈width/4⌉ lowercase hex digits of the pattern.
- `x.bin() → String` — exactly `width` binary digits.

**Operators.** `+ - * // % **` and unary `-` take a Bits value of the same type or an Integer or BigInt in its
range on the right, and give a value of the left operand's type, modulo 2**width. Two different Bits types do
not combine (cast one), and a Bool or Float operand throws. `//` and `%` round toward negative infinity on the
values, as for Integer; the signed `min // -1` is `min`, and a zero divisor throws `bits: division by zero`. The
exponent of `**` is an Integer ≥ 0. `/` throws: wrapping arithmetic has no true division.

Ordering `< <= > >=` and `==`, `!=` compare **values** exactly against any Bits type, Integer, BigInt or Float:
`bits.i8(-1) < bits.u8(3)`, and `bits.i8(-1) != bits.u8(255)`. Equal values are one `Dict` or `Set` key:
a Bits value hashes like the equal Integer, BigInt or whole Float, at any size (`bits.u128.max` equals the
Float `2.0 ** 128` only if that is its exact value, and then they are one key). A Bool is not a number here: `bits.u8(1) == True` is `False`. As with BigInt, a Bits value
must be the **left** operand of arithmetic and ordering (`x + 1`, not `1 + x`); `==` and `!=` work either way.

A Bits value is truthy unless it is 0. It is not an index, has no length and is not iterable; `hex()` and
`bin()` of the builtins take Integers only (use the methods). `String(x)` gives the decimal value. Values are
immutable: `copy` and `deepcopy` give an equal value, and `serialize`, `dump` and `parallel` carry values and
types unchanged (`json.stringify` throws, as for BigInt).

**Complexity.** Up to 64 bits a value is one machine word and every operation is O(1). Wider values take
⌈width/64⌉ words: addition, subtraction, bitwise operations, shifts and rotations are linear in the width;
multiplication is quadratic; `**` takes O(log e) multiplications; `//`, `%` and the decimal text are quadratic.

**Byte layout.** The layout of a value is fully described by its width, signedness, `size` and the byte order
given to `tobytes` and `frombytes`; it never depends on the host machine. These two methods are the single
boundary to raw data.

```kirito
var bits = import("bits")
var u32 = bits.u32
var h = u32(2166136261)                       # 32-bit FNV-1a over the bytes of "hi"
for b in Bytes("hi"):
    h = bits.bitxor(h, b) * 16777619          # wraps modulo 2**32
assert h == 1748694682
assert bits.u8(250) + 10 == 4                 # 260 mod 256
assert bits.i8(127) + 1 == -128
assert bits.shr(bits.i8(-128), 3) == -16 and bits.shr(bits.u8(128), 3) == 16
assert bits.rotl(bits.u8(0x81), 1) == 3 and bits.popcount(bits.u64.wrap(-1)) == 64
assert bits.u8(200).cast(bits.i8) == -56 and bits.i8(-1).cast(bits.u16) == 65535
assert bits.u32(0x12345678).tobytes("big") == Bytes([0x12, 0x34, 0x56, 0x78])
assert bits.u128.fromhex("ff" * 16) == bits.u128.max
assert bits.shl(1, 62) == 4611686018427387904  # Integers stay exact; shl(1, 63) throws
```

---

## bisect

Binary search and ordered insertion in a sorted List. The elements are compared with `<` only. A search is
O(log n), an insertion O(n).

- `bisectleft(a, x) → Integer` — the leftmost index at which inserting `x` keeps `a` sorted.
- `bisectright(a, x) → Integer` — the rightmost such index.
- `insortleft(a, x) → None` — insert `x` at the leftmost valid position.
- `insortright(a, x) → None` — insert `x` at the rightmost valid position.
- `bisect(a, x) → Integer` — alias of `bisectright`.
- `insort(a, x) → None` — alias of `insortright`.

---

## collections

- `deque([items]) → deque` — a double-ended queue, optionally filled from an iterable.
- `Counter([items]) → Counter` — a multiset that counts the elements of an iterable.
- `defaultdict(factory) → defaultdict` — a mapping that fills a missing key with `factory()`.

An empty one is falsy, so `while queue:` works. None of them defines `==` by content: two containers are equal
only if they are the same object. There is no ordered dict, because a `Dict` keeps insertion order.

### deque object

`append`, `appendleft`, `pop` and `popleft` take amortized O(1) in any order of use.

- `dq.append(x) → None` — add `x` at the right end.
- `dq.appendleft(x) → None` — add `x` at the left end.
- `dq.pop()` — remove and return the rightmost element; throws on an empty deque.
- `dq.popleft()` — remove and return the leftmost element; throws on an empty deque.
- `dq[i]` — the element at index `i`, O(1); a negative index counts from the right. Read-only.
- `len(dq) → Integer` — the number of elements.

Iterating yields the elements left to right (from a copy made when the loop starts). `in` is not supported.

### Counter object

- `c.add(x) → None` — increment the count of `x`, which must be hashable.
- `c.get(x) → Integer` — the count of `x`, `0` if unseen.
- `c[x] → Integer` — the same as `c.get(x)`.
- `c.items() → List` — `[value, count]` pairs, in first-seen order.
- `c.mostcommon([n]) → List` — `[value, count]` pairs, highest count first, ties in first-seen order. With
  `n`, only the top `n` (`[]` for `n ≤ 0`).

A Counter has no length, is not iterable and does not support `in`: use `c.items()` and `c.get(x)`.

### defaultdict object

- `d[k]` — the value for `k`; if `k` is absent, `factory()` is inserted and returned.
- `d[k] = v` — set the value for `k`.
- `k in d → Bool` — whether `k` is present (does not insert it).
- `d.keys() → List` — all keys.
- `d.values() → List` — all values.
- `d.items() → List` — all `[key, value]` pairs.

A defaultdict has no length and is not iterable: use `d.keys()` or `d.items()`.

---

## complex

Complex numbers and complex matrices (`std::complex<double>`). Wherever a complex argument is expected, an
Integer or Float is accepted too.

### Constructors and constants

- `Complex(re: Number, im = 0) → Complex` — build `re + im·i`; `im` is a number too.
- `of(re: Number, im: Number) → Complex` — the same with both parts required.
- `real(re: Number) → Complex` — `re + 0i`.
- `polar(r: Number, theta: Number) → Complex` — `r·(cos θ + i·sin θ)`.
- `i` — the imaginary unit.
- `zero` — `0+0i`.
- `one` — `1+0i`.

The real constants live in [`math`](#math) only; `real(math.pi)` lifts one to the complex plane.

### Complex object

- `z.re → Float` — the real part (alias `z.real`).
- `z.im → Float` — the imaginary part (alias `z.imag`).
- `z.compare(other, reltol = 1e-9, abstol = 0.0) → Bool` — tolerant comparison, with the tolerances applied
  to magnitudes. Use it for computed values. A negative or NaN tolerance throws, as for a
  [Float](types.html#float).
- `z.conjugate() → Complex` — the complex conjugate.
- `z.modulus() → Float` — the magnitude `|z|` (aliases `z.magnitude()`, `z.abs()`).
- `z.argument() → Float` — the phase angle in radians (aliases `z.arg()`, `z.phase()`).
- `z.norm2() → Float` — the squared magnitude `|z|²`.
- `z.iszero() → Bool` — whether the magnitude is below `1e-10` (a tolerant check, unlike `==`).

`String(z)` is `re±imi`, each part printed as `String(Float)` prints it, sign of a zero included:
`String(complex.of(1, -0.0))` is `"1.0-0.0i"`, matching `z.im`, which is `-0.0`.

Operators: `z1 + z2`, `z1 - z2`, `z1 * z2`, `z1 / z2`, `z1 ** z2` and `-z`. A `Complex` must be the **left**
operand when mixed with a number (`z + 2`, not `2 + z`). Division by zero throws. Division is Kirito's own
(Smith's method with scaling), the same on every platform: the quotient of finite operands is never NaN and is
within a few units in the last place of the exact one, measured on the larger part, so
`Complex(1, 2) / Complex(1e-308, 0)` is `1e+308+infi`. Complex tensors and matrices divide the same way. A whole
real exponent of at
most 100 in size multiplies by repeated squaring (the reciprocal for a negative one), as Python does, so
`complex.i ** 2 == -1` exactly; other exponents use `exp(w · log z)`. `==` is exact and works in
either order, so `Complex(2, 0) == 2`; NaN equals nothing. The ordering operators throw, and a `Complex` is
unhashable. A `Complex` is immutable.

### Module functions

- `modulus(z) → Float` — the magnitude `|z|` (alias `abs`).
- `phase(z) → Float` — the phase angle in radians (alias `argument`).
- `norm2(z) → Float` — the squared magnitude `|z|²`.
- `conjugate(z) → Complex` — the complex conjugate.
- `exp(z) → Complex`
- `log(z) → Complex` — natural logarithm, principal branch.
- `log10(z) → Complex`
- `sqrt(z) → Complex` — principal square root.
- `cbrt(z) → Complex` — principal cube root; that of a zero is `0+0i`, whatever the signs of its parts.
- `pow(z, w) → Complex` — `z` to the power `w`; `pow(0, 0)` is `1`.
- `sin(z) → Complex`
- `cos(z) → Complex`
- `tan(z) → Complex`
- `asin(z) → Complex`
- `acos(z) → Complex`
- `atan(z) → Complex`
- `sinh(z) → Complex`
- `cosh(z) → Complex`
- `tanh(z) → Complex`
- `asinh(z) → Complex`
- `acosh(z) → Complex`
- `atanh(z) → Complex`

They are defined on the whole complex plane (`sqrt(-1)` is `i`, `log(-1)` is `iπ`) except at true
singularities, which throw: `log(0)`, `log10(0)`, `atan(±i)`, `atanh(±1)`, and zero raised to a negative or
non-real power.

### Complex matrices

- `Matrix(rows: List) → ComplexMatrix` — build from a nested List of numbers and `Complex` values (the rows
  must have equal length).
- `zeros(rows: Integer, cols: Integer) → ComplexMatrix` — a zero matrix.
- `ones(rows: Integer, cols: Integer) → ComplexMatrix` — a matrix of `1+0i`.
- `identity(n: Integer) → ComplexMatrix` — the n×n identity.
- `vector(values: List) → ComplexMatrix` — a 1×n row vector.

A matrix holds at most 16,777,216 (2²⁴) elements.

#### ComplexMatrix object

- `m[i, j] → Complex` — element access; `m[i, j] = v` assigns.
- `m[i] → List` — a copy of row `i`.
- `m.get(row, col) → Complex` — the same as `m[row, col]`.
- `m.set(row, col, value) → None` — the same as `m[row, col] = value`.
- `m.row(i) → List` — the same as `m[i]`.
- `m.rows() → Integer` — the number of rows.
- `m.cols() → Integer` — the number of columns.
- `m.shape() → List` — `[rows, cols]`.
- `m.compare(other, reltol = 1e-9, abstol = 0.0) → Bool` — tolerant equality for computed matrices. A
  negative or NaN tolerance throws, also when the shapes differ.
- `m.transpose() → ComplexMatrix` — the transpose.
- `m.conjugate() → ComplexMatrix` — element-wise conjugate.
- `m.hermitian() → ComplexMatrix` — the conjugate transpose (alias `m.conjugatetranspose()`).
- `m.determinant() → Complex` — the product of the pivots of Gaussian elimination, O(n³); `0` only when a pivot
  is exactly zero.
- `m.inverse() → ComplexMatrix` — by Gaussian elimination, O(n³); throws if singular.
- `m.trace() → Complex` — the sum of the diagonal.
- `m.apply(fn) → ComplexMatrix` — a new matrix with `fn` applied to each element.
- `m.norm() → Float` — the Euclidean 2-norm `sqrt(Σ |zᵢ|²)`, finite whenever the true norm is (see
  [`matrix`](#matrix-object)).
- `u.dot(v) → Complex` — the Hermitian inner product `Σ conj(uᵢ)·vᵢ` of two equal-length vectors.
- `u.cross(v) → ComplexMatrix` — the cross product of two 3-element vectors.

Operators: `m + n`, `m - n`, and `m * n`, where `n` is a matrix (matrix product) or a scalar on the right.
`==` is exact. Indices are not negative: `m[-1]` throws. `determinant`, `inverse` and `trace` throw on a
non-square matrix. A vector is a matrix with one dimension equal to 1. The determinant and singularity are decided
as for [`matrix`](#matrix).

---

## copy

- `copy(obj)` — a copy of `obj`: shallow for a `List`, `Dict` or `Set` (a new container with the same
  elements), deep for everything else.
- `deepcopy(obj)` — a deep copy. Shared references and cycles are reproduced exactly, and nothing mutable is
  shared with the original.

An immutable scalar (`None`, `Bool`, `Integer`, `Float`, `String`, `Bytes`) is returned as is. A class
instance or a native value (`Matrix`, `Tensor`, `DateTime`, ...) is copied through [`serialize`](#serialize),
so the copy is always deep and follows `_getstate_`/`_setstate_` if the class defines them.

A value that cannot be serialized (an open file, a socket, a compiled regex, a range, a native function)
throws `cannot copy an unserializable value: …`; the original is never handed back as a copy.

A graph of containers and scalars of any depth can be deep-copied; a graph that contains an instance or a
native value is limited to the nesting depth of `serialize`.

---

## crypto

AES-GCM authenticated encryption, RSA and EC signatures, RSA encryption, and X.509 certificate parsing, built
on **OpenSSL**. The functions work only in a build with TLS (`-DKIRITO_ENABLE_TLS=ON`, as in every preset
except `asan-notls`, and in the released binaries); in any other build they throw
`… requires building with KIRITO_ENABLE_TLS (OpenSSL)`. Digests, HMAC, PBKDF2 and secure random bytes need no
OpenSSL: see [`hash`](#hash) and [`random`](#random).

- `enabled → Bool` — whether this build has OpenSSL.
- `aesencrypt(key, plaintext, iv, aad = None) → Dict` — AES-GCM encryption, returning
  `{"ciphertext": Bytes, "tag": Bytes}` (the tag has 16 bytes). `key` has 16, 24 or 32 bytes
  (AES-128/192/256). `iv` must not be empty; 12 bytes is standard. **Never reuse an iv with the same key.**
  `aad` is authenticated but not encrypted.
- `aesdecrypt(key, ciphertext, iv, tag, aad = None) → Bytes` — decrypt and verify. Throws
  `authentication failed` if anything does not match; it never returns unauthenticated plaintext.
- `rsagenerate(bits: Integer = 2048) → Dict` — a new key pair `{"private": String, "public": String}` in PEM
  format. `bits` is between 512 and 16384; use at least 2048.
- `rsasign(privatepem: String, message, algo: String = "sha256") → Bytes` — a PKCS#1 v1.5 signature.
- `rsaverify(publicpem: String, message, signature, algo: String = "sha256") → Bool` — whether the signature
  is valid.
- `rsaencrypt(publicpem: String, data) → Bytes` — RSA-OAEP (SHA-256). The payload is limited to the key size
  minus 66 bytes (190 bytes for a 2048-bit key): for more, encrypt with AES-GCM and wrap the AES key.
- `rsadecrypt(privatepem: String, data) → Bytes` — the inverse; throws if the key does not match.
- `ecgenerate(curve: String = "prime256v1") → Dict` — an EC key pair, as `rsagenerate` returns it. `curve` is
  an OpenSSL curve name, such as `secp384r1` or `secp521r1`.
- `ecsign(privatepem: String, message, algo: String = "sha256") → Bytes` — an ECDSA signature.
- `ecverify(publicpem: String, message, signature, algo: String = "sha256") → Bool` — whether the signature
  is valid.
- `x509parse(pem: String) → Dict` — parse a certificate into `subject`, `issuer` (`"/CN=…/O=…"`), `serial`
  (uppercase hexadecimal), `notbefore`, `notafter` (`"Dec 20 16:27:32 2026 GMT"`), all Strings, and `sans`, a
  List of the DNS names. It does not verify the certificate.

Every argument without a type above is byte data: a **String** (its UTF-8 bytes) or a
**[`Bytes`](types.html#bytes)**. Keys and certificates are PEM Strings. `algo` is `"sha1"`, `"sha256"`,
`"sha384"` or `"sha512"`; do not use SHA-1 for new signatures. The RSA functions throw on an EC key and the EC
functions on an RSA key. An invalid or malformed signature makes the verify functions return `False`. A PEM that
is encrypted with a pass phrase is refused.

<!--norun (requires an HTTPS/TLS build for OpenSSL)-->
```kirito
var crypto = import("crypto")
var random = import("random")
if crypto.enabled:
    var key = random.randombytes(32)      # AES-256 key
    var iv = random.randombytes(12)
    var sealed = crypto.aesencrypt(key, "secret", iv)
    var plain = crypto.aesdecrypt(key, sealed["ciphertext"], iv, sealed["tag"])
    # sign & verify
    var k = crypto.rsagenerate(2048)
    var sig = crypto.rsasign(k["private"], "message")
    assert crypto.rsaverify(k["public"], "message", sig)
```

---

## csv

Comma-separated text with RFC 4180 quoting. For data analysis, see [`tabular`](#tabular), which builds on
this.

- `parse(text: String, skipblank: Bool = False) → List` — the rows, each a List of String fields. With
  `skipblank` a line with nothing on it gives no row; a line holding `""` is still the row `[""]`.
- `parserow(line: String) → List` — the fields of one row; a newline outside quotes is ordinary data here.
- `format(rows) → String` — rows joined with `\n`, without a trailing newline. A row is any iterable of
  fields, as for `formatrow`. A row of one empty field is
  written as `""`, so `parse` returns the same rows, also with `skipblank`. CSV has no spelling for a row
  without fields: `[]` is written as an empty line, which `parse` reads as `[""]` (and skips with
  `skipblank`).
- `formatrow(fields) → String` — one row, from any iterable of fields except a String or Bytes. A field that
  contains a comma, a quote or a line break is quoted.

A quote opens a quoted field only at the start of the field; elsewhere it is ordinary data (`a"b` is the field
`a"b`). Inside quotes, `""` is a quote and line breaks are kept. Outside quotes `parse` ends a row at `\n` and
drops every `\r`. An unterminated quote runs to the end of the text without an error. An empty line is a row
with one empty field, and a trailing newline adds no row. Rows may differ in length, and spaces are kept.

Fields that are not Strings are written as `String(x)`, except that a Float is written with all its digits, so
it reads back exactly. `None` becomes the text `None`.

---

## dump

Compact **binary** serialization: the same values and rules as [`serialize`](#serialize), which describes
them, in another format. The two formats are not interchangeable.

**Never load a blob from an untrusted source**: it can run code. See
[the security note](#security-never-load-a-blob-you-do-not-trust).

- `dumps(value) → Bytes` — serialize to a binary blob.
- `loads(data)` — reconstruct the value from the `Bytes` of `dumps`. Do not convert the blob to text in
  between. Blobs written by earlier versions (format 1) load too.
- `save(value, path: String) → None` — write `dumps(value)` to a file.
- `load(path: String)` — read a file written by `save`.

---

## enum

- `Enum(names) → Enum` — build an enumeration from an iterable of names, numbered from 0 in order. A duplicate
  name throws.

### Enum object

- `e.get(name) → Integer` — the value of a member; throws on an unknown name.
- `e[name] → Integer` — the same as `e.get(name)`.
- `e.nameof(value) → String` — the name for a value; throws on an unknown value.
- `e.names() → List` — all names, in definition order.
- `e.values() → List` — all values, in definition order.
- `name in e → Bool` — membership test.

An Enum has no length and is not iterable: use `e.names()` or `e.values()`.

---

## functools

- `reduce(func, iterable[, initial])` — fold the two-argument `func` over the iterable from left to right.
  Without `initial` the first element is the starting value, and an empty iterable throws. An explicit
  `initial = None` counts as a starting value.
- `partial(func, bound: List) → Function` — bind leading arguments. Kirito has no argument spreading, so the
  result takes **one List** of the remaining arguments and calls `func` with **one List** holding all of them.
  `bound` is copied.
- `cache(func) → Function` — memoize a function of one argument, which must be hashable. The cache has no size
  limit.

---

## gzip

The gzip container (RFC 1952): `.gz` files and HTTP `Content-Encoding: gzip`. For bare zlib and DEFLATE
streams see [`zlib`](#zlib). Each function takes a **String (its UTF-8 bytes) or a [`Bytes`](types.html#bytes)**
and returns **Bytes**; `.decode()` turns decompressed text back into a String.

- `compress(data) → Bytes` — compress to a `.gz` stream (alias `gzip`). No file name or time is
  stored, so the output depends only on the data.
- `decompress(data) → Bytes` — decompress and verify the CRC-32 and the length (alias `gunzip`).
  Concatenated members (`cat a.gz b.gz`) are joined. Throws on a corrupt stream, on trailing data, and if the
  members together decompress to more than 256 MiB.

<!--norun (requires network access and an HTTPS/TLS build)-->
```kirito
var net = import("net")
var gzip = import("gzip")
var resp = net.get("https://example.com/data.csv.gz")
var csv = gzip.decompress(resp.content).decode("utf-8")   # raw bytes -> text
```

---

## hash

Digests and checksums of byte data, and the logical hash of a value. `data`, `key`, `msg`, `password` and
`salt` are each a **String** (its UTF-8 bytes) or a [`Bytes`](types.html#bytes). No OpenSSL is needed.

- `md5(data) → String` — MD5, as lowercase hex.
- `sha1(data) → String` — SHA-1, as lowercase hex.
- `sha256(data) → String` — SHA-256, as lowercase hex.
- `sha384(data) → String` — SHA-384, as lowercase hex.
- `sha512(data) → String` — SHA-512, as lowercase hex.
- `hmac(key, msg, algo: String = "sha256") → String` — keyed message authentication code (RFC 2104), as
  lowercase hex. `algo` is one of the five digests above.
- `pbkdf2(password, salt, iterations: Integer, dklen: Integer = 32, algo: String = "sha256") → Bytes` — derive
  a key from a password (PBKDF2-HMAC, RFC 8018). Use it to store passwords. `iterations` is 1 to 2³²−1,
  `dklen` the output length, 1 to 1,048,576 bytes.
- `comparedigest(a, b) → Bool` — equality in time that does not depend on where the first difference is. Use
  it, not `==`, to check a MAC or a stored digest. Different lengths compare unequal.
- `adler32(data) → Integer` — the Adler-32 checksum of zlib.
- `crc32(data) → Integer` — the CRC-32 (IEEE) checksum of gzip and PNG.
- `crc64(data) → Integer` — the CRC-64/XZ checksum as a signed Integer, so it can be negative.
- `hash(value) → Integer` — the logical hash of a hashable value.

MD5 and SHA-1 are broken for security purposes; use them only for compatibility.

`hash(value)` accepts every hashable value: `None`, `Bool`, `Integer`, `Float`, `String`, `Bytes`, `BigInt`,
`DateTime`, a [`bits`](#bits) value and type (a Bits value hashes as its Integer), `...`, and an instance
whose class defines [`_hash_`](types.html#hashability-set-dict-keys), where it is the way to combine attribute
hashes (`return hash.hash(self.email)`). Anything else throws `unhashable type '<name>'`. Equal values have
equal hashes (`1`, `1.0` and `True`), and an Integer hashes to itself. The result is the same in every run, on
every platform (32- and 64-bit, Linux and Windows) and with every compiler, so it may be stored. It is not a
cryptographic digest: collisions are easy to construct.

A `Dict` or `Set` does not use this value to place its keys. It mixes in a random per-VM seed, so an attacker
who chooses the keys cannot make them collide. The seed never affects program output. The `KIRITO_HASH_SEED`
environment variable of [`ki`](getting-started.html#running) fixes it for debugging.

---

## heapq

A min-heap kept in an ordinary List. The elements are compared with `<`.

- `heapify(items) → List` — a **new** heap-ordered List, in O(n); `items` is not changed.
- `heappush(heap, item) → None` — push onto `heap` in place, O(log n).
- `heappop(heap)` — remove and return the smallest element, O(log n); throws on an empty heap.
- `heapreplace(heap, item)` — remove and return the smallest element, then push `item`; throws on an empty
  heap.
- `merge(lists) → List` — merge a List of sorted Lists into one, in O(N log k) for N elements in k Lists.
  Equal elements keep the order of their Lists. The elements must support `==` as well.
- `nlargest(n, items) → List` — the `n` largest elements, largest first (`[]` for `n ≤ 0`).
- `nsmallest(n, items) → List` — the `n` smallest elements, smallest first (`[]` for `n ≤ 0`).

`nlargest` and `nsmallest` sort `items`, and keep equal elements in their order there.

---

## int

Arbitrary-precision integers: the `BigInt` type, exact integer functions, and primality tests.

Every argument of these functions, except `fromstring`, `bits`, `rounds` and `maxdegree`, is a `BigInt`, an
Integer or a Bool; a Float throws. A result that would need more than about 10 million decimal digits throws.

Cost, for numbers of n digits: addition, subtraction and comparison are linear; multiplication, division,
`String(n)` and parsing text in a base that is not a power of two are quadratic (a million decimal digits take
about two seconds to parse); text in base 2, 4, 8, 16 or 32 parses in linear time; `**` takes O(log e)
multiplications of the odd part of the base, and a power of two (`int.big(2) ** n`) is linear.

- `BigInt(value) → BigInt` — from an Integer, another BigInt, or a String: decimal, or with a `0x`/`0o`/`0b`
  prefix, with an optional sign and surrounding spaces (alias `big`).
- `fromstring(s: String, base: Integer = 10) → BigInt` — parse in base 2 to 36, without a prefix; a leading
  `-` or `+` sign is allowed (`fromstring("-ff", 16)` is −255).
- `gcd(a, b) → BigInt` — greatest common divisor, never negative.
- `lcm(a, b) → BigInt` — least common multiple, never negative.
- `factorial(n) → BigInt` — `n!`. This and the next two are the unbounded versions of the `math` functions.
- `comb(n, k) → BigInt` — combinations; `0` for `k > n`. `n` may be of any size (`comb(2 ** 64, 2)`).
- `perm(n, k) → BigInt` — permutations of `k` out of `n`; `0` for `k > n`. Both arguments are required, and
  `n` may be of any size. `factorial`, `comb` and `perm` throw at once, before computing, when the result is
  certain to pass the size limit.
- `isqrt(n) → BigInt` — the integer square root, `⌊√n⌋`; throws on a negative `n`.
- `abs(n) → BigInt` — the absolute value.
- `pow(base, exp) → BigInt` — an exact power; `exp` must be ≥ 0.
- `modpow(base, exp, mod) → BigInt` — `base**exp % mod` without the huge intermediate power; `exp` must not be
  negative. The result has the sign of `mod`.
- `modinv(a, m) → BigInt` — the inverse of `a` modulo `m` ≥ 2; throws if `a` and `m` are not coprime.
- `isprime(n) → Bool` — exact, by trial division in O(√n): instant for small numbers, about a second for a
  61-bit prime, impractical for a prime of more than about 70 bits.
- `isprimeaks(n, maxdegree: Integer = 1048576) → Bool` — exact, by the AKS algorithm. It runs in polynomial
  time, but in practice it is **much slower than `isprime`** (a seven-digit prime takes seconds) and exists to
  demonstrate the algorithm. `maxdegree` bounds its memory use: if the ring degree would exceed it, the call
  throws.
- `isprobableprime(n, rounds: Integer = 40) → Bool` — Miller-Rabin with random bases: fast for numbers of
  thousands of bits. A composite passes with a probability below `4^-rounds`; a prime always passes. This is
  the one to use for large numbers.
- `randomprime(bits: Integer, rounds: Integer = 25) → BigInt` — a random probable prime of exactly `bits` bits
  (2 to 65536), tested with `rounds` rounds.
- `zero` — the BigInt 0.
- `one` — the BigInt 1.

`isprobableprime` and `randomprime` use the operating system's cryptographic random source and throw if it is
not available ([`random.hasentropy`](#random) tells). No number below 2 is prime.

### BigInt object

- `n.modpow(exponent, modulus) → BigInt` — as the module function.
- `n.isprime() → Bool` — as the module function.
- `n.isprimeaks(maxdegree = 1048576) → Bool` — as the module function.
- `n.isprobableprime(rounds = 40) → Bool` — as the module function.
- `n.bitlength() → Integer` — the number of bits of the absolute value (`0` for zero).
- `n.toint() → Integer` — convert to a native Integer; throws if it does not fit. `Integer(n)` and `Float(n)`
  do not accept a BigInt: use `n.toint()`, or `n / 1` for the nearest Float.

Operators: `+ - * // % / **`, `-n`, and comparisons, with a BigInt or an Integer on the right (a Bool or a
Float there throws: `type 'BigInt' does not support the binary operator '+' with 'Bool'`). The BigInt must
be the **left** operand (`int.big(2) + 3`, not `3 + int.big(2)`), except for `==` and `!=`. `//` and `%` round
toward negative infinity, as for Integer. `/` and a negative exponent give a Float, correctly rounded, which
is `inf` if it is too large and `0.0` or `-0.0` if it is too small (`int.big(0) / -1` is `-0.0`, as for
Integer). A BigInt equals and hashes like the same Integer, and like a Float of exactly the same value, also
beyond the Integer range (`int.pow(10, 20) == 1e20`), so they are interchangeable as `Dict` and `Set` keys. A
Bool is not a number: `int.big(1) == True` is `False`, as `1 == True` is. A BigInt is not accepted as an index. `String(n)` gives the decimal digits.

```kirito
var int = import("int")
assert String(int.factorial(30)) == "265252859812191058636308480000000"
assert int.pow(2, 128) == int.fromstring("340282366920938463463374607431768211456")
assert int.BigInt(10) / int.BigInt(4) == 2.5           # true division -> Float
assert int.BigInt(10) // int.BigInt(4) == int.BigInt(2)  # floor division -> BigInt
assert int.gcd(int.factorial(20), int.factorial(15)) == int.factorial(15)
assert int.isprime(97) and not int.isprime(561)      # 561 is a Carmichael number
assert int.BigInt(4).modpow(13, 497) == 445
```

---

## io

Console I/O, files and in-memory buffers. Path and filesystem operations live in [`path`](#path).

### Console

A write that fails, for example because the disk is full, throws `write failed: <target>: <reason>`, the reason
as the system gives it (`write failed: /dev/full: No space left on device`). The functions act on
whatever `io.stdout`, `io.stderr` and `io.stdin` hold. `setstdout`, `setstderr` and `setstdin` replace them with
a File, a BytesIO, or any object with the methods that are needed (`write` for output, `readline` and `read` for
input); like every module member they cannot be assigned (`io.stdout = f` throws). The `stream =` keyword
redirects a single call.

- `print(*args, stream = io.stdout) → None` — write `String(x)` of each argument, separated by spaces, then a
  newline, and flush. A Bytes argument is written as its text (`b'…'`); raw bytes go through a stream's
  `write`, as in `io.stdout.write(b)`.
- `eprint(*args, stream = io.stderr) → None` — the same, to `stderr`.
- `write(*args, stream = io.stdout) → None` — write `String(x)` of each argument without separator or newline,
  and without flushing.
- `input([prompt], stream = io.stdin) → String` — write `prompt` to `io.stdout` if given, then read one line,
  returned without its newline. At the end of the input it returns `""`, like an empty line; iterate over
  `io.stdin` to tell the two apart.
- `read([n], stream = io.stdin) → String` — read up to `n` characters, or everything if `n` is omitted,
  `None` or negative.
- `stdout` — the current output stream.
- `stderr` — the current error stream.
- `stdin` — the current input stream.
- `originalstdout`, `originalstderr`, `originalstdin` — the original streams, for restoring them.
- `setstdout(stream) → stream`, `setstderr(stream) → stream`, `setstdin(stream) → stream` — make `stream` the
  current stream of that name and return the one it replaces, so `var old = io.setstdout(f)` … `discard
  io.setstdout(old)` restores it. A stream without the methods that are needed fails where it is used, as with
  `stream =`.

The original streams have the methods `write(data)`, `read([size])`, `readbytes([size])`, `readline()`,
`flush()` and `close()`, which does nothing. Writing to `stdin` or reading from an output stream throws.
Iterating over `io.stdin` yields its lines as they arrive. On Windows a `\r` at the end of a line of standard
input is removed.

- `write(data: String | Bytes) → None` — write the text, or the bytes as they are: Bytes are how a program
  writes binary data to `stdout` or `stderr`.
- `read([size]) → String` — up to `size` characters, or the rest (`size` omitted, `None` or negative);
  `readline()` one line, without its newline.
- `readbytes([size]) → Bytes` — up to `size` bytes, or the rest, whatever they are: how a program reads binary
  standard input. Text and byte reads take from the same input, in order.

Text read from standard input must be UTF-8: a line or read holding other bytes throws `'utf-8' codec can't
decode stdin at byte <n>: invalid UTF-8 byte sequence`, where `<n>` counts every byte read from standard input
so far; the line is consumed, and the next read goes on after it.

### Files and buffers

- `open(path: String, mode: String = "r") → File` — open a file; throws with the system's reason if that fails, also for a directory. Best used as a context
  manager, which closes the file: `with io.open(p) as f:`.
- `BytesIO(initial: String | Bytes = "") → BytesIO` — an in-memory buffer, usable wherever a stream is expected,
  holding the UTF-8 bytes of a String or the bytes of a Bytes as they are.

| Mode | Meaning |
|---|---|
| `"r"` | read; the file must exist |
| `"w"` | write; an existing file is emptied |
| `"a"` | write at the end; the file is created if needed, and the position starts at its end |
| `"r+"` | read and write; the file must exist |

A final `b` (`"rb"`, `"wb"`, `"ab"`, `"r+b"`) selects **binary** mode, in which reading returns
[`Bytes`](types.html#bytes) instead of Strings. Any other mode throws.

Both modes transfer bytes unchanged on every platform: there is no newline translation, so a line of a Windows
text file keeps its `\r`. A text-mode read returns Strings, which hold UTF-8, so what it reads must be UTF-8:
other bytes throw `'utf-8' codec can't decode file '<path>' at byte <n>: invalid UTF-8 byte sequence`, where
`<n>` counts from the start of the file. Read such a file in binary mode and `decode` it. A text-mode
`read(size)` counts **characters**, so it never ends inside one; in binary mode it counts bytes. Positions
(`seek`, `tell`) count **bytes** in both modes, so `tell()` after reading `"é"` has moved by 2, and a `seek` to
a byte inside a character makes the next text read throw at that byte.

### File object

Every `read` and `readbytes`, of a File, a BytesIO or a standard stream, reads the rest when `size` is omitted,
`None` or negative. Reading from a file not opened for reading, writing to one not opened for writing, and any
operation but `close` on a closed file throw. Iterating yields the remaining lines one at a time, without their
newlines.

- `f.read([size]) → String | Bytes` — read up to `size` characters (text mode) or bytes (binary mode), or the
  rest of the file.
- `f.readbytes([size]) → Bytes` — read up to `size` bytes, or the rest, as Bytes in either mode.
- `f.readline() → String | Bytes` — read one line, without its newline. At the end of the file it returns
  `""`, like an empty line; iterate to tell the two apart.
- `f.readlines() → List` — all remaining lines.
- `f.write(data: String | Bytes) → None` — write at the current position (always at the end in mode `"a"`).
- `f.writelines(lines) → None` — write each String or Bytes of an iterable. No newlines are added.
- `f.seek(offset: Integer, whence: Integer = 0) → Integer` — move the position and return it. `whence` is `0`
  (from the start), `1` (from the current position) or `2` (from the end). A position before the start throws.
- `f.tell() → Integer` — the current position; in mode `"a"`, after a write, the end of the file.
- `f.flush() → None` — hand buffered output to the operating system.
- `f.close() → None` — close the file; closing it again does nothing. Leaving a `with` block closes it, and so
  does garbage collection. Windows refuses to remove or rename a file (or a directory holding one) while it is
  open, so close a file before `path.remove` or `path.rmtree` reaches it.

Written data is buffered, so a full disk may show only in a later `write`, in `flush`, or in `close`: each of
them throws `write failed: <path>: <reason>`. Data still buffered when the program ends is written then; if that fails,
the error is printed to `stderr` and the exit code is `1`. A file the program never closed may instead be closed by
the garbage collector, at a time nobody can predict; if writing its data fails then, nothing can throw, so one line
goes to `stderr` — `kirito: warning: data written to '<path>' was lost when the unclosed file was collected:
<reason>` — and the program goes on. Close files yourself, best with `with`.

### BytesIO object

Holds up to 256 MiB, as bytes. `read`, `readline` and `getvalue` return Strings, so what they return must be
UTF-8: other bytes throw `'utf-8' codec can't decode BytesIO at byte <n>: invalid UTF-8 byte sequence`, `<n>`
counting from the start of the buffer (a read that throws has moved the cursor past what it read). `readbytes`
returns any bytes. `len(b)` is the size of the buffer. It is not iterable.

- `b.write(data: String | Bytes) → Integer` — write at the cursor, overwriting and extending; returns the byte
  count.
- `b.writelines(lines) → None` — write each String or Bytes of an iterable.
- `b.read([size]) → String` — read up to `size` characters from the cursor, or the rest.
- `b.readbytes([size]) → Bytes` — read up to `size` bytes from the cursor, or the rest.
- `b.readline() → String` — read one line, without its newline (`""` at the end).
- `b.getvalue() → String` — the whole content, wherever the cursor is.
- `b.seek(offset: Integer, whence: Integer = 0) → Integer` — move the cursor and return its position. A
  position before the start becomes `0` (a File throws). Writing after a position past the end fills the gap
  with zero bytes.
- `b.tell() → Integer` — the cursor position, in bytes.
- `b.size() → Integer` — the same as `len(b)`.
- `b.truncate() → Integer` — cut the buffer at the cursor, or extend it with zero bytes; returns the new size.
- `b.flush() → None` — does nothing.
- `b.close() → None` — does nothing: the buffer stays usable, also after a `with` block.

A new buffer has its cursor at the start, also when it has initial content: `b.seek(0, 2)` moves it to the
end.

---

## itertools

Every function returns a List and consumes its inputs at once; nothing here is lazy. A list-of-iterables
argument is a single List, because Kirito has no argument spreading: `chain([[1, 2], [3, 4]])`.

- `count(start = 0, step = 1, stop = None) → List` — `start`, `start + step`, ... up to but excluding `stop`,
  which is required in practice: leaving it out throws. Note that `step` comes before `stop`, unlike in
  `range`. A `step` of 0 throws, and so does a Float `step` too small to change the running value, and a NaN
  `start`, `step` or `stop` (`itertools.count: step must not be NaN`).
- `repeat(value, times: Integer) → List` — `value` repeated `times` times.
- `cycle(iterable, times: Integer) → List` — the elements of the iterable, `times` times over. A pass that
  yields nothing ends it, so a one-shot source (an object whose `_iter_` returns itself) gives its elements once.
- `chain(lists) → List` — the elements of a list-of-iterables, one after another.
- `islice(iterable, start, stop, step = 1) → List` — the elements at positions `start`, `start + step`, ...
  before `stop`. Nothing after position `stop - 1` is drawn from the iterable, so a one-shot iterator can be
  read piece by piece. A negative `start` or `stop` and a `step` below 1 throw.
- `accumulate(iterable, func = None) → List` — running sums, or running results of the two-argument `func`.
- `product(lists) → List` — the Cartesian product of a list-of-iterables; `product([])` is `[[]]`. Each
  iterable is read once, so a lazy or one-shot one works too.
- `permutations(items, r = None) → List` — the orderings of `r` elements (all by default).
- `combinations(items, r) → List` — the selections of `r` elements.
- `takewhile(pred, iterable) → List` — the leading elements for which `pred` holds.
- `dropwhile(pred, iterable) → List` — the rest after that leading run.
- `filterfalse(pred, iterable) → List` — the elements for which `pred` does not hold.
- `compress(data, selectors) → List` — the elements of `data` whose selector is truthy; it stops mattering
  where `selectors`, an indexable sequence, ends.
- `starmap(func, argtuples) → List` — call `func` once per element, passing the element (usually a List of
  arguments) as **one** argument.
- `pairwise(iterable) → List` — overlapping pairs: `[a, b]`, `[b, c]`, ...
- `ziplongest(lists, fillvalue = None) → List` — zip sequences, padding the shorter ones.
- `groupby(iterable, key = None) → List` — `[key, elements]` for each run of **consecutive** elements with
  equal keys. Sort first to group all equal keys.

`permutations` and `combinations` give their results as Lists in lexicographic order of position and need an
indexable sequence (not a Set). They return `[]` if `r` exceeds the length and throw if it is negative.

`count`, `repeat`, `cycle`, `product`, `permutations` and `combinations` throw if the result would have more
than 10,000,000 elements, before building it (`cycle` after its first pass). The one exception is `cycle` over
an object of a user class: its `_iter_` may yield other elements on each pass, so the size is known only by
counting, and it throws when the 10,000,000th element is reached.

---

## json

- `parse(text: String)` — parse JSON text: objects become Dicts, arrays Lists. Throws `JSON parse error: … at
  byte <n>` on malformed input, `<n>` counting the bytes of the UTF-8 text from 0 (alias `loads`).
- `stringify(value, indent: Integer = 0) → String` — serialize a value. Compact by default and with an
  `indent` of 0; an `indent` of 1 to 100 spaces pretty-prints, and a negative one throws (alias `dumps`).

`stringify` accepts `None`, `Bool`, `Integer`, `Float`, `String`, `List` and `Dict`. Anything else, such as a
`Set`, `Bytes`, `BigInt` or a class instance, throws `cannot serialize '<Type>' to JSON`, and so does a cyclic
structure. Dict keys that are not Strings are written as their text (`{1: "a", None: "b"}` →
`{"1": "a", "null": "b"}`) and read back as Strings; two keys with the same text (`{1: "a", "1": "b"}`) throw.
Characters outside ASCII are written as they are.

Floats round-trip exactly. Non-finite Floats are written as `NaN`, `Infinity` and `-Infinity`, and `parse`
reads them back; this is an extension that other JSON readers may reject.

`parse` is lenient in a few places: a leading zero (`012` → `12`), a missing fraction or exponent (`1.` and
`1e` → `1.0`) and raw control characters in a String are accepted. A missing integer part is not: `.5` and
`-.5` throw (`unexpected character '.' at byte 0`, `invalid number at byte 0`). The last of duplicate keys wins. An
unpaired `\u` surrogate becomes `U+FFFD`. An integer beyond 64 bits becomes a Float. Both functions throw on
nesting deeper than 1000 levels.

For snapshots that keep types, shared references and cycles, see [`serialize`](#serialize).

---

## math

Functions on real numbers. An argument is an Integer or a Float; a Bool throws (`sqrt x expected a number, got
'Bool'`). An Integer is converted to Float first, so beyond ±2⁵³ it may lose precision, except in `floor`,
`ceil` and the Integer functions.

An argument outside the domain of a function throws a `math domain error`: `sqrt(-1)`, `log(0)`, `asin(2)`,
`acosh(0)`, `atanh(1)`, `gamma(0)`, `fmod(1, 0)` and the like (`pow` throws the errors of `**`). NaN passes
through unchanged, and a result that is too large becomes `inf` (`exp(1000)`). `sin`, `cos` and `tan` of an
infinity return NaN. The transcendental functions (here and in [`complex`](#complex)) follow the platform's C
math library, which can differ in the last digits and, more, for huge arguments, near overflow and underflow,
and near branch points: `sin(1e16)` is wrong after the fifth digit in the Windows builds (MinGW's library),
whose `gamma(200)` is NaN rather than `inf`. Everything Kirito computes itself is the same everywhere: domain
errors, `round`, `floor`, `ceil`, `trunc`, `fabs`, `copysign` and the Integer functions.

- `pi → Float` — π, 3.14159...
- `e → Float` — Euler's number, 2.71828...
- `tau → Float` — 2π.
- `inf → Float` — infinity.
- `nan → Float` — not a number. It equals nothing, itself included: test with `isnan`.
- `sqrt(x: Number) → Float` — square root.
- `cbrt(x: Number) → Float` — cube root.
- `sin(x: Number) → Float` — sine (radians).
- `cos(x: Number) → Float` — cosine (radians).
- `tan(x: Number) → Float` — tangent (radians).
- `asin(x: Number) → Float` — arcsine.
- `acos(x: Number) → Float` — arccosine.
- `atan(x: Number) → Float` — arctangent.
- `sinh(x: Number) → Float` — hyperbolic sine.
- `cosh(x: Number) → Float` — hyperbolic cosine.
- `tanh(x: Number) → Float` — hyperbolic tangent.
- `asinh(x: Number) → Float` — inverse hyperbolic sine.
- `acosh(x: Number) → Float` — inverse hyperbolic cosine.
- `atanh(x: Number) → Float` — inverse hyperbolic tangent.
- `atan2(y: Number, x: Number) → Float` — the angle of the point `(x, y)`, using both signs for the quadrant.
- `hypot(x: Number, y: Number) → Float` — `sqrt(x² + y²)` without intermediate overflow.
- `exp(x: Number) → Float` — `e ** x`.
- `expm1(x: Number) → Float` — `exp(x) - 1`, accurate for small `x`.
- `log1p(x: Number) → Float` — `log(1 + x)`, accurate for small `x`.
- `log2(x: Number) → Float` — base-2 logarithm.
- `log10(x: Number) → Float` — base-10 logarithm.
- `log(x: Number, base = None) → Float` — natural logarithm, or the logarithm in `base` (positive and not 1).
- `pow(x: Number, y: Number) → Float` — `x ** y` as a Float, by the rule of the `**` operator: a finite
  negative `x` with a fractional `y`, and `0` to a finite negative `y`, throw; an infinite operand gives the
  IEEE result (`pow(-inf, 0.5)` and `pow(0, -inf)` are `inf`). The builtin `pow` does Integer and modular
  powers.
- `gamma(x: Number) → Float` — the gamma function; throws at 0 and the negative integers.
- `lgamma(x: Number) → Float` — the natural logarithm of `|gamma(x)|`; the same poles. `lgamma(-inf)` is
  `inf`.
- `erf(x: Number) → Float` — the error function.
- `erfc(x: Number) → Float` — `1 - erf(x)`, accurate for large `x`.
- `floor(x: Number) → Integer` — round down. An Integer is returned unchanged; a Float whose result does not fit
  an Integer throws, and so does NaN.
- `ceil(x: Number) → Integer` — round up, with the same limits.
- `trunc(x: Number) → Float` — round toward zero. The result is a Float, unlike that of `floor`.
- `fabs(x: Number) → Float` — absolute value.
- `copysign(x: Number, y: Number) → Float` — `|x|` with the sign of `y`.
- `fmod(x: Number, y: Number) → Float` — the remainder of `x / y` with the sign of `x` (`%` takes the sign of
  `y`).
- `degrees(x: Number) → Float` — radians to degrees.
- `radians(x: Number) → Float` — degrees to radians.
- `isnan(x: Number) → Bool` — whether `x` is NaN.
- `isinf(x: Number) → Bool` — whether `x` is infinite.
- `isfinite(x: Number) → Bool` — whether `x` is neither.
- `gcd(a: Integer, b: Integer) → Integer` — greatest common divisor, never negative; `gcd(0, 0)` is `0`.
- `lcm(a: Integer, b: Integer) → Integer` — least common multiple, never negative.
- `factorial(n: Integer) → Integer` — `n!`; throws for a negative `n`.
- `comb(n: Integer, k: Integer) → Integer` — the number of ways to choose `k` of `n`; `0` for `k > n`.
- `perm(n: Integer, k = None) → Integer` — the number of orderings of `k` of `n`; `n!` without `k`.
- `prod(iterable, start = 1) → Number` — the product of `start` and the elements, from left to right: an Integer
  if all are Integers, else a Float. The Integer factors before the first Float are multiplied exactly, as `*`
  does, so `prod([2 ** 53 + 1, 3, 1.0])` is `(2 ** 53 + 1) * 3 * 1.0`.

The Integer results of `gcd` (2⁶³, from −2⁶³ and 0 or −2⁶³), `lcm`, `factorial` (from 21!), `comb`, `perm` and
`prod` throw on overflow instead of wrapping. [`int`](#int) has unbounded versions.

---

## matrix

Dense real matrices: two-dimensional, with Float elements, and `*` as the matrix product. For complex elements
see [`complex`](#complex-matrices), for any number of dimensions [`tensor`](#tensor).

- `Matrix(rows: List) → Matrix` — build from a nested List of numbers (the rows must have equal length).
  `Matrix(rows: Integer, cols: Integer)` gives a zero matrix.
- `zeros(rows: Integer, cols: Integer) → Matrix` — a matrix of `0.0`.
- `ones(rows: Integer, cols: Integer) → Matrix` — a matrix of `1.0`.
- `identity(n: Integer) → Matrix` — the n×n identity.
- `vector(values: List) → Matrix` — a 1×n row vector.

A matrix holds at most 16,777,216 (2²⁴) elements.

### Matrix object

- `m[i, j] → Float` — element access; `m[i, j] = v` assigns.
- `m[i] → List` — a copy of row `i`.
- `m.get(row, col) → Float` — the same as `m[row, col]`.
- `m.set(row, col, value) → None` — the same as `m[row, col] = value`.
- `m.row(i) → List` — the same as `m[i]`.
- `m.rows() → Integer` — the number of rows.
- `m.cols() → Integer` — the number of columns.
- `m.shape() → List` — `[rows, cols]`.
- `m.compare(other, reltol = 1e-9, abstol = 0.0) → Bool` — tolerant element-wise equality, for computed
  matrices. Pass an `abstol` when the expected matrix has zeros, which `reltol` alone cannot match:
  `(a * a.inverse()).compare(matrix.identity(2), abstol = 1e-9)`. A negative or NaN tolerance throws, also
  when the shapes differ.
- `m.transpose() → Matrix` — the transpose.
- `m.determinant() → Float` — the product of the pivots of Gaussian elimination with partial pivoting, O(n³);
  `0.0` only when a pivot is exactly zero, so an ill-conditioned matrix has its true small determinant
  (`[[1e-200, 0], [0, 2]]` gives `2e-200`), as in NumPy.
- `m.inverse() → Matrix` — by Gaussian elimination, O(n³); throws `matrix is singular (no inverse)` if
  singular.
- `m.trace() → Float` — the sum of the diagonal.
- `m.sum() → Float` — the sum of all elements.
- `m.apply(fn) → Matrix` — a new matrix with `fn` applied to each element.
- `m.norm() → Float` — the Euclidean (Frobenius) norm `sqrt(Σ xᵢ²)`: the length of a vector. The squares are
  summed in order; only if that sum overflows or underflows are the elements first divided by the largest
  one, so the norm of huge or tiny elements is finite and not zero: `[[1e308, 1e308]]` gives `1.41e308`.
- `u.dot(v) → Float` — the dot product of two equal-length vectors, in any orientation.
- `u.cross(v) → Matrix` — the cross product of two 3-element vectors, in the orientation of `u`.

Operators: `m + n` and `m - n` for equal shapes, and `m * n`, where `n` is a matrix (matrix product, the inner
dimensions must agree) or a number. The number must be on the right (`m * 2`, not `2 * m`). `==` is exact, and
NaN equals nothing. There is no division, power or unary minus. Indices are not negative: `m[-1]` throws.

`determinant`, `inverse` and `trace` throw on a non-square matrix. A vector is a matrix with one dimension
equal to 1. `inverse` counts a matrix as singular if a pivot is smaller than 10⁻¹⁵ times its largest element:
its inverse would be mostly rounding noise. `determinant` has no such threshold, and as a product of Floats it
can overflow to `inf` or underflow to `0.0` (the determinant of `[[1e-200, 0], [0, 1e-200]]` is `0.0`). Both
throw on a matrix that contains NaN or an infinity.

---

## net

TCP and UDP sockets over IPv4 and IPv6, an HTTP/1.1 client, and URL helpers. There is no event loop and no
HTTP server: servers are built on the sockets (see the `webserver` example).

- `tlsenabled → Bool` — whether this build supports HTTPS and `starttls` (`-DKIRITO_ENABLE_TLS=ON`, as for
  [`crypto`](#crypto)).

### HTTP client

- `request(method: String, url: String, options = None) → Response` — perform a request.
- `get(url: String, options = None) → Response` — a `GET` request.
- `post(url: String, options = None) → Response` — a `POST` request.
- `put(url: String, options = None) → Response` — a `PUT` request.
- `delete(url: String, options = None) → Response` — a `DELETE` request.
- `patch(url: String, options = None) → Response` — a `PATCH` request.
- `head(url: String, options = None) → Response` — a `HEAD` request.
- `options(url: String, options = None) → Response` — an `OPTIONS` request.
- `Session() → Session` — a client that keeps cookies and default headers.

The URL must start with `http://` or `https://`; spaces and control characters in it must be percent-encoded,
and a fragment is not sent. `method` is sent as given; one that is not an HTTP token (a space, a control
character) throws `invalid HTTP method '<method>'`. Every request sends `User-Agent: kirito/<version>` (the
version is [`sys.version`](#sys)) and `Accept: */*` unless `headers` gives them. `options` is a Dict with any
of these keys. An unknown key or a value of the wrong type throws; a value of `None` counts as absent.

| Key | Value |
|---|---|
| `headers` | Dict of request headers; they override the defaults, except `Host` and `Content-Length`, which are computed |
| `params` | Dict appended to the URL as a query string |
| `data` | the body: a String (`text/plain`), a Dict (form-encoded) or a Bytes (`application/octet-stream`) |
| `json` | a value sent as JSON; it takes precedence over `data` |
| `files` | Dict of uploads (`multipart/form-data`): field → content, or field → `[filename, content]`, where the content is a String or a Bytes. It replaces `data` and `json` |
| `auth` | `[user, password]`, two Strings, for HTTP Basic authentication |
| `cookies` | Dict of cookies to send |
| `timeout` | seconds, default `10`; it bounds the connect, the TLS handshake and each send or receive, not the whole request, and when it passes the call throws `<operation> timed out after <seconds> s`. `0` waits forever |
| `allowredirects` | a Bool: whether to follow redirects, default `True` |
| `maxredirects` | default `10`; the next redirect response is returned as it is |
| `verify` | a Bool: whether to verify the TLS certificate, default `True` |

A `303` redirect, and a `301` or `302` after a `POST`, continues as a `GET` without body (a `HEAD` request
stays a `HEAD`); other redirects repeat the request. A `Location` is resolved against the request's URL as
RFC 3986 says, and its `.` and `..` segments are removed, also from an absolute one. The `Authorization` header is dropped when the host, port or scheme changes (an upgrade
from HTTP to HTTPS on the standard ports keeps it). Cookies, also those in a `Cookie` header, go only to the
host name they were given for or that set them. All other headers are repeated to every host.

Trusted certificates come from OpenSSL's default location (the `SSL_CERT_FILE` and `SSL_CERT_DIR` environment
variables override it) and, on Windows, also from the system store. A failed verification says why.

A failed connection, a timeout, a TLS failure, a reply that is not HTTP and a body that is malformed, cut short
or cannot be decompressed throw. An HTTP error status does not: check `ok` or call `raiseforstatus()`. A body
is chunked if the last coding its `Transfer-Encoding` lists is `chunked`; any other `Transfer-Encoding` ends it
with the connection, whatever a `Content-Length` says. It is cut short if it has fewer bytes than its
`Content-Length`, or no last chunk; a chunk announced larger than 256 MiB throws at once. A body with neither
ends with the connection: over plain HTTP a cut then goes unnoticed, over HTTPS it throws. A response to `HEAD`, and a `204` or `304`, has no body, whatever follows its
headers.

The client opens a new connection for each request and reads until the server closes it, the whole response into
memory (at most 256 MiB). Interim responses (`100 Continue`) are skipped.

### Session object

- `s.cookies` — a Dict of cookies, filled from the responses.
- `s.headers` — a Dict of default headers; the `headers` option of a call overrides them.
- `s.request(method, url[, options]) → Response` — as the module function; likewise `s.get`, `s.post`, `s.put`,
  `s.delete`, `s.patch`, `s.head` and `s.options`.

A cookie received from a server is sent back only to the same host name (in any port), and only over HTTPS if
it is marked `Secure`. `Max-Age` and `Expires` are read when it arrives: one that has expired is deleted, any
other lasts as long as the Session. A two-digit year in `Expires` is 20xx below 70 and 19xx from 70 (RFC 6265),
and a date that cannot be read, or lies before 1601, is ignored. `Domain` and `Path` are ignored. Cookies are stored by name, so if two
hosts set the same name the last one wins. A cookie you put in `s.cookies` yourself, and every header in
`s.headers`, is sent to **every** host: pass credentials for a single host in the options of the call instead.
Cookies given in the options are sent with that call and not stored.

### Response object

Every attribute is also available by index (`r["status"]`). The status line and the headers become Strings
when the response arrives, so they must be UTF-8: other bytes make the request throw `'utf-8' codec can't decode
the HTTP header '<name>' from <url> at byte <n>` (for a value; the offset counts from its start), `... an HTTP
header name from <url> ...` or `... the HTTP status line from <url> ...`. Cookies and the `Location` a redirect
follows come from headers, so they are covered too.

- `r.status → Integer` — the status code (alias `r.statuscode`).
- `r.reason → String` — the reason phrase.
- `r.ok → Bool` — whether the status is between 100 and 399.
- `r.url → String` — the final URL, after redirects.
- `r.text → String` — the body (alias `r.body`). It must be UTF-8: other bytes throw `'utf-8' codec can't
  decode the HTTP response from <url> at byte <n>` when it is read, so read `content` for anything else.
- `r.content → Bytes` — the body as raw bytes. Chunked, gzip and deflate encoding of the transfer is already
  undone, also several listed in one header (`Content-Encoding: deflate, gzip`), from the last applied to the
  first; an encoding the client does not know (`br`) stays, with those applied before it. A `.gz` file served
  as such still needs `gzip.decompress`.
- `r.headers → Dict` — the response headers, spelled as received. Of repeated headers only the last is kept. A
  value folded onto further lines (each starting with a space or a tab) is joined with single spaces.
- `r.cookies → Dict` — the cookies of the request and those the server set.
- `r.header(name[, default])` — look up a header, ignoring case; `default` or `None` if absent.
- `r.json()` — parse the body as JSON; like `text`, it must be UTF-8.
- `r.raiseforstatus() → Response` — throw if the status is 400 or more, else return the response.

### URL helpers

- `quote(s: String) → String` — percent-encode everything but letters, digits and `-._~`.
- `unquote(s: String) → String` — decode percent escapes, and `+` to a space. A malformed escape is kept. The
  decoded bytes must be UTF-8: `unquote("%FF")` throws `'utf-8' codec can't decode unquote('%FF') at byte 0:
  invalid UTF-8 byte sequence`.
- `urlencode(params: Dict) → String` — build a `k=v&…` query string from the texts of the keys and values.
- `parseqs(query: String) → Dict` — parse a query string. The last of duplicate keys wins; a pair with an
  empty key is dropped, and a key without `=` has the value `""`. Keys and values are decoded as by
  `unquote`; bytes that are not UTF-8 throw, naming `parseqs('<query>')`.
- `urlsplit(url: String) → Dict` — split into `scheme`, `host`, `port`, `path`, `query` and `fragment`, all
  Strings and empty if absent (`port` too, use `Integer(d["port"])`). Only a leading `name://` is a scheme. A user name
  and password are dropped, and an IPv6 host keeps its brackets; a `[` without its `]`, or anything but `:port`
  after it, throws `malformed IPv6 URL …`. The text before the first `/` is taken as the host even without a
  scheme: `urlsplit("example.com/p")` has the host `"example.com"`, while `"/p"` and `"//host/p"` have only a
  path.

### Socket constructors

- `socket(family: String = "inet", type: String = "stream") → Socket` — a new socket. `family` is `"inet"`
  (IPv4) or `"inet6"` (IPv6), `type` is `"stream"` (TCP) or `"dgram"` (UDP).
- `Socket() → Socket` — the same as `socket()`.
- `tcpsocket(family: String = "inet") → Socket` — a stream socket.
- `udpsocket(family: String = "inet") → Socket` — a datagram socket.
- `socketpair(type: String = "stream") → List` — two connected sockets, for talking to another thread or
  process: Unix sockets on POSIX (`family` reads `"unix"`), a loopback TCP pair on Windows, where `"dgram"` is
  not supported.
- `fromfd(fd: Integer, family: String = "inet", type: String = "stream") → Socket` — take ownership of a raw
  descriptor from `s.detach()`, in the same process. This hands a connection to a [`parallel`](#parallel)
  worker.

### Socket object

Every operation on a closed or detached socket throws `…: socket is closed`. A port outside 0–65535, an
unknown option and a negative size throw. Leaving a `with` block closes the socket.

- `s.family → String` — `"inet"`, `"inet6"` or `"unix"`.
- `s.type → String` — `"stream"` or `"dgram"`.
- `s.connect(host: String, port: Integer) → None` — connect to a peer. On a UDP socket it sets the default
  peer, so that `send` and `recv` work. A numeric address of the other family (`"::1"` on an `"inet"` socket)
  throws; so do `bind` and `sendto`.
- `s.bind(host: String, port: Integer) → None` — bind to a local address, with `SO_REUSEADDR` set. An empty
  host means all interfaces, port `0` any free port (`getsockname` tells which).
- `s.listen(backlog: Integer = 16) → None` — start accepting connections.
- `s.accept() → Socket` — wait for a connection. Whether the new socket inherits the timeout depends on the
  platform, so set it.
- `s.send(data: String | Bytes) → Integer` — send **all** of `data`; returns its byte count.
- `s.recv(n: Integer = 4096) → Bytes` — receive up to `n` bytes; an empty result means the peer has closed.
  Use `.decode()` for text.
- `s.recvall() → Bytes` — receive until the peer closes, at most 256 MiB.
- `s.sendto(data: String | Bytes, host: String, port: Integer) → Integer` — send one datagram.
- `s.recvfrom(n: Integer = 65536) → List` — receive one datagram as `[data, [host, port]]`; what does not fit
  in `n` bytes is lost, on every system (also by `recv` on a connected datagram socket).
- `s.getsockname() → List` — the local `[host, port]`.
- `s.getpeername() → List` — the remote `[host, port]`.
- `s.settimeout(seconds: Number) → None` — bound each later `connect`, `accept`, send and receive, and the
  handshake of `starttls`; `0` means no limit. A wait is at least a millisecond and at most 24 days. An
  operation that times out throws `<operation> timed out after <seconds> s`, for example `recv timed out after
  0.5 s` or `TLS handshake with example.com timed out after 2.0 s`, the same text on every system.
- `s.setblocking(flag: Bool) → None` — switch blocking mode. In non-blocking mode an operation that would wait
  throws `<operation> failed: <reason>` at once, with the system's reason; that is not a timeout.
- `s.setsockopt(option: String, value: Integer) → None` — set `reuseaddr`, `broadcast`, `keepalive`, `rcvbuf`,
  `sndbuf`, `nodelay`, or `reuseport` where the system has it.
- `s.getsockopt(option: String) → Integer` — read one of these, or `error`, `type` or `acceptconn`.
- `s.setreuseaddr(flag: Bool) → None` — shorthand for the `reuseaddr` option.
- `s.setnodelay(flag: Bool) → None` — shorthand for `nodelay`.
- `s.setbroadcast(flag: Bool) → None` — shorthand for `broadcast`.
- `s.setkeepalive(flag: Bool) → None` — shorthand for `keepalive`.
- `s.shutdown(how: String = "both") → None` — close one direction, `"read"` (or `"r"`) or `"write"` (`"w"`),
  or both (`"both"`, `"rw"`, `"readwrite"`).
- `s.starttls(serverhostname = None, verify: Bool = True) → None` — continue a connected stream socket over
  **TLS**, as the client: right after `connect` (HTTPS, SMTPS), or after the plain-text part of a protocol
  such as SMTP `STARTTLS`. `serverhostname` is the name to verify, by default the host given to `connect`;
  `verify = False` accepts any certificate. Trust works as in the HTTP client. A failure throws; it never
  continues in plain text. An unconnected socket throws, and so does `verify = True` on a socket that has no
  name to verify (an accepted one) unless `serverhostname` is given.
- `s.istls → Bool` — whether TLS is active.
- `s.cipher() → String` — the name of the TLS cipher suite, or `None` without TLS. Throws on a closed socket.
- `s.fileno() → Integer` — the raw descriptor, which the socket keeps; `-1` if closed.
- `s.detach() → Integer` — give up the raw descriptor without closing it, for `fromfd`. Throws on a TLS
  socket.
- `s.close() → None` — close the socket; closing it again does nothing.

### Name resolution

- `gethostname() → String` — the name of this host.
- `gethostbyname(host: String) → String` — the first IPv4 address of a name.
- `getaddrinfo(host: String, port = None, family: String = "", type: String = "") → List` — all addresses, as
  Dicts with `family`, `type` (`"stream"` or `"dgram"`), `host` and `port`. `port` is an Integer from `0` to
  `65535` or a service name; `family` and `type` filter the result.

---

## parallel

True parallelism with workers that share **nothing**. Each worker is a separate VM on its own OS thread;
values travel between VMs as copies, serialized like [`dump`](#dump). The `ki` interpreter provides the
module; a bare embedded `KiritoVM` has none (see [the dispatcher](cpp-api.html)).

- `cpucount() → Integer` — the number of hardware threads, at least 1.
- `spawn(fn, *args, **kwargs) → Task` — run `fn(*args, **kwargs)` in a new worker.
- `Queue(maxsize: Integer = 0) → Queue` — a new queue; `0` means unbounded.
- `Lock() → Lock` — a mutual-exclusion lock.
- `Event() → Event` — a flag that workers can wait for.
- `Semaphore(value: Integer = 1) → Semaphore` — a counter of permits, `value` ≥ 0.
- `Barrier(parties: Integer) → Barrier` — a meeting point for `parties` ≥ 1 workers.

The rules of `spawn`:

- The function must be a Kirito function from a `.ki` file (not a bound method, a class or a native function).
  The worker runs the file again from the top, with `argmain` set to `False`, and finds the function in it.
  One from a bundled Kirito module (`statistics.mean`) or rebuilt by `dump` or `serialize` has no such file: `spawn`
  throws `parallel.spawn: the function must be defined in a loadable .ki file (its source is <statistics>)`.
  **Put the code that starts the program under `if argmain:`**, or it runs in every worker; a `spawn` at the
  top level of a worker throws.
- The function sees its parameters and the module-level names of its file, as the file's top level creates
  them in the worker. It does **not** see changes the parent made to them, nor the local variables of an
  enclosing function (`name 'x' is not defined`).
- Do not change the file while the program runs. If another function is now at the same place, `join` throws.
- The arguments and the result must be [serializable](#serialize). A bad argument throws in `spawn`, a bad
  result in `join`.
- The program waits for its running workers before it exits. An error in a worker is reported only by `join`.

```kirito
var io = import("io")
var parallel = import("parallel")

var square = Function(n): return n * n

if argmain:
    var tasks = []
    for n in range(4):
        tasks.append(parallel.spawn(square, n))
    for t in tasks:
        io.print(t.join())      # => 0 / 1 / 4 / 9
```

### Task object

A Task stays in the VM that created it; it cannot be passed to another one.
The worker's result waits for `join`; a Task the program drops without joining (as `discard parallel.spawn(…)`
does) gives its result up once the garbage collector frees the Task.

- `t.join()` — wait for the worker and return its result. If the worker threw, `join` throws
  `parallel: worker thrown: …` with the text of the error. Calling it again gives the same outcome. When the
  function's file no longer loads in the worker (it was edited into a syntax error, say), that text starts with
  `file:line:col: `, the place the error is in.
- `t.done() → Bool` — whether the worker has finished, by returning or by throwing.

### Queue object

A first-in, first-out queue of values. Like the primitives below, it can be passed to `spawn` or through
another queue, and then refers to the **same** queue. Such a reference is valid only in the run that made it;
loading it in another one throws.

Queues and the other primitives live until the program ends, about 1 KB each and a queue with the values still in
it, because a reference to them can be in any serialized value. Create them once and reuse them, not one per message.

- `q.put(item, block = True, timeout = None) → None` — add `item`. On a full queue wait, or throw if `block`
  is `False` or `timeout` seconds pass.
- `q.get(block = True, timeout = None)` — remove and return the next value. On an empty queue wait, or throw
  under the same conditions.
- `q.putnowait(item) → None` — `put` without waiting.
- `q.getnowait()` — `get` without waiting.
- `q.qsize() → Integer` — the number of queued values. Other workers can change it at any time.
- `q.empty() → Bool` — whether the queue is empty.
- `q.full() → Bool` — whether a bounded queue is full.
- `q.close() → None` — end the traffic: every `put` throws `queue is closed`, while `get` still returns what
  is queued and then throws the same. This is how a consumer loop ends:

<!--norun (consumer-loop idiom fragment; q/handle come from the surrounding program)-->
```kirito
var running = True
while running:
    try:
        handle(q.get())
    catch as e:        # thrown when the queue is closed and drained
        running = False
```

### Lock object

Use it as a context manager (`with l:`), which releases it on any exit; if the lock is no longer held then
(the body released it), leaving the `with` throws like `release()`. It is not reentrant: a worker that
acquires a lock it already holds gets an error. Any worker may release it.

- `l.acquire(block = True, timeout = None) → Bool` — whether the lock was acquired; `False` after a timeout or
  without `block`.
- `l.release() → None` — release the lock; throws if it is not held.
- `l.locked() → Bool` — whether anyone holds it.

### Event object

- `e.set() → None` — set the flag and wake all waiting workers.
- `e.clear() → None` — reset the flag.
- `e.isset() → Bool` — whether it is set.
- `e.wait(timeout = None) → Bool` — wait for the flag; `False` after a timeout.

### Semaphore object

Also a context manager.

- `s.acquire(block = True, timeout = None) → Bool` — take a permit; `False` after a timeout or without
  `block`.
- `s.release() → None` — return a permit. Extra releases raise the count; it throws only when the count
  reaches the largest Integer.

### Barrier object

- `b.wait(timeout = None) → Integer` — wait until all parties have arrived, and return the arrival index, 0 to
  `parties - 1`. A timeout breaks the barrier: this call and those of the other waiting workers **throw**.
- `b.parties() → Integer` — the number of parties.
- `b.nwaiting() → Integer` — how many are waiting now.
- `b.reset() → None` — make the waiting calls throw; the barrier can be used again.
- `b.abort() → None` — make the waiting calls and every later `wait` throw.

A primitive compares equal only to itself, not to another reference to the same shared object, and is
unhashable. A negative `timeout` throws; `Float("inf")` waits like `None`. A call that does not wait
(`block = False`) takes no `timeout`: `q.get(False, 5)` throws `parallel.Queue.get: a timeout needs block = True`,
and so do `put` and `acquire`.

### Avoiding deadlock

- Use `with` for locks and semaphores, so that they are released after an error.
- Pass a `timeout` to a call that might wait forever.
- Acquire several locks in the same order in all workers.
- `close()` a queue when production ends.

When the main program ends, every operation that is still waiting in a worker throws
`parallel: operation aborted`, and so does every later one. The program then waits for its workers to return: let
the error end the worker. One that catches it and tries again keeps the process alive.

---

## path

Path strings and the filesystem. [`io`](#io) reads and writes the files themselves.

`join` uses `/` on every platform. `dirname`, `basename` and `splitext` split at `/` and at `\`, also on
POSIX, so native Windows paths work; they never rewrite a separator. (`getcwd`, `gettempdir`, `walk` and
`executable` return native paths, which contain `\` on Windows.) A path that contains a NUL character throws.
On Windows every path, here and in [`io.open`](#io), `import` and the command line, is exchanged with the system
as Unicode (UTF-16), so a file name in any script works, whatever the code page; a name holding an unpaired
surrogate, which no String can hold, throws `'utf-16' codec can't decode … at unit <n>: unpaired surrogate`.

```kirito
var path = import("path")
var io = import("io")
var full = path.join(path.getcwd(), "data", "report.csv")   # the file need not exist
io.print(path.basename(full))                          # => report.csv
io.print(path.splitext(full)[1])                       # => .csv
```

### Path strings

- `join(*parts) → String` — join at least one component with `/`. A component that starts with `/` discards
  everything before it. An empty last component leaves a trailing separator: `join("a", "")` is `"a/"`.
- `dirname(path: String) → String` — the part before the last separator: `""` without one, `"/"` for `"/a"`.
- `basename(path: String) → String` — the part after the last separator, `""` if the path ends in one.
- `splitext(path: String) → List` — `[root, ext]`, split at the last dot of the final component: `"a.tar.gz"`
  gives `["a.tar", ".gz"]`. Leading dots do not count, so `".bashrc"` has no extension.

### Filesystem queries

- `exists(path: String) → Bool` — whether the path exists. This and the next two follow symbolic links and
  return `False` instead of throwing if the path cannot be accessed.
- `isfile(path: String) → Bool` — whether it is a regular file.
- `isdir(path: String) → Bool` — whether it is a directory.
- `getsize(path: String) → Integer` — the size of a file in bytes; throws for a directory or a missing file.
  Errors of the system name the path and the system's reason: `getsize: 'x.txt': No such file or directory`.
- `listdir(path: String) → List` — the names in a directory, hidden ones included, in no particular order. A
  missing or unreadable directory, or a path that is not a directory, gives `[]`. A name that is not UTF-8
  (Linux allows any bytes but `/` and NUL) throws `'utf-8' codec can't decode a name in directory '<path>' at
  byte <n>: invalid UTF-8 byte sequence`.
- `walk(dir: String) → List` — the paths of all files under `dir`, recursively, each starting with `dir`.
  Directories themselves are not listed, links to directories not followed, unreadable ones skipped; a missing
  `dir` gives `[]`. A path that is not UTF-8 throws as for `listdir`, naming `a path under directory '<dir>'`
  and the byte in that path.
- `getcwd() → String` — the current working directory. If it has been removed (possible on POSIX), it has no
  path and `getcwd` throws.
- `gettempdir() → String` — the system's temporary directory: the first of `TMPDIR`, `TMP`, `TEMP` and the
  platform default (`/tmp` on POSIX, the directory `GetTempPathW` gives on Windows) that names an existing
  directory, as it is written. A variable that is not set, empty, or names no directory is skipped. If none
  names one, it throws an error that lists each of them and its value.
- `fasttemp() → String` — a temporary directory in memory if there is one (`/dev/shm` on Linux), else
  `gettempdir()`.
- `executable → String` — the path of the running `ki` binary, `""` if unknown.

### Filesystem changes

- `mkdir(path: String, existok: Bool = False) → Bool` — create a directory and its missing parents, and
  return `True`. An existing directory throws, or returns `False` with `existok = True`. An existing file throws.
- `remove(path: String, missingok: Bool = False) → Bool` — delete a file or an empty directory, and return
  `True`. If it does not exist (also when a component of it is a file) it throws, or returns `False` with
  `missingok = True`.
- `rmtree(path: String, missingok: Bool = False) → Bool` — delete a directory with **everything** in it, or a
  single file; otherwise like `remove`. Links are removed, not followed.
- `rename(src: String, dst: String) → None` — rename or move within a filesystem. An existing file `dst` is
  replaced.
- `chmod(path: String, mode: Integer) → Bool` — set the permission bits, such as `0o755`; a mode outside `0` to
  `0o7777` throws. Returns `False` instead of throwing if the system refuses. Windows only has a read-only flag.

```kirito
var path = import("path")
var io = import("io")
var d = path.join(path.gettempdir(), "kirito-scratch")
discard path.mkdir(d, existok = True)
with io.open(path.join(d, "note.txt"), "w") as f:
    f.write("hi")
io.print(path.getsize(path.join(d, "note.txt")))   # => 2
discard path.rmtree(d)                             # remove the whole tree
```

---

## random

Random numbers. There is no global generator: create a `Random` and call its methods. For tokens, keys and
anything an attacker must not guess, use the [secure functions](#secure-random-functions) instead.

- `Random(seed = None, generator: String = "xoshiro") → Random` — a new generator. An Integer `seed` makes it
  reproducible; without one it is seeded by the operating system. `generator` is `"xoshiro"` (xoshiro256++,
  also named `"xoshiro256"`), the faster one, or `"mersennetwister"` (also named `"mt19937"`; the 64-bit
  MT19937-64, so its numbers are not those of the 32-bit MT19937), with the longer period.

### Random object

- `r.generator → String` — `"xoshiro"` or `"mersennetwister"`.
- `r.seed(a: Integer) → None` — restart the generator from a seed.
- `r.random() → Float` — uniform in `[0, 1)`.
- `r.uniform(a, b) → Float` — uniform from `a` up to but not including `b`, both finite; `a` may be the larger one.
- `r.randint(a, b) → Integer` — uniform in `[a, b]`, **both** ends included; throws if `a > b`.
- `r.randrange([start, ]stop[, step]) → Integer` — a member of `range(start, stop, step)`; throws if that is
  empty or has more than 2⁶³−1 members.
- `r.choice(seq)` — one element of a non-empty iterable.
- `r.choices(population, k = 1) → List` — `k` elements drawn **with** replacement; a negative `k`, or one
  above 2²⁸, throws.
- `r.sample(population, k) → List` — `k` elements drawn **without** replacement; throws if `k` is negative or
  exceeds the size.
- `r.shuffle(seq) → None` — shuffle a List in place.
- `r.gauss(mu = 0.0, sigma = 1.0) → Float` — normal distribution, both finite and `sigma ≥ 0` (alias
  `r.normalvariate`).
- `r.expovariate(lambd = 1.0) → Float` — exponential distribution with rate `lambd > 0` (`None` means 1.0).

The same seed and generator give the same Integers, choices and shuffles on every platform. The Float methods
use the C++ standard library, so their values are only guaranteed to repeat with the same build. A generator
can be serialized and copied, and the copy continues the same sequence.

### Secure random functions

These use the cryptographic random source of the operating system and throw if it is not available. They
cannot be seeded.

- `randombytes(n: Integer = 32) → Bytes` — `n` random bytes.
- `randomhex(n: Integer = 32) → String` — `n` random bytes as `2n` hexadecimal digits.
- `randomurlsafe(n: Integer = 32) → String` — `n` random bytes as URL-safe Base64 without padding.
- `randombelow(n: Integer) → Integer` — uniform in `[0, n)`, without bias; `n` must be positive.
- `hasentropy() → Bool` — whether the random source works.

```kirito
var random = import("random")
var session = random.randomhex(16)         # a 32-character session id
assert len(session) == 32
var pick = random.randombelow(6)             # a fair die: 0..5
assert pick >= 0 and pick < 6
```

---

## regex

Regular expressions with **linear-time** matching: the engine simulates an automaton (as RE2 does) instead of
backtracking, so one match takes O(text × pattern) and `(a+)+b` cannot blow up. The price is that
**backreferences** (`\1`) and **lookaround** (`(?=…)`, `(?!…)`, `(?<=…)`, `(?<!…)`) are not supported and
throw.

Positions and spans count characters (code points), like String indices.

- `IGNORECASE`, `I` — match letters regardless of case. This covers the letters that `String.lower` converts:
  ASCII, Latin-1 and Latin Extended-A, so `é` but not Cyrillic or Greek.
- `MULTILINE`, `M` — `^` and `$` also match at line breaks.
- `DOTALL`, `S` — `.` also matches a newline.

Combine flags with `+`, each at most once: `regex.I + regex.M`. Any other number throws.

### Supported syntax

| Syntax | Meaning |
|---|---|
| `.` | any character except a newline (with `DOTALL`, any character) |
| `[...]`, `[^...]`, `a-z` | character class, negated class, range; a `-` first, last or right after a range is itself; a shorthand such as `\d` may be in a class but is no end of a range (`[\d-z]` and `[a-\d]` throw, `[\d-]` is a digit or `-`) |
| `\d \D \w \W \s \S` | digit, word character, white space, and their opposites, **ASCII only**: `\w` does not match `é` |
| `^ $` | start; end, or just before a final newline |
| `\A`, `\z` or `\Z` | the very start, the very end |
| `\b \B` | (no) word boundary; in a class `\b` is a backspace |
| `(...)`, `(?:...)` | capturing and non-capturing group |
| `(?P<name>...)` or `(?<name>...)` | named group |
| a vertical bar, as in the example below | alternatives, the leftmost preferred |
| `* + ? {n} {n,} {n,m}` | repetition, greedy; with a trailing `?`, lazy |
| `\n \t \r \f \v \a \xHH \uHHHH \UHHHHHHHH \0NN` | a character by escape; `\0NN` is octal |
| `(?i) (?m) (?s)` | a flag for the whole pattern, wherever it stands |

A backslash before any other character means that character, so the property classes of other engines do not
work (`\p{L}` matches the text `p{L}`). `{,n}` is ordinary text too.

A pattern that is too expensive throws: repetition counts are limited to 1000, groups to 1000, nesting to 999
groups, and a single match to a fixed amount of work, which only patterns with hundreds of groups on long
texts reach.

`findall`, `finditer`, `sub` and `split` start a new match after each one found, and the limit applies to each
match. If a match has to look at the whole rest of the text to find out that it ends early, the total time is
quadratic: `findall("a.*b|a", "a" * 16000)` takes seconds.

When the body of a repetition can match the empty text, the result can differ from backtracking engines such as
Python's, both in the groups and in the match itself: `fullmatch("(a*)*", "aaa")` captures `"aaa"` where Python
captures `""`, and `search("(?:|\\w)*", "A1")` matches `"A1"` where Python matches `""`.

### Module functions

- `compile(pattern: String, flags: Integer = 0) → Regex` — compile a pattern; throws `invalid regex: …` on an
  error, ending in `at position <n>` (the code-point index of the construct at fault) for a syntax error.
- `match(pattern: String, string: String, flags: Integer = 0) → Match` — match at the start of the string.
- `search(pattern: String, string: String, flags: Integer = 0) → Match` — the first match anywhere.
- `fullmatch(pattern: String, string: String, flags: Integer = 0) → Match` — match the whole string.
- `findall(pattern: String, string: String, flags: Integer = 0) → List` — all matches.
- `finditer(pattern: String, string: String, flags: Integer = 0) → List` — all matches, as Match objects.
- `sub(pattern: String, repl, string: String, count: Integer = 0, flags: Integer = 0) → String` — replace
  matches.
- `split(pattern: String, string: String, maxsplit: Integer = 0, flags: Integer = 0) → List` — split around
  matches.
- `escape(s: String) → String` — escape the special characters, so that the pattern matches `s` literally.

They work like the methods below. Compiled patterns are cached, so calling them in a loop is fine.

### Regex object

`match`, `search`, `fullmatch`, `findall` and `finditer` take an optional start `pos` and end `endpos`. The
string ends at `endpos` as far as `$` and `\b` are concerned, but `^` still means the real start, not `pos`. A
`pos` past `endpos` leaves nothing to search: no match, and an empty List.

- `r.match(string[, pos[, endpos]]) → Match` — match exactly at `pos`, or `None`.
- `r.search(string[, pos[, endpos]]) → Match` — the first match at or after `pos`, or `None`.
- `r.fullmatch(string[, pos[, endpos]]) → Match` — match everything from `pos` to the end, or `None`.
- `r.findall(string[, pos[, endpos]]) → List` — all non-overlapping matches: the matched Strings if the
  pattern has no groups, the text of the group if it has one, else a List of group texts per match. A group
  that took no part gives `""`.
- `r.finditer(string[, pos[, endpos]]) → List` — the same matches as Match objects.
- `r.sub(repl, string, count = 0) → String` — replace the first `count` matches, or all for `0`; a negative
  `count` throws. `repl` is a
  function from a Match to a String, or a template in which `\1`, `\g<1>` and `\g<name>` stand for groups,
  `\g<0>` (or `\0`) for the whole match, `\\` for a backslash, and `\n`, `\t`, `\r` for a newline, a tab and a
  carriage return; a backslash before any other character gives that character (`\.` is `.`). A malformed
  template throws before the search, whether or not anything matches.
- `r.split(string, maxsplit = 0) → List` — split around the first `maxsplit` matches, or all for `0`; a
  negative `maxsplit` throws. The
  texts of the groups are included in the result, `None` for a group that took no part.
- `r.pattern → String` — the source pattern.
- `r.groups → Integer` — the number of capturing groups.
- `r.groupindex → Dict` — the number of each named group.

### Match object

A group is given by its number (`0` is the whole match) or its name; an unknown one throws.

- `m.group([group, ...])` — the text of a group (the whole match without an argument), or `None` if the group
  took no part. Several arguments give a List.
- `m.groups(default = None) → List` — the texts of all groups from 1 on, with `default` for those that took no
  part.
- `m.groupdict(default = None) → Dict` — the same for the named groups, in the order of the pattern.
- `m.start(group = 0) → Integer` — where the group starts, `-1` if it took no part.
- `m.end(group = 0) → Integer` — where it ends.
- `m.span(group = 0) → List` — `[start, end]`.
- `m.string → String` — the string that was searched.

```kirito
var io = import("io")
var re = import("regex")
var m = re.search("(?P<user>\\w+)@(?P<host>[\\w.]+)", "contact ada@kirito.dev now")
io.print(m.group())            # => ada@kirito.dev
io.print(m.group("user"))      # => ada
io.print(m.groupdict())        # => {'user': 'ada', 'host': 'kirito.dev'}

io.print(re.findall("\\d+", "12 and 345"))               # => ['12', '345']
io.print(re.sub("\\s+", "_", "a   b  c"))                 # => a_b_c
var rx = re.compile("cat|dog", re.IGNORECASE)
io.print(rx.findall("Cat dog CAT"))                        # => ['Cat', 'dog', 'CAT']
```

---

## semver

Semantic versioning: parsing, comparing and range matching, after [semver.org](https://semver.org) and the
range grammar of [node-semver](https://github.com/npm/node-semver). [`kpm`](packages.html) uses it to choose
versions.

A version is `MAJOR.MINOR.PATCH` with an optional `-prerelease` and `+build`, as SemVer 2.0 defines it. A
leading `v`, `V` or `=` and surrounding spaces are tolerated. A number has no leading zero: `01.2.3` and the
numeric prerelease identifier in `1.2.3-01` are invalid (`0`, `1.2.3-0` and the alphanumeric `1.2.3-0a` are
fine), while build metadata may have them (`1.2.3+001`). The same holds for the numbers of a range. Each of the
three numbers must fit an Integer. Unless noted, an invalid version throws. Every version and range is a String; any other value throws, also as an
element of the List given to `sort`, `rsort`, `maxsatisfying` and `minsatisfying`.

- `clean(s: String) → String` — strip surrounding spaces and all leading `v`, `V`, `=` and spaces
  (`"vv=1.0.0"` → `"1.0.0"`), without validating.
- `parse(s: String) → Dict` — `major`, `minor` and `patch` (Integers), `prerelease` and `build` (Lists of
  Strings), and `raw`, the cleaned text.
- `valid(s: String) → String` — the cleaned version, or `None` if it is invalid.
- `major(s: String) → Integer` — the major number.
- `minor(s: String) → Integer` — the minor number.
- `patch(s: String) → Integer` — the patch number.
- `prerelease(s: String) → List` — the prerelease identifiers, or `None` without any.
- `compare(a: String, b: String) → Integer` — `-1`, `0` or `1` by precedence: numbers compare as numbers, a
  prerelease comes before its release, and build metadata is ignored.
- `eq(a: String, b: String) → Bool` — `compare(a, b) == 0`.
- `neq(a: String, b: String) → Bool` — `compare(a, b) != 0`.
- `lt(a: String, b: String) → Bool` — `compare(a, b) < 0`.
- `lte(a: String, b: String) → Bool` — `compare(a, b) <= 0`.
- `gt(a: String, b: String) → Bool` — `compare(a, b) > 0`.
- `gte(a: String, b: String) → Bool` — `compare(a, b) >= 0`.
- `diff(a: String, b: String) → String` — the first part that differs: `"major"`, `"minor"`, `"patch"` or
  `"prerelease"`, or `None`.
- `inc(s: String, release: String) → String` — increase the `"major"`, `"minor"` or `"patch"` number, reset
  the lower ones, and drop prerelease and build.
- `satisfies(version: String, rng: String) → Bool` — whether the version is in the range. An invalid range
  contains nothing.
- `validrange(rng: String) → Bool` — whether the range can be parsed.
- `sort(versions) → List` — sort by precedence, ascending, dropping invalid versions. Equal ones keep their
  order.
- `rsort(versions) → List` — the same, descending.
- `maxsatisfying(versions, rng: String) → String` — the highest version in the range, spelled as in the List,
  or `None`. Invalid versions are skipped.
- `minsatisfying(versions, rng: String) → String` — the lowest one.

A range combines these with spaces (all must hold) and `||` (any may hold):

| Range | Contains |
|---|---|
| `1.2.3`, `=1.2.3` | exactly that version |
| `>1.2.3`, `>=1.2.3`, `<2.0.0`, `<=2.0.0` | by comparison |
| `^1.2.3` | `>=1.2.3 <2.0.0`; for `^0.2.3` `<0.3.0`, for `^0.0.3` `<0.0.4` |
| `~1.2.3`, `~1.2` | `<1.3.0` |
| `1.2.x`, `1.2`, `1.x`, `*` | any value for the missing parts |
| `1.0.0 - 2.0.0` | both ends included |

An operator may be followed by spaces. Build metadata is ignored, and prerelease and build are allowed only
after a full `MAJOR.MINOR.PATCH`. Everything else is an invalid range, for example `main`, `x-feature` or
`1.0-maintenance`. An empty range contains everything.

A prerelease is in a range only if a comparator names a prerelease of the same `MAJOR.MINOR.PATCH`.

```kirito
var s = import("semver")

assert s.satisfies("1.4.0", "^1.2.0")
assert not s.satisfies("2.0.0", "^1.2.0")
assert s.maxsatisfying(["v1.0.0", "v1.4.2", "v2.0.0"], "^1.0.0") == "v1.4.2"
assert s.sort(["1.10.0", "1.2.0", "1.1.0"]) == ["1.1.0", "1.2.0", "1.10.0"]
```

---

## serialize

Snapshots of whole object graphs. `serialize` writes readable **text**, [`dump`](#dump) compact **binary**;
everything else on this page applies to both. Shared references and cycles are preserved. For exchanging plain
data with other programs, use [`json`](#json).

- `dumps(value) → String` — serialize a value.
- `loads(text: String)` — reconstruct the value.
- `save(value, path: String) → None` — write `dumps(value)` to a file.
- `load(path: String)` — read a file written by `save`.

`loads` and `load` throw on malformed or truncated data, and read text written by earlier versions too. `save` leaves an existing file untouched if the value
cannot be serialized. A path that cannot be opened throws `could not open file '<path>': <reason>`, as
`io.open` does. Nesting is limited to 8000 levels.

### Security: never load a blob you do not trust

**`loads` and `load` run code.** A function or class is stored as its source text, and loading a class runs
its body. Whoever wrote the blob decides what runs in your VM, with your permissions.

<!--norun (illustrates the hazard rather than running it; `blob` is deliberately undefined)-->
```kirito
# If `blob` came from somewhere you don't control, this is the same as running their script:
var value = dump.loads(blob)     # a class body inside the blob executes HERE
```

Load only blobs from sources whose `.ki` files you would run. For anything that crosses a trust boundary use
[`json`](#json), which carries values only. Corrupted blobs fail with a clean error, but that does not protect
against a well-formed malicious one.

### What can be serialized

| Value | How it is stored |
|---|---|
| `None`, `Bool`, `Integer`, `Float`, `String`, `Bytes`, `List`, `Dict`, `Set` | by value, Floats exactly; `dump` stores `Bytes` as they are, `serialize` as text with one character per byte |
| class instance | by its attributes, together with its class |
| class | its source, its base class and the variables it uses |
| `Function` | its source, its name and the variables it captures; errors and tracebacks name a loaded function as they named the original |
| module | its name; loading imports it again |
| `Matrix`, `Complex`, `ComplexMatrix`, `BigInt`, `DateTime`, `Random`, `Tensor` | by value; a `Random` continues its sequence, and a `Tensor` must not require gradients |
| `Series`, `DataFrame` | as class instances |
| `Queue`, `Lock`, `Event`, `Semaphore`, `Barrier` | as a reference to the shared object, for other workers of the same program only |

Everything else throws, naming the type: files, BytesIO, sockets, sessions, compiled regexes and matches,
tasks, ranges and other lazy iterables, and native functions. A function that calls `math.sqrt` is fine,
because it refers to the module; one that captured `var f = math.sqrt` is not.

**Functions and classes** travel with everything they need: captured variables are copied by value, helper
functions and classes recursively, and recursion keeps working. Builtins are looked up in the loading VM.

**Instances** carry their class, so a fresh VM can load them without importing anything. If a class of the
same name already exists where the blob is loaded, the instance uses **that** class. `_init_` does not run on
loading. A class can control what is stored: `_getstate_(self)` returns the state, and
`_setstate_(self, state)` restores it. It must define both or neither: an instance of a class with only one of
them throws when it is serialized, before anything is written. Use this to leave out what cannot be
stored, such as an open file. When `_setstate_` runs, everything in `state` is already restored, except in a
cycle: an object whose state leads back to itself may meet a member that is still waiting for its own
`_setstate_`.

**Class variables** are computed again when the class is loaded. An initializer may hold a captured instance
(`var origin = somePoint`) but not read its attributes (`var x = somePoint.x`): they are restored only after
the class body has run, so in a VM without that class the load throws.

A C++ type takes part by providing the same two methods and registering a factory with
[`vm.registerDeserializer`](cpp-api.html).

```kirito
var serialize = import("serialize")

class Point:
    var _init_ = Function(self, x, y):
        self.x = x
        self.y = y

var shared = Point(1, 2)
var pair = serialize.loads(serialize.dumps([shared, shared]))
assert pair[0].x == 1
assert id(pair[0]) == id(pair[1])      # still one object
assert id(pair[0]) != id(shared)       # but a new one
```

---

## statistics

`data` is a collection of Integers and Floats with a length (a List, Set or range, not a `map` or a generator).

- `mean(data) → Float` — the arithmetic mean; throws if `data` is empty.
- `median(data) → Float` — the middle value, or the mean of the two middle values; throws if `data` is empty.
- `mode(data)` — the most common value, the first seen among equals; throws if `data` is empty. Any hashable
  values.
- `multimode(data) → List` — all most common values, in first-seen order (`[]` if `data` is empty).
- `variance(data) → Float` — the sample variance (divided by n − 1); needs two values.
- `stdev(data) → Float` — its square root.
- `pvariance(data) → Float` — the population variance (divided by n); needs one value.
- `pstdev(data) → Float` — its square root.
- `quantiles(data, n: Integer = 4) → List` — the `n - 1` cut points that divide the data into `n` equal
  groups, by the **exclusive** method; needs two values and `n ≥ 1`. With few values the outer points lie
  outside the data: `quantiles([1, 2], 4)` is `[0.75, 1.5, 2.25]`.

Sums are accumulated in Float, in order, so nothing overflows as an Integer would, but values of very
different size lose their last digits. The mean and the median of finite numbers are always finite; a
variance beyond the largest Float is `inf`, and so is its square root; a variance that fits is finite,
however large the values (they are scaled by a power of two). The variances are exact to Float
precision for large Integers that lie close together, such as timestamps. Any other value (a String, a Bool, a
`BigInt`) makes all functions except `mode` and `multimode` throw; convert a BigInt first (`x / 1` is its nearest
Float).

---

## string

- `lowercase → String` — the letters a to z.
- `uppercase → String` — the letters A to Z.
- `letters → String` — both.
- `digits → String` — `0123456789`.
- `hexdigits → String` — `0123456789abcdefABCDEF`.
- `octdigits → String` — `01234567`.
- `punctuation → String` — the 32 ASCII punctuation characters.
- `whitespace → String` — space, tab, newline and carriage return.
- `capwords(s: String) → String` — capitalize the first letter of each word and lowercase the rest. Words are
  separated by single spaces, which are kept.
- `similarity(a: String, b)` — how alike two Strings are, from `0.0` to `1.0`:
  `1 - distance / length of the longer one`, with the edit distance of
  [`String.levenshtein`](types.html#string). If `b` is a List of Strings, the result is a List of scores.
- `closest(query: String, candidates: List) → String` — the candidate with the smallest edit distance, the
  first among equals, or `None` for an empty List.
- `fuzzymatch(query: String, candidates: List, cutoff = 0.6) → List` — `[candidate, score]` for each candidate
  with a similarity of at least `cutoff`, best first.

```kirito
var string = import("string")
assert string.closest("aple", ["apple", "grape", "mango"]) == "apple"
assert string.similarity("kitten", "sitting") > 0.57
assert string.similarity("abc", ["abc", "xyz"]) == [1.0, 0.0]
```

---

## sys

The process, its environment, and other programs.

- `platform → String` — `"linux"`, `"darwin"` or `"windows"`.
- `arch → String` — the architecture the interpreter was built for: `"x64"`, `"x86"`, `"arm64"` or
  `"unknown"`.
- `version → String` — the Kirito version, as `ki --version` prints it. The path of the interpreter is
  [`path.executable`](#path).
- `getenv(name: String, default = None)` — an environment variable, or `default` if it is not set. A name no
  variable can have (`""`, or one holding `=`) is never set.
- `setenv(name: String, value: String) → None` — set a variable, for this process and the programs it starts.
  An empty value is kept as one: `getenv` then returns `""`. A name the system refuses (`""`, or one holding `=`)
  throws `setenv failed for '<name>': invalid name (…)`; any other refusal names the system's reason.
- `unsetenv(name: String) → None` — remove a variable; one that is not set is no error. A name the system
  refuses (`""`, or one holding `=`) throws, as for `setenv`.
- `environ() → Dict` — a copy of all variables.

A variable's value becomes a String, so it must be UTF-8: `getenv` and `environ` throw `'utf-8' codec can't
decode the environment variable '<name>' at byte <n>: invalid UTF-8 byte sequence` (`environ` for the first
such variable it meets; for a name that is not UTF-8 it says `an environment variable's name`).
- `traceback() → String` — where the last caught error came from, `""` if there was none. Useful in a `catch`.
- `gccollect() → None` — run a full garbage collection now, of this interpreter (a `parallel` worker collects its
  own). Memory is otherwise reclaimed when allocation asks for it; this reclaims it at a point you choose, e.g. in a
  test that checks a value is kept alive, or between the phases of a long program. It changes no value.
- `exit(code = 0)` — end the process **at once**, also from a worker. Only the low 8 bits of `code`
  count on POSIX (`256` → `0`, `-1` → `255`). `None` means `0`. Any other value is printed to `stderr` and the
  exit code is `1`, as it is if data written earlier cannot be stored (see [File object](#file-object)).

`exit` runs no `finally` block and leaves no `with` block. Data already written to open files and to the
standard streams is kept; files that other `parallel` workers have open are not flushed.

A name or value that contains a NUL character throws. The environment is shared by all `parallel` workers, and
these functions may be called from any of them. On Windows the names and values are exchanged with the system
as Unicode (UTF-16), so every character round-trips, whatever the code page; a value holding an unpaired
surrogate, which no String can hold, throws `'utf-16' codec can't decode the environment variable '<name>' at
unit <n>: unpaired surrogate`.

### Running external programs

- `createprocess(args: List, cwd = None, input = "", timeout = None, binary: Bool = False) → Dict` — run a
  program and wait for it. `args[0]` is the program, looked up on `PATH`; the other Strings are passed to it
  unchanged, without a shell.
- `shell(command: String, cwd = None, input = "", timeout = None, binary: Bool = False) → Dict` — run a
  command line through `/bin/sh -c`, or `cmd.exe /d /s /c` on Windows, so that pipes, redirection and wildcards
  work. The command reaches the shell exactly as written, quotes included: `shell("\"" + path.executable +
  "\" --version")` runs on both.

Both return `{"code": Integer, "stdout": String, "stderr": String}`. A failing program does not throw: check
`code`. On POSIX a program killed by a signal reports `128 + signal`.

- The working directory is `cwd`, by default (`None`) that of this process. An empty `cwd` names no directory
  and throws `failed to change directory to '': …`.
- Its standard input is `input`, a String or a Bytes.
- It inherits no open file or socket of this process but its three standard streams.
- The call returns when the program has ended and its output is closed. A program it left running in the
  background keeps the output open, unless that was redirected.
- After `timeout` seconds without returning, the program and those it started are killed (on POSIX, all but
  those that left its process group) and `createprocess: '<program>' timed out after <timeout> seconds` (or
  `shell: '<command>' …`) is thrown. `0` and `None` mean no limit; a negative number and NaN throw.
- With `binary = True`, `stdout` and `stderr` are Bytes. Otherwise they are Strings, so the output must be
  UTF-8: other bytes throw `'utf-8' codec can't decode the process's stdout at byte <n>` (or `stderr`). A
  Windows program writing in the console's code page needs `binary = True` and a `decode` with that encoding.

They throw if the program or the directory does not exist, or if the program writes more than 256 MiB to one
stream.

**Never build a `shell` command from untrusted text**: it can contain further commands. Pass it as an argument
of `createprocess`.

```kirito
var io = import("io")
var sys = import("sys")
var r = sys.shell("echo hello")
if r["code"] == 0:
    io.print(r["stdout"].strip())      # => hello
```

<!--norun (needs ffmpeg and pngquant)-->
```kirito
var r = sys.createprocess(["ffmpeg", "-i", "in.mov", "out.mp4"], timeout = 60)
if r["code"] != 0:
    io.eprint(r["stderr"])

# pipe raw bytes through a program without touching the disk:
var small = sys.createprocess(["pngquant", "-"], input = png, binary = True)["stdout"]
```

---

## tabular

Labelled data: a one-dimensional **`Series`** and a two-dimensional **`DataFrame`**, with CSV input and
output, selection, masks, aggregation, grouping and joins. A missing value is `None` or a Float NaN.

- `Series(values, index = None, name = None) → Series` — a column of values with a label for each. The default
  labels are 0, 1, 2, ...; a given `index` must have the same length.
- `DataFrame(data = None, columns = None, index = None) → DataFrame` — a table, from one of:
  - a Dict of column name → values, all of equal length. The columns keep the order of the Dict; `columns`
    selects and orders them.
  - a List of row Lists, all of equal width. `columns` names the columns (default `col0`, `col1`, ...).
  - a List of row Dicts. The columns are all keys in first-seen order, or `columns`; a key missing in a row
    gives `None`.
- `readcsv(source: String, header: Bool = True, infer: Bool = True) → DataFrame` — read CSV. `source` is the
  CSV text, or the name of an existing file if it has no line break (so a misspelled file name is read as CSV
  text). Without `header` the columns are named `col0`, `col1`, .... With `infer` a cell becomes an Integer, a
  Float, a Bool (`True`, `true`, `False`, `false`) or `None` (an empty cell) if it looks like one, else a
  String; `0x1F`, cells with surrounding spaces, and whole numbers that do not fit an Integer (a Float would
  lose digits) stay Strings. Without `infer` every cell is a String. Blank lines and a byte order mark are
  skipped, missing cells at the end of a row are empty, and a row with too many cells throws.
- `merge(left: DataFrame, right: DataFrame, on, how: String = "inner") → DataFrame` — join two tables on the
  column `on`. `how` is `"inner"`, `"left"`, `"right"` or `"outer"`; the missing side is filled with `None`.
  Other columns that occur in both get the suffixes `_x` and `_y`. A NaN key matches nothing, a `None` key
  matches `None`.
- `concat(frames: List) → DataFrame` — stack a List of DataFrames. The columns are the union, with `None`
  where a table lacks one.
- `GroupBy(frame: DataFrame, by) → GroupBy` — the same as `frame.groupby(by)`.

Duplicate column names throw. A table without columns still has rows, as many as `index` has labels: dropping
the last column keeps them. The methods return new objects; only the assignments `s[...] = v` and
`df[...] = v` change one. The tables of `merge` and `concat` have new labels 0, 1, 2, .... Series and
DataFrames can be serialized and copied.

### Series object

`s.values`, `s.index` and `s.name` are the values (a List), the labels (a List) and the name. `len(s)` and
iteration work on the values.

- `s[key]` — the value with the label `key`, or, if there is no such label, at the **position** `key`. A slice
  selects by position and returns a Series.
- `s[key] = value` — assign likewise. A slice takes a List of equal length.
- `s.iat(pos)` — the value at a position.
- `s.eq(other) → Series` — the same as `s == other`.
- `s.ne(other) → Series` — the same as `s != other`.
- `s.isin(values) → Series` — whether each value is in `values`.
- `s.sum()` — the sum.
- `s.prod()` — the product.
- `s.mean()` — the mean.
- `s.median()` — the median.
- `s.min()` — the smallest value.
- `s.max()` — the largest value.
- `s.variance()` — the sample variance (n − 1).
- `s.std()` — the sample standard deviation.
- `s.count() → Integer` — the number of non-missing values of any type.
- `s.all() → Bool` — whether all non-missing values are truthy.
- `s.any() → Bool` — whether any is.
- `s.unique() → List` — the distinct values in first-seen order, missing ones included.
- `s.nunique() → Integer` — their number.
- `s.valuecounts() → Series` — how often each non-missing value occurs, most frequent first, labelled by the
  value.
- `s.apply(fn) → Series` — apply `fn` to each value (alias `s.map(fn)`).
- `s.astype(typename: String) → Series` — convert the values to `"Integer"`, `"Float"`, `"Bool"` or
  `"String"`; any other name throws.
- `s.fillna(value) → Series` — replace missing values.
- `s.dropna() → Series` — remove them.
- `s.head(n: Integer = 5) → Series` — the first `n` values; for a negative `n`, all but the last `-n`.
- `s.tail(n: Integer = 5) → Series` — the last `n` values; for a negative `n`, all but the first `-n`.
- `s.sortvalues(ascending: Bool = True) → Series` — sort by value; missing values come last in either
  direction.
- `s.resetindex() → Series` — replace the labels by 0, 1, 2, ....
- `s.tolist() → List` — a copy of the values.
- `s.copy() → Series` — a copy.

The operators `+ - * / // %` and `== != < <= > >=` work element by element, with a scalar on the right or
another Series of equal length, matched by position. The result has the labels of the left operand. Where an
element is missing, the result is `None`. A comparison gives a Series of Bools to select with; using a Series
itself as a condition (`if s:`) throws.

`sum`, `prod`, `mean`, `median`, `min`, `max`, `variance` and `std` skip missing values, count a Bool as 0 or
1, and throw on a String or other non-number. Without values `sum` is `0`, `prod` is `1`, and the others are
`None`; `variance` and `std` need two.

### DataFrame object

`df.columns` and `df.index` are the column names and the row labels (Lists), and `df.data` is the Dict of
columns. `len(df)` is the number of rows.

- `df[key]` — a column as a Series, for a name; a table with some columns, for a List of names; the selected
  rows, for a mask (a Series or List of Bools with one entry per row; `None` counts as `False`); a range of
  rows, for a slice. An unknown column throws.
- `df[name] = value` — add or replace a column, from a Series, List, `range` or lazy `map`, `filter`, `zip` or
  `enumerate` with one value per row, or from any other value for all rows. The labels of a Series are
  ignored. The first column of a table without rows may have any length.
- `df.iloc[pos]` — a row by position, as a Series labelled by column; for a List of positions, a table.
- `df.loc[label]` — a row by label; for a List of labels, a table. The first row with the label is used.
- `df.rowat(pos) → Series` — the same as `df.iloc[pos]`.
- `df.rowsat(positions) → DataFrame` — the same as `df.iloc[positions]`.
- `df.column(name) → Series` — the same as `df[name]`.
- `df.at(label, col)` — one cell, by label and column name.
- `df.iat(pos, col)` — one cell, by the positions of the row and the column.
- `df.shape() → List` — `[rows, columns]`.
- `df.nrows() → Integer` — the number of rows.
- `df.head(n: Integer = 5) → DataFrame` — the first `n` rows; for a negative `n`, all but the last `-n`.
- `df.tail(n: Integer = 5) → DataFrame` — the last `n` rows; for a negative `n`, all but the first `-n`.
- `df.slice(start: Integer, stop: Integer) → DataFrame` — the rows from `start` up to `stop`; throws if one
  does not exist (`df[start:stop]` does not).
- `df.assign(name, value) → DataFrame` — a copy with the column added.
- `df.rename(columns: Dict) → DataFrame` — rename columns, given as old name → new name.
- `df.drop(columns) → DataFrame` — remove a List of columns, or the one a String names; unknown names are
  ignored.
- `df.setindex(col) → DataFrame` — turn a column into the row labels.
- `df.resetindex() → DataFrame` — replace the row labels by 0, 1, 2, ....
- `df.sortvalues(by, ascending: Bool = True) → DataFrame` — sort the rows by a column; missing values come
  last in either direction.
- `df.fillna(value) → DataFrame` — replace missing values.
- `df.dropna() → DataFrame` — remove the rows that have one.
- `df.sum() → Series` — the sum of each numeric column.
- `df.mean() → Series` — the mean of each numeric column.
- `df.min() → Series` — the minimum of each numeric column.
- `df.max() → Series` — the maximum of each numeric column.
- `df.std() → Series` — the sample standard deviation of each numeric column.
- `df.count() → Series` — the number of non-missing values of **every** column.
- `df.apply(fn) → Series` — call `fn` with each numeric column as a Series and collect the results.
- `df.describe() → DataFrame` — `count`, `mean`, `std`, `min`, `median` and `max` of each numeric column.
- `df.groupby(by) → GroupBy` — group the rows by the values of a column.
- `df.merge(other: DataFrame, on, how: String = "inner") → DataFrame` — join, as the module function `merge`.
- `df.todict() → Dict` — column name → List of values.
- `df.torows() → List` — one Dict per row.
- `df.iterrows() → List` — `[label, Series]` per row.
- `df.tocsv() → String` — CSV text with a header row and without the row labels. A missing `None` becomes an
  empty cell. In a table with one column that cell is written as `""`, so the row is not a blank line and
  `readcsv` reads it back as `None`.
- `df.copy() → DataFrame` — a copy.

A column is *numeric* if it has at least one value and all its non-missing values are numbers or Bools. `==`
on two tables compares identity.

### GroupBy object

Groups are in first-seen order. Rows with a NaN key are dropped; `None` is a group of its own. `g.keys` is the
List of group keys, `g.groups` a Dict from each key to its row positions, `g.frame` the grouped table and
`g.by` the column name. The results are labelled by group key.

- `g.sum() → DataFrame` — the sum of each numeric column per group.
- `g.mean() → DataFrame` — the mean.
- `g.min() → DataFrame` — the minimum.
- `g.max() → DataFrame` — the maximum.
- `g.std() → DataFrame` — the sample standard deviation.
- `g.size() → Series` — the number of rows per group.
- `g.count() → DataFrame` — the number of **rows** per group, missing values included, repeated for every
  other column.
- `g.agg(spec: Dict) → DataFrame` — one reduction per column, as column → `"sum"`, `"mean"`, `"min"`, `"max"`,
  `"std"`, `"median"` or `"count"` (here the number of non-missing values).
- `g.apply(fn) → Series` — call `fn` with the table of each group and collect the results.

```kirito
var io = import("io")
var tb = import("tabular")

var df = tb.readcsv("name,dept,salary\nAda,eng,120\nAlan,eng,110\nGrace,ops,95\nEdsger,ops,130")
io.print(df[df["salary"] > 100]["name"].tolist())     # => ['Ada', 'Alan', 'Edsger']
io.print(df.groupby("dept").mean()["salary"].tolist()) # => [115.0, 112.5]
io.print(df.sortvalues("salary", ascending = False)["name"].tolist())
```

---

## tee

Copy output to several streams, for example everything printed into a log file as well.

- `Tee(primary, copies = None) → Tee` — a stream that writes to each copy first, then to `primary`. `copies`
  is a stream or a List of streams; `primary` may be `None`.
- `tee.stdout(copies)` — a context manager: inside the block `io.stdout` also writes to `copies`. The stream
  in place on entry is restored on exit (also when the same object is entered again inside its block), and the copies are flushed but not closed. An error while flushing reaches the caller.
- `tee.stderr(copies)` — the same for `io.stderr`.

### Tee object

A Tee can be made the standard output or error stream with `io.setstdout` / `io.setstderr`. As a context manager it
flushes on exit.

- `t.write(data) → Integer` — write to every stream; returns `len(data)`.
- `t.writelines(lines) → None` — write each element of an iterable.
- `t.flush() → None` — flush every stream that has a `flush`.
- `t.close() → None` — flush. The streams stay open.
- `t.streams() → List` — the streams in writing order.
- `t.primary` — the primary stream.
- `t.copies → List` — the copies.

```kirito
var io = import("io")
var tee = import("tee")
with io.open("session.log", "w") as f:
    with tee.stdout(f):
        io.print("appears on the console and in session.log")
# stdout is restored here
```

---

## tensor

Dense arrays with any number of dimensions, element-wise arithmetic with broadcasting, linear algebra, and
reverse-mode automatic differentiation. The element type (**dtype**) is `"Float"` (the default) or
`"Complex"`.

A tensor stores its numbers in one contiguous buffer and works on them in native loops, so for bulk arithmetic
it is far faster than a List. Convert once with `tensor.Tensor(numbers)`, compute with tensors, and read the
result with `t.tolist()`.

Operations return new tensors and never change their operands. Only [element assignment](#tensor-indexing)
changes a tensor in place. Reductions and products add up from left to right, so the same build gives
bit-identical results in every run. Everything runs on one CPU thread. A tensor has at most 67,108,864 (2²⁶)
elements and 64 dimensions. In an empty tensor the limit holds for the product of the dimensions that are not 0.

### Creating tensors

`dtype` is `"Float"` or `"Complex"` (`None` means Float). With `requiresgrad = True` the new tensor is a
variable for [automatic differentiation](#automatic-differentiation), which only Float tensors support;
`requiresgrad` is a Bool.

- `Tensor(data, dtype = None, requiresgrad = False) → Tensor` — from a nested List of numbers, all rows of
  equal length; the nesting gives the dimensions. A plain number gives a tensor with no dimensions (alias
  `tensor`).
- `zeros(shape: List, dtype = None, requiresgrad = False) → Tensor` — filled with 0.
- `ones(shape: List, dtype = None, requiresgrad = False) → Tensor` — filled with 1.
- `full(shape: List, value, dtype = None, requiresgrad = False) → Tensor` — filled with `value`.
- `eye(n: Integer, dtype = None, requiresgrad = False) → Tensor` — the n×n identity (alias `identity`).
- `arange([start, ]stop[, step]) → Tensor` — `start`, `start + step`, ... up to but excluding `stop`. Each
  element is computed as `start + i * step`, so rounding does not accumulate. A NaN argument, or a `start` and
  `stop` that are the same infinity, throws.
- `linspace(start: Number, stop: Number, num: Integer = 50) → Tensor` — `num` evenly spaced values, both ends
  included: the first is `start` and the last `stop`, even when the other is NaN or infinite.
- `zeroslike(t: Tensor) → Tensor` — zeros with the shape and dtype of `t`.
- `oneslike(t: Tensor) → Tensor` — ones likewise.
- `fulllike(t: Tensor, value: Number) → Tensor` — `value` likewise.

Elements of type `Complex` need `dtype = "Complex"`; it is not chosen automatically.

### Operators

`+ - * / % // **` and unary `-` work **element by element**; `*` is not the matrix product, which is `matmul`.
The right operand is a tensor or a number; the tensor must be on the left (`t * 2`, not `2 * t`). `%`, `//`
and `**` are Float only. A Float and a Complex operand give a Complex result. A zero divisor throws.

The shapes are **broadcast**: aligned from the right, two dimensions fit if they are equal or one of them is
1, and other shapes throw.

`< <= > >=` give a **mask**, a Float tensor of `1.0` and `0.0`. `==` and `!=` compare whole tensors and give a
Bool: equal means the same shape and exactly equal elements, and NaN equals nothing. Use `eq` for an
element-wise mask and `compare` for a tolerance. A tensor is unhashable, has no `len` and is not iterable.

### Tensor indexing

- `t[i, j]` — one Integer per dimension gives the element, fewer give the remaining sub-tensor. Negative
  indices count from the end.
- `t[a:b, :, ::2]` — slices select ranges, in any mix with Integers. `...` stands for all dimensions not
  mentioned, and `None` inserts a dimension of size 1: `t[..., 0]`, `t[None]`.
- `t[mask]` — the elements where a mask of the same shape is not zero, as a one-dimensional tensor:
  `t[t > 0]`.
- `t[[2, 0, 0]]` — the given rows, as a List of Integers for the first dimension.

Each of them returns a copy. An index out of range throws, a slice is cut to the valid range.

Assignment takes these forms:

- `t[i, j] = number` — one element, with one Integer per dimension.
- `t[i, :] = value` — a region described with at least one slice, `...` or `None`. `value` is a number for the
  whole region or a tensor of exactly its shape: there is no broadcasting, not even of a one-element tensor,
  and a List throws.

`t[i] = …` with fewer Integers than dimensions, and assignment through a mask or a List, throw; write
`t[i, :]`, or use `where`. A Float tensor does not accept Complex values. A tensor that tracks gradients
cannot be assigned to.

### Tensor object

Where a method takes an `axis`, a negative one counts from the end and one out of range throws. Without an
axis the method works on all elements, as one row in the case of `cumsum`, `cumprod` and `repeat`.

**Properties and conversion**

- `t.shape() → List` — the dimensions.
- `t.ndim() → Integer` — their number.
- `t.size() → Integer` — the number of elements.
- `t.dtype() → String` — `"Float"` or `"Complex"`.
- `t.item()` — the only element of a tensor of size 1, as a number; throws otherwise.
- `t.tolist() → List` — nested Lists.
- `t.astype(dtype: String) → Tensor` — convert; Complex to Float keeps the real part.
- `t.compare(other, reltol = 1e-9, abstol = 0.0) → Bool` — whether the shapes are equal and all elements
  close. Pass an `abstol` if zeros are expected. A negative or NaN tolerance throws, also when the shapes
  differ.

**Shape**

- `t.reshape(shape: List) → Tensor` — the same elements in another shape of the same size. `-1` is not
  supported.
- `t.flatten() → Tensor` — one-dimensional.
- `t.transpose() → Tensor` — reverse the order of the dimensions.
- `t.permute(axes: List) → Tensor` — reorder the dimensions; `axes` names each one once, a negative axis
  counting from the end.
- `t.swapaxes(axis1, axis2) → Tensor` — exchange two dimensions.
- `t.squeeze(axis = None) → Tensor` — remove a dimension of size 1, or all of them.
- `t.expanddims(axis) → Tensor` — insert a dimension of size 1.
- `t.broadcastto(shape: List) → Tensor` — repeat the elements to a larger shape, by the broadcasting rules.
- `t.flip(axis = None) → Tensor` — reverse the order along an axis, or along all.
- `t.repeat(count, axis = None) → Tensor` — repeat each element.
- `t.tile(reps: List) → Tensor` — repeat the whole tensor, with a count per dimension.
- `t.slice(start, stop, step = None, axis = 0) → Tensor` — a slice along one axis that keeps gradients. `None`
  means an open end.
- `t.take(indices: List, axis = 0) → Tensor` — the rows at the given indices along an axis; keeps gradients.

**Reductions**: without an `axis` they give a number, with one a tensor without that dimension.

- `t.sum(axis = None)` — the sum.
- `t.mean(axis = None)` — the mean.
- `t.prod(axis = None)` — the product.
- `t.min(axis = None)` — the minimum, NaN if there is a NaN.
- `t.max(axis = None)` — the maximum, likewise.
- `t.ptp(axis = None)` — the maximum minus the minimum.
- `t.argmin(axis = None)` — the index of the first minimum: an Integer, or with an axis a Float tensor. A NaN
  counts as the extreme.
- `t.argmax(axis = None)` — the index of the first maximum, likewise.
- `t.median(axis = None)` — the median. NaN sorts last.
- `t.var(axis = None, ddof = 0)` — the variance, divided by n − `ddof`.
- `t.std(axis = None, ddof = 0)` — its square root.
- `t.all(axis = None)` — whether all elements are non-zero: a Bool, or with an axis a mask.
- `t.any(axis = None)` — whether any is.
- `t.cumsum(axis = None) → Tensor` — running sums, in the same shape.
- `t.cumprod(axis = None) → Tensor` — running products.

Over zero elements, `sum` gives 0, `prod` 1, `all` true and `any` false. The other reductions throw.

**Comparison, logic and selection**

- `t.eq(other) → Tensor` — a mask of equal elements; `other` is a tensor or a number.
- `t.ne(other) → Tensor` — not equal.
- `t.lt(other) → Tensor` — less, the same as `<`.
- `t.le(other) → Tensor` — less or equal.
- `t.gt(other) → Tensor` — greater.
- `t.ge(other) → Tensor` — greater or equal.
- `t.logicaland(other: Tensor) → Tensor` — 1 where both elements are non-zero.
- `t.logicalor(other: Tensor) → Tensor` — 1 where either is.
- `t.logicalxor(other: Tensor) → Tensor` — 1 where exactly one is.
- `t.logicalnot() → Tensor` — 1 where the element is zero.
- `t.maximum(other: Tensor) → Tensor` — the larger of each pair. NaN wins.
- `t.minimum(other: Tensor) → Tensor` — the smaller of each pair. NaN wins.
- `t.clip(lo, hi) → Tensor` — limit the elements to `lo`..`hi`, both required; throws if `lo > hi`.
- `t.sort(axis = None) → Tensor` — sort along an axis, the last by default. NaN comes last.
- `t.argsort(axis = None) → Tensor` — the indices that would sort it.

**Products and mapping**

- `t.matmul(other: Tensor) → Tensor` — the matrix product. Both need at least two dimensions; leading ones are
  broadcast as a batch.
- `t.dot(other: Tensor)` — the product of two one-dimensional tensors, as a number. It does not conjugate: for
  the inner product of Complex tensors use `t.conj().dot(other)`.
- `t.apply(fn) → Tensor` — call a Kirito function for each element; much slower than the methods below.

**Element-wise mathematics** (Float only)

- `t.exp() → Tensor`
- `t.log() → Tensor`
- `t.log2() → Tensor`
- `t.log10() → Tensor`
- `t.sqrt() → Tensor`
- `t.cbrt() → Tensor`
- `t.square() → Tensor`
- `t.reciprocal() → Tensor` — `1 / x`.
- `t.pow(p) → Tensor` — the same as `t ** p` for a number `p`.
- `t.abs() → Tensor`
- `t.sign() → Tensor` — `-1`, `0` or `1`.
- `t.floor() → Tensor`
- `t.ceil() → Tensor`
- `t.trunc() → Tensor`
- `t.round() → Tensor` — round half away from zero, like the builtin `round`.
- `t.sin() → Tensor`
- `t.cos() → Tensor`
- `t.tan() → Tensor`
- `t.asin() → Tensor`
- `t.acos() → Tensor`
- `t.atan() → Tensor`
- `t.sinh() → Tensor`
- `t.cosh() → Tensor`
- `t.tanh() → Tensor`
- `t.asinh() → Tensor`
- `t.acosh() → Tensor`
- `t.atanh() → Tensor`
- `t.erf() → Tensor` — the error function.
- `t.relu() → Tensor` — `max(x, 0)`.
- `t.sigmoid() → Tensor` — `1 / (1 + exp(-x))`.
- `t.softplus() → Tensor` — `log(1 + exp(x))`, without overflow.

An element outside the domain throws a `math domain error`, as in [`math`](#math); NaN passes through, and
overflow gives `inf`.

**Complex parts**

- `t.real() → Tensor` — the real parts, as Float.
- `t.imag() → Tensor` — the imaginary parts, as Float.
- `t.angle() → Tensor` — the phase angles, as Float: for a Float tensor `0` or, for a negative element, π.
- `t.conj() → Tensor` — the conjugate (alias `t.conjugate()`); a copy for a Float tensor.

**Gradients**: see [automatic differentiation](#automatic-differentiation).

- `t.requiresgrad([flag])` — without an argument (or `None`), whether `t` tracks gradients. `True` makes it a
  variable, `False` cuts it off; another flag throws.
- `t.grad → Tensor` — the accumulated gradient, or `None`.
- `t.backward(seed = None) → None` — compute gradients.
- `t.zerograd() → None` — reset `t.grad` to `None`.
- `t.detach() → Tensor` — a copy that does not track gradients.

**Complex tensors** support creation, `+ - * /`, whole-tensor `==` and `!=`, indexing, the shape methods,
`sum`, `mean`, `prod`, `cumsum`, `cumprod`, `matmul`, `dot`, `apply`, `compare` and the complex parts, and of
the functions below `concatenate`, `stack`, `split`, `tensordot`, `contract`, `inner`, `det`, `inv`, `solve`,
`trace` and `nonzero`. Everything else throws on them.

### Joining, splitting and selecting

- `concatenate(tensors: List, axis: Integer = 0) → Tensor` — join along an existing dimension (alias
  `concat`).
- `stack(tensors: List, axis: Integer = 0) → Tensor` — join tensors of equal shape along a new dimension.
- `split(t: Tensor, sections, axis: Integer = 0) → List` — the inverse of `concatenate`. `sections` is the
  number of equal parts, or a List of sizes that add up to the length of the axis.
- `where(cond: Tensor, a: Tensor, b: Tensor) → Tensor` — the element of `a` where `cond` is not zero, else
  that of `b`; the three broadcast against each other.
- `diag(t: Tensor, k: Integer = 0) → Tensor` — a diagonal matrix from a one-dimensional tensor, or the `k`-th
  diagonal of a matrix.
- `tril(t: Tensor, k: Integer = 0) → Tensor` — the lower triangle, up to the `k`-th diagonal.
- `triu(t: Tensor, k: Integer = 0) → Tensor` — the upper triangle, from the `k`-th diagonal.
- `unique(t: Tensor) → Tensor` — the distinct elements, sorted.
- `nonzero(t: Tensor) → List` — the positions of the non-zero elements: one tensor of indices per dimension.
- `searchsorted(a: Tensor, v)` — where to insert `v` into the sorted one-dimensional `a`, at the leftmost
  position: an Integer for a number, a tensor for a tensor. `a` must be in ascending order (NaN last); that is
  not checked, and for an unsorted `a` the result is meaningless. Each value takes O(log n).

### Linear algebra

- `solve(a: Tensor, b: Tensor) → Tensor` — the solution `x` of `a x = b`. `b` is a vector, or a matrix with
  one right-hand side per column. It factorizes `a` (LU with partial pivoting, O(n³)): faster than
  `inv(a).matmul(b)` and at least as accurate. Throws if `a` is singular.
- `inv(t: Tensor) → Tensor` — the inverse; throws if singular.
- `det(t: Tensor)` — the determinant, as a number: the product of the LU pivots, `0.0` only when a pivot is
  exactly zero.
- `trace(t: Tensor)` — the sum of the diagonal, as a number.
- `norm(t: Tensor, ord: Number = 2) → Float` — the vector norm of **all elements**; for a matrix and `ord = 2`
  the Frobenius norm. `0` counts the non-zero elements, `math.inf` gives the largest magnitude and
  `-math.inf` the smallest; any other `ord` gives `(Σ |xᵢ|^ord)^(1/ord)`. The norm of an empty Tensor is `0.0`
  for an `ord` ≥ 0 and for `-math.inf` (where the smallest of no magnitudes is taken as `0.0`), and `inf` for a
  negative finite `ord`. The 2-norm never overflows or underflows on its own, as for
  [`Matrix.norm`](#matrix-object).
- `outer(a: Tensor, b: Tensor) → Tensor` — all products of an element of `a` and one of `b`, as a matrix.
- `inner(a: Tensor, b: Tensor) → Tensor` — the sum of products over the last dimension of both.
- `kron(a: Tensor, b: Tensor) → Tensor` — the Kronecker product of two matrices.
- `cross(a: Tensor, b: Tensor) → Tensor` — the cross product of two 3-element vectors.
- `tensordot(a: Tensor, b: Tensor, axes = 2) → Tensor` — sum the products over chosen axes: the last `N` of
  `a` and the first `N` of `b` for an Integer (`0` gives all products, `1` the matrix product), or the axes
  named by a pair `[a-axes, b-axes]`, each an Integer or a List.
- `contract(a: Tensor, b: Tensor, aaxes, baxes) → Tensor` — `tensordot` with the two axis lists as separate
  arguments.
- `einsum(spec: String, *tensors) → Tensor` — Einstein summation, such as `einsum("ij,jk->ik", a, b)`. Without
  `->` the result has the labels that occur once, in alphabetical order. A label is an ASCII letter and may
  not be repeated in the output; spaces are ignored, `...` is not supported, and any other character throws.

A result without dimensions is a tensor; `item()` gives the number. `solve`, `inv`, `det` and `trace` need a
square matrix. `solve` and `inv` count a matrix as singular, and throw `matrix is singular (no inverse)`, if a pivot
is smaller than 10⁻¹⁵ times its largest element: the answer would be mostly rounding noise. `det` has no such
threshold (`det` of `[[1, 0], [0, 1e-16]]` is `1e-16`, though `inv` refuses it); as a product of Floats it can
overflow to `inf` or underflow to `0.0`, and a singular matrix whose elimination rounds can give a tiny non-zero
value (`det` of `[[1, 2, 3], [4, 5, 6], [7, 8, 9]]` is `6.66e-16`), as in NumPy. A matrix that contains NaN or an infinity throws.

### Automatic differentiation

Mark the variables with `requiresgrad = True` or `t.requiresgrad(True)`. Differentiable operations on them
record how the result was computed, and `result.backward()` adds the derivative of the result with respect to
each variable to its `grad`.

- `nograd()` — a context manager: inside `with tensor.nograd():` nothing is recorded.

`backward()` needs a result with a single element; for a larger one pass a `seed` tensor of its shape, the
weight of each element. Gradients **accumulate** over calls, so call `zerograd()` between steps. While
gradients are tracked, `sum` and `mean` of all elements return a tensor without dimensions instead of a
number, so that the computation can continue. A tensor that tracks gradients must be detached before it can be
serialized or copied.

Tensors are not updated in place: compute a new tensor inside `nograd()` and mark it as a variable again, as
below. The [tensors lesson](bonus-05-tensors.html#why-the-update-rebinds-tensors-are-immutable) explains why.

**Differentiable operations** are `+ - * / **` and unary `-`, `matmul`, `tensordot`, `contract`, `inner`,
`sum`, `mean`, `cumsum`, the shape methods except `repeat` and `tile`, `concatenate`, `stack`, `split`,
`where`, `clip`, `maximum`, `minimum`, and the element-wise mathematics (with a zero gradient for `sign` and
the rounding functions).

Everything else returns a result that does not track gradients. Most of these operations print a warning the
first time that happens. The exceptions, which are silent, are reading a single element (`t[0, 1]`),
comparisons and logic, and `tolist`. Indexing that gives a row or a sub-tensor (`t[0]`) warns: use `slice` and
`take` instead to keep the gradient.

```kirito
var io = import("io")
var T = import("tensor")

# fit y = 2x + 1 by gradient descent
var xs = T.Tensor([[0], [1], [2], [3]])
var ys = T.Tensor([[1], [3], [5], [7]])
var w = T.zeros([1, 1], requiresgrad = True)
var b = T.zeros([1, 1], requiresgrad = True)
var step = 0
while step < 500:
    var loss = (xs.matmul(w) + b - ys).square().mean()
    w.zerograd()
    b.zerograd()
    loss.backward()
    with T.nograd():
        w = w - w.grad * 0.05
        b = b - b.grad * 0.05
    w.requiresgrad(True)
    b.requiresgrad(True)
    step = step + 1
io.print(w[0, 0], b[0, 0])      # ~ 2.0  ~ 1.0
```

---

## textwrap

- `wrap(text: String, width: Integer = 70) → List` — break the text into lines of at most `width` characters;
  `width` must be at least 1.
  Words are separated by **spaces**; runs of them are collapsed. Tabs and newlines count as ordinary
  characters, so wrap paragraph by paragraph. A word longer than `width` gets a line of its own.
- `fill(text: String, width: Integer = 70) → String` — the same, joined with newlines.
- `indent(text: String, prefix: String) → String` — put `prefix` before every line that is not empty.
- `dedent(text: String) → String` — remove the spaces and tabs that all lines have in common at their start.
  Lines of only white space do not count and become empty.

---

## time

Clocks and calendar time. All calendar functions use UTC; there are no time zones.

- `time() → Float` — seconds since 1970-01-01 UTC. The clock can be adjusted: use `monotonic` to measure.
- `timens() → Integer` — the same in nanoseconds.
- `monotonic() → Float` — seconds on a clock that never goes back, with an arbitrary start.
- `perfcounterns() → Integer` — nanoseconds on that clock.
- `sleep(seconds: Number) → None` — pause. Zero and negative values return at once; NaN, infinity and more
  than 10⁹ throw.
- `now() → DateTime` — the current time.
- `datetime(timestamp = None) → DateTime` — from seconds since 1970 (a fraction is cut off), or the current
  time.
- `make(year: Integer, month: Integer, day: Integer, hour: Integer = 0, minute: Integer = 0, second: Integer = 0) → DateTime`
  — from its parts. A part outside its range carries over: month 13 is January of the next year, day 32 of
  January is 1 February.
- `strptime(text: String, format: String) → DateTime` — parse a text. The format may contain `%Y %m %d %H %M
  %S` and `%%`; anything else must match exactly. An impossible date, an unknown directive and surplus text
  throw (an unknown directive as `strptime: text does not match format`). Missing parts default to 1900-01-01
  00:00:00.

### DateTime object

An immutable point in time with a resolution of one second, for the years −9999 to 9999 (others throw).

- `dt.year → Integer` — the year.
- `dt.month → Integer` — the month, 1–12.
- `dt.day → Integer` — the day of the month, 1–31.
- `dt.hour → Integer` — the hour, 0–23.
- `dt.minute → Integer` — the minute.
- `dt.second → Integer` — the second.
- `dt.weekday → Integer` — the day of the week, **0 = Sunday** to 6 = Saturday.
- `dt.yearday → Integer` — the day of the year, from 1.
- `dt.timestamp → Integer` — seconds since 1970.
- `dt.iso() → String` — `"2024-01-31T12:00:00"`, without a zone (alias `dt.isoformat()`).
- `dt.format(fmt: String) → String` — format with the directives of C's `strftime`, such as
  `%Y-%m-%d %H:%M:%S`, `%A`, `%b` and `%j`. The result is the same on every platform: names are English, the
  zone is UTC (`%Z` is `UTC`, `%z` is `+0000`), and the extensions of the GNU C library work: `%s` (the
  timestamp), `%k`, `%l` and `%P`, the flags `_ - 0 ^ #` and a width, as in `%-d`, `%^a` and `%6Y`. An unknown
  directive stays in the text as it is.
- `dt.add(seconds: Number) → DateTime` — a later time (a fraction is cut off).
- `dt.sub(seconds: Number) → DateTime` — an earlier time.
- `dt.diff(other: DateTime) → Integer` — `dt - other` in seconds.

Times compare with `==` and can be `Dict` keys and `Set` members, but have no other operators: compare
`dt.timestamp` to order them. They can be serialized.

---

## xml

A small XML reader and writer. It handles elements, attributes, text, CDATA and the standard and numeric
entities, and skips comments, declarations and `DOCTYPE`. There is no support for namespaces, validation or
custom entities.

- `parse(text: String) → Element` — the root element, or `None` if there is none (alias `fromstring`).
- `tostring(element: Element) → String` — write an element with everything in it.
- `Element(tag: String, attrib: Dict = None) → Element` — a new element with the given attributes.

The parser is **lenient**: it never throws on malformed markup but does its best, closing unclosed elements
and ignoring the names in end tags. An unknown entity, a malformed numeric one (`&#xZZ;`) and a stray `&` are kept
as text. Of several top-level elements the last is returned. Do not use it to check that a document is valid.

Characters XML 1.0 forbids are refused both ways, so a document read or written is one other XML software can
read: the C0 controls but tab, newline and carriage return (U+0000–U+0008, U+000B, U+000C, U+000E–U+001F), the
surrogates (U+D800–U+DFFF), U+FFFE and U+FFFF, and anything beyond U+10FFFF. A character reference naming one
(`&#0;`, `&#xFFFE;`, `&#1114112;`) throws `xml: the character reference '&#0;' names U+0000, a character XML 1.0
forbids`, and `tostring` throws `xml.tostring: <where> holds U+0001, a character XML 1.0 forbids` when an
element's text, the text after it or an attribute value holds one.

### Element object

- `e.tag → String` — the name.
- `e.attrib → Dict` — the attributes.
- `e.text → String` — the text before the first child, `""` if there is none.
- `e.tail → String` — the text after this element, up to the next one.
- `e.children → List` — the child elements. `len(e)`, `e[i]` and iteration use it.
- `e.get(key, default = None)` — an attribute.
- `e.find(tag: String) → Element` — the first child with that name, or `None`. Deeper descendants are not
  searched.
- `e.findall(tag: String) → List` — all children with that name.
- `e.findtext(tag: String, default = "")` — the text of the first such child.
- `e.itertext() → List` — all texts in the element and its descendants, in document order.
- `e.tostring() → String` — write the element; `String(e)` does the same.

The attributes and the List of children may be changed to build or edit a document. Text is escaped on
writing — a carriage return as `&#13;`, and in attribute values also a newline and a tab as `&#10;` and
`&#9;`, so that every XML parser reads the same text back — and an empty element is written as `<tag />`.

```kirito
var io = import("io")
var xml = import("xml")

var root = xml.parse("<books><book id='1'><title>The Hobbit</title></book>" +
                     "<book id='2'><title>SICP</title></book></books>")
for book in root.findall("book"):
    io.print(book.get("id") + ": " + book.findtext("title"))
# 1: The Hobbit
# 2: SICP
io.print(xml.tostring(root.find("book")))   # => <book id="1"><title>The Hobbit</title></book>
```

---

## zlib

DEFLATE compression. Each function takes a **String (its UTF-8 bytes) or a [`Bytes`](types.html#bytes)** and
returns **Bytes**; `.decode()` turns decompressed text back into a String. For the gzip format see
[`gzip`](#gzip).

- `compress(data) → Bytes` — compress in the zlib format (RFC 1950).
- `decompress(data) → Bytes` — decompress it and verify the checksum.
- `deflate(data) → Bytes` — compress to a bare DEFLATE stream (RFC 1951), without header and
  checksum.
- `inflate(data) → Bytes` — decompress one.

Corrupt data throws, and so do surplus bytes after the stream and a result of more than 256 MiB.

```kirito
var io = import("io")
var zlib = import("zlib")
var packed = zlib.compress("héllo")
io.print(type(packed), zlib.decompress(packed).decode())   # => Bytes héllo
```
