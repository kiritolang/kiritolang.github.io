// path.gettempdir's choice when no candidate is usable (firstTempDirectory). C++ because on POSIX the default
// /tmp always exists, so Kirito code cannot reach that error. The rest:
// tests/scripts/path_gettempdir_takes_the_first_existing_directory.ki; path.chmod's bits are
// tests/scripts/path_chmod_sets_permission_bits.ki.
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

int main() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "kirito_io_tempdir_test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::string f = (dir / "file.txt").generic_string();
    std::ofstream(f) << "x";

    // firstTempDirectory: the first candidate that is an existing directory, verbatim; else an error naming each.
    const std::string sub = (dir / "sub").generic_string();
    fs::create_directories(sub);
    const std::string missing = (dir / "missing").generic_string();
    using C = std::vector<TempDirectoryCandidate>;
    CHECK(firstTempDirectory("gettempdir", C{{"TMPDIR", sub}, {"TMP", f}}) == sub);
    CHECK(firstTempDirectory("gettempdir", C{{"TMPDIR", std::nullopt}, {"TMP", ""}, {"TEMP", f},
                                             {"the default", sub}}) == sub);
    CHECK_THROWS_MSG(firstTempDirectory("fasttemp", C{{"TMPDIR", missing}, {"TMP", std::nullopt}, {"TEMP", ""},
                                                      {"the default", f}}),
                     ("fasttemp: none of these is an existing directory: TMPDIR ('" + missing +
                      "'), TMP (not set), TEMP (''), the default ('" + f + "')").c_str());
    CHECK_THROWS_MSG(firstTempDirectory("gettempdir", C{{"the default", std::nullopt}}),
                     "gettempdir: none of these is an existing directory: the default (not set)");

    fs::remove_all(dir);
    return RUN_TESTS();
}
