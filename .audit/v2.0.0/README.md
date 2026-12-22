# Audit round v2.0.0

A full audit of the unreleased 2.0.0: the whole C++ and Kirito code base and the diff since 1.17.1. The version
stays 2.0.0.

## Method

Seven auditors worked in parallel, one per area, on binaries built for them (release, and ASan + UBSan, also with
`KIRITO_GC_THRESHOLD=1`). A finding counted only with a program, or a use of the C++ API, that shows the wrong
behaviour. Each fix was made in a separate source tree, reviewed, merged into `claude-branch` and covered by a
regression test named for the symptom.

Three comparisons found what the test suite had missed:

- the same program with inlining and with `--no-inline`, where names collide;
- the cost of every iterable consumer and library function at n, 2n and 4n;
- the self-hosted interpreter against the native one. Writing the behaviour a second time exposed wrong native
  behaviour as well as gaps in the self-host.

Documentation was checked in both directions by separate agents: every statement against the implementation, and
every public name, message and C++ API member against the documentation.

A second pass (A8) reviewed the tests themselves: six reviewers, one per area, asked of every public function
whether its success, failure and edge paths are run and whether the result is compared with the docs or an
independent oracle (CPython, glibc, RFC vectors, Python models), and wrote the missing tests. A gcov run of the whole
golden and error suite (`tools/scripts/coverage.sh`) then listed the interpreter lines no test executes; each got a
test or a recorded reason.

## Reports

| Report | Area |
|---|---|
| [`A1`](scan/A1_parallel_cpp_api_platform_tests.md) | `parallel`, C++ API, platform layers, quality of the tests |
| [`A2`](scan/A2_compiler_inliner_vm.md) | front end, compiler, inliner, VM, command line |
| [`A3`](scan/A3_gc_containers_iterators.md) | garbage collector, containers, iterators, equality and hashing |
| [`A4`](scan/A4_serde_compress_regex_io_net.md) | serialization, compression, regex, files, processes, network, crypto |
| [`A5`](scan/A5_ki_stdlib_examples.md) | standard library written in Kirito, example programs |
| [`A6`](scan/A6_numerics.md) | numbers, BigInt, random, matrix, tensor |
| [`A7`](scan/A7_kpm_installers.md) | kpm and the installers |
| [`A8`](scan/A8_core_language.md) | test review: core language ([types](scan/A8_builtin_types.md), [numerics](scan/A8_numerics.md), [data formats](scan/A8_data_formats_ki_modules.md), [system and network](scan/A8_system_network.md), [test infrastructure](scan/A8_test_infrastructure.md), [coverage record](scan/A8_coverage_record.md)) |

[`FINDINGS.md`](FINDINGS.md) says what became of each finding. File and line numbers in the reports refer to the
source at the time of the audit.

## Not run here

The round ran on one 64-bit Linux machine (WSL2). These were never executed, and need a person with the platform:

- **Windows itself.** The Windows binaries were tested only under Wine (64-bit, and the 32-bit Wine set up by
  `tools/scripts/setup_x86.sh`). Starting a process goes through Wine's own `cmd`, and DNS through Wine's resolver.
- **`install.ps1`.** There is no PowerShell here.
- **macOS.** Kirito has no macOS build in the release set.
- **Windows file names and environment values outside ASCII on a real console.** Covered under Wine by
  goldens; the system code page of a real Windows installation (and a non-UTF-8 console) was not tried.
- **The nightly workflow.** The change to `.github/workflows/nightly.yml` (six-variant gate, 32-bit toolchain step, longer
  timeout) could not be pushed from here and was handed to the maintainer as a patch; it has not run on GitHub's runners.
