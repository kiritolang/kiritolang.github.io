// wide_compat.hpp: the one conversion between UTF-8 text and the system's own (UTF-16 on Windows). C++ because these
// helpers have no Kirito surface of their own: a program sees them only through the path, io and sys functions
// (tests/scripts/non_ascii_names_values_and_arguments_round_trip.ki), and no Kirito String can hold the unpaired
// surrogate whose detection is checked here.
#include <filesystem>
#include <fstream>
#include <string>

#include "../check.hpp"
#include "kirito/wide_compat.hpp"

using namespace kirito;
namespace fs = std::filesystem;

int main() {
    using widecompat::firstUnpairedSurrogate;
    const auto npos = std::wstring_view::npos;
    const std::wstring smile{wchar_t(0xD83D), wchar_t(0xDE00)};   // U+1F600 as a surrogate pair
    CHECK(firstUnpairedSurrogate(L"") == npos);
    CHECK(firstUnpairedSurrogate(L"plain text") == npos);
    CHECK(firstUnpairedSurrogate(smile) == npos);
    CHECK(firstUnpairedSurrogate(L"a" + smile + L"b" + smile) == npos);
    CHECK(firstUnpairedSurrogate(std::wstring{wchar_t(0xD800)}) == 0);                  // a high one at the end
    CHECK(firstUnpairedSurrogate(std::wstring{L'a', wchar_t(0xDC00)}) == 1);            // a low one first
    CHECK(firstUnpairedSurrogate(std::wstring{wchar_t(0xD800), L'x'}) == 0);            // a high one, no low after
    CHECK(firstUnpairedSurrogate(std::wstring{wchar_t(0xD800), wchar_t(0xD800), wchar_t(0xDC00)}) == 0);
    CHECK(firstUnpairedSurrogate(smile + std::wstring{wchar_t(0xDFFF)}) == 2);          // a low one after a pair
    CHECK(firstUnpairedSurrogate(std::wstring{wchar_t(0xD7FF), wchar_t(0xE000)}) == npos);   // the neighbours

    // A path made from UTF-8 text names the same file, and gives the same text back, on every platform.
    const std::string name = "wide_compat_ünïcödé_☃_日本_🎉.txt";
    const fs::path p = widecompat::pathOf(name);
    CHECK(widecompat::pathText(p, "the test file") == name);
    const fs::path dir = fs::temp_directory_path() / widecompat::pathOf("kirito_wide_compat_☃");
    fs::remove_all(dir);
    fs::create_directories(dir);
    { std::ofstream(dir / p) << "x"; }
    bool found = false;
    for (const auto& e : fs::directory_iterator(dir))
        found = found || widecompat::pathText(e.path().filename(), "a listed name") == name;
    CHECK(found);
    CHECK(fs::remove_all(dir) == 2);
    return RUN_TESTS();
}
