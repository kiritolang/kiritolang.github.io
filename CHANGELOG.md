# Changelog

Notable changes per release, newest first. Versions follow [semantic versioning](https://semver.org).

## 2.0.0 (unreleased)

### Breaking

- A shorthand class is no end of a range in a regex class, at either end: `[\d-z]` throws `bad character range in
  class (a shorthand class cannot be a range endpoint)` as `[a-\d]` did (Python rejects both); it was read as a
  digit, `-` or `z`. A `-` first or last stays literal: `[\d-]`, `[-\d]`.
- `semver` follows SemVer 2.0 on leading zeros: `01.2.3`, `1.02.3` and the numeric prerelease identifier of
  `1.2.3-01` throw `invalid version '<s>': numeric identifier '<digits>' has a leading zero`, also in a range
  (which is then invalid). `0`, `1.2.3-0`, `1.2.3-0a` and build metadata such as `1.2.3+001` stay valid.
- `tensor.det`, `Matrix.determinant` and `ComplexMatrix.determinant` are the product of the LU pivots, `0.0`
  only for an exactly zero pivot, as in NumPy: `det([[1e-200, 0], [0, 2]])` is `2e-200` and `det` of
  `diag(1, 1e-16)` is `1e-16` (both were `0.0`, as a pivot below 10⁻¹⁵ times the largest element counted as
  zero). `solve` and `inverse` keep that threshold and still refuse such a matrix as singular.
- `xml.parse` throws on a character reference to a character XML 1.0 forbids (a C0 control but tab, newline
  and carriage return, a surrogate, U+FFFE, U+FFFF or one beyond U+10FFFF): `&#0;` became a NUL, which
  `tostring` wrote out raw, and the others were kept as text. `tostring` throws when text or an attribute
  value holds such a character, so what it writes is always well-formed.
- C++ API: `tensor::Tensor<T>` has no default constructor; it made a shape `{}` (a scalar) with no element, so
  `at({})` read past the buffer. Name the shape: `Tensor<T>(Shape{})` is the scalar 0, `Tensor<T>(Shape{0})` empty.
  `tensor::scalarOp` with an operator other than `+ - * /` throws `scalarOp: unknown operator '<c>'`; it returned
  an unchanged copy.
- A starred target needs another target beside it: `var *a = x`, `*a = x` and `for *a in xs:` (also with a trailing
  comma) are rejected before the program runs with `a starred target needs at least one other target beside it`.
  `var *a = x` and `for *a in xs:` used to copy the iterable; `*a = x` was an invalid assignment target, only when
  it ran. Copy an iterable with `List(x)`.
- A missing Dict key read with `d[k]` throws `Dict has no key '<k>'` (was `key not found: <k>`), the message
  the C++ `Dict::at`, `Dict::operator[]`, `Value::at` and `Value::get` give too: one message for every way of
  reading it, from one place (`Dict::at(1)` said `key not found: 1` while `Dict::at(Value(vm, 1))` said `Dict
  has no key '1'`). `d.pop(k)` and `d.remove(k)` say it after their name, `pop: Dict has no key 'k'` (were
  `pop: key not found`, which named no key, and `key not found: k`).
- A source that ends inside a `(`, `[` or `{` is reported at that bracket: `'(' was never closed` at its
  line and column (the innermost one when several are open). It was reported at the end of the file with
  whatever the parser expected there (`expected ')'`, `expected an expression`, ...), often lines below.
- An index past either end names the sequence, the index and the length, from one helper: `List index 7 out of
  range for length 3` (also String, Bytes, `range`, `List.pop`, `deque`, the C++ `List`/`String`/`Bytes`
  accessors and `Value::at`); it was a bare `index out of range`. `<T> index must be Integer, not '<U>'` names
  the List or String too. `.format` says `format index 2 out of range for 1 argument(s)`. `tabular` checks a
  position itself: `Series index`, `Series.iat index`, `DataFrame row index` (`iloc`, `rowat`, `rowsat`) and
  `DataFrame.iat row`/`column index ... out of range for length <n>`, where a List's error named no table.
- An argument of the wrong type to a String or List method names the method, the parameter and the type it
  got: `"ab".find("a", "0")` throws `find start expected Integer, got 'String'` (was `start expects an
  Integer`), `split sep expected String, got 'Integer'` (was `split requires a String`), likewise
  `ljust width`, `insert index`, `pop index`, `index start`, `join element` and `String apply result`;
  `levenshtein` adds `, got '<T>'`. One helper words them all, the one the C++ `Value::as...` accessors use.
- `sum` names the type it cannot add: `sum expects numbers, got 'String'` and `sum start must be a number, got
  'List'` (they named none). Bytes is refused the same way; it was reported by Bytes' own `+` (`can only
  concatenate Bytes to Bytes, not 'Integer'`), and the self-hosted interpreter already said `got 'Bytes'`.
  The self-hosted interpreter took a `None` start for 0; it throws `sum start must be a number, got 'None'`.
- `tabular`: a column the table lacks is named with the operation, as a Series' missing label is:
  `df["nope"]` throws `DataFrame: no column 'nope'` (was `Dict has no key 'nope'`), likewise `df[[...]]`,
  `DataFrame.column`/`at`/`sortvalues`/`setindex`/`groupby` and `GroupBy.agg` (was `agg: unknown column`).
  `GroupBy.agg: unknown reduction ...` names the class too.
- `parallel`: `Lock.acquire`, `Semaphore.acquire` and `Queue.put`/`get` with `block = False` and a `timeout`
  throw `<op>: a timeout needs block = True`; the timeout was ignored.
- C++ API: `createSemaphore` with a negative count and `createBarrier` (or `Barrier`) with fewer than 1 party
  throw, as the Kirito constructors do; a negative count was accepted and too few parties were taken as 1.
- An `_init_` that returns anything but `None` throws `_init_() should return None, got '<T>'` when the class is
  called; the value was dropped unseen.
- A module made from Kirito source (a `.ki` file, a bundled module written in Kirito, `registerSourceModule`) is
  live: `m.x` reads the module's variable as it is now, so a module function that rebinds it is seen from outside
  (`m.x` was a copy taken when the module finished loading). Assigning a member from outside throws `cannot assign
  to 'x' of module 'm' from outside it: …`; it changed only the copy, never what the module's code read. C++: such a
  module's `ModuleValue::members` is empty; read it with `member(vm, name)` / `memberList(vm)` or `getAttr`.
- No module can have a member assigned from Kirito, native ones included: `io.stdout = f` throws the same error.
  The standard streams are replaced with the new `io.setstdout(stream)`, `io.setstderr(stream)` and
  `io.setstdin(stream)`, which return the stream they replace (`var old = io.setstdout(f)` …
  `discard io.setstdout(old)`). `tee.stdout`/`tee.stderr` use them. A C++ embedder still sets a native module's
  members with `setMember`.
- A class's variables are read live the same way: a method that rebinds one (`count = count + 1`) is seen through
  every instance (they read a copy taken when the class was built). `Class.x = v` throws `cannot assign to 'x' of
  class 'Class' from outside it: …` (it said `type 'Class' has no attribute 'x'`).
- C++ API: `installStandardLibrary()` and `installBuiltins()` are private; the constructor installs both. A
  second call replaced every module an embedder had registered under a standard name, such as a disabled
  `sys`, or every builtin replaced with `registerGlobal`.
- C++ API: `setMaxCallDepth(0)` and `setMaxStackBytes(0)` throw `<setter>: the limit must be at least 1, got
  0`; 0 made every call fail. The dispatcher's `setMaxCallDepth(0)` means the default for the main VM too (it
  was 0 there and the default in workers).
- C++ API: `setGcThreshold(0)` collected at every allocation, and a threshold above `SIZE_MAX / 8` wrapped its
  major interval; both throw (`KiritoVM::maxGcThreshold()`). The dispatcher's `setGcThreshold(0)` still pins
  nothing. `ki --gc-threshold` with something that is not a positive number (it was ignored) or above the
  maximum, and `KIRITO_GC_THRESHOLD` above the maximum, are a usage error.
- `KIRITO_HASH_SEED` was read without a check: `bad` and `""` gave seed 0, `-1` wrapped, `010` was octal and a
  value past 2**64 - 1 saturated. An invalid value is now a usage error (exit 2) naming the variable; an empty
  one counts as unset. Workers read it while another could run `sys.setenv`; `ki` now reads it once and gives
  it to every worker, and the library reads no environment (`KiritoVM(seed)`, `KiritoDispatcher(seed)`).
- `--lib=` and `--lib ""` added an empty import directory; they are a usage error, as `--lib` alone is.
  `ki --lib FILE`, a file where the directory goes, took the file as a directory (`ki --lib main.ki` started the
  REPL), and a directory that does not exist was accepted silently; both are usage errors too. A `KIRITO_PATH`
  entry that does not exist is still skipped.
- **Integer overflow throws.** `+ - * // **`, unary `-`, `abs`, `sum`, `divmod` and the index of `enumerate`
  throw `integer overflow: … is out of the Integer range` instead of wrapping at 64 bits. Use `int.BigInt` for
  exact results of any size and the new `bits` module for arithmetic that wraps on purpose.
- An integer literal above 9223372036854775807, in any base, is a compile error; `-9223372036854775808` still
  works. `Integer("0x…")` above that range throws like a decimal string; it was read as a negative bit
  pattern.
- C++ API: an unsigned value above 2⁶³ − 1 passed to `Value`, `Integer` or a container throws instead of
  becoming a negative Integer.
- C++ API: a String made from bytes that are not UTF-8 throws `'utf-8' codec can't decode the bytes of a new
  String at byte <n>: invalid UTF-8 byte sequence`: `makeString`, `Value(vm, text)`, `String(vm, text)`,
  strings in container initializers and `call({...})`, and `StrVal` itself. `setArgs` names the argument. They
  made a String that later operations corrupted.
- Import order: the standard library first (a local `json.ki` never replaces `json`), then the script's own
  directory, the current directory, `--lib`, `KIRITO_PATH` and the installed packages. The current directory
  came before the script's directory, which came last.
- A positional argument after a keyword argument is a compile error for every call (it was a run-time error).
- `isinstance(x, "name")` and `catch "name"` throw for a type name that names no type or class; a typo was
  silently never matched.
- At most 1000 nested calls (was 3000, of which only about 1800 were reachable before the stack limit); a
  sanitizer build keeps 350.
- A nested function can no longer rebind a variable captured from an enclosing function; it is a compile
  error. Mutate a captured container, or return the value.
- The `Any` annotation is gone: omit the annotation to accept any value.
- Every annotation must name a real type or class: the names `isinstance` accepts, now with `iterator` and
  `Super`. An unknown name, or a global that is no type (`x: len`), is a compile error; a `var` that holds no
  type (`var n = 5` then `x: n`) throws `unknown type 'n' in annotation` at the first value it refuses.
- NaN is rejected as a `Dict` or `Set` key, and `Set` reads (`in`, `contains`, `discard`) throw on an
  unhashable value.
- `Tensor.round()` rounds half away from zero, like the built-in `round()`.
- `copy.copy` and `copy.deepcopy` throw on a value that cannot be copied instead of returning the original.
- `csv`: a quote opens a quoted field only at the start of the field (RFC 4180).
- `itertools.permutations` and `combinations` throw on a negative `r`.
- `tabular`: `Series.astype` throws on an unknown dtype, and `DataFrame(index=...)` checks the index length.
- `int.isprobableprime` uses 40 rounds by default (was 25).
- Float `//` is the exact floor and agrees with `%`: `1.0 // 0.1` is `9.0`, not `10.0`. `inf // x` is NaN.
- `net`: an unknown request option, or one of the wrong type, throws. It was ignored, also `{"verify": "no"}`.
- `net`: a response that is cut short, malformed or not HTTP throws. It was returned as a success.
- `net`: a method, header name, cookie or URL with characters that would change the request throws.
- `semver` rejects ranges that are not versions, such as `x-feature`, `1.0-maintenance`, `0x1.5.0` and a lone
  `>=`. They matched nothing or everything, and `kpm install o/r@x-feature` took the highest tag, not the
  branch.
- An empty `collections` `deque`, `Counter` or `defaultdict` is falsy.
- `tabular.readcsv` keeps whole numbers that do not fit an Integer as Strings. As Floats they lost digits.
- `arg` rejects an argument named `"rest"`, which the surplus positionals overwrote, an empty name, a name
  declared twice, and names or arguments that are not Strings. A flag or option named `help` throws when
  declared: `-h` and `--help` always showed the help, so it could never be set. Any other name starting with
  `h` is allowed and has no short form. A value given to a flag (`--loud=0`) is ignored with a warning; it was
  ignored silently. A flag or option whose name contains `=` throws when declared: `--a=b` is the name `a`
  with the value `b`, so it could never be set.
- `itertools.count` near the Integer range returns its elements: the step past the last one threw `integer
  overflow`, and a span wider than the range said `integer overflow` instead of `result too large`.
- `itertools.product` and `csv.format` take lazy and one-shot iterables, as documented: a `map` threw
  `has no length`, and `product` read a one-shot pool once per row.
- `tabular` `head` and `tail` with a negative `n` follow pandas for Series and DataFrame alike: `head(-k)` is all
  but the last `k` rows, `tail(-k)` all but the first `k`. `DataFrame.head(-k)` and both `tail(-k)` gave no rows.
- `tee.stdout` and `tee.stderr` entered again inside their own block left the stream hooked after the outer
  block; each exit now restores the stream in place at its entry.
- The public functions of the modules written in Kirito check the types of their arguments:
  `textwrap.wrap(5)` says `argument 'text' must be String, got Integer`, `csv.formatrow("abc")` throws
  instead of writing `a,b,c`, and `semver.valid(5)` and `semver.satisfies("1.0.0", 5)` throw instead of
  returning `None` and `False`. A `semver` number beyond the Integer range says `invalid version`.
- `itertools.count`, `repeat` and `cycle` throw past 10,000,000 elements, and `count` throws on a Float step
  too small to advance; they grew until memory ran out. `combinations` with a Float `r` throws.
- `itertools.count` with a NaN `start`, `step` or `stop` throws (`itertools.count: step must not be NaN`); it
  returned `[]`.
- A failed write, `flush` or `close` names the system's reason: `write failed: /dev/full: No space left on device`
  (it said only `write failed: /dev/full`).
- `textwrap.wrap` with a width below 1 throws (`argument 'width' must be at least 1, got 0`); it put one word
  per line.
- `json.stringify` throws on a `Dict` with two keys of the same text, such as `1` and `"1"`, and on a negative
  `indent`, which wrote compact text.
- `sys.createprocess` and `sys.shell`: a child process inherits only its three standard streams, and a
  `timeout` also covers output kept open by a program left in the background. A negative `timeout` throws;
  `0` means no limit.
- `xs.sort()` throws if the key function or `_lt_` changes `xs`. The change was silently lost.
- A format spec with a `.` but no precision is an error. It counted as a precision of 0.
- `kpm` sends tokens only to github.com and gitlab.com. List self-hosted instances in `KPM_TOKEN_HOSTS`.
- A method of a built-in or library type given more positional arguments than it takes throws, as a builtin
  function does: `"a b".split(" ", 1, 2)` and `d.get(k, 1, 2)` used to drop the extra ones, and so did
  `io.input("a", "b")` and `io.read(1, 2)`. `String.format` and a regex match's `group(i, j, ...)` still take
  any number.
- `Dict(d)` of a Dict copies it; it used to split each key into a pair.
- `"}".format()` throws `single '}' in format string`, and `"{}".format(1, 2)` throws `format: argument 1 is
  not used`: an argument no field names was dropped silently.
- `min`/`max`: `default` beside several positional values throws, and so does a call with no values.
- `Bytes(x, encoding)` throws unless `x` is a String; the encoding used to be ignored.
- `.compare` throws on a negative or NaN tolerance, on every type that has it: Integer, Float, Complex,
  ComplexMatrix, Matrix and Tensor (the last four accepted one).
- `serialize` and `dump` refuse an instance of a class that defines `_getstate_` but no `_setstate_` when it
  is stored (`cannot serialize '<name>': ...`), before anything is written. It was stored, and only the load
  failed, so `save` replaced a good file with one that could not be read back. Loading such an old blob still
  throws `cannot deserialize '<name>': ...`.
- `save` and `load` of `serialize` and `dump` say `could not open file '<path>': <reason>`, as `io.open`
  does, instead of `could not open file for saving` / `for loading`.
- `regex._cache` and `tensor._grad` are gone: the pattern cache and the grad mode are no longer module
  members, and `RegexCache` and `TensorGradFlag` are no longer type names for `isinstance` or `catch`.
  Assigning to either member crashed the interpreter at the next regex or tensor operation (`re._cache = 5`
  then `re.match(...)` was a segmentation fault), or turned gradient tracking off for good: the C++ read the
  member back with an unchecked cast.
- `format`: `#` works only with `b`, `o`, `x` and `X`, and a Bool with a number type throws (a Bool is not a
  number); both used to be accepted.
- An empty Set prints `Set()`, no longer `{}` like an empty Dict.
- `Float("1e400")` is `inf`, like the literal; `Float("nan(1)")` throws.
- The bit builtins `bitand`, `bitor`, `bitxor`, `bitnot`, `shl` and `shr` moved to the new `bits` module
  (`bits.shl(1, 8)`); the global names are gone. On Integers `bits.shl` throws when the result leaves the
  Integer range (`shl(1, 63)` was `-2**63`, `shl(1, 64)` was `0`); a `bits` type wraps instead.
- Tensor region assignment does not broadcast a one-element tensor: `a[:, 0] = T.Tensor([8.0])` throws, as the
  docs said. A number still fills the region.
- `tensor.einsum` takes only ASCII letters as labels; `...` and any other character throw. `"..."` was read as
  a diagonal and a typo such as `"i-j"` as three labels.
- `hash.hash` of a whole Float beyond the Integer range changed, so that it agrees with the equal BigInt.
- A BigInt never equals a Bool (`int.big(1) == True` is `False`, as `1 == True` is); they are different `Dict`
  keys.
- A BigInt operator takes a BigInt or an Integer on the right, never a Bool: `int.big(1) + True` gave `2` and
  `int.big(1) < True` compared. A wrong right operand says `type 'BigInt' does not support the binary operator
  '+' with 'Bool'`, as for other types (it said `BigInt arithmetic expects a BigInt or Integer`).
- Names follow the lowercase rule; the old names are gone. `Complex.is_zero()` is `iszero()`, `Socket.is_tls`
  is `istls`, `starttls(server_hostname = …)` is `serverhostname`, `path.mkdir(exist_ok = …)` is `existok`,
  `path.remove`/`rmtree(missing_ok = …)` are `missingok`, and the `crypto.x509parse` keys
  `not_before`/`not_after` are `notbefore`/`notafter`. The `.compare` keywords `rel_tol`/`abs_tol` are
  `reltol`/`abstol` (Integer, Float, Complex, ComplexMatrix, Matrix, Tensor and C++ `toleranceSig`); the
  `crypto` keywords `private_pem`/`public_pem` are `privatepem`/`publicpem`; `string.ascii_lowercase`/
  `ascii_uppercase`/`ascii_letters` are `string.lowercase`/`uppercase`/`letters`; `tee.tee_stdout`/
  `tee_stderr` are `tee.stdout`/`tee.stderr`; the `random` generator names `"mersenne_twister"` and
  `"mt19937_64"` are `"mersennetwister"` and `"mt19937"` (also `r.generator` and saved Random states);
  `io.__stdout__`/`__stderr__`/`__stdin__` are `io.originalstdout`/`originalstderr`/`originalstdin`; the
  keyword `opts` of the `net.Session` methods is `options`, as in the module functions.
- Bool parameters take only a Bool: `binary` of `sys.createprocess`/`shell`, `Socket.setblocking`, the flag
  setters (`setreuseaddr`, ...), `starttls(verify = …)` and `reverse` of `sorted` and `List.sort`
  (`sorted reverse expected Bool, got 'String'`). `binary = "no"` returned Bytes; `reverse = "yes"` sorted
  descending.
- `path.chmod` throws on a mode outside 0..0o7777; `-1` set setuid, setgid and sticky.
- `path.join` throws on a NUL in a component, as the other path functions do.
- `sys.unsetenv` throws for a name the system refuses (`""`, `"A=B"`), as `setenv` does; it did nothing.
- `net.getaddrinfo` throws on a port outside 0..65535 (`70000` answered for port 4464) and lists only stream
  and datagram entries (raw-socket entries were named `"stream"`).
- `Socket.cipher()` on a closed socket throws, like every other operation on it.
- `io.open` of a directory throws `could not open file '<path>': it is a directory`, and so does
  `path.mkdir(..., existok = True)` on a file.
- `gzip.decompress` throws `gzip: reserved header flag bits are set` for a header with the reserved flag bits
  set, as RFC 1952 asks; it accepted it. `zlib.inflate` and `decompress` reject surplus bytes after the
  stream, and all decompression rejects invalid Huffman codes, as zlib does.
- `regex` throws `unknown regex flags <n>` for flags it does not know.
- `crypto`: an encrypted PEM asked for a pass phrase on the terminal; it throws.
- `parallel`: leaving `with l:` after the body released the Lock passed silently; it throws `parallel.Lock:
  release of an unlocked lock`, as `l.release()` does.
- **Text from outside the program must be UTF-8.** A text-mode file read, standard input, a BytesIO's `read`,
  `readline` and `getvalue`, the output of `sys.createprocess`/`shell` without `binary = True`, an HTTP
  response's `text` and `json()`, its status line and headers (also cookies and redirects), `sys.getenv` and
  `environ`, the names from `path.listdir` and `walk`, `net.unquote` and `parseqs`, Strings in `dump` and
  `serialize` data, and the command-line arguments (`ki` exits with 2) throw `'utf-8' codec can't decode
  <source> at byte <n>: invalid UTF-8 byte sequence`, naming where the bytes came from. They returned a String
  holding the bytes, which later operations corrupted (`upper()` made the byte FF into U+0178). Binary reads,
  Bytes and `content` are unchanged; the new `readbytes` reads any bytes (below), such as compressed data in a
  BytesIO.
- `zlib` and `gzip` always return Bytes: `compress`, `decompress`, `deflate`, `inflate` and the aliases `gzip`
  and `gunzip` take a String (its UTF-8 bytes) or a Bytes. A String argument used to give a String holding the
  compressed bytes, which is not UTF-8; decode decompressed text with `.decode()`. C++ API:
  `makeStringOrBytes`, which made that String, is gone.
- Text-mode `read(size)` of a File, standard input, a BytesIO and `io.read(n)` count characters, not bytes; a
  read never ends inside a character. Positions (`seek`, `tell`) still count bytes.
- `ljust`, `rjust`, `center` and `zfill` throw `<name>: width must be non-negative, got <w>` for a negative
  width (it returned the String unchanged; the most negative widths overflowed). A width from 0 to the length
  still returns the String unchanged.
- One wording for every argument error of every callable, naming it: `f() missing required argument 'b'` (a
  Kirito function said `function missing ...`), `f() takes at most 1 positional argument(s) but 2 given` (a
  Kirito function said `'f' takes 1 positional argument(s) but 2 were given`), `zip() got an unexpected
  keyword argument 'x'` (it said `this callable does not accept keyword arguments`). A class's constructor is
  named by the class, `Point() missing required argument 'y'` (it said `_init_()`). An `InlineFunction` call
  says the same at compile time, and so do `range`, `arange` and `Matrix` (they said `range expects 1 to 3
  positional arguments`, `range() got multiple values for 'stop'`). Keywords to a native `_call_` reach the
  native, which reports them as for a direct call (it said `'<class>' _call_ does not accept keyword
  arguments`). A value that is not callable at all says `type '<T>' is not callable with keyword arguments`. A
  built-in method called without an argument it needs says `missing required argument` too: `append()`,
  `count()`, `index()`, `remove()`, `insert()`, `extend()`, `apply()`, `get()`, `pop()`, `update()`,
  `setdefault()`, `add()`, `discard()`, `contains()`, the Set algebra, the String methods (`find() missing
  required argument 'sub'`), `Slice.indices`, `Response.header`, `Session.get`/`request`, the socket methods
  and `DateTime.add`/`sub`/`diff` (they said `append expected 1 argument`, `remove expects a value`, `find()
  expected at least 1 argument(s)`, ...), and so does `randrange()` (`randrange() missing required argument
  'stop'`). Where no parameter is named, too few arguments say `<f>() takes at least <n> positional
  argument(s) but <m> given`: `min()`, `max()`, the native methods such as `seek()` and `BytesIO.write()`, and
  C++ `requireArgs`/`Args::require` (they said `expected at least <n> argument(s), got <m>`).

### Language

- One trailing comma is accepted in every comma-separated list, as it was in List, Set and Dict literals: call
  arguments `f(a, b,)`, parameter lists, subscripts `x[i,]`, union annotations `[Integer, None,]` and `case`
  labels. `f(,)` and `f(1,,)` stay errors.
- Union annotations: `x: [Integer, Float]` and `-> [Integer, None]`, checked at run time.
- `InlineFunction(...)`: a function whose calls are inlined, or the program does not compile.
  The body may hold any statement except a class or a nested function.
  `ki --no-inline` turns all inlining off for debugging.
- New warnings: a repeated keyword argument, `var x = x`, a repeated constant key in a `Dict` literal, a
  variable read before its declaration, a builtin call whose arguments cannot bind, a function annotated to
  return a value that can end without one, and a number literal divided by a literal zero.
- `Function`, `Slice`, `Ellipsis` and `range` work as annotations.
- `Iterator` is a pseudo-type, like `Number`: any lazy iterator of the builtins (`range`, `map`, `filter`, `zip`,
  `enumerate` and what `iter` returns), the return type `inspect` shows for them. `isinstance(x, "Iterator")`, an
  annotation `x: Iterator` and `catch "Iterator"` accept it; it was an unknown type. A List, a String or a class
  with `_iter_`/`_next_` is iterable but no Iterator.

### Platforms

- 32-bit x86 Linux and Windows are supported, with prebuilt binaries. Results match the 64-bit builds.
- A seeded `Random` gives the same integers on every platform.
- `hash.hash` returns the same value on every platform and compiler. Values on 64-bit Linux and Windows are
  unchanged.

### Library and C++ API

- `sys.gccollect()` runs a full garbage collection of the calling interpreter now, at a point the program chooses
  (tests of what stays reachable, phases of a long program).
- Every `json.parse` (and `r.json()`) error ends with where it is, `JSON parse error: <what> at byte <n>`,
  counting the bytes of the UTF-8 text from 0; an unexpected character is shown (`unexpected character 'x' at
  byte 3`, a control character as `U+00XX`).
- `io.BytesIO(initial)` also takes a Bytes, whose bytes it holds as they are; a String still gives its UTF-8.
- `sys.createprocess` and `sys.shell` with `cwd = ""` throw `failed to change directory to '': …`; it ran the
  program in this process's directory, as `None` does.
- `regex.sub` and `Regex.sub` check a replacement template before the search: a malformed one throws whether
  or not the text has a match (it was read only at the first match, so `re.sub("a", "\\g<1", "xyz")` returned
  `"xyz"`).
- A negative `count` of `sub` or `maxsplit` of `split` (module function or `Regex` method) throws `sub: count
  must be >= 0 …` / `split: maxsplit must be >= 0 …`; it meant every match, like `0`.
- Every `read` and `readbytes` (File, BytesIO, standard streams, `io.read`) takes `None` for the rest, as for
  an omitted or negative size; only `BytesIO.read` did, the others threw `expected Integer, got 'None'`.
- New: `int.isprimeaks`, `BytesIO.writelines`, `csv.parse(text, skipblank = False)`. `tabular` `Series` and
  `DataFrame` can be serialized and copied.
- Binary standard streams: `io.stdin.readbytes([n])` returns Bytes, and `write` of `io.stdout`/`io.stderr`
  takes Bytes and writes them as they are. `readbytes` is also a method of File (in either mode) and BytesIO.
- An error message that quotes outside data with bytes that are not UTF-8 shows them as `\xhh` when a `catch`
  binds it, so the caught String is valid UTF-8.
- `Object::hash()` and `Value::hash()` return `kirito::HashValue`: 64 bits everywhere, and the same type as
  before on 64-bit targets.
- New: `KiritoVM::setInliningEnabled` / `inliningEnabled`, `KiritoDispatcher::setInliningEnabled`.
- New module `bits`: fixed-width integers that wrap modulo 2**width. `bits.Bits(width, signed = False)` makes
  a type of 1 to 65536 bits; `u8` to `u128` and `i8` to `i128` are ready made, and take their argument by
  keyword too (`bits.u8(value = 3)`). Values have the operators, `bitand` and the other bit functions, `rotl`,
  `rotr`, `popcount`, `clz`, `ctz`, `cast`, `field`, bytes in either order and hex, compare and hash by value
  with Integer, BigInt and Float, and can be serialized.
- `Object::serialTypeName()`: the name a native type's state is stored under (default: its type name).
- `Object::nativeBytes()`: the bytes a value owns outside itself, which the collector weighs;
  `ObjectArena::notePayloadGrowth` and `KiritoVM::collectIfDue` for a value that grows in place.
- Tensor inner loops live in `tensor::kernels`, where a SIMD or GPU backend can replace them.
- `Object::callKw(vm, args, named)` is virtual: a call with keyword arguments reaches every callable type
  through it. The default calls without keywords and refuses any.
- `inspect` lists the aliases of a Complex (`real`, `imag`, `magnitude()`, `abs()`, `arg()`, `phase()`), a
  ComplexMatrix's `conjugatetranspose()` and a standard stream's `close()`; `tensor.split` shows `sections:
  [Integer, List]`, `sys.exit` an untyped `code`, and `Tensor.requiresgrad` the result `[Bool, None]`.
- An HTTP request sends `User-Agent: kirito/<version>` with the running version; it said `kirito/1.0`.
- C++ API: a native module keeps state that only its C++ reads in a `NativeModuleState`, given with
  `ModuleBuilder::state` and fetched with `nativeModuleState<T>(vm, name)`; Kirito code cannot reach it.
  `bindKeywordSlots` is the keyword binding of `makeMethod`, for a native type's own `callKw`.

### Example programs

- A malformed request or a series of connection resets no longer stops the `sqldb` servers.
- `sqldb`, `webserver` and `http_client` decode requests as UTF-8; malformed HTTP requests get a 400.
- `kgrad` operators accept two tensors, a second `backward()` accumulates only in the leaves, `no_grad()` records
  nothing, PCA finds every principal axis, and loading weights of another shape throws.
- `linsolve` recognizes a system that is singular up to rounding. `kirdown` keeps `my_var_name`, `2 * 3 * 4`,
  `C:\temp` and the last `#` of `# Learning C#`.
- The self-hosted interpreter computes `format`, f-string specs and `round` in Kirito, not by calling the
  host: Float digits come from the exact binary value, `round` follows the x87 long double steps. `reversed`
  and the `path` text functions are Kirito too. An error in a frozen module names it as natively
  (`<functools>`), and keywords to a native `_call_` throw as they do natively.
- The self-hosted interpreter reports like `ki`: an error in a function compiled at its first call ends its
  traceback at that call, a builtin call or a unary `-` is located at its own column, an `_eq_` arity error
  does not count the receiver, and a value that cannot be iterated is reported by the call that asked for it.
- The self-hosted `fromhex`, `Bytes.hex()`, `Bytes(x, encoding)`, `String.encode` and the `bits` functions on
  plain Integers are Kirito; they called the host's. Its `math.sqrt` is correctly rounded
  (`math.sqrt(0.9999999999999999)` gave `1.0`).
- The self-hosted `List.index` searches a snapshot, as `ki` does: an `_eq_` that empties the List gave
  `index out of range` instead of `index: value not in List`.
- The self-hosted `Bytes.apply` refuses a result that is not an Integer as `ki` does (`Bytes apply result expected
  Integer, got 'String'`; it said the result must be a byte), and a stream object without `write`, `read` or
  `readline` is reported as `ki` reports it (`'NoWrite' object has no attribute 'write'`).
- The self-hosted interpreter locates errors as `ki` does: a name that is not defined, an unknown annotation
  type and an assignment to a captured variable at their own line and column (it said line 0), a name read
  before its `var` ran at the name, a failing index, attribute or built-in method call at its `[`, `.` or `(`,
  an error in an f-string field inside the field (also lines into a triple-quoted string), and the end of a
  file without a final line break after its last character. A program that does not compile gets no traceback,
  and one that imports such a module a traceback that ends at the import; a malformed f-string field is
  reported when the parser reaches it, after earlier errors. An imported module is named by the file the
  import found (`./util.ki`). It reads a program as bytes, so text that is not UTF-8 is reported by its lexer;
  `f"{1, 2}"` formats `[1, 2]`, and slicing a value that cannot be sliced says `does not support slicing`.
- The self-hosted interpreter applies the native indentation rule: a line of spaces under a block indented
  with a tab was an inconsistent dedent where `ki` reports inconsistent tabs and spaces. It checks the targets
  of `=` when the statement compiles, as `ki` does, not while parsing: a function that is never called may
  hold `3 = 4`, a syntax error further down is reported first, and `*a = [1]` is refused. It checks every
  `switch` label before compiling the arms, and names the InlineFunction whose call crosses the size limit
  (the innermost, as natively). An instance used as a List index or slice bound in an assignment is named by
  its class (it said `values:Instance`). Source of a deserialized function or class that does not compile
  fails the `loads` call with its traceback; it was a compile error at `<deserialized>`, and once caught it
  garbled the traceback of the next error.
- More self-hosted errors are located as natively: a failing `_bool_` at the `if` or `while` statement or at
  the `and`, `or`, `not` or `if` that tests it, a `with` manager without `_enter_` or `_exit_` at the
  statement, an unusable key of a Dict or Set literal at its `{`, a field an f-string cannot format at the
  f-string, an InlineFunction used as a value or as a method at the literal, a switch label at the label,
  invalid or doubly starred targets of `=` at the statement, the second `*` of a `var` or `for` target at the
  star, a comma-packed inline function at its `Function`, a positional argument after a keyword one at its own
  operation, an empty subscript axis or union annotation at its `[`, an error in a one-line function body at
  that statement, and indentation errors at column 1 (those were at line 0, the statement start or the token
  after). An expression nested deeper than the self-host's host calls allow (about 90 parentheses) is reported
  at the token reached; it was at line 0.
- The self-hosted `tensor.einsum` keeps one sum per output cell instead of one product per point of the whole
  iteration, so its memory is linear in the output and the contraction (a `100×7000 · 7000×100` product needed
  several GB; it needs about 60 MB). Results are identical, summed in the same order as natively.

### kpm 1.6.0 and the installers

- A token was sent to any host with "github" or "gitlab" in its name, including one named in a package's
  dependencies, and followed redirects to other hosts.
- Installs and updates are all or nothing, and an update removes modules the new version dropped. The page of
  a failed redirect is no longer installed as a module.
- A run killed while deleting a stage left a half-deleted copy of the previous version, which a later run
  interrupted at the wrong moment could put back as the package (one file missing). Deleting now renames to a
  `.kpm-trash-…` directory first, recovery restores the newest parked copy, and `remove` deletes the parked
  copies before the package.
- `update-kpm` keeps the installed copy if the new one does not run. `update --all` follows dependents that
  change their constraints.
- Nested modules import as `import("extra/util")`, and name collisions are checked by that name.
- `install` and `update` keep the version you requested for a package if the other packages allow it. If not, they
  ask before moving it; they only printed a warning. `--yes` agrees in advance, for scripts.
- The install record holds the commit and the SHA-256 of each module. A tag that was moved to another commit is
  reported and installed only if you agree. `list` and `outdated` report modules changed on disk, and `outdated`
  new commits on a branch.
- The manifest and the modules of a package always come from the same commit, and a branch that has not moved is
  not downloaded again.
- Unknown arguments and invalid `KPM_TIMEOUT` values are errors, also an option given to `install`, `remove`
  or `update` and anything after `help`. A package name may not start with a dash. Deep dependency graphs
  resolve much faster.
- `install.sh` and `install.ps1` verify the checksum of the downloaded `ki` and replace an existing one only
  with a binary that runs. They prepare `kpm.ki` in `~/.kirito`, so that moving it into place is a rename also
  when the install folder is on another file system or drive (a move across them copies, and an interrupted
  copy left a truncated `kpm.ki`), and a failed source build says so.
- A package module named `.kpm.json` (in any case, or with trailing dots or spaces) is refused: the install
  record replaced it.

### Performance

- BigInt: `int.fromstring` in base 2, 4, 8, 16 or 32 is linear (4 million hex digits took over two minutes,
  now 0.02 s); other bases and `String(n)` convert nine or so digits per pass (decimal parsing about 20 times
  faster, `String` 10 times; both stay quadratic). A power of two (`int.big(2) ** n`) is a shift: 2 ** 16000000
  took tens of seconds, now milliseconds. The docs state the cost of each operation.
- BigInt division works a 32-bit limb at a time instead of a bit at a time: `//`, `%`, `modpow` and so
  `isprobableprime` are 30 to 70 times faster (a 1024-bit Miller-Rabin test of 40 rounds took 7 s, now 0.1 s;
  `randomprime(1024)` 20 s, now 0.4 s).
- Integer `//`, `%`, `==` and `!=` run in the VM's fast path: loops built on them, such as a Collatz count or Euclid's
  algorithm, are about 2 times faster.
- Building a large `List`, `Set` or `Dict` from a lazy source, `apply` and `sorted` take time proportional to the
  input. It grew with the square.
- `map`, `filter`, `zip`, `enumerate` and `iter` over a `List`, `Dict`, `Set`, `String` or `Bytes` take time
  proportional to the input. It was quadratic: enumerating 300,000 items took over a minute.
- Faster arithmetic, method calls, function calls, constant expressions, `String`-keyed lookups, f-strings,
  one-shot regex calls, and tensor elementwise, slice, concatenate and cumulative operations.
- `tensor.solve` factorizes instead of inverting (about 3 times faster for one right-hand side, 1.5 for
  many). Its results may differ from earlier versions in the last digits. `matmul` is 1.2 to 1.4 times faster,
  2.4 for a matrix times a vector, with bit-identical results.
- Functions whose body is a single `return` are inlined automatically, also with annotations, defaults and
  keyword arguments (about 1.4 to 2.3 times faster than a call).
- `for x in map(...)` / `filter(...)` over such a function, a lambda or a named one, compiles to one loop.
- `for a, b in zip(...)` and `enumerate(...)` no longer build a pair per element (2.5 to 3 times faster), and
  a one-expression `key` of `min`, `max` and `sorted`, a lambda or a named function, runs without a call per
  element (1.7 to 2 times faster for `min` and `max`; about 1.4 for `sorted`, less when the key is slow).

### Fixed

- A tensor shape dimension above the element cap is refused as given, `Tensor too large: dimension 4294967296 is
  more than 67108864 elements`, on every platform: a 32-bit build narrowed it to `size_t` first, and `reshape`
  then reported `[4294967295]` for every larger request.
- `DateTime.add`/`sub`, `diff` and `format` name the method and the type given: `add expects a number of
  seconds, got 'String'` (it said `add/sub expects a number of seconds`), `diff expects a DateTime, got 'Integer'`.
- Argument errors of the `complex` module name the function and the parameter, as `math`'s do: `exp z expected
  a Complex or a number, got 'String'`, `pow w …`, `real re …`, `zeros rows expected Integer, got 'String'`
  (also `matrix.zeros`/`ones`/`identity`), `compare other …`; every function said `Complex expects a Complex
  or a number` and the matrix constructors `rows expected Integer`. A non-number operand of Complex,
  ComplexMatrix or Matrix arithmetic gets the operator's message, `type 'Complex' does not support the binary
  operator '+' with 'String'` (was `Complex arithmetic expects a Complex or a number`, or `Matrix expected a
  number` for `matrix * "s"`).
- `statistics.mean`, `median`, `variance`, `pvariance`, `stdev`, `pstdev` and `quantiles` check their data
  before computing, with one message naming the function and the type: `statistics.median: the data must be
  numbers, got 'None'`. `median` and `quantiles` sorted first and failed with `type 'None' does not support
  the binary operator '<'`, the others said `cannot convert 'None' to Float` or `statistics: the data must be
  numbers, got a String`. `stdev([1])` and `pstdev([])` name themselves (they said `variance …` and `pvariance
  …`).
- Tensor, Matrix and ComplexMatrix range errors name the operation and the offending value: an axis gives
  `squeeze: axis 3 is out of range for a tensor of rank 2` (was `axis out of range`, `squeeze axis out of
  range`, …), an index `Tensor index 5 is out of range for axis 1 of shape [2, 3]` (also `take index …`,
  `Matrix index …`, `Matrix row index …`), a reshape `reshape: cannot reshape a tensor of shape [2, 3] (6
  elements) to [4]`, a matrix size `Matrix too large: 5000 x 5000 is more than 16777216 elements`.
  `concatenate([])` and `stack([])` throw `concatenate needs at least one tensor` / `stack …` (was `expected
  at least one Tensor`), and a non-Tensor in the list `concatenate expects a List of Tensors, got an element
  of type 'Integer'`. C++ API: the engine's axis and index errors (`reduceAxis`, `sliceAxis`, `flip`,
  `concatenate`, `cumulative`, `Tensor::at`, `takeAxis0`) and `reshape` are worded the same.
- `Random.randint`, `randrange` and `sample` name the values they refuse: `randint: empty range, a 5 is
  greater than b 3`, `randrange: empty range, start 5, stop 0, step 1`, `sample: k 6 is out of range for a
  population of 5` (each said only `empty range` or `k out of range`).
- A Float too large for an Integer is named: `floor: result 1e+20 is out of Integer range`, also for
  `math.ceil`, `Integer()` and a DateTime offset; `round` uses the same messages (`round: result 1e+20 is out
  of Integer range`, `round: cannot convert NaN to Integer`), where it said `rounded value out of Integer
  range` and `cannot round NaN to Integer`.
- `math.comb`/`perm` and `int.comb`/`perm` check their counts with one rule and one message, naming the value:
  `comb: n must be non-negative, got -1` (`math` said `comb/perm require non-negative Integers`, `int` `comb:
  requires non-negative integers`); `math.comb(1.5, 1)` says `comb n expected Integer, got 'Float'` (was `comb
  expects Integers`) and an overflow `comb result too large for Integer` (was `comb/perm …`). `math.log` words
  its domain errors as `log2` and `log10` do: `log: math domain error (got 0.0)` and `log: math domain error
  (base must be > 0 and != 1, got 1.0)` (was `(argument must be > 0)` and no value).
- `tensor.stack` of tensors of different shapes reported a `concatenate` error (`concatenate: shapes differ off
  the join axis`, or `… must have the same rank`), the operation it uses inside. It throws `stack: all tensors
  must have the same shape, got [2, 2] and [3, 3]`.
- A function bound with `var f = InlineFunction(...)` could be written by `dump` and `serialize` but never
  read back: `loads` threw `cannot deserialize function: an InlineFunction literal cannot be used as a
  value`. It loads as a plain function (the inline guarantee is about the direct calls where it was defined).
- With two arguments of the wrong type, `complex.of`, `net.request` and `Session.request` (and a Complex,
  ComplexMatrix or complex Tensor state with two bad parts) named the second under g++ and the first under
  clang; they name the first everywhere (`complex.of("a", "b")`: `of re expected a number, got 'String'`).
- C++ API: `kirito/tensor.hpp` compiles on its own, as the C++ API page says it does; `takeAxis0` used `toSize`
  from `common.hpp`, which it does not include. `tensor::kron` refuses a result shape past the element cap with
  `Tensor too large` on a 32-bit build too, where two zero-size inputs of 2**26 rows wrapped to an empty `{0, 0}`.
- The `embed_*` integration programs run with a collection at every allocation and hold their handles the way the
  C++ API page says (`PinnedHandle`, `Value::adopting`); 27 of the 31 kept unrooted handles and passed only because
  no collection happened to run.
- `format` and f-strings name the 0 flag when they refuse it: `format("ab", "05")` (any value but a number)
  throws `format: the 0 flag needs a number, got 'String'`, a number shown with type `s` `format: the 0 flag is
  not allowed with type 's'`; both said `'=' alignment not allowed`, though no `=` was written. With an alignment
  the flag pads text with zeros, as before (`format("ab", "<05")` is `"ab000"`).
- `Float.repr()`, and so `json`, `dump` and `serialize`, could write another Float than the one given: the
  shortest digits were printed again with `%g`, which breaks an exact tie to even, away from the value.
  `(2.0 ** -24).repr()` was `5.960464477539062e-08`, which reads back as a different Float; it is
  `5.960464477539063e-08`. 46 of the 2098 powers of two were affected, and other values with a short binary
  form.
- A `Slice` printed its bounds bare: `slice("", "")` showed as `slice(, , None)` and `slice("1", 2)` as
  `slice(1, 2, None)`. Its bounds show as a List's elements do, a String quoted: `slice('', '', None)`.
- `sum` of Integers and Floats added the Integers before the first Float as Floats, losing what the exact
  Integer sum kept: `sum([10**18, 1, -10**18, 0.5])` was `0.5`. They add exactly and their total joins the first
  Float rounded once, as `start + x1 + x2 + …` does, so it is `1.5`.
- On Windows `math.sqrt` was not always correctly rounded (`math.sqrt(0.9999999999999999)` gave `1.0`): it called
  the mingw-w64 C runtime's `sqrt()`, which rounds twice. It is the correctly rounded square root everywhere.
- `**`, `math.pow` and a tensor `**` with an infinite operand give the IEEE result: `(-math.inf) ** 0.5` and
  `0.0 ** -math.inf` are `inf` (they threw). The two finite domain errors are one rule with one message each
  everywhere: `math.pow` and a tensor `**` throw `a negative base cannot be raised to a fractional power` and
  `zero cannot be raised to a negative power`, as `**` does (they said `pow: math domain error (…)`).
- `Matrix.norm`, `ComplexMatrix.norm` and `tensor.norm` overflowed and underflowed: the norm of
  `[1e308, 1e308]` was `inf`, of `[1e-310, 1e-310]` `0.0`. Such a sum is now recomputed with the elements
  scaled by the largest; any other norm is the same as before, bit for bit.
- `tensor.arange` with a NaN argument, or with `start` and `stop` the same infinity, returned an empty tensor;
  it throws.
- `Tensor.permute` threw `Tensor shape dimensions must be non-negative` for a negative axis; it counts from
  the end, as every other axis argument does.
- Complex division gave NaN for finite operands: `Complex(1, 2) / Complex(1e-308, 0)` was `nan+infi` and
  `Complex(1, 2) / 1e-320` `nan+nani` (the GCC runtime's `__divdc3`). One division of Kirito's own serves `/`,
  negative powers, and complex tensors, matrices and `solve`: the result is never NaN for finite operands and
  is within a few units in the last place of the exact quotient; where libgcc had no NaN, it is the same bit
  for bit.
- `complex.i._setstate_([5, 6])` changed `complex.i` for the whole program: a Complex is immutable, and its
  `_setstate_` throws except on the deserializer's empty value. The state must be exactly `[re, im]`.
- `math.prod` rounded its Integer factors in Float arithmetic once a Float came: `prod([2**53 + 1, 3, 1.0])`
  gave `27021597764222976.0`, where `(2**53 + 1) * 3 * 1.0` is `27021597764222980.0`; and `prod([-1, 0, 1.0])`
  gave `-0.0`. The Integer factors before the first Float are multiplied exactly, as `*` does.
- A wrong argument to a `math` function names the function and the parameter: `sqrt x expected a number, got
  'Bool'` (every function said `math expected a number`).
- A wrong-typed argument of `net`, `path`, `sys`, `io`, `regex`, `json` and `serialize` names the function and
  the parameter, as `math` does: `quote s expected String, got 'Integer'`, `mkdir existok expected Bool, got
  'Integer'` (they said `s expected ...`, `join expected ...` or `open path must be a String`). An `expects
  ...` refusal names the type given: `md5 expects a String or Bytes, got 'Integer'`, `BigInt expects an
  Integer, a String, or a BigInt, got 'Float'`, `loads expects ...` of `dump`; also the regex group key and
  `sub` replacement messages. One helper words them all (C++ `throwArgExpects`; `argString`, `argInt` and
  `argStringOrBytes` use it), and io's and net's own copies of the String-or-Bytes check are gone.
- `setenv` and `unsetenv` say why they failed: `setenv failed for 'a=b': invalid name (a name must be
  non-empty and hold no '=')`, or the system's reason. `ki FILE` says why it cannot run FILE: `ki: cannot open
  'FILE': it is a directory`, or the system's reason (`No such file or directory`).
- A child stopped by its `timeout` names the program or the command and the limit as given:
  `createprocess: 'sleep' timed out after 0.3 seconds`, `shell: 'make' timed out after 1 seconds` (it was
  `process timed out`).
- A regex syntax error gives its place in the pattern, the code-point index of the construct at fault:
  `invalid regex: nothing to repeat at position 3` for `ab**` (a bracket, a quantifier, an escape's backslash,
  a group's `(`, a class's `[` or a bad range's first end).
- `Bytes.decode` names the offset of the first byte it cannot decode, as reading a file or a BytesIO does, in
  one message for every decode: `'utf-8' codec can't decode Bytes at byte 2: invalid UTF-8 byte sequence`,
  `'ascii' codec can't decode Bytes at byte 0: byte 0xc8 is above 0x7f` (they said `'utf-8' codec can't
  decode: invalid UTF-8 byte sequence` and `'ascii' codec can't decode byte 0xc8`).
- `Tensor.argmin` and `argmax` along an axis that has elements, of a tensor empty elsewhere (shape `[0, 3]`
  along axis 1), give an empty tensor, as `min` and `max` do; they threw `argmin/argmax of an empty tensor`.
- `inspect` of a `Random` shows the defaults of `choices`, `gauss`, `normalvariate` and `expovariate`.
- C++ API: `tensor::sliceAxis` read past the buffer for bounds outside the axis (`sliceAxis(t, 0, 0, 10, 1)` on
  three elements) and `tensor::slicePicks` overflowed with extreme `int64` bounds. `sliceAxis` throws `slice bounds
  out of range` for bounds that are not resolved ones, and `slicePicks` is overflow-safe and capped.
- `requiresgrad` of `tensor.Tensor`, `zeros`, `ones`, `full`, `eye` and `t.requiresgrad(flag)` is a Bool: any
  truthy value made a variable (`requiresgrad = "no"` did). Another type throws `requiresgrad expected Bool`.
- A wrong argument to a `Random` method names the method and parameter (`uniform a expected a number, got
  'String'`); it said `expected a number` or `argument expected Integer`. `expovariate(None)` is the default
  rate, as `None` is for `gauss`.
- `int.comb` and `int.perm` threw `comb n is too large to use here` for an `n` beyond the Integer range
  (`int.comb(2 ** 64, 2)`); they take any size, as the other `int` functions do.
- `int.factorial`, `comb` and `perm` of a result far past the size limit (`int.factorial(10 ** 9)`) multiplied
  for minutes before throwing; they throw `<name>: result too large (exceeds size limit)` at once.
- On Windows a datagram longer than the size given to `recvfrom` or `recv` threw `winsock error 10040`; it is
  cut to that size, as on POSIX. Socket errors on Windows give the system's text instead of `winsock error
  <n>`, and `socketpair("dgram")` says that the type is not supported (it said `winsock error 0`).
- On 32-bit builds `dump.loads` checked a length field by adding it to the position, which wrapped for a
  length near 2³²: the check passed and the read moved back, so a corrupt blob failed later or loaded. It
  throws `truncated dump data`.
- `net.urlsplit` dropped what followed an IPv6 host's `]` unless it was `:port` (`http://[::1]junk/` gave the
  host `[::1]`), and split a `[` without its `]` at its first colon; both throw `malformed IPv6 URL …`, as a
  request does. The two share one host and port splitter.
- An HTTP response whose `Content-Encoding` listed several codings (`deflate, gzip`) was not decoded at all,
  and a `Transfer-Encoding` coding before `chunked` (`gzip, chunked`) was left in place: `content` held the
  compressed bytes. Each known coding is undone, the last applied first; an unknown one stays, as before.
- HTTP client: a cookie whose `Expires` has a two-digit year (`01-Jan-40`, as old servers write it) was read
  as the year 40 and deleted; a year below 70 is 20xx and one up to 99 is 19xx (RFC 6265), and one before 1601
  is ignored. A `Transfer-Encoding` that merely held the text `chunked` (`xchunkedy`) was taken for chunked
  framing; only a final `chunked` is, any other `Transfer-Encoding` ends the body with the connection and
  overrides a `Content-Length` (RFC 9112). A header line folded onto the next line lost its continuation; the
  fold is read as a space.
- `io.BytesIO(initial)` took an initial String of any size, past the 256 MiB a BytesIO holds; it throws
  `BytesIO too large`. Any other initial says `BytesIO initial must be a String or Bytes, got '<type>'` (it
  said `expects a byte String`).
- A regex `pos` past `endpos` (`r.search("abc", 2, 1)`) was moved back to `endpos`, so a match could start
  before `pos`; there is no match, and `findall` and `finditer` give `[]`, as in Python.
- `json.parse("-.5")` returned `-0.5`, while `.5` throws: a number needs a digit before its point, also after
  a minus sign, which now throws `JSON parse error: invalid number at byte …`.
- A file the program never closed, freed by the garbage collector, lost its buffered data silently when writing it
  failed (a full disk); it now prints `kirito: warning: data written to '<path>' was lost when the unclosed file was
  collected: <reason>` to stderr. A file still open at the end of the program is reported as before, once.
- The parser's `'switch' needs at least one 'case' or a 'default'` could never be raised (a switch body always
  starts with `case`/`default`, or is already an error); it is removed, with its row on the exceptions page.
- `1e+` and `2e-x` are reported whole as the invalid literal (`'1e+'`; it said `'1e'`).
- The column of an error, a warning and `KiritoError::span` counts characters (code points), as an editor and the
  self-host do, not UTF-8 bytes: in `var s = "éé" + nope` the error is at column 16 (it said 18). A tab is one
  column. `SourceSpan::length` stays a byte count.
- Inside brackets, an inline `assert` took the comma after it as its message: `apply(Function(x): assert x > 0,
  -5)` called `apply` with one argument, and `[Function(x): assert x, 3]` had one element. As for `return`, the
  comma there is the next argument or element; outside brackets `assert x, message` is unchanged. An inline
  `return` with no value may stand before `}`.
- A deeply nested `Function` body called inside an already deeply nested expression was inlined and failed to
  compile (`expression too deeply nested to evaluate`), though the program ran under `--no-inline`; where its
  body could exceed the compiler's nesting bound, a `Function` call is no longer inlined.
- A class body inside a function or a loop took the `return`, `break` or `continue` of that function or loop:
  `return` ended the class body early, dropping the members after it, and `break`/`continue` failed only when the
  class was built, at `0:0`. They are rejected before the program runs, as in a class body anywhere.
- A function literal in a parameter default could assign a parameter of its function (`Function(x, f =
  Function(): x = 5)`), a write-through closure the language rejects everywhere else; the assignment reached the
  parameter only when a nested function of the body captured it. It is the same compile error.
- An error passing a `finally`, a `with` or a `try` whose typed `catch` did not match, in a frame above the one
  that raised it, was re-raised as a new value: the traceback lost the frames below, the location took the file of
  the re-raising frame, an interpreter error was reported as `uncaught exception: <message>`, and a
  `StopIteration` leaking from a helper of `_next_` ended the iteration instead of failing. The exception caught
  is re-raised itself.
- `self._super_(1, 2)` ignored its positional arguments; `_super_()` takes none, and one given is an error.
- Constant folding built a String constant longer than 4096 bytes and then dropped it, so `"x" * 200000000` cost
  its time and memory when its code was compiled, even if it never ran (seconds and a gigabyte before the program
  started). Such a String is no longer built at compile time.
- A traceback named the frame of a class body `<module>`, as if the error had happened at the top level of the
  file; it is named after the class.
- `unexpected character` showed a non-ASCII character as the `\xHH` of its first UTF-8 byte (`'\xc3'` for `é`); it
  shows the character as written. Control characters stay `\xHH`, of their code point.
- An error raised while storing into a target (`a.x = v`, `a[i] = v`, `a[i:j] = v`, a target of an unpacking, a name
  rebound before its `var`) pointed at the start of the statement; it points at the target's `.`, `[` or name, as
  an error reading it does.
- A `finally` body was compiled once for every way out of its `try`, so try/finally nested in `finally` bodies made
  code grow exponentially: 20 levels took about 1 GB and 2 s to compile, 22 exhausted 2 GB. A `finally` body and a
  `with`'s exit are compiled once, and every way out runs that one copy.
- The REPL did not open a block after a line like `if s == "\\":   # note`: a string ending in an escaped
  backslash was taken to stay open, hiding the comment and the `:`. It also ran a line ending inside an open
  bracket or triple-quoted string at once, an error, though a file may wrap a line so; it reads on until they
  close. The REPL asks the lexer where the input ends instead of scanning the line itself.
- A module file that exists but cannot be read (no permission) was imported as an empty module; `import` throws
  `cannot read module '<name>' (<path>): <reason>`. Scripts and modules are read as bytes, so on Windows a Ctrl-Z
  byte no longer ends the source early.
- An unknown type in an annotation, checked at an inlined call, was reported at `0:0`; it points at the call.
- A `_len_` or `_iter_` that returns the wrong kind of value is reported like `_bool_` and `_hash_`, with the
  class and what it returned: `'L'._len_ must return an Integer, got 'String'`, `'L'._len_ must return a
  non-negative Integer, got -1`, `'L'._iter_ must return an iterator, got 'List' — …`.
- A parameter default runs as part of its function: a method's default can read the instance's private
  members and call `_super_()` (both threw), and an error in a default is reported in a frame named for its
  function (it said `<module>`), below the caller's frame also when the call is inlined (that frame was
  missing).
- On Windows, `Socket.accept()` ignored the socket's timeout and waited forever (Windows applies `SO_RCVTIMEO`
  to receives only); it now waits for a pending connection up to the limit on every system and throws
  `accept timed out after <seconds> s`.
- `slice(...).indices()` without its length read past its arguments and returned a value that depended on the
  VM stack; it throws `indices() missing required argument 'length'`. The C++ `Args[i]` is bounds-checked
  like `Args::at(i)`.
- `ljust`, `rjust`, `center` and `zfill` called without a width, or with only `fillchar = ...`, said
  `<name> expects an Integer width`; they throw `<name>() missing required argument 'width'`, as every other
  method with a required argument does. `Bytes._setstate_()` without its state names the argument too.
- `isinstance(x, "StopIteration")` and `catch "StopIteration"` threw `unknown type 'StopIteration'`, and an
  annotation `e: StopIteration` refusing a value said the same; the built-in class is a known type name now.
- A qualified type name whose module is not loaded or has no such class (`isinstance(x, "nosuchmod:Shape")`,
  `catch "main:Shape"`) gave `False` or never matched when a `Shape` existed elsewhere; it throws `unknown type`.
- A call that asks for the elements of a value that cannot be iterated says so in its own words, with the
  type: `sum(5)` gives `sum() argument is not iterable, got 'Integer'` and `Dict([1])` names the pair (both
  said `type 'Integer' is not iterable`); `a, b = 5` gives `cannot unpack non-iterable 'Integer'`. In C++,
  `Object::iterate` of a type without iteration returns `std::nullopt` instead of throwing.
- Every unsupported operator names the operator and both types, `type 'String' does not support the binary
  operator '-' with 'String'` and `type 'List' does not support the unary operator '-'`: the String, unary,
  Integer/Float, Complex, BigInt, Matrix and Tensor paths and ordering (`cannot order`, `for comparison with`)
  used other wordings, some without the operator.
- An explicit space fill with the `0` flag was replaced by zeros: `format(7, " <05")` gave `70000`, a
  different number; it gives `7    `, as in Python.
- `format(True, "c")` reports the unknown type `c` (it said `c` needs a number); the type letter is checked
  first.
- `0b2`, `0o8` and `0xg1` are reported whole as the invalid literal, not as the bare prefix `'0b'`.
- The overflow message of `**` writes a negative base in parentheses, `(-2) ** 64`, since `-2 ** 64` means
  `-(2 ** 64)`.
- A syntax error inside an f-string field points at the faulty token, not at the start of the field.
- A `Matrix` or `ComplexMatrix` product too large for the 16M-element cap is refused before it is computed; far
  past it, the message named the tensor engine (`Tensor too large`) instead of the matrix type.
- An error inside an inlined call showed only the caller's frame, at the line of the inlined body; it now
  shows the same frames as a real call (as with `--no-inline`). The inlining depth limit is reported at the
  outermost call of the nest.
- `1e`, `1_000` and `0x1p3` are reported as an invalid numeric literal; they gave "expected end of statement".
- "duplicate switch case value" names the value; "expected 1 values" reads "expected 1 value". The `_super_()`
  view is called `Super` everywhere (`'Super' object has no attribute`, `<Super object>`).
- `Response.header()` read a key of `r.headers` that is not a String as a String (undefined behaviour, seen
  as `std::bad_alloc`); such keys never match now.
- A `HEAD` request redirected by a `303` continued as a `GET` and returned the body; it stays a `HEAD`. A
  response to `HEAD`, `204` or `304` no longer takes bytes after its headers as a body.
- A redirect to an absolute or `//host` `Location` kept its `.` and `..` segments (RFC 3986 5.2.2).
- A CR or LF in a multipart field name was reported as one in the filename.
- Clearer errors: path operations name the path (`getsize: 'x': No such file or directory`, `rename: 'a' ->
  'b': …`); `io.open` gives the system's reason; an IPv6 address on an `"inet"` socket (or IPv4 on
  `"inet6"`) says so instead of "could not resolve host"; `starttls` on an unconnected socket says it is not
  connected; a chunk size beyond 256 MiB says so instead of "closed before the last chunk".
- A class of the main script named like a native type (`BigInt`, `DateTime`, `Matrix`, ...) took over that
  type's values in `serialize.loads` and `dump.loads`. A native value's record now says it is native
  (`serialize` tag `Q`, `dump` tag 13); records written before still load as they did.
- `format(1234, "08,d")` gave `0001,234`; zero padding with `,` now groups the zeros (`0,001,234`), also when it is
  asked for by an explicit `0` fill with `=` alignment (`format(1234, "0=8,d")`), as in Python.
- `range(5)[slice(1, 3)]` threw; a Slice value now works on a range as on the other sequences.
- `x.repr()`, `json` and `serialize` wrote subnormal Floats with more digits than needed (`5e-324` as
  `4.94065645841247e-324`); they now write the shortest text that reads back as the same value.
- Assigning a member that a native value has but does not let you set said `has no attribute`; it now says
  the member is read-only.
- A BigInt and a Float of the same value beyond 2⁶³ compared unequal (`int.pow(2, 64) == 2.0 ** 64` was
  `False`) and were different `Dict` keys.
- BigInt `**` with a negative exponent was not correctly rounded and gave `0` below 2⁻¹⁰²⁴; a BigInt quotient
  in the subnormal range could be rounded twice; `int.big(0) / -1` was `0.0`, not `-0.0`.
- A zero Float remainder took the sign of the dividend: `6.0 % -3` is `-0.0`, also in `divmod` and tensor `%`.
- Complex powers with a small whole exponent were inexact: `complex.i ** 2` was `-1+1.2e-16i`.
- `statistics` variances gave NaN or `inf` for huge values whose variance fits a Float, and NaN beyond it.
- `math.lgamma(-inf)` threw; it is `inf`. `tensor.linspace(0, nan, 3)` started with NaN, not `0.0`.
- `matrix.Matrix(2)` and `Matrix([1, 2])` said "type 'Integer' is not iterable", and so did `complex.Matrix`
  for a row that is not a List.
- `tensor.searchsorted` messages claimed to check that the input is sorted; they no longer do. An unsorted
  input is not checked.
- `tabular`: `tocsv` wrote a missing value of a one-column table as an empty line, which `readcsv` skipped,
  so rows were lost.
- `tabular`: `df.slice(-1, 0)` returned the last row and `df.slice(-2, 1)` rows out of order; a negative start
  throws, as a stop past the end does, with a message naming both. `merge` of tables with a non-String column
  name in both threw from the `_x`/`_y` suffix. A missing label in `s[key]`, `df.loc[...]` and `df.at(...)` is
  named in the error (`DataFrame.loc: no label 'x'`), not `index: value not in List`.
- `base64.decode` named an invalid control character raw, so the message showed nothing; it shows `'\x0b'`.
- `serialize.loads` and `dump.loads` reported a value thrown by `_setstate_` as corrupt data and lost it.
- `xml.tostring` wrote a carriage return, and in attributes a newline or tab, as is; other parsers read them
  differently.
- `textwrap.dedent` took carriage returns and form feeds for indentation.
- The REPL on Windows (cmd.exe, PowerShell, Git Bash) could not take a block: a line ending in `:` was run at once
  ("expected an indented block"), because the line kept its `\r`. Ctrl-Z then Enter now ends the session there; only
  Ctrl-C did.
- Adding to a `Dict` or `Set` after many `popitem()` or `pop()` calls could lose entries, duplicate members or
  hang.
- `xs[5:2] = ys` duplicated elements, and a slice assignment whose right side changes `xs` wrote out of bounds.
- `sort` and `sorted` with an inconsistent `_lt_` wrote out of bounds. The order is arbitrary, but no element is
  lost.
- `sum`, `List`, `sorted`, `zip` and others over an object whose `_iter_` returns `map`, `filter` or `zip` of
  another object failed with "dangling handle" after a garbage collection.
- `_iter_` returning a `Bytes` or another native object read invalid memory. It throws.
- Containers that a `_str_`, `_eq_` or `_hash_` empties while they are printed, compared, merged (Set methods and
  operators, `Dict.update`) or popped from (`Dict.pop`) could read freed memory.
- An instance and a plain value that are equal and hash alike are the same `Dict` key and `Set` element (Strings
  and Bytes excepted). `Id(5) in {5}` was `False` even if `Id(5) == 5`.
- An uncaught exception, a value thrown in a `parallel` worker or a REPL result whose `_str_` allocates could
  read freed memory while it was printed.
- Printing or comparing a very deeply nested `Slice` crashed.
- A stored `x.repr` (Float) or `s.indices` (Slice) failed after its receiver was collected.
- `a, b = it` pulls at most one value more than there are targets. It never returned for an infinite iterator.
- Comparing nested `List`s took time exponential in the depth.
- `,` in a format spec corrupted numbers without a point (`f"{5.0:,.0%}"`), and a NaN could print as `-nan`.
- `find`, `count`, `startswith` and others found `""` in a window whose start lies past its end.
- `List.remove` could remove another element if `_eq_` changed the List.
- `range(3) == [0.0, 1, 2]` and `2.0 in range(5)` are `True`, as for a `List`, and the `_eq_` of an
  element counts.
- `min` and `max` accept `key = None`, `"İ".lower()` is `"i"`, and `Integer("0b0b1")` is an error everywhere.
- `parallel`: a worker that returns objects with a `_getstate_` could fail with "dangling handle".
- `parallel`: deep recursion in a worker crashed the process where the system gives threads a small stack.
- `parallel`: a very large or infinite `timeout` ended at once instead of waiting.
- `parallel`: a `Barrier` that was reset twice could release a waiter as if all parties had arrived.
- `parallel`: a worker could be told that it already holds a `Lock` that a finished worker had left locked.
- `parallel`: an object of an imported module's class could return from a worker as the main program's class of the
  same name.
- `parallel.spawn` throws if the file was edited and another function is now at the place of the spawned one. It
  ran the other function.
- `parallel`: finished tasks that were never joined kept their threads.
- `parallel`: a task that was never joined kept its result until the program ended, so a program that spawns
  and drops its tasks (`discard parallel.spawn(...)`) grew by every result. Dropping the Task now frees it.
- `parallel.spawn` of a function from a bundled Kirito module (`statistics.mean`) or one rebuilt by `dump` or
  `serialize` failed only in the worker, reported at `join` as `cannot read source file '<statistics>'`; `spawn`
  refuses it at once, as it does a function from `<main>`: `the function must be defined in a loadable .ki file`.
- C++ API: a NaN or -inf timeout passed to a `ConcurrentQueue`, `Lock`, `Event`, `Semaphore` or `Barrier` reached
  the condition variable's conversion to nanoseconds, which is undefined. Every primitive throws `parallel: timeout
  must be >= 0 (use None to wait forever)` for NaN or a negative timeout, as the `parallel` module already did.
- `parallel`: when the spawned function's file no longer parses in the worker, the error names `file:line:col`.
- `parallel`: a `Queue` or another primitive loaded from the dump of another run is refused. It could refer to an
  unrelated object.
- C++ API: `Integer`, `Float` and `String` wrappers can be passed to `List::push`, `Set::add`, `Set::contains` and
  `Dict::set`, and `compare` accepts any integer type.
- C++ API: `List::contains` could read freed memory when an `_eq_` changed the list.
- C++ API: `dumpfmt::write` failed with "dangling handle" on a value that nothing else refers to and whose
  `_getstate_` allocates.
- C++ API: `Value::equals` gives the answer of Kirito's `==`. It ignored the `_eq_` of instances inside containers,
  and did not compare an Integer with a `Complex`.
- C++ API: `evalIn` with a scope, or `newScope` with a parent, that is not a scope read the handle as one;
  both throw `expected a scope (global(), newScope or newModuleScope), got '<type>'`.
- C++ API: `value()` and `vm()` of an empty `PinnedHandle` used a null VM pointer; they throw
  `empty PinnedHandle (no VM)`.
- C++ API: code run with `evalIn` in a `newScope` whose parent is not `global()` could not use a name bound only in
  that parent (or a scope above it): the compile-time check said `name 'x' is not defined`, although the run time
  finds it on the scope chain. A name resolves wherever the chain binds it, up to `global()`. And an
  `InlineFunction` that read a name looked up by name when it runs (one bound in such a parent, in a non-module
  `evalIn` scope itself, or by `registerGlobal`) was refused with inlining on (`cannot inline InlineFunction`), though
  it ran with `--no-inline`: it inlines, reading the name as the call does.
- C++ API: a `PinnedHandle` emptied by `reset()` or a move still gave the handle it had released through
  `handle()` and its conversion to `Handle`, which a use could reach while nothing pinned it any more; an empty
  one gives `Handle{}`.
- C++ API: a `Value` of one VM used with a `Value` of another (an operator, `equals`, `contains`, `setAttr`,
  `call`, `Value(vm, value)`, a `List`/`Dict`/`Set` constructor, insertion or lookup) read an unrelated
  object; it throws `<operation>: the Value belongs to another KiritoVM`. An empty right operand reports
  itself.
- C++ API: `AuxRoots<N>::operator[]` with an index of `N` or more wrote past its slots; it throws.
- C++ API: a `NativeFunction` made from an empty `std::function` threw `std::bad_function_call` at its first
  call, and `callKw` on a function that is not keyword-aware did the same; the constructor throws, and
  `callKw` binds keywords like a Kirito call. A signature that names a parameter twice is rejected when it is
  made.
- C++ API: `KiritoDispatcher::addLibPath` before the main VM existed gave it the directory twice.
- C++ API: a `registerModule` factory that returns something other than a module is reported at the import,
  naming the module, and is not cached.
- C++ API: `utf8Encode` of a code point above U+10FFFF or of a surrogate wrote invalid UTF-8; it throws.
- C++ API: the wrappers keep the whole `Value` surface: `Dict::at`/`get` hid `Value::at(i)` and the
  one-argument `get(key)`, and `String::contains(text)` hid `contains(const Value&)`, so these calls did not
  compile.
- C++ API: the elements of `Set::items()` and of a Dict's `keys()`, `values()` and `pairs()` are rooted, as
  those of `Value::items()` are; after a `clear()` and a collection they were dangling handles.
- C++ API: a `Handle` fresh from an allocating call in a `List`, `Set` or `Dict` initializer list or in
  `call({...})` was collected by the allocation of an element before it: `List(vm, {"a", vm.makeString("b")})`
  and `Dict(vm, {{"k", vm.makeString("v")}})` held a dangling handle. Every `Handle` and `Value` of the list
  is rooted before the first element is made.
- C++ API: `popAuxRoots()` with no region registered popped an empty vector, and `popAuxRootsTo(mark)` above
  the stack registered null regions that the collector then read; both throw.
- C++ API: adding to a `RootScope` that is not the innermost, and destroying `AuxRoots` out of reverse order,
  abort with `kirito: invariant violated: <rule>` in every build. The first was an `assert`, which `NDEBUG`
  (the Release build) removed, so the shipped library let the misuse corrupt the roots.
- C++ API: a range-for over a `Dict` or a `Set` walked a snapshot of bare handles: a body that changed the
  container and allocated left the elements not yet reached dangling. It walks the rooted snapshot
  `pairs()` / `items()` take.
- C++ API: a range-for over a `List` read on to the length the list had when the loop began: a body that made
  the list shorter (or called Kirito code that did) read past its elements. It checks the length at each step.
- C++ API: a `Handle{}` or a collected handle given to a call that stores it (`List::push` / `set`, `Dict::set`,
  `Set::add`, `Value::setAttr`, the container constructors, `Value::call({...})`, `registerGlobal`, `registerClass`,
  `ModuleBuilder::value`) was stored and failed only at its first use, as `dangling handle (stale generation)`. It
  throws `<operation>: the Handle is empty or stale` and stores nothing. `ObjectArena::requireLive` is the check.
- C++ API: `makeMethod` allocated the method with its `captures` unrooted: a capture made just for the method
  (`{self, vm.makeString("...")}`) was collected by that allocation. It roots them first.
- C++ API: `Value::at(i)` handed the Integer key it made to `getItem` unrooted; a native `getItem` that
  allocated before it read the key found it collected.
- C++ API: `len()` of a native type whose `length()` returns `std::nullopt` threw the C++ text `bad optional
  access`; it throws `type '<T>' has no length`, like `Value::len()`. A negative length throws `type '<T>'
  reported a negative length <n>`; `len()` returned it and `Value::len()` made a huge `size_t` of it.
- C++ API: a native type with `_getstate_` but no `_setstate_` was saved by `serialize`, `dump` and `copy` but
  could not be loaded; it is refused when saved, as such a class is.
- C++ API: a `Parser` given no source text recorded `()` as the source of a one-line function literal, so
  `spawnTask` with that source reported the file as changed; it records none.
- An unknown type name in a `catch` is reported at the `catch` line; it had no position at module level and
  the line of the call inside a function.
- `pow(base, exp)` and `divmod(a, b)` work as the operators `**`, `//` and `%` do, also for a BigInt, a
  Complex and a class with `_pow_`; `pow(int.BigInt(2), 100)` said `type 'BigInt' does not support the binary
  operator '**' with 'Integer'`.
- `inspect(Bytes())` lists `_getstate_` and `_setstate_`, the serialization methods every Bytes has.
- `min` and `max` over a lazy source (`range`, `map`, a generator, ...) failed with "dangling handle" once a
  garbage collection ran, for example `max(range(100000, 900000, 7))`.
- Comparing or ordering `List`s and `Dict`s whose elements' `_eq_` or `_lt_` changes those same containers
  could read freed memory.
- `return` from a `for` inside a `try` whose `finally` runs `continue` or `break` for an outer loop could hang
  or repeat wrong elements.
- Inlined calls returned wrong results if the helper was rebound by another function or method, or declared in
  a block that had not run, or if a parameter default inlined a lambda before a captured parameter.
- Inlined code is limited in size; helpers calling each other several times could take minutes to compile.
- Rebinding the name of an `InlineFunction` says so. If both a default and an annotation fail, the same error
  is thrown as by a `Function`.
- An error in a parameter default names the file of the function, and a default that reads a variable before
  its declaration has run says that the variable is not defined.
- Inlining no longer adds hidden members to classes, and module-level inlined calls do not slow down with the
  number of names in the module.
- Warnings: no false positives for a loop condition that reads a variable of the loop body, for code after a
  `return`, or for calling a parameter named like an outer function. Large `Dict` literals are checked fast.
- `ki DIRECTORY` is an error, and a directory named `x.ki` is not the module `x`.
- Importing a deeply nested module at deep recursion could overflow the stack.
- Constants folded at compile time could be freed while still in use under aggressive garbage collection.
- Calling a native function from C++ with too few arguments could read past the argument list.
- `d[p[1:]]` was parsed as `d[1:]`.
- `--no-inline` was ignored inside `parallel` workers.
- `Tensor` `relu`, `sign`, `maximum` and `minimum` propagate NaN.
- A URL with a user name (`http://user@host/`) gives a clear error; it was looked up as a host name.
- HTTP gzip and deflate responses are checked against their checksum.
- `collections.deque` no longer slows down quadratically when popping from alternating ends.
- `copy.deepcopy` keeps shared references and cycles that cross between containers and class instances.
- `textwrap.wrap` collapses runs of spaces.
- `find`, `index`, `count`, `startswith` and their variants with a `start` scanned the whole String on every
  call, which made loops over one String, such as `xml.parse`, quadratic.
- `tabular` means and medians of large Integers wrapped (six nanosecond timestamps were enough), and variances
  there and in `statistics` lost the differences between large Integers. `statistics` parsed Strings as
  numbers.
- The mean and median of Floats near the largest one are finite: the sum overflowed to `inf`.
- `tabular`: a table whose last column is dropped keeps its rows, a column of the wrong length no longer
  breaks a table without rows, a mask may start with `None`, `df["c"] = range(n)` fills the rows,
  `df.drop("name")` drops only that column, and `readcsv` skips blank lines before the header and a byte order
  mark.
- `itertools.combinations` of nearly all elements took exponential time or was refused as too large,
  `islice` drew one element too many from a one-shot iterator, and `product` with an empty input could throw.
- `csv.format` wrote a row of one empty field so that `parse` lost it, and long cells took quadratic time.
- `semver` compares numeric prerelease identifiers of any size, accepts `^ 1.2.3`, `1.2.3 - *` and build
  metadata in ranges, and sorts in O(n log n).
- `heapq.nsmallest` and `nlargest` keep the order of equal elements.
- `xml` decodes an entity that follows a stray `&`.
- `tee` reports an error while flushing instead of hiding it.
- `tensor.split` of an empty axis into a huge number of sections throws instead of hanging, and oversized
  section sizes are reported clearly.
- `random.randrange` over a range close to the full 64 bits draws a member of it. The count of members
  overflowed, and the result was arbitrary.
- Windows: a thread exiting could crash the process (seen in 32-bit builds using `parallel`).
- Seeking a file beyond what the file system can address throws. It was ignored, and the next read returned
  data from the old position.
- `sys.exit` lost data that had been written to files still open.
- A failed write (a full disk) was not reported by `flush`, `close`, the end of a `with` block, `io.print`,
  `serialize.save`, `dump.save` and the end of the program. They throw, or the exit status is 1.
- `serialize.save` emptied the existing file before it found out that the value cannot be serialized.
- `json.stringify` crashed if the `_str_` of a key changed the container being written, and `serialize` and
  `dump` did if a `_getstate_` changed it.
- A `_setstate_` sees the restored members of its state and the variables its class captured. Derived values
  could be silently wrong after `loads` and `copy.deepcopy`.
- An error message that contains a NUL character was cut there. C++: `KiritoError::message()` returns it whole.
- Loading a long chain of containers took time quadratic in its length.
- Programs started by `sys.shell` and `sys.createprocess` ran with SIGPIPE ignored: `yes | head` never ended.
- Two `parallel` workers that called `sys.createprocess` at the same time could deadlock: each child kept the
  other's pipes open.
- Windows: scripts and files with non-ASCII names can be opened.
- Windows: environment variables are read and written as Unicode: by `getenv`, `setenv`, `unsetenv`, `environ`
  and `gettempdir`, for the `KIRITO_*` variables and `USERPROFILE`, and in what a child process inherits. They
  went through the ANSI code page: another program saw other characters than `setenv` was given, and a value
  it had set lost the characters outside that page. A file name, variable or argument with an unpaired
  surrogate, which has no UTF-8 form, throws `'utf-16' codec can't decode <source> at unit <n>: unpaired
  surrogate`.
- `sys.createprocess` leaked file descriptors when there were too few to start the program.
- `sys.getenv`, `setenv` and `unsetenv`, and the paths of `save` and `load`, reject a NUL character.
- `time.make` gave a wrong date for a month above 14 or below -9, and `DateTime.format("%Z")` named the local
  time zone.
- `math.floor` and `math.ceil` of an Integer beyond 2**53 could be off by one.
- `csv.parse` dropped a last row that is one quoted empty field.
- A function written inside an f-string could be dumped but not loaded again.
- A `Slice` value works as a key on `String` and `Bytes`, as it did on `List`.
- Tensor operations that drop the gradient (`diag`, `tril`, `triu`, `real`, `imag`, `conj`, `angle`, a partial
  index) warn like the others.
- `Matrix.apply` and `ComplexMatrix.apply` could write outside the result if the callback resized the matrix.
- `tensor.stack` and `concatenate` over a lazy source could fail with "dangling handle".
- `t[::-1] = t` and other overlapping assignments of a tensor to itself corrupted it.
- `int.isprobableprime` and `randomprime` did no test at all for a huge round count.
- `inverse` of a matrix and `tensor.inv` reject exactly the singular matrices that `solve` does, instead of
  returning garbage for some. Other results may differ in the last digits.
- `round` of an Integer is exact. `int.isprime` is fast up to 2**64, not 2**63. `BigInt` true division is
  correctly rounded also where the operands exceed a Float. `math.prod` gives every result that fits.
- Tensor: `norm` with an infinite order, `angle` and `searchsorted` respect NaN; `linspace` ends exactly at
  `stop`; gradients of `x ** 0` at 0 and of divisions by tiny numbers; `-0.0` survives broadcasting; nested use
  of one `nograd()` object; a List that contains itself is an error.
- `random.uniform` never returns its upper bound or infinity.
- `lstrip`, `rstrip`, `rindex` and `rpartition` name themselves in their error messages.
- A `connect` with a timeout, so also every HTTP request, crashed the process from 1024 open files on.
- Socket timeouts: `settimeout(0)` removes an earlier limit, a tiny limit is not "no limit", and a huge one
  waits long instead of failing. Windows: a refused connection is reported at once, not as a timeout.
- HTTP client: `100 Continue` was taken for the response, `HEAD` and 304 replies marked as gzip threw, a URL
  without a path but with a query failed, fragments were sent to the server, and relative redirects were
  resolved wrongly. A `POST`, `PUT` or `PATCH` without a body announces its length of 0.
- HTTP client: a `Cookie` header followed a redirect to another host, and the boundary of a file upload was a
  constant, so that an uploaded file could add form fields.
- `net.Session`: cookies given for one call or put in the jar by hand were tied to the wrong host; deleted
  and `Secure` cookies are respected; a method called without its URL throws.
- `net.urlsplit` took a URL inside the query for the URL itself.
- Sockets: a host name with a NUL was cut there, and integers beyond 32 bits were truncated.
- `crypto.ecverify` returns `False` for a malformed signature.
- `regex.compile` read past the end of a pattern such as `"[a-\\"`, and hung on nested repetitions of an empty
  group.
- Regex group numbers, counts and flags beyond 32 bits are no longer cut down.
- `DateTime.format` gives the same result on every platform. With a flag, width or modifier, `%Z`, `%z` and
  `%s` used the local time zone; a text of 262,144 characters or more became `""`, and a NUL cut it.
- `time.strptime` ignored everything after a NUL.
- C++: using an empty `Value` throws instead of crashing.
- Clearer errors from `sys.createprocess`, `DataFrame.describe` and `GroupBy.agg`.
- Windows: `round(0.49999999999999994)` was `1` (the C library adds one half); `round` and `Tensor.round`
  now round half away from zero themselves on every platform.
- `round(x, ndigits)` is the Float nearest to the exact decimal rounding of `x`, on every platform. It scaled by
  `10**ndigits` in long double, where the C library's `powl` is one bit off for some `ndigits`, and used
  `printf` then `strtod` where there is no long double. A NaN or an infinity with an `ndigits` below `-323`
  became a zero; it passes through, as documented.
- Windows: `net.getaddrinfo` without a type returned `[]`; every address is listed as `stream` and `dgram`.
- Windows: `sys.shell` mangled every command holding a `"`, so a quoted program path failed with exit code
  9009; the command reaches `cmd.exe /d /s /c` as written. A process that cannot start names the system's
  reason (`failed to start '<program>': <reason>`) instead of `(error <code>)`.
- Windows: `sys.getenv` reported a variable set to `""` by `setenv` as not set.
- A file opened in mode `"a"` reported position `0` until its first write on Windows, and after `seek` and a
  write `tell` gave the seek target plus the bytes written on every platform; it now reports the end.
- `path.remove` and `path.rmtree` of a path below a file threw `Not a directory` on POSIX even with
  `missingok = True`; such a path does not exist, as on Windows.
- Test runners: an error case passes only with exit status 1 (a crash after the right message failed to fail),
  golden outputs are compared byte for byte including the last newline, every program has a time limit
  (`KI_TIMEOUT`, 300 s), the self-host runner needs its `PASS` line, and a renamed golden named in a CMake
  list stops the configure instead of losing its soak or timeout run. Every golden and error case gets its own
  temporary directory, which is also its `TMPDIR`, `TMP` and `TEMP`, so variants that run at the same time no
  longer remove each other's files. The `--no-inline` runs of the goldens limited to 60 s are limited too, and
  every other golden and error case stops after 600 s instead of CTest's 1500 s. New:
  `tools/scripts/coverage.sh` (CMake preset `coverage`) lists the interpreter lines that no golden or error
  case executes.
- Tools: `check_env.sh` stopped at an optional `clang++` that is too old, calling it required, and without a
  word at a version it cannot read; it notes either and checks the rest. `post_work_check.sh` no longer starts
  two compiles where the memory holds none (it stops and says so) and validates
  `PW_MAX_JOBS`/`PW_SANITIZER_JOBS`. `prepare_release.sh` reported every executable as passing when
  `test_release.sh` could not run one (no Wine, say), and its `--out` emptied any directory, `docs` included;
  it now takes the smoke test's exit status and refuses a non-empty directory that holds no `SHA256SUMS`.
  `build_all.sh` rejects arguments. The error-case runner checks the non-ASCII text of an `.experr` (it
  dropped every such byte). `build_docs.py` fails on a link to a missing page or anchor (three such links are
  fixed), and a `<!--norun-->` must stand on the line right above its block. The editor definitions highlight
  the `bits` module. The fuzzers run each input with `io`, `path`, `net` and `sys` disabled: a coverage-guided
  run could reach `sys.shell` or `path.rmtree` on the machine, and `sys.exit` ended it. `test_examples.sh` and
  `test_big_projects.sh` fail on an example or project they do not run, where it went untested.
  `post_work_check.sh` checks the toolchain versions (`check_env.sh`) before building, `prepare_release.sh`
  the packing tools before its build, and `test_release.sh` fails an `.experr` without text, as the CMake
  runner does. `examples/deep_learning/run_all.sh` resolves a relative interpreter path before changing
  directory.
- C++ tests pin the message of each error they expect instead of accepting any exception, and every negative
  check of the kpm integration test first proves that the action took place: a kpm that does nothing fails.
- The 13 goldens that print a traceback also run with `--no-inline` (and at `--gc-threshold 1` with it), as
  every other golden does: an inlined call keeps its frame, so a frame that inlining loses or adds fails the
  run. `parallel_worker_inline_flag` tells whether a VM inlines by importing a module that compiles only
  without inlining (its traceback probe could no longer tell), and the child processes of
  `audit_v1151_regressions` run with `--no-inline` when the test does.
- Tests of the language that were C++ programs running Kirito snippets are `.ki` goldens now: 37 new goldens
  take the cases of 53 C++ files, 12 of which are gone (among them the network client, module fuzz,
  native-value serialization, string-literal fuzz and cross-VM serialization tests); what stays in C++ tests
  the embedding API or VM internals, and each file says why. `tests/scripts/kichild.ki` runs generated source,
  compile errors and the command line in a child `ki`, with `--no-inline` when the golden runs with it, and
  passes the threshold of a `--gc-threshold 1` twin to the child in `KIRITO_GC_THRESHOLD`. Loading a dump or
  serialize blob in a fresh VM is checked in a child `ki`. Three goldens joined the `--gc-threshold 1` soak
  list. Two C++ checks had tested nothing: a nested f-string 4000 deep never reached the depth limit (a
  placeholder cannot reuse an enclosing quote, so the third level is already an error), and a fused `filter`
  with a side-effecting predicate was a parse error in both inlining modes; the goldens check what they meant
  to.
- The docs checker (`test_docs_examples.py`) fails on a `# =>` it cannot check (on a line of its own, after a
  call that prints) instead of ignoring it, checks `io.print(x)# => V`, and takes a note only in parentheses,
  so `# => 1  2` no longer passes for a line that prints `1`. Its blocks run in a fresh temporary directory,
  not in the caller's. 20 documented outputs that nothing checked and 57 notes were rewritten; one course
  block read a file that only the block before it wrote.
- `test_release.sh` skips for `dist/debug-asan` and `dist/debug-tsan` the goldens the sanitized CMake builds
  skip, and the TLS-only goldens for a binary built without OpenSSL, reading both lists from
  `tests/CMakeLists.txt` and naming them in its output; `debug-asan` runs with the post-work gate's stack size
  and leak detection.
- `test_examples.sh` compares the output of each example with `examples/<name>.expected` (11 of 12; the
  benchmark prints timings), where it checked the exit status only.
- Weak checks made real: the TLS `verify` rejections and the `starttls` argument errors pin their messages, a
  machine without IPv6 says on stderr that it skipped the `::1` round trip, and a check that compared the `id`
  of two names holding the same small Integer (always equal) now rebinds one of them.
- `sys.getenv` of a name holding `=` returned part of another variable's value on POSIX (`getenv("A=B")` read
  `A=B=C`); such a name, like `""`, is never set.
- `path.getcwd()` returned `""` when the current directory had been removed; it throws.
- `bind: cannot resolve host` reads `bind: could not resolve host`, as for `connect` and `sendto`. The check
  behind `gzip: truncated FEXTRA` could never fail and is gone; such data gives `gzip: truncated
  header/stream`.
- Docs: the getting-started page gave the old import order, and the `sys` page said that an empty value removes
  a variable on Windows.
- The garbage collector counted objects, not the memory they own, so a few huge values never triggered a
  collection: 40 discarded 4000x4000 matrices exhausted 2 GB. The bytes a value owns outside itself (a
  Matrix's numbers, a String's text, a List's elements, a BigInt's digits, a Tensor, Bytes, a BytesIO, a
  compiled Regex, a Match's group names, a Bits value wider than 64 bits, an HTTP Response's body, a joined
  Task's result) now count too, also when a value grows in place; memory in use stays within about twice the
  live data plus 96 MB (a loop compiling one long pattern 60000 times peaked at 800 MB, 70 MB now). C++ types
  report theirs through the new `Object::nativeBytes()`.
- A `Function` stored as a class variable and called through an instance, with no parameter for the instance,
  reported "'f' takes 0 positional argument(s) but 0 were given"; the counts include the instance, which the
  message says: `f() takes at most 0 positional argument(s) but 1 given (counting the bound receiver)`.
- A function loaded by `serialize` or `dump` was named `__kirito_deser_result__` in errors and tracebacks,
  whose columns were shifted by that name; it keeps its own name. `dump` writes format 2 and `serialize`
  `KSER2`, which carry the name; blobs of the earlier formats still load (their functions show as anonymous).
- `dump` stored Bytes as a latin-1 String, 1.5 times their size for random data (50000 bytes took 75106); it
  stores them as they are. `serialize` writes them as one character per byte.
- A short `\U` escape in a regex said `incomplete \x/\u escape`; each of `\x`, `\u` and `\U` names itself and
  its digit count: `incomplete \U escape (8 hex digits expected)`.
- A Complex with a -0.0 imaginary part printed `+0.0i`, unlike its `.im`; both parts print as `String(Float)`
  does: `complex.of(0.0, -0.0)` is `0.0-0.0i`. `complex.cbrt` of a zero is exactly `0+0i`.
- A socket or HTTP call that its timeout stopped threw the system's words for the stall (`recv failed:
  Resource temporarily unavailable` on Linux, a Winsock code on Windows), also for `accept`, and a TLS
  handshake with a silent peer said only `failed`. All say `<operation> timed out after <seconds> s` now
  (`recv timed out after 0.3 s`, `TLS handshake with example.com timed out after 2.0 s`), HTTPS included,
  which said `HTTPS recv timed out`. A non-blocking socket's stall still fails with the system's reason. A
  socket from `accept` or `fromfd` knows the timeout it inherited. `recvall` names itself in its errors (it
  said `recv failed`).
- `json.loads("")` says `unexpected end of input`; a Tensor that requires a gradient says `cannot serialize or
  dump`, since `dump` refuses it too.
- Tests: `test_net_tls` (an OpenSSL server in the test's process) stays a C++ test, so every TLS build tests
  the TLS client, also where python3, the openssl command or a POSIX shell is missing; it pins the
  hostile-peer and timeout messages. `tests/net_tls_server.py` serves the golden TLS client cases (chunked,
  gzip, large bodies, a byte echo, a STARTTLS greeting, hostile peers) on ports it chooses itself and names in
  a file (`--portfile`), since a guessed port can be taken; `spec_net_tls` takes its port from the system.
  `spec_net_tls` and `tls_client_against_python_server` fail when a tool is missing instead of printing their
  pass line, are registered only where the tools exist, and `test_release.sh` skips them for a Windows binary.
  `tests/net_tls_server.py` ends itself after 900 s, so a failed golden cannot leave it running.
  `serialized_graphs_load_in_a_fresh_process` passes paths as arguments, since a Windows path in a string
  literal reads as escapes. New goldens: random OS entropy, Integer/Float comparison, json numbers, name
  resolution, native values through both codecs, HTTP redirect rules and HEAD, socket and TLS timeouts, and
  invalid UTF-8 from a file, standard input, a BytesIO, a process, an HTTP response and its headers, the
  environment, directory names, arguments, percent escapes and serialized data; text reads by characters at
  every size (with a seeded fuzz against a model) and binary standard input. The random-arguments fuzz checks
  the values of `math.sqrt`, `log` and `factorial` (which never succeeded in it before), and the inflate size
  cap is tested at exactly the cap and one past it. The process goldens use the binary standard streams
  instead of /dev/stdin and /dev/stdout, so they run on Windows. The self-host lexes a program from its bytes
  and reads standard input as bytes, so the invalid-UTF-8 standard input goldens run in it too.
- `json.dumps` accepted a structure nested 1001 deep, which `json.parse`, `==`, `<` and `String` refuse; it
  refuses it too. The 1000 of those five is one constant.
- `String.replace` and `join` checked the 256 MiB cap only after appending, so the buffer grew several times
  past the cap before the error (or `std::bad_alloc` under a memory limit). `replace` counts the matches and
  checks the size first, then allocates once; `join` checks each piece before appending it.
- `dump` wrote lengths and counts as 32 bits without a check: a String or Bytes of 4 GiB or more, or a
  container of 2³² or more elements, was silently truncated. It throws `cannot dump: ... is too large for the
  format`; `serialize` and `dump` refuse a graph of more than 2³² − 2 values.
