#ifndef KIRITO_TEST_CHECK_HPP
#define KIRITO_TEST_CHECK_HPP

// Tiny assertion helpers for the test executables — no framework. Each test is its own
// program; CHECK records failures, RUN_TESTS() returns the process exit code (0 == green).
#include <cstdio>
#include <exception>
#include <string_view>

namespace kitest {
inline int failures = 0;
}

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);          \
            ++kitest::failures;                                                  \
        }                                                                        \
    } while (0)

#define CHECK_THROWS(expr)                                                       \
    do {                                                                         \
        bool threw = false;                                                      \
        try {                                                                    \
            (void)(expr);                                                        \
        } catch (...) {                                                          \
            threw = true;                                                        \
        }                                                                        \
        if (!threw) {                                                            \
            std::printf("FAIL %s:%d  expected exception: %s\n",                  \
                        __FILE__, __LINE__, #expr);                              \
            ++kitest::failures;                                                  \
        }                                                                        \
    } while (0)

// CHECK_THROWS accepts any exception, so a typo in a snippet passes as "threw". CHECK_THROWS_MSG pins the error:
// the exception's what() (a KiritoError's message) must contain `text`. A thrown non-std::exception fails too.
#define CHECK_THROWS_MSG(expr, text)                                             \
    do {                                                                         \
        const char* kitestWhat = nullptr;                                        \
        bool kitestOther = false;                                                \
        try {                                                                    \
            (void)(expr);                                                        \
        } catch (const std::exception& kitestE) {                                \
            kitestWhat = kitestE.what();                                         \
            if (std::string_view(kitestWhat).find(text) == std::string_view::npos) { \
                std::printf("FAIL %s:%d  %s threw \"%s\", which lacks \"%s\"\n",   \
                            __FILE__, __LINE__, #expr, kitestWhat, text);        \
                ++kitest::failures;                                              \
            }                                                                    \
        } catch (...) {                                                          \
            kitestOther = true;                                                  \
        }                                                                        \
        if (!kitestWhat) {                                                       \
            std::printf("FAIL %s:%d  expected an exception containing \"%s\" (%s): %s\n", \
                        __FILE__, __LINE__, text,                                \
                        kitestOther ? "threw a non-std exception" : "no exception", #expr); \
            ++kitest::failures;                                                  \
        }                                                                        \
    } while (0)

#define RUN_TESTS() (kitest::failures == 0 ? 0 : 1)

#endif
