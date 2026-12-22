// The VM configuration both fuzzers (fuzz_eval.cpp offline, fuzz_libfuzzer.cpp coverage-guided) run every input in.
#pragma once

#include <array>
#include <string>
#include <string_view>

#include "kirito.hpp"

namespace kirito_fuzz {

// The modules through which a program reaches the machine. A coverage-guided fuzzer learns the names a lookup
// compares against (libFuzzer feeds memcmp/strcmp operands back into its inputs), so it does find
// `import("sys").shell(...)`, `import("path").rmtree(...)` or `import("sys").exit()`: the first two would act on
// the fuzzing machine, the last ends the fuzzing run itself, which libFuzzer reports as a crash. Disabled modules
// throw a KiritoError on import, a valid program end under the fuzzers' contract.
inline constexpr std::array<std::string_view, 4> kDisabledModules = {"io", "path", "net", "sys"};

// Aggressive collection and a shallow call limit stress the collector and the recursion guard cheaply.
inline void configureFuzzVM(kirito::KiritoVM& vm) {
    vm.setGcThreshold(64);
    vm.setMaxCallDepth(200);
    for (std::string_view name : kDisabledModules)
        vm.registerModule(std::string(name), [name](kirito::KiritoVM&) -> kirito::Handle {
            throw kirito::KiritoError("module '" + std::string(name) + "' is disabled while fuzzing");
        });
}

}  // namespace kirito_fuzz
