// path.chmod sets the exact POSIX permission bits. C++ because no Kirito API reads permission bits back, so
// only std::filesystem can check what chmod wrote. The rest of the io/path file checks, chmod's return values
// included, are tests/scripts/io_lines_seek_append_and_path_operations.ki.
#include <filesystem>
#include <string>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

int main() {
    namespace fs = std::filesystem;
    KiritoVM vm;
    const fs::path dir = fs::temp_directory_path() / "kirito_io_chmod_test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::string f = (dir / "perm.txt").generic_string();
    const std::string base = "var io = import(\"io\")\nvar path = import(\"path\")\nvar p = \"" + f + "\"\n";

    vm.runSource(base + "with io.open(p, \"w\") as fh:\n    fh.write(\"x\")\ndiscard path.chmod(p, 0o600)\n");
    auto perm = fs::status(f).permissions();
    CHECK((perm & fs::perms::owner_all) == (fs::perms::owner_read | fs::perms::owner_write));
    CHECK((perm & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none);

    vm.runSource(base + "discard path.chmod(path = p, mode = 0o755)\n");
    perm = fs::status(f).permissions();
    CHECK((perm & fs::perms::owner_all) == fs::perms::owner_all);
    CHECK((perm & fs::perms::group_exec) == fs::perms::group_exec);
    CHECK((perm & fs::perms::others_write) == fs::perms::none);

    fs::remove_all(dir);
    return RUN_TESTS();
}
