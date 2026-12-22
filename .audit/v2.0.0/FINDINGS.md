# v2.0.0: findings

Every status was checked by running the reproducer or the test on the current interpreter, unless it says
otherwise. A test is a program in `tests/scripts` or `tests/errors`, or a C++ test in `tests/unit`.

## A1 — parallel, C++ API, platform layers, tests

| Id | Sev | Finding | Status |
|---|---|---|---|
| A1 | HIGH | a value that prints itself is not kept alive while `_str_` runs | fixed (tests gc_uncaught_value_rooted, gc_worker_thrown_value_rooted) |
| A2 | HIGH | a worker's result is not kept alive while it is serialized | fixed (tests gc_worker_result_rooted, test_cpp_surface) |
| A3 | HIGH | serialization reads a List that `_getstate_` changes | fixed (test serialize_getstate_mutates_container) |
| A4 | HIGH | workers that start processes at the same time deadlock | fixed (test sys_createprocess_concurrent) |
| A5 | HIGH | connect with a descriptor of 1024 or more aborts | fixed (test socket_connect_with_many_open_files) |
| A6 | HIGH | deep recursion in a worker crashes where threads get a small stack | fixed (test parallel_worker_deep_recursion_stack) |
| A7 | MED | a huge or infinite timeout ends at once | fixed (test parallel_timeout_huge) |
| A8 | MED | a Barrier reset twice releases a waiter as if all had arrived | fixed (tests parallel_barrier_reset_twice, parallel_barrier_abort) |
| A9 | MED | a worker is told that it holds a Lock it never took | fixed (test parallel_lock_owner_is_worker) |
| A10 | MED | a class of an imported module loses its module in a worker | fixed (test parallel_class_identity) |
| A11 | MED | spawn runs another function if the file was edited | fixed (test parallel_spawn_edited_file) |
| A12 | MED | tasks that are never joined keep their threads | fixed (test parallel_unjoined_tasks_release_threads) |
| A13 | MED | a subprocess timeout ignores background children | fixed (test subprocess_timeout_and_environment) |
| A14 | MED | C++: wrappers cannot be passed to List, Set and Dict | fixed (test test_cpp_surface) |
| A15 | MED | C++: `List::contains` reads freed memory | fixed (test test_cpp_surface) |
| A16 | MED | Windows: a refused connect waits for the whole timeout | fixed (the test suite runs under Wine) |
| A17 | MED | Windows: files with non-ASCII names cannot be opened | fixed (test files_with_unicode_names) |
| A18 | LOW | a Semaphore overflows at the largest count | fixed (test parallel_semaphore_permit_limit) |
| A19 | LOW | a failed process start leaks descriptors | fixed (test sys_createprocess_fd_exhaustion) |
| A20 | LOW | very small and very large time limits | fixed (tests socket_extreme_time_limits, parallel_timeout_huge) |
| A21 | LOW | C++: an unsigned number above 2^63-1 becomes negative | postponed by decision: documented as it is |
| A22 | LOW | primitives live until the end of the program | by design (an id may be in a blob; documented) |
| A23 | LOW | a Queue loaded from another run's dump is an unrelated one | fixed (test parallel_reference_from_another_run) |
| A24 | LOW | two untrue statements about deadlocks and abort | fixed (text only) |
| A25 | LOW | children inherit open files and sockets | fixed (test subprocess_timeout_and_environment) |
| T1 | MED | the TLS test passes without testing | fixed |
| T2 | MED | checks of the HTTP abuse test cannot fail | fixed |
| T3 | MED | the bytecode check ignores exit codes | fixed |
| T4 | LOW | 256 failures count as success in four scripts | fixed |
| T5 | LOW | new error tests are not registered | fixed |
| T6 | LOW | the gate summary shows the result of an earlier run | fixed |
| T7 | MED | no `parallel` program ran with a collection at every allocation | fixed (17 programs do) |
| T8 | LOW | assertions that are always true | fixed |
| T9 | LOW | smaller defects of the test runners | fixed |

## A2 — front end, compiler, inliner, VM

| Id | Sev | Finding | Status |
|---|---|---|---|
| C0 | HIGH | `return` overridden in `finally` corrupts an outer loop | fixed (test spec_return_in_inner_loop_overridden_by_finally) |
| C1 | HIGH | a default that inlines a lambda shifts captured parameters | fixed (test spec_default_with_inlined_lambda_keeps_captures) |
| C2 | HIGH | a helper rebound by a function is inlined with its old body | fixed (test spec_inline_helper_rebound_by_function) |
| C3 | HIGH | a helper of a block that did not run is inlined after it | fixed (tests spec_inline_helper_declared_conditionally, inlinefn_called_after_its_block) |
| C4 | MED | inlined code grows exponentially | fixed (tests spec_inline_code_growth_is_bounded, inlinefn_code_size) |
| C5 | MED | InlineFunction accepts a positional after a keyword argument | fixed (test inlinefn_positional_after_keyword) |
| C6 | MED | an error in a default names the wrong file | fixed (test default_error_names_its_module) |
| C7 | MED | an inlined call at module level costs O(names) | fixed (no test: timing) |
| C8 | LOW | inlining adds hidden members to classes | fixed (test spec_class_has_no_inliner_bindings) |
| C9 | LOW | false warnings | fixed (test_warnings) |
| C10 | LOW | the duplicate key warning takes quadratic time | fixed (no test: timing) |
| C11 | LOW | `ki DIRECTORY` succeeds | fixed (test spec_run_a_directory_fails) |
| C12 | LOW | importing a deeply nested module at deep recursion overflows the stack | fixed (no test: depends on the stack size) |

## A3 — garbage collector, containers, iterators

| Id | Sev | Finding | Status |
|---|---|---|---|
| H1 | HIGH | popitem/pop then insert loses entries or hangs | fixed (test spec_popitem_then_insert_keeps_entries) |
| H2 | HIGH | `xs[5:2] = []` duplicates elements | fixed (test spec_slice_assign_start_after_stop) |
| H3 | HIGH | slice assignment whose source resizes the List writes out of bounds | fixed (test spec_slice_assign_values_resize_target) |
| H4 | HIGH | sort with an inconsistent `_lt_` corrupts memory | fixed (test spec_sort_inconsistent_comparison) |
| H5 | HIGH | `_iter_` that returns a nested lazy iterator fails | fixed (test spec_lazy_iter_returns_nested_combinator) |
| H6 | HIGH | `_iter_` that returns a native object is type confusion | fixed (test spec_iter_returns_native_object) |
| H7 | HIGH | printing a container that `_str_` empties uses freed memory | fixed (test spec_gc_stringify_drops_container, also run with a collection at every allocation) |
| H8 | HIGH | comparing containers that `_eq_`/`_hash_` empties uses freed memory | fixed (test spec_gc_equality_drops_container, same) |
| H9 | HIGH | a deeply nested slice overflows the native stack | fixed (test spec_slice_deep_nesting) |
| M1 | MED | set algebra and Dict.update fail if `_hash_` empties the source | fixed (test spec_gc_set_algebra_drops_elements) |
| M2 | MED | `,` grouping corrupts numbers without a point | fixed (test spec_format_grouping_without_point) |
| M3 | MED | String search with a start position is quadratic in loops | fixed (test string_find_with_start_is_linear) |
| M4 | MED | ordering nested Lists is exponential in depth | fixed (test spec_list_order_deep_nesting) |
| M5 | MED | List(map) and apply slow down more than linearly | fixed (no test) |
| M6 | MED | Dict/Set lookup disagrees with `==` for instances | fixed (test spec_key_lookup_agrees_with_equality) |
| M7 | MED | a stored native method does not keep its receiver alive | fixed (test spec_native_method_outlives_receiver) |
| M8 | MED | unpacking an infinite iterator never returns | fixed (test spec_unpack_infinite_iterator) |
| M9 | MED | round of a large Integer, and divmod of Floats | fixed (tests spec_round_large_integer, spec_float_floor_division_matches_modulo) |
| L1 | LOW | remove drops the wrong element if `_eq_` shifts the List | fixed (test spec_list_remove_found_element) |
| L2 | LOW | a range and an equal List of Floats compare unequal | fixed (test spec_range_equals_like_a_list) |
| L3 | LOW | empty pattern in an empty or inverted window | fixed (test spec_string_empty_window) |
| L4 | LOW | `Integer("0b0b101")` is accepted | fixed (test spec_integer_doubled_prefix) |
| L5 | LOW | `"İ".lower()` gives the dotless i | fixed (test spec_lower_dotted_capital_i) |
| L6 | LOW | format spec `.` without digits counts as precision 0 | fixed (test spec_format_missing_precision) |
| L7 | LOW | items added by the key function during a sort are lost | fixed (test spec_sort_changes_own_list) |
| L8 | LOW | min and max reject `key = None` | fixed (test spec_min_max_key_none) |
| L9 | LOW | pop from the end of an old, long List is slow | fixed (no test) |

## A4 — serialization, compression, regex, files, processes, network

| Id | Sev | Finding | Status |
|---|---|---|---|
| IO-1 | HIGH | regex parser reads past the end of `[a-\` | fixed (test regex_class_range_ends_in_backslash) |
| IO-2 | HIGH | json.stringify crashes if a key's `_str_` changes the container | fixed (test json_key_text_mutates_container) |
| IO-3 | HIGH | serialize and dump crash if `_getstate_` changes the container | fixed (test serialize_getstate_mutates_container) |
| IO-4 | HIGH | connect with a descriptor of 1024 or more aborts | fixed (test socket_connect_with_many_open_files) |
| IO-5 | HIGH | `_setstate_` sees members that are not restored yet | fixed (tests setstate_sees_restored_members, setstate_members_in_cycles) |
| IO-6 | HIGH | the same for a class loaded from a module | fixed (test setstate_of_module_class_sees_state) |
| IO-7 | HIGH | write errors on a full disk are lost | fixed (tests file_write_error_is_reported, lost_output_fails_the_exit) |
| IO-8 | HIGH | a failed serialize.save destroys the old file | fixed (test serialize_save_failure_keeps_file) |
| IO-9 | MED | subprocess timeout is not enforced on background children | fixed (test subprocess_timeout_and_environment; the Windows code was only read) |
| IO-10 | MED | children inherit open files, sockets and pipes | fixed (tests subprocess_timeout_and_environment, sys_createprocess_concurrent; the Windows code was only read) |
| IO-11 | MED | children run with SIGPIPE ignored | fixed (test subprocess_timeout_and_environment) |
| IO-12 | MED | HEAD and 304 responses marked gzip throw | fixed (test http_client_protocol) |
| IO-13 | MED | an interim response is returned as the response | fixed (test http_client_protocol) |
| IO-14 | MED | a URL without a path is parsed wrongly | fixed (test http_client_protocol) |
| IO-15 | MED | method, header and cookie text can change the request | fixed (tests http_client_protocol, http_request_options_are_checked) |
| IO-16 | MED | cookies reach wrong hosts; Max-Age and Secure ignored | fixed (tests http_client_protocol, http_cookies_and_body_headers) |
| IO-17 | MED | redirect targets are resolved wrongly | fixed (test http_client_protocol) |
| IO-18 | MED | the multipart boundary is constant | fixed (test http_multipart_boundary) |
| IO-19 | MED | a malformed chunked body is accepted | fixed (tests http_client_protocol, http_cut_body_is_an_error) |
| IO-20 | MED | settimeout(0) does not remove the limit | fixed (tests socket_timeout_zero_removes_limit, socket_extreme_time_limits) |
| IO-21 | MED | an encrypted PEM asks for a pass phrase on the terminal | fixed (test crypto_bad_input_never_prompts) |
| IO-22 | MED | ecverify throws for a malformed signature | fixed (test crypto_bad_input_never_prompts) |
| IO-23 | MED | urlsplit takes a URL in the query for the URL | fixed (test urlsplit_url_inside_query) |
| IO-24 | MED | regex.compile hangs on nested empty repetitions | fixed (test regex_empty_repeat_compiles_fast) |
| IO-25 | MED | 64-bit numbers are cut to 32 bits in regex and sockets | fixed (tests regex_huge_integers_are_not_truncated, socket_arguments_are_not_cut) |
| IO-26 | LOW | a NUL cuts text passed to the system | fixed (tests nul_in_environment_names_is_rejected, socket_arguments_are_not_cut, time_format_directives) |
| IO-27 | LOW | a failed pipe call leaks descriptors | fixed (test subprocess_timeout_and_environment) |
| IO-28 | LOW | a failed write to standard output is ignored | fixed (test lost_output_fails_the_exit) |
| IO-29 | LOW | white space after a header value stops the decoding | fixed (test http_cut_body_is_an_error) |
| IO-30 | LOW | DateTime.format returns "" for a long result | fixed (test time_format_directives) |
| IO-31 | LOW | inflate accepts streams that zlib rejects | fixed (test inflate_rejects_what_zlib_rejects) |
| IO-32 | LOW | json.stringify writes the same key twice | fixed (test json_keys_with_equal_text) |
| IO-33 | LOW | loading a hostile serialized text is quadratic | fixed (test serialize_deep_blob_loads_fast) |
| IO-34 | LOW | a failed host name check gives the wrong advice | fixed (test spec_net_tls) |
| IO-35 | LOW | regex and strptime limits were undocumented or stated wrongly | by design (the limits stand and are documented now) |

## A5 — standard library in Kirito, examples

| Id | Sev | Finding | Status |
|---|---|---|---|
| K1 | HIGH | tabular mean, median and std wrap for large Integers | fixed (test tabular_mean_of_large_integers_wraps) |
| K2 | HIGH | find with a start is linear per call, so xml.parse is quadratic | fixed (test string_find_with_start_is_linear) |
| K3 | MED | combinations near n hang or throw | fixed (test itertools_combinations_near_n_hangs) |
| K4 | MED | islice takes one element too many | fixed (test itertools_islice_eats_one_element) |
| K5 | MED | a csv row of one empty field is lost | fixed (test csv_single_empty_field_lost) |
| K6 | MED | parsing a long csv cell is quadratic | fixed (test csv_single_empty_field_lost) |
| K7 | MED | semver cannot compare long numeric prereleases | fixed (test semver_range_forms_match_nothing) |
| K8 | MED | semver ranges that match nothing or accept garbage | fixed (tests semver_range_forms_match_nothing, semver_branch_names_are_not_ranges) |
| K9 | MED | semver sort is quadratic | fixed (test semver_range_forms_match_nothing) |
| K10 | MED | Tee hides flush errors | fixed (test tee_hides_flush_failure) |
| K11 | MED | File.flush hides write errors | fixed (test file_write_error_is_reported) |
| K12 | MED | frames without columns throw | fixed (tests tabular_frame_without_columns, kimodules_edge_arguments) |
| K13 | MED | assigning a column to an empty selection makes a broken frame | fixed (test tabular_frame_without_columns) |
| K14 | MED | readcsv loses digits of long numbers | fixed (test tabular_readcsv_long_number_keeps_digits) |
| K15 | LOW | readcsv fails on a blank line before the header | fixed (test tabular_readcsv_long_number_keeps_digits) |
| K16 | LOW | a mask that contains None throws | fixed (test tabular_frame_without_columns) |
| K17 | MED | a stray `&` keeps the next xml entity undecoded | fixed (test xml_stray_ampersand_hides_entity) |
| K18 | LOW | empty deque, Counter and defaultdict are true | fixed (test collections_empty_is_falsy) |
| K19 | LOW | nsmallest and nlargest order ties unlike sorted | fixed (test heapq_ties_out_of_order) |
| K20 | LOW | variance of large Integers is 0 | fixed (test statistics_variance_of_large_integers_is_zero) |
| K21 | LOW | nine small defects in itertools, tabular, statistics and arg | fixed (tests kimodules_edge_arguments, statistics_mean_near_largest_float); `head(-1)` is by design |
| K22 | LOW | untrue comments in the library and the audit archive | fixed (no test: text only) |
| E1 | HIGH | sqldb: a request with a wrong type stops the server | fixed (test test_client.py of sqldb and sqldb_kwargs) |
| E2 | HIGH | sqldb: connection resets stop all workers | fixed (test test_client.py of sqldb and sqldb_kwargs) |
| E3 | MED | servers store and echo UTF-8 as Latin-1 | fixed (test test_client.py of sqldb, webserver and their twins) |
| E4 | MED | kgrad: operators between two tensors throw | fixed (test kgrad/test_extra.ki) |
| E5 | MED | kgrad: a second backward gives a wrong gradient | fixed (test kgrad/test_extra.ki) |
| E6 | MED | kgrad: PCA misses the axis of anti-correlated columns | fixed (test kgrad/test_extra.ki) |
| E7 | LOW | kgrad: no_grad keeps the graph | fixed (test kgrad/test_extra.ki) |
| E8 | LOW | kgrad: a checkpoint of the wrong shape is accepted | fixed (test kgrad/test_extra.ki) |
| E9 | MED | linsolve uses a rounding rest as a pivot | fixed (test assertion in examples/complex_linsolve.ki) |
| E10 | MED | kirdown loses or changes text | fixed (test kirdown/test_kirdown.ki) |
| E11 | LOW | stats.ki prints a wrong median | fixed (test assertion in examples/stats.ki) |
| E12 | LOW | small defects in ledger, feedreader, sqldb and webserver | fixed (tests test_ledger.ki, test_feedreader.ki, test_sqldb.ki, test_webserver.ki; `top -1` of ledger has no test) |

## A6 — numbers, random, matrix, tensor

| Id | Sev | Finding | Status |
|---|---|---|---|
| N1 | HIGH | Matrix.apply writes out of bounds if the callback resizes | fixed (test spec_matrix_apply_callback_resizes) |
| N2 | HIGH | tensor.stack over a lazy source fails | fixed (test spec_tensor_stack_lazy_source) |
| N3 | HIGH | Float `//` disagrees with `%` | fixed (test spec_float_floor_division_matches_modulo) |
| N4 | HIGH | overlapping assignment of a tensor to itself corrupts it | fixed (test spec_tensor_assign_overlapping_self) |
| N5 | MED | a huge round count disables the primality test | fixed (test spec_prime_huge_round_count) |
| N6 | MED | inverse of a singular matrix returns garbage | fixed (test spec_inverse_rejects_singular) |
| N7 | MED | norm with an infinite order ignores NaN | fixed (test spec_tensor_norm_keeps_nan) |
| N8 | MED | gradient of `x ** 0` at 0 is NaN | fixed (test spec_tensor_gradient_edge_values) |
| N9 | MED | linspace does not end at `stop` | fixed (test spec_tensor_linspace_ends_at_stop) |
| N10 | MED | round of an Integer goes through Float | fixed (test spec_round_large_integer) |
| N11 | MED | BigInt division beyond the Float range gives NaN | fixed (test spec_bigint_huge_division) |
| N12 | LOW | gradient of a division by a tiny number throws | fixed (test spec_tensor_gradient_edge_values) |
| N13 | LOW | backward through an empty broadcast throws | fixed (test spec_tensor_gradient_edge_values) |
| N14 | LOW | isprime is very slow above 2**63 | fixed (test spec_isprime_above_int64) |
| N15 | LOW | nested use of one nograd object leaves tracking off | fixed (test spec_tensor_nograd_reused) |
| N16 | LOW | Tensor of a List that contains itself runs out of memory | fixed (error test tensor_self_containing_list) |
| N17 | LOW | broadcasting turns -0.0 into 0.0 | fixed (test spec_tensor_broadcast_keeps_negative_zero) |
| N18 | LOW | uniform returns its upper bound or infinity | fixed (test spec_random_uniform_bounds); `a > b` is still accepted |
| N19 | LOW | NaN and overflow at the limits of several functions | fixed (test spec_numeric_nan_and_limits) |
| N20 | LOW | empty tensors with a huge dimension hang | fixed (test spec_size_truncation, which covers creation) |
| N21 | LOW | `a % b` detaches from the gradient graph without a warning | fixed (no test) |
| N22 | LOW | requiresgrad(None), unknown dtype, NaN clip bound, math.prod overflow | fixed (test spec_tensor_arguments_are_not_ignored) |
| N23 | LOW | two untrue sentences in the library reference | fixed (no test: text only) |
| N24 | LOW | an assertion that cannot fail | fixed (test labx_random corrected) |

## A7 — kpm and installers

| Id | Sev | Finding | Status |
|---|---|---|---|
| P-1 | HIGH | the token is sent to hosts that only look like GitHub or GitLab | fixed (test kpm_integration.py) |
| P-2 | HIGH | a redirect carries the GitLab token to another host | fixed (test kpm_integration.py) |
| P-3 | HIGH | a redirect body is installed as a module | fixed (test kpm_integration.py) |
| P-4 | HIGH | a failed or killed install leaves mixed files | fixed (test kpm_integration.py) |
| P-5 | HIGH | update-kpm installs any answer as kpm | fixed (test kpm_integration.py) |
| P-6 | MED | an update keeps modules that the new version dropped | fixed (test kpm_integration.py) |
| P-7 | MED | `update --all` fails for ever after a major change | fixed (test kpm_integration.py) |
| P-8 | MED | a new constraint is not recorded | fixed (test kpm_integration.py) |
| P-9 | MED | a dependency of a rejected version is installed | fixed (test kpm_integration.py) |
| P-10 | MED | resolving a long chain is very slow | fixed (test kpm_integration.py) |
| P-11 | MED | nested module names and collisions are wrong | fixed (test kpm_integration.py) |
| P-12 | MED | the letter case of the host name matters | fixed (test kpm_integration.py) |
| P-13 | MED | the letter case of the repository name matters | fixed (test kpm_integration.py) |
| P-14 | MED | an incomplete install record crashes commands | fixed (test kpm_integration.py) |
| P-15 | MED | unknown arguments are ignored | fixed (test kpm_integration.py) |
| P-16 | MED | a release tag that is no version skips the check | fixed (test kpm_integration.py) |
| P-17 | LOW | terminal escapes from a manifest are printed | fixed (test kpm_integration.py) |
| P-18 | LOW | a bad KPM_TIMEOUT is ignored | fixed (test kpm_integration.py) |
| P-19 | LOW | tags beyond 10,000 are ignored | fixed (test kpm_integration.py) |
| P-20 | LOW | outdated says "up to date" after failed checks | fixed (test kpm_integration.py) |
| P-21 | LOW | special characters in refs and paths are not encoded | fixed (test kpm_integration.py) |
| P-22 | LOW | tracebacks instead of messages | fixed (test kpm_integration.py) |
| P-23 | LOW | Windows: a failed rename leaves no interpreter | fixed (no test; Windows code was only read) |
| P-24 | LOW | a deleted module file still counts as up to date | fixed (test kpm_integration.py) |
| P-25 | LOW | a hand-made package folder is overwritten | fixed (test kpm_integration.py) |
| D-1 | MED | an install may move a package off its pinned version | fixed by decision: kpm asks before it moves a requested version (tests/kpm_integration.py) |
| D-2 | MED | no content hashes, commit pins or lock file | fixed by decision: the record holds the commit and the SHA-256 of each module; no lock file (tests/kpm_integration.py) |
| D-3 | LOW | no lock between kpm processes | by design (installs are atomic; the report recommends to keep it) |
| D-4 | MED | `update-ki --force` also skips the checksum | by design (decision: `--force` skips the checksum; documented) |
| D-5 | MED | kpm comes from `main`, the interpreter from the last release | by design (decision: kpm comes from `main`; documented) |
| D-6 | LOW | checksums prove integrity, not origin | by design (decision: releases are not signed; documented) |
| N-1 | HIGH | a cut response body is returned as a success | fixed (tests http_cut_body_is_an_error, spec_net_tls) |
| N-2 | HIGH | File.flush and File.close ignore write errors | fixed (test file_write_error_is_reported) |
| N-3 | MED | branch names count as version ranges | fixed (tests semver_branch_names_are_not_ranges, kpm_integration.py) |
| N-4 | LOW | the URL fragment is sent to the server | fixed (test http_client_protocol) |
| I-1 | HIGH | the installers do not check the checksums | fixed (test install_integration.py; install.ps1 was only read) |
| I-2 | HIGH | a failed download destroys a working interpreter | fixed (test install_integration.py; install.ps1 was only read) |
| I-3 | MED | an unknown `--ref` builds the default branch | fixed (test install_integration.py; install.ps1 was only read) |
| I-4 | MED | a relative or special `--bin-dir` breaks the launcher | fixed (test install_integration.py) |
| I-5 | LOW | an option without a value gives an obscure error | fixed (test install_integration.py) |
| I-6 | LOW | the launcher comment names a wrong attribute | fixed (no test: text only) |

## A8 — test review: do the tests exercise every path and check the result?

Six reviewers read the tests of one area each, against the docs and an independent oracle (CPython, glibc, RFC
vectors, Python models), and wrote the missing tests; the reports are in `scan/A8_*.md`. Where a finding needed a
behaviour decision, the maintainer took it (2026-12-20/21); "by decision" names it.

| Id | Sev | Finding | Status |
|---|---|---|---|
| C1 | MED | a String literal may hold bytes that are not UTF-8 | fixed: source must be UTF-8 (tests string_literal_invalid_utf8_byte, string_literal_overlong_and_surrogate_bytes) |
| C2 | MED | an uncaught value whose `_str_` fails loses the whole report | fixed (test uncaught_value_whose_str_throws_keeps_location) |
| C3 | LOW | too many arguments to a special method count `self` | fixed (test special_method_arity_errors_do_not_count_self) |
| C4 | MED | the recursion limit in practice was about 1,830, not the documented 3,000 | fixed by decision: 1000 calls, 350 under a sanitizer (test recursion_limit_is_1000) |
| C5 | MED | `catch "X"` / `isinstance(x, "X")` with an unknown type name never matches, silently | fixed by decision: it throws (tests isinstance_unknown_type_name, r9_builtins_err) |
| C6 | LOW | positional-after-keyword at run time is reported as a thrown value | fixed by decision: a compile error for every call (test positional_after_keyword_call) |
| C7 | LOW | diagnostics: inlined-call traceback, inline depth-limit site, `Super` naming, `None < 1`, glued number literals, "1 values", duplicate switch value, exit-code table | fixed (tests cli_options_and_exit_codes, inlined_call_traceback_lists_each_call, inlinefn_depth_limit_nine_levels, number_literal_*, switch_duplicate_case_names_value, unit_super) |
| C8 | MED | the current directory was searched before the script's own directory | fixed by decision: standard library, script directory, current directory, `--lib`, `KIRITO_PATH`, kpm (test import_search_order) |
| T1 | MED | built-in methods drop extra positional arguments | fixed (tests builtin_methods_reject_extra_positional_arguments, native_methods_reject_surplus_arguments, io_methods_reject_surplus_arguments) |
| T2 | MED | `Dict(d)` of a Dict splits its keys | fixed by decision: it copies (test dict_of_a_dict_does_not_split_its_keys) |
| T3 | LOW | `String.format` accepts a lone `}` | fixed by decision; mixing `{}` and `{N}` stays allowed (test silently_ignored_arguments_are_rejected) |
| T4 | LOW | `min`/`max` ignore `default` when it cannot apply | fixed by decision (test silently_ignored_arguments_are_rejected) |
| T5 | LOW | `Bytes(x, encoding)` ignores the encoding unless x is a String | fixed by decision (test silently_ignored_arguments_are_rejected) |
| T6 | LOW | `.compare` accepts negative tolerances | fixed by decision (test silently_ignored_arguments_are_rejected) |
| T7 | LOW | `format()` drops `#` for f/e/g/% | fixed by decision: it throws (tests format_spec_reference, silently_ignored_arguments_are_rejected) |
| T8 | LOW | zero padding with `,` leaves the zeros ungrouped | fixed (test format_zero_padding_groups_the_zeros) |
| T9 | LOW | `range(...)[slice(...)]` throws | fixed (test range_subscript_accepts_a_slice_value) |
| T10 | LOW | a zero Float remainder keeps the dividend's sign | fixed (test float_modulo_zero_result_has_divisor_sign) |
| T11 | LOW | `Float.repr()` is not the shortest for subnormals | fixed (test float_repr_is_the_shortest_round_trip) |
| T12 | — | decisions: `Float("1e400")`, `Float("nan(…)")`, `format` of a Bool, empty Set text, dead diagnostics | by decision: inf; rejected; throws; `Set()` (tests float_from_string_limits, format_bool_rejected, empty_set_prints_set) |
| N1 | MED | BigInt == Float is wrong for every Float of magnitude 2**63 or more | fixed: exact, with equal hashes (tests bigint_equals_integral_float_beyond_int64, bigint_equals_integral_float_seeded) |
| N2 | LOW | BigInt ** negative exponent is not correctly rounded | fixed (tests bigint_negative_power_is_correctly_rounded, bigint_reciprocal_and_ratio_match_fraction) |
| N3 | LOW | variance family gives NaN or inf where the result is finite | fixed (tests statistics_variance_beyond_largest_float_is_inf, statistics_variance_scales_huge_values) |
| N4 | LOW | `tensor.einsum` takes any character as a label | fixed (tests tensor_einsum_rejects_non_letter_labels, tensor_einsum_subscript_messages) |
| N5 | LOW | `tensor.searchsorted` does not check that its input is sorted | by decision: documented requirement, no check |
| N6 | LOW | Float `%` zero remainder sign | fixed (see T10) |
| N7 | LOW | BigInt(0) / negative gives 0.0 | fixed (test bigint_zero_divided_by_negative_is_negative_zero) |
| N8 | LOW | Complex whole-number powers are inexact | fixed (test complex_whole_power_up_to_100_multiplies) |
| N9 | LOW | size-1 tensor as a region scalar, `lgamma(-inf)`, Matrix messages, `linspace(0, nan)`, read-only attribute message | fixed by decision / fixed (tests tensor_region_assignment_needs_exact_shape, math_lgamma_of_minus_infinity_is_inf, matrix_constructor_rejects_non_nested_list, tensor_linspace_keeps_start_with_nan_stop, read_only_attribute_messages); `norm()` overflow noted, as NumPy |
| N10 | LOW | BigInt equals a Bool | fixed (test bigint_never_equals_a_bool) |
| D1 | MED | `itertools.combinations` with a non-Integer `r` grows memory without limit | fixed (tests itertools_count_cycle_repeat_are_bounded, verify_itertools) |
| D2 | MED | `itertools.count`/`cycle`/`repeat` run forever or build any size | fixed: bounded at 10,000,000 (test itertools_count_cycle_repeat_are_bounded) |
| D3 | MED | `tabular` one-column CSV loses rows | fixed (test tabular_tocsv_one_column_keeps_empty_rows) |
| D4 | MED | `serialize`/`dump.loads` replace a value thrown by `_setstate_` | fixed (test serialize_setstate_error_reaches_caller) |
| D5 | LOW | `xml.tostring` output is read differently by other parsers | fixed (test xml_tostring_keeps_whitespace_for_other_parsers) |
| D6 | LOW | `textwrap.dedent` takes CR and form feed for margin | fixed (test verify_textwrap) |
| D7 | LOW | wrong-type arguments to Kirito-written modules fail with internal messages | fixed by decision: runtime annotations on the public functions (tests textwrap_random_texts_match_python, csv_random_rows_match_python) |
| D8 | LOW | `arg` accepts duplicate names | fixed by decision (test arg_duplicate_names_throw) |
| D9 | LOW | gzip accepts reserved FLG bits | fixed by decision (test gzip_rejects_reserved_header_flags) |
| S1 | HIGH | `Response.header()` reads a non-String key as a String (undefined behaviour) | fixed (test http_response_header_with_non_string_keys) |
| S2 | MED | methods ignore surplus positional arguments (`BytesIO.truncate(2)` emptied the buffer) | fixed (see T1) |
| S3 | LOW | `getaddrinfo` does not check the port and labels raw sockets "stream" | fixed (test path_and_sys_inputs_are_checked) |
| S4 | LOW | `path.chmod` masks the mode | fixed (test path_and_sys_inputs_are_checked) |
| S5 | LOW | HEAD after a 303 continues as GET | fixed (test http_head_after_303_stays_head) |
| S6 | LOW | some Bool parameters accept any value | fixed (tests spec_proc_binary, socket_error_paths_on_loopback) |
| S7 | LOW | `sys.unsetenv` ignores failure | fixed (test path_and_sys_inputs_are_checked) |
| S8 | LOW | a CR/LF in a multipart field name is reported as in the filename | fixed (test multipart_field_name_crlf_error_names_field) |
| S9 | LOW | `path.join` lets a NUL through | fixed (test path_and_sys_inputs_are_checked) |
| S10 | LOW | an absolute redirect keeps its dot segments | fixed (tests http_redirect_absolute_location_dot_segments, http_redirect_rfc3986_examples) |
| S11 | LOW | diagnostics without the path or the reason, misleading socket messages, names with underscores | fixed; renames by decision (`istls`, `notbefore`, `notafter`, `existok`, `missingok`, `serverhostname`) (test path_errors_name_the_path) |
| S12 | LOW | `BytesIO.read(None)` vs `File.read(None)`, `BytesIO(Bytes)` refused | open: behaviour choice, not taken in this round |
| I1 | MED | the error suite passes when the interpreter crashes after the right message | fixed: exit code must be 1 (run_ki_error.cmake, test_release.sh) |
| I2 | LOW | two runners do not see a lost or extra final newline | fixed (bytecode_stability.sh, test_release.sh) |
| I3 | MED | `test_selfhost.sh` counts any exit 0 as a pass | fixed: requires the `PASS NAME` line |
| I4 | LOW | runners without a per-program timeout | fixed (`KI_TIMEOUT`; CTest TIMEOUT 60 for error cases) |
| I5 | LOW | `bytecode_stability.sh` passes with no fixtures | fixed |
| I6 | MED | exit status is the only check of the docs runner | fixed: 445 documented `# =>` outputs are compared |
| I7 | MED | `with lock:` ignores a failed release | fixed (test parallel_lock_with_exit_reports_unheld_release) |
| I8 | MED | native bound methods ignore extra positional arguments | fixed (see T1) |
| I9 | LOW | a worker's parse error has no file and line | fixed (test parallel_spawn_source_changed_or_gone) |
| I10 | LOW | hand-written CMake name lists skip silently | fixed: `kirito_require_goldens` fails the configure |
| I11 | LOW | `test_net_tls` passes as an empty program without TLS | fixed: skip code 77 |
| I12 | LOW | fuzzers: return 1, `KiritoThrow` taken for a bug, wrong path comment | fixed |
| I13 | LOW | vacuous C++ assertions (`CHECK_THROWS` on anything, timeouts that pass when ignored, …) and kpm integration checks that a kpm doing nothing passes | fixed with `CHECK_THROWS_MSG`, the listed corrections, and evidence before every negative kpm check |
| I14 | LOW | C++ unit tests that only run Kirito code | fixed: 14 converted to goldens, every assertion kept |
| I15 | MED | golden variants that run at the same time shared fixed temporary file names (`unit_dump` failed a release gate) | fixed: each CTest run has its own `TMPDIR`; ten goldens that hard-coded `/tmp` use `path.gettempdir()` |
| I16 | LOW | the CMake runner cannot compare an output that holds a NUL byte (two reference goldens) | fixed: those values are printed inside a List |
| I17 | LOW | `asan32` ran out of 32-bit address space on one golden (ASan quarantine of 256 MB) | fixed: `asan32` uses a 64 MB quarantine (post_work_check.sh) |
| I18 | LOW | two slow goldens in the GC soak list took 200 s and more at threshold 1 | fixed: removed, with the reason in tests/CMakeLists.txt |
| L1 | MED | Integer `//`, `%`, `==`, `!=` took the general path: `collatz` and `gcd_loop` ran slower than in 1.17.1 | fixed: in the VM fast path, measured with no workload slower (test integer_division_fast_path_agrees_with_python) |
| L2 | LOW | a Matrix product past the element cap was computed first, and far past it named the tensor engine | fixed (test matrix_product_past_the_element_cap) |
| L3 | MED | the self-hosted interpreter passed `format`, f-string specs, `round`, `reversed` and four `path` functions through to the native implementation | fixed: reimplemented in Kirito (tests format_float_digits_match_python, format_spec_edges_and_round_errors). What still uses the host, by necessity: lazy `map`/`filter`/`zip`/`enumerate` objects and `range` (the language has no way to pull one element from an arbitrary iterable), operators on plain values, `Float.repr`, `Bytes.hex`, the bit pattern of a Float; listed in the self-host README |
| L5 | LOW | native `round(x, ndigits)` computed in long double through the C library: occasionally one ulp off with glibc, another method with the Microsoft runtime | fixed: the exact decimal rounding with bigint arithmetic on every platform (test round_ndigits_is_the_exact_decimal_rounding, against an exact Fraction model) |
| L6 | LOW | the self-host reports an error raised by a `for` loop's iterable at the enclosing function's line, not the loop's | fixed (test for_loop_over_non_iterable_reports_the_loop_line) |
| L4 | MED | Windows release binaries under Wine: `round(0.49999999999999994)` (MinGW's x64 `round`), `getaddrinfo` returning nothing, `tell()` in append mode, an empty environment value read as unset, `sys.shell` quoting for `cmd.exe`, `remove` of a path below a file; test bugs (open files removed, Windows paths spliced into source) | fixed (tests round_of_the_largest_double_below_one_half_is_zero, getaddrinfo_without_a_type_lists_stream_and_dgram, file_opened_for_append_starts_at_its_end, setenv_with_an_empty_value_keeps_the_variable, shell_runs_a_command_with_quotes_as_written); transcendental functions of MinGW's math library differ at extremes: kept by maintainer decision, documented, and those golden cases are marked |
| R1 | LOW | review 2, core and numbers: `slice.indices` arity, not-iterable messages naming the caller, `format` fill and type order, operator-error wording, bad literals reported whole, `(-2) ** 64`, f-string error columns | fixed (commit 3c3e501, tests named in it) |
| R2 | LOW | review 2, test infrastructure: traceback goldens only ran inlined, Windows temp variables, missing timeouts, a lax docs checker, `test_release.sh` exclusion lists, examples not checked by output | fixed (commit 229b55c) |
| R3 | MED | review 2, sys and path: `rmtree` below a file, `getenv` of a name with `=`, the hash seed read twice and unvalidated, `getcwd` of a removed directory, `gettempdir` taking a missing directory | fixed; `gettempdir` takes the first existing of TMPDIR/TMP/TEMP/default or throws, by decision (commit 57b8e42) |
| M1 | — | language tests written as C++ snippets (27 files) | moved to `.ki` goldens, every assertion kept or a named duplicate (commits ebbf7fc, 2c736ee); reviewed by two reviewers (`scan/A8_*`); C++ tests now cover only the embedding API and VM internals |
| M2 | HIGH | `"x".ljust(-2**63)` (and `rjust`/`center`/`zfill`) overflowed int64, undefined behaviour | fixed by decision: a negative width throws (test padding_with_the_most_negative_width) |
| M3 | LOW | `json.dumps` accepted 1001 levels that `parse`, `==`, `<` and `String` refuse | fixed (test depth_limits_agree_at_one_thousand) |
| M4 | LOW | `replace`/`join` checked the 256 MiB cap after building the result | fixed (test replace_and_join_refuse_results_over_the_cap; peak memory by reading) |
| M5 | MED | socket and HTTP timeouts reported the OS's EAGAIN text, with a wrong remedy on the exceptions page | fixed: `<op> timed out after <t> s` everywhere (tests http_client_against_scripted_server, test_net_tls) |
| M6 | MED | the migration lost Windows TLS coverage (the `.ki` replacement needs python3 and skipped silently) | fixed: in-process OpenSSL C++ test restored; tool-dependent goldens fail when a tool is missing and register only where it exists |
| M7 | LOW | `serialized_graphs_load_in_a_fresh_process`, three child-process goldens and the HTTP abuse server assumed POSIX paths or a free guessed port | fixed (paths passed as arguments, `kichild` shows paths portably, system-chosen ports) |
| M8 | LOW | `--gc-threshold` parsed into `long`: a different range per platform | fixed: `size_t`, one limit and message everywhere |
| M9 | MED | the collector counted objects, not the memory they own: discarded large matrices exhausted memory | fixed (test gc_discarded_large_values_are_reclaimed, C++ cases in test_gc_generational) |
| M10 | LOW | a loaded function was named `__kirito_deser_result__`; a short `\U` escape named `\x`; `Complex(0.0, -0.0)` lost the sign; Bytes in `dump` took 1.5x their size; arity errors miscounted a bound receiver | fixed (tests loaded_function_keeps_its_name, regex_short_hex_escape_names_its_letter, complex_negative_zero_imaginary_prints_its_sign, dump_stores_bytes_as_they_are, bound_function_without_a_self_parameter_counts_the_receiver) |
| M11 | MED | C++ API: Values of two VMs mixed silently, unchecked `AuxRoots` index, empty callables, duplicate parameters, `setGcThreshold(0)`, `addLibPath` twice, an unchecked module factory, `utf8Encode` above U+10FFFF, a second `installStandardLibrary` undoing overrides | fixed; `installStandardLibrary` private by decision (tests test_api_*) |
| M12 | MED | text from files, stdin, processes, HTTP, the environment, directory names and the C++ API could make a String that is not UTF-8, which later operations corrupted | fixed by decision: every String is valid UTF-8, checked where outside bytes enter; text `read(size)` counts characters; standard streams read and write Bytes; zlib/gzip return Bytes (tests *_refuse_invalid_utf8, text_read_size_counts_characters, stdin_readbytes_and_character_reads) |
| M13 | MED | Windows read environment values through the ANSI code page | fixed: wide APIs, one UTF-8/UTF-16 pair (tests non_ascii_*, other_programs_see_non_ascii_names_and_values) |
| M14 | LOW | BigInt text in power-of-two bases and `2 ** n` were quadratic | fixed: linear (test bigint_text_in_power_of_two_bases_is_linear); decimal conversion stays quadratic, documented |
| M15 | LOW | `dump` wrote lengths as 32 bits unchecked (silent truncation past 4 GiB) | fixed: checked; untestable within memory limits |
| M16 | LOW | the self-hosted `einsum` materialised one value per iteration point (several GB); its Matrix product checked the tensor cap first | fixed (commits 1f9033e, 189762b) |
| M17 | — | three golden sections beyond the self-host's depth or time budget | split into their own goldens, excluded from the self-host by decision (DEPTH, SCALE) |
| M18 | MED | on Windows, `Socket.accept()` ignored the socket's timeout and waited forever (Windows applies `SO_RCVTIMEO` to receives only); found by the release-binary run under Wine | fixed: a listening socket with a timeout waits for a connection up to the limit on every system (tests socket_timeouts_say_timed_out_after_the_limit, socket_error_paths_on_loopback) |
| D10 | HIGH | docs ↔ implementation audit (four slices, reports `scan/A8_docs_audit_{lang,stdlib1,stdlib2,cppapi}.md`): a module attribute holding private state could be reassigned and then cast unchecked: `regex._cache = 5` crashed `ki` | fixed: native module state no Kirito code can reach (test native_module_state_survives_reassigned_members) |
| D11 | — | docs ↔ implementation audit: about 60 doc corrections, behaviour that missed earlier decisions (tolerances, surplus arguments, annotations), and decisions taken 2026-12-22 (renames, `format` unused arguments, `_getstate_`-only classes, `installBuiltins` private, depth setters, `arg` help, JSON indent, `bits` keyword) | fixed (commits 6acb8eb, 4668b0a, fdc14f0 and the rename commit; tests named in them, renamed_names_are_gone) |

A coverage cross-check (`tools/scripts/coverage.sh`, new in this round) then listed the interpreter lines no golden or
error case executed. Each has a test or a recorded reason in [`scan/A8_coverage_record.md`](scan/A8_coverage_record.md);
it also found that `sys.exit` lost the gcov counters (fixed).
