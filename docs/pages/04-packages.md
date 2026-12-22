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
kpm install owner/repo@main       # a literal git ref (branch / commit)
kpm install 'owner/repo@^1.2.0'   # a semver constraint -> the highest matching tag
kpm install gitlab.com/owner/repo # install from GitLab.com (also: gitlab:owner/repo)
kpm install https://gitlab.com/owner/repo@v2.0.0      # any full http(s) URL; host auto-detected
kpm install gitlab+https://git.acme.com/group/repo    # self-hosted GitLab (github+<url> for GHE)
kpm list                          # list installed packages
kpm update name ... | --all       # re-resolve + reinstall (honours each recorded constraint)
kpm install --yes owner/repo      # agree in advance to what kpm would ask; also for update
kpm outdated                      # show which installed packages are out of date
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
| `--yes` | `-y` |

`install` and `update` ask one question before they [move a package off the version you
requested](#dependency-resolution-and-version-conflicts) (also when the tag of that version was deleted) or install
[a tag that was moved](#commits-and-hashes). It
lists all such changes; only `y` or `yes` agrees. Any other answer, or no answer because the standard input has
ended, changes nothing, and the command exits with `1`. In a script, pass `--yes`.

A failed command prints `kpm: <reason>` to stderr and exits with code `1`; an unknown command exits with `2`.
An argument that a command does not know is an error. Removing a package that is not installed only prints a
message.

Quote a constraint: many shells give `^`, `*`, `<` and `>` a meaning of their own, and the Windows command prompt
drops an unquoted `^`, which turns `@^1.2.0` into exactly `1.2.0`. (`@~1.2` and `@1.x` need no quotes.)

## Where packages install

Packages install under `~/.kirito/packages/<name>/` (`%USERPROFILE%\.kirito\packages` on Windows; `kpm where`
prints the directory) and are importable directly, as `import("name")`, because `ki` searches that directory
and each package in it. [Getting Started](getting-started.html#running) lists the whole search order.

Each install also writes a small `.kpm.json` record inside the package directory: the name, version, source
repository, resolved git ref, the commit that the ref stood for, version constraint, whether you asked for the
package or it came as a dependency, the installed modules with their SHA-256 hashes, and the dependencies. With it
`update` and `outdated` can re-resolve the package, and a later install can check its constraints against what this
package needs — see [Dependency resolution](#dependency-resolution-and-version-conflicts). `kpm list` warns about a
package directory without a valid record, and the other commands skip it. A record written by a `kpm` older than 1.6.0 has
no commit and no hashes; the next install or update of the package adds them.

The whole package directory belongs to `kpm`: an update or reinstall replaces it, so keep no files of your own
there. `kpm` refuses to install over a directory that has no `.kpm.json`.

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

A missing or malformed field, or a control character in any of them, stops the install with an error that names
it. Unknown fields are ignored.

| Field | Meaning |
|---|---|
| `name` | Required. The package's name, without path separators and not starting with a dot or a dash. It installs to `~/.kirito/packages/<name>/`; name its main module `<name>.ki` so that it is imported as `import("<name>")`. |
| `version` | Optional (default `0.0.0`). The package's semantic version. Recorded in `.kpm.json` and shown by `kpm list`. A constraint resolves against the repo's **git tags**, not this field — see [Versioning](#versioning). |
| `modules` | Required, at least one. Repo-relative paths of the files to fetch and install, normally `.ki` modules; a path may not be absolute or contain `..`, and `.kpm.json` at the top is kpm's own install record, so it is refused. A file of another kind (data, say) is installed too, but only a `.ki` file can be imported. Sub-paths (`extra/util.ki`) are recreated under the package directory. Each module's **importable name** is the path with `.ki` stripped, so `mypkg.ki` → `import("mypkg")` and `extra/util.ki` → `import("extra/util")`. See [Module-name collisions](#module-name-collisions). |
| `dependencies` | Optional. Other packages, each written as on the command line: a source, optionally with an `@ref` or `@constraint`. Resolved together with everything else (constraints unified, cycles and duplicates guarded) and installed before the dependent — see [Dependency resolution](#dependency-resolution-and-version-conflicts). |

### Module-name collisions

The modules of all installed packages share one namespace. `kpm` computes each module's **importable name** (the
path with `.ki` stripped) and refuses to install a package that would collide with:

- **another already-installed package** — the new install writes nothing, the existing one is left
  intact, and the error names both packages.
- **another package in the same install run** — a dependency (or a sibling top-level spec) that
  would install the same importable name is caught before any files land.
- **itself** — a single manifest that lists two paths mapping to the same importable name
  (e.g. the same path twice) is rejected.

A module is also importable through its package's directory, as `import("<package>/<importable name>")`. That
name counts too: a package with a module `tools/x.ki` collides with a package `tools` that has an `x.ki`.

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

The `@ref` after `owner/repo` is either a **literal git ref** (a branch, a commit sha, or a tag that is not a
version — `@main`, `@8f3a1c2`, `@nightly` — used as-is) or a **semantic-version constraint** resolved against
the repo's tags to the highest match. A version tag such as `@v2.0.0` is a constraint too, the exact one:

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
else a literal ref, also a branch such as `x-feature` or `1.0-maintenance`. A commit id abbreviated to digits
only therefore reads as a version: use a longer one. The constraint you wrote is recorded, so `kpm update` /
`kpm outdated` **re-resolve** it against tags published since. Installing the package again with another
constraint replaces it.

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
- The version you requested for a package in an **earlier** run stays as long as the other requirements allow it.
  If they do not, `kpm` **asks** before it moves the package, naming your request, the new version and the
  packages that need it. If you agree, your constraint stays in the record, and later runs only print a warning.
- A repository is the same package however its owner and name are capitalized.
- A **literal ref cannot be combined** with a version range or with a different literal ref on the same
  package: that is a conflict too.

A package already present, unchanged, at the resolved ref and **commit** is left untouched; one that follows a
branch is downloaded again when the branch has moved. Resolution is a bounded
fixpoint, not a full SAT solver: it does not try lower versions of one package to avoid a conflict in another,
it gives up after 100 passes (about one per level of dependencies), and it fails cleanly rather than guessing.
A repository with 10,000 tags or more can only be installed by a literal ref.

### Commits and hashes

`kpm` looks up the commit that a tag or branch stands for, and reads the manifest and all modules at that commit.
A push during an install therefore cannot mix two states. The commit and the hashes in the record show later
changes:

- **A tag that now points to another commit** is not a new version, so `kpm` never installs it silently: `install`
  and `update` ask first, and `outdated` reports it. This holds for every tag, also one that is no version.
- **A branch** moves by nature: `update` installs its new commits without a question, and `outdated` reports them.
- **A module that was edited, damaged or deleted** on your disk is reported by `list` and `outdated`, and restored by
  the next install or update of the package.

There is no separate lock file. To fix a package to one state for good, install it by its full commit id.

### Interrupted and failed installs

An install or update is **all or nothing**. After resolution, every module of every package is downloaded into
a staging directory (`.kpm-stage-…`, inside the packages directory); only when all are there are the package
directories swapped in. A failed download therefore changes nothing, and an updated package holds exactly the
modules of its new version. If `kpm` is killed, each package is still one whole version. Should that happen in
the instant when the old directory is already moved aside, the next `install`, `update` or `remove` puts it back
(the newest copy, when several runs were interrupted). A directory kpm deletes is first renamed to `.kpm-trash-…`
in one step, so a run killed while deleting leaves only trash, which the next run removes, never a half-deleted
copy that could be put back.

Run one changing `kpm` command at a time. Two at once never mix the files of a package, but one of them may stop
with an error, and neither checks its versions against what the other installs.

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
  installs the highest tag that now satisfies it. A package that follows a branch is downloaded again. A package
  that only came as a dependency follows the constraints of the packages that need it.
- `kpm outdated` lists the packages whose newest tag, under the recorded constraint, is higher than the
  installed one, and the changes described in [Commits and hashes](#commits-and-hashes). For a package that follows
  a branch it compares the commit and the manifest `version`. A package it could not check is shown with the reason.

## Updating kpm and Kirito itself

`kpm` can maintain both itself and the interpreter:

- `kpm update-kpm [--force]` replaces `kpm.ki` with the copy on the Kirito repository's `main` branch when
  that one has a higher version. `kpm` deliberately follows `main`, not the releases of `ki`. The new copy must
  first run on your `ki`; if it does not, update `ki` first.
- `kpm update-ki [--force]` downloads the latest release binary for your platform
  (Linux or Windows, x64 or x86), **verifies its SHA-256 against the release's published `SHA256SUMS`**,
  makes it executable, and swaps it in over the running interpreter (on Windows the old binary is first
  renamed to `ki.exe.old`, since a running `.exe` can't be overwritten). A checksum mismatch — or a release with no
  `SHA256SUMS` — aborts the upgrade rather than executing an unverified binary; `--force`
  deliberately skips the verification too, for a release without published checksums. Releases are not signed: the
  checksum shows that the download is intact, not who published it.

Both do nothing when you already have the latest version; `--force` reinstalls anyway (even an older release). A
failure leaves the installed file as it was. They always use the
Kirito project on github.com, whatever the endpoint variables below say.

## Repository sources (GitHub, GitLab, self-hosted)

A package source is written as one of:

| Form | Host |
|------|------|
| `owner/repo` | GitHub.com (the default) |
| `github.com/owner/repo` or `github:owner/repo` | GitHub.com, explicit |
| `gitlab.com/owner/repo` or `gitlab:owner/repo` | GitLab.com |
| `https://gitlab.com/owner/repo` (any full `http(s)://` URL) | host auto-detected from the domain |
| `gitlab+https://git.example.com/group/repo` | a **self-hosted** GitLab (force the host *type*) |
| `github+https://ghe.example.com/owner/repo` | a self-hosted **GitHub Enterprise** |

A trailing `.git` (and any pasted `?query`/`#fragment`) is ignored, a GitLab **nested group path**
(`group/subgroup/repo`) is supported, and the same forms work for a `dependencies` entry. Dependencies
on GitLab are pinned and re-resolved just like GitHub ones (the install record stores a re-parseable
source). Host names may be written in any letter case. If a host's *type* can't be
inferred from its domain, prefix it with `gitlab+`/`github+` — `kpm` tells you so rather than guessing.
A GitHub source is exactly `owner/repo` (GitHub has no nested groups); a longer path is rejected up
front instead of failing later with a confusing 404.

## Authentication and other settings

`kpm` uses each host's REST API (to list tags / releases and look up commits) and raw-file endpoints (to download
the manifest and the modules). These
environment variables configure it:

| Variable | Meaning |
|---|---|
| `GITHUB_TOKEN`, else `KPM_GITHUB_TOKEN` | sent to GitHub as a bearer token |
| `GITLAB_TOKEN`, else `KPM_GITLAB_TOKEN` | sent to GitLab as a `PRIVATE-TOKEN` header |
| `KPM_TOKEN_HOSTS` | further hosts that may receive the token of their kind, separated by commas |
| `KPM_TIMEOUT` | seconds a connection may stall before the request fails, from `0.001` to `86400` (default `30`) |
| `KPM_GITHUB_API`, `KPM_GITHUB_RAW` | other addresses for `https://api.github.com` and `https://raw.githubusercontent.com` |
| `KPM_SELF`, `KPM_KI_PATH` | the files that `update-kpm` and `update-ki` replace; the installed launcher sets both |

A token lifts the host's anonymous rate limit and lets you install from **private** repositories.

**A token goes only to `https://github.com` or `https://gitlab.com`**, whichever it belongs to. Every other host,
including one that a package names in its `dependencies`, is contacted without a token. For a self-hosted
instance, list its host:

```sh
export GITLAB_TOKEN=...
export KPM_TOKEN_HOSTS=git.acme.com          # or several: git.acme.com,ghe.acme.com:8443
kpm install gitlab+https://git.acme.com/group/repo
```

An entry means HTTPS, and includes the port if the URL has one; write `http://host` to allow a token over plain
HTTP. Each token is sent to all listed hosts of its kind. A redirect to another host never carries a token, and
`kpm` refuses a redirect from HTTPS to HTTP.
