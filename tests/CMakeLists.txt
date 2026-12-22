# One small executable per test file (one behavior-area each), linking the header-only core.
find_package(Threads REQUIRED)

# The shared precompiled header `kirito_pch` is defined in the ROOT CMakeLists so `ki` (main.cpp) can
# reuse it too — every test below REUSE_FROMs that single PCH, so the umbrella header src/kirito.hpp is
# parsed ONCE per build instead of once per TU. -Winvalid-pch (set on each consumer, with the presets'
# -Werror) makes a silently-unusable PCH a hard error rather than a quiet fallback to full reparses.

function(kirito_test name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE kirito Threads::Threads)
    target_compile_options(${name} PRIVATE -Wall -Wextra -Wpedantic -Winvalid-pch)
    target_precompile_headers(${name} REUSE_FROM kirito_pch)
    add_test(NAME ${name} COMMAND ${name})
endfunction()

kirito_test(test_arena unit/test_arena.cpp)
kirito_test(test_lexer unit/test_lexer.cpp)
kirito_test(test_cli_paths unit/test_cli_paths.cpp)
kirito_test(test_indent unit/test_indent.cpp)
kirito_test(test_resolver unit/test_resolver.cpp)
kirito_test(test_hashmix unit/test_hashmix.cpp)
kirito_test(test_wide_int unit/test_wide_int.cpp)
kirito_test(test_modules unit/test_modules.cpp)
kirito_test(test_gc unit/test_gc.cpp)
kirito_test(test_gc_generational unit/test_gc_generational.cpp)
kirito_test(test_exceptions_cpp unit/test_exceptions_cpp.cpp)
kirito_test(test_exceptions_deep unit/test_exceptions_deep.cpp)
kirito_test(test_audit_regressions unit/test_audit_regressions.cpp)
kirito_test(test_audit_v112 unit/test_audit_v112.cpp)
kirito_test(test_audit_v114 unit/test_audit_v114.cpp)
kirito_test(test_audit_v1151 unit/test_audit_v1151.cpp)
kirito_test(test_native_default_binding unit/test_native_default_binding.cpp)
kirito_test(test_audit_hardening unit/test_audit_hardening.cpp)
kirito_test(test_protocol unit/test_protocol.cpp)
kirito_test(test_value_extra unit/test_value_extra.cpp)
kirito_test(test_embedding_extra unit/test_embedding_extra.cpp)
kirito_test(test_r4_cpp_api unit/test_r4_cpp_api.cpp)
kirito_test(test_r5_internals unit/test_r5_internals.cpp)
kirito_test(test_r6_internals unit/test_r6_internals.cpp)
kirito_test(test_r7_embed_api unit/test_r7_embed_api.cpp)
kirito_test(test_r8_embed_api unit/test_r8_embed_api.cpp)
kirito_test(test_proc unit/test_proc.cpp)
kirito_test(test_serde unit/test_serde.cpp)
kirito_test(test_imports unit/test_imports.cpp)
kirito_test(test_secure_random unit/test_secure_random.cpp)
kirito_test(test_tensor unit/test_tensor.cpp)
kirito_test(test_zlib unit/test_zlib.cpp)
kirito_test(test_bytes unit/test_bytes.cpp)
kirito_test(test_hash_crypto unit/test_hash_crypto.cpp)
kirito_test(test_regex unit/test_regex.cpp)
kirito_test(test_regex_corpus unit/test_regex_corpus.cpp)
kirito_test(test_io unit/test_io.cpp)
# The TLS client against an OpenSSL server in the test's own process: it needs only the TLS build, so it runs where
# the Python-server goldens below cannot (no python3, openssl command or POSIX shell, e.g. Windows). Without TLS the
# TU is a main returning 77, which CTest reports as skipped.
kirito_test(test_net_tls unit/test_net_tls.cpp)
set_tests_properties(test_net_tls PROPERTIES SKIP_RETURN_CODE 77)
# The always-on invariants (RootScope / AuxRoots misuse abort in every build): this TU defines NDEBUG itself to prove
# the checks survive it, so it cannot share the precompiled header (built without NDEBUG in non-Release presets).
add_executable(test_invariants_abort unit/test_invariants_abort.cpp)
target_link_libraries(test_invariants_abort PRIVATE kirito Threads::Threads)
target_compile_options(test_invariants_abort PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME test_invariants_abort COMMAND test_invariants_abort)
# kpm end-to-end integration: drives the REAL kpm under `ki` against a localhost mock git host
# (GitHub- and GitLab-shaped), exercising install/deps/semver/update/remove/version-conflict and every
# misconfiguration failure mode. Needs python3 + the built `ki`; skipped if python3 is absent.
find_program(KPM_PYTHON NAMES python3 python)
if(KPM_PYTHON)
    add_test(NAME kpm_integration
             COMMAND ${KPM_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/kpm_integration.py $<TARGET_FILE:ki>)
    set_tests_properties(kpm_integration PROPERTIES TIMEOUT 240)
    # The installer, with a stub `curl` in place of the network. It is a POSIX shell script for Linux.
    if(UNIX)
        add_test(NAME install_integration
                 COMMAND ${KPM_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/install_integration.py $<TARGET_FILE:ki>)
        set_tests_properties(install_integration PROPERTIES TIMEOUT 120)
    endif()
endif()
kirito_test(test_warnings unit/test_warnings.cpp)
kirito_test(test_inline unit/test_inline.cpp)
kirito_test(test_runtime_flags unit/test_runtime_flags.cpp)
kirito_test(test_value unit/test_value.cpp)
kirito_test(test_value_ops unit/test_value_ops.cpp)
kirito_test(test_value_containers unit/test_value_containers.cpp)
kirito_test(test_cpp_surface unit/test_cpp_surface.cpp)
kirito_test(test_gc_stress unit/test_gc_stress.cpp)
# --- _deep suites: adversarial/edge/error-path coverage filling audited gaps per area ---
kirito_test(test_compress_hash_deep unit/test_compress_hash_deep.cpp)
kirito_test(test_fum_transparent unit/test_fum_transparent.cpp)
kirito_test(test_cppref_deep unit/test_cppref_deep.cpp)
kirito_test(test_pinned_handle unit/test_pinned_handle.cpp)
# The C++ embedding API, member by member (the inventory of docs/pages/11-cpp-api.md): the VM and dispatcher,
# values, roots, native extensions, and the free helpers.
kirito_test(test_api_vm unit/test_api_vm.cpp)
kirito_test(test_api_value unit/test_api_value.cpp)
kirito_test(test_api_roots unit/test_api_roots.cpp)
kirito_test(test_api_native unit/test_api_native.cpp)
kirito_test(test_api_helpers unit/test_api_helpers.cpp)
kirito_test(test_audit_1141 unit/test_audit_1141.cpp)

# Multiprocessing (KiritoDispatcher + the `parallel` module). Every blocking scenario runs under an
# in-test deadlock watchdog; the CTest TIMEOUT is a coarse backstop so a regression that slips past
# the watchdog still fails the suite rather than stalling CI. RUN_SERIAL: each test spawns its own pool
# of worker threads, so `ctest -j` must NOT run them alongside other tests — core oversubscription on a
# few-core box (e.g. WSL) starves the workers and trips the watchdog/timeout. Running them alone (full
# cores each) keeps them fast and reliable everywhere.
kirito_test(test_parallel_sync unit/test_parallel_sync.cpp)
kirito_test(test_parallel_deadlock unit/test_parallel_deadlock.cpp)
kirito_test(test_parallel_fuzz unit/test_parallel_fuzz.cpp)
set_tests_properties(test_parallel_sync test_parallel_deadlock test_parallel_fuzz PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)

kirito_test(embed_demo integration/embed_demo.cpp)
# --- embed_* integration projects: real C++ programs that embed KiritoVM ---
kirito_test(embed_strat_sim integration/embed_strat_sim.cpp)
kirito_test(embed_dag_engine integration/embed_dag_engine.cpp)
kirito_test(embed_rules integration/embed_rules.cpp)
kirito_test(embed_calc integration/embed_calc.cpp)
kirito_test(embed_router integration/embed_router.cpp)
kirito_test(embed_lint integration/embed_lint.cpp)
kirito_test(embed_pipe integration/embed_pipe.cpp)
kirito_test(embed_sql integration/embed_sql.cpp)
kirito_test(embed_dsl integration/embed_dsl.cpp)
kirito_test(embed_ga integration/embed_ga.cpp)
# --- 20 more embed_* projects: each a real little app whose POLICY is Kirito, probing the C++ facade ---
kirito_test(embed_ledger_bank integration/embed_ledger_bank.cpp)
kirito_test(embed_spreadsheet integration/embed_spreadsheet.cpp)
kirito_test(embed_fsm integration/embed_fsm.cpp)
kirito_test(embed_template_engine integration/embed_template_engine.cpp)
kirito_test(embed_json_validator integration/embed_json_validator.cpp)
kirito_test(embed_query_engine integration/embed_query_engine.cpp)
kirito_test(embed_job_scheduler integration/embed_job_scheduler.cpp)
kirito_test(embed_expr_ast integration/embed_expr_ast.cpp)
kirito_test(embed_binproto integration/embed_binproto.cpp)
kirito_test(embed_lru_cache integration/embed_lru_cache.cpp)
kirito_test(embed_workflow_cond integration/embed_workflow_cond.cpp)
kirito_test(embed_metrics_agg integration/embed_metrics_agg.cpp)
kirito_test(embed_pluralize integration/embed_pluralize.cpp)
kirito_test(embed_dice integration/embed_dice.cpp)
kirito_test(embed_config_layer integration/embed_config_layer.cpp)
kirito_test(embed_markov_text integration/embed_markov_text.cpp)
kirito_test(embed_physics_step integration/embed_physics_step.cpp)
kirito_test(embed_shopping_cart integration/embed_shopping_cart.cpp)
kirito_test(embed_event_sourcing integration/embed_event_sourcing.cpp)
kirito_test(embed_graph_paths integration/embed_graph_paths.cpp)
kirito_test(fuzz_eval fuzz/fuzz_eval.cpp)
kirito_test(bench bench/bench.cpp)

# --- end-to-end .ki script tests (run through the `ki` interpreter, diff vs .expected) ---
# A .ki file is only registered as a test if it has a matching .expected; this lets library
# files (imported by other scripts, e.g. complex.ki) live alongside without being run directly.
# CONFIGURE_DEPENDS so a newly-added scripts/*.ki is picked up by a plain `cmake --build` (which
# re-globs), not only after a manual reconfigure — otherwise a new test silently isn't registered.
# Goldens that need OpenSSL, so they can only run on a TLS-enabled build: spec_net_tls and
# tls_client_against_python_server talk to an HTTPS server,
# and unit_crypto and crypto_known_answers print real crypto output (AES/RSA/… ciphertext, not just hashing). With
# -DKIRITO_ENABLE_TLS=OFF (the asan-notls variant) those operations throw a clear "requires
# KIRITO_ENABLE_TLS" error, so the goldens are not registered there. (The disabled-build error path is variant-specific, so it can't be a
# golden that also passes under TLS-on; it is exercised by the no-TLS build itself.)
set(tls_only_scripts unit_crypto spec_net_tls crypto_known_answers tls_client_against_python_server
    tls_handshake_with_a_silent_peer_times_out)
# Goldens that start tests/net_tls_server.py through a POSIX shell, which needs python3 and the openssl command. They
# fail when a tool is missing (a skip that printed the pass line would pass having tested nothing), so they are
# registered only where all three are found; elsewhere unit/test_net_tls.cpp still runs the TLS client, and the
# configure step says what was left out.
set(python_tls_scripts spec_net_tls tls_client_against_python_server)
find_program(KIRITO_TLS_PYTHON python3)
find_program(KIRITO_TLS_OPENSSL openssl)
find_program(KIRITO_TLS_SH sh)
set(_kirito_python_tls_ready FALSE)
if(KIRITO_TLS_PYTHON AND KIRITO_TLS_OPENSSL AND KIRITO_TLS_SH AND NOT WIN32)
    set(_kirito_python_tls_ready TRUE)
elseif(KIRITO_ENABLE_TLS)
    message(STATUS "Not registering ${python_tls_scripts}: they need python3, the openssl command and a POSIX sh "
                   "(found: '${KIRITO_TLS_PYTHON}' '${KIRITO_TLS_OPENSSL}' '${KIRITO_TLS_SH}'); test_net_tls covers the TLS client")
endif()
# Goldens only the builds without a sanitizer run, each for its reason: sys_createprocess_fd_exhaustion and
# net_socket_fails_when_descriptors_run_out use up every file descriptor, and the sanitizer runtime needs one of its
# own to inspect memory (it reports a false "invalid vptr"); recursion_limit_is_1000 pins the release call limit,
# which a sanitizer build lowers to 350 for its larger frames; gc_discarded_regexes_matches_and_wide_bits_are_reclaimed
# bounds the peak memory, which a sanitizer's quarantine and per-size caches of freed memory raise past 1 GB.
set(no_sanitizer_scripts sys_createprocess_fd_exhaustion net_socket_fails_when_descriptors_run_out
    recursion_limit_is_1000 gc_discarded_regexes_matches_and_wide_bits_are_reclaimed)
string(FIND "${CMAKE_CXX_FLAGS}" "-fsanitize" _kirito_sanitized)
# The hand-written name lists below must name real goldens: a renamed golden would otherwise silently lose its
# special handling (its gc1/noinl variant, its timeout, its exclusion).
function(kirito_require_goldens listname)
    foreach(nm ${ARGN})
        if(NOT (EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/scripts/${nm}.ki
                AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/scripts/${nm}.expected))
            message(FATAL_ERROR "${listname} names '${nm}', but scripts/${nm}.ki or its .expected is missing")
        endif()
    endforeach()
endfunction()
kirito_require_goldens(tls_only_scripts ${tls_only_scripts})
kirito_require_goldens(python_tls_scripts ${python_tls_scripts})
kirito_require_goldens(no_sanitizer_scripts ${no_sanitizer_scripts})
# Every golden also runs with --no-inline against the same .expected, traceback-printing ones included: an inlined
# call keeps its traceback frame (2.0.0), so no golden's output depends on inlining. There is no exclusion list.
file(GLOB ki_scripts CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/scripts/*.ki)
foreach(script ${ki_scripts})
    get_filename_component(nm ${script} NAME_WE)
    set(expected ${CMAKE_CURRENT_SOURCE_DIR}/scripts/${nm}.expected)
    if(NOT EXISTS ${expected})
        continue()
    endif()
    if((nm IN_LIST tls_only_scripts) AND NOT KIRITO_ENABLE_TLS)
        continue()
    endif()
    if((nm IN_LIST python_tls_scripts) AND NOT _kirito_python_tls_ready)
        continue()
    endif()
    if((nm IN_LIST no_sanitizer_scripts) AND NOT _kirito_sanitized EQUAL -1)
        continue()
    endif()
    set(input ${CMAKE_CURRENT_SOURCE_DIR}/scripts/${nm}.in)
    set(extra "")
    if(EXISTS ${input})
        set(extra -DINPUT=${input})
    endif()
    # Optional `<name>.args` sidecar (one argv token per line) supplies the script's command-line
    # arguments, so a test of arglist/argmain runs with identical argv in every runner (CTest,
    # test_release.sh, the self-host). Pass the FILE PATH (a single value) — not a pre-joined list —
    # and let run_ki_script.cmake re-read it with file(STRINGS). A joined ';'-list would expand
    # INLINE in add_test, scattering the tokens as separate `cmake` arguments so only the first
    # reached `-DARGS` (and a literal `--` token would even abort cmake's own option parsing before
    # `-P`, silently skipping the run) — so multi-token args never actually reached the script.
    set(argfile ${CMAKE_CURRENT_SOURCE_DIR}/scripts/${nm}.args)
    if(EXISTS ${argfile})
        list(APPEND extra -DARGSFILE=${argfile})
    endif()
    add_test(NAME script_${nm}
             COMMAND ${CMAKE_COMMAND} -DKI=$<TARGET_FILE:ki> -DSCRIPT=${script}
                     -DEXPECTED=${expected} ${extra}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/run_ki_script.cmake)
    # Run the script from the repo root so relative paths in the script (e.g.
    # `tests/net_abuse_server.py` in probe_http_client_abuse.ki) resolve
    # against the source tree, not the build directory.
    set_tests_properties(script_${nm} PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    # Whole-suite inlining differential: run the SAME golden ALSO with --no-inline against the SAME
    # .expected. Inlining (automatic `Function` inlining and the `InlineFunction` opt-in, including the
    # multi-statement return-lowering path) is semantics-preserving, so byte-identical output both ways
    # is proven across the entire corpus — not just a curated handful.
    add_test(NAME script_${nm}_noinl
             COMMAND ${CMAKE_COMMAND} -DKI=$<TARGET_FILE:ki> -DSCRIPT=${script}
                     -DEXPECTED=${expected} ${extra} -DKIFLAGS=--no-inline
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/run_ki_script.cmake)
    # A golden and its --no-inline twin exercise the SAME script, so an I/O golden that writes
    # fixed-name temp files/dirs would have the two instances race if run concurrently. Give each
    # pair a shared RESOURCE_LOCK so ctest never overlaps them (without serializing the whole suite).
    set_tests_properties(script_${nm}_noinl PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
                         RESOURCE_LOCK golden_${nm})
    set_tests_properties(script_${nm} PROPERTIES RESOURCE_LOCK golden_${nm})
endforeach()

# --- GC soak (collect on EVERY allocation, `--gc-threshold 1`) for the cheap-call / inlining goldens:
# a pooled operand buffer that leaked a stale handle, an inlined body or fused loop that dropped an
# intermediate, or a hidden $inl/$cmb slot left unrooted is swept mid-expression and shows up as a wrong
# result here (or an ASan use-after-free in the asan variant). The spec_gc_* and similar goldens drop a container
# from inside its own printing, comparing or popping, which only a collection at that moment shows. Both inline ON and --no-inline must still
# equal the SAME .expected under per-alloc GC, so this is also the soak-differential at the .ki layer.
# The parallel goldens are here because workers get the threshold too, and their arguments and results pass
# through the serializer while user code runs. ---
set(parallel_soak_scripts sys_gccollect_in_a_parallel_worker
    audit_parallel labx_parallel parallel_basic parallel_class_identity
    parallel_reference_from_another_run parallel_sync probe_parallel probe_parallel_adversarial
    probe_parallel_fuzz r5_parallel r6_parallel r7_parallel r8_parallel r10_parallel
    spec_cov_parallel spec_parallel_copy_isolation verify_parallel bits_serialization
    parallel_primitives_edge_cases parallel_spawn_source_changed_or_gone parallel_spawn_join_queues_and_worker_errors
    parallel_primitives_keep_identity_through_dump parallel_queue_rejects_live_values_and_bounds
    parallel_mapreduce_partial_sums_match_serial parallel_primitives_hold_under_contention
    parallel_spawn_refuses_functions_without_a_source_file)
# Lazy iterators, generators, sorting with callbacks, dunder protocols and serializer goldens: a collection in
# the middle of any of them must not sweep a live intermediate. Each runs in well under 25 s at threshold 1
# (spec_gc_adversarial, spec_gc_generational and spec_lazy_iter_returns_nested_combinator take 16 s to over a
# minute there and stay out, and so does gc_worker_result_rooted: it provokes its collections itself, 22 s in a release
# build and past the 300 s limit under -O0 coverage at threshold 1; bits_matches_python_model is out too: 20,000
# random operations take 230 s at threshold 1, and bits_reference/bits_properties/bits_errors soak the same code).
set(gc_soak_extra_scripts
    probe_gc_stress spec_lazy spec_generators spec_iter_mutation spec_v1161_iter verify_itertools
    spec_tensor_stack_lazy_source spec_sort_changes_own_list spec_sort_inconsistent_comparison
    spec_sort_matches_insertion_sort setstate_members_in_cycles serialize_getstate_mutates_container
    spec_serialization unit_dump spec_iter_returns_native_object spec_dict_set_match_a_model cov_containers_dunders
    spec_unpack_infinite_iterator itertools_islice_eats_one_element spec_finally_control spec_copy_unserializable
    unit_with labx_dunders probe_dunders spec_bool_dunder gc_worker_thrown_value_rooted
    gc_fresh_elements_survive_callbacks_soak gc_old_containers_keep_young_values_soak gc_exception_unwinds_a_deep_allocating_recursion_soak containers_changed_by_their_own_keys_soak
    tensor_tolist_keeps_its_leaves_through_collections containers_usable_after_callback_errors_soak
    padding_with_the_most_negative_width depth_limits_agree_at_one_thousand)
set(gc_soak_scripts spec_cheapcall sys_gccollect_keeps_every_live_value spec_inline_adversarial spec_inline_function spec_inline_function_multi spec_inline_function_annot spec_inline_stale_local spec_inline_callee_shadowing spec_inline_stopiteration_depth gc_lazy_iterator_soak gc_lazy_sources_soak spec_gc_equality_drops_container spec_gc_set_algebra_drops_elements spec_gc_stringify_drops_container spec_gc_dict_pop_drops_value spec_key_lookup_agrees_with_equality spec_native_method_outlives_receiver unit_audit_v113 unit_audit_v114 unit_fold_const_gc
           integer_overflow_throws integer_overflow_in_builtins integer_overflow_folded_at_compile_time
           integer_literal_min_folds bits_reference bits_properties bits_surface bits_errors
           control_flow_matches_python_model control_flow_inlined_matches_python_model
           try_finally_control_flow_combinations try_finally_control_flow_combinations_inlined
           with_statement_exit_ordering unpacking_switch_assert_edge_cases special_methods_contracts_and_errors
           dict_of_a_dict_does_not_split_its_keys collections_reference hash_eq_user_class_keys
           serialize_native_type_beside_same_named_class empty_set_prints_set
           ${parallel_soak_scripts} ${gc_soak_extra_scripts})
kirito_require_goldens(gc_soak_scripts ${gc_soak_scripts})
foreach(nm ${gc_soak_scripts})
    set(_scr ${CMAKE_CURRENT_SOURCE_DIR}/scripts/${nm}.ki)
    set(_exp ${CMAKE_CURRENT_SOURCE_DIR}/scripts/${nm}.expected)
    add_test(NAME script_${nm}_gc1
             COMMAND ${CMAKE_COMMAND} -DKI=$<TARGET_FILE:ki> -DSCRIPT=${_scr}
                     -DEXPECTED=${_exp} "-DKIFLAGS=--gc-threshold 1"
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/run_ki_script.cmake)
    set_tests_properties(script_${nm}_gc1 PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    add_test(NAME script_${nm}_gc1_noinl
             COMMAND ${CMAKE_COMMAND} -DKI=$<TARGET_FILE:ki> -DSCRIPT=${_scr}
                     -DEXPECTED=${_exp} "-DKIFLAGS=--gc-threshold 1 --no-inline"
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/run_ki_script.cmake)
    set_tests_properties(script_${nm}_gc1_noinl PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    # The flag reaches only this program; the variable also reaches the `ki` children a golden starts.
    set_property(TEST script_${nm}_gc1 script_${nm}_gc1_noinl APPEND PROPERTY ENVIRONMENT "KIRITO_GC_THRESHOLD=1")
endforeach()

# The parallel golden scripts can block on a real bug; cap them so a regression fails rather than
# stalling CI (the watchdog backstop, mirroring the parallel unit tests' TIMEOUT). spec_net_tls spawns
# a Python TLS server subprocess, and the http_* goldens a loopback server in a worker, so they get the same
# watchdog in case a server ever hangs.
foreach(nm parallel_basic parallel_sync probe_parallel probe_parallel_adversarial parallel_forkbomb_guard spec_net_tls probe_http_client_abuse
           gc_worker_result_rooted parallel_barrier_abort parallel_barrier_reset_twice parallel_class_identity
           parallel_lock_owner_is_worker parallel_reference_from_another_run parallel_spawn_edited_file
           parallel_timeout_huge parallel_unjoined_tasks_release_threads parallel_worker_deep_recursion_stack
           parallel_primitives_edge_cases parallel_spawn_source_changed_or_gone
           parallel_lock_with_exit_reports_unheld_release parallel_spawn_join_queues_and_worker_errors
           parallel_primitives_keep_identity_through_dump parallel_queue_rejects_live_values_and_bounds
           parallel_mapreduce_partial_sums_match_serial
           http_client_error_paths http_client_protocol http_head_after_303_stays_head
           http_redirect_absolute_location_dot_segments http_redirect_rfc3986_examples
           http_response_header_with_non_string_keys http_client_against_scripted_server http_client_redirect_rules_and_head
           tls_client_against_python_server)
    if(TEST script_${nm})
        set_tests_properties(script_${nm} script_${nm}_noinl PROPERTIES TIMEOUT 60)
    elseif(NOT (nm IN_LIST tls_only_scripts) AND NOT (nm IN_LIST python_tls_scripts))
        message(FATAL_ERROR "the timeout list names '${nm}', which is not a registered golden")
    endif()
endforeach()
foreach(nm ${parallel_soak_scripts})
    set_tests_properties(script_${nm}_gc1 script_${nm}_gc1_noinl PROPERTIES TIMEOUT 300)
endforeach()

# --- error-message tests: .ki files that MUST fail, with a .experr of required diagnostic text ---
# Verifies the interpreter reports actionable errors (syntax, indentation, runtime, annotations)
# rather than crashing or going silent. Auto-discovered, so new cases need no CMake edits.
file(GLOB ki_error_scripts CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/errors/*.ki)
foreach(script ${ki_error_scripts})
    get_filename_component(nm ${script} NAME_WE)
    set(expected ${CMAKE_CURRENT_SOURCE_DIR}/errors/${nm}.experr)
    if(NOT EXISTS ${expected})
        continue()
    endif()
    add_test(NAME error_${nm}
             COMMAND ${CMAKE_COMMAND} -DKI=$<TARGET_FILE:ki> -DSCRIPT=${script}
                     -DEXPECTED=${expected}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/run_ki_error.cmake)
    # A hang must fail in a minute, not after CTest's 1500 s default.
    set_tests_properties(error_${nm} PROPERTIES TIMEOUT 60)
endforeach()

# --- the `kirdown` example package: a Markdown -> HTML converter in pure Kirito ---
# Exercises the regex, arg, path, io, hash, and time stdlib modules. Self-test is an assert-driven
# .ki whose final line is matched against test_kirdown.expected. Modules live alongside the script
# so the interpreter's default import path resolves them.
set(_kirdown_dir ${CMAKE_SOURCE_DIR}/examples/big_projects/kirdown)
add_test(NAME script_kirdown
         COMMAND ${CMAKE_COMMAND} -DKI=$<TARGET_FILE:ki>
                 -DSCRIPT=${_kirdown_dir}/test_kirdown.ki
                 -DEXPECTED=${_kirdown_dir}/test_kirdown.expected
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/run_ki_script.cmake)

# --- the `ledger` example package: plain-text double-entry accounting in pure Kirito ---
# Exercises regex, arg, enum, statistics, csv, hash, path and io. The self-test
# creates its own temp fixture files under path.gettempdir(); modules live alongside the script.
set(_ledger_dir ${CMAKE_SOURCE_DIR}/examples/big_projects/ledger)
add_test(NAME script_ledger
         COMMAND ${CMAKE_COMMAND} -DKI=$<TARGET_FILE:ki>
                 -DSCRIPT=${_ledger_dir}/test_ledger.ki
                 -DEXPECTED=${_ledger_dir}/test_ledger.expected
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/run_ki_script.cmake)

# --- the `cronki` example package: cron-like scheduler + one-shot batch runner ---
# Exercises regex, time (DateTime arithmetic + strptime), arg, sys.shell (real subprocess),
# hash, json, path, io. The self-test spawns `echo`/`false` via sys.shell so it needs a working
# /bin/sh; results go to a tempdir file, not the working tree.
set(_cronki_dir ${CMAKE_SOURCE_DIR}/examples/big_projects/cronki)
add_test(NAME script_cronki
         COMMAND ${CMAKE_COMMAND} -DKI=$<TARGET_FILE:ki>
                 -DSCRIPT=${_cronki_dir}/test_cronki.ki
                 -DEXPECTED=${_cronki_dir}/test_cronki.expected
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/run_ki_script.cmake)

# --- the `feedreader` example package: RSS 2.0 + Atom feed reader in pure Kirito ---
# Exercises xml (parses both feed families), regex (stripHtml + search), hash (stable item keys),
# json (state on disk), textwrap (wrapped `show`), net (only in `sync`; the self-test uses local
# sample xml files and does not go through the network).
set(_feedreader_dir ${CMAKE_SOURCE_DIR}/examples/big_projects/feedreader)
add_test(NAME script_feedreader
         COMMAND ${CMAKE_COMMAND} -DKI=$<TARGET_FILE:ki>
                 -DSCRIPT=${_feedreader_dir}/test_feedreader.ki
                 -DEXPECTED=${_feedreader_dir}/test_feedreader.expected
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/run_ki_script.cmake)
set_tests_properties(script_feedreader PROPERTIES WORKING_DIRECTORY ${_feedreader_dir})

# --- the `snip` example package: a code snippet manager in pure Kirito ---
# Exercises dump (primary on-disk format, reference-preserving), json (portable export),
# hash (sha256 for stable ids), regex (search filter), arg (subcommand CLI), time (humanAge).
set(_snip_dir ${CMAKE_SOURCE_DIR}/examples/big_projects/snip)
add_test(NAME script_snip
         COMMAND ${CMAKE_COMMAND} -DKI=$<TARGET_FILE:ki>
                 -DSCRIPT=${_snip_dir}/test_snip.ki
                 -DEXPECTED=${_snip_dir}/test_snip.expected
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/run_ki_script.cmake)

# Every golden and error case runs with a temporary directory of its own: a golden runs in several variants at once
# (plain, --no-inline, --gc-threshold 1), and goldens use fixed file names under path.gettempdir(), so a shared
# directory let one variant remove another's file mid-run. The runners create the directory.
get_property(_kirito_all_tests DIRECTORY PROPERTY TESTS)
# cli_options_and_exit_codes tests KIRITO_NO_INLINE itself, so its twin must not inherit the variable.
set(_kirito_inline_env_tests script_cli_options_and_exit_codes_noinl)
foreach(t ${_kirito_all_tests})
    if(t MATCHES "^(script|error)_")
        set_property(TEST ${t} APPEND PROPERTY ENVIRONMENT "KI_TEST_TMPDIR=${CMAKE_CURRENT_BINARY_DIR}/kitmp/${t}")
        # A hang must fail in minutes, not after CTest's 1500 s default; the lists above set tighter limits.
        get_test_property(${t} TIMEOUT _kirito_timeout)
        if(NOT _kirito_timeout)
            set_tests_properties(${t} PROPERTIES TIMEOUT 600)
        endif()
    endif()
    # A --no-inline twin also sets KIRITO_NO_INLINE, so the `ki` child processes a golden starts run without inlining
    # too, not only the program itself.
    if(t MATCHES "_noinl$" AND NOT t IN_LIST _kirito_inline_env_tests)
        set_property(TEST ${t} APPEND PROPERTY ENVIRONMENT "KIRITO_NO_INLINE=1")
    endif()
endforeach()

# --- the self-host interpreter is a STANDALONE big project, NOT wired into CTest ---
# examples/big_projects/selfhost is a Kirito interpreter written in Kirito; it re-runs the golden and error suites
# THROUGH itself (an interpreter running on an interpreter). It is the language's most demanding stress test but also
# by far the slowest, so it lives apart from the main suite and is run by its own script, from the repo root:
#
#   tools/scripts/test_selfhost.sh --ki build-bin/ki-release          # add --full for the slow programs
#
# It exits non-zero if any program in scope diverges from the native interpreter.
