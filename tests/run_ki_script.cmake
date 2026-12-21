# Run a .ki script through `ki` and compare stdout to a golden .expected file.
# Args (via -D): KI (interpreter), SCRIPT, EXPECTED, optional INPUT (stdin file),
# optional ARGSFILE (a `<name>.args` sidecar, one argv token per line). The sidecar is passed by
# PATH and read here with file(STRINGS) so the token list never touches this invocation's own
# command line — each line becomes exactly one element of _script_args, so a token may contain
# spaces or be option-shaped (e.g. `--`) and still reach the script intact. (file(STRINGS) skips
# blank lines, so an empty-string argv token cannot be expressed via the sidecar; without ENCODING it
# drops every byte that is not ASCII.)
if(DEFINED ARGSFILE AND NOT ARGSFILE STREQUAL "")
    file(STRINGS ${ARGSFILE} _script_args ENCODING UTF-8)
else()
    set(_script_args)
endif()
# Optional KIFLAGS: interpreter flags placed BEFORE the script path (e.g. `--no-inline`). Lets the same
# golden be run under a semantics-preserving switch and diffed against the SAME .expected, proving the
# switch changes speed, not results. Space-separated -> a list.
if(DEFINED KIFLAGS AND NOT KIFLAGS STREQUAL "")
    separate_arguments(_ki_flags UNIX_COMMAND "${KIFLAGS}")
else()
    set(_ki_flags)
endif()
# The test's own temporary directory, fresh for every run: tests/CMakeLists.txt sets KI_TEST_TMPDIR (always a
# directory under the build tree's kitmp/), and the program sees it as TMPDIR, TMP and TEMP. Nothing else is ever
# removed.
if(DEFINED ENV{KI_TEST_TMPDIR} AND "$ENV{KI_TEST_TMPDIR}" MATCHES "/kitmp/[^/]+$")
    file(REMOVE_RECURSE "$ENV{KI_TEST_TMPDIR}")
    file(MAKE_DIRECTORY "$ENV{KI_TEST_TMPDIR}")
    # path.gettempdir() takes the first of TMPDIR, TMP, TEMP that names a directory, and Windows programs a golden
    # starts read only TMP and TEMP: setting all three makes the test's directory win whatever the caller had set.
    set(ENV{TMPDIR} "$ENV{KI_TEST_TMPDIR}")
    set(ENV{TMP} "$ENV{KI_TEST_TMPDIR}")
    set(ENV{TEMP} "$ENV{KI_TEST_TMPDIR}")
endif()
if(DEFINED INPUT AND NOT INPUT STREQUAL "")
    execute_process(COMMAND ${KI} ${_ki_flags} ${SCRIPT} ${_script_args} INPUT_FILE ${INPUT}
                    OUTPUT_VARIABLE actual RESULT_VARIABLE rc)
else()
    execute_process(COMMAND ${KI} ${_ki_flags} ${SCRIPT} ${_script_args}
                    OUTPUT_VARIABLE actual RESULT_VARIABLE rc)
endif()

file(READ ${EXPECTED} expected)
if(NOT actual STREQUAL expected)
    message(FATAL_ERROR
        "Script ${SCRIPT} output mismatch (exit ${rc}).\n"
        "--- expected ---\n${expected}\n--- actual ---\n${actual}")
endif()
# A golden script must also EXIT CLEANLY (0). Checking the exit code — not just stdout — is what makes
# the sanitizer variants meaningful for the .ki suite: under asan/tsan (`-fno-sanitize-recover=all`) a
# detected error aborts with a nonzero code, but if it fires at teardown AFTER all expected stdout is
# already flushed, the stdout diff alone would still pass. Requiring rc==0 turns any such late abort
# (or any other unexpected nonzero exit) into a test failure. Error cases belong in run_ki_error.cmake.
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "Script ${SCRIPT} exited ${rc} (expected 0) despite matching stdout — "
                        "likely a sanitizer abort at teardown or an unclean exit.")
endif()
