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
