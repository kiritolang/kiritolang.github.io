// The usage rules of the C++ API that cannot throw — adding to a RootScope that is not the innermost, and destroying
// AuxRoots out of reverse order — abort the process with "kirito: invariant violated: <rule>" in EVERY build. They were
// `assert`s, which NDEBUG (CMake's Release build type, the shipped configuration) compiled out, leaving the misuse as
// undefined behaviour. This TU defines NDEBUG itself (and is built without the shared precompiled header, see
// tests/CMakeLists.txt), so it proves the checks survive it.
//
// Why C++ and not a .ki test: RootScope and AuxRoots are C++ classes with no Kirito spelling. Why a child process: the
// expected outcome is an abort, and this framework has no death tests, so the test re-runs its own executable with a
// scenario name and checks the child's exit status and standard error.
#ifndef NDEBUG
#define NDEBUG 1
#endif
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <random>
#include <string>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

namespace {

int scenario(const std::string& name) {
    KiritoVM vm;
    if (name == "rootscope") {
        RootScope outer(vm);
        RootScope inner(vm);
        outer.add(vm.makeString("to the outer scope from inside the inner one"));
    } else if (name == "auxroots") {
        auto first = std::make_unique<AuxRoots<1>>(vm);
        auto second = std::make_unique<AuxRoots<1>>(vm);
        first.reset();                                    // the older one first: out of reverse order
    } else if (name == "correct") {                       // the same objects used by the rules: no abort
        RootScope outer(vm);
        outer.add(vm.makeString("outer"));
        {
            RootScope inner(vm);
            inner.add(vm.makeString("inner"));
        }
        outer.add(vm.makeString("outer again"));
        auto first = std::make_unique<AuxRoots<1>>(vm);
        auto second = std::make_unique<AuxRoots<1>>(vm);
        second.reset();
        first.reset();
    } else {
        return 3;
    }
    return 0;
}

struct ChildResult {
    int status;
    std::string err;
};

ChildResult runChild(const std::string& self, const std::string& name, const std::filesystem::path& errFile) {
    std::string cmd = "\"" + self + "\" " + name + " 2> \"" + errFile.string() + "\"";
#ifdef _WIN32
    cmd = "\"" + cmd + "\"";                              // cmd /c strips one pair of outer quotes
#endif
    const int status = std::system(cmd.c_str());
    std::ifstream in(errFile, std::ios::binary);
    return {status, std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>())};
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2) return scenario(argv[1]);
    namespace fs = std::filesystem;
    const fs::path errFile = fs::temp_directory_path() / ("kirito_invariant_" + std::to_string(std::random_device{}()) + ".err");
    const std::string self = argv[0];
    const ChildResult ok = runChild(self, "correct", errFile);
    CHECK(ok.status == 0 && ok.err.empty());
    const ChildResult rs = runChild(self, "rootscope", errFile);
    CHECK(rs.status != 0);
    // The message is the child's first line (a shell may add its own "Aborted" report after it).
    CHECK(rs.err.rfind("kirito: invariant violated: add to the innermost RootScope only\n", 0) == 0);
    const ChildResult aux = runChild(self, "auxroots", errFile);
    CHECK(aux.status != 0);
    CHECK(aux.err.rfind("kirito: invariant violated: destroy AuxRoots in reverse order only\n", 0) == 0);
    std::error_code ec;
    fs::remove(errFile, ec);
    return RUN_TESTS();
}
