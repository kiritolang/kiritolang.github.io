# Run a .ki script that is EXPECTED TO FAIL, and assert on the diagnostic it emits.
# The script must exit 1 (a reported error), and its stderr must contain every line listed in the matching
# .experr file (each line is a required substring — kept loose so exact line:col numbers can shift
# without breaking the test, while the human-actionable message text is pinned).
# Args (via -D): KI (interpreter), SCRIPT, EXPECTED (the .experr file).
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
execute_process(COMMAND ${KI} ${SCRIPT}
                OUTPUT_VARIABLE out ERROR_VARIABLE err RESULT_VARIABLE rc)

if(rc EQUAL 0)
    message(FATAL_ERROR
        "Script ${SCRIPT} was expected to FAIL but exited 0.\n--- stdout ---\n${out}\n--- stderr ---\n${err}")
endif()

# A reported error exits 1. A crash (rc is then a text such as "Segmentation fault"), a sanitizer abort or any
# other code after the right diagnostic was printed is a failure, not a pass.
if(NOT rc STREQUAL "1")
    message(FATAL_ERROR
        "Script ${SCRIPT} exited '${rc}' (expected 1: a reported error, not a crash).\n--- stderr ---\n${err}")
endif()

# ENCODING UTF-8: without it file(STRINGS) drops every byte that is not ASCII, so the '—' of a message was never
# checked. (A ';' still splits a line into two needles, each of which must be present.)
file(STRINGS ${EXPECTED} needles ENCODING UTF-8)
list(REMOVE_ITEM needles "")
if(NOT needles)
    message(FATAL_ERROR "${EXPECTED} lists no expected text, so any failure would pass")
endif()
foreach(needle ${needles})
    if(needle STREQUAL "")
        continue()
    endif()
    string(FIND "${err}" "${needle}" pos)
    if(pos EQUAL -1)
        message(FATAL_ERROR
            "Script ${SCRIPT} (exit ${rc}) diagnostic missing expected text.\n"
            "--- wanted substring ---\n${needle}\n--- actual stderr ---\n${err}")
    endif()
endforeach()
