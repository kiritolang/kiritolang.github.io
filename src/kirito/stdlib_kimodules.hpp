#ifndef KIRITO_STDLIB_KIMODULES_HPP
#define KIRITO_STDLIB_KIMODULES_HPP

// Standard-library modules authored in idiomatic Kirito and frozen into the binary as source. Each
// is registered with vm.registerSourceModule(name, src) and evaluated once per VM on first import.
// Keeping these in Kirito (rather than C++) dogfoods the language and keeps the modules terse; the
// performance-critical primitives they build on (list/dict/set, sort, string ops) are already native.

#include <string_view>

namespace kirito::kimod {

// --- itertools: combinators that return Lists ---------------------------------------------------
inline constexpr std::string_view itertools = R"KI(
var count = Function(start: [Integer, Float] = 0, step: [Integer, Float] = 1, stop: [Integer, Float, None] = None):
    # Bounded count: requires stop (unbounded would never return a List). Returns [start, start+step, ...).
    if stop == None:
        throw "itertools.count needs a stop bound (no lazy generators)"
    # NaN compares False with everything, so it would end the count at once, silently.
    if start != start:
        throw "itertools.count: start must not be NaN"
    if step != step:
        throw "itertools.count: step must not be NaN"
    if stop != stop:
        throw "itertools.count: stop must not be NaN"
    if step == 0:
        throw "itertools.count step must not be zero"
    # In Floats: `stop - start` of two Integers may itself leave the Integer range.
    if (Float(stop) - Float(start)) / step > _MAXCOMBINATIONS:
        throw "count: result too large (> " + String(_MAXCOMBINATIONS) + " elements)"
    var integers = isinstance(start, "Integer") and isinstance(step, "Integer")
    var out = []
    var x = start
    while x < stop if step > 0 else x > stop:
        out.append(x)
        # An Integer step that would leave the Integer range would also pass stop, which lies inside it.
        if integers and (x > _INTMAX - step if step > 0 else x < _INTMIN - step):
            break
        var nx = x + step
        if nx == x:                  # a Float step below the spacing of the Floats would never reach stop
            throw "itertools.count step " + String(step) + " is too small to advance from " + String(x)
        x = nx
    return out

var repeat = Function(value, times: Integer):
    if times > _MAXCOMBINATIONS:
        throw "repeat: result too large (> " + String(_MAXCOMBINATIONS) + " elements)"
    var out = []
    for i in range(times):
        out.append(value)
    return out

# Sources whose every pass yields the same elements (the built-in lazy views restart), so one pass tells the
# size of the result; a user _iter_ class may be one-shot and is counted element by element.
var _SIZED = ["List", "String", "Bytes", "range", "Set", "Dict"]
var _REITERABLE = _SIZED + ["iterator", "map", "filter", "zip", "enumerate"]
var cycle = Function(iterable, times: Integer):
    var out = []
    var i = 0
    while i < times:                 # not range(times): a huge count must reach the size check below
        var before = len(out)
        for x in iterable:
            if len(out) == _MAXCOMBINATIONS:
                throw "cycle: result too large (> " + String(_MAXCOMBINATIONS) + " elements)"
            out.append(x)
        if len(out) == before:
            return out               # an exhausted or empty source adds nothing in any later pass either
        if i == 0 and type(iterable) in _REITERABLE and times > _MAXCOMBINATIONS // len(out):
            throw "cycle: result too large (> " + String(_MAXCOMBINATIONS) + " elements)"
        i = i + 1
    return out

var chain = Function(lists):
    var out = []
    for lst in lists:
        for x in lst:
            out.append(x)
    return out

var islice = Function(iterable, start: Integer, stop: Integer, step: Integer = 1):
    if step <= 0:
        throw "step for islice() must be a positive integer"
    if start < 0 or stop < 0:
        throw "start and stop for islice() must be non-negative"
    var out = []
    if start >= stop:
        return out
    var i = 0
    for x in iterable:
        if i >= start and (i - start) % step == 0:
            out.append(x)
        i = i + 1
        if i >= stop:                # leave BEFORE drawing another element: a one-shot source keeps it
            break
    return out

var accumulate = Function(iterable, func = None):
    # `first` (not `total == None`) marks the leading element, so accumulate([None, 1, 2]) folds the
    # leading None instead of treating it as "not started yet".
    var out = []
    var first = True
    var total = None
    for x in iterable:
        if first:
            total = x
            first = False
        elif func == None:
            total = total + x
        else:
            total = func(total, x)
        out.append(total)
    return out

# Guard the eager combinators (product/permutations/combinations) so a huge request throws a clean,
# catchable error instead of OOMing/hanging the VM — matching the native range/repetition resource
# policy. ~10M rows is far past any realistic materialised result.
var _MAXCOMBINATIONS = 10000000
var _INTMAX = 9223372036854775807
var _INTMIN = -9223372036854775808

var product = Function(lists):
    # Cartesian product of a list of iterables -> list of lists. A pool is walked once per row built so far,
    # which a lazy or one-shot source cannot repeat, so such a pool is read once into a List. A sized one is
    # kept as it is: a huge range must reach the size check below, not be materialised first.
    var pools = []
    for pool in lists:
        pools.append(pool if type(pool) in _SIZED else List(pool))
    for pool in pools:
        if len(pool) == 0:           # before the size check: the product is empty however large the others are
            return []
    var out = [[]]
    for pool in pools:
        # Check the PROJECTED size before building this pool's multiply, so an oversized product throws
        # up front instead of first materialising 10^8 rows.
        if len(out) * len(pool) > _MAXCOMBINATIONS:
            throw "product: result too large (> " + String(_MAXCOMBINATIONS) + " combinations)"
        var nxt = []
        for prefix in out:
            for item in pool:
                var combo = prefix.copy()
                combo.append(item)
                nxt.append(combo)
        out = nxt
    return out

var permutations = Function(items, r: [Integer, None] = None):
    var n = len(items)
    var k = r
    if k == None:
        k = n
    var result = []
    if k < 0:
        throw "r for permutations() must be non-negative"
    if k > n:
        return result
    # Guard the eager result up front: the count is n*(n-1)*...*(n-k+1). Throw a clean error rather
    # than OOMing/hanging on a huge request (mirrors the native range/repetition resource policy).
    var pcount = 1
    var pj = 0
    while pj < k:
        pcount = pcount * (n - pj)
        if pcount > _MAXCOMBINATIONS:
            throw "permutations: result too large (> " + String(_MAXCOMBINATIONS) + " permutations)"
        pj = pj + 1
    # Iterative DFS (recursion is discouraged in Kirito): each frame is a list of chosen indices.
    # Pushing candidate indices in descending order makes the smallest pop first, so the emission
    # order matches the classic recursive enumeration exactly.
    var stack = [[]]
    while len(stack) > 0:
        var chosen = stack.pop()
        if len(chosen) == k:
            var perm = []
            for idx in chosen:
                perm.append(items[idx])
            result.append(perm)
            continue
        var i = n - 1
        while i >= 0:
            if i not in chosen:
                stack.append(chosen + [i])
            i = i - 1
    return result

var combinations = Function(items, r: Integer):
    var n = len(items)
    var result = []
    if r < 0:
        throw "r for combinations() must be non-negative"
    if r > n:
        return result
    # Guard the eager result up front: the count is C(n, r), built with the exact multiplicative
    # binomial recurrence so it stays integer at each step. Throw rather than OOM on a huge request.
    var ccount = 1
    var cj = 0
    while cj < min(r, n - r):        # C(n, r) == C(n, n - r); this side never exceeds the result
        ccount = ccount * (n - cj) // (cj + 1)
        if ccount > _MAXCOMBINATIONS:
            throw "combinations: result too large (> " + String(_MAXCOMBINATIONS) + " combinations)"
        cj = cj + 1
    # Iterative DFS (no recursion): each frame is [chosen indices, next-start]. Pushing the next
    # candidate indices in descending order keeps emission in ascending lexicographic order.
    var stack = [[[], 0]]
    while len(stack) > 0:
        var frame = stack.pop()
        var chosen = frame[0]
        var start = frame[1]
        if len(chosen) == r:
            var comb = []
            for idx in chosen:
                comb.append(items[idx])
            result.append(comb)
            continue
        # Stop where too few indices remain to complete the selection: every frame then leads to a result.
        var i = n - r + len(chosen)
        while i >= start:
            stack.append([chosen + [i], i + 1])
            i = i - 1
    return result

var takewhile = Function(pred, iterable):
    var out = []
    for x in iterable:
        if not pred(x):
            break
        out.append(x)
    return out

var dropwhile = Function(pred, iterable):
    var out = []
    var dropping = True
    for x in iterable:
        if dropping and pred(x):
            continue
        dropping = False
        out.append(x)
    return out

var filterfalse = Function(pred, iterable):
    var out = []
    for x in iterable:
        if not pred(x):
            out.append(x)
    return out

var compress = Function(data, selectors):
    var out = []
    var i = 0
    for x in data:
        if i < len(selectors) and selectors[i]:
            out.append(x)
        i = i + 1
    return out

var starmap = Function(func, argtuples):
    var out = []
    for args in argtuples:
        out.append(func(args))
    return out

var pairwise = Function(iterable):
    var out = []
    var prev = None
    var first = True
    for x in iterable:
        if not first:
            out.append([prev, x])
        prev = x
        first = False
    return out

var ziplongest = Function(lists, fillvalue = None):
    var longest = 0
    for lst in lists:
        if len(lst) > longest:
            longest = len(lst)
    var out = []
    for i in range(longest):
        var row = []
        for lst in lists:
            if i < len(lst):
                row.append(lst[i])
            else:
                row.append(fillvalue)
        out.append(row)
    return out

var groupby = Function(iterable, key = None):
    # Group CONSECUTIVE elements sharing a key -> list of [key, [members...]].
    var out = []
    var haveCur = False
    var curKey = None
    var curGroup = []
    for x in iterable:
        var k = x
        if key != None:
            k = key(x)
        if haveCur and k == curKey:
            curGroup.append(x)
        else:
            if haveCur:
                out.append([curKey, curGroup])
            curKey = k
            curGroup = [x]
            haveCur = True
    if haveCur:
        out.append([curKey, curGroup])
    return out
)KI";

// --- functools ---------------------------------------------------------------------------------
inline constexpr std::string_view functools = R"KI(
# A unique sentinel (distinct object identity) meaning "no initial value supplied" — so an explicit
# `initial = None` is a real seed (Python parity), NOT confused with the argument being omitted.
var _reduce_unset = []
var reduce = Function(func, iterable, initial = _reduce_unset):
    # `have` tracks whether we hold an accumulator yet — by IDENTITY against the sentinel, not `== None`,
    # so a legitimate None seed (or a fold that produces None) is not mistaken for an empty sequence.
    var acc = initial
    var have = id(initial) != id(_reduce_unset)
    for x in iterable:
        if have:
            acc = func(acc, x)
        else:
            acc = x
            have = True
    if not have:
        throw "reduce of empty sequence with no initial value"
    return acc

var partial = Function(func, bound: List):
    # partial(f, [a, b]) -> g(rest...) calls f(a, b, rest...). `bound` is a list of leading args,
    # SNAPSHOT at creation (like Python's functools.partial) so a later mutation of the caller's list
    # never leaks into subsequent calls.
    var frozen = bound.copy()
    return Function(rest):
        var allargs = frozen.copy()
        for x in rest:
            allargs.append(x)
        return func(allargs)

var cache = Function(func):
    # Memoize a single-argument function (the argument must be hashable). Returns a wrapper.
    var store = {}
    return Function(x):
        if x not in store:
            store[x] = func(x)
        return store[x]
)KI";

// --- collections: deque, Counter, defaultdict (as classes) -------------------------------------
// (No OrderedDict: Kirito's built-in Dict already preserves insertion order, so it is unneeded.)
inline constexpr std::string_view collections = R"KI(
class deque:
    # Amortized-O(1) both-end deque via two stacks: `_front` holds the left portion in REVERSED order
    # (its END is the logical left end) and `_back` holds the right portion in logical order. So
    # appendleft/popleft touch _front's end and append/pop touch _back's end — all O(1). When the pop
    # side is empty, only HALF of its counterpart is moved across (a half-steal), leaving ~half on each
    # side; this keeps BOTH ends amortized O(1) for EVERY access pattern — including alternating
    # pop/popleft (the palindrome / two-pointer pattern), which a full transfer would degrade to O(n^2)
    # — vs the old List with insert(0)/pop(0) that made FIFO use O(n^2).
    var _init_ = Function(self, items = None):
        self._front = []
        self._back = []
        if items != None:
            for x in items:
                self._back.append(x)
    var append = Function(self, x):
        self._back.append(x)
    var appendleft = Function(self, x):
        self._front.append(x)
    var pop = Function(self):
        if len(self._back) == 0:
            if len(self._front) == 0:
                throw "pop from an empty deque"
            # Rebalance only HALF of _front into _back (moving ceil(m/2), keeping the rest): a FULL
            # transfer makes alternating pop/popleft O(n^2), while a half-steal leaves ~m/2 on each
            # side so ~m/2 ops run before the next rebalance -> amortized O(1) for every pattern.
            # _front[0] is the logical rightmost, so append _front[moveCount-1..0] to put the rightmost
            # at _back's end; keep the left half in _front.
            var m = len(self._front)
            var moveCount = m - m // 2
            var j = moveCount - 1
            while j >= 0:
                self._back.append(self._front[j])
                j = j - 1
            self._front = self._front[moveCount:]
        return self._back.pop()
    var popleft = Function(self):
        if len(self._front) == 0:
            if len(self._back) == 0:
                throw "pop from an empty deque"
            # Symmetric half-steal: move ceil(k/2) of _back's LEFT portion into _front. _back[0] is the
            # logical leftmost, so append _back[moveCount-1..0] to put the leftmost at _front's end.
            var k = len(self._back)
            var moveCount = k - k // 2
            var j = moveCount - 1
            while j >= 0:
                self._front.append(self._back[j])
                j = j - 1
            self._back = self._back[moveCount:]
        return self._front.pop()
    var _tolist = Function(self):
        var out = []
        var i = len(self._front) - 1
        while i >= 0:
            out.append(self._front[i])
            i = i - 1
        for x in self._back:
            out.append(x)
        return out
    var _len_ = Function(self) -> Integer:
        return len(self._front) + len(self._back)
    var _bool_ = Function(self) -> Bool:
        return len(self) > 0
    var _getitem_ = Function(self, i: Integer):
        var f = len(self._front)
        var n = f + len(self._back)
        var k = i
        if k < 0:
            k = k + n
        if k < 0 or k >= n:
            throw "deque index " + String(i) + " out of range for length " + String(n)
        if k < f:
            return self._front[f - 1 - k]
        return self._back[k - f]
    var _str_ = Function(self) -> String:
        return "deque(" + String(self._tolist()) + ")"
    var _iter_ = Function(self):
        return iter(self._tolist())

class Counter:
    var _init_ = Function(self, items = None):
        self._counts = {}
        if items != None:
            for x in items:
                self.add(x)
    var add = Function(self, x):
        if x in self._counts:
            self._counts[x] = self._counts[x] + 1
        else:
            self._counts[x] = 1
    var get = Function(self, x):
        return self._counts.get(x, 0)
    var items = Function(self):
        return self._counts.items()
    var mostcommon = Function(self, n: [Integer, None] = None):
        var pairs = sorted(self._counts.items(), Function(p): return p[1], True)
        if n == None:
            return pairs
        if n < 0:
            return []
        return pairs[0:n]
    var _getitem_ = Function(self, x):
        return self._counts.get(x, 0)
    var _bool_ = Function(self) -> Bool:
        return len(self._counts) > 0
    var _str_ = Function(self) -> String:
        return "Counter(" + String(self._counts) + ")"

class defaultdict:
    var _init_ = Function(self, factory):
        self._factory = factory
        self._data = {}
    var _getitem_ = Function(self, k):
        if k not in self._data:
            self._data[k] = self._factory()
        return self._data[k]
    var _setitem_ = Function(self, k, v):
        self._data[k] = v
    var _contains_ = Function(self, k):
        return k in self._data
    var keys = Function(self):
        return self._data.keys()
    var values = Function(self):
        return self._data.values()
    var items = Function(self):
        return self._data.items()
    var _bool_ = Function(self) -> Bool:
        return len(self._data) > 0
    var _str_ = Function(self) -> String:
        return "defaultdict(" + String(self._data) + ")"
)KI";

// --- statistics --------------------------------------------------------------------------------
inline constexpr std::string_view statistics = R"KI(
var _math = import("math")

# The data as a new List, every element checked before anything is computed: Float() would parse a String and take
# a Bool for 0 or 1, and sorting would fail on a None with a '<' message that names no statistics function.
var _numbers = Function(data, who: String) -> List:
    var out = []
    for x in data:
        if not isinstance(x, "Integer") and not isinstance(x, "Float"):
            throw "statistics." + who + ": the data must be numbers, got '" + type(x) + "'"
        out.append(x)
    return out

var mean = Function(data) -> Float:
    if len(data) == 0:
        throw "mean requires at least one data point"
    data = _numbers(data, "mean")
    # Accumulate in Float space: Float(sum(data)) would sum all-Integer data in int64 FIRST, so a
    # large-integer dataset overflows (and throws) before the conversion.
    var total = 0.0
    for v in data:
        total = total + Float(v)
    var n = Float(len(data))
    if total - total == 0.0:
        return total / n
    # The sum left the range of Float, though the mean of finite numbers never does.
    total = 0.0
    for v in data:
        total = total + Float(v) / n
    return total

var median = Function(data) -> Float:
    var s = sorted(_numbers(data, "median"))
    var n = len(s)
    if n == 0:
        throw "median requires at least one data point"
    if n % 2 == 1:
        return Float(s[n // 2])
    return mean([s[n // 2 - 1], s[n // 2]])

var mode = Function(data):
    # The single most common value. Reuse multimode so the tie rule is IDENTICAL to it (the first value
    # to REACH the max count is not necessarily the first-seen among ties — the old strict-> update
    # picked the former, disagreeing with multimode[0] and CPython). One source of truth for "most common".
    if len(data) == 0:
        throw "no mode for empty data"
    return multimode(data)[0]

# Data beyond 2**400 is scaled by 2**-600, exactly, so that neither its offsets nor their squares overflow
# where the variance itself is finite; below it, n squares overflow only for n beyond 2**200.
var _scaledabove = 2.0 ** 400
var _scaledown = 2.0 ** -600

var _scale = Function(data) -> Float:
    for x in data:
        if abs(Float(x)) > _scaledabove:
            return _scaledown
    return 1.0

# The scaled data relative to its first value, so that the spread of large, close Integers (timestamps)
# survives: as Floats they are already rounded beyond 2**53. The difference is taken between the Integers
# unless it could overflow, and is then so large that the rounding does not matter.
var _offsets = Function(data, scale: Float):
    var out = []
    var base = None
    for x in data:
        if len(out) == 0:
            base = x
        var offset = Float(x) * scale - Float(base) * scale
        var integers = isinstance(x, "Integer") and isinstance(base, "Integer")
        if integers and abs(Float(x) - Float(base)) < 2.0 ** 62:
            offset = Float(x - base) * scale
        out.append(offset)
    return out

# The sum of the squared deviations from the mean, divided by `divisor`.
var _meansquare = Function(data, divisor: Integer) -> Float:
    var scale = _scale(data)
    var offsets = _offsets(data, scale)
    var m = mean(offsets)
    var total = 0.0
    for d in offsets:
        total = total + (d - m) * (d - m)
    return total / Float(divisor) / scale / scale

# The sample variance, or the population one (`population`), for the function `who`, which the messages name.
var _variance = Function(data, population: Bool, who: String) -> Float:
    if population and len(data) < 1:
        throw (who + " requires at least one data point")
    if not population and len(data) < 2:
        throw (who + " requires at least two data points")
    var numbers = _numbers(data, who)
    return _meansquare(numbers, len(numbers) - (0 if population else 1))

var variance = Function(data) -> Float: return _variance(data, False, "variance")
var pvariance = Function(data) -> Float: return _variance(data, True, "pvariance")
var stdev = Function(data) -> Float: return _math.sqrt(_variance(data, False, "stdev"))
var pstdev = Function(data) -> Float: return _math.sqrt(_variance(data, True, "pstdev"))

var multimode = Function(data):
    # All values tied for the highest count, in first-seen order.
    var counts = {}
    var order = []
    var best = 0
    for x in data:
        if x not in counts:
            order.append(x)
        var c = counts.get(x, 0) + 1
        counts[x] = c
        if c > best:
            best = c
    var out = []
    for x in order:
        if counts[x] == best:
            out.append(x)
    return out

var quantiles = Function(data, n: Integer = 4) -> List:
    # Cut points dividing sorted data into n equal groups (the exclusive method, matching
    # CPython statistics.quantiles). `delta` is computed AFTER clamping the index, so a tail cut
    # (n larger than the sample) EXTRAPOLATES past the data range on the edge slope rather than
    # pinning to the min/max -- e.g. quantiles([1, 2], n=4) == [0.75, 1.5, 2.25].
    var s = sorted(_numbers(data, "quantiles"))
    var ld = len(s)
    if ld < 2:
        throw "quantiles requires at least two data points"
    if n < 1:
        throw "quantiles: n must be at least 1"
    var out = []
    var m = ld + 1
    var i = 1
    while i < n:
        var im = i * m
        var j = im // n
        if j < 1:
            j = 1
        elif j > ld - 1:
            j = ld - 1
        var delta = im - j * n
        out.append((Float(s[j - 1]) * Float(n - delta) + Float(s[j]) * Float(delta)) / Float(n))
        i = i + 1
    return out
)KI";

// --- string constants and helpers --------------------------------------------------------------
inline constexpr std::string_view string_mod = R"KI(
var lowercase = "abcdefghijklmnopqrstuvwxyz"
var uppercase = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
var letters = lowercase + uppercase
var digits = "0123456789"
var hexdigits = "0123456789abcdefABCDEF"
var octdigits = "01234567"
var punctuation = "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~"
var whitespace = " \t\n\r"

var capwords = Function(s: String) -> String:
    var parts = []
    for word in s.split(" "):
        if len(word) > 0:
            parts.append(word[0:1].upper() + word[1:].lower())
        else:
            parts.append(word)
    return " ".join(parts)

# --- fuzzy comparison (built on the native String.levenshtein edit distance) -------------------
# A 0.0..1.0 similarity ratio: 1 - editdistance / longerlength. Two empty strings are identical (1.0).
# similarity(a, b): `a` is a String; `b` is either a String (-> one Float score in [0, 1]) or a List
# of Strings (-> a List of per-candidate scores). The List form runs a single native levenshtein call.
var _ratio = Function(alen, dist, blen) -> Float:
    var longer = alen if alen >= blen else blen
    return 1.0 if longer == 0 else 1.0 - dist / longer
var similarity = Function(a: String, b: [String, List]):
    if type(b) == "List":
        var dists = a.levenshtein(b)
        var scores = []
        var i = 0
        while i < len(b):
            scores.append(_ratio(len(a), dists[i], len(b[i])))
            i = i + 1
        return scores
    return _ratio(len(a), a.levenshtein(b), len(b))

# The candidate most similar to `query` (smallest edit distance), or None for an empty list. Ties go
# to the earliest candidate. One native call computes every distance at once.
var closest = Function(query: String, candidates: List):
    if len(candidates) == 0:
        return None
    var dists = query.levenshtein(candidates)
    var best = 0
    var i = 1
    while i < len(dists):
        if dists[i] < dists[best]:
            best = i
        i = i + 1
    return candidates[best]

# Every candidate whose similarity to `query` is at least `cutoff`, as [candidate, score] pairs sorted
# by score descending (a get-close-matches helper, score-annotated).
var fuzzymatch = Function(query: String, candidates: List, cutoff: [Integer, Float] = 0.6):
    var dists = query.levenshtein(candidates)
    var scored = []
    var i = 0
    while i < len(candidates):
        var score = _ratio(len(query), dists[i], len(candidates[i]))   # same ratio rule as similarity()
        if score >= cutoff:
            scored.append([candidates[i], score])
        i = i + 1
    scored.sort(Function(p): return p[1], True)   # by score, descending
    return scored
)KI";

// --- textwrap ----------------------------------------------------------------------------------
inline constexpr std::string_view textwrap = R"KI(
var wrap = Function(text: String, width: Integer = 70):
    if width < 1:
        throw "argument 'width' must be at least 1, got " + String(width)
    # text.split(" ") yields an empty token between adjacent spaces: drop them, so that runs of spaces
    # collapse (CPython's textwrap keeps the runs inside a line).
    var words = []
    for w in text.split(" "):
        if len(w) > 0:
            words.append(w)
    var lines = []
    var current = ""
    for word in words:
        if len(current) == 0:
            current = word
        elif len(current) + 1 + len(word) <= width:
            current = current + " " + word
        else:
            lines.append(current)
            current = word
    if len(current) > 0:
        lines.append(current)
    return lines

var fill = Function(text: String, width: Integer = 70):
    return "\n".join(wrap(text, width))

var indent = Function(text: String, prefix: String) -> String:
    var lines = text.split("\n")
    var out = []
    for line in lines:
        if len(line) > 0:
            out.append(prefix + line)
        else:
            out.append(line)
    return "\n".join(out)

var dedent = Function(text: String) -> String:
    var lines = text.split("\n")
    # Match CPython textwrap.dedent exactly. First normalize whitespace-only lines to empty (CPython's
    # _whitespace_only_re.sub('', text)); such lines never constrain the common margin and must not
    # survive with stray spaces in the result. Then remove the common leading-whitespace PREFIX STRING
    # (not merely its length): mixed tab/space indents only dedent by the characters actually shared,
    # so a line with no common prefix (e.g. "\t\tfoo" vs "  bar") stays unchanged.
    var norm = []
    for line in lines:
        norm.append("" if len(line.lstrip()) == 0 else line)
    var prefix = None
    for line in norm:
        if len(line) == 0:
            continue                                    # blank/whitespace-only lines don't constrain it
        var w = 0                                       # the margin is spaces and tabs only, as in CPython
        while w < len(line) and (line[w] == " " or line[w] == "\t"):
            w = w + 1
        var ws = line[0:w]
        if prefix == None:
            prefix = ws
        else:
            var k = 0
            var m = len(prefix) if len(prefix) <= len(ws) else len(ws)
            while k < m and prefix[k] == ws[k]:
                k = k + 1
            prefix = prefix[0:k]
    if prefix == None or len(prefix) == 0:
        return "\n".join(norm)
    var plen = len(prefix)
    var out = []
    for line in norm:
        if len(line) == 0:
            out.append("")
        elif line[0:plen] == prefix:
            out.append(line[plen:])
        else:
            out.append(line)                            # doesn't start with the common prefix: leave as-is
    return "\n".join(out)
)KI";

// --- base64 (standard alphabet) ----------------------------------------------------------------
inline constexpr std::string_view base64 = R"KI(
var _alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"

var _index = {}
var _i = 0
while _i < len(_alphabet):
    _index[_alphabet[_i]] = _i
    _i = _i + 1

var _byte = Function(v) -> Integer:
    # Validate a single input element is a real byte. Without this, a List holding a value outside
    # 0..255 (or a non-Integer) is silently mangled by the triple arithmetic below (256 -> 0, -1 ->
    # 255): silent data corruption. Bytes/String elements are always in range, so this only ever
    # rejects a malformed List.
    if type(v) != "Integer" or v < 0 or v > 255:
        throw "base64.encode: byte value out of range (0..255): " + String(v)
    return v

var encode = Function(data: [List, Bytes, String]) -> String:
    # data: a List of byte values (0..255), a Bytes, or a String (encoded as UTF-8 bytes).
    # Returns the base64 String.
    if type(data) == "String":
        data = data.encode()
    # Append to a List and join once at the end: `out = out + ch` per char is four full string copies
    # per input triple -> O(n^2) (1 MB took ~an hour). This is the module's own idiom — `decode` below
    # and `csv.formatrow` both build a List and join — so encode now matches it.
    var out = []
    var i = 0
    var n = len(data)
    while i < n:
        var b0 = _byte(data[i])
        var b1 = 0
        var b2 = 0
        var have = 1
        if i + 1 < n:
            b1 = _byte(data[i + 1])
            have = 2
        if i + 2 < n:
            b2 = _byte(data[i + 2])
            have = 3
        var triple = b0 * 65536 + b1 * 256 + b2
        out.append(_alphabet[(triple // 262144) % 64])
        out.append(_alphabet[(triple // 4096) % 64])
        if have >= 2:
            out.append(_alphabet[(triple // 64) % 64])
        else:
            out.append("=")
        if have >= 3:
            out.append(_alphabet[triple % 64])
        else:
            out.append("=")
        i = i + 3
    return "".join(out)

var decode = Function(s: String):
    # Returns a List of byte values.
    var out = []
    var buffer = 0
    var bits = 0
    var padding = False
    for ch in s:
        if ch == " " or ch == "\n" or ch == "\r" or ch == "\t":
            continue                # ignore ASCII whitespace so MIME/PEM line-wrapped base64 round-trips
        if ch == "=":
            padding = True          # padding has started; only '=' (or whitespace) may follow
            continue
        if padding:                 # a real character after '=' is trailing garbage, not valid base64
            throw "invalid base64: data after padding"
        if ch not in _index:
            # The quoted display form of a List element: a control character shows as an escape, not raw.
            throw "invalid base64 character: " + String([ch])[1:-1]
        buffer = buffer * 64 + _index[ch]
        bits = bits + 6
        if bits >= 8:
            bits = bits - 8
            out.append((buffer // (2 ** bits)) % 256)
            buffer = buffer % (2 ** bits)   # keep only the bits not yet written: the buffer stays below 2**14
    # A canonical base64 stream leaves no usable bits over: 6 leftover bits means a lone trailing
    # character (an invalid length), and any non-zero leftover bits mean a truncated/corrupted input.
    # Reject both rather than silently dropping data. Padding-less but
    # otherwise-valid input has zero leftover bits and still decodes.
    if bits == 6:
        throw "invalid base64: a lone trailing character (invalid length)"
    if bits > 0 and buffer % (2 ** bits) != 0:
        throw "invalid base64: truncated or corrupted input"
    return out

# URL-safe variant: '+' -> '-', '/' -> '_'. Encodes/decodes by translating to/from the standard form.
var urlsafeencode = Function(data: [List, Bytes, String]) -> String:
    return encode(data).replace("+", "-").replace("/", "_")

var urlsafedecode = Function(s: String):
    return decode(s.replace("-", "+").replace("_", "/"))
)KI";

// --- csv (simple, RFC-style quoting) -----------------------------------------------------------
inline constexpr std::string_view csv = R"KI(
var _needsQuote = Function(field) -> Bool:
    return "," in field or "\"" in field or "\n" in field or "\r" in field

var formatrow = Function(fields) -> String:
    # Any iterable of fields (a zip or map row too), but not a String, whose characters would become fields.
    if type(fields) == "String" or type(fields) == "Bytes":
        throw "csv: a row must be a List of fields, got " + type(fields)
    var parts = []
    for f in fields:
        # Round-trippable Float text (String() is display-lossy) so CSV data survives a write/read cycle.
        var s = f.repr() if type(f) == "Float" else String(f)
        if _needsQuote(s):
            s = "\"" + s.replace("\"", "\"\"") + "\""
        parts.append(s)
    return ",".join(parts)

# Shared field-splitting core for BOTH csv parsers, so the quoted-field state machine (comma splits,
# "" un-escaping, quotes spanning content) has ONE implementation. `splitrows` decides whether a bare
# newline terminates a row: parse() splits on it; parserow() treats a single line's newline as literal.
# Returns a List of rows (each a List of fields).
var _parserows = Function(text, splitrows, skipblank = False):
    var rows = []
    var fields = []
    var current = []
    var quoted = False          # the current field was quoted, so it exists even if it is empty
    var inQuotes = False
    var i = 0
    var n = len(text)
    while i < n:
        var c = text[i]
        if inQuotes:
            if c == "\"":
                if i + 1 < n and text[i + 1] == "\"":
                    current.append("\"")
                    i = i + 1
                else:
                    inQuotes = False
            else:
                current.append(c)
        elif c == "\"" and len(current) == 0:
            quoted = True
            inQuotes = True             # a quote only OPENS a quoted field at the field start (RFC 4180)
        elif c == ",":
            fields.append("".join(current))
            current = []
            quoted = False
        elif splitrows and c == "\n":
            if skipblank and len(fields) == 0 and len(current) == 0 and not quoted:
                pass                    # a line with nothing on it, not even ""
            else:
                fields.append("".join(current))
                rows.append(fields)
            fields = []
            current = []
            quoted = False
        elif splitrows and c == "\r":
            pass        # \r is skipped (CRLF treated as LF)
        else:
            current.append(c)
        i = i + 1
    # parse(): flush a final row only if something is pending (no phantom row after a trailing newline).
    # parserow(): always one row (an empty line -> [""]).
    if not splitrows or len(current) > 0 or quoted or len(fields) > 0:
        fields.append("".join(current))
        rows.append(fields)
    return rows

var parserow = Function(line: String):
    return _parserows(line, False)[0]

var format = Function(rows) -> String:
    if type(rows) == "String" or type(rows) == "Bytes":
        throw "csv: rows must be a List of rows, got " + type(rows)
    var lines = []
    for row in rows:
        # Read a lazy row (a map, a zip) once, so that its fields can be counted after formatting.
        var fields = row if type(row) == "String" or type(row) == "Bytes" else List(row)
        var line = formatrow(fields)
        # A lone empty field must be quoted: as a blank line it is no row at the end of the text.
        lines.append("\"\"" if line == "" and len(fields) == 1 else line)
    return "\n".join(lines)

var parse = Function(text: String, skipblank: Bool = False):
    # RFC-4180-aware parse: track quote state across the whole text so a quoted field may contain
    # newlines without being split into separate rows. A `\n` is a row terminator only outside quotes.
    return _parserows(text, True, skipblank)
)KI";

// --- heapq (binary min-heap over a List) -------------------------------------------------------
inline constexpr std::string_view heapq = R"KI(
var _siftup = Function(heap, pos):
    var i = pos
    while i > 0:
        var parent = (i - 1) // 2
        if heap[i] < heap[parent]:
            var tmp = heap[i]
            heap[i] = heap[parent]
            heap[parent] = tmp
            i = parent
        else:
            break

var _siftdown = Function(heap, pos):
    var n = len(heap)
    var i = pos
    while True:
        var left = 2 * i + 1
        var right = 2 * i + 2
        var smallest = i
        if left < n and heap[left] < heap[smallest]:
            smallest = left
        if right < n and heap[right] < heap[smallest]:
            smallest = right
        if smallest == i:
            break
        var tmp = heap[i]
        heap[i] = heap[smallest]
        heap[smallest] = tmp
        i = smallest

var heappush = Function(heap: List, item):
    heap.append(item)
    _siftup(heap, len(heap) - 1)

var heappop = Function(heap: List):
    var n = len(heap)
    if n == 0:
        throw "heappop from empty heap"
    var top = heap[0]
    var last = heap.pop()
    if len(heap) > 0:
        heap[0] = last
        _siftdown(heap, 0)
    return top

# Floyd's bottom-up construction: sift down every non-leaf, last to first. O(n), where pushing the
# items one at a time was O(n log n). The heap ops (heapify/heappush/heappop) are the single source of
# the heap invariant that merge builds on.
# Returns a NEW heap; `items` is left alone (unlike Python's in-place heapq.heapify).
var heapify = Function(items):
    var heap = List(items)
    var i = len(heap) // 2 - 1
    while i >= 0:
        _siftdown(heap, i)
        i = i - 1
    return heap

# A stable sort: of equal elements the earliest come first. It is native, so faster than the heap above.
var nsmallest = Function(n: Integer, items):
    return sorted(items)[0:n] if n > 0 else []

var nlargest = Function(n: Integer, items):
    return sorted(items, reverse = True)[0:n] if n > 0 else []

var heapreplace = Function(heap: List, item):
    # Pop the smallest then push item (more efficient than separate pop+push).
    if len(heap) == 0:
        throw "heapreplace on empty heap"
    var top = heap[0]
    heap[0] = item
    _siftdown(heap, 0)
    return top

var merge = Function(lists: List):
    # k-way merge of already-sorted lists: a heap of the k current heads — O(N log k) — not a heapsort
    # of all N elements (O(N log N)). Each entry is [value, listIndex, elemIndex] so the heap orders by
    # value (ties broken deterministically) and we can advance the list a popped head came from.
    var heap = []
    var li = 0
    while li < len(lists):
        if len(lists[li]) > 0:
            heappush(heap, [lists[li][0], li, 0])
        li = li + 1
    var out = []
    while len(heap) > 0:
        var top = heappop(heap)
        out.append(top[0])
        var l = top[1]
        var e = top[2] + 1
        if e < len(lists[l]):
            heappush(heap, [lists[l][e], l, e])
    return out
)KI";

// --- bisect (binary search on a sorted List) ---------------------------------------------------
inline constexpr std::string_view bisect = R"KI(
var bisectleft = Function(a, x) -> Integer:
    var lo = 0
    var hi = len(a)
    while lo < hi:
        var mid = (lo + hi) // 2
        if a[mid] < x:
            lo = mid + 1
        else:
            hi = mid
    return lo

var bisectright = Function(a, x) -> Integer:
    var lo = 0
    var hi = len(a)
    while lo < hi:
        var mid = (lo + hi) // 2
        if x < a[mid]:
            hi = mid
        else:
            lo = mid + 1
    return lo

var insortleft = Function(a: List, x):
    a.insert(bisectleft(a, x), x)

var insortright = Function(a: List, x):
    a.insert(bisectright(a, x), x)

# Convenience aliases: bare `bisect`/`insort` mean the right-hand variants.
var bisect = bisectright
var insort = insortright
)KI";

// --- copy (shallow / deep) ---------------------------------------------------------------------
inline constexpr std::string_view copy_mod = R"KI(
# Immutable scalars can be shared safely; copying them is a no-op.
var _IMMUTABLE = Set(["None", "Bool", "Integer", "Float", "String", "Bytes"])

# Pure Kirito has no generic way to enumerate/set an instance's attributes, so a class instance (or a
# native value object like Matrix/Tensor/DateTime) is copied via the serialize graph codec, which
# copies by attributes / the _getstate_/_setstate_ protocol and preserves shared refs + cycles. This
# is necessarily a DEEP, independent copy. A value that can't be serialized (a live socket/file/regex
# handle, a native function) has no independent copy, so the copy FAILS LOUDLY rather than silently
# returning a shared reference the caller would believe is a disjoint copy.
var _copyViaSerde = Function(obj):
    var serialize = import("serialize")
    try:
        return serialize.loads(serialize.dumps(obj))
    catch String as e:
        # NO SILENT FALLBACK: an unserializable value (a live socket/file/regex handle, a native
        # function) cannot be copied into an independent object, so a copy request must THROW rather
        # than hand back the original (a shared reference the caller believes is disjoint). The serde
        # error names the offending type; re-raise it with a copy-context prefix. Any OTHER serialize
        # error is a real bug and is re-raised unchanged.
        if "cannot serialize" in e:
            throw "cannot copy an unserializable value: " + e
        throw e

var copy = Function(obj):
    var t = type(obj)
    if t == "List":
        return obj.copy()
    if t == "Dict":
        return obj.copy()
    if t == "Set":
        return obj.copy()
    if t in _IMMUTABLE:
        return obj
    return _copyViaSerde(obj)        # user instance / native value object: independent (deep) copy

var deepcopy = Function(obj):
    var t = type(obj)
    if t in _IMMUTABLE:
        return obj
    if t != "List" and t != "Dict" and t != "Set":
        return _copyViaSerde(obj)    # a bare instance / native value: serde handles refs + cycles
    # Container graph. Discover every reachable container ITERATIVELY (no recursion -> deep structures
    # can't overflow the native stack). If ANY object reachable through the containers is a user
    # instance / native value, the graph spans the container<->instance boundary and needs serde's
    # SINGLE unified memo to reproduce cross-boundary shared refs + cycles exactly (a per-instance
    # serde copy would use its OWN memo and DUPLICATE anything shared across the boundary), so copy the
    # whole graph via serde. Otherwise — pure containers + scalars — the iterative walk gives a
    # perfect, unbounded-depth copy with each original mapped to exactly one shell.
    var memo = {}
    var order = []
    var stack = [obj]
    while len(stack) > 0:
        var cur = stack.pop()
        var cid = id(cur)
        if cid in memo:
            continue
        var ct = type(cur)
        if ct == "List":
            memo[cid] = []
        elif ct == "Dict":
            memo[cid] = {}
        elif ct == "Set":
            memo[cid] = Set()
        elif ct in _IMMUTABLE:
            continue                      # scalar: mapped() returns it unchanged
        else:
            return _copyViaSerde(obj)     # mixed (instance-bearing) graph: one unified serde copy
        order.append(cur)
        if ct == "Dict":
            for pair in cur.items():
                stack.append(pair[0])
                stack.append(pair[1])
        else:
            for x in cur:
                stack.append(x)
    var mapped = Function(x):
        var xid = id(x)
        return memo[xid] if xid in memo else x
    for cur in order:
        var ct = type(cur)
        var shell = memo[id(cur)]
        if ct == "List":
            for x in cur:
                shell.append(mapped(x))
        elif ct == "Set":
            for x in cur:
                shell.add(mapped(x))
        else:
            for pair in cur.items():
                shell[mapped(pair[0])] = mapped(pair[1])
    return memo[id(obj)]
)KI";

// --- enum (a tiny enum factory) ----------------------------------------------------------------
inline constexpr std::string_view enum_mod = R"KI(
class Enum:
    # Enum(["RED", "GREEN", "BLUE"]) -> members accessible as e.get("RED") -> 0, with names()/values().
    var _init_ = Function(self, names):
        self._byName = {}
        self._byValue = {}
        self._order = []
        var i = 0
        for name in names:
            # Reject a duplicate name: without this the second entry would silently overwrite the
            # first's value, leaving get()/nameof() disagreeing and values() no longer 0..n-1.
            if name in self._byName:
                throw "duplicate enum member: " + String(name)
            self._byName[name] = i
            self._byValue[i] = name
            self._order.append(name)
            i = i + 1
    var get = Function(self, name):
        if name not in self._byName:
            throw "no such enum member: " + String(name)
        return self._byName[name]
    var nameof = Function(self, value):
        if value not in self._byValue:
            throw "no such enum value: " + String(value)    # symmetric with get()'s named error
        return self._byValue[value]
    var names = Function(self):
        return self._order.copy()
    var values = Function(self):
        var out = []
        for name in self._order:
            out.append(self._byName[name])
        return out
    var _getitem_ = Function(self, name):
        return self.get(name)
    var _contains_ = Function(self, name):
        return name in self._byName
)KI";

// --- tee: fan-out streams — clone output (e.g. stdout) into extra streams; context-manager hooks --
inline constexpr std::string_view tee = R"KI(
# tee — fan-out streams. A Tee writes every chunk to one or more "copy" streams (e.g. a log file)
# *before* passing it to the primary stream (e.g. the original stdout) — so output is saved before
# being handed on. It implements the stream `write`/`writelines`/`flush` protocol, so it can be
# assigned to io.stdout / io.stderr, and it works as a context manager (flushes on exit).
#
# The convenience context managers `tee.stdout` / `tee.stderr` hook the std streams for you:
#
#   var io = import("io")
#   var tee = import("tee")
#   with io.open("session.log", "w") as f:
#       with tee.stdout(f):
#           io.print("appears on the console AND in session.log")
#   # stdout is restored here

var _io = import("io")

# Flush a stream that has a flush(); a minimal stream needs only write().
var _maybeFlush = Function(s):
    if s != None and hasattr(s, "flush"):
        s.flush()

class Tee:
    # Tee(primary, copies=None): writes go to each copy first, then to `primary`. `copies` may be a
    # single stream or a List of streams. `primary` may be None to make a pure fan-out sink.
    var _init_ = Function(self, primary, copies = None):
        self.primary = primary
        var cs = []
        if copies != None:
            if isinstance(copies, "List"):
                for s in copies:
                    cs.append(s)
            else:
                cs.append(copies)
        self.copies = cs

    # All underlying streams, in write order (copies first, then the primary).
    var streams = Function(self):
        var all = []
        for s in self.copies:
            all.append(s)
        if self.primary != None:
            all.append(self.primary)
        return all

    var write = Function(self, data):
        for s in self.copies:
            s.write(data)
        if self.primary != None:
            self.primary.write(data)
        return len(data)

    var writelines = Function(self, lines):
        for line in lines:
            self.write(line)
        return None

    var flush = Function(self):
        for s in self.copies:
            _maybeFlush(s)
        _maybeFlush(self.primary)
        return None

    var close = Function(self):
        self.flush()
        return None

    var _enter_ = Function(self):
        return self

    var _exit_ = Function(self):
        self.flush()
        return None

# Context manager: within the block, io.stdout also writes to `copies` (a stream or List). The
# original stdout is saved on enter and restored on exit (the copy streams are never closed —
# the caller owns them).
class stdout:
    var _init_ = Function(self, copies):
        self._copies = copies
        self._saved = []                 # a stack: the same object may be entered again inside its own block

    var _enter_ = Function(self):
        self._saved.append(_io.setstdout(Tee(_io.stdout, self._copies)))
        return _io.stdout

    var _exit_ = Function(self):
        var hooked = _io.setstdout(self._saved.pop())   # first, so that a failing flush cannot leave the hook in place
        hooked.flush()
        return None

# Same, for io.stderr.
class stderr:
    var _init_ = Function(self, copies):
        self._copies = copies
        self._saved = []                 # a stack: the same object may be entered again inside its own block

    var _enter_ = Function(self):
        self._saved.append(_io.setstderr(Tee(_io.stderr, self._copies)))
        return _io.stderr

    var _exit_ = Function(self):
        var hooked = _io.setstderr(self._saved.pop())   # first, so that a failing flush cannot leave the hook in place
        hooked.flush()
        return None
)KI";

// `arg` — a small argparse-style command-line parser. Build a Parser, declare positionals/options/
// flags, then parse a list of arguments (typically `arglist`) into a Dict. Option values are
// converted to the type of their default (Integer/Float, else String). `parse` returns None when
// -h/--help is given (after printing usage), so a program can stop; it throws a clear, catchable
// error on an unknown option, a missing required positional, or a bad numeric value.
inline constexpr std::string_view arg = R"KI(
var _io = import("io")

var _checkname = Function(name):
    if type(name) != "String":
        throw "arg: an argument name must be a String, got " + type(name)
    if name == "":
        throw "arg: an argument needs a name"
    if name == "rest":
        throw "arg: the name 'rest' is reserved for surplus positionals"

# parse() reads -h and --help before any declared name, so a flag or option called help could never be set. A
# name starting with h keeps its long form; it simply has no short form, since -h is always help.
var _checkswitchname = Function(name):
    _checkname(name)
    if name == "help":
        throw "arg: the name 'help' is reserved for -h and --help"
    if "=" in name:                     # parse() reads --a=b as the name a with the value b
        throw "arg: the name '" + name + "' cannot contain '=', which separates --name=value"

class Parser:
    var _init_ = Function(self, description: String = ""):
        self._desc = description
        self._positionals = []    # each: [name, help]
        self._options = []        # each: [name, default, help]
        self._flags = []          # each: [name, help]

    # --- declaration (chainable: each returns self) ---
    var positional = Function(self, name, help: String = ""):
        _checkname(name)
        self._checkunique(name)
        self._positionals.append([name, help])
        return self
    var option = Function(self, name, default = None, help: String = ""):
        _checkswitchname(name)
        self._checkunique(name)
        self._options.append([name, default, help])
        return self
    var flag = Function(self, name, help: String = ""):
        _checkswitchname(name)
        self._checkunique(name)
        self._flags.append([name, help])
        return self

    # One name, one argument: a second declaration would silently shadow the first in parse().
    var _checkunique = Function(self, name):
        for group in [self._positionals, self._options, self._flags]:
            for a in group:
                if a[0] == name:
                    throw "arg: the name '" + name + "' is declared twice"
    var _isflag = Function(self, name) -> Bool:
        for f in self._flags:
            if f[0] == name:
                return True
        return False
    var _isoption = Function(self, name) -> Bool:
        for o in self._options:
            if o[0] == name:
                return True
        return False
    var _byshort = Function(self, ch):
        # a short option -x matches the first letter of a flag or option name
        for f in self._flags:
            if f[0][0] == ch:
                return ["flag", f[0]]
        for o in self._options:
            if o[0][0] == ch:
                return ["option", o[0]]
        return None
    var _convert = Function(self, name, value):
        for o in self._options:
            if o[0] == name:
                if isinstance(o[1], "Integer"):
                    try:
                        return Integer(value)
                    catch as e:
                        throw "option --" + name + " expects an integer, got '" + value + "'"
                if isinstance(o[1], "Float"):
                    try:
                        return Float(value)
                    catch as e:
                        throw "option --" + name + " expects a number, got '" + value + "'"
                return value
        return value

    var usage = Function(self) -> String:
        var head = ["usage:"]
        for p in self._positionals:
            head.append("<" + p[0] + ">")
        for o in self._options:
            head.append("[--" + o[0] + " VALUE]")
        for f in self._flags:
            head.append("[--" + f[0] + "]")
        var lines = [" ".join(head)]
        if self._desc != "":
            lines.append("")
            lines.append(self._desc)
        lines.append("")
        lines.append("arguments:")
        for p in self._positionals:
            lines.append("  <" + p[0] + ">  " + p[1])
        for o in self._options:
            lines.append("  --" + o[0] + " VALUE  (default " + String(o[1]) + ")  " + o[2])
        for f in self._flags:
            lines.append("  --" + f[0] + "  " + f[1])
        lines.append("  -h, --help  show this help and stop")
        return "\n".join(lines)

    # Parse `args` (a list of Strings, e.g. arglist) -> a Dict of results, or None if -h/--help given.
    var parse = Function(self, args: List):
        for a in args:
            if type(a) != "String":
                throw "arg: every argument must be a String, got " + type(a)
        var result = {}
        for o in self._options:
            result[o[0]] = o[1]
        for f in self._flags:
            result[f[0]] = False
        var positionals = []
        var i = 0
        while i < len(args):
            var token = args[i]
            if token == "-h" or token == "--help":
                _io.print(self.usage())
                return None
            if token == "--":
                # End-of-options separator (POSIX/argparse convention): every remaining token is a
                # positional, even if it looks like an option (`-x`, `--y`). Previously threw "unknown
                # option: --".
                i = i + 1
                while i < len(args):
                    positionals.append(args[i])
                    i = i + 1
                break
            if token.startswith("--"):
                var body = token[2:]
                var name = body
                var inline = None
                if "=" in body:
                    var eq = body.find("=")
                    name = body[0:eq]
                    inline = body[eq + 1:]
                if self._isflag(name):
                    if inline != None:
                        _io.eprint("warning: --" + name + " takes no value, so '" + inline + "' is ignored")
                    result[name] = True
                elif self._isoption(name):
                    var value = inline
                    if value == None:
                        i = i + 1
                        if i >= len(args):
                            throw "option --" + name + " requires a value"
                        value = args[i]
                    result[name] = self._convert(name, value)
                else:
                    throw "unknown option: --" + name
            elif token.startswith("-") and len(token) == 2 and token[1:].isalpha():
                # A `-x` where x is a LETTER is a short option (a `-5`/`-2` stays a positional so a
                # negative number can be a positional argument). An unknown letter is a hard error, not
                # silently swallowed as a positional.
                var matched = self._byshort(token[1:])
                if matched == None:
                    throw "unknown option: -" + token[1:]
                if matched[0] == "flag":
                    result[matched[1]] = True
                else:
                    i = i + 1
                    if i >= len(args):
                        throw "option " + token + " requires a value"
                    result[matched[1]] = self._convert(matched[1], args[i])
            else:
                positionals.append(token)
            i = i + 1
        if len(positionals) < len(self._positionals):
            throw "missing required argument: <" + self._positionals[len(positionals)][0] + ">"
        var pi = 0
        for p in self._positionals:
            result[p[0]] = positionals[pi]
            pi = pi + 1
        var rest = []
        while pi < len(positionals):
            rest.append(positionals[pi])
            pi = pi + 1
        result["rest"] = rest
        return result
)KI";

// --- tabular: labelled Series/DataFrame with CSV I/O, indexing, aggregation, group-by, joins ---
inline constexpr std::string_view tabular = R"KI(
# A dataframe-style (pandas-like) data-analysis library in pure Kirito: labelled 1-D `Series` and
# 2-D `DataFrame`,
# with construction from columns/rows/CSV, label- and position-based indexing (loc/iloc), boolean
# masking, element-wise arithmetic and comparisons, aggregations, group-by, sorting, joins,
# concatenation, missing-data handling, and CSV round-tripping. Public names follow Kirito's
# lowercase-no-underscore convention (sortvalues, readcsv, valuecounts, resetindex, ...).

var _csv = import("csv")
var _statistics = import("statistics")

# min/max over a non-empty list, as KIRITO helpers (not `var _min = min`). A bare `min` inside a
# Series/DataFrame method resolves to the sibling method, so the builtin must be reached another way —
# but capturing the NATIVE builtin as a module value made every Series/DataFrame instance
# UN-serializable (its methods close over the native as a free variable, which serde can't flatten, so
# serialize/dump/copy/deepcopy all failed). A Kirito helper serializes as source, so instances copy
# and round-trip. Callers guard emptiness, so seq[0] is safe.
var _min = Function(seq):
    var m = seq[0]
    for x in seq:
        if x < m:
            m = x
    return m
var _max = Function(seq):
    var m = seq[0]
    for x in seq:
        if x > m:
            m = x
    return m

# ----------------------------------------------------------------------------- helpers (private)
var _isnan = Function(x) -> Bool:
    # a missing value is None; also treat a Float NaN (x != x) as missing
    if x == None:
        return True
    if isinstance(x, "Float") and x != x:
        return True
    return False

var _numeric = Function(values):
    # The non-missing numeric values; Bool counts as 0/1 (like pandas). A non-missing value that is NOT
    # numeric is a HARD ERROR, not silently dropped: otherwise a stray string in a numeric aggregation
    # just vanishes (Series(["a",1,2]).sum() == 3), silently hiding dirty data. Frame/group reductions
    # skip non-numeric COLUMNS up front via _isnumericcol, so this only fires on a directly-aggregated
    # Series that actually contains a non-numeric value.
    var out = []
    for v in values:
        if not _isnan(v):
            if isinstance(v, "Bool"):
                out.append(1 if v else 0)
            elif isinstance(v, "Integer") or isinstance(v, "Float"):
                out.append(v)
            else:
                throw "Series: non-numeric value in a numeric aggregation: " + String(v) + " (type " + type(v) + ")"
    return out

# True iff a column has at least one non-missing value and every non-missing value is numeric
# (Integer/Float/Bool) — used to pick which columns participate in frame/group reductions.
var _isnumericcol = Function(values) -> Bool:
    var seen = False
    for v in values:
        if not _isnan(v):
            if isinstance(v, "Integer") or isinstance(v, "Float") or isinstance(v, "Bool"):
                seen = True
            else:
                return False
    return seen

# The positions [start, stop) that head(n) / tail(n) select from `total` rows, by the pandas rule: head(-k) is all
# but the last k, tail(-k) all but the first k. One rule for Series and DataFrame.
var _headtail = Function(total, n, head):
    var cut = n if n >= 0 else total + n             # head: rows kept; tail: rows dropped from the front
    if not head:
        cut = total - n if n >= 0 else -n
    if cut < 0:
        cut = 0
    if cut > total:
        cut = total
    return [0, cut] if head else [cut, total]

# A label as a List's display shows it, quoted if it is a String, for the errors that name a missing label (where
# List.index would only say that some value is not in some List).
var _shown = Function(label) -> String:
    return String([label])[1:-1]

# The cells of the column `name` of `frame`; one the table lacks is named with the operation (`op`) that wanted it,
# shown as in a List's display, as the Series' missing labels are.
var _column = Function(frame, name, op):
    if name not in frame.data:
        throw (op + ": no column " + _shown(name))
    return frame.data[name]

# A row or column position as a List takes one (a negative one counts from the end), checked against the count `n`.
# The errors name the operation, the position and the count, in the words of the interpreter's own index errors.
var _checkedposition = Function(what, pos, n):
    if type(pos) != "Integer":
        throw (what + " index must be Integer, not '" + type(pos) + "'")
    if pos < -n or pos >= n:
        throw (what + " index " + String(pos) + " out of range for length " + String(n))
    return pos

var _range = Function(n):
    var out = []
    var i = 0
    while i < n:
        out.append(i)
        i = i + 1
    return out

# A cell looks numeric only in a PLAIN decimal form. Integer()/Float() also accept 0x/0o/0b base
# prefixes and surrounding whitespace, which would silently convert a CSV cell that should stay text
# (a hex-looking id like "0x1F", or a whitespace-padded field) — so gate inference on this first.
var _looksnumeric = Function(text):
    if text != text.strip():
        return False
    var b = text
    if b.startswith("-") or b.startswith("+"):
        b = b[1:]
    if len(b) == 0:
        return False
    if b.startswith("0x") or b.startswith("0X") or b.startswith("0o") or b.startswith("0O") or b.startswith("0b") or b.startswith("0B"):
        return False
    return True

var _infer = Function(text):
    # turn a CSV cell string into Integer / Float / Bool / None / String
    if text == "":
        return None
    if text == "True" or text == "true":
        return True
    if text == "False" or text == "false":
        return False
    if not _looksnumeric(text):
        return text
    try:
        return Integer(text)
    catch as e:
        discard e
    if text.lstrip("+-").isdigit():     # beyond 64 bits: a Float would lose digits (of an account number, say)
        return text
    try:
        return Float(text)
    catch as e:
        discard e
    return text

# ===================================================================================== Series
class Series:
    var _init_ = Function(self, values, index = None, name = None):
        self.values = List(values)
        if index == None:
            self.index = _range(len(self.values))
        else:
            self.index = List(index)
        if len(self.index) != len(self.values):
            throw "Series: index length does not match values length"
        self.name = name

    var _len_ = Function(self) -> Integer:
        return len(self.values)

    # A Series has no single truth value — using one directly in `if`/`while` (or `Bool(series)`) is
    # almost always a mask-misused-as-a-scalar bug, so it is an error (matching the documented contract)
    # rather than silently taking the branch. Test explicitly instead (e.g. `len(s) > 0`, a reduction,
    # or a specific element).
    var _bool_ = Function(self):
        throw "the truth value of a Series is ambiguous — test it explicitly (len(s) > 0, a reduction, or a specific element), not the Series itself"

    var _iter_ = Function(self):
        return iter(self.values)

    # by label first (if the label exists in the index), else by position
    var _getitem_ = Function(self, key):
        if type(key) == "Slice":                                 # positional slice -> a sub-Series
            return Series(self.values[key], self.index[key], self.name)
        return self.values[self._position(key)]

    var _setitem_ = Function(self, key, value):
        if type(key) == "Slice":                                 # positional slice-assignment
            # A Series pairs `values` with an equal-length `index`; a length-CHANGING slice-assign
            # (`s[1:3] = [4 items]`) would grow `values` alone and silently desync the two. Require the
            # replacement to match the number of selected positions (pandas raises here too), so the
            # invariant holds and no realignment is needed. `len(self.values[key])` is the safe,
            # count-driven selection size.
            var count = len(self.values[key])
            if type(value) != "List" or len(value) != count:
                throw ("Series slice-assignment needs a List of length " + String(count) +
                       " (the selected positions); got " +
                       (String(len(value)) + " items" if type(value) == "List" else "a " + type(value)))
            self.values[key] = value
            return
        self.values[self._position(key)] = value

    # A label first, else an Integer position; a key that is neither is named in the error.
    var _position = Function(self, key):
        if key in self.index:
            return self.index.index(key)
        if not isinstance(key, "Integer"):
            throw "Series: no label " + _shown(key)
        return _checkedposition("Series", key, len(self.values))

    var iat = Function(self, pos):
        return self.values[_checkedposition("Series.iat", pos, len(self.values))]

    var tolist = Function(self):
        return List(self.values)

    var copy = Function(self):
        return Series(List(self.values), List(self.index), self.name)

    # --- element-wise arithmetic (Series-Series aligned by position, or Series-scalar) ---
    var _binop = Function(self, other, op):
        # Propagate missing (None / NaN) instead of calling op on it: `None > 26` / `None + 1` would
        # throw, which crashes the headline masking idiom `df[df["col"] > v]` whenever a column has a
        # blank cell (exactly what readcsv makes from an empty field). A missing result is None — a
        # falsy mask entry (pandas-parity row drop for comparisons; NaN-propagation for arithmetic).
        var out = []
        if isinstance(other, "Series"):
            if len(self.values) != len(other.values):
                throw "Series: length mismatch (" + String(len(self.values)) + " vs " + String(len(other.values)) + ")"
            var i = 0
            while i < len(self.values):
                if _isnan(self.values[i]) or _isnan(other.values[i]):
                    out.append(None)
                else:
                    out.append(op(self.values[i], other.values[i]))
                i = i + 1
        else:
            for v in self.values:
                if _isnan(v) or _isnan(other):
                    out.append(None)
                else:
                    out.append(op(v, other))
        return Series(out, List(self.index), self.name)

    var _add_ = Function(self, other):
        return self._binop(other, Function(a, b): return a + b)
    var _sub_ = Function(self, other):
        return self._binop(other, Function(a, b): return a - b)
    var _mul_ = Function(self, other):
        return self._binop(other, Function(a, b): return a * b)
    var _div_ = Function(self, other):
        return self._binop(other, Function(a, b): return a / b)
    var _floordiv_ = Function(self, other):
        return self._binop(other, Function(a, b): return a // b)
    var _mod_ = Function(self, other):
        return self._binop(other, Function(a, b): return a % b)

    # --- comparisons produce a boolean Series (for masking) ---
    var _gt_ = Function(self, other):
        return self._binop(other, Function(a, b): return a > b)
    var _ge_ = Function(self, other):
        return self._binop(other, Function(a, b): return a >= b)
    var _lt_ = Function(self, other):
        return self._binop(other, Function(a, b): return a < b)
    var _le_ = Function(self, other):
        return self._binop(other, Function(a, b): return a <= b)

    var eq = Function(self, other):
        return self._binop(other, Function(a, b): return a == b)
    var ne = Function(self, other):
        return self._binop(other, Function(a, b): return a != b)
    # `==`/`!=` are element-wise like `<`/`>` (and pandas), so `df[df["c"] == v]` masks rows. (Note
    # the pandas caveat this inherits: a Series can no longer be used directly in a boolean `if`.)
    var _eq_ = Function(self, other):
        return self._binop(other, Function(a, b): return a == b)
    var _ne_ = Function(self, other):
        return self._binop(other, Function(a, b): return a != b)

    var isin = Function(self, values):
        # O(n+m): hash `values` once into a Dict instead of a linear `v in <List>` per element (O(n*m)).
        # A Float NaN in the query set is skipped: it can't be a Dict key and never matches anything
        # anyway (NaN != NaN), so membership of any value against it is correctly False.
        var vset = {}
        for x in values:
            if not (isinstance(x, "Float") and x != x):
                vset[x] = True
        var out = []
        for v in self.values:
            out.append(v in vset)
        return Series(out, List(self.index), self.name)

    # --- aggregations (skip missing) ---
    var sum = Function(self):
        var total = 0
        for v in _numeric(self.values):
            total = total + v
        return total
    var count = Function(self) -> Integer:
        # non-null tally of ANY type (like pandas), not just numeric values
        var c = 0
        for v in self.values:
            if not _isnan(v):
                c = c + 1
        return c
    var all = Function(self) -> Bool:
        # truth reduction of a (boolean) Series: True iff every non-missing value is truthy (vacuously
        # True when empty / all-missing) — the documented way to collapse a boolean mask to a scalar.
        for v in self.values:
            if not _isnan(v) and not Bool(v):
                return False
        return True
    var any = Function(self) -> Bool:
        # True iff at least one non-missing value is truthy.
        for v in self.values:
            if not _isnan(v) and Bool(v):
                return True
        return False
    var mean = Function(self):
        # Not sum() / n: an Integer sum overflows (nanosecond timestamps reach 2**63 after six values).
        var nums = _numeric(self.values)
        return _statistics.mean(nums) if len(nums) > 0 else None
    var min = Function(self):
        var nums = _numeric(self.values)
        return _min(nums) if len(nums) > 0 else None
    var max = Function(self):
        var nums = _numeric(self.values)
        return _max(nums) if len(nums) > 0 else None
    var median = Function(self):
        var nums = sorted(_numeric(self.values))
        var n = len(nums)
        if n == 0:
            return None
        return nums[n // 2] if n % 2 == 1 else _statistics.median(nums)
    var variance = Function(self):
        var nums = _numeric(self.values)
        return _statistics.variance(nums) if len(nums) >= 2 else None
    var std = Function(self):
        var v = self.variance()
        return v ** 0.5 if v != None else None
    var prod = Function(self):
        var p = 1
        for v in _numeric(self.values):
            p = p * v
        return p

    var unique = Function(self):
        # O(n): a Dict (insertion-ordered) tracks seen values, vs the old O(n^2) `v not in <growing List>`.
        # A Float NaN can't be a Dict key (never == itself), so it is tracked with a separate flag and
        # collapses to ONE distinct value (matching pandas). None is an ordinary hashable key and dedups
        # through the Dict as usual — so None and NaN stay distinct from each other.
        var seen = {}
        var sawnan = False
        var out = []
        for v in self.values:
            if isinstance(v, "Float") and v != v:
                if not sawnan:
                    sawnan = True
                    out.append(v)
            elif v not in seen:
                seen[v] = True
                out.append(v)
        return out

    var nunique = Function(self) -> Integer:
        return len(self.unique())

    var valuecounts = Function(self):
        # a Series of counts indexed by value, descending by count
        var counts = {}
        for v in self.values:
            if _isnan(v):
                continue
            counts[v] = counts.get(v, 0) + 1
        var items = []
        for k in counts.keys():
            items.append([k, counts[k]])
        items.sort(Function(p): return p[1], True)
        var idx = []
        var cnt = []
        for p in items:
            idx.append(p[0])
            cnt.append(p[1])
        return Series(cnt, idx, "count")

    var apply = Function(self, fn):
        var out = []
        for v in self.values:
            out.append(fn(v))
        return Series(out, List(self.index), self.name)
    var map = Function(self, fn):
        return self.apply(fn)

    var astype = Function(self, typename: String):
        # Validate against the documented dtype names up front: an unknown name (e.g. "int") must fail
        # loudly rather than silently defaulting to String and corrupting a numeric column.
        var conv = None
        if typename == "Integer":
            conv = Integer
        elif typename == "Float":
            conv = Float
        elif typename == "Bool":
            conv = Bool
        elif typename == "String":
            conv = String
        else:
            throw "astype: unknown dtype '" + String(typename) + "' (expected 'Integer', 'Float', 'Bool', or 'String')"
        return self.apply(conv)

    var fillna = Function(self, value):
        var out = []
        for v in self.values:
            out.append(value if _isnan(v) else v)
        return Series(out, List(self.index), self.name)

    var dropna = Function(self):
        var out = []
        var idx = []
        var i = 0
        while i < len(self.values):
            if not _isnan(self.values[i]):
                out.append(self.values[i])
                idx.append(self.index[i])
            i = i + 1
        return Series(out, idx, self.name)

    var head = Function(self, n: Integer = 5):
        var span = _headtail(len(self.values), n, True)
        return Series(self.values[span[0]:span[1]], self.index[span[0]:span[1]], self.name)
    var tail = Function(self, n: Integer = 5):
        var span = _headtail(len(self.values), n, False)
        return Series(self.values[span[0]:span[1]], self.index[span[0]:span[1]], self.name)

    var sortvalues = Function(self, ascending: Bool = True):
        # Missing values (None or Float NaN, via _isnan) can't be ordered, so partition them out, sort
        # only the present values, and append the missing ones — they land LAST regardless of ascending
        # or descending (pandas na_position='last'; A20-5). Keying missing inline would let `reverse`
        # flip them to the FRONT on a descending sort.
        var present = []
        var missing = []
        var i = 0
        while i < len(self.values):
            var pair = [self.values[i], self.index[i]]
            if _isnan(self.values[i]):
                missing.append(pair)
            else:
                present.append(pair)
            i = i + 1
        present.sort(Function(p): return p[0], not ascending)
        var vals = []
        var idx = []
        for p in present + missing:
            vals.append(p[0])
            idx.append(p[1])
        return Series(vals, idx, self.name)

    var resetindex = Function(self):
        return Series(List(self.values), _range(len(self.values)), self.name)

    var _str_ = Function(self) -> String:
        var lines = []
        var i = 0
        while i < len(self.values):
            lines.append(String(self.index[i]) + "    " + String(self.values[i]))
            i = i + 1
        if self.name != None:
            lines.append("Name: " + String(self.name))
        return "\n".join(lines)

# =========================================================================== loc / iloc helpers
# Position-based row access: frame.iloc[i] -> row as a Series (indexed by column); frame.iloc[[i,j]]
# -> a DataFrame of those rows.
class _Iloc:
    var _init_ = Function(self, frame):
        self.frame = frame
    var _getitem_ = Function(self, key):
        if isinstance(key, "List"):
            return self.frame.rowsat(key)
        return self.frame.rowat(key)

# Label-based row access: frame.loc[label] -> row as a Series; frame.loc[[l1, l2]] -> DataFrame.
class _Loc:
    var _init_ = Function(self, frame):
        self.frame = frame
    var _getitem_ = Function(self, key):
        if isinstance(key, "List"):
            var positions = []
            for label in key:
                positions.append(self._position(label))
            return self.frame.rowsat(positions)
        return self.frame.rowat(self._position(key))
    var _position = Function(self, label):
        if label not in self.frame.index:
            throw "DataFrame.loc: no label " + _shown(label)
        return self.frame.index.index(label)

# ===================================================================================== DataFrame
# The types whose elements become the cells of a column; any other value fills the whole column.
var _COLUMNLIKE = ["List", "range", "map", "filter", "zip", "enumerate"]

# A List key is a row mask if it holds only Bools and missing entries, at least one of them a Bool.
var _ismask = Function(key) -> Bool:
    var bools = 0
    for flag in key:
        if isinstance(flag, "Bool"):
            bools = bools + 1
        elif not _isnan(flag):
            return False
    return bools > 0

var _checkdupcols = Function(cols):
    # A DataFrame keys its columns by name in a Dict while `columns` is a plain list; a repeated name
    # collides on one Dict key, silently merging two columns' cells into one (fabricating rows) or
    # crashing later with a misleading "columns must have the same length". Reject duplicates up front.
    var seen = {}
    for c in cols:
        if c in seen:
            throw "DataFrame: duplicate column name " + String(c)
        seen[c] = True

var _indexfor = Function(n, index):
    # SSOT for a DataFrame's row index: default to positional 0..n-1, else validate the supplied index
    # length against the row count (None: there are no columns to tell it, so the index does). A
    # mismatched index would otherwise build a corrupt frame that fails later with a misleading "index
    # out of range" (mirrors the Series index check).
    if index == None:
        return _range(n if n != None else 0)
    var idx = List(index)
    if n != None and len(idx) != n:
        throw "DataFrame: index length " + String(len(idx)) + " does not match row count " + String(n)
    return idx

class DataFrame:
    var _init_ = Function(self, data = None, columns = None, index = None):
        self.columns = []
        self.data = {}
        if data == None:
            self.index = _indexfor(None, index)
        elif isinstance(data, "Dict"):
            self._fromcolumns(data, columns)
            self.index = _indexfor(len(self.data[self.columns[0]]) if len(self.columns) > 0 else None, index)
        elif isinstance(data, "List"):
            self._fromrows(data, columns)
            self.index = _indexfor(len(data), index)
        else:
            throw "DataFrame: data must be a Dict of columns or a List of rows"
        self.iloc = _Iloc(self)
        self.loc = _Loc(self)

    var _fromcolumns = Function(self, data, columns):
        var cols = columns if columns != None else data.keys()
        _checkdupcols(cols)
        var length = None
        for c in cols:
            var col = List(data[c])
            if length == None:
                length = len(col)
            elif len(col) != length:
                throw "DataFrame: all columns must have the same length"
            self.columns.append(c)
            self.data[c] = col

    var _fromrows = Function(self, rows, columns):
        if len(rows) == 0:
            if columns != None:
                _checkdupcols(columns)
                for c in columns:
                    self.columns.append(c)
                    self.data[c] = []
            return
        if isinstance(rows[0], "Dict"):
            # union of keys, first-seen order (or the given column order)
            var cols = columns
            if cols == None:
                cols = []
                for r in rows:
                    for k in r.keys():
                        if k not in cols:
                            cols.append(k)
            _checkdupcols(cols)
            for c in cols:
                self.columns.append(c)
                var col = []
                for r in rows:
                    col.append(r.get(c, None))
                self.data[c] = col
        else:
            var ncols = len(rows[0])
            var cols = columns if columns != None else _defaultcols(ncols)
            _checkdupcols(cols)
            # Say so when the caller's own columns= doesn't fit their rows: too few silently dropped
            # the trailing fields, too many surfaced a bare "index out of range" from in here. (This
            # measures only the first row, and never fires on the inferred column names.)
            if len(cols) != ncols:
                throw "DataFrame: columns= has " + String(len(cols)) + " names but the rows are " + String(ncols) + " wide"
            # A RAGGED later row is a clear error naming the row -- never silent truncation of a
            # too-long row (data loss) nor a bare "index out of range" from `r[ci]` on a short one.
            var ri = 0
            while ri < len(rows):
                if len(rows[ri]) != ncols:
                    throw "DataFrame: row " + String(ri) + " has " + String(len(rows[ri])) + " fields but the frame is " + String(ncols) + " wide"
                ri = ri + 1
            var ci = 0
            while ci < len(cols):
                var col = []
                for r in rows:
                    col.append(r[ci])
                self.columns.append(cols[ci])
                self.data[cols[ci]] = col
                ci = ci + 1

    var nrows = Function(self) -> Integer:
        return len(self.index)

    var _len_ = Function(self) -> Integer:
        return self.nrows()

    var shape = Function(self):
        return [self.nrows(), len(self.columns)]

    var rowat = Function(self, pos):
        discard _checkedposition("DataFrame row", pos, self.nrows())
        var vals = []
        for c in self.columns:
            vals.append(self.data[c][pos])
        return Series(vals, List(self.columns), self.index[pos])

    var rowsat = Function(self, positions):
        for p in positions:
            discard _checkedposition("DataFrame row", p, self.nrows())
        var newdata = {}
        for c in self.columns:
            var col = []
            for p in positions:
                col.append(self.data[c][p])
            newdata[c] = col
        var newindex = []
        for p in positions:
            newindex.append(self.index[p])
        return DataFrame(newdata, List(self.columns), newindex)

    # --- selection: column (String), column-subset (List of String), or row mask (boolean) ---
    var _getitem_ = Function(self, key):
        if type(key) == "Slice":                             # df[a:b] slices ROWS (pandas-style)
            var newdata = {}
            for c in self.columns:
                newdata[c] = self.data[c][key]
            return DataFrame(newdata, List(self.columns), self.index[key])
        if isinstance(key, "Series"):
            return self._mask(key.values)
        if isinstance(key, "List"):
            if _ismask(key):
                return self._mask(key)
            return self._subset(key)
        return Series(List(_column(self, key, "DataFrame")), List(self.index), key)

    var _setitem_ = Function(self, key, value):
        if type(key) == "Slice":
            throw "DataFrame: row slice-assignment (df[a:b] = ...) is not supported; assign a column df[name] = ... or use a boolean mask"
        var col = []
        if isinstance(value, "Series"):
            col = List(value.values)
        elif type(value) in _COLUMNLIKE:
            col = List(value)
        else:
            var i = 0
            while i < self.nrows():
                col.append(value)
                i = i + 1
        if len(self.columns) == 0 and self.nrows() == 0:     # an empty frame takes its rows from its first column
            self.index = _range(len(col))
        if len(col) != self.nrows():
            throw "DataFrame: new column length must match row count"
        if key not in self.columns:
            self.columns.append(key)
        self.data[key] = col

    var _mask = Function(self, flags):
        if len(flags) != self.nrows():           # a wrong-length boolean mask must not silently drop rows
            throw "boolean mask length does not match row count"
        var positions = []
        var i = 0
        while i < len(flags):
            if flags[i]:
                positions.append(i)
            i = i + 1
        return self.rowsat(positions)

    var _subset = Function(self, cols):
        var newdata = {}
        for c in cols:
            newdata[c] = List(_column(self, c, "DataFrame"))
        return DataFrame(newdata, List(cols), List(self.index))

    var column = Function(self, name):
        return Series(List(_column(self, name, "DataFrame.column")), List(self.index), name)

    var at = Function(self, label, col):
        if label not in self.index:
            throw "DataFrame.at: no label " + _shown(label)
        return _column(self, col, "DataFrame.at")[self.index.index(label)]
    var iat = Function(self, pos, col):
        var column = self.columns[_checkedposition("DataFrame.iat column", col, len(self.columns))]
        return self.data[column][_checkedposition("DataFrame.iat row", pos, self.nrows())]

    var head = Function(self, n: Integer = 5):
        var span = _headtail(self.nrows(), n, True)
        return self.slice(span[0], span[1])
    var tail = Function(self, n: Integer = 5):
        var span = _headtail(self.nrows(), n, False)
        return self.slice(span[0], span[1])
    var slice = Function(self, start: Integer, stop: Integer):
        # Strict positions, unlike df[start:stop]: a negative one would otherwise count from the end.
        if start < stop and (start < 0 or stop > self.nrows()):
            throw ("DataFrame.slice: rows " + String(start) + " to " + String(stop) + " are not all in a table of " +
                   String(self.nrows()) + " rows")
        var positions = []
        var i = start
        while i < stop:
            positions.append(i)
            i = i + 1
        return self.rowsat(positions)

    var copy = Function(self):
        var newdata = {}
        for c in self.columns:
            newdata[c] = List(self.data[c])
        return DataFrame(newdata, List(self.columns), List(self.index))

    var rename = Function(self, columns: Dict):
        var newcols = []
        var newdata = {}
        for c in self.columns:
            var nc = columns.get(c, c)
            newcols.append(nc)
            newdata[nc] = List(self.data[c])
        return DataFrame(newdata, newcols, List(self.index))

    var drop = Function(self, columns):
        var keep = []
        var dropped = [columns] if isinstance(columns, "String") else columns
        for c in self.columns:
            if c not in dropped:
                keep.append(c)
        return self._subset(keep)

    var assign = Function(self, name, value):
        var out = self.copy()
        out[name] = value
        return out

    var resetindex = Function(self):
        return DataFrame(self._datacopy(), List(self.columns), _range(self.nrows()))

    var setindex = Function(self, col):
        var newindex = List(_column(self, col, "DataFrame.setindex"))
        var out = self.drop([col])
        return DataFrame(out._datacopy(), List(out.columns), newindex)

    var _datacopy = Function(self):
        var newdata = {}
        for c in self.columns:
            newdata[c] = List(self.data[c])
        return newdata

    # --- per-column numeric aggregations -> a Series indexed by column name ---
    var _aggcols = Function(self, fn):
        var idx = []
        var vals = []
        for c in self.columns:
            if _isnumericcol(self.data[c]):
                idx.append(c)
                vals.append(fn(Series(self.data[c])))
        return Series(vals, idx, None)
    var sum = Function(self):
        return self._aggcols(Function(s): return s.sum())
    var mean = Function(self):
        return self._aggcols(Function(s): return s.mean())
    var min = Function(self):
        return self._aggcols(Function(s): return s.min())
    var max = Function(self):
        return self._aggcols(Function(s): return s.max())
    var std = Function(self):
        return self._aggcols(Function(s): return s.std())
    var count = Function(self):
        var idx = []
        var vals = []
        for c in self.columns:
            idx.append(c)
            vals.append(Series(self.data[c]).count())
        return Series(vals, idx, None)

    var describe = Function(self):
        # count/mean/std/min/median/max for every numeric column -> a DataFrame
        var stats = ["count", "mean", "std", "min", "median", "max"]
        var newdata = {}
        var numcols = []
        for c in self.columns:
            if _isnumericcol(self.data[c]):
                var s = Series(self.data[c])
                numcols.append(c)
                newdata[c] = [s.count(), s.mean(), s.std(), s.min(), s.median(), s.max()]
        # No numeric columns -> a consistent empty frame, not a 0-row frame carrying 6 phantom
        # stat labels in its index (which is a broken invariant, now rejected by _indexfor).
        if len(numcols) == 0:
            return DataFrame()
        return DataFrame(newdata, numcols, stats)

    var sortvalues = Function(self, by, ascending: Bool = True):
        var col = _column(self, by, "DataFrame.sortvalues")
        # Missing rows (None or Float NaN, via _isnan) sort to the END regardless of direction (pandas
        # na_position='last'; A20-5): partition them out, sort the present rows, append the missing.
        var present = []
        var missing = []
        for p in _range(self.nrows()):
            if _isnan(col[p]):
                missing.append(p)
            else:
                present.append(p)
        present.sort(Function(p): return col[p], not ascending)
        return self.rowsat(present + missing)

    var apply = Function(self, fn):
        # apply fn to each column Series -> a Series of results (axis=columns reduction)
        return self._aggcols(fn)

    var iterrows = Function(self):
        var out = []
        var i = 0
        while i < self.nrows():
            out.append([self.index[i], self.rowat(i)])
            i = i + 1
        return out

    var todict = Function(self):
        var out = {}
        for c in self.columns:
            out[c] = List(self.data[c])
        return out

    var torows = Function(self):
        var rows = []
        var i = 0
        while i < self.nrows():
            var row = {}
            for c in self.columns:
                row[c] = self.data[c][i]
            rows.append(row)
            i = i + 1
        return rows

    # --- missing data ---
    var dropna = Function(self):
        var positions = []
        var i = 0
        while i < self.nrows():
            var keep = True
            for c in self.columns:
                if _isnan(self.data[c][i]):
                    keep = False
            if keep:
                positions.append(i)
            i = i + 1
        return self.rowsat(positions)
    var fillna = Function(self, value):
        var newdata = {}
        for c in self.columns:
            var col = []
            for v in self.data[c]:
                col.append(value if _isnan(v) else v)
            newdata[c] = col
        return DataFrame(newdata, List(self.columns), List(self.index))

    var groupby = Function(self, by):
        return GroupBy(self, by)

    var merge = Function(self, other: DataFrame, on, how: String = "inner"):
        return _merge(self, other, on, how)

    var tocsv = Function(self):
        var lines = [self.columns]
        var i = 0
        while i < self.nrows():
            var row = []
            for c in self.columns:
                var v = self.data[c][i]
                # Float cells use the round-trippable repr() (String() is display-lossy: a read/modify/
                # write of a CSV would silently drop precision — e.g. 0.3333333333333333 -> ...333).
                row.append("" if v == None else (v.repr() if type(v) == "Float" else String(v)))
            lines.append(row)
            i = i + 1
        return _csv.format(lines)

    var _str_ = Function(self) -> String:
        var widths = {}
        for c in self.columns:
            widths[c] = len(String(c))
        var i = 0
        while i < self.nrows():
            for c in self.columns:
                var w = len(String(self.data[c][i]))
                if w > widths[c]:
                    widths[c] = w
            i = i + 1
        var idxw = len("index")
        for label in self.index:
            if len(String(label)) > idxw:
                idxw = len(String(label))
        var header = "".ljust(idxw)
        for c in self.columns:
            header = header + "  " + String(c).rjust(widths[c])
        var lines = [header]
        i = 0
        while i < self.nrows():
            var line = String(self.index[i]).ljust(idxw)
            for c in self.columns:
                var v = self.data[c][i]
                line = line + "  " + ("" if v == None else String(v)).rjust(widths[c])
            lines.append(line)
            i = i + 1
        return "\n".join(lines)

# ===================================================================================== GroupBy
class GroupBy:
    var _init_ = Function(self, frame: DataFrame, by):
        self.frame = frame
        self.by = by
        # ordered group keys + the row positions in each group
        self.keys = []
        self.groups = {}
        var col = _column(frame, by, "DataFrame.groupby")
        var i = 0
        while i < frame.nrows():
            var k = col[i]
            # Drop a Float NaN key: a Dict rejects it as a key. Matches pandas' dropna=True for NaN.
            # None keys are KEPT (None == None works and is a valid first-seen group, per the contract).
            if not (isinstance(k, "Float") and k != k):
                if k not in self.groups:
                    self.keys.append(k)
                    self.groups[k] = []
                self.groups[k].append(i)
            i = i + 1

    var _valuecols = Function(self):
        var out = []
        for c in self.frame.columns:
            if c != self.by:
                out.append(c)
        return out

    # apply a Series-reduction to every value column of every group -> a DataFrame indexed by key
    var _reduce = Function(self, fn):
        var valcols = []
        for c in self._valuecols():
            if _isnumericcol(self.frame.data[c]):
                valcols.append(c)
        var newdata = {}
        for c in valcols:
            newdata[c] = []
            for k in self.keys:
                var vals = []
                for p in self.groups[k]:
                    vals.append(self.frame.data[c][p])
                newdata[c].append(fn(Series(vals)))
        return DataFrame(newdata, valcols, List(self.keys))

    var sum = Function(self):
        return self._reduce(Function(s): return s.sum())
    var mean = Function(self):
        return self._reduce(Function(s): return s.mean())
    var min = Function(self):
        return self._reduce(Function(s): return s.min())
    var max = Function(self):
        return self._reduce(Function(s): return s.max())
    var std = Function(self):
        return self._reduce(Function(s): return s.std())
    var count = Function(self):
        var valcols = self._valuecols()
        var newdata = {}
        for c in valcols:
            newdata[c] = []
            for k in self.keys:
                newdata[c].append(len(self.groups[k]))
        return DataFrame(newdata, valcols, List(self.keys))

    var size = Function(self):
        var vals = []
        for k in self.keys:
            vals.append(len(self.groups[k]))
        return Series(vals, List(self.keys), "size")

    # agg(dict): {column: reduction-name} -> a DataFrame; reduction is one of sum/mean/min/max/std/count
    var agg = Function(self, spec: Dict):
        var reducers = {"sum": Function(s): return s.sum(), "mean": Function(s): return s.mean(),
                        "min": Function(s): return s.min(), "max": Function(s): return s.max(),
                        "std": Function(s): return s.std(), "count": Function(s): return s.count(),
                        "median": Function(s): return s.median()}
        var cols = []
        var newdata = {}
        # Validate the spec up front with diagnostics that name the operation and the valid set, rather
        # than surfacing a bare Dict "Dict has no key" from the reducer/column lookup deep in the loop.
        for c in spec.keys():
            discard _column(self.frame, c, "GroupBy.agg")
            if not (spec[c] in reducers):
                throw "GroupBy.agg: unknown reduction '" + String(spec[c]) + "' for column '" + String(c) + "' (expected sum/mean/min/max/std/count/median)"
            cols.append(c)
            newdata[c] = []
        for k in self.keys:
            var positions = self.groups[k]
            for c in spec.keys():
                var vals = []
                for p in positions:
                    vals.append(self.frame.data[c][p])
                newdata[c].append(reducers[spec[c]](Series(vals)))
        return DataFrame(newdata, cols, List(self.keys))

    var apply = Function(self, fn):
        # fn receives the sub-DataFrame for each group -> a Series indexed by key
        var vals = []
        for k in self.keys:
            vals.append(fn(self.frame.rowsat(self.groups[k])))
        return Series(vals, List(self.keys), None)

# ===================================================================================== module funcs
var _defaultcols = Function(n):
    var out = []
    var i = 0
    while i < n:
        out.append("col" + String(i))
        i = i + 1
    return out

var _merge = Function(left, right, on, how):
    # validate `how` here so BOTH entry points (DataFrame.merge and module-level merge) reject a bad join
    if how != "inner" and how != "left" and how != "right" and how != "outer":
        throw "merge: how must be one of inner/left/right/outer, got '" + how + "'"
    # Validate the join column exists in BOTH frames, with a diagnostic that names merge, the side, and
    # the column — instead of the bare "Dict has no key '<on>'" a raw Dict access would raise from inside.
    if not (on in left.columns):
        throw "merge: left frame has no join column '" + String(on) + "'"
    if not (on in right.columns):
        throw "merge: right frame has no join column '" + String(on) + "'"
    # build an index of right rows by join key
    var rightidx = {}
    var rpos = 0
    while rpos < right.nrows():
        var k = right.data[on][rpos]
        # A Dict rejects a Float NaN as a key. Skip it so a NaN join key is simply non-matching (an
        # unmatched-right row under right/outer), never a crash; a NaN left key likewise fails `k in
        # rightidx` and is unmatched. None keys are kept (None == None), so a None join key still matches
        # as usual.
        if not (isinstance(k, "Float") and k != k):
            if k not in rightidx:
                rightidx[k] = []
            rightidx[k].append(rpos)
        rpos = rpos + 1
    var leftcols = left.columns
    var rightvalcols = []
    for c in right.columns:
        if c != on:
            rightvalcols.append(c)
    # A non-key column present in BOTH frames would collide on one output name; suffix _x/_y (pandas-style).
    var lset = {}
    for c in leftcols:
        lset[c] = True
    var rset = {}
    for c in rightvalcols:
        rset[c] = True
    var leftout = []
    for c in leftcols:
        leftout.append(String(c) + "_x" if c != on and c in rset else c)   # a column name need not be a String
    var rightout = []
    for c in rightvalcols:
        rightout.append(String(c) + "_y" if c in lset else c)
    var outcols = []
    for c in leftout:
        outcols.append(c)
    for c in rightout:
        outcols.append(c)
    var newdata = {}
    for c in outcols:
        newdata[c] = []

    var emitrow = Function(lp, rp):
        var li = 0
        while li < len(leftcols):
            newdata[leftout[li]].append(left.data[leftcols[li]][lp])
            li = li + 1
        var ri = 0
        while ri < len(rightvalcols):
            newdata[rightout[ri]].append(None if rp == None else right.data[rightvalcols[ri]][rp])
            ri = ri + 1

    var matchedright = {}
    var lp = 0
    while lp < left.nrows():
        var k = left.data[on][lp]
        if k in rightidx:
            for rp in rightidx[k]:
                emitrow(lp, rp)
                matchedright[rp] = True
        elif how == "left" or how == "outer":
            emitrow(lp, None)
        lp = lp + 1

    if how == "right" or how == "outer":
        # right rows with no left match (emit left columns as None except the join key)
        var rp2 = 0
        while rp2 < right.nrows():
            if rp2 not in matchedright:
                var li3 = 0
                while li3 < len(leftcols):
                    if leftcols[li3] == on:
                        newdata[leftout[li3]].append(right.data[on][rp2])
                    else:
                        newdata[leftout[li3]].append(None)
                    li3 = li3 + 1
                var ri3 = 0
                while ri3 < len(rightvalcols):
                    newdata[rightout[ri3]].append(right.data[rightvalcols[ri3]][rp2])
                    ri3 = ri3 + 1
            rp2 = rp2 + 1

    return DataFrame(newdata, outcols, None)

var merge = Function(left: DataFrame, right: DataFrame, on, how: String = "inner"):
    return _merge(left, right, on, how)   # `how` validation lives in _merge (shared with DataFrame.merge)

var concat = Function(frames: List):
    # stack DataFrames vertically (union of columns, missing filled with None)
    var cols = []
    for f in frames:
        if not isinstance(f, "DataFrame"):
            throw "concat: every element must be a DataFrame, got " + type(f)
        for c in f.columns:
            if c not in cols:
                cols.append(c)
    var newdata = {}
    for c in cols:
        newdata[c] = []
    var total = 0
    for f in frames:
        total = total + f.nrows()
        var i = 0
        while i < f.nrows():
            for c in cols:
                newdata[c].append(f.data[c][i] if c in f.columns else None)
            i = i + 1
    return DataFrame(newdata, cols, _range(total))

var readcsv = Function(source: String, header: Bool = True, infer: Bool = True):
    # source is CSV text (or a filename if it has no newline and the file exists)
    var text = source
    var io = import("io")
    var path = import("path")
    if "\n" not in source and path.exists(source):
        with io.open(source, "r") as fh:
            text = fh.read()
    if text.startswith(chr(65279)):      # a byte order mark is not part of the first column's name
        text = text[1:]
    var rows = _csv.parse(text, skipblank = True)
    var start = 0
    if start == len(rows):
        return DataFrame({})
    var cols = rows[start] if header else _defaultcols(len(rows[start]))
    if header:
        start = start + 1
    var newdata = {}
    for c in cols:
        newdata[c] = []
    var r = start
    while r < len(rows):
        var row = rows[r]
        # A row with MORE fields than the header would silently lose its surplus cells; reject it
        # (like pandas' ParserError) rather than truncate. Short rows are still padded with "".
        if len(row) > len(cols):
            throw "readcsv: row " + String(r + 1) + " has " + String(len(row)) + " fields, expected " + String(len(cols))
        var ci = 0
        while ci < len(cols):
            var cell = row[ci] if ci < len(row) else ""
            newdata[cols[ci]].append(_infer(cell) if infer else cell)
            ci = ci + 1
        r = r + 1
    return DataFrame(newdata, cols, None)
)KI";

// --- xml: a dependency-free ElementTree-style XML parser/serializer in pure Kirito ---
inline constexpr std::string_view xml = R"KI(
# A small, dependency-free XML parser/serializer in pure Kirito, in the ElementTree style.
# Parses elements, attributes, text, nested children, comments, the XML declaration,
# CDATA sections, and the standard entities; serializes a tree back to XML. Tag/attribute access is
# via an `Element` tree: `.tag`, `.attrib`, `.text`, `.children`, with `find`/`findall`/`get`.

# --- entity (un)escaping ------------------------------------------------------------------------
# Numeric-entity parsers: -1 for an empty or malformed body (kept verbatim: XML leniency); a value past
# U+10FFFF stops at 1114112 (it is refused as a character XML forbids, below).
var _parsehex = Function(s):
    if len(s) == 0:
        return -1
    var v = 0
    for c in s:
        var d = -1
        if c >= "0" and c <= "9":
            d = ord(c) - ord("0")
        elif c >= "a" and c <= "f":
            d = ord(c) - ord("a") + 10
        elif c >= "A" and c <= "F":
            d = ord(c) - ord("A") + 10
        if d < 0:
            return -1
        v = min(v * 16 + d, 1114112)
    return v

var _parsedec = Function(s):
    if len(s) == 0:
        return -1
    var v = 0
    for c in s:
        if c < "0" or c > "9":
            return -1
        v = min(v * 10 + (ord(c) - ord("0")), 1114112)
    return v

# XML 1.0 (2.2) allows tab, LF, CR and U+0020-U+D7FF, U+E000-U+FFFD, U+10000-U+10FFFF; nothing else may be written
# or referenced, so a document holding it could not be read by another XML parser.
var _allowed = Function(code) -> Bool:
    if code < 32:
        return code == 9 or code == 10 or code == 13
    return code <= 55295 or (code >= 57344 and code <= 65533) or (code >= 65536 and code <= 1114111)

var _codename = Function(code) -> String:
    return "a code point beyond U+10FFFF" if code > 1114111 else "U+" + format(code, "04X")

var _ENTITIES = {"lt": "<", "gt": ">", "amp": "&", "quot": "\"", "apos": "'"}

# The text of the entity named `ent` (without `&` and `;`), or None if it is unknown or malformed.
var _entity = Function(ent):
    if not ent.startswith("#"):
        return _ENTITIES.get(ent)
    var hex = ent.startswith("#x") or ent.startswith("#X")
    var code = _parsehex(ent[2:]) if hex else _parsedec(ent[1:])
    if code < 0:
        return None
    if not _allowed(code):
        throw "xml: the character reference '&" + ent + ";' names " + _codename(code) + ", a character XML 1.0 forbids"
    return chr(code)

var _decode = Function(s):
    # &lt; &gt; &amp; &quot; &apos; and numeric &#dd; / &#xHH;
    if "&" not in s:
        return s
    # Each piece after an `&` holds at most one entity, so a stray `&` never swallows a later entity.
    var pieces = s.split("&")
    var out = [pieces[0]]
    for piece in pieces[1:]:
        var semi = piece.find(";")
        var value = _entity(piece[0:semi]) if semi >= 0 else None
        if value == None:
            out.append("&" + piece)      # stray `&`, unknown or malformed entity: keep verbatim
        else:
            out.append(value)
            out.append(piece[semi + 1:])
    return "".join(out)

# The characters of _allowed's complement a String can hold (it cannot hold a surrogate).
var _FORBIDDEN = List(map(chr, filter(Function(c): return not _allowed(c), range(32)))) + [chr(65534), chr(65535)]

# Writing refuses what XML 1.0 forbids, so that what tostring returns is always a well-formed document.
var _checkwritable = Function(s, where):
    for c in _FORBIDDEN:
        if c in s:
            throw "xml.tostring: " + where + " holds " + _codename(ord(c)) + ", a character XML 1.0 forbids"

# A raw CR would reach other parsers as a newline (XML 1.0 2.11), so it is written as a reference.
var _escape = Function(s):
    return s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace("\r", "&#13;")

# Other parsers turn a raw tab or newline in an attribute value into a space (XML 1.0 3.3.3).
var _escape_attr = Function(s):
    return _escape(s).replace("\"", "&quot;").replace("\n", "&#10;").replace("\t", "&#9;")

var _isspace = Function(c) -> Bool:
    return c == " " or c == "\t" or c == "\n" or c == "\r"

# --- the Element tree ---------------------------------------------------------------------------
class Element:
    var _init_ = Function(self, tag: String, attrib: [Dict, None] = None):
        self.tag = tag
        self.attrib = attrib if attrib != None else {}
        self.text = ""                 # character data before the first child
        self.tail = ""                 # character data after this element's end tag (ElementTree-style)
        self.children = []             # child Elements

    var _iter_ = Function(self):
        return iter(self.children)
    var _len_ = Function(self) -> Integer:
        return len(self.children)
    var _getitem_ = Function(self, i):
        return self.children[i]

    var get = Function(self, key, default = None):
        return self.attrib[key] if key in self.attrib else default

    var find = Function(self, tag: String):
        for c in self.children:
            if c.tag == tag:
                return c
        return None

    var findall = Function(self, tag: String) -> List:
        var out = []
        for c in self.children:
            if c.tag == tag:
                out.append(c)
        return out

    var findtext = Function(self, tag: String, default = ""):
        var e = self.find(tag)
        return e.text if e != None else default

    var itertext = Function(self):
        # all text in document order: this element's text, then each child's text + its tail.
        # Iterative (no recursion): a work stack of ["text", s] / ["node", elem] items, expanded
        # in reverse so the document order is preserved on pop.
        var parts = []
        var stack = [["node", self]]
        while len(stack) > 0:
            var item = stack.pop()
            if item[0] == "text":
                if item[1] != "":
                    parts.append(item[1])
            else:
                var e = item[1]
                var work = [["text", e.text]]
                for c in e.children:
                    work.append(["node", c])
                    work.append(["text", c.tail])
                var j = len(work) - 1
                while j >= 0:
                    stack.append(work[j])
                    j = j - 1
        return parts

    var tostring = Function(self) -> String:
        # Iterative serialization (no recursion): a work stack of ["str", s] fragments and
        # ["open", elem] expansions, pushed in reverse so they emit in document order. Fragments are
        # collected into a List and join()ed once — `out = out + frag` per fragment is O(n^2) on a
        # large tree (Kirito strings are immutable), the module's own documented anti-pattern.
        var out = []
        var stack = [["open", self]]
        while len(stack) > 0:
            var item = stack.pop()
            if item[0] == "str":
                out.append(item[1])
            else:
                var e = item[1]
                var head = "<" + e.tag
                for k in e.attrib.keys():
                    var value = String(e.attrib[k])
                    _checkwritable(value, "the value of attribute '" + k + "'")
                    head = head + " " + k + "=\"" + _escape_attr(value) + "\""
                if len(e.children) == 0 and e.text == "":
                    out.append(head + " />")
                else:
                    _checkwritable(e.text, "the text of <" + e.tag + ">")
                    var work = [["str", head + ">"], ["str", _escape(e.text)]]
                    for c in e.children:
                        _checkwritable(c.tail, "the text after <" + c.tag + ">")
                        work.append(["open", c])
                        work.append(["str", _escape(c.tail)])
                    work.append(["str", "</" + e.tag + ">"])
                    var j = len(work) - 1
                    while j >= 0:
                        stack.append(work[j])
                        j = j - 1
        return "".join(out)

    var _str_ = Function(self) -> String:
        return self.tostring()

# --- the parser ---------------------------------------------------------------------------------
# Parse one start/empty tag body (after '<', up to and including '>'): returns [name, attrib, selfclose, newpos].
var _parse_tag = Function(s, i):
    var n = len(s)
    # tag name
    var start = i
    while i < n and not _isspace(s[i]) and s[i] != ">" and s[i] != "/":
        i = i + 1
    var name = s[start:i]
    var attrib = {}
    # attributes
    while i < n:
        while i < n and _isspace(s[i]):
            i = i + 1
        if i >= n:
            break
        if s[i] == "/" or s[i] == ">":
            break
        var astart = i
        while i < n and s[i] != "=" and not _isspace(s[i]) and s[i] != ">" and s[i] != "/":
            i = i + 1
        var aname = s[astart:i]
        while i < n and _isspace(s[i]):
            i = i + 1
        var aval = ""
        if i < n and s[i] == "=":
            i = i + 1
            while i < n and _isspace(s[i]):
                i = i + 1
            if i < n and (s[i] == "\"" or s[i] == "'"):
                var q = s[i]
                i = i + 1
                var vstart = i
                while i < n and s[i] != q:
                    i = i + 1
                aval = _decode(s[vstart:i])
                i = i + 1            # skip closing quote
            else:
                # Unquoted value (not well-formed XML, but the parser is lenient): CONSUME it up to the
                # next whitespace / '>' / '/'. Without this the value characters were left unread and
                # then mis-parsed as spurious empty attributes (`<a b=c>` -> {'b':'', 'c':''}).
                var ustart = i
                while i < n and not _isspace(s[i]) and s[i] != ">" and s[i] != "/":
                    i = i + 1
                aval = _decode(s[ustart:i])
        attrib[aname] = aval
    var selfclose = False
    if i < n and s[i] == "/":
        selfclose = True
        i = i + 1
    if i < n and s[i] == ">":
        i = i + 1
    return [name, attrib, selfclose, i]

# Character data belongs to the open element's `text` before its first child, or to the most recent
# child's `tail` afterwards — so mixed content keeps document order on round-trip.
var _addtext = Function(elem, data):
    if len(elem.children) > 0:
        var last = elem.children[len(elem.children) - 1]
        last.tail = last.tail + data
    else:
        elem.text = elem.text + data

var parse = Function(text : String):
    var n = len(text)
    var i = 0
    var root = None
    var stack = []
    while i < n:
        if text[i] != "<":
            # character data until the next '<'
            var lt = text.find("<", i)
            if lt < 0:
                lt = n
            if len(stack) > 0:
                _addtext(stack[len(stack) - 1], _decode(text[i:lt]))
            i = lt
            continue
        # we are at '<'
        if text[i:i + 4] == "<!--":
            var close = text.find("-->", i)
            i = (close + 3) if close >= 0 else n
            continue
        if text[i:i + 9] == "<![CDATA[":
            var close = text.find("]]>", i)
            var endc = close if close >= 0 else n
            if len(stack) > 0:
                _addtext(stack[len(stack) - 1], text[i + 9:endc])   # CDATA: raw, no decoding
            i = (endc + 3) if close >= 0 else n
            continue
        if text[i:i + 2] == "<?":
            var close = text.find("?>", i)
            i = (close + 2) if close >= 0 else n
            continue
        if text[i:i + 2] == "<!":
            var close = text.find(">", i)
            i = (close + 1) if close >= 0 else n
            continue
        if text[i:i + 2] == "</":
            var close = text.find(">", i)
            var endc = close if close >= 0 else n
            if len(stack) > 0:
                stack.pop()
            i = (endc + 1) if close >= 0 else n
            continue
        # a start or empty-element tag
        var parsed = _parse_tag(text, i + 1)
        var elem = Element(parsed[0], parsed[1])
        if len(stack) > 0:
            stack[len(stack) - 1].children.append(elem)
        else:
            root = elem
        if not parsed[2]:
            stack.append(elem)
        i = parsed[3]
    return root

# fromstring is an alias for parse (ElementTree naming); tostring serializes an element.
var fromstring = parse
var tostring = Function(element: Element) -> String:
    return element.tostring()
)KI";

// --- semver (semantic versioning: parse / compare / ranges) ------------------------------------
// A from-scratch implementation of https://semver.org precedence plus a node-semver-style range
// grammar (^, ~, comparators, x-ranges, hyphen ranges, AND via spaces, OR via `||`). Used by `kpm`
// to resolve `owner/repo@<constraint>` against a repository's tags, and generally useful for any
// program that reasons about versions.
inline constexpr std::string_view semver = R"KI(
# ---- low-level identifier helpers ----
var _isnum = Function(s) -> Bool:
    # a non-empty run of ASCII digits
    if len(s) == 0:
        return False
    return s.isdigit()

# A single identifier char is [0-9A-Za-z-] (strictly ASCII, per semver.org / node-semver).
var _isident = Function(s) -> Bool:
    if len(s) == 0:
        return False
    for c in s:
        var o = ord(c)
        if not ((o >= 48 and o <= 57) or (o >= 65 and o <= 90) or (o >= 97 and o <= 122) or o == 45):
            return False
    return True

# Strip a leading 'v'/'='/'V' and surrounding whitespace, e.g. "v1.2.3" -> "1.2.3".
var clean = Function(s: String) -> String:
    var t = s.strip()
    while len(t) > 0 and (t[0] == "v" or t[0] == "V" or t[0] == "=" or t[0] == " "):
        t = t[1:]
    return t.strip()

# A numeric identifier (all digits) of version `s` as an Integer; the spec sets no limit, but the parts of a
# parsed version are Integers.
# SemVer 2.0 (items 2 and 9): a numeric identifier - MAJOR, MINOR, PATCH or an all-digit prerelease identifier -
# has no leading zero ("0" itself is fine; build metadata may have them, item 10).
var _noLeadingZero = Function(digits, s):
    if len(digits) > 1 and digits[0] == "0":
        throw "invalid version '" + s + "': numeric identifier '" + digits + "' has a leading zero"

var _number = Function(digits, s) -> Integer:
    _noLeadingZero(digits, s)
    try:
        return Integer(digits)
    catch as e:
        throw "invalid version '" + s + "': " + digits + " does not fit an Integer"

# Split "MAJOR.MINOR.PATCH[-pre][+build]" (after clean()) into {"core", "prerelease", "build"}, Lists of
# dot-separated Strings. Validates the identifiers; `core` is left to the caller, since a range may shorten it.
var _split = Function(s):
    var core = clean(s)
    var build = []
    var plus = core.find("+")
    if plus >= 0:
        build = core[plus + 1:].split(".")
        core = core[0:plus]
    var pre = []
    var dash = core.find("-")
    if dash >= 0:
        pre = core[dash + 1:].split(".")
        core = core[0:dash]
    for p in pre:
        if len(p) == 0:
            throw "invalid version '" + s + "': empty prerelease identifier"
        if not _isident(p):
            throw "invalid version '" + s + "': invalid prerelease identifier '" + p + "'"
        if _isnum(p):
            _noLeadingZero(p, s)
    for b in build:
        if len(b) == 0:
            throw "invalid version '" + s + "': empty build identifier"
        if not _isident(b):
            throw "invalid version '" + s + "': invalid build identifier '" + b + "'"
    return {"core": core.split("."), "prerelease": pre, "build": build}

# Parse a strict "MAJOR.MINOR.PATCH[-pre][+build]" into a Dict, or throw. `pre`/`build` are Lists of
# dot-separated identifier Strings. A leading 'v' is tolerated.
var parse = Function(s: String) -> Dict:
    var parts = _split(s)
    var nums = parts["core"]
    if len(nums) != 3:
        throw "invalid version '" + s + "': need MAJOR.MINOR.PATCH"
    if not (_isnum(nums[0]) and _isnum(nums[1]) and _isnum(nums[2])):
        throw "invalid version '" + s + "': non-numeric core"
    return {"major": _number(nums[0], s), "minor": _number(nums[1], s), "patch": _number(nums[2], s),
            "prerelease": parts["prerelease"], "build": parts["build"], "raw": clean(s)}

# Is `s` a valid semver? Returns the cleaned string, or None.
var valid = Function(s: String) -> [String, None]:
    try:
        var v = parse(s)
        return v["raw"]
    catch as e:
        return None

var major = Function(s: String) -> Integer:
    return parse(s)["major"]
var minor = Function(s: String) -> Integer:
    return parse(s)["minor"]
var patch = Function(s: String) -> Integer:
    return parse(s)["patch"]
var prerelease = Function(s: String) -> [List, None]:
    var p = parse(s)["prerelease"]
    return p if len(p) > 0 else None

# ---- precedence comparison ----
var _cmpint = Function(a, b):
    return -1 if a < b else (1 if a > b else 0)

var _cmpident = Function(x, y):
    var xn = _isnum(x)
    var yn = _isnum(y)
    if xn and yn:
        # By digits, not through Integer(): the spec sets no size limit (timestamps exceed 64 bits).
        var a = x.lstrip("0")
        var b = y.lstrip("0")
        return _cmpint(len(a), len(b)) if len(a) != len(b) else _cmpint(a, b)
    if xn:
        return -1                 # numeric identifiers have lower precedence than alphanumeric
    if yn:
        return 1
    return -1 if x < y else (1 if x > y else 0)

var _cmppre = Function(a, b):
    # [] (a release) has HIGHER precedence than any prerelease
    if len(a) == 0 and len(b) == 0:
        return 0
    if len(a) == 0:
        return 1
    if len(b) == 0:
        return -1
    var i = 0
    while i < len(a) and i < len(b):
        var c = _cmpident(a[i], b[i])
        if c != 0:
            return c
        i = i + 1
    return _cmpint(len(a), len(b))   # all shared identifiers equal -> the longer one wins

# Compare a parsed version dict to another (precedence only).
var _cmpv = Function(a, b):
    var c = _cmpint(a["major"], b["major"])
    if c != 0:
        return c
    c = _cmpint(a["minor"], b["minor"])
    if c != 0:
        return c
    c = _cmpint(a["patch"], b["patch"])
    if c != 0:
        return c
    return _cmppre(a["prerelease"], b["prerelease"])

# Compare two version strings: -1 if a < b, 0 if equal precedence, 1 if a > b. Build metadata is
# ignored (per the spec).
var compare = Function(a: String, b: String) -> Integer:
    return _cmpv(parse(a), parse(b))

var eq = Function(a: String, b: String) -> Bool:
    return compare(a, b) == 0
var neq = Function(a: String, b: String) -> Bool:
    return compare(a, b) != 0
var lt = Function(a: String, b: String) -> Bool:
    return compare(a, b) < 0
var lte = Function(a: String, b: String) -> Bool:
    return compare(a, b) <= 0
var gt = Function(a: String, b: String) -> Bool:
    return compare(a, b) > 0
var gte = Function(a: String, b: String) -> Bool:
    return compare(a, b) >= 0

# The kind of change from a to b: "major"/"minor"/"patch"/"prerelease", or None if equal.
var diff = Function(a: String, b: String) -> [String, None]:
    var pa = parse(a)
    var pb = parse(b)
    if pa["major"] != pb["major"]:
        return "major"
    if pa["minor"] != pb["minor"]:
        return "minor"
    if pa["patch"] != pb["patch"]:
        return "patch"
    if _cmppre(pa["prerelease"], pb["prerelease"]) != 0:
        return "prerelease"
    return None

# Increment a version by a release type: "major"/"minor"/"patch". Drops prerelease/build.
var inc = Function(s: String, release: String) -> String:
    var p = parse(s)
    var mj = p["major"]
    var mn = p["minor"]
    var pt = p["patch"]
    if release == "major":
        mj = mj + 1
        mn = 0
        pt = 0
    elif release == "minor":
        mn = mn + 1
        pt = 0
    elif release == "patch":
        pt = pt + 1
    else:
        throw "inc: release must be major/minor/patch, got '" + String(release) + "'"
    return String(mj) + "." + String(mn) + "." + String(pt)

# ---- ranges ----
# A comparator is {"op": ">="/"<="/">"/"<"/"=", "v": <parsed-version-dict>}. A "set" is a List of
# comparators ANDed together; a range is a List of sets ORed together.
var _mkver = Function(mj, mn, pt, pre):
    return {"major": mj, "minor": mn, "patch": pt, "prerelease": pre, "build": []}

var _WILDCARDS = ["x", "X", "*"]

# The (possibly partial) version in a range: {"nums", "prerelease"}. `nums` are three Integers, with None
# for a wildcard and everything after it. Whatever is not a version must throw here: `kpm` takes an
# invalid range for a git ref, and a branch such as `x-feature` or `1.0-maintenance` is one.
var _partial = Function(s):
    var parts = _split(s)
    if len(parts["core"]) > 3:
        throw "invalid version '" + s + "': need MAJOR.MINOR.PATCH"
    var nums = []
    for part in parts["core"]:
        if not (part in _WILDCARDS or _isnum(part)):
            throw "invalid version '" + s + "': non-numeric core"
        nums.append(None if part in _WILDCARDS or None in nums else _number(part, s))
    while len(nums) < 3:
        nums.append(None)
    if None in nums and (len(parts["prerelease"]) > 0 or len(parts["build"]) > 0):
        throw "invalid version '" + s + "': need MAJOR.MINOR.PATCH"
    return {"nums": nums, "prerelease": parts["prerelease"]}

# The lowest version a partial version covers, and the lowest one above `~` of it.
var _floor = Function(v):
    var nums = v["nums"]
    return _mkver(nums[0] or 0, nums[1] or 0, nums[2] or 0, v["prerelease"])
var _above = Function(v):
    var nums = v["nums"]
    return _mkver(nums[0] + 1, 0, 0, []) if nums[1] == None else _mkver(nums[0], nums[1] + 1, 0, [])

# The first version `^` excludes: the next one at the leftmost non-zero number.
var _nextbreaking = Function(v):
    var nums = v["nums"]
    if nums[0] > 0 or nums[1] == None:
        return _mkver(nums[0] + 1, 0, 0, [])
    if nums[1] > 0 or nums[2] == None:
        return _mkver(0, nums[1] + 1, 0, [])
    return _mkver(0, 0, nums[2] + 1, [])

var _OPERATORS = [">=", "<=", ">", "<", "=", "^", "~"]

# Expand one token ("^1.2", "~1", ">=1.0.0", "1.2.x", "*", "1.2.3") into a List of comparators.
var _expand = Function(tok):
    var op = ""
    for candidate in _OPERATORS:
        if op == "" and tok.startswith(candidate):
            op = candidate
    var v = _partial(tok[len(op):])
    if v["nums"][0] == None:             # `>*` and `<*` contain nothing, every other `*` everything
        return [{"op": "<" if op == ">" or op == "<" else ">=", "v": _floor(v)}]
    if op == "^":
        return [{"op": ">=", "v": _floor(v)}, {"op": "<", "v": _nextbreaking(v)}]
    var partial = v["nums"][2] == None
    if op == "~" or (partial and (op == "" or op == "=")):
        return [{"op": ">=", "v": _floor(v)}, {"op": "<", "v": _above(v)}]
    # Like node-semver, `>` and `<=` count everything a partial version covers as equal to it:
    # `>1` is `>=2.0.0` and `<=1` is `<2.0.0`.
    if partial and op == ">":
        return [{"op": ">=", "v": _above(v)}]
    if partial and op == "<=":
        return [{"op": "<", "v": _above(v)}]
    return [{"op": op if op != "" else "=", "v": _floor(v)}]

# Parse a range string into a List of comparator sets (OR of ANDs).
var _parserange = Function(rng):
    var sets = []
    for orpart in rng.split("||"):
        var toks = []
        for t in orpart.strip().split(" "):
            if len(t) > 0:
                toks.append(t)
        # An operator may stand apart from its version (">= 1.2.0"): join it with the token after it.
        var joined = []
        var j = 0
        while j < len(toks):
            var tk = toks[j]
            if tk in _OPERATORS and j + 1 < len(toks):
                joined.append(tk + toks[j + 1])
                j = j + 2
            else:
                joined.append(tk)
                j = j + 1
        toks = joined
        var comps = []
        var i = 0
        while i < len(toks):
            # hyphen range:  A - B  -> >=A <=B
            if i + 2 < len(toks) and toks[i + 1] == "-":
                comps.append({"op": ">=", "v": _floor(_partial(toks[i]))})
                var hi = _partial(toks[i + 2])
                if hi["nums"][2] != None:
                    comps.append({"op": "<=", "v": _floor(hi)})
                elif hi["nums"][0] != None:          # a partial end is included whole; `A - *` has no end
                    comps.append({"op": "<", "v": _above(hi)})
                i = i + 3
            else:
                for c in _expand(toks[i]):
                    comps.append(c)
                i = i + 1
        if len(comps) == 0:
            comps.append({"op": ">=", "v": _mkver(0, 0, 0, [])})
        sets.append(comps)
    return sets

var _testcomp = Function(pv, comp):
    var c = _cmpv(pv, comp["v"])
    var op = comp["op"]
    if op == ">=":
        return c >= 0
    if op == "<=":
        return c <= 0
    if op == ">":
        return c > 0
    if op == "<":
        return c < 0
    return c == 0                # "="

# Does `version` satisfy `range`? Prerelease versions match only when a comparator in the same
# satisfied set pins the same major.minor.patch with a prerelease (node-semver's default).
var satisfies = Function(version: String, rng: String) -> Bool:
    var sets = None
    try:
        sets = _parserange(rng)         # an unparseable range satisfies nothing (node-semver)
    catch as e:
        return False
    var pv = parse(version)
    for comps in sets:
        var ok = True
        for comp in comps:
            if not _testcomp(pv, comp):
                ok = False
        if ok and len(pv["prerelease"]) > 0:
            var allowed = False
            for comp in comps:
                if len(comp["v"]["prerelease"]) > 0 and comp["v"]["major"] == pv["major"] and comp["v"]["minor"] == pv["minor"] and comp["v"]["patch"] == pv["patch"]:
                    allowed = True
            if not allowed:
                ok = False
        if ok:
            return True
    return False

# Is `rng` a parseable range?
var validrange = Function(rng: String) -> Bool:
    try:
        discard _parserange(rng)
        return True
    catch as e:
        return False

# Orders a version string by precedence, parsed once.
class _Precedence:
    var _init_ = Function(self, version):
        self.parsed = parse(version)
    var _lt_ = Function(self, other):
        return _cmpv(self.parsed, other.parsed) < 0

# Sort version strings by precedence, O(n log n); invalid versions are dropped.
var _sortby = Function(versions, rev):
    return sorted(filter(Function(v): return valid(v) != None, versions), key = _Precedence, reverse = rev)
# ascending by precedence
var sort = Function(versions) -> List:
    return _sortby(versions, False)
# descending by precedence
var rsort = Function(versions) -> List:
    return _sortby(versions, True)

# The highest / lowest version in `versions` that satisfies `range`, or None.
var maxsatisfying = Function(versions, rng: String) -> [String, None]:
    var best = None
    for v in versions:
        if valid(v) != None and satisfies(v, rng):
            if best == None or compare(v, best) > 0:
                best = v
    return best
var minsatisfying = Function(versions, rng: String) -> [String, None]:
    var best = None
    for v in versions:
        if valid(v) != None and satisfies(v, rng):
            if best == None or compare(v, best) < 0:
                best = v
    return best
)KI";

}  // namespace kirito::kimod

#endif
