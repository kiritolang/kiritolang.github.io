# Packages & kpm

`kpm` is Kirito's package manager. A **package** is a bundle of `.ki` modules published in a git
repository — there is **no central index**, you install by naming a repository. **GitHub is the
default**, but any **GitLab** repository (gitlab.com or a self-hosted instance) works too. `kpm` is
itself written in Kirito (`kpm/kpm.ki`), and the installer puts a `kpm` launcher on your `PATH`. From a source
checkout, run it as `ki kpm/kpm.ki <command>`. It downloads over HTTPS, so it needs a `ki` built with TLS, as
the published binaries are.

## Commands

```sh
kpm install owner/repo            # install from GitHub: the repository's default branch
kpm install owner/repo@main       # a literal git ref (branch / tag / commit)
kpm install owner/repo@^1.2.0     # a semver constraint -> the highest matching tag
kpm install gitlab.com/owner/repo # install from GitLab.com (also: gitlab:owner/repo)
kpm install https://gitlab.com/owner/repo@v2.0.0      # any full http(s) URL; host auto-detected
kpm install gitlab+https://git.acme.com/group/repo    # self-hosted GitLab (github+<url> for GHE)
kpm list                          # list installed packages
kpm update name ... | --all       # re-resolve + reinstall (honours each recorded constraint)
kpm outdated                      # show which installed packages have a newer version
kpm remove name ...               # uninstall
kpm where                         # print the packages directory
kpm version                       # print the kpm + ki versions
kpm update-kpm  [--force]         # update kpm itself
kpm update-ki   [--force]         # update the ki interpreter binary itself
kpm help
```

`install` and `remove` take any number of packages. Aliases:

| Command | Also |
|---|---|
| `install` | `add`, `i` |
| `remove` | `rm`, `uninstall` |
| `list` | `ls` |
| `update` | `upgrade` |
| `version` | `--version`, `-v` |
| `help` | `--help`, `-h`, or no command at all |
| `update-kpm` | `self-update`, `selfupdate` |
| `update-ki` | `upgrade-ki`, `upgrade-kirito`, `self-upgrade` |
| `--force` | `-f` |

A failed command prints `kpm: <reason>` to stderr and exits with code `1`; an unknown command exits with `2`.
Removing a package that is not installed only prints a message.

## Where packages install

Packages install under `~/.kirito/packages/<name>/` (`%USERPROFILE%\.kirito\packages` on Windows; `kpm where`
prints the directory) and are importable directly, as `import("name")`, because `ki` searches that directory
and each package in it. [Getting Started](getting-started.html#running) lists the whole search order.

Each install also writes a small `.kpm.json` record inside the package directory (the name, version, source
repository, resolved git ref, version constraint, installed modules, and dependencies) so `update`/`outdated` can re-resolve it later and a future install can
check its constraints against what this package needs — see
[Dependency resolution](#dependency-resolution-and-version-conflicts).

## The manifest (`kirito.json`)

A package repository carries a `kirito.json` manifest **at its root**:

```json
{
  "name": "mypkg",
  "version": "1.2.0",
  "modules": ["mypkg.ki", "extra/util.ki"],
  "dependencies": ["someone/dep@^1.0.0", "other/thing"]
}
```

A missing or malformed field stops the install with an error that names it. Unknown fields are ignored.

| Field | Meaning |
|---|---|
| `name` | Required. The package's name, without path separators. It installs to `~/.kirito/packages/<name>/`; name its main module `<name>.ki` so that it is imported as `import("<name>")`. |
| `version` | Optional (default `0.0.0`). The package's semantic version. Recorded in `.kpm.json` and shown by `kpm list`. A constraint resolves against the repo's **git tags**, not this field — see [Versioning](#versioning). |
| `modules` | Required, at least one. Repo-relative `.ki` paths to fetch and install; a path may not be absolute or contain `..`. Sub-paths (`extra/util.ki`) are recreated under the package directory. Each module's **importable name** is the path with `.ki` stripped and `/` → `.`, so `mypkg.ki` → `import("mypkg")` and `extra/util.ki` → `import("extra.util")`. See [Module-name collisions](#module-name-collisions). |
| `dependencies` | Optional. Other packages, each written as on the command line: a source, optionally with an `@ref` or `@constraint`. Resolved together with everything else (constraints unified, cycles and duplicates guarded) and installed before the dependent — see [Dependency resolution](#dependency-resolution-and-version-conflicts). |

### Module-name collisions

`kpm` computes each module's **importable name** (the path with `.ki` stripped and `/` → `.`) and
refuses to install a package that would collide with:

- **another already-installed package** — the new install writes nothing, the existing one is left
  intact, and the error names both packages.
- **another package in the same install run** — a dependency (or a sibling top-level spec) that
  would install the same importable name is caught before any files land.
- **itself** — a single manifest that lists two paths mapping to the same importable name
  (e.g. `foo.bar.ki` and `foo/bar.ki`, both `import("foo.bar")`) is rejected.

It also refuses a **package name already installed from a different source**: installing
`teamB/widget` when a *different* repository's `widget` is already installed is rejected (the on-disk
package directory is keyed by name alone, so it would otherwise be silently overwritten). The error
names the existing source. Reinstalling — or `kpm update`-ing — the **same** source is not a
collision. To swap one owner for another, `kpm remove <old>` first.

A package can never **shadow a built-in module**: `import(...)` resolves the interpreter's built-in
modules (`io`, `json`, `sys`, `tensor`, …) *before* it searches the packages directory, so a package
named `json` cannot hijack `import("json")`. Such a package installs but its same-named module is
simply unreachable — avoid reusing a built-in module's name.

## Versioning

A package's **versions are its git tags**. When you install or update with a version constraint, `kpm`
lists the repository's tags and picks the **highest** one that satisfies the constraint, using the
[`semver`](stdlib.html#semver) module (semver.org precedence + the node-semver range grammar). Tags
that aren't valid semver (`latest`, `nightly`, date tags, …) are simply ignored when matching a
constraint, so they never break resolution.

The `@ref` after `owner/repo` is either a **literal git ref** (a branch, tag, or commit sha —
`@main`, `@v2.0.0`, `@8f3a1c2` — used as-is) or a **semantic-version constraint** resolved against
the repo's tags to the highest match:

| Constraint | Means | Picks from tags `1.0.0 1.2.0 1.2.5 1.3.0 2.0.0` |
|---|---|---|
| `@1.2.3` | exactly `1.2.3` | `1.2.3` (or none) |
| `@^1.2.0` | `>=1.2.0 <2.0.0` (compatible) | `1.3.0` |
| `@~1.2.0` | `>=1.2.0 <1.3.0` (patch-level) | `1.2.5` |
| `@1.2.x` | any `1.2.*` | `1.2.5` |
| `@1.x` / `@1` | any `1.*` | `1.3.0` |
| `@*` | the highest tag | `2.0.0` |
| `@">=1.0.0 <2.0.0"` | an explicit range (quote it — it has a space) | `1.3.0` |

Without an `@`, `kpm` installs the repository's **default branch**, not a tag (unless another package in the
same install constrains it). To get the newest release, write `@*`.

`kpm` tells refs and constraints apart with `semver.validrange`: a parseable range is a constraint, anything
else a literal ref. A commit id abbreviated to digits only therefore reads as a version: use a longer one.
The chosen constraint is recorded, so `kpm update` / `kpm outdated` **re-resolve** it against tags published
since.

**Prereleases** (`v1.2.0-rc.1`) are excluded from constraint matches unless your constraint pins the
same `major.minor.patch` with its own prerelease (the node-semver default) — so a plain `^1.0.0` never
silently pulls an `-rc`/`-beta` build.

### Dependency resolution and version conflicts

`kpm` resolves the **whole dependency closure to one version per package before writing anything**,
unifying every constraint on each package. The requirements considered are: the packages you name,
their transitive `dependencies`, **and** what already-installed packages recorded needing (each
install stores its own resolved dependency specs in `.kpm.json`). Two constraints on the same package
are **intersected** — the highest tag satisfying *all* of them wins:

- `p1` needs `libY@^1.0.0` and `p2` needs `libY@^1.5.0` → `kpm` installs the highest `libY` in
  `>=1.5.0 <2.0.0`.
- If **no** version satisfies every constraint (e.g. one package needs `^1` and another `^2`), the
  install **fails with a conflict** that names the unsatisfiable constraints and their requesters, and
  **nothing is written**.
- This includes a **cross-run reverse-dependency check**: installing a package that needs `libX@^2`
  fails if an already-installed package recorded needing `libX@^1`. Remove or update the dependent
  first.
- A **literal ref cannot be combined** with a version range or with a different literal ref on the same
  package: that is a conflict too.

A package already present at the exact resolved **tag** is left untouched; a package pinned to a
branch/default ref is refreshed on every install (its content can move). Resolution is a bounded
fixpoint, not a full SAT solver: it never backtracks across mutually exclusive optional versions, and
an unresolvable graph fails cleanly rather than guessing.

Modules are downloaded one by one after resolution. If a download fails at that stage, `kpm` stops with an
error and leaves the files written so far; run the command again to complete the install. Reinstalling
overwrites a package's files but does not delete a module that the new version dropped: `kpm remove` the
package first for a clean copy.

`kpm remove` warns (but does not stop) if another installed package depends on the one you're removing,
so you don't silently break a dependent.

## Publishing a package

There is nothing to register — publishing is pushing to GitHub or GitLab and tagging a release:

1. **Lay out the modules** — put your `.ki` files in a repository, at the root or in sub-directories.
2. **Add a `kirito.json` at the repo root** with `name`, `version`, the `modules` to install, and any `dependencies` (see the manifest table above).
3. **Commit and push.**
4. **Tag the release** with the version — a package's versions are its git tags, and this is what `kpm`'s constraints resolve against:

```sh
git tag v1.2.0          # match your kirito.json "version" (a leading v is fine)
git push --tags
```

Users then install the latest tag with `kpm install 'you/yourrepo@*'`, or a range with
`kpm install you/yourrepo@^1.2.0`. (`kpm install you/yourrepo` gives them your default branch.)

To cut a new release, bump `version` in `kirito.json` **and** push a new tag, keeping the two in step:
the tag is what gets resolved and installed; the manifest `version` is what `kpm list` reports for the
installed copy. Follow [semver.org](https://semver.org) — bump **patch** for fixes, **minor** for
back-compatible features, **major** for breaking changes — so your users' `^`/`~` constraints behave
as expected. (`semver.inc` and `semver.diff` help compute the next version.) A package with no tags is
still installable from a branch (`@main`), but then version constraints have nothing to resolve against.

## Updating installed packages

- `kpm update <name>...` or `kpm update --all` re-reads each package's recorded constraint and
  installs the highest tag that now satisfies it. A package that follows a branch is downloaded again.
- `kpm outdated` lists the packages whose newest available version, under the recorded constraint, is higher
  than the installed one. For a package that follows a branch it compares the manifest `version`.

## Updating kpm and Kirito itself

`kpm` can maintain both itself and the interpreter:

- `kpm update-kpm [--force]` replaces `kpm.ki` with the copy on the Kirito repository's `main` branch when
  that one has a higher version.
- `kpm update-ki [--force]` downloads the latest release binary for your platform
  (Linux or Windows, x64 or x86), **verifies its SHA-256 against the release's published `SHA256SUMS`**,
  makes it executable, and swaps it in over the running interpreter (on Windows the old binary is first
  renamed to `ki.exe.old`, since a running `.exe` can't be overwritten). A checksum mismatch — or a release with no
  `SHA256SUMS` — aborts the upgrade rather than executing an unverified binary; `--force` explicitly
  skips verification, for a release without published checksums.

Both do nothing when you already have the latest version; `--force` reinstalls anyway. They always use the
Kirito project on github.com, whatever the endpoint variables below say.

## Repository sources (GitHub, GitLab, self-hosted)

A package source is written as one of:

| Form | Host |
|------|------|
| `owner/repo` | GitHub.com (the default) |
| `github.com/owner/repo` | GitHub.com, explicit |
| `gitlab.com/owner/repo` or `gitlab:owner/repo` | GitLab.com |
| `https://gitlab.com/owner/repo` (any full `http(s)://` URL) | host auto-detected from the domain |
| `gitlab+https://git.example.com/group/repo` | a **self-hosted** GitLab (force the host *type*) |
| `github+https://ghe.example.com/owner/repo` | a self-hosted **GitHub Enterprise** |

A trailing `.git` (and any pasted `?query`/`#fragment`) is ignored, a GitLab **nested group path**
(`group/subgroup/repo`) is supported, and the same forms work for a `dependencies` entry. Dependencies
on GitLab are pinned and re-resolved just like GitHub ones (the install record stores a re-parseable
source). Write host names in lowercase. If a host's *type* can't be
inferred from its domain, prefix it with `gitlab+`/`github+` — `kpm` tells you so rather than guessing.
A GitHub source is exactly `owner/repo` (GitHub has no nested groups); a longer path is rejected up
front instead of failing later with a confusing 404.

## Authentication and other settings

`kpm` uses each host's REST API (to list tags / releases) and raw-file endpoints (to download modules). These
environment variables configure it:

| Variable | Meaning |
|---|---|
| `GITHUB_TOKEN`, else `KPM_GITHUB_TOKEN` | sent to GitHub hosts as a bearer token |
| `GITLAB_TOKEN`, else `KPM_GITLAB_TOKEN` | sent to GitLab hosts as a `PRIVATE-TOKEN` header |
| `KPM_TIMEOUT` | seconds a connection may stall before the request fails (default `30`) |
| `KPM_GITHUB_API`, `KPM_GITHUB_RAW` | other addresses for `https://api.github.com` and `https://raw.githubusercontent.com` |
| `KPM_SELF`, `KPM_KI_PATH` | the files that `update-kpm` and `update-ki` replace; the installed launcher sets both |

A token lifts the host's anonymous rate limit and lets you install from **private** repositories.

> **A token goes to every host of its kind**, not just to github.com or gitlab.com: to any host whose name
> contains `github` (or `gitlab`), and to any source written with `github+` (or `gitlab+`), including one named
> in a package's `dependencies`. Set a token only for packages you trust, and give it the least access you can.
