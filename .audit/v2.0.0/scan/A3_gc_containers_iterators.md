# a-gc: arena/GC, containers, lazy iterators, builtins, equality/hashing
Line numbers: commit e1a2f3a (the source of bin/ki-*; the tree has moved since). All reproducers were run. Tests: tests/*.ki + .expected here.
"soak" = fails only under `--gc-threshold 1` (ki-asan shows the memory error). popArbitrary and the missing root in SourceCursor also
exist in origin/main; the other findings were not compared with 1.17.1.

## HIGH
H1 popitem()/Set.pop() then insert loses entries, duplicates Set members, or hangs. collections.hpp:366, 518 (also :252, :469).
   `d={"a":1,"b":2,"c":3}; for i in range(40): d[f"k{i}"]=i; d.popitem()` -> `"a" in d` False for a live key; `s={1,2,3}` the same way, then
   s.add(1) -> {1, 2, 3, 1, 2, 3}; a Set work list (pop + add) never ends (slotOfPos spins).
   Cause: the popped slot becomes kDeleted but `entries` shrinks, so `entries.size()*4 >= index.size()*3` never fires, the index runs out of kEmpty,
   probeIndex returns an arbitrary slot, and the insert overwrites a live entry's slot.
   Fix (both classes): a member `std::size_t used = 0;` = index slots that are not kEmpty.
     insert: `index[slot] = np; ++used;` and test `used * 4 >= index.size() * 3` in place of entries.size();
     reindex: after the rebuild `used = count;`, and size with `while (newSize * 3 < (entries.size() + 1) * 8)` (load <= 3/8 after a rebuild; with the
     present tight sizing a pop/insert loop could rebuild on every insert); clear() and the count==0 reset: `used = 0`; copy() copies `used`.
   Test: spec_popitem_then_insert_keeps_entries.
H2 `xs[5:2] = []` duplicates elements. runtime.hpp:635-647. List(range(10)) -> [0,1,2,3,4,2,3,4,5,6,7,8,9]. expected unchanged (insert at start).
   Cause: the tail is copied from r.stop, which is below r.start. Fix: `const int64_t stop = std::max(r.start, r.stop);` and use it in both places.
   Test: spec_slice_assign_start_after_stop.
H3 Slice assignment writes out of bounds if the assigned iterable changes the target. runtime.hpp:635-657. Release: segfault / "vector::reserve";
   asan: heap-buffer-overflow in setElem. Cause: bounds are resolved before the right side is iterated.
   Fix: build `repl` first, then call resolveSlice with the current elems.size() (no user code runs after it). Test: spec_slice_assign_values_resize_target.
H4 sort/sorted with an inconsistent `_lt_` corrupts the heap. runtime.hpp:603. `_lt_` = random() < 0.5 over 40 items: release "dangling handle", asan
   heap-buffer-overflow in std::__unguarded_linear_insert. Cause: std::stable_sort requires a strict weak order.
   Fix: a bounds-checked bottom-up merge in sortByKeys (take the right element only if less(right, left); else the left; skip a merge when
   !less(first of right, last of left), so sorted input stays O(n)). Test: spec_sort_inconsistent_comparison.
H5 A class whose `_iter_` returns map/filter/zip over another iterable fails with "dangling handle" in DEFAULT settings. runtime.hpp:3348-3365.
   tests/spec_lazy_iter_returns_nested_combinator.ki: sum/List/sorted/zip/max all fail on ki-release once the inner _iter_ allocates ~32k objects
   (consumers: a lazy combinator or iter() around the object; a direct `for`, List(obj) and sum(obj) work).
   Cause: ensure() creates a nested iterator and next() pulls it at once; the caller's LazyRootScope was registered before it existed.
   Fix in SourceCursor::next: `const bool first = !started; ensure(vm); ... if (first) { LazyRootScope held(vm, *this); return lazy->next(vm); }`
   with the depth guard kept around both calls. (Later pulls are covered: the caller re-registers.)
H6 `_iter_` returning a native object (Bytes, BytesIO/File, BigInt, _super_()) is type confusion (UB). runtime.hpp:2165-2166, 2182-2183.
   `return Bytes([1,2,3])` -> "dangling handle (slot out of range)"; UBSan: member call on BytesVal as InstanceValue.
   Fix: one helper `bool hasNext(vm, Object&)` using dynamic_cast<InstanceValue*>, used in both places. Test: spec_iter_returns_native_object.
H7 (soak) Printing nested containers: use-after-free if a `_str_` empties the outer List. collections.hpp:99, 283 via stringifyChild (builtins.hpp:369).
   Fix: stringifyChild roots `h` for the call (`RootScope rs(*ctx.vm); rs.add(h)` when ctx.vm; define it in runtime.hpp). Test: spec_gc_stringify_drops_container.
H8 (soak) `[setA] == [setB]` / `{"k": setA} == {"k": setB}`: use-after-free if `_hash_`/`_eq_` empties the outer container; and slice(xs,1) ==
   slice(ys,1) reads out of bounds through the unguarded ListVal::equals (collections.hpp:113). runtime.hpp:1799-1839, builtins.hpp:183.
   Fix: root a and b in kiEquals before oa.equals/ob.equals for Set, and give Slice its own branch (EqualsGuard + kiEquals per bound).
   Test: spec_gc_equality_drops_container.
H9 A deeply nested Slice overflows the native stack (segfault, release) in String(s) and s == t. runtime.hpp:442, builtins.hpp:183.
   Fix: count ctx.depth in SliceVal::str like stringifyGuarded (limit 1000); equality through H8's guarded branch. Test: spec_slice_deep_nesting.

## MED
M1 (soak) union, `-`, `<=`/`<`, Dict.update: "dangling handle" when `_hash_` empties the source. runtime.hpp:1005, 1133-1147, 1168-1175, 1192-1199.
   Fix: rs.addAll(s.items()) (and the pairs in update) before the loop. Test: spec_gc_set_algebra_drops_elements.
M2 `,` grouping corrupts text without a point: f"{5.0:,.0%}" -> 5,00%; format(1e20, ",") -> 1e,+20; inf -> i,nf%. runtime.hpp:3243-3247. Also NaN prints as
   -nan. Fix: group only the leading run of digits (`find_first_not_of("0123456789")`, nothing if 0 digits); neg = signbit(d) && !isnan(d).
   Test: spec_format_grouping_without_point.
M3 find/index/rfind/startswith/endswith/count with a start are O(len) with two big allocations per call, so every scanner loop is quadratic:
   startswith(p, i) over 20k/40k/80k chars: 0.4 / 2.0 / 6.8 s; find loop 0.25 / 0.8 / 3.5 s. runtime.hpp:1279-1286, 1340-1355.
   Fix: take the StrVal: byte == code point when isAscii(), else codePointStarts() (cached; byteToCp by lower_bound). Test: spec_string_search_window_cost.
M4 List ordering is exponential in nesting depth: equal Lists nested 16/18/20/22 deep: 13/51/256/805 ms (x4 per 2 levels). runtime.hpp:576-578 (and binary(), :697).
   Cause: each level calls less(a,b) and then less(b,a). Fix: one three-way compare for Lists (recurse for List elements; both `less` only on leaves); binary() uses it once.
   Test: spec_list_order_deep_nesting.
M5 Superlinear eager consumers: every element stays in tempRoots_, and each minor scans all of it. 1M/2M/4M elements: List(map) 1.4/6.7/17 s; xs.apply 3.5/12.8/36 s;
   the same work through extend() 1.3/2.5/2.4 s (timings are noisy, other agents were running). runtime.hpp:2330, 3278, 749.
   Fix: collect into a rooted (arena) List with the card barrier, as String.split does. No test (timing).
M6 Dict/Set lookup disagrees with `==` across types: Id(5) == 5 is True, Id(5) in [5] True, but Id(5) in {5}, {5: x}.get(Id(5)) and {Id(5)} == {5} fail. runtime.hpp:2030.
   docs/09-types: "two keys are one if they are equal". Fix: InstanceValue::equals needs the handle of a native operand; pass handles through
   probeIndex and use kiEquals there. If unwanted, document it instead. Test: spec_key_lookup_agrees_with_equality. JUDGEMENT CALL.
M7 (soak) `var f = x.repr` and `slice(a, b).indices` do not root the receiver: "dangling handle" when the stored method is called. runtime.hpp:429, 456.
   Fix: pass std::vector<Handle>{self}. A scan of every makeMethod/NativeFunction site found only these two. Test: spec_native_method_outlives_receiver.
M8 `var a, b = <infinite generator>` never returns (memory grows). runtime.hpp:2718. The docs (Lazy generators) say unpacking pulls one value at a time.
   Fix: for a lazy source without a star pull count+1 at most, then throw. Test: spec_unpack_infinite_iterator (its message text is a proposal).
M9 round(9007199254740993) -> ...992, round(9223372036854775807) throws. divmod(1.0, 0.1) -> [10.0, 0.1] (quotient*b + rest = 1.1).
   Both already have an uncommitted fix in src; not re-verified.

## LOW
L1 xs.remove(v): if `_eq_` shifts the List, the wrong element goes (index taken from the snapshot). runtime.hpp:825-829. Fix: erase the live element whose handle is snap[i],
   else throw. Test: spec_list_remove_found_element.
L2 range(3) == [0.0, 1, 2] is False but equal Lists are True; 2.0 in range(5) False but True in the List. runtime.hpp:3435, 3444. Fix: numeric compare. Test: spec_range_equals_like_a_list.
L3 Empty pattern in an empty/inverted window: "abc".find("", 2, 1) -> 2, count -> 1, startswith -> True; find("", 10) -> 3. Expected -1/0/False. runtime.hpp:1340-1349. Test: spec_string_empty_window.
L4 Integer("0b0b101") -> 5 (glibc >= 2.38 strtoull accepts a 0b prefix), "0x0x5" is rejected. runtime.hpp:3769: extend the check to base 2. Platform-dependent.
L5 "İ".lower() -> "ı" (dotless); the simple mapping is "i". builtins.hpp:73. One extra line, like U+0131 in utf8ToUpperCp.
L6 format(3.7, ".") / "." on text: a missing precision counts as 0 ("abc" -> ""). runtime.hpp:3132. Throw "invalid format spec".
L7 xs.sort(key = f) where f appends to xs silently drops the appended items. runtime.hpp:797. Throw if the List changed size, or document.
L8 min(xs, key = None) -> "type 'None' is not callable"; sorted accepts key = None. runtime.hpp:4071.
L9 xs.pop() from the end calls gcReorderShift() although its comment says end-pop skips it: push/pop on an old 3M List is 3.3x slower than on a short one. runtime.hpp:737.

## Verified correct
- 150 random programs (700 steps each) against CPython: slicing of String/List/range incl. INT64 steps, slice assignment
  (start <= stop), String methods with multibyte text, format specs, sorted/min/max/sum, range, slice.indices, Dict/Set op sequences. Only M2, L3 and the sign of a
  zero float remainder (-2.5 % 0.5 -> -0.0, CPython 0.0) differed. 25 of them also with --no-inline (identical), 3 under asan --gc-threshold 1.
- f-string specs == format() for 1500 random value/spec pairs.
- Write barriers/cards: gcstress.ki (append/insert/pop/reverse/sort/splice on Lists of up to 9000, Dict, Set, instances, closures) same output under asan at thresholds 1/3/7/50.
- 63 operations with user _eq_/_lt_/_hash_/_str_/_bool_/key that clear and shrink every container, each alone under asan --gc-threshold 1: only H3, H7, M1 fail.
- Hash rules: -0.0/0.0/0, 1/1.0/True, 2**53 vs 2**53+1, BigInt vs Integer/Float, NaN keys rejected, NaN total order in sorted, keys with steps 2**20..2**48.
- Cyclic and 5000-deep Lists/Dicts/_str_ chains throw; nested/shared/partly consumed iterators, a generator that throws and resumes, zip of one iterator twice.
- Linear at n/2n/4n: append/pop, Dict and Set add/remove/FIFO churn, set algebra, items/values/copy/==, indexing of ASCII and non-ASCII text, split/join/replace,
  Bytes, map/filter/zip/enumerate chains, star unpacking, range indexing.
- Conversions Integer()/Float()/String()/Bytes() on ~60 edge inputs; repr() round-trips; round(x, -1..-5) ties over 15000 values.

## Not covered
tsan; a real 32-bit run; MSVC branch of round(); C++ embedding API (Value ==, pins); Dict/Set above 2^31 entries; the proposed fixes were NOT compiled.
The soak tests need a run with --gc-threshold 1; a plain golden run passes them with the bug present.
