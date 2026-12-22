#!/usr/bin/env python3
"""End-to-end test of tools/scripts/install.sh against a fake download site.

A stub `curl` on PATH serves files from a local folder, so nothing touches the network or the real home.
Usage: install_integration.py PATH_TO_KI
"""
import hashlib, os, shutil, stat, subprocess, sys, tempfile

if len(sys.argv) != 2 or not os.access(sys.argv[1], os.X_OK):
    sys.exit("usage: install_integration.py PATH_TO_KI")
KI = os.path.abspath(sys.argv[1])
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
INSTALL = os.path.join(ROOT, "tools/scripts/install.sh")
failures = []


def check(ok, what):
    print(("  ok  " if ok else "  FAIL  ") + what)
    if not ok:
        failures.append(what)


class Sandbox:
    def __init__(self, home="home"):
        self.dir = tempfile.mkdtemp(prefix="kirito_install_")
        self.home = os.path.join(self.dir, home)
        self.site = os.path.join(self.dir, "site")
        self.tools = os.path.join(self.dir, "tools")
        for d in (self.home, self.site, self.tools):
            os.makedirs(d)
        curl = os.path.join(self.tools, "curl")
        with open(curl, "w") as f:   # curl -fsSL URL -o DEST
            f.write(f'#!/bin/sh\nname="{self.site}/$(basename "$2")"\n[ -f "$name" ] || exit 22\ncp "$name" "$4"\n')
        os.chmod(curl, 0o755)
        # The asset this machine asks for, whatever its architecture: both names serve the same binary.
        shutil.copy(KI, os.path.join(self.site, "ki-linux-x64"))
        shutil.copy(KI, os.path.join(self.site, "ki-linux-x86"))
        shutil.copy(os.path.join(ROOT, "kpm/kpm.ki"), self.site)
        self.write_sums()

    def write_sums(self):
        with open(os.path.join(self.site, "SHA256SUMS"), "w") as f:
            for name in ("ki-linux-x64", "ki-linux-x86"):
                digest = hashlib.sha256(open(os.path.join(self.site, name), "rb").read()).hexdigest()
                f.write(f"{digest}  {name}\n")

    def spoil(self, content):
        for name in ("ki-linux-x64", "ki-linux-x86"):
            with open(os.path.join(self.site, name), "wb") as f:
                f.write(content)

    def run(self, *args, cwd=None):
        env = {"HOME": self.home, "PATH": self.tools + os.pathsep + os.environ["PATH"]}
        return subprocess.run(["sh", INSTALL, *args], env=env, cwd=cwd or self.dir, capture_output=True, text=True, timeout=60)

    def installed(self, name="ki", bindir=None):
        return os.path.join(bindir or os.path.join(self.home, ".local/bin"), name)

    def leftovers(self, bindir=None):
        d = bindir or os.path.join(self.home, ".local/bin")
        home = os.path.join(self.home, ".kirito")
        return ([n for n in os.listdir(d) if n not in ("ki", "kpm")] +
                [n for n in os.listdir(home) if n not in ("kpm.ki", "packages")])

    def __enter__(self):
        return self

    def __exit__(self, *_):
        shutil.rmtree(self.dir)


with Sandbox() as s:
    r = s.run()
    check(r.returncode == 0, "installs from a release: " + r.stderr.strip()[-200:])
    version = subprocess.run([s.installed(), "--version"], capture_output=True, text=True).stdout
    check("Kirito" in version, "the installed ki runs")
    helped = subprocess.run([s.installed("kpm"), "help"], env={"HOME": s.home, "PATH": os.environ["PATH"]}, capture_output=True, text=True, cwd="/")
    check(helped.returncode == 0 and "install" in helped.stdout, "the kpm launcher runs from another directory")
    check(s.leftovers() == [], "no temporary files are left")

    before = open(s.installed(), "rb").read()
    good = open(os.path.join(s.site, "ki-linux-x64"), "rb").read()
    s.spoil(b"<html>login</html>")
    r = s.run()
    check(r.returncode != 0 and "checksum" in r.stderr, "a download that does not match the checksum is refused")
    check(open(s.installed(), "rb").read() == before, "a refused download keeps the working ki")
    s.write_sums()
    r = s.run()
    check(r.returncode != 0 and "does not run" in r.stderr, "a binary that does not run is refused even with a matching checksum")
    check(open(s.installed(), "rb").read() == before and s.leftovers() == [], "... and keeps the working ki")

    s.spoil(good)
    s.write_sums()
    os.remove(os.path.join(s.site, "SHA256SUMS"))
    check(s.run().returncode != 0, "a release without checksums is refused")
    with open(os.path.join(s.site, "SHA256SUMS"), "w") as f:
        f.write("0" * 64 + "  something-else\n")
    r = s.run()
    check(r.returncode != 0 and "does not list" in r.stderr, "an asset that is not listed is refused")
    s.write_sums()
    with open(os.path.join(s.site, "kpm.ki"), "w") as f:
        f.write("404: Not Found\n")
    kpm = os.path.join(s.home, ".kirito/kpm.ki")
    old = open(kpm).read()
    r = s.run()
    check(r.returncode != 0 and open(kpm).read() == old, "a kpm that does not run is refused and the old one kept")
    check(s.leftovers() == [], "... and no temporary files are left")
    os.remove(os.path.join(s.site, "kpm.ki"))
    r = s.run("--ref", "no-such-ref")
    check(r.returncode != 0 and "no-such-ref" in r.stderr, "an unknown --ref is an error, not the default branch")

with Sandbox(home="ho'me $x y") as s:
    r = s.run("--bin-dir", "rel $bin")
    bindir = os.path.join(s.dir, "rel $bin")
    check(r.returncode == 0, "installs into a relative folder with special characters: " + r.stderr.strip()[-200:])
    helped = subprocess.run([s.installed("kpm", bindir), "help"], env={"HOME": s.home, "PATH": os.environ["PATH"]}, capture_output=True, text=True, cwd="/")
    check(helped.returncode == 0, "its launcher runs: " + helped.stderr.strip()[-200:])

# kpm.ki is staged in ~/.kirito, not in the bin folder, so that its final move is a rename even when the two lie
# on different file systems (a move across them copies, and an interrupted copy would leave a truncated kpm.ki).
SHM = "/dev/shm"
if os.path.isdir(SHM) and os.access(SHM, os.W_OK) and os.stat(SHM).st_dev != os.stat(tempfile.gettempdir()).st_dev:
    with Sandbox() as s:
        bindir = tempfile.mkdtemp(prefix="kirito_install_bin_", dir=SHM)
        log = os.path.join(s.dir, "mv.log")
        realmv = shutil.which("mv")
        with open(os.path.join(s.tools, "mv"), "w") as f:   # records every move, then makes it
            f.write(f'#!/bin/sh\nprintf "%s\\n" "$@" >> "{log}"\nexec "{realmv}" "$@"\n')
        os.chmod(os.path.join(s.tools, "mv"), 0o755)
        try:
            r = s.run("--bin-dir", bindir)
            moves = open(log).read().split("\n")
            target = os.path.join(s.home, ".kirito/kpm.ki")
            source = moves[moves.index(target) - 1] if target in moves else ""
            check(os.path.dirname(os.path.dirname(source)) == os.path.join(s.home, ".kirito"),
                  "kpm.ki is moved into place from a folder in ~/.kirito: " + source)
            check(r.returncode == 0, "installs with the bin folder on another file system: " + r.stderr.strip()[-200:])
            kpm = os.path.join(s.home, ".kirito/kpm.ki")
            check(open(kpm).read() == open(os.path.join(ROOT, "kpm/kpm.ki")).read(), "... kpm.ki is complete")
            check(s.leftovers(bindir) == [], "... and no temporary files are left in either folder")
        finally:
            shutil.rmtree(bindir)
else:
    print("  skip  bin folder on another file system (no writable /dev/shm on its own file system)")

with Sandbox() as s:
    for args in (["--bin-dir"], ["--ref"], ["--ref", ""], ["--nope"]):
        r = s.run(*args)
        check(r.returncode == 2 and "install.sh:" in r.stderr, "bad arguments are reported: " + " ".join(args))

print(f"\n{'ALL INSTALLER TESTS PASSED' if not failures else str(len(failures)) + ' FAILED'}")
sys.exit(1 if failures else 0)
