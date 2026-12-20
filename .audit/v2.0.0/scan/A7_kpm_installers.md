# v2.0.0: kpm deep audit

Scope: `kpm/kpm.ki`, its interplay with `install.sh` / `install.ps1`, its tests and `docs/pages/04-packages.md`.
Method: the real kpm under `ki`, HOME in a scratch folder, a local HTTP server that gives hostile answers. Every
fixed finding was reproduced against the old kpm.ki first. `KPM_VERSION` 1.5.0 -> 1.6.0 (`update-kpm` distributes
a copy only when its version is higher). Line numbers refer to the fixed file.

## Findings in kpm

| Id | Sev | Where (kpm/kpm.ki) | Symptom | Status |
|---|---|---|---|---|
| P-1 | HIGH | tokenOrigins 141 | the token went to any host named `*github*`/`*gitlab*` and any `github+`/`gitlab+` URL, also one from a package's dependencies, also over http | fixed: public https hosts only, others by `$KPM_TOKEN_HOSTS` |
| P-2 | HIGH | request 200 | a redirect to another host carried GitLab's PRIVATE-TOKEN | fixed |
| P-3 | HIGH | request 200 | a redirect loop or a 3xx body (HTML) was installed as a module, exit 0 (`r.ok` is true for 1xx-3xx) | fixed: only 200 counts |
| P-4 | HIGH | installResolved 897, swapIn 533 | failed or killed install left mixed files; a later `install pkg@old` said "already up to date" | fixed: staging + rename + rollback + recovery |
| P-5 | HIGH | cmdSelfUpdate 1188 | `update-kpm` replaced kpm with any answer: login page, empty body, a file the installed ki cannot parse | fixed: must be a versioned kpm that runs; atomic |
| P-6 | MED | swapIn 533 | an update kept modules the new version dropped | fixed |
| P-7 | MED | cmdUpdate 1102, settleRequest 859 | `update --all` failed for ever once a dependent moved to another major of its dependency | fixed |
| P-8 | MED | installResolved 897 | `install p@1.0.0`, then `p@^1.0.0`: the new constraint was not recorded | fixed |
| P-9 | MED | resolvePlan 693 | a dependency of a rejected version was installed | fixed |
| P-10 | MED | resolvePlan 693 | passes x packages x tags: 90-package chain with 200 tags 94.8 s | fixed: 2.6 s |
| P-11 | MED | moduleImportName 451 | names used dots, but `import` uses slashes: docs example `import("extra.util")` fails; false and missed collisions (`a/x`) | fixed |
| P-12 | MED | parseSource 307 | `GitHub.com/o/r` built `https://GitHub.com/api/v3` | fixed |
| P-13 | MED | sourceKey 565 | `Bob/lib` and `bob/lib` refused as two packages with one name | fixed |
| P-14 | MED | readRecord 940 | a record without a field made `list`, `outdated`, `update` crash with a traceback | fixed; `list` warns |
| P-15 | MED | allowOnly 1295 | unknown arguments ignored: `update-ki --help` performed the update | fixed |
| P-16 | MED | cmdUpgradeKi 1213 | a release tag that is no version skipped the version check; no `tag_name` gave a traceback | fixed |
| P-17 | LOW | validateManifest 253 | terminal escapes in name/version/module printed raw | fixed |
| P-18 | LOW | netTimeout 170 | a bad `KPM_TIMEOUT` silently meant 30 | fixed |
| P-19 | LOW | srcTags 424 | tags past 10,000 silently ignored | fixed: error |
| P-20 | LOW | cmdOutdated 1152 | "all packages are up to date" after failed checks; stale for ever when the manifest lags behind its tag | fixed |
| P-21 | LOW | srcRawUrl 442 | `#`, `?`, `%`, space not encoded in refs/module paths; `..` in refs accepted | fixed |
| P-22 | LOW | dispatch | uncaught tracebacks (no HOME, read-only folders) instead of `kpm: <reason>` | fixed |
| P-23 | LOW | replaceFile 1017 | Windows: if the second rename failed, no ki was left | fixed, NOT run on Windows |
| P-24 | LOW | installResolved 897 | a deleted module file was still "up to date" | fixed |
| P-25 | LOW | validateResolved 808 | a hand-made directory in packages/ was overwritten | fixed: refused |

## Needs a decision

| Id | Sev | Question | Recommendation |
|---|---|---|---|
| D-1 | MED | installing B may move A off the version the user pinned (A@2.0.0 -> 1.0.0). A warning is now printed. | make it a conflict, like the reverse-dependency check |
| D-2 | MED | no content hashes, no commit pin, no lock file: a moved tag is not noticed, a branch can move between manifest and modules | record the commit id and SHA-256 of each module; later a lock file |
| D-3 | LOW | no lock between processes: 160 parallel installs: 0 torn packages, 7 loud failures; versions are not checked across runs | keep; documented |
| D-4 | MED | `update-ki --force` both reinstalls and skips the checksum | verify whenever SHA256SUMS exists; separate `--no-verify` |
| D-5 | MED | `update-kpm` and the installers take kpm.ki from `main`, ki from the last release | take both from the same release tag |
| D-6 | LOW | SHA256SUMS comes from the same release as the binary: integrity, not authenticity | sign releases |

## Reported: other owners

Native (src/), reproduced:
- N-1 HIGH: `net.get` returns a truncated body as success. `Content-Length: 1000` with 10 bytes sent, or a chunked
  body without its last chunk: status 200, 10 bytes. Also on an unclean TLS close (comment in stdlib_net.hpp),
  read from the code, not run. Through kpm a cut-off module is installed. Should throw.
- N-2 HIGH: `File.flush()` and `File.close()` ignore write errors. `var f = io.open("/dev/full", "w")`,
  `f.write("data")`, `f.flush()`, `f.close()`: nothing is thrown. On a full disk kpm can install a short file.
- N-3 MED: `semver` ranges accept `x-feature`, `v-next`, `*-foo` (match every version) and `1.0-maintenance`
  (matches 1.0.x), also `0x10`. `kpm install o/r@x-feature` installs the highest tag, not the branch. node-semver
  rejects them.
- N-4 LOW: the HTTP client sends a URL's `#fragment` to the server.

Installers:
- I-1 HIGH: install.sh `download_release` and install.ps1 `Download-Release` do not check SHA256SUMS (update-ki does).
- I-2 HIGH: install.sh downloads straight onto `$BIN_DIR/ki`: a failed or garbage download destroys a working ki
  (reproduced with a fake curl). install.ps1 does the same (read, not run). Download to a temporary file, verify, rename.
- I-3 MED: `--ref` that does not exist falls back to the default branch (install.sh and install.ps1), silently
  building something else.
- I-4 MED: `--bin-dir relative` writes a launcher with relative paths: `kpm` from another directory exits 127. The
  same for `$`, a quote or a backtick in the path (expanded by the launcher's double quotes).
- I-5 LOW: `--bin-dir` / `--ref` without a value: `2: parameter not set`.
- I-6 LOW: the launcher comment names `sys.executable`; it is `path.executable`.

## Verified correct
- Path traversal: `..`, absolute, drive letters, NUL, CR/LF in names, modules and `remove` arguments write nothing outside.
- `update-ki`: wrong checksum, unlisted asset, missing SHA256SUMS, read-only folder keep the old binary and leave no
  `.new`; no downgrade without `--force`; result executable.
- Asset names for linux x64 and x86 (run with the 64- and 32-bit ki).
- Homes with spaces, newline, non-ASCII letters, not yet existing, relative, read-only, unset.
- Deeply nested JSON, wrong JSON types, garbage HTTP, stalled host, cycles, self-dependency, conflicts.
- Binary-exact module content. GitHub's bearer token did not follow redirects to another host.
- 40 installs killed at 4-82 ms: never a torn package. kpm 1.6.0 also runs on ki 1.17.1.

## Not checked
- Windows (kpm.cmd, rename of running ki.exe, reserved names such as `NUL`, `:` in names, names differing only in
  case). The dropped `^` in cmd.exe is documented from knowledge of cmd, not run.
- Real GitHub/GitLab, real TLS, GitHub Enterprise raw addresses.
- A genuinely full disk; only /dev/full.
- tests/unit/test_kpm.cpp was not compiled (no builds allowed). 71 of its assertions were extracted and run through ki: 71 pass.

## Accepted limits
100 resolver passes (a chain of 120 fails with a clear error); orphaned dependencies are not removed; HTTP bodies over
256 MiB are refused by `net`.

## Tests
`tests/kpm_integration.py`: 76 -> 154 checks (sections 17-27); optional second argument: another kpm.ki. Before the fixes
76/76. After: 154/154 on ki-release, ki-release32, ki-asan, ki-asan-notls, ki-asan32, ki-tsan and ki 1.17.1. The old
kpm.ki fails 16 of the new checks, then the script aborts in section 19; later findings were shown with the scratch
scripts p1-p5. Doc examples: 252 run, 0 failed.
