# Test review: data modules (serialize, dump, json, csv, xml, zlib/gzip, hash, base64, regex, Kirito-written modules)

Directory: `$D/data/`. New/changed tests in `new/tests/scripts/`. Proposed fixes: `kimodules_proposed_fixes.diff`
(Kirito modules, validated by running patched copies in `fixed/`), `serialize_rethrow.diff` (C++, not compiled).
Generators and oracles (Python) in `probes/`: `gen_z.py`, `zblobs.py`, `craft.py`, `hash_oracle.py`, `jgen.py`,
`json_expect.py`, `b64_expect.py`, `csv_expect.py`, `rgen.py`/`rgen_expect.py`, `tw_expect.py`/`tw314.py`,
`patch.py` (rebuilds `fixed/fx_*.ki` from `orig/*.ki`).

**Warning before landing:** `kimodules_wrong_argument_types.ki` and `itertools_count_cycle_repeat_are_bounded.ki`
must land only together with the fixes. On the current build they grow memory without limit
(`combinations(l, 1.5)` reached 2 GB and `std::bad_alloc` under the 2 GB cap; `count(1.0, 1e-20, 2.0)` took 1.6 GB in
8 s). Uncapped, that is the kind of run that took the WSL machine down.

## (a) Bugs found, worst first

1. **`itertools.combinations` with a non-Integer `r` grows memory without limit.**
   `itertools.combinations([1, 2, 3], 1.5)` → `std::bad_alloc` after reaching 2 GB (uncapped: until OOM). `len(chosen) == r`
   is never true, and the DFS keeps pushing frames. `permutations([1,2,3], 1.5)` silently returns `[]`. Expected:
   a type error. Fix: annotate `r: Integer` (`permutations`: `r: [Integer, None]`).
2. **`itertools.count` can run forever or build any size.** `count(1.0, 1e-20, 2.0)` and `count(1e16, 1.0, 1e16 + 4.0)`
   never advance (`x + step == x`); `count(0, 1, Float("inf"))` never ends; `count(0, 1, 10**8)` builds 10^8 elements.
   `cycle` and `repeat` also have no limit (`cycle(range(1000), 20000)`), unlike `product`/`permutations`/
   `combinations` (10,000,000). Fix (in the diff): a projected-size check `(stop - start) / step > 10M` up front, a
   "step too small to advance" check, `repeat` checks `times`, `cycle` checks after the first pass of a re-iterable
   source and per element otherwise. Test: `itertools_count_cycle_repeat_are_bounded.ki`.
3. **`tabular`: `tocsv` → `readcsv` loses rows of one-column frames.** `DataFrame({"a": [1, None]}).tocsv()` is
   `"a\n1\n"`, and `readcsv` gives 1 row. `DataFrame({"a": [None]})` gives 0 rows. tocsv writes a lone empty field as a
   blank line, and readcsv skips blank lines. A quoted `""` line is also skipped, unlike CPython's csv. Expected
   (CPython `csv.writer` writes `""`, `csv.reader` keeps `['']`): the rows survive. I could not check pandas: it is not
   installed. Fix: `tocsv` builds rows and calls `csv.format`, the one place that already writes a lone empty field as `""`.
   Add `csv.parse(text, skipblank = False)`: with `skipblank`, a truly blank line yields no row but `""` still yields
   `[""]`. `readcsv` uses it and drops its own `[""]`-skipping. Docs need the new parameter. Test:
   `tabular_tocsv_one_column_keeps_empty_rows.ki`. Three existing goldens pin the data loss (see b).
4. **`serialize.loads` / `dump.loads` replace a value thrown by `_setstate_` with `"corrupt dump data: Kirito value
   thrown"`.** The message and type of the user's error are lost (a class-instance exception becomes a String), and an
   intact blob is called corrupt. Cause: `catch (const std::exception& e)` in `dumpfmt::read` and `serial::loads`
   catches `KiritoThrow` (only `KiritoError` is rethrown). Fix: rethrow `KiritoThrow` (covers `KiritoError`), see
   `serialize_rethrow.diff`. Not compiled. Test: `serialize_setstate_error_reaches_caller.ki`, and the corrected
   `probe_serde_truncation.ki`.
5. **`xml.tostring` output is read differently by every conforming parser.** A tab/newline/CR in an attribute value
   is written raw. XML 1.0 §3.3.3 turns it into a space. A CR in text is written raw, and §2.11 turns it into `\n`.
   Measured: 100 of 150 random trees differ when re-read by CPython's ElementTree. Without `\t\n\r` there were 0
   differences, and with `\t\n` but no `\r` the text was always equal. Fix: `_escape` maps `\r`→`&#13;` and
   `_escape_attr` maps `\n`→`&#10;`, `\t`→`&#9;`. Kirito's own parser still round-trips. Test:
   `xml_tostring_keeps_whitespace_for_other_parsers.ki`.
6. **`textwrap.dedent` strips CR, form feed (and other non-space/tab white space) as margin.** `dedent("\rb")` →
   `"b"` (expected `"\rb"`). `dedent("\fx\n\fy")` → `"x\ny"`. The code comment says "Match CPython exactly", but
   CPython (3.12 and 3.14) builds the margin from spaces and tabs only. Differential: 135 of 300 random texts differ
   from CPython 3.14's algorithm (`probes/tw314.py`, copied from CPython). Wrap matched in all 300. Fix: the margin is
   the leading run of `" "`/`"\t"`. Test: `textwrap_random_texts_match_python.ki`.
7. **Wrong-type arguments to Kirito-written modules fail with internal messages, or not at all.** Confirmed the
   known `textwrap.wrap(5)` and `string.levenshtein`-based cases. Found 50+ more, all in
   `kimodules_wrong_argument_types.ki`:
   - Internal messages: `textwrap.*`, `string.capwords`, `string.similarity(5, ..)` ("has no length"),
     `string.closest('a', 'bc')`, `base64.decode(Bytes)` ("can only concatenate String to String, not 'Integer'"),
     `base64.urlsafedecode(5)`, `csv.parse/parserow`, `itertools.islice/permutations` with a String, `heapq.heappush/heappop/
     merge/nlargest`, `bisect.insort('abc', ..)`, `Enum([1, 1])` and `Enum.get(5)` (concat error instead of the
     enum message), `Counter.mostcommon('x')`, `deque['a']`, `functools.partial(f, 5)`, `arg.Parser(5).usage()`,
     `option(.., help=5)`, `parse([5])`, `semver.parse/compare(5)` ("has no attribute 'strip'").
   - Silently accepted: `csv.formatrow("abc")` → `a,b,c`, `csv.format(["ab"])` → `a,b`, `base64.encode({0: 1})` →
     `AQ==`, `islice(.., step=1.5)`, `arg.Parser().positional(5)` and `flag(None)` (Integer/None argument names),
     `textwrap.wrap(text, 0)` (see the decision below).
   Fix: use the runtime annotations the language already checks (`xml.parse(text: String)` already does), e.g.
   `wrap(text: String, width: Integer = 70)`. That gives `argument 'text' must be String, got Integer`. Exceptions:
   - csv rows: only reject String/Bytes explicitly, because rows may be `zip`/`map` iterators.
   - Callables (`pred`, `key`, `func`): no annotation, because a class is a valid callable (semver passes a class as
     `key`).
   - enum: `String(name)` in its two messages.
   - arg: `_checkname` requires a String.
   All changes are in the diff. They pass 128 goldens (see d).
8. **`arg`: duplicate names are accepted and shadow each other silently.** `flag("x").option("x", 1).parse(["--x",
   "5"])` → `{'x': True, 'rest': ['5']}`. A positional and an option with the same name: the positional overwrites.
   Fix: `_checkunique`, which throws `arg: the name 'x' is declared twice`. Test: `arg_duplicate_names_throw.ki`.
   Docs should say so.
9. **gzip accepts reserved FLG bits** (`0xE0`). RFC 1952 §2.3.1.2 says a decoder *must* reject them, and CPython's
   zlib does ("unknown header flags set"). CPython's `gzip` module accepts them. Low severity. Not in a test (decision).
10. Low / cosmetic:
    - `zlib: zlib checksum mismatch`, `zlib: zlib preset dictionary ...`, `zlib: invalid zlib window size`: the
      module prefix is doubled.
    - `semver.parse("99999999999999999999.0.0")` → `cannot convert String to Integer: '…'`, not an
      `invalid version '…'` message.
    - `serialize.loads(text + "\n")` → `corrupt serialized data: trailing characters in number '0⏎'`, but trailing
      spaces are accepted. A file that gained a final newline fails, with a raw newline inside the quotes.
    - `gzip: truncated FEXTRA` (`stdlib_gzip.hpp:61`) is **unreachable**: every member has at least 18 bytes, so 2
      bytes always follow the fixed header. Dead check.
    - Float formatting of subnormals is not shortest: `json.stringify(5e-324)` is `4.94065645841247e-324`, and
      `(1e-310).repr()` is `9.99999999999997e-311`. It round-trips, so this is correct but differs from CPython's
      `5e-324`. It is in the number formatter, not json (a note for the `num` reviewer).
    - The zlib compressor uses fixed Huffman coding only, as designed: incompressible data grows about 5.4% (70000 →
      73791 bytes, zlib 70031), and 300000×'a' gives 1899 bytes against zlib's 314. Not a correctness bug.

No disagreement with CPython was found in:
- hashing: md5/sha1/sha256/sha384/sha512/crc32/adler32 at every block boundary, crc64 against a reference
  implementation, HMAC with keys of 0–200 bytes, PBKDF2 with dklen not a multiple of the digest size.
- json: 300 random values, the text byte-identical to `json.dumps(ensure_ascii=False)` apart from subnormals, and
  CPython's ASCII-escaped and indented output parsed.
- base64.
- csv writing and reading: 300 random tables with CR, LF, quotes and empty fields.
- regex: 400 random patterns, with search spans and groups, findall, sub and split. The 2 differences are CPython
  3.12's `\B` on empty input, which CPython 3.14, RE2 and PCRE match as Kirito does.
- zlib/gzip decoding of CPython streams: every block type, Z_FIXED, Huffman-only, stored blocks, a 32700-byte
  distance, wbits=9, sync/full flush, raw deflate, gzip with FEXTRA/FNAME/FCOMMENT/FHCRC and three members.
- Kirito's own compressed output, decoded by CPython.
- serialize/dump: all 412/343 proper prefixes are rejected, and about 2600 byte/char flips give a clean error or a
  value, never a crash.

## (b) Wrong or useless existing assertions (fixed copies in `new/tests/scripts/`)

- `audit_tabular.ki:414`, `r4_kimods_b.ki:693` and `labx_stats_tabular.ki:239-240` pin the data loss of bug 3. The
  last one says "pandas parity", which I could not check, and CPython's csv contradicts it. Fixed copies assert the
  rows survive.
- `probe_serde_truncation.ki`:
  - `assert goodEnds + cleanFails == n` is true for any outcome.
  - `cleanFails > n / 2` is far too weak: the measured count is n of n.
  - Two `assert True` lines check nothing.
  - The header checks only ask *that* something threw.
  - "_setstate_ that throws surfaces" passed although the message was lost (bug 4).
  - The cycle checks compare tags, not identity.
  The copy asserts every prefix is rejected for both codecs, checks the messages, and uses `id(...)` for the cycles.
- `verify_textwrap.ki:33-35`, `labx_textmods.ki:77-78` and `cov_string_regex.ki:125-128` pin `wrap(text, 0)` /
  negative width as "one word per line". That breaks the documented contract "lines of at most width characters", and
  CPython raises. This one is a **maintainer decision**: audit A24-7 recorded it only as "pin current behavior". The
  copies expect an error, matching the proposed `width < 1` check.
- `verify_base64.ki`: the comment "standard '/'+'+' are invalid in the url-safe decoder path" is wrong: the
  url-safe decoder takes both alphabets (documented). The copy fixes the comment and asserts it.
- `spec_csv_roundtrip_fuzz.ki` is only self-consistent, and never has CR or empty fields. `csv_random_rows_match_python.ki`
  adds both and checks the text against CPython.

## (c) Public functions: success / failure / edges

| Function(s) | success | failure | edges |
|---|---|---|---|
| hash md5/sha*/crc32/adler32/crc64 | checked (RFC vectors) | checked | weak → `hash_block_boundaries_match_python` (all boundaries, String UTF-8 incl. NUL/astral) |
| hash.hmac / pbkdf2 / comparedigest | checked | checked (msgs) | weak (long keys, odd dklen) → same new test |
| zlib compress/decompress/deflate/inflate, gzip | checked (round trip) | weak: 4 messages never checked → `inflate_corrupt_stream_messages` | gap (foreign streams) → `zlib_gzip_decode_streams_from_python` |
| json parse/stringify | checked | checked | weak (random/astral/limits) → `json_random_roundtrip_matches_python` |
| base64 encode/decode/urlsafe* | checked | checked; type errors gap → `kimodules_wrong_argument_types` | weak → `base64_random_bytes_match_python` |
| csv parse/parserow/format/formatrow | checked | gap (String row silently split) → types test | weak (CR, empty fields) → `csv_random_rows_match_python` |
| regex compile/search/…/split | checked (re_tests corpus) | 2 messages never checked → `regex_escape_and_group_errors` | weak (random differential) → `regex_random_patterns_match_python` |
| serialize/dump dumps/loads | checked (random graphs) | weak (tautologies; `_setstate_` error lost) → copy + `serialize_setstate_error_reaches_caller`, `serialize_trailing_data_after_root` | checked (truncation/flip fuzz verified by probe) |
| xml parse/tostring/Element | checked | n/a (lenient by design) | gap (interop) → `xml_tostring_keeps_whitespace_for_other_parsers` |
| textwrap wrap/fill/indent/dedent | checked | gap (types, width<1) | weak (dedent margin) → `textwrap_random_texts_match_python` |
| string capwords/similarity/closest/fuzzymatch | checked | gap (types) → types test | checked (empty, astral) by probe only |
| itertools (all) | checked | weak (negative r only) → types test | gap (float r, huge/never-ending count/cycle/repeat) → `itertools_count_cycle_repeat_are_bounded` |
| functools reduce/partial/cache | checked | gap (`partial(f, 5)`) → types test | checked |
| collections deque/Counter/defaultdict | checked (deque fuzz) | gap (index/mostcommon types) → types test | checked |
| heapq, bisect | checked | gap (types) → types test | checked (ties) |
| enum | checked | weak (non-String names give a wrong message) → types test | checked |
| arg Parser | checked | gap (duplicate names, non-String names/args) → `arg_duplicate_names_throw`, types test | checked (`--`, `-5`, `=`) |
| semver | checked (spec order, ranges, verified by probe against node-semver rules) | gap (non-String) → types test | weak (huge numbers message) |
| copy copy/deepcopy | checked | checked | checked (cycles, sharing) |
| tee | checked | checked | not reviewed in depth |
| tabular (Series/DataFrame/readcsv/merge/…) | checked (10+ goldens) | weak (`readcsv(5)` internal message) | gap (one-column CSV round trip) → `tabular_tocsv_one_column_keeps_empty_rows` |

## (d) Paths left untested, and why

- The C++ fix for bug 4 is not compiled (compiling is forbidden here). `serialize_setstate_error_reaches_caller.ki` and
  the copy of `probe_serde_truncation.ki` fail until it lands.
- Validation of the Kirito fixes: patched copies loaded as local modules (`fx_<name>`), plus 128 goldens rerun against
  them. The only differences are:
  - the six pinned files from (b), whose corrected copies pass with the fixes;
  - four tabular goldens (`r7/r8/r9_tabular`, `verify_tabular`), which check `type(x) == "Series"` or inspect output.
    A local module's class names are qualified (`fx_tabular:Series`), so these are harness artifacts, not
    regressions; re-run them after the real patch.
- tabular beyond CSV I/O (groupby, merge, describe, astype), tee, and the GroupBy / astype / agg / merge messages in
  gaps.txt: not reviewed (time).
- Decompression bomb limits (256 MiB) and the 2 GiB deflate input limit: they need more than 2 GB to reach in a test.
- `gzip: truncated FEXTRA` is unreachable (see a.10). `pbkdf2: iterations must be >= 1` is UNREACHABLE as gaps.txt
  says: the argument check runs first.
- All new tests are platform-neutral (no files, no OS text, integers below 2^63, an LCG instead of `random`).
- Every new test ran normally, with `--no-inline` and with `--gc-threshold 1`. The slowest was 0.86 s, after
  shrinking the zlib test. The tests that pass on the current build: base64, csv, hash, inflate, json, regex×2,
  serialize_trailing, verify_base64 and zlib.
