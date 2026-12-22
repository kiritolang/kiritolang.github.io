#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#  define ENV_SEP ";"
#else
#  define ENV_SEP ":"
#endif

#include "kirito.hpp"
#include "kirito/cli_paths.hpp"
#include "kirito/version.hpp"

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <io.h>
#  include <fcntl.h>
#  include <shellapi.h>
#endif

// To add a new module to the interpreter: #include its header and call vm.install<Module>().
// (The bundled stdlib is already registered by the VM; this is where a user wires in their own.)
//   #include "mymodule.hpp"
//   vm.install<MyModule>();

namespace {

#ifdef _WIN32
// Put the Windows console into UTF-8 mode for the program's lifetime, so Kirito's Unicode output
// (code-point strings, etc.) renders correctly instead of as mojibake, and restore it on exit. On
// non-Windows this is unnecessary (terminals are already UTF-8).
struct ConsoleUtf8 {
    UINT out_, in_;
    ConsoleUtf8() : out_(GetConsoleOutputCP()), in_(GetConsoleCP()) {
        SetConsoleOutputCP(CP_UTF8);
        SetConsoleCP(CP_UTF8);
    }
    ~ConsoleUtf8() { SetConsoleOutputCP(out_); SetConsoleCP(in_); }
};
#endif

#ifdef _WIN32
// The command line as UTF-8 arguments; an argument with no UTF-8 form (an unpaired surrogate) throws.
std::vector<std::string> utf8CommandLine() {
    int n = 0;
    const std::unique_ptr<LPWSTR, decltype(&::LocalFree)> wide(::CommandLineToArgvW(::GetCommandLineW(), &n), &::LocalFree);
    if (!wide) throw kirito::KiritoError("the command line could not be read (CommandLineToArgvW failed)");
    std::vector<std::string> out;
    for (int i = 0; i < n; ++i)
        out.push_back(kirito::widecompat::toUtf8(wide.get()[i], "command line word " + std::to_string(i)));
    return out;
}
#endif

// A variable of the environment as text, empty when it is not set (an empty value counts as unset).
std::string environmentValue(const std::string& name) {
    return kirito::readEnvironmentVariableLocked(name).value_or(std::string());
}

void usage() {
    std::cout << "kirito (ki) - a high-level scripting language\n"
                 "usage: ki [options] [file.ki [args...]]\n"
                 "  with no file, starts an interactive REPL\n"
                 "options:\n"
                 "  --lib <dir>   add a directory to the module import path (repeatable)\n"
                 "  -w, --no-warn disable static-analysis warnings\n"
                 "  --no-inline   disable the compile-time function-inlining transform (for debugging)\n"
                 "  --gc-stats    print generational-GC statistics to stderr on exit\n"
                 "  --gc-threshold <n>  collect every n allocations (default: adaptive); n=1 stresses the GC\n"
                 "  -v, --version print the Kirito version and exit\n"
                 "  -h, --help    show this help\n"
                 "environment:\n"
                 "  KIRITO_PATH   extra import directories (PATH-style, " ENV_SEP "-separated)\n"
                 "  KIRITO_GC_THRESHOLD  same as --gc-threshold (stresses barrier coverage across a run)\n"
                 "  KIRITO_NO_INLINE     same as --no-inline (disables the inline transform)\n"
                 "  KIRITO_HASH_SEED     fixes the Dict/Set hash seed (decimal or 0x hex), for debugging\n"
                 "  packages installed by kpm under ~/.kirito/packages are importable directly\n";
}


// One line of typed source, without its line ending. A source file's CRLF becomes LF in the lexer, and the REPL
// reads source the same way: on Windows standard input is binary (see main), so every line from the console or a
// pipe ends in '\r', which would hide a block's ':' and make a blank line not blank.
std::string withoutCarriageReturn(std::string line) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    return line;
}

// Ctrl-Z then Enter, the end of input on Windows. A binary console delivers it as the character 0x1A, so it is
// recognized here; on any platform such a line holds no source.
bool endsInput(const std::string& line) { return !line.empty() && line[0] == '\x1a'; }

#ifdef _WIN32
constexpr const char* kExitKey = "Ctrl-Z then Enter";
#else
constexpr const char* kExitKey = "Ctrl-D";
#endif

int repl(kirito::KiritoVM& vm) {
    std::cout << "Kirito (ki) " << kirito::kVersion << " REPL - " << kExitKey << " to exit\n";
    std::string line;
    while (std::cout << ">>> " && std::getline(std::cin, line)) {
        line = withoutCarriageReturn(std::move(line));
        if (endsInput(line)) break;
        if (line.empty()) continue;

        // Multiline blocks: if a line opens an indented suite (ends with ':', ignoring trailing
        // spaces and a trailing comment), keep reading with a continuation prompt until a blank
        // line, then evaluate the whole buffer. This lets `Function():`, `if`, `for`, `class`, etc.
        // be typed interactively instead of erroring on the missing indented block.
        auto opensBlock = [](const std::string& s) {
            std::size_t end = s.size();
            bool inStr = false;
            char q = 0;
            std::size_t comment = std::string::npos;
            for (std::size_t i = 0; i < s.size(); ++i) {  // find an unquoted '#'
                char c = s[i];
                // A backslash in a string shields the next character, as in the lexer (raw strings too).
                if (inStr) { if (c == '\\') ++i; else if (c == q) inStr = false; }
                else if (c == '"' || c == '\'') { inStr = true; q = c; }
                else if (c == '#') { comment = i; break; }
            }
            if (comment != std::string::npos) end = comment;
            while (end > 0 && (s[end - 1] == ' ' || s[end - 1] == '\t')) --end;
            return end > 0 && s[end - 1] == ':';
        };

        std::string source = line;
        bool ended = false;   // Ctrl-Z inside a block: run what was typed, then stop, as at the end of input
        if (opensBlock(line)) {
            std::string more;
            while (std::cout << "... " && std::getline(std::cin, more)) {
                more = withoutCarriageReturn(std::move(more));
                ended = endsInput(more);
                if (more.empty() || ended) break;  // a blank line ends the block
                source += "\n" + more;
            }
        }

        try {
            kirito::Handle result = vm.runRepl(source);
            if (vm.arena().deref(result).kind() != kirito::ValueKind::None)
                std::cout << vm.stringify(result) << "\n";
        } catch (const kirito::KiritoError& e) {
            std::cerr << "error: " << e.message() << " (line " << e.span.line << ":" << e.span.col << ")\n";
        } catch (const std::exception& e) {
            std::cerr << "error: " << e.what() << "\n";  // e.g. an uncaught std::bad_alloc from a native
        }
        if (ended) break;
    }
    std::cout << "\n";
    return 0;
}

}  // namespace

// A collection threshold is a count from 1 to what the VM can pin; anything else is a usage error, not a silent
// default. Parsed as a size_t, so the limit and its message are the same whatever the width of `long`.
static bool parseGcThreshold(const std::string& text, const char* source, std::optional<std::size_t>& threshold) {
    const char* end = text.data() + text.size();
    std::size_t n = 0;
    const auto [stop, error] = std::from_chars(text.data(), end, n);
    const bool tooLarge = error == std::errc::result_out_of_range;   // n is left 0 then
    if (stop != end || (n == 0 && !tooLarge) || (error != std::errc() && !tooLarge)) {
        std::cerr << "ki: " << source << " needs a positive number, got '" << text << "'\n";
        return false;
    }
    if (tooLarge || n > kirito::KiritoVM::maxGcThreshold()) {
        std::cerr << "ki: " << source << " is at most " << kirito::KiritoVM::maxGcThreshold() << ", got '" << text
                  << "'\n";
        return false;
    }
    threshold = n;
    return true;
}

// A hash seed is decimal or 0x hex, the whole of `text`, from 0 to 2**64 - 1. strtoull would accept a prefix
// ("42x"), a sign ("-1" wraps), spaces and octal ("010"), and saturate past the range, all silently.
static std::optional<std::uint64_t> parseHashSeed(std::string_view text) {
    const bool hex = text.starts_with("0x") || text.starts_with("0X");
    const std::string_view digits = hex ? text.substr(2) : text;
    std::uint64_t seed = 0;
    const auto [stop, error] = std::from_chars(digits.data(), digits.data() + digits.size(), seed, hex ? 16 : 10);
    if (digits.empty() || error != std::errc() || stop != digits.data() + digits.size()) return std::nullopt;
    return seed;
}

int main(int argc, char** argv) {
#ifdef _WIN32
    ConsoleUtf8 utf8Console;  // UTF-8 console for the duration of the program
    // Put the standard streams in BINARY mode: the C runtime otherwise translates '\n' <-> "\r\n" and
    // treats Ctrl-Z (0x1A) as EOF on stdin, which corrupts byte-exact I/O — notably a binary payload
    // piped through a child `ki` via sys.createprocess, and any io.read()/io.write() of raw bytes.
    // Kirito std I/O is then LF-clean and byte-transparent, matching POSIX; readLine() strips a
    // trailing '\r' so CRLF console/pipe input still yields clean lines (see stdlib_io.hpp).
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
    // Rebuild argv as UTF-8 from the wide command line. The CRT's narrow argv is decoded in the ANSI
    // codepage, which mangles any non-ASCII argument or path (e.g. a Unicode arg forwarded by
    // sys.createprocess, or a Unicode script path). Everything below treats argv as UTF-8.
    std::vector<std::string> wideArgs;
    std::vector<char*> wideArgv;
    try {
        wideArgs = utf8CommandLine();
    } catch (const kirito::KiritoError& e) {
        std::cerr << "ki: " << e.message() << "\n";
        return 2;
    }
    for (auto& s : wideArgs) wideArgv.push_back(s.data());
    argc = static_cast<int>(wideArgv.size());
    argv = wideArgv.data();
#endif
    std::vector<std::string> libs;
    std::string file;
    std::vector<std::string> scriptArgs;
    bool warnings = true;
    bool gcStats = false;
    bool inlining = true;   // --no-inline / KIRITO_NO_INLINE disables the compile-time inline transform
    std::optional<std::size_t> gcThreshold;  // none = leave the VM's adaptive default

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (!file.empty()) {  // everything after the script name belongs to the script
            scriptArgs.push_back(arg);
        } else if (arg == "--lib" || arg.rfind("--lib=", 0) == 0) {
            // An empty directory ("--lib=", --lib "") would silently add one that is no directory at all.
            const bool separate = arg == "--lib";
            if (separate && ++i >= argc) { std::cerr << "ki: --lib needs a directory\n"; return 2; }
            std::string dir = separate ? std::string(argv[i]) : arg.substr(6);
            if (dir.empty()) { std::cerr << "ki: --lib needs a directory\n"; return 2; }
            // A file or a missing directory there would be searched and never found anything: a typo, reported.
            // (KIRITO_PATH, a list kept in the environment, skips a missing entry instead.)
            std::error_code ec;
            const std::filesystem::path libPath = kirito::widecompat::pathOf(dir);
            if (!std::filesystem::exists(libPath, ec)) {
                std::cerr << "ki: --lib needs a directory, got '" << dir << "', which does not exist\n";
                return 2;
            }
            if (!std::filesystem::is_directory(libPath, ec)) {
                std::cerr << "ki: --lib needs a directory, got '" << dir << "', which is not one\n";
                return 2;
            }
            libs.push_back(std::move(dir));
        } else if (arg == "--no-warn" || arg == "-w") {
            warnings = false;
        } else if (arg == "--no-inline") {
            inlining = false;
        } else if (arg == "--gc-stats") {
            gcStats = true;
        } else if (arg == "--gc-threshold") {
            if (++i >= argc) { std::cerr << "ki: --gc-threshold needs a number\n"; return 2; }
            if (!parseGcThreshold(argv[i], "--gc-threshold", gcThreshold)) return 2;
        } else if (arg.rfind("--gc-threshold=", 0) == 0) {
            if (!parseGcThreshold(arg.substr(15), "--gc-threshold", gcThreshold)) return 2;
        } else if (arg == "-h" || arg == "--help") {
            usage();
            return 0;
        } else if (arg == "-v" || arg == "--version") {
            std::cout << "ki (Kirito) " << kirito::kVersion << "\n";
            return 0;
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "ki: unknown option '" << arg << "'\n";
            return 2;
        } else {
            file = arg;
        }
    }

    // The CLI runs every VM through a dispatcher, so the `parallel` module (spawn/Queue/...) is
    // available and worker VMs inherit the same import paths. A bare embedded KiritoVM has no
    // dispatcher and thus no `parallel` module — multiprocessing is a dispatcher-provided capability.
    // KIRITO_HASH_SEED fixes the Dict/Set bucket seed of every VM, read here once, before any worker can run
    // sys.setenv. Like KIRITO_GC_THRESHOLD, an empty value counts as unset and an invalid one is a usage error.
    std::optional<std::uint64_t> hashSeed;
    std::string hashSeedEnv, noInlineEnv, homeEnv, kiritoPathEnv, gcThresholdEnv;
    try {
        hashSeedEnv = environmentValue("KIRITO_HASH_SEED");
        noInlineEnv = environmentValue("KIRITO_NO_INLINE");
#ifdef _WIN32
        homeEnv = environmentValue("USERPROFILE");
#else
        homeEnv = environmentValue("HOME");
#endif
        kiritoPathEnv = environmentValue("KIRITO_PATH");
        gcThresholdEnv = environmentValue("KIRITO_GC_THRESHOLD");
    } catch (const kirito::KiritoError& e) {
        std::cerr << "ki: " << e.message() << "\n";
        return 2;
    }
    if (const std::string& env = hashSeedEnv; !env.empty()) {
        hashSeed = parseHashSeed(env);
        if (!hashSeed) {
            std::cerr << "ki: KIRITO_HASH_SEED needs a decimal or 0x hex number from 0 to 18446744073709551615, got '"
                      << env << "'\n";
            return 2;
        }
    }
    kirito::KiritoDispatcher dispatcher(hashSeed);
    kirito::KiritoVM& vm = dispatcher.mainVM();
    // Inlining transform: an explicit --no-inline wins; otherwise KIRITO_NO_INLINE (any non-empty value)
    // disables it for a whole run. A debug/observability switch only — it never changes results, just
    // whether calls are inlined; the language rules that make inlining sound are always enforced.
    // Route through the dispatcher so the flag reaches worker VMs too (configureVM), not just the main
    // VM — otherwise a `parallel` task would silently recompile with inlining left on.
    if (!inlining || !noInlineEnv.empty()) dispatcher.setInliningEnabled(false);
    // Import search order (after the built-in modules, which always come first): the script's own directory, so a
    // program finds its sibling modules wherever it is run from; the current directory; --lib; KIRITO_PATH; kpm packages.
    if (const std::filesystem::path script = kirito::widecompat::pathOf(file); !file.empty() && script.has_parent_path())
        dispatcher.addLibPath(kirito::widecompat::pathText(script.parent_path(), "the script's directory"));
    dispatcher.addLibPath(".");
    for (const auto& l : libs) dispatcher.addLibPath(l);

    // Environment-contributed import paths: KIRITO_PATH plus the per-user package directory that
    // `kpm` installs into (and each package sub-directory), so installed packages are importable
    // without an explicit --lib. See src/kirito/cli_paths.hpp.
#ifdef _WIN32
    const char pathSep = ';';
#else
    const char pathSep = ':';
#endif
    for (const auto& d : kirito::environmentLibPaths(kiritoPathEnv, homeEnv, pathSep))
        dispatcher.addLibPath(d);

    // GC threshold: an explicit --gc-threshold wins; otherwise KIRITO_GC_THRESHOLD lets a whole test
    // run (examples, big projects, the suite) execute under an aggressive fixed threshold — the
    // write-barrier soak, since a missed barrier surfaces as a wrong result or an ASan use-after-free.
    if (!gcThreshold) {
        if (!gcThresholdEnv.empty() && !parseGcThreshold(gcThresholdEnv, "KIRITO_GC_THRESHOLD", gcThreshold))
            return 2;
    }
    if (gcThreshold) dispatcher.setGcThreshold(*gcThreshold);

    // Print the generational-GC statistics gathered over this run (the `--gc-stats` yardstick).
    auto reportGcStats = [&]() {
        if (!gcStats) return;
        std::cerr << "gc-stats: minor=" << vm.gcMinorCount()
                  << " (" << static_cast<double>(vm.gcMinorNanos()) / 1e6 << " ms)"
                  << "  major=" << vm.gcMajorCount()
                  << " (" << static_cast<double>(vm.gcMajorNanos()) / 1e6 << " ms)"
                  << "  live=" << vm.liveCount()
                  << "  young=" << vm.youngCount()
                  << "  capacity=" << vm.arenaCapacity() << "\n";
    };

    // Data that cannot be written any more (a full disk) must not end in a successful exit.
    auto finish = [&vm](int code) { return kirito::flushOutput(vm) ? code : 1; };

    if (file.empty()) return finish(repl(vm));

    std::error_code ec;
    const std::filesystem::path scriptPath = kirito::widecompat::pathOf(file);

    std::ifstream in(scriptPath, std::ios::binary);   // the lexer handles line endings (see importModule)
    if (!in || std::filesystem::is_directory(scriptPath, ec)) {   // a directory opens, but reads as empty
        std::cerr << "ki: cannot open '" << file << "'\n";
        return 1;
    }
    std::stringstream buffer;
    buffer << in.rdbuf();

    try {
        vm.setArgs(scriptArgs);  // bound as `arglist` in every module scope
    } catch (const kirito::KiritoError& e) {
        std::cerr << "ki: " << e.message() << "\n";
        return 2;
    }

    // Static analysis (non-fatal warnings) before execution: parse once, lint, print to stderr.
    if (warnings) {
        try {
            kirito::Parser parser(kirito::Lexer(buffer.str()).tokenize());
            kirito::ast::Program program = parser.parseProgram();
            kirito::Analyzer analyzer(kirito::builtinCallCheck(vm));
            for (const auto& w : kirito::formatWarnings(analyzer.analyze(program), file))
                std::cerr << w << "\n";
        } catch (const kirito::KiritoError&) {
            // A parse error here will be reported (with its span) by runSource below; skip linting.
        }
    }

    try {
        vm.runSource(buffer.str(), file);
    } catch (const kirito::KiritoError& e) {
        // Prefer the file the error was tagged with (e.g. an imported module), falling back to the
        // entry script when the error carries no location of its own. Print the call-chain
        // traceback first (when the error unwound through function frames), then the error line.
        const std::string& where = e.file.empty() ? file : e.file;
        std::cerr << kirito::formatTraceback(e.traceback);
        std::cerr << where << ":" << e.span.line << ":" << e.span.col << ": error: " << e.message() << "\n";
        reportGcStats();
        return finish(1);
    } catch (const std::exception& e) {
        // A native that throws a std::exception the user didn't catch (e.g. std::bad_alloc) must not
        // call std::terminate — report it and exit non-zero like any other error.
        std::cerr << file << ": error: " << e.what() << "\n";
        reportGcStats();
        return finish(1);
    }
    reportGcStats();
    return finish(0);
}
