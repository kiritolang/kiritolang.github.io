# Audit a-kilib: Kirito-written stdlib modules and examples

Binaries: bin/ki-release, bin/ki-asan. `S/agents/a-kilib/fixes/kimodules.diff` fixes K1, K3-K10, K12-K19 in
src/kirito/stdlib_kimodules.hpp; it applies to the tree of 17:55. The fixes were prototyped as ordinary modules (fixes/fx*.ki).
Every golden in tests/scripts that imports a patched module was re-run against its prototype. No difference was caused by a fix;
the only differing ones are spec_csv_quoted_empty_field (new in 65842d4, so it fails on the older ki-release and passes with
the prototype) and r7_tabular, r8_tabular (checks of `inspect(import("tabular"))`, which names the prototype module).
All line numbers are stdlib_kimodules.hpp unless stated. All findings were reproduced.

## Findings: library

| id | sev | where | symptom (actual -> expected) | test |
|---|---|---|---|---|
| K1 | HIGH | 1671, 1682, 1690 Series.mean/median/variance/std, describe, groupby | `Series([6000000000000000000]*2).mean()` -> -3.22e18, expected 6e18. Six nanosecond timestamps are enough: describe() reports mean -1.3e18, std 3.4e18 | tabular_mean_of_large_integers_wraps |
| K2 | HIGH | runtime.hpp cpIndexToByte, byteToCp (`find`, `rfind`, `index`, `count` with start/end) | `s.find(x, start)` rebuilds a vector of all code point offsets of the whole String, twice, per call, even for ASCII. xml.parse is therefore quadratic: 1500/3000/6000 small elements 0.23/1.7/6.3 s CPU (a 120 KB feed) | string_find_with_start_is_linear |
| K3 | MED | 140 combinations | explores dead branches: combinations(range(n), n) returns 1 result in 2^n steps (n = 16/18/20: 0.08/0.77/2.8 s). And combinations(range(100), 99), 100 results, throws "result too large" | itertools_combinations_near_n_hangs |
| K4 | MED | 48 islice | draws stop+1 elements: after islice(gen, 0, 3) a one-shot iterator continues at 4, element 3 is lost; islice(gen, 0, 0) draws one too | itertools_islice_eats_one_element |
| K5 | MED | 833 csv.format | `csv.parse(csv.format([["a"], [""]]))` -> [["a"]]: the last row is lost (the writer half of what 65842d4 fixed in the reader) | csv_single_empty_field_lost |
| K6 | MED | _parserows | `current = current + c`: one cell of 50k/100k/200k characters 0.9/3.5/13 s; fixed 0.06/0.16/0.3 s | same |
| K7 | MED | 2939 _cmpident | numeric prerelease over 64 bits: valid() accepts "1.0.0-99999999999999999999" but compare/sort/rsort/maxsatisfying throw "cannot convert String to Integer". One such tag breaks `kpm` when the constraint names a prerelease of the same version (other constraints still resolve) | semver_range_forms_match_nothing |
| K8 | MED | 3048 _expand, _parserange | accepted ranges that match nothing: "^ 1.2.3", "~ 1.2.3", "^*" and "~x" (only 0.x), "1.2.3 - *"; "1.2.3+b1" does not contain 1.2.3+b1. Accepted garbage: "0x1.5.0", "+1.2.0", "^1.2.3-be@ta" | same |
| K9 | MED | 3235 _sortby | insertion sort that parses both versions per comparison: 200/400/800 tags 0.37/1.7/6.0 s; fixed 0.007/0.018/0.038 s | same |
| K10 | MED | 1150 _maybeFlush | Tee.flush and leaving tee_stdout swallow every flush error (disk full) silently. The restore must also precede the flush | tee_hides_flush_failure |
| K11 | MED | stdlib_io.hpp:224 File.flush | `f = io.open("/dev/full", "w"); f.write("x"); f.flush()` succeeds; Python raises ENOSPC. Only write/close check the stream | snippet here (Linux only) |
| K12 | MED | 1956 nrows, _indexfor | df.drop([last column]), df[[]] and setindex on a one-column frame throw "index length 2 does not match row count 0" | tabular_frame_without_columns |
| K13 | MED | DataFrame._setitem_ | after a mask selected no rows, `df["c"] = [1, 2, 3]` silently makes a broken frame (a: 0 values, c: 3, shape [0, 2]; tocsv drops the data) | same |
| K14 | MED | 1495 _infer | readcsv turns "12345678901234567890" into 1.2345678901234567e19: digits of long ids are lost silently | tabular_readcsv_long_number_keeps_digits |
| K15 | LOW | 2491 readcsv | a blank line before the header: "row 2 has 2 fields, expected 1"; docs say blank lines are skipped | same |
| K16 | LOW | DataFrame._getitem_ | `df[[None, True]]` throws "key not found: None"; docs say None counts as False | tabular_frame_without_columns |
| K17 | MED | 2581 xml _decode | a stray & keeps the next valid entity undecoded: "Tom & Jerry &lt;3" stays "&lt;3"; href "?a=1&b=2&amp;c=3" keeps "&amp;" (common in feeds) | xml_stray_ampersand_hides_entity |
| K18 | LOW | 308, 384, 411 | empty deque/Counter/defaultdict are truthy, so `while queue:` ends in "pop from an empty deque". 09-types.md tells class authors to define `_bool_` for this | collections_empty_is_falsy |
| K19 | LOW | 904 nsmallest, nlargest | equal elements come out in heap order, unlike sorted()[:n]; sorted() is also shorter and native | heapq_ties_out_of_order |
| K20 | LOW | 465 variance | pvariance([10**17, 10**17+1, 10**17+2]) -> 0.0, true value 0.667: Float(x) is rounded before subtracting the mean. Same for Series.std of nanosecond timestamps. Fix or document | - |
| K21 | LOW | several | product([big, big, []]) throws "too large", should be []; df.drop("name") drops the columns "n", "a", "name" (substring test); df["b"] = range(3) stores the range object in every row; DataFrame.head(-1) is empty but Series.head(-1) is not; DataFrame([], ["a", "a"]) skips the duplicate check; statistics.median(["1", "2", "3"]) -> 2.0; mean([1.7e308, 1.7e308]) -> inf; arg: a positional named "rest" is overwritten, flag("") throws "index out of range"; readcsv keeps a UTF-8 BOM in the first column name | - |
| K22 | LOW | comments | untrue: 13 "Kirito has no generators yet", 1099 "a Dict's keys() is unordered", textwrap.wrap "a CPython textwrap deviation" (CPython keeps inner runs). .audit/README.md lists reverted choices the code has since changed (quantiles clamps, base64 rejects whitespace, DataFrame truncates ragged rows, NaN keys) | - |

K2 fix: take the StrVal, not its std::string: if isAscii(), the byte offset is the clamped index;
otherwise use the cached codePointStarts() (index by position, std::lower_bound for byte -> index). Same for count/startswith windows.
K11 fix: `if (!stream.flush()) throw KiritoError("write failed: " + path)`.
Informational (native): StrVal hashes its text at construction, so every `s = s + c` hashes the whole String; a lazy hash would
make appending several times cheaper everywhere.
K7-K9 decision needed: strict validation makes "0x1.5.0"-like ranges invalid (satisfies -> False).

## Findings: examples

| id | sev | where | symptom | fix |
|---|---|---|---|---|
| E1 | HIGH | sqldb/server.ki, sqldb_kwargs: handle_sql | one request `{"sql": 5}` kills the database owner VM (the `sql : String` check throws before the `try`), and the server never answers any client again | in conn_worker reject `type(req["sql"]) != "String"` |
| E2 | HIGH | same, conn_worker | recv/send errors are uncaught: one client per worker that resets its connection ends all workers (28 resets on 24 cores: no more replies) | wrap the connection in try/catch as webserver does |
| E3 | MED | sqldb, webserver (both editions) | bytes are decoded as latin-1 and never as UTF-8: INSERT 'zażółć' is stored and returned as 'zaÅ¼Ã³...'; POST /echo likewise | `.encode("latin-1").decode("utf-8")` on the complete line / body |
| E4 | MED | kgrad autograd.ki `_astensor` | `t * t`, `t + t`, `t - t`, `t / t` throw "cannot convert 'autograd:Tensor' to Float": type(x) is "autograd:Tensor", not "Tensor" | `isinstance(x, Tensor)` |
| E5 | MED | autograd.ki backward | second backward() on a kept graph gives 9, not 6: gradients of inner nodes are not cleared. Comment promises retain-graph | clear `grad` of nodes with a grad_fn before seeding |
| E6 | MED | models.ki PCA | start vector [1, 1, ...] is an eigenvector of eigenvalue 0 for anti-correlated columns: explained_variance [0.0], expected [2.0] | seeded random start |
| E7 | LOW | autograd ops | `out.grad_fn = bw` is set under no_grad() too: backward() then fills w.grad, and the graph stays in memory | set it only if out.requires_grad |
| E8 | LOW | nn.ki load_state_dict | a checkpoint of the wrong shape is accepted silently | compare shapes |
| E9 | MED | lib/linsolve.ki | any non-zero rounding rest is a pivot: [[0.1, 0.3], [0.7, 2.1]] (singular) is "unique" with x = 3.9e16 | pivot tolerance relative to the largest coefficient |
| E10 | MED | kirdown | text is lost or changed: "# Learning C#" -> "Learning C"; my_var_name -> my<em>var</em>name; "2 * 3 * 4" -> em; "C:\temp" -> "C:temp" | closing #s need a space before; `*` before a space does not open, `_` not inside a word; backslash escapes punctuation only |
| E11 | LOW | stats.ki | median of 10 values prints 45, correct is 44.0 | mean of the two middle values |
| E12 | LOW | ledger, feedreader, sqldb, webserver | ledger income prints "-0.00" without income, `top -1`; stripHtml decodes "&amp;lt;" twice (replace &amp; last), feed links keep line breaks, Atom takes rel="self" as the link; `SELECT COUNT(*) ... LIMIT 1` counts 1; INSERT (id, id) accepted; `+` in a URL path becomes a space | - |

Example tests with expected output: tests/examples/ (they fail now); tests/examples/servers_probe.py KI examples/big_projects reproduces E1-E3.

## Verified correct
- Against CPython, 3000 random cases each: permutations, combinations, product, islice, accumulate, groupby, ziplongest,
  takewhile, dropwhile, compress, pairwise; nsmallest, nlargest, merge, bisect left/right; mean, median, mode, multimode, variance,
  pvariance, stdev, pstdev, quantiles (1e-9); dedent; base64 both alphabets both ways; csv.parse of csv.writer output and own round trip
  (rows of 2+ fields).
- semver: 20,000 random version/range pairs and comparisons against an independent model of node-semver: 1 difference, a
  degenerate "2.0.0-a - 1" (node uses <2.0.0-0 as the upper bound of a partial version).
- xml: 1500 random well-formed documents (CDATA, comments, PIs, numeric entities, mixed content) against ElementTree: tree and round trip equal.
- tabular: 400 random tables against a brute-force model: merge inner/left/right/outer with duplicate, None and mixed keys, groupby
  sum/mean/median/std/min/max/count, stable sorting both ways with missing values last. NaN keys, deepcopy independence, label lookup.
- copy: shared references, cycles, container/instance crossings, 20,000-deep nesting, loud failure for ranges, files, natives.
- deque alternating pops, Counter, heapify, merge, base64, quantiles, deepcopy, groupby, merge, sortvalues, readcsv/tocsv, valuecounts scale linearly.
  Linear per lookup by design: Series[label], df.loc, df.at.
- Elements whose `_lt_`/`_eq_` mutate the heap or List being worked on (heapq, bisect, sortvalues, unique, Counter): no sanitizer report under
  ki-asan --gc-threshold 1, output identical to release. `--no-inline` gives identical output for all probes.
- kirdown directory mode, webserver static files (binary too), traversal checks, deep_learning nn/data read, no defect found.

## Not covered
rule34_download and the deep_learning projects were read, not run (network). Windows and 32-bit not run. string.similarity & co.,
enum, functools only by hand checks. examples/deep_learning/compare not read. K20, K21, E11 and E12 have no regression test.
