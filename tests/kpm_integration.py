#!/usr/bin/env python3
# End-to-end test harness for kpm (the Kirito package manager, kpm/kpm.ki).
#
# It runs the REAL kpm under `ki` against a LOCAL mock git host served over http (no external network,
# no TLS), so the full install/resolve/dependency/update/remove path is exercised — plus every failure
# mode (missing/invalid manifest, 404 module, path traversal, version conflict, cycle) and BOTH the
# GitHub and GitLab adapters.
#
# The mock serves three shapes from one in-memory registry:
#   GitHub API  (KPM_GITHUB_API -> /ghapi):  /ghapi/repos/<o>/<r>  and its /tags, /commits/<ref>, /git/ref/tags/<tag>
#   GitHub raw  (KPM_GITHUB_RAW -> /ghraw):   /ghraw/<o>/<r>/<ref>/<path>
#   GitLab API  (gitlab+http://host/<o>/<r>): /api/v4/projects/<enc>/...   (+ .../repository/files/.../raw)
#
# Usage:  kpm_integration.py <path-to-ki> [path-to-kpm.ki]   (kpm.ki is found relative to this file)
import hashlib
import http.server
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse

HERE = os.path.dirname(os.path.abspath(__file__))
KPM_KI = os.path.abspath(sys.argv[2]) if len(sys.argv) > 2 else os.path.normpath(os.path.join(HERE, "..", "kpm", "kpm.ki"))

# registry[(owner, repo)] = {"default_branch": str, "tags": [str], "refs": {ref: {path: content}}}
REGISTRY = {}

# Exact answers for single paths, taking precedence over the registry: {path: (status, headers, body)}.
# Every request is recorded in SEEN as (port, path, headers).
OVERRIDE = {}
SEEN = []
# What a commit id stands for: {(owner, repo, id): {path: content}}. It stays, like in git, when a ref moves on.
COMMITS = {}
# Called after the answer for a path was sent, once: {path: function}.
AFTER = {}

def commit_of(owner, repo, ref):
    """The id of the commit `ref` points to now; it follows from the content."""
    files = dict(REGISTRY[(owner, repo)]["refs"].get(ref, {}))
    sha = hashlib.sha1(json.dumps([owner, repo, ref, files], sort_keys=True).encode()).hexdigest()
    COMMITS[(owner, repo, sha)] = files
    return sha

def raw_path(owner, repo, ref, path):
    return "/ghraw/%s/%s/%s/%s" % (owner, repo, commit_of(owner, repo, ref), path)

def reg(owner, repo, default_branch="main", tags=None):
    REGISTRY[(owner, repo)] = {"default_branch": default_branch, "tags": tags or [], "refs": {}}
    return (owner, repo)

def put_file(key, ref, path, content):
    REGISTRY[key]["refs"].setdefault(ref, {})[path] = content

def put_manifest(key, ref, name, version, modules, deps=None, *, raw=None):
    m = {"name": name, "version": version, "modules": modules}
    if deps is not None:
        m["dependencies"] = deps
    put_file(key, ref, "kirito.json", raw if raw is not None else json.dumps(m))

class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):  # quiet
        pass

    def _send(self, code, body, ctype="application/json"):
        b = body.encode() if isinstance(body, str) else body
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    @staticmethod
    def _paged(items, query):
        # Honor ?per_page=&page= exactly like the real GitHub/GitLab tag APIs, so the mock can exercise
        # kpm's multi-page tag walk. Out-of-range pages yield an empty list (the walk's stop signal).
        q = urllib.parse.parse_qs(query)
        per = int(q.get("per_page", ["100"])[0])
        page = int(q.get("page", ["1"])[0])
        start = max(0, (page - 1) * per)
        return items[start:start + per]

    def do_GET(self):
        try:
            self._answer()
        finally:
            AFTER.pop(urllib.parse.urlsplit(self.path).path, lambda: None)()

    def _commit(self, o, r, ref, idkey):
        # A commit id names itself. GitHub sends the bare id to a client that accepts only that.
        e = REGISTRY[(o, r)]
        known = ref in e["refs"] or ref in e["tags"] or ref == e["default_branch"]
        sha = ref if (o, r, ref) in COMMITS else commit_of(o, r, ref) if known else None
        if sha is None: return self._send(422 if idkey == "sha" else 404, "{}")
        if self.headers.get("Accept") == "application/vnd.github.sha": return self._send(200, sha, "application/vnd.github.sha")
        return self._send(200, json.dumps({idkey: sha}))

    def _tag(self, o, r, tag):
        return self._send(200, json.dumps({"name": tag})) if tag in REGISTRY[(o, r)]["tags"] else self._send(404, "{}")

    def _tags(self, o, r, query, idkey):
        return self._send(200, json.dumps([{"name": t, "commit": {idkey: commit_of(o, r, t)}}
                                           for t in self._paged(REGISTRY[(o, r)]["tags"], query)]))

    def _answer(self):
        u = urllib.parse.urlsplit(self.path)
        p = u.path
        SEEN.append((self.server.server_port, self.path, dict(self.headers)))
        if p in OVERRIDE:
            code, headers, body = OVERRIDE[p]
            b = body.encode() if isinstance(body, str) else body
            self.send_response(code)
            for k, v in headers.items(): self.send_header(k, v)
            self.send_header("Content-Length", str(len(b)))
            self.end_headers()
            self.wfile.write(b)
            return
        # A deliberately slow endpoint (owner "slowhost") to exercise kpm's request timeout: the server
        # thread stalls before responding, so a client with a short socket timeout must fail fast.
        if "slowhost" in p:
            time.sleep(5)
        try:
            if p.startswith("/ghapi/repos/"):
                o, r, tail = (p[len("/ghapi/repos/"):] + "/").split("/", 2)
                tail = tail.rstrip("/")
                e = REGISTRY.get((o, r))
                if not e: return self._send(404, "{}")
                if tail == "tags": return self._tags(o, r, u.query, "sha")
                if tail.startswith("commits/"): return self._commit(o, r, urllib.parse.unquote(tail[len("commits/"):]), "sha")
                if tail.startswith("git/ref/tags/"): return self._tag(o, r, urllib.parse.unquote(tail[len("git/ref/tags/"):]))
                if tail: return self._send(404, "{}")
                return self._send(200, json.dumps({"default_branch": e["default_branch"]}))
            if p.startswith("/ghraw/"):
                o, r, ref, path = map(urllib.parse.unquote, p[len("/ghraw/"):].split("/", 3))
                return self._raw(o, r, ref, path)
            if p.startswith("/api/v4/projects/"):
                rest = p[len("/api/v4/projects/"):]
                enc = rest.split("/", 1)[0]
                proj = urllib.parse.unquote(enc)         # owner%2Frepo -> owner/repo
                o, r = proj.split("/", 1)
                e = REGISTRY.get((o, r))
                if not e: return self._send(404, "{}")
                tail = rest[len(enc):]
                if tail == "" or tail == "/":
                    return self._send(200, json.dumps({"default_branch": e["default_branch"]}))
                if tail == "/repository/tags":
                    return self._tags(o, r, u.query, "id")
                if tail.startswith("/repository/commits/"):
                    return self._commit(o, r, urllib.parse.unquote(tail[len("/repository/commits/"):]), "id")
                if tail.startswith("/repository/tags/"):
                    return self._tag(o, r, urllib.parse.unquote(tail[len("/repository/tags/"):]))
                if tail.startswith("/repository/files/") and tail.endswith("/raw"):
                    fenc = tail[len("/repository/files/"):-len("/raw")]
                    fpath = urllib.parse.unquote(fenc)
                    ref = urllib.parse.parse_qs(u.query).get("ref", ["main"])[0]
                    return self._raw(o, r, ref, fpath)
            return self._send(404, "not found: " + p, "text/plain")
        except Exception as ex:
            return self._send(500, "mock error: " + str(ex), "text/plain")

    def _raw(self, o, r, ref, path):
        e = REGISTRY.get((o, r))
        files = COMMITS.get((o, r, ref)) or (e["refs"].get(ref) if e else None) or {}
        if path not in files:
            return self._send(404, "no file " + path + "@" + ref, "text/plain")
        return self._send(200, files[path], "text/plain")

def free_port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); port = s.getsockname()[1]; s.close(); return port

# ---- test driver ----
KI = sys.argv[1] if len(sys.argv) > 1 else "ki"
KI_FLAGS = os.environ.get("KPM_TEST_KI_FLAGS", "").split()      # e.g. --no-inline
PORT = free_port()
SERVER = http.server.ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
threading.Thread(target=SERVER.serve_forever, daemon=True).start()
BASE = "http://127.0.0.1:%d" % PORT
# A second origin, standing for a host that must never receive a token.
FOREIGN = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
threading.Thread(target=FOREIGN.serve_forever, daemon=True).start()
FOREIGN_BASE = "http://127.0.0.1:%d" % FOREIGN.server_port
for s in (SERVER, FOREIGN): s.handle_error = lambda *a: None      # clients that time out or get killed hang up early

PASS = 0
FAILED = []
HOME = tempfile.mkdtemp(prefix="kpm_it_")

def env(extra=None):
    e = dict(os.environ)
    e["HOME"] = HOME
    e.pop("USERPROFILE", None)
    e["KPM_GITHUB_API"] = BASE + "/ghapi"
    e["KPM_GITHUB_RAW"] = BASE + "/ghraw"
    # make sure no real tokens leak host behavior
    for k in ("GITHUB_TOKEN", "KPM_GITHUB_TOKEN", "GITLAB_TOKEN", "KPM_GITLAB_TOKEN", "KPM_TOKEN_HOSTS", "KPM_TIMEOUT"):
        e.pop(k, None)
    if extra: e.update(extra)
    return e

def kpm(*args, extra=None, answer=""):
    """Run kpm; `answer` is its whole standard input."""
    r = subprocess.run([KI, *KI_FLAGS, KPM_KI] + list(args), env=env(extra), input=answer,
                       capture_output=True, text=True, timeout=60)
    return r.returncode, r.stdout, r.stderr

def pkgdir(name):
    return os.path.join(HOME, ".kirito", "packages", name)

def check(label, cond, detail=""):
    global PASS
    if cond:
        PASS += 1
        print("  ok  " + label)
    else:
        FAILED.append(label)
        print("FAIL  " + label + ("  :: " + detail if detail else ""))

def reset_home():
    pk = os.path.join(HOME, ".kirito", "packages")
    if os.path.isdir(pk): shutil.rmtree(pk)

def fresh():
    reset_home()
    for state in (REGISTRY, OVERRIDE, SEEN, COMMITS, AFTER): state.clear()

def record(name):
    with open(os.path.join(pkgdir(name), ".kpm.json")) as f: return json.load(f)

def content(name, module):
    with open(os.path.join(pkgdir(name), module)) as f: return f.read()

def publish(owner, repo, ref, version, files, deps=None, name=None):
    """One release of a package: its manifest and `files` ({path: text}) at `ref`."""
    key = (owner, repo)
    if key not in REGISTRY: reg(owner, repo)
    if ref != "main" and ref not in REGISTRY[key]["tags"]: REGISTRY[key]["tags"].append(ref)
    put_manifest(key, ref, name or repo, version, list(files), deps=deps)
    for path, text in files.items(): put_file(key, ref, path, text)

def leftovers():
    pk = os.path.join(HOME, ".kirito", "packages")
    return [e for e in os.listdir(pk) if e.startswith(".")] if os.path.isdir(pk) else []

try:
    # ---- 1. basic install (GitHub default), multi-module ----
    REGISTRY.clear()
    k = reg("alice", "tools", tags=[])
    put_manifest(k, "main", "tools", "1.0.0", ["tools.ki", "tools/util.ki"])
    put_file(k, "main", "tools.ki", "var hello = Function(): return 1\n")
    put_file(k, "main", "tools/util.ki", "var u = 2\n")
    rc, out, err = kpm("install", "alice/tools")
    check("install rc==0", rc == 0, err)
    check("install wrote tools.ki", os.path.exists(os.path.join(pkgdir("tools"), "tools.ki")))
    check("install wrote nested module", os.path.exists(os.path.join(pkgdir("tools"), "tools", "util.ki")))
    check("install wrote .kpm.json", os.path.exists(os.path.join(pkgdir("tools"), ".kpm.json")))
    if os.path.exists(os.path.join(pkgdir("tools"), ".kpm.json")):
        rec = json.load(open(os.path.join(pkgdir("tools"), ".kpm.json")))
        check("record source==alice/tools", rec["source"] == "alice/tools", rec.get("source"))
        check("record version==1.0.0", rec["version"] == "1.0.0", rec.get("version"))

    # ---- 2. list ----
    rc, out, err = kpm("list")
    check("list shows tools 1.0.0", rc == 0 and "tools" in out and "1.0.0" in out, out)

    # ---- 3. remove ----
    tools_was_installed = os.path.exists(pkgdir("tools"))
    rc, out, err = kpm("remove", "tools")
    check("remove rc==0", rc == 0 and "removed tools" in out, out + err)
    check("remove deleted dir", tools_was_installed and not os.path.exists(pkgdir("tools")))

    # ---- 4. dependencies (A -> B) ----
    reset_home(); REGISTRY.clear()
    a = reg("alice", "app"); b = reg("bob", "lib")
    put_manifest(a, "main", "app", "1.0.0", ["app.ki"], deps=["bob/lib"])
    put_file(a, "main", "app.ki", "var a = 1\n")
    put_manifest(b, "main", "lib", "1.0.0", ["lib.ki"])
    put_file(b, "main", "lib.ki", "var b = 1\n")
    rc, out, err = kpm("install", "alice/app")
    check("dep install rc==0", rc == 0, err)
    check("dep installed app", os.path.exists(pkgdir("app")))
    check("dep installed lib (transitive)", os.path.exists(pkgdir("lib")))

    # ---- 5. semver constraint resolution ----
    reset_home(); REGISTRY.clear()
    s = reg("sam", "semverpkg", tags=["v1.0.0", "v1.1.0", "v1.2.0", "v2.0.0"])
    for t in ["v1.0.0", "v1.1.0", "v1.2.0", "v2.0.0"]:
        ver = t[1:]
        put_manifest(s, t, "semverpkg", ver, ["m.ki"]); put_file(s, t, "m.ki", "var v=\"%s\"\n" % ver)
    rc, out, err = kpm("install", "sam/semverpkg@^1.0.0")
    recpath = os.path.join(pkgdir("semverpkg"), ".kpm.json")
    rec = json.load(open(recpath)) if os.path.exists(recpath) else {}
    check("semver ^1.0.0 picks 1.2.0", rec.get("version") == "1.2.0", str(rec.get("version")))
    check("semver records constraint", rec.get("constraint") == "^1.0.0", str(rec.get("constraint")))

    # ---- 6. outdated + update (publish a newer tag, re-resolve) ----
    s2 = REGISTRY[s]; s2["tags"].append("v1.3.0")
    put_manifest(s, "v1.3.0", "semverpkg", "1.3.0", ["m.ki"]); put_file(s, "v1.3.0", "m.ki", "var v=\"1.3.0\"\n")
    rc, out, err = kpm("outdated")
    check("outdated sees 1.3.0", rc == 0 and "1.3.0" in out, out)
    rc, out, err = kpm("update", "semverpkg")
    rec = json.load(open(os.path.join(pkgdir("semverpkg"), ".kpm.json")))
    check("update -> 1.3.0", rec.get("version") == "1.3.0", str(rec.get("version")))

    # ---- 7. GitLab adapter (gitlab+http://) ----
    reset_home(); REGISTRY.clear()
    g = reg("group", "glpkg", tags=["v0.5.0"])
    put_manifest(g, "v0.5.0", "glpkg", "0.5.0", ["g.ki"]); put_file(g, "v0.5.0", "g.ki", "var g=1\n")
    rc, out, err = kpm("install", "gitlab+%s/group/glpkg@^0.5.0" % BASE)
    check("gitlab install rc==0", rc == 0, err)
    check("gitlab installed glpkg", os.path.exists(os.path.join(pkgdir("glpkg"), "g.ki")), err)
    if os.path.exists(os.path.join(pkgdir("glpkg"), ".kpm.json")):
        rec = json.load(open(os.path.join(pkgdir("glpkg"), ".kpm.json")))
        check("gitlab record re-parseable source", rec["source"].startswith("gitlab+"), rec.get("source"))
        # the recorded source must round-trip through update
        rc2, o2, e2 = kpm("update", "glpkg")
        check("gitlab update rc==0 (source round-trips)", rc2 == 0, e2)

    # ---- 8. version conflict (A->dep@^1, C->dep@^2) ----
    reset_home(); REGISTRY.clear()
    A = reg("x", "A"); C = reg("x", "C"); D = reg("x", "dep", tags=["v1.0.0", "v2.0.0"])
    put_manifest(A, "main", "A", "1.0.0", ["a.ki"], deps=["x/dep@^1.0.0"]); put_file(A, "main", "a.ki", "var a=1\n")
    put_manifest(C, "main", "C", "1.0.0", ["c.ki"], deps=["x/dep@^2.0.0"]); put_file(C, "main", "c.ki", "var c=1\n")
    for t in ["v1.0.0", "v2.0.0"]:
        put_manifest(D, t, "dep", t[1:], ["d.ki"]); put_file(D, t, "d.ki", "var d=1\n")
    rc, out, err = kpm("install", "x/A", "x/C")
    msg = (out + err).lower()
    check("incompatible constraints fail the install", rc != 0 and "no version of x/dep" in err, err)
    check("conflict names the unsatisfiable set", "satisfies all constraints" in msg, out + err)
    check("nothing installed on conflict (atomic resolve)", "satisfies all constraints" in msg and
          not os.path.exists(pkgdir("A")) and not os.path.exists(pkgdir("C")) and not os.path.exists(pkgdir("dep")))

    # ---- 9. cycle (A<->B) doesn't hang ----
    reset_home(); REGISTRY.clear()
    ca = reg("c", "A"); cb = reg("c", "B")
    put_manifest(ca, "main", "cyA", "1.0.0", ["a.ki"], deps=["c/B"]); put_file(ca, "main", "a.ki", "var a=1\n")
    put_manifest(cb, "main", "cyB", "1.0.0", ["b.ki"], deps=["c/A"]); put_file(cb, "main", "b.ki", "var b=1\n")
    rc, out, err = kpm("install", "c/A")
    check("cycle terminates", rc == 0, err)
    check("cycle installed both", os.path.exists(pkgdir("cyA")) and os.path.exists(pkgdir("cyB")))

    # ---- 10. misconfigured repositories (each must fail cleanly, non-zero, no crash) ----
    def expect_fail(label, key_setup, spec, needle):
        reset_home(); REGISTRY.clear(); key_setup()
        rc, out, err = kpm("install", spec)
        msg = (out + err).lower()
        refused = rc != 0 and needle.lower() in msg
        check(label, refused, "rc=%d out=%r err=%r" % (rc, out, err))
        return refused

    def m_missing():
        reg("e", "nomanifest")  # no kirito.json served
    expect_fail("missing kirito.json fails", m_missing, "e/nomanifest", "no kirito.json")

    def m_badjson():
        kk = reg("e", "badjson"); put_file(kk, "main", "kirito.json", "{ this is not json ")
    expect_fail("invalid JSON manifest fails", m_badjson, "e/badjson", "not valid json")

    def m_nomodules():
        kk = reg("e", "nomod"); put_file(kk, "main", "kirito.json", json.dumps({"name": "nomod", "version": "1.0.0"}))
    expect_fail("manifest without modules fails", m_nomodules, "e/nomod", "modules")

    def m_traversal():
        kk = reg("e", "evil")
        put_manifest(kk, "main", "evil", "1.0.0", ["../../escape.ki"])
        put_file(kk, "main", "../../escape.ki", "PWNED\n")
    traversal_refused = expect_fail("path-traversal module rejected", m_traversal, "e/evil", "unsafe")
    check("path traversal wrote nothing outside", traversal_refused and not os.path.exists(os.path.join(HOME, "escape.ki"))
          and not os.path.exists(os.path.join(HOME, "..", "escape.ki")))

    def m_badname():
        kk = reg("e", "badname"); put_file(kk, "main", "kirito.json",
            json.dumps({"name": "../oops", "version": "1.0.0", "modules": ["m.ki"]}))
    expect_fail("malicious package name rejected", m_badname, "e/badname", "invalid package name")

    def m_emptyimp():
        kk = reg("e", "emptyimp"); put_manifest(kk, "main", "emptyimp", "1.0.0", [".ki"])
        put_file(kk, "main", ".ki", "var x=1\n")
    expect_fail("empty-importable-name module rejected", m_emptyimp, "e/emptyimp", "empty importable name")

    def m_404mod():
        kk = reg("e", "missingmod"); put_manifest(kk, "main", "missingmod", "1.0.0", ["present.ki", "absent.ki"])
        put_file(kk, "main", "present.ki", "var p=1\n")  # absent.ki intentionally not served
    expect_fail("missing module file fails", m_404mod, "e/missingmod", "not found")

    def m_badsemver():
        reg("e", "notags", tags=[])  # constraint with no matching tags
        put_manifest(("e", "notags"), "main", "notags", "1.0.0", ["m.ki"])
    expect_fail("unsatisfiable constraint fails", m_badsemver, "e/notags@^9.9.9", "satisfies")

    # ---- 11. unrecognized host needs an explicit kind hint ----
    reset_home(); REGISTRY.clear()
    rc, out, err = kpm("install", "https://git.unknown.example/o/r")
    check("unknown host errors with guidance", rc != 0 and ("unrecognized git host" in (out+err)), err)

    # ---- 11b. a GitHub 3-component path is rejected with clear guidance (no confusing 404 later) ----
    rc, out, err = kpm("install", "owner/repo/oops")
    check("github nested path rejected", rc != 0 and "no nested paths" in (out + err), out + err)

    # ---- 12. remove of a not-installed package is a clean message, not a crash ----
    rc, out, err = kpm("remove", "doesnotexist")
    check("remove missing is graceful", rc == 0 and "not installed" in (out+err), out+err)

    # ---- 13. module-name collision detection ----
    # 13a. A second package that would shadow an already-installed module's importable name is
    #      refused; the first install stays put.
    reset_home(); REGISTRY.clear()
    a = reg("owner1", "pkgA"); b = reg("owner2", "pkgB")
    put_manifest(a, "main", "pkgA", "1.0.0", ["shared.ki"])
    put_file(a, "main", "shared.ki", "var v='A'\n")
    put_manifest(b, "main", "pkgB", "1.0.0", ["shared.ki"])
    put_file(b, "main", "shared.ki", "var v='B'\n")
    rc, out, err = kpm("install", "owner1/pkgA")
    check("collision setup: first install ok", rc == 0, err)
    rc, out, err = kpm("install", "owner2/pkgB")
    msg = (out + err).lower()
    check("cross-package collision rejected", rc != 0 and "already provided by" in msg, out + err)
    check("collision leaves the loser uninstalled", "already provided by" in msg and not os.path.exists(pkgdir("pkgB")))
    check("collision keeps the winner intact",
          os.path.exists(os.path.join(pkgdir("pkgA"), "shared.ki")))

    # 13b. A single manifest that declares two module paths mapping to the same importable name is
    #      refused before any files are written.
    reset_home(); REGISTRY.clear()
    d = reg("owner", "dup")
    put_manifest(d, "main", "dup", "1.0.0", ["foo\\bar.ki", "foo/bar.ki"])
    put_file(d, "main", "foo\\bar.ki", "var v=1\n")
    put_file(d, "main", "foo/bar.ki", "var v=2\n")
    rc, out, err = kpm("install", "owner/dup")
    msg = (out + err).lower()
    check("intra-manifest duplicate rejected",
          rc != 0 and "same importable name" in msg, out + err)
    check("intra-manifest duplicate wrote nothing", "same importable name" in msg and not os.path.exists(pkgdir("dup")))

    # 13c. A dependency chain whose two packages would install the same importable name is caught
    #      during the same install run — before any files land.
    reset_home(); REGISTRY.clear()
    top = reg("owner", "top"); dep = reg("owner", "dep")
    put_manifest(top, "main", "top", "1.0.0", ["thing.ki"], deps=["owner/dep"])
    put_file(top, "main", "thing.ki", "var v='top'\n")
    put_manifest(dep, "main", "dep", "1.0.0", ["thing.ki"])
    put_file(dep, "main", "thing.ki", "var v='dep'\n")
    rc, out, err = kpm("install", "owner/top")
    msg = (out + err).lower()
    check("intra-run collision (dep) rejected",
          rc != 0 and "already provided by" in msg, out + err)
    check("intra-run collision wrote no top", "already provided by" in msg and not os.path.exists(pkgdir("top")))

    # 13d. Reinstalling the SAME package is not a self-collision (excludeName path).
    reset_home(); REGISTRY.clear()
    s = reg("owner", "same")
    put_manifest(s, "main", "same", "1.0.0", ["same.ki"])
    put_file(s, "main", "same.ki", "var v=1\n")
    rc, out, err = kpm("install", "owner/same")
    check("self-reinstall setup ok", rc == 0, err)
    rc, out, err = kpm("install", "owner/same")
    check("reinstalling same package does not self-collide", rc == 0, err)

    # ---- 13e. cross-run reverse-dependency conflict is caught and the install is refused atomically.
    #      appA (installed) needs libX@^1; installing appB (needs libX@^2) must fail, changing nothing.
    reset_home(); REGISTRY.clear()
    appA = reg("r", "appA"); libX = reg("r", "libX", tags=["v1.0.0", "v2.0.0"]); appB = reg("r", "appB")
    put_manifest(appA, "main", "appA", "1.0.0", ["a.ki"], deps=["r/libX@^1.0.0"]); put_file(appA, "main", "a.ki", "var a=1\n")
    put_manifest(appB, "main", "appB", "1.0.0", ["b.ki"], deps=["r/libX@^2.0.0"]); put_file(appB, "main", "b.ki", "var b=1\n")
    for t in ["v1.0.0", "v2.0.0"]:
        put_manifest(libX, t, "libX", t[1:], ["x.ki"]); put_file(libX, t, "x.ki", "var x=1\n")
    rc, out, err = kpm("install", "r/appA")
    check("reverse-dep setup: appA + libX installed", rc == 0 and os.path.exists(pkgdir("libX")), err)
    recX = json.load(open(os.path.join(pkgdir("libX"), ".kpm.json")))
    check("reverse-dep setup: libX@1.0.0", recX.get("version") == "1.0.0", str(recX.get("version")))
    recA = json.load(open(os.path.join(pkgdir("appA"), ".kpm.json")))
    check("install record carries resolved dependencies", recA.get("dependencies") == ["r/libX@^1.0.0"], str(recA.get("dependencies")))
    rc, out, err = kpm("install", "r/appB")           # needs libX@^2, but installed appA needs libX@^1
    msg = (out + err).lower()
    check("cross-run reverse-dep conflict fails", rc != 0 and "satisfies all constraints" in msg, out + err)
    check("reverse-dep conflict wrote no appB", "satisfies all constraints" in msg and not os.path.exists(pkgdir("appB")))
    check("reverse-dep conflict left libX at 1.0.0",
          json.load(open(os.path.join(pkgdir("libX"), ".kpm.json"))).get("version") == "1.0.0")

    # ---- 13f. compatible constraints from two packages UNIFY to a single version satisfying both. ----
    reset_home(); REGISTRY.clear()
    p1 = reg("q", "p1"); p2 = reg("q", "p2")
    libY = reg("q", "libY", tags=["v1.0.0", "v1.5.0", "v1.8.0", "v2.0.0"])
    put_manifest(p1, "main", "p1", "1.0.0", ["p1.ki"], deps=["q/libY@^1.0.0"]); put_file(p1, "main", "p1.ki", "var a=1\n")
    put_manifest(p2, "main", "p2", "1.0.0", ["p2.ki"], deps=["q/libY@^1.5.0"]); put_file(p2, "main", "p2.ki", "var b=1\n")
    for t in ["v1.0.0", "v1.5.0", "v1.8.0", "v2.0.0"]:
        put_manifest(libY, t, "libY", t[1:], ["y.ki"]); put_file(libY, t, "y.ki", "var y=1\n")
    rc, out, err = kpm("install", "q/p1", "q/p2")     # ^1.0.0 AND ^1.5.0 -> highest common is 1.8.0
    check("compatible unify install ok", rc == 0, err)
    recY = json.load(open(os.path.join(pkgdir("libY"), ".kpm.json")))
    check("unified to 1.8.0 (satisfies ^1.0.0 and ^1.5.0)", recY.get("version") == "1.8.0", str(recY.get("version")))

    # ---- 13g. a deep transitive chain A->B->C->D resolves fully (exercises the multi-pass fixpoint). ----
    reset_home(); REGISTRY.clear()
    chain = ["cA", "cB", "cC", "cD"]
    for i, nm in enumerate(chain):
        k = reg("d", nm)
        deps = ["d/%s" % chain[i + 1]] if i + 1 < len(chain) else None
        put_manifest(k, "main", nm, "1.0.0", ["%s.ki" % nm], deps=deps)
        put_file(k, "main", "%s.ki" % nm, "var v=1\n")
    rc, out, err = kpm("install", "d/cA")
    check("deep chain install ok", rc == 0, err)
    check("deep chain installed the leaf", os.path.exists(pkgdir("cD")))
    check("deep chain installed all four", all(os.path.exists(pkgdir(n)) for n in chain))

    # ---- 13h. a self-dependency (A depends on A) terminates and installs once. ----
    reset_home(); REGISTRY.clear()
    sd = reg("d", "selfdep")
    put_manifest(sd, "main", "selfdep", "1.0.0", ["s.ki"], deps=["d/selfdep"])
    put_file(sd, "main", "s.ki", "var v=1\n")
    rc, out, err = kpm("install", "d/selfdep")
    check("self-dependency terminates", rc == 0, err)
    check("self-dependency installed", os.path.exists(pkgdir("selfdep")))

    # ---- 13i. re-resolving a package that bumped its OWN dependency must not falsely conflict with the
    #      stale dependency it previously recorded (its fresh manifest supersedes its own record). ----
    reset_home(); REGISTRY.clear()
    appc = reg("s", "appc"); lib = reg("s", "lib", tags=["v1.0.0", "v2.0.0"])
    for t in ["v1.0.0", "v2.0.0"]:
        put_manifest(lib, t, "lib", t[1:], ["l.ki"]); put_file(lib, t, "l.ki", "var l=1\n")
    put_manifest(appc, "main", "appc", "1.0.0", ["a.ki"], deps=["s/lib@^1.0.0"]); put_file(appc, "main", "a.ki", "var a=1\n")
    rc, out, err = kpm("install", "s/appc")
    recL = json.load(open(os.path.join(pkgdir("lib"), ".kpm.json")))
    check("self-bump setup: lib@1.0.0 via appc ^1", rc == 0 and recL.get("version") == "1.0.0", str(recL.get("version")))
    put_manifest(appc, "main", "appc", "1.1.0", ["a.ki"], deps=["s/lib@^2.0.0"])   # appc now needs lib@^2
    rc, out, err = kpm("install", "s/appc")           # must NOT conflict with appc's own old ^1 record
    check("self-bumped dependency does not falsely conflict", rc == 0, out + err)
    recL = json.load(open(os.path.join(pkgdir("lib"), ".kpm.json")))
    check("self-bumped dependency upgraded lib to 2.0.0", recL.get("version") == "2.0.0", str(recL.get("version")))

    # ---- 13j. a repo carrying NON-SEMVER tags (latest/nightly/…) still resolves a semver constraint —
    #      regression: semver.satisfies() throws on a non-semver version, so pickRef must skip them. ----
    reset_home(); REGISTRY.clear()
    mix = reg("m", "mixed", tags=["latest", "v1.0.0", "nightly", "v1.3.0", "release"])
    put_manifest(mix, "v1.3.0", "mixed", "1.3.0", ["m.ki"]); put_file(mix, "v1.3.0", "m.ki", "var v=1\n")
    rc, out, err = kpm("install", "m/mixed@^1.0.0")
    mp = os.path.join(pkgdir("mixed"), ".kpm.json")
    recM = json.load(open(mp)) if os.path.exists(mp) else {}
    check("non-semver tags are skipped, constraint still resolves",
          rc == 0 and recM.get("version") == "1.3.0", "rc=%d %s %s" % (rc, err, recM))

    # ---- 13k. removing a package that others depend on WARNS (does not silently break dependents). ----
    reset_home(); REGISTRY.clear()
    hostp = reg("w", "hostp"); depp = reg("w", "depp")
    put_manifest(hostp, "main", "hostp", "1.0.0", ["h.ki"], deps=["w/depp"]); put_file(hostp, "main", "h.ki", "var h=1\n")
    put_manifest(depp, "main", "depp", "1.0.0", ["d.ki"]); put_file(depp, "main", "d.ki", "var d=1\n")
    kpm("install", "w/hostp")
    depp_was_installed = os.path.exists(pkgdir("depp"))
    rc, out, err = kpm("remove", "depp")
    check("removing a depended-on package warns", rc == 0 and "required by" in (out + err) and "hostp" in (out + err), out + err)
    check("removed anyway (warning, not a block)", depp_was_installed and "removed depp" in out and not os.path.exists(pkgdir("depp")))

    # ---- 13l. a stalled host is bounded by the request timeout, not left to hang forever. The mock
    #      sleeps 5s for any /slowhost/ path; with KPM_TIMEOUT=1 the install must fail in ~1s. ----
    reset_home(); REGISTRY.clear()
    reg("slowhost", "x")
    t0 = time.time()
    rc, out, err = kpm("install", "slowhost/x", extra={"KPM_TIMEOUT": "1"})
    elapsed = time.time() - t0
    check("stalled host fails cleanly (does not hang)", rc != 0 and "network error fetching" in err, out + err)
    check("stalled host is bounded by the timeout (well under the 5s stall)",
          "network error fetching" in err and "/slowhost/x" in err and elapsed < 4.0, "elapsed=%.1fs %s" % (elapsed, err))

    # ---- 14. tag pagination: a repo with >100 tags, highest match on page 2 ----
    # Without paging kpm would only see the first 100 tags and resolve ^1.0.0 to v1.99.0; the correct
    # answer v1.149.0 lives on the second page.
    reset_home(); REGISTRY.clear()
    many_tags = ["v1.%d.0" % i for i in range(0, 150)]      # v1.0.0 .. v1.149.0 (insertion order)
    mt = reg("many", "tagspkg", tags=many_tags)
    put_manifest(mt, "v1.149.0", "tagspkg", "1.149.0", ["m.ki"]); put_file(mt, "v1.149.0", "m.ki", "var v=1\n")
    rc, out, err = kpm("install", "many/tagspkg@^1.0.0")
    check("pagination install rc==0", rc == 0, err)
    recpath = os.path.join(pkgdir("tagspkg"), ".kpm.json")
    rec = json.load(open(recpath)) if os.path.exists(recpath) else {}
    check("pagination resolves highest of >100 tags (v1.149.0)",
          rec.get("version") == "1.149.0", str(rec.get("version")))

    # ---- 15. same package NAME from a DIFFERENT source is refused (no silent clobber) ----
    reset_home(); REGISTRY.clear()
    o1 = reg("teamA", "widget"); o2 = reg("teamB", "widget")
    put_manifest(o1, "main", "widget", "1.0.0", ["w.ki"]); put_file(o1, "main", "w.ki", "var v='A'\n")
    put_manifest(o2, "main", "widget", "2.0.0", ["w.ki"]); put_file(o2, "main", "w.ki", "var v='B'\n")
    rc, out, err = kpm("install", "teamA/widget")
    check("name-source setup: first install ok", rc == 0, err)
    rc, out, err = kpm("install", "teamB/widget")
    msg = (out + err).lower()
    check("same-name different-source refused",
          rc != 0 and ("different source" in msg or "already installed from" in msg), out + err)
    rec = json.load(open(os.path.join(pkgdir("widget"), ".kpm.json")))
    check("refusal leaves the original intact", rec.get("source") == "teamA/widget", str(rec.get("source")))
    # ... but reinstalling the SAME source is still fine (the update path must not trip the guard).
    rc, out, err = kpm("install", "teamA/widget")
    check("same-source reinstall still allowed", rc == 0, err)

    # ---- 16. a corrupt .kpm.json is skipped, not fatal (list/outdated stay usable) ----
    reset_home(); REGISTRY.clear()
    gp = reg("z", "goodpkg"); put_manifest(gp, "main", "goodpkg", "1.0.0", ["m.ki"]); put_file(gp, "main", "m.ki", "var v=1\n")
    kpm("install", "z/goodpkg")
    os.makedirs(pkgdir("brokenpkg"), exist_ok=True)
    with open(os.path.join(pkgdir("brokenpkg"), ".kpm.json"), "w") as bf:
        bf.write("{ this is not valid json ")
    rc, out, err = kpm("list")
    check("list survives a corrupt record", rc == 0 and "goodpkg" in out, out + err)
    rc, out, err = kpm("outdated")
    check("outdated survives a corrupt record", rc == 0, out + err)

    # ---- 17. a token reaches only https://github.com, https://gitlab.com and the hosts the user lists ----
    def tokens_seen():
        return [(port, h.get("Authorization") or h.get("PRIVATE-TOKEN")) for port, _, h in SEEN]
    secret = {"GITHUB_TOKEN": "SECRET", "GITLAB_TOKEN": "SECRET"}
    for kind in ("github", "gitlab"):
        fresh(); publish("o", "r", "main", "1.0.0", {"r.ki": "var v=1\n"})
        rc, out, err = kpm("install", "%s+%s/o/r" % (kind, BASE), extra=secret)
        check("token not sent to an unlisted %s host" % kind, SEEN and all(t is None for _, t in tokens_seen()), str(tokens_seen()))
    check("a refused request says that no token was sent", "KPM_TOKEN_HOSTS" in kpm("install", "gitlab+%s/no/such" % BASE, extra=secret)[2])
    fresh(); publish("o", "r", "main", "1.0.0", {"r.ki": "var v=1\n"})
    publish("a", "app", "main", "1.0.0", {"app.ki": "var a=1\n"}, deps=["gitlab+%s/o/r" % BASE])
    rc, out, err = kpm("install", "a/app", extra=secret)
    check("token not sent to a host named by a dependency", rc == 0 and any(p.startswith("/api/v4") for _, p, _ in SEEN) and
          all(h.get("PRIVATE-TOKEN") is None for _, p, h in SEEN if p.startswith("/api/v4")), err)
    fresh(); publish("o", "r", "main", "1.0.0", {"r.ki": "var v=1\n"})
    rc, out, err = kpm("install", "gitlab+%s/o/r" % BASE, extra=dict(secret, KPM_TOKEN_HOSTS="git.example.com, " + BASE))
    check("token sent to a host listed in KPM_TOKEN_HOSTS", rc == 0 and tokens_seen() != [] and all(t == "SECRET" for _, t in tokens_seen()), err)

    # ---- 18. redirects: tokens stay behind, and nothing but HTTP 200 counts as content ----
    for status in (301, 302, 307, 308):
        fresh(); publish("o", "r", "main", "1.0.0", {"r.ki": "var v=1\n"})
        OVERRIDE["/api/v4/projects/o%2Fr"] = (status, {"Location": FOREIGN_BASE + "/elsewhere"}, "")
        OVERRIDE["/elsewhere"] = (200, {}, json.dumps({"default_branch": "main"}))
        rc, out, err = kpm("install", "gitlab+%s/o/r" % BASE, extra=dict(secret, KPM_TOKEN_HOSTS=BASE))
        check("redirect %d to another host does not carry PRIVATE-TOKEN" % status, rc == 0 and
              (FOREIGN.server_port, None) in tokens_seen() and (FOREIGN.server_port, "SECRET") not in tokens_seen(), err + str(tokens_seen()))
    fresh(); publish("o", "r", "main", "1.0.0", {"r.ki": "var v=1\n"})
    OVERRIDE[raw_path("o", "r", "main", "r.ki")] = (302, {"Location": "/moved/r.ki"}, "")
    OVERRIDE["/moved/r.ki"] = (200, {}, "var moved=1\n")
    rc, out, err = kpm("install", "o/r")
    check("host-relative redirect is followed", rc == 0 and content("r", "r.ki") == "var moved=1\n", err)
    fresh(); publish("o", "r", "main", "1.0.0", {"r.ki": "var v=1\n"})
    for label, answer, why in (("redirect loop", (302, {"Location": raw_path("o", "r", "main", "r.ki")}, "<html>moved</html>"), "-> HTTP 302"),
                               ("status 300", (300, {}, "<html>choices</html>"), "-> HTTP 300"),
                               ("redirect without a usable target", (302, {"Location": "ftp://x/r.ki"}, "<html>ftp</html>"),
                                "unsupported redirect to 'ftp://x/r.ki'")):
        fresh(); publish("o", "r", "main", "1.0.0", {"r.ki": "var v=1\n"})
        OVERRIDE[raw_path("o", "r", "main", "r.ki")] = answer
        rc, out, err = kpm("install", "o/r")
        check(label + " body is not installed as a module", rc == 1 and "module 'r.ki' not found at o/r@main" in err and why in err
              and not os.path.exists(pkgdir("r")), out + err)

    # ---- 19. installs are all-or-nothing ----
    fresh(); publish("o", "app", "main", "1.0.0", {"app.ki": "var v=1\n"}, deps=["o/lib"])
    publish("o", "lib", "main", "1.0.0", {"lib.ki": "var v=1\n"}); del REGISTRY[("o", "app")]["refs"]["main"]["app.ki"]
    rc, out, err = kpm("install", "o/app")
    check("failed download installs no package of the plan", rc == 1 and "  + lib.ki" in out
          and "module 'app.ki' not found at o/app@main" in err and not os.path.exists(pkgdir("lib"))
          and not os.path.exists(pkgdir("app")) and leftovers() == [], out + err + str(leftovers()))

    fresh(); publish("o", "r", "v1.0.0", "1.0.0", {"r.ki": "var v=1\n", "gone.ki": "var g=1\n"})
    kpm("install", "o/r@^1.0.0")
    publish("o", "r", "v1.1.0", "1.1.0", {"r.ki": "var v=2\n", "new.ki": "var n=1\n"})
    late = REGISTRY[("o", "r")]["refs"]["v1.1.0"].pop("new.ki")
    rc, out, err = kpm("update", "r")
    check("failed update leaves the old version whole", rc == 1 and "module 'new.ki' not found at o/r@v1.1.0" in err and content("r", "r.ki") == "var v=1\n"
          and record("r")["version"] == "1.0.0" and os.path.exists(os.path.join(pkgdir("r"), "gone.ki")), out + err)
    put_file(("o", "r"), "v1.1.0", "new.ki", late)
    rc, out, err = kpm("update", "r")
    check("update deletes the modules the new version dropped", rc == 0 and
          sorted(os.listdir(pkgdir("r"))) == [".kpm.json", "new.ki", "r.ki"] and leftovers() == [], out + err)

    # a package that cannot be swapped in takes the already swapped ones back
    fresh(); publish("o", "lib", "main", "1.0.0", {"lib.ki": "var v=1\n"}); publish("o", "app", "main", "1.0.0", {"app.ki": "var v=1\n"}, deps=["o/lib"])
    kpm("install", "o/app")
    publish("o", "lib", "main", "2.0.0", {"lib.ki": "var v=2\n"}); publish("o", "app", "main", "2.0.0", {"app.ki": "var v=2\n"}, deps=["o/lib"])
    if os.name == "posix" and os.geteuid() != 0:
        os.chmod(pkgdir("app"), 0o555)           # renaming a directory to a new parent needs write access to it
        rc, out, err = kpm("install", "o/app")
        os.chmod(pkgdir("app"), 0o755)
        check("failed swap restores the packages swapped before it", rc == 1 and "could not put the packages in place" in err and content("lib", "lib.ki") == "var v=1\n"
              and content("app", "app.ki") == "var v=1\n" and leftovers() == [], out + err + str(leftovers()))

    # a run killed between the two renames of a swap: the parked copy is the only one left
    fresh(); publish("o", "r", "main", "1.0.0", {"r.ki": "var v=1\n"}); kpm("install", "o/r")
    stage = os.path.join(HOME, ".kirito", "packages", ".kpm-stage-1")
    os.makedirs(os.path.join(stage, "new")); os.makedirs(os.path.join(stage, "old"))
    os.rename(pkgdir("r"), os.path.join(stage, "old", "r"))
    rc, out, err = kpm("update", "r")
    check("package parked by a killed run is restored", rc == 0 and "restored 'r'" in err and os.path.exists(pkgdir("r")), out + err)
    check("stale stage of a killed run is deleted", leftovers() == [], str(leftovers()))
    recent = os.path.join(HOME, ".kirito", "packages", ".kpm-stage-%d" % time.time_ns())
    shutil.copytree(pkgdir("r"), os.path.join(recent, "old", "r"))
    r_was_installed = os.path.exists(pkgdir("r"))
    rc, out, err = kpm("remove", "r")
    removed = "removed r" in out
    kpm("install", "o/nothing")
    check("removed package is not restored from a stage", r_was_installed and removed and not os.path.exists(pkgdir("r"))
          and os.path.exists(recent), out + err)

    # a run killed while deleting a stage leaves trash, never a half-deleted parked copy that recovery restores;
    # several parked copies: the newest stage's is restored
    fresh(); publish("o", "r", "main", "1", {"a.ki": "1", "b.ki": "1", "c.ki": "1"}); kpm("install", "o/r")
    packages = os.path.join(HOME, ".kirito", "packages")
    trash = os.path.join(packages, ".kpm-trash-5", "old", "r")
    shutil.copytree(pkgdir("r"), trash); os.remove(os.path.join(trash, "c.ki"))        # killed mid-deletion
    older = os.path.join(packages, ".kpm-stage-%d" % (time.time_ns() - 2000))
    newer = os.path.join(packages, ".kpm-stage-%d" % (time.time_ns() - 1000))
    shutil.copytree(pkgdir("r"), os.path.join(older, "old", "r"))
    for m in ("a.ki", "b.ki", "c.ki"):
        with open(os.path.join(older, "old", "r", m), "w") as f: f.write("0")      # an older whole version
    os.makedirs(os.path.join(newer, "new")); os.makedirs(os.path.join(newer, "old"))
    os.rename(pkgdir("r"), os.path.join(newer, "old", "r"))                          # parked, then killed
    rc, out, err = kpm("remove", "nothing")
    check("trash of a killed deletion is never restored, and is deleted",
          rc == 0 and os.path.exists(pkgdir("r")) and not os.path.exists(os.path.join(packages, ".kpm-trash-5")), out + err)
    check("the newest parked copy is restored, whole",
          {content("r", m) for m in ("a.ki", "b.ki", "c.ki")} == {"1"}, str({content("r", m) for m in ("a.ki", "b.ki", "c.ki")}))
    fresh(); publish("o", "r", "main", "1", {"a.ki": "1"}); kpm("install", "o/r")
    parked = os.path.join(packages, ".kpm-stage-%d" % time.time_ns(), "old", "r")
    shutil.copytree(pkgdir("r"), parked)
    rc, out, err = kpm("remove", "r")
    check("remove deletes the parked copies before the package", rc == 0 and not os.path.exists(parked)
          and not os.path.exists(pkgdir("r")), out + err)

    # killed at arbitrary moments, the package is always one whole version
    fresh(); publish("o", "r", "main", "1", {"a.ki": "1", "b.ki": "1", "c.ki": "1"}); kpm("install", "o/r")
    torn = []
    for i in range(2, 42):
        publish("o", "r", "main", str(i), {"a.ki": str(i), "b.ki": str(i), "c.ki": str(i)})
        proc = subprocess.Popen([KI, KPM_KI, "install", "o/r"], env=env(), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(0.002 * i); proc.kill(); proc.wait()
        if not os.path.exists(pkgdir("r")): kpm("remove", "nothing")       # any changing command recovers first
        if len({content("r", m) for m in ("a.ki", "b.ki", "c.ki")} | {record("r")["version"]}) != 1: torn.append(i)
    check("killed installs never leave a torn package", torn == [], str(torn))

    # ---- 20. a directory that kpm did not create is not replaced ----
    fresh(); publish("o", "mine", "main", "1.0.0", {"mine.ki": "var v=1\n"}); os.makedirs(pkgdir("mine"))
    with open(os.path.join(pkgdir("mine"), "notes.txt"), "w") as f: f.write("keep")
    rc, out, err = kpm("install", "o/mine")
    check("hand-made package directory is not replaced", rc == 1 and "exists but was not installed by kpm" in err and content("mine", "notes.txt") == "keep", out + err)

    # ---- 21. the record follows what the user asked for ----
    fresh(); publish("o", "r", "v1.0.0", "1.0.0", {"r.ki": "var v=1\n"}); kpm("install", "o/r@1.0.0"); kpm("install", "o/r@^1.0.0")
    check("new constraint is recorded although the version stays", record("r")["constraint"] == "^1.0.0", str(record("r")))
    os.remove(os.path.join(pkgdir("r"), "r.ki")); kpm("install", "o/r@^1.0.0")
    check("reinstall restores a deleted module", os.path.exists(os.path.join(pkgdir("r"), "r.ki")))

    fresh(); publish("o", "lib", "v1.0.0", "1.0.0", {"lib.ki": "var v=1\n"}); publish("o", "lib", "v2.0.0", "2.0.0", {"lib.ki": "var v=2\n"})
    publish("o", "app", "main", "1.0.0", {"app.ki": "var v=1\n"}, deps=["o/lib@^1.0.0"]); kpm("install", "o/app")
    publish("o", "app", "main", "1.1.0", {"app.ki": "var v=1\n"}, deps=["o/lib@^2.0.0"])
    rc, out, err = kpm("update", "--all")
    check("update --all follows a dependent that needs a newer dependency", rc == 0 and record("lib")["version"] == "2.0.0", out + err)
    fresh(); publish("o", "lib", "v1.0.0", "1.0.0", {"lib.ki": "var v=1\n"}); publish("o", "lib", "v2.0.0", "2.0.0", {"lib.ki": "var v=2\n"})
    publish("o", "app", "main", "1.0.0", {"app.ki": "var v=1\n"}, deps=["o/lib@^1.0.0"])
    kpm("install", "o/lib@2.0.0"); rc, out, err = kpm("install", "o/app", "--yes")
    check("package moved off its requested version keeps the request", rc == 0 and "was requested as @2.0.0" in err and record("lib")["constraint"] == "2.0.0", err)

    fresh(); publish("o", "r", "v1.0.0", "1.0.0", {"r.ki": "var v=1\n"}); publish("o", "r", "v1.1.0", "1.0.0", {"r.ki": "var v=1\n"})
    kpm("install", "o/r@^1.0.0"); rc, out, err = kpm("outdated")
    check("outdated does not report a package whose manifest lags behind its tag", "up to date" in out, out)
    REGISTRY.clear(); rc, out, err = kpm("outdated")
    check("outdated does not claim up to date when it could not ask", "could not determine" in out and "up to date" not in out, out)

    # ---- 22. resolution ----
    fresh(); publish("o", "lib", "v1.0.0", "1.0.0", {"lib.ki": "var v=1\n"}); publish("o", "lib", "v2.0.0", "2.0.0", {"lib.ki": "var v=1\n"}, deps=["o/extra"])
    publish("o", "extra", "main", "1.0.0", {"extra.ki": "var v=1\n"}); publish("o", "mid", "main", "1.0.0", {"mid.ki": "var v=1\n"}, deps=["o/lib@^1.0.0"])
    publish("o", "app", "main", "1.0.0", {"app.ki": "var v=1\n"}, deps=["o/lib@*", "o/mid"])
    rc, out, err = kpm("install", "o/app")
    check("dependency of a rejected version is not installed", rc == 0 and not os.path.exists(pkgdir("extra")) and "3 package(s) resolved" in out, out + err)
    fresh(); publish("Bob", "Lib", "main", "1.0.0", {"lib.ki": "var v=1\n"}, name="lib"); REGISTRY[("bob", "lib")] = REGISTRY[("Bob", "Lib")]
    publish("o", "app", "main", "1.0.0", {"app.ki": "var v=1\n"}, deps=["Bob/Lib"])
    rc, out, err = kpm("install", "bob/lib", "o/app")
    check("same repository in another letter case is one package", rc == 0 and "2 package(s) resolved" in out, out + err)
    fresh(); publish("o", "r", "fix#1?", "1.0.0", {"dir name/100%.ki": "var v=1\n"})
    rc, out, err = kpm("install", "o/r@fix#1?")
    check("refs and module paths are percent-encoded", rc == 0 and os.path.exists(os.path.join(pkgdir("r"), "dir name", "100%.ki")), out + err)
    rc, out, err = kpm("install", "o/r@main/../../../x/y/main")
    check("ref that climbs out of the repository is refused", rc == 1 and "no empty, . or .. components" in err, err)
    # A chain of n packages takes n passes; its cost must stay close to that of the same packages side by side.
    def graph_seconds(deps_of, n=24, tags=["v1.%d.0" % i for i in range(60)]):
        fresh()
        for i in range(n):
            publish("g", "p%d" % i, tags[-1], "1.59.0", {"p%d.ki" % i: "var v=1\n"}, deps=["g/p%d@^1.0.0" % d for d in deps_of(i, n)])
            REGISTRY[("g", "p%d" % i)]["tags"] = tags
        t0 = time.time(); rc, out, err = kpm("install", "g/p0@^1.0.0")
        return time.time() - t0 if rc == 0 else None
    flat = graph_seconds(lambda i, n: range(1, n) if i == 0 else [])
    deep = graph_seconds(lambda i, n: [i + 1] if i + 1 < n else [])
    check("deep graph does not re-match every tag on every pass", flat and deep and deep < 4 * flat, "flat %s, deep %s" % (flat, deep))

    # 10000 tags is where the walk stops: refuse, since the matching tag may be on the next page
    fresh(); publish("o", "r", "v1.0.0", "1.0.0", {"r.ki": "var v=1\n"}); REGISTRY[("o", "r")]["tags"] = ["v1.0.0"] * 10001
    rc, out, err = kpm("install", "o/r@^1.0.0")
    check("more tags than kpm reads is an error, not a silent cut", rc == 1 and "10000 tags or more" in err, out + err)
    OVERRIDE["/ghapi/repos/o/r/tags"] = (200, {}, '{"message": "maintenance"}')
    rc, out, err = kpm("install", "o/r@^1.0.0")
    check("tag answer that is not a list is an error", rc == 1 and "unexpected tag list" in err, err)
    OVERRIDE["/ghapi/repos/o/r"] = (200, {}, '{"default_branch": null}')
    rc, out, err = kpm("install", "o/r")
    check("repository without a default branch is named", rc == 1 and "no default branch" in err, err)

    # ---- 22b. a branch whose name starts like a version range is still a branch ----
    for branch in ("x-feature", "1.0-maintenance"):
        fresh(); publish("o", "r", "v1.0.5", "1.0.5", {"r.ki": "var v=1\n"}); publish("o", "r", branch, "0.0.1", {"r.ki": "var v=2\n"})
        rc, out, err = kpm("install", "o/r@" + branch)
        check("@%s installs the branch, not a tag" % branch, rc == 0 and "@" + branch + ")" in out, out + err)

    # ---- 22c. a package leaves the version the user asked for only with the user's agreement ----
    def pinned_lib(pin="2.0.0", need="^1.0.0"):
        fresh()
        for v in ("1.0.0", "1.5.0", "2.0.0"): publish("o", "lib", "v" + v, v, {"lib.ki": "var v='%s'\n" % v})
        publish("o", "lib", "main", "3.0.0", {"lib.ki": "var v='main'\n"})
        publish("o", "app", "main", "1.0.0", {"app.ki": "var v=1\n"}, deps=["o/lib@" + need if need else "o/lib"])
        rc, out, err = kpm("install", "o/lib@" + pin); assert rc == 0, err
        return snapshot()
    def snapshot():
        root = os.path.join(HOME, ".kirito", "packages")
        return {os.path.relpath(os.path.join(d, f), root): open(os.path.join(d, f), "rb").read() for d, _, fs in os.walk(root) for f in fs}
    question = "'lib' was requested as @2.0.0, but would move from v2.0.0 to v1.5.0, required by app (@^1.0.0)"
    for answer in ("y\n", "YES\n", " yes "):
        pinned_lib(); rc, out, err = kpm("install", "o/app", answer=answer)
        check("leaving a pin, answer %r: installed" % answer, rc == 0 and question in out and "[y/N]" in out and record("lib")["version"] == "1.5.0", out + err)
    for answer in ("n\n", "\n", "yep\n", "no\ny\n"):
        before = pinned_lib(); rc, out, err = kpm("install", "o/app", answer=answer)
        check("leaving a pin, answer %r: nothing changes" % answer, rc == 1 and question in out and "not agreed, so nothing was changed" in err and snapshot() == before, out + err)
    before = pinned_lib(); rc, out, err = kpm("install", "o/app")
    check("leaving a pin, end of input: nothing changes, and --yes is named", rc == 1 and question in out and "no answer, so nothing was changed" in err
          and "--yes" in err and snapshot() == before and leftovers() == [], out + err)
    for args in (["--yes", "o/app"], ["o/app", "-y"]):
        pinned_lib(); rc, out, err = kpm("install", *args)
        check("leaving a pin, %s: no question" % " ".join(args), rc == 0 and question in out and "[y/N]" not in out and record("lib")["version"] == "1.5.0", out + err)
    rc, out, err = kpm("update", "--all")
    check("a package that already left its pin only warns", rc == 0 and "agreement" not in out and "was requested as @2.0.0" in err, out + err)
    pinned_lib(); publish("o", "app", "main", "0.9.0", {"app.ki": "var v=0\n"}); kpm("install", "o/app")
    publish("o", "app", "main", "1.0.0", {"app.ki": "var v=1\n"}, deps=["o/lib@^1.0.0"]); before = snapshot()
    for command in (["update", "app"], ["update", "--all"], ["update", "lib", "app"]):
        rc, out, err = kpm(*command)
        check("%s asks before a pinned package moves" % " ".join(command), rc == 1 and question in out and snapshot() == before, out + err)
    rc, out, err = kpm("update", "--all", "--yes")
    check("update --all --yes moves it", rc == 0 and record("lib")["version"] == "1.5.0", out + err)
    pinned_lib("1.0.0", ">=1.0.0"); rc, out, err = kpm("install", "o/app")
    check("a pinned version that the new package accepts stays", rc == 0 and record("lib")["version"] == "1.0.0" and "agreement" not in out, out + err)
    rc, out, err = kpm("install", "o/lib@9.9.9", "o/app"); check("a request nothing satisfies is an error", rc == 1 and "no version of o/lib" in err, err)
    del REGISTRY[("o", "lib")]["tags"][0]; rc, out, err = kpm("update", "lib")
    check("a pin whose tag was deleted asks before moving, and without an answer changes nothing",
          rc == 1 and "this needs your agreement" in out and "nothing was changed" in err and record("lib")["version"] == "1.0.0", out + err)
    rc, out, err = kpm("update", "lib", "--yes")
    check("a pin whose tag was deleted moves with --yes", rc == 0 and record("lib")["version"] != "1.0.0", out + err)
    for need, to in (("main", "main"), ("^1.0.0", "v1.5.0")):
        pin = "2.0.0" if need == "main" else "main"
        before = pinned_lib(pin, need); rc, out, err = kpm("install", "o/app")
        check("pin @%s against a dependency on @%s asks" % (pin, need), rc == 1 and "was requested as @%s, but would move" % pin in out and "to " + to in out
              and snapshot() == before, out + err)
    pinned_lib("^1.0.0", None); rc, out, err = kpm("install", "o/app")
    check("a dependency that accepts any version leaves the pinned one", rc == 0 and record("lib")["version"] == "1.5.0" and "agreement" not in out, out + err)
    rc, out, err = kpm("update", "--all")
    check("... also in update --all", rc == 0 and record("lib")["version"] == "1.5.0", out + err)
    rc, out, err = kpm("install", "o/lib")
    check("the user's own new request needs no agreement", rc == 0 and record("lib")["ref"] == "main" and "agreement" not in out, out + err)
    fresh()
    for name in ("lib", "dep"):
        for v in ("1.0.0", "2.0.0"): publish("o", name, "v" + v, v, {name + ".ki": "var v=1\n"})
    publish("o", "app", "main", "1.0.0", {"app.ki": "var v=1\n"}, deps=["o/lib@^1.0.0", "o/dep@1.x"])
    kpm("install", "o/lib@2.0.0", "o/dep@^2.0.0"); rc, out, err = kpm("install", "o/app", answer="y\n")
    check("several moves are one question", rc == 0 and out.count("[y/N]") == 1 and "'lib' was" in out and "'dep' was" in out, out + err)
    publish("o", "app", "v1.0.0", "1.0.0", {"app.ki": "var v=1\n"}); publish("o", "tool", "main", "1.0.0", {"tool.ki": "var v=1\n"})
    publish("o", "tool", "main", "1.1.0", {"tool.ki": "var v=1\n"}, deps=["o/lib@2.0.0"])
    rc, out, err = kpm("install", "o/tool")
    check("a conflict is still a conflict, not a question", rc == 1 and "satisfies all constraints" in err and "agreement" not in out, out + err)

    # ---- 22d. commits and hashes ----
    sources = (("GitHub", "o/r"), ("GitLab", "gitlab+%s/o/r" % BASE))
    for host, source in sources:
        for ref, pin in (("v1.0.0", "^1.0.0"), ("nightly", "nightly")):
            fresh(); publish("o", "r", ref, "1.0.0", {"r.ki": "var v=1\n"}); rc, out, err = kpm("install", source + "@" + pin)
            first = commit_of("o", "r", ref)
            check("%s: the record of @%s holds commit and hashes" % (host, pin), rc == 0 and record("r")["commit"] == first
                  and record("r")["files"] == {"r.ki": hashlib.sha256(b"var v=1\n").hexdigest()}, out + err)
            SEEN.clear(); rc, out, err = kpm("update", "r")
            check("%s: unmoved tag %s is up to date without a download" % (host, ref), rc == 0 and "already up to date" in out
                  and not any("r.ki" in p for _, p, _ in SEEN), out + err)
            publish("o", "r", ref, "1.0.0", {"r.ki": "var v=2\n"}); second = commit_of("o", "r", ref); before = snapshot()
            moved = "the tag %s of %s now points to another commit (%s -> %s)" % (ref, "o/r" if host == "GitHub" else BASE[7:] + "/o/r", first[:12], second[:12])
            for command in (["install", source + "@" + pin], ["update", "r"], ["update", "--all"]):
                rc, out, err = kpm(*command)
                check("%s: moved tag %s stops %s" % (host, ref, command[0]), rc == 1 and moved in out and "up to date" not in out and snapshot() == before, out + err)
            rc, out, err = kpm("outdated")
            check("%s: outdated reports the moved tag %s" % (host, ref), rc == 0 and "r 1.0.0: the tag %s now points to another commit" % ref in out
                  and "up to date" not in out and "1 package(s)" in out, out + err)
            rc, out, err = kpm("update", "r", answer="y\n") if pin == "nightly" else kpm("update", "--all", "--yes")
            check("%s: agreed, the moved tag %s is installed" % (host, ref), rc == 0 and content("r", "r.ki") == "var v=2\n" and record("r")["commit"] == second, out + err)
            check("%s: ... and is up to date after that" % host, "all packages are up to date" in kpm("outdated")[1])

        # a branch moves by nature
        for spec in (source, source + "@main"):
            fresh(); publish("o", "r", "main", "1.0.0", {"r.ki": "var v=1\n"}); kpm("install", spec); SEEN.clear()
            rc, out, err = kpm("outdated")
            check("%s: branch that did not move is up to date, for one request" % host, "all packages are up to date" in out and len(SEEN) == 1, out + str(SEEN))
            publish("o", "r", "main", "1.0.0", {"r.ki": "var v=2\n"})
            rc, out, err = kpm("outdated"); check("%s: outdated sees new commits on a branch" % host, "r 1.0.0: main has new commits" in out, out + err)
            rc, out, err = kpm("update", "r")
            check("%s: moved branch is updated without a question" % host, rc == 0 and "agreement" not in out and content("r", "r.ki") == "var v=2\n"
                  and record("r")["commit"] == commit_of("o", "r", "main"), out + err)

        # a push in the middle of an install: everything comes from the commit the manifest came from
        for ref, pin in (("main", "main"), ("v1.0.0", "1.0.0")):
            fresh(); publish("o", "r", ref, "1.0.0", {"r.ki": "var v=1\n", "old.ki": "var o=1\n"}); first = commit_of("o", "r", ref)
            manifest = raw_path("o", "r", ref, "kirito.json") if host == "GitHub" else "/api/v4/projects/o%2Fr/repository/files/kirito.json/raw"
            AFTER[manifest] = lambda: (put_file(("o", "r"), ref, "r.ki", "var v=2\n"), REGISTRY[("o", "r")]["refs"][ref].pop("old.ki"))
            rc, out, err = kpm("install", source + "@" + pin)
            check("%s: manifest and modules of @%s come from one commit" % (host, pin), rc == 0 and not AFTER and content("r", "r.ki") == "var v=1\n"
                  and content("r", "old.ki") == "var o=1\n" and record("r")["commit"] == first, out + err)

        # a full commit id needs no lookup and never goes out of date
        fresh(); publish("o", "r", "main", "1.0.0", {"r.ki": "var v=1\n"}); first = commit_of("o", "r", "main"); publish("o", "r", "main", "2.0.0", {"r.ki": "var v=2\n"})
        rc, out, err = kpm("install", source + "@" + first.upper())
        check("%s: a commit id installs that commit with two requests" % host, rc == 0 and content("r", "r.ki") == "var v=1\n" and len(SEEN) == 2, out + err + str(SEEN))
        check("%s: ... and is up to date offline" % host, "all packages are up to date" in kpm("outdated", extra={"KPM_GITHUB_API": "http://127.0.0.1:1"})[1])
        rc, out, err = kpm("install", source + "@nosuch")
        check("%s: unknown ref is named" % host, rc == 1 and "cannot find the commit of" in err and "@nosuch" in err, err)

        # records of kpm before 1.6.0
        for ref, pin in (("v1.0.0", "^1.0.0"), ("main", None)):
            fresh(); publish("o", "r", ref, "1.0.0", {"r.ki": "var v=1\n"}); kpm("install", source + ("@" + pin if pin else ""))
            rec = record("r"); del rec["commit"], rec["files"]
            with open(os.path.join(pkgdir("r"), ".kpm.json"), "w") as f: json.dump(rec, f)
            rc, out, err = kpm("list"); check("%s: old record @%s is listed without a warning" % (host, ref), rc == 0 and "r 1.0.0" in out and err == "", out + err)
            check("%s: old record @%s, nothing newer" % (host, ref), "all packages are up to date" in kpm("outdated")[1])
            publish("o", "r", ref, "1.0.0", {"r.ki": "var v=3\n"}); rc, out, err = kpm("update", "r")
            check("%s: old record @%s gets commit and hashes" % (host, ref), rc == 0 and "agreement" not in out and record("r")["commit"] == commit_of("o", "r", ref)
                  and list(record("r")["files"]) == ["r.ki"], out + err)

    # files that are not what was installed
    for label, damage, word in (("edited", lambda p: open(p, "a").write("# mine\n"), "r.ki was changed"), ("missing", os.remove, "r.ki is missing")):
        fresh(); publish("o", "r", "v1.0.0", "1.0.0", {"r.ki": "var v=1\n", "s.ki": "var s=1\n"}); kpm("install", "o/r@^1.0.0")
        damage(os.path.join(pkgdir("r"), "r.ki"))
        rc, out, err = kpm("list"); check("list warns about an %s module" % label, rc == 0 and "r 1.0.0" in out and "'r' is not as installed: " + word in err and "s.ki" not in err, out + err)
        rc, out, err = kpm("outdated"); check("outdated reports an %s module" % label, word in out and "up to date" not in out and "1 package(s)" in out, out + err)
        rc, out, err = kpm("update", "r")
        check("update restores an %s module" % label, rc == 0 and "up to date" not in out and content("r", "r.ki") == "var v=1\n" and kpm("list")[2] == "", out + err)

    # answers that are not what the API promises
    fresh(); publish("o", "r", "v1.0.0", "1.0.0", {"r.ki": "var v=1\n"})
    for body in ('[{"name": "v1.0.0"}]', '[{"name": "v1.0.0", "commit": {"sha": "../../x"}}]', '[{"name": "v1.0.0", "commit": null}]'):
        OVERRIDE["/ghapi/repos/o/r/tags"] = (200, {}, body); rc, out, err = kpm("install", "o/r@^1.0.0")
        check("tag list %s is an error" % body, rc == 1 and "unexpected tag list" in err, err)
    OVERRIDE["/ghapi/repos/o/r/commits/main"] = (200, {}, "<html>hello</html>"); rc, out, err = kpm("install", "o/r")
    check("commit answer that is no id is an error", rc == 1 and "unexpected commit answer" in err, err)
    fresh(); publish("o", "r", "main", "1.0.0", {"r.ki": "var v=1\n"}); kpm("install", "o/r"); good = record("r")
    for key, value in (("commit", "x"), ("commit", 5), ("files", ["r.ki"]), ("files", {"r.ki": 1})):
        with open(os.path.join(pkgdir("r"), ".kpm.json"), "w") as f: json.dump(dict(good, **{key: value}), f)
        rc, out, err = kpm("list"); check("record with %s=%r is not valid" % (key, value), rc == 0 and "no valid install record" in err, out + err)

    # ---- 23. names: imports use slashes, and `<package>/<module>` resolves too ----
    fresh(); publish("o", "r", "main", "1.0.0", {"extra/util.ki": "var v='nested'\n", "a.b.ki": "var v=1\n", "a/b.ki": "var v=1\n"})
    rc, out, err = kpm("install", "o/r")
    probe = os.path.join(HOME, "probe.ki")
    with open(probe, "w") as f: f.write('import("io").print(import("extra/util").v, import("r/extra/util").v)\n')
    seen = subprocess.run([KI, probe], env=env(), capture_output=True, text=True).stdout
    check("nested module is importable by its path", rc == 0 and seen == "nested nested\n", out + err + seen)
    fresh(); publish("o", "a", "main", "1.0.0", {"x.ki": "var v=1\n"}); publish("o", "b", "main", "1.0.0", {"a/x.ki": "var v=2\n"})
    rc, out, err = kpm("install", "o/a", "o/b")
    check("module shadowed by another package's directory is refused", rc == 1 and "already provided by package 'a'" in err, out + err)
    for label, name, version, modules, why in (("name", "e\x1b[2J", "1.0.0", ["e.ki"], "invalid package name"),
                                               ("version", "e", "1.0\x1b]0;x\x07", ["e.ki"], "invalid version"),
                                               ("module path", "e", "1.0.0", ["e\n.ki"], "unsafe or invalid module path"),
                                               ("leading-dot name", ".kpm-stage-1", "1.0.0", ["e.ki"], "invalid package name"),
                                               ("leading-dash name", "-e", "1.0.0", ["e.ki"], "invalid package name")):
        fresh(); put_manifest(reg("o", "e"), "main", name, version, modules)
        rc, out, err = kpm("install", "o/e")
        check("hostile %s is refused and not echoed raw" % label, rc == 1 and why in err and "\x1b" not in out + err, repr(out + err))
    # kpm writes its install record after the modules, so a module of that name would be lost and the record's own
    # hash of it would never match (on Windows also under another case or with trailing dots or spaces).
    for module in (".kpm.json", ".KPM.json", ".kpm.json. "):
        fresh(); publish("o", "e", "main", "1.0.0", {"e.ki": "var v=1\n", module: "{}\n"})
        rc, out, err = kpm("install", "o/e")
        check("a module named like the install record (%r) is refused" % module,
              rc == 1 and "reserved for kpm's install record" in err and not os.path.exists(pkgdir("e")), repr(out + err))
    fresh(); publish("o", "e", "main", "1.0.0", {"e.ki": "var v=1\n", "sub/.kpm.json": "{}\n"})
    rc, out, err = kpm("install", "o/e")
    check("a module .kpm.json in a sub-directory is an ordinary file", rc == 0 and os.path.exists(os.path.join(pkgdir("e"), "sub", ".kpm.json")), out + err)

    # ---- 24. damaged records, bad settings, unknown arguments ----
    for rec in ("{}", '{"name": "q"}', '{"name": 5, "version": [], "source": "a/b", "ref": "m"}', "[]"):
        fresh(); os.makedirs(pkgdir("q"))
        with open(os.path.join(pkgdir("q"), ".kpm.json"), "w") as f: f.write(rec)
        results = [kpm("list"), kpm("outdated"), kpm("update", "--all"), kpm("remove", "q")]
        check("record %s breaks no command" % rec, all("Traceback" not in r[2] for r in results) and "'q' has no valid install record" in results[0][2], str(results))
    for value in ("abc", "0", "-1", "nan", "inf", "1e300"):
        rc, out, err = kpm("install", "o/r", extra={"KPM_TIMEOUT": value})
        check("KPM_TIMEOUT=%s is refused" % value, rc == 1 and "KPM_TIMEOUT must be" in err, err)
    rc, out, err = kpm("where", extra={"HOME": "", "USERPROFILE": ""})
    check("missing home directory is a message, not a traceback", rc == 1 and err.startswith("kpm: cannot locate"), err)
    # A command that takes names refuses an option it does not know before it does anything; `help` takes nothing.
    for args in (["list", "x"], ["outdated", "--all"], ["where", "x"], ["version", "x"], ["update-kpm", "--help"], ["update-ki", "--froce"],
                 ["help", "extra"], ["--help", "x"], ["remove", "--force"], ["remove", "q", "-f"], ["install", "--bogus"],
                 ["install", "--yes", "o/r", "--force"], ["update", "--bogus"], ["update", "--all", "q"], ["update", "q", "--al"]):
        rc, out, err = kpm(*args)
        check("unknown argument is refused: " + " ".join(args), rc == 1 and "unexpected argument" in err, out + err)

    # ---- 25. update-kpm / update-ki, with a kpm copy whose fixed Kirito addresses point at the mock ----
    with open(KPM_KI, encoding="utf-8") as f: source = f.read()
    for name, url in (("RAW", "https://raw.githubusercontent.com"), ("API", "https://api.github.com"), ("GH", "https://github.com")):
        line = 'var %s = "%s"\n' % (name, url)
        assert line in source
        source = source.replace(line, 'var %s = "%s/self"\n' % (name, BASE))
    self_kpm = os.path.join(HOME, "my kpm.ki"); fake_ki = os.path.join(HOME, "fake ki")
    def self_run(*args):
        with open(self_kpm, "w", encoding="utf-8") as f: f.write(source)
        r = subprocess.run([KI, self_kpm] + list(args), env=env({"KPM_SELF": self_kpm, "KPM_KI_PATH": fake_ki}), capture_output=True, text=True, timeout=60)
        with open(self_kpm, encoding="utf-8") as f: now = f.read()
        return r.returncode, r.stdout, r.stderr, now
    fresh(); kpm_url = "/self/kiritolang/kiritolang.github.io/main/kpm/kpm.ki"
    for label, body, why in (("a login page", "<html>log in</html>", "did not return a kpm.ki"), ("an empty body", "", "did not return a kpm.ki"),
                             ("a kpm this ki cannot run", 'var KPM_VERSION = "99.0.0"\nvar x = (\n', "does not run on ki")):
        for flags in ([], ["--force"]):
            OVERRIDE[kpm_url] = (200, {}, body)
            rc, out, err, now = self_run("update-kpm", *flags)
            check("update-kpm %s keeps the installed kpm on %s" % (" ".join(flags), label), rc == 1 and why in err and now == source
                  and not os.path.exists(self_kpm + ".new"), out + err)
    newer = 'var KPM_VERSION = "99.0.0"\nimport("io").print(arglist)\n'; OVERRIDE[kpm_url] = (200, {}, newer)
    rc, out, err, now = self_run("update-kpm")
    check("update-kpm installs a newer kpm", rc == 0 and now == newer and not os.path.exists(self_kpm + ".new"), out + err)

    with open(os.path.join(HOME, "asset.ki"), "w") as f: f.write('import("io").print(import("sys").platform + "-" + import("sys").arch)\n')
    platform = subprocess.run([KI, os.path.join(HOME, "asset.ki")], env=env(), capture_output=True, text=True).stdout.strip()
    asset = "ki-" + platform + (".exe" if platform.startswith("windows") else "")
    binary = b"\x7fnew interpreter\x00\xff"
    def update_ki(tag, sums, *flags):
        root = "/self/kiritolang/kiritolang.github.io/releases/download/%s/" % tag
        OVERRIDE.clear(); OVERRIDE["/self/repos/kiritolang/kiritolang.github.io/releases/latest"] = (200, {}, json.dumps({"tag_name": tag} if tag else {}))
        OVERRIDE[root + asset] = (200, {}, binary)
        if sums is not None: OVERRIDE[root + "SHA256SUMS"] = (200, {}, sums)
        with open(fake_ki, "wb") as f: f.write(b"old")
        rc, out, err, _ = self_run("update-ki", *flags)
        with open(fake_ki, "rb") as f: return rc, f.read(), out + err
    digest = hashlib.sha256(binary).hexdigest()
    for label, got, ok, why in (("verified download", update_ki("99.0.0", digest + "  " + asset + "\n"), True, "upgraded ki -> 99.0.0"),
                                ("wrong checksum", update_ki("99.0.0", "0" * 64 + "  " + asset + "\n"), False, "checksum mismatch for " + asset),
                                ("unlisted asset", update_ki("99.0.0", digest + "  other\n"), False, "SHA256SUMS for 99.0.0 does not list"),
                                ("missing SHA256SUMS", update_ki("99.0.0", None), False, "release 99.0.0 publishes no SHA256SUMS"),
                                ("release tag that is no version", update_ki("nightly", digest + "  " + asset + "\n"), False,
                                 "the latest release does not carry a version tag"),
                                ("release answer without a tag", update_ki("", None), False, "the latest release does not carry a version tag")):
        check("update-ki %s: %s" % ("installs a" if ok else "keeps the old ki on a", label),
              got[0] == (0 if ok else 1) and got[1] == (binary if ok else b"old") and why in got[2] and "Traceback" not in got[2]
              and not os.path.exists(fake_ki + ".new"), str(got))
    got = update_ki("0.0.1", None)
    check("update-ki never downgrades by itself", got[:2] == (0, b"old") and "ki is up to date (" in got[2], str(got))
    if os.name == "posix": check("update-ki makes the new ki executable", update_ki("99.0.0", None, "--force")[0] == 0 and os.access(fake_ki, os.X_OK))

    # ---- 26. homes with spaces, non-ASCII letters, or that do not exist yet ----
    fresh(); publish("o", "r", "main", "1.0.0", {"r.ki": "var v=1\n"})
    for home in ("with space", "ünï", os.path.join("not", "yet", "there")):
        rc, out, err = kpm("install", "o/r", extra={"HOME": os.path.join(HOME, home)})
        check("install into home '%s'" % home, rc == 0 and os.path.exists(os.path.join(HOME, home, ".kirito", "packages", "r", "r.ki")), err)

    # ---- 27. what needs an https origin, which the mock has not: asked of kpm's own functions ----
    with open(probe, "w") as f: f.write('''
var kpm = import("kpm")
var show = import("io").print
for spec in ["o/r", "GitHub.com/o/r", "gitlab.com/o/r", "https://github.evil.example/o/r", "github+https://evil.example/o/r",
             "gitlab+http://gitlab.com/o/r", "github+https://GHE.acme.com:8443/o/r", "github+http://ghe.acme.com:8443/o/r"]:
    var src = kpm.parseSource(spec)
    var headers = kpm.srcHeaders(src)
    show(spec, src["apibase"], "PRIVATE-TOKEN" in headers or "Authorization" in headers)
for location in ["http://a.example/y", "//b.example/y", "/y"]:
    try:
        show(kpm.redirectTarget("https://a.example/x", location))
    catch as e:
        show(e)
''')
    seen = subprocess.run([KI, "--lib", os.path.dirname(KPM_KI), probe], env=dict(env(secret), KPM_GITHUB_API="", KPM_TOKEN_HOSTS="ghe.acme.com:8443"),
                          capture_output=True, text=True)
    want = """o/r https://api.github.com True
GitHub.com/o/r https://api.github.com True
gitlab.com/o/r https://gitlab.com/api/v4 True
https://github.evil.example/o/r https://github.evil.example/api/v3 False
github+https://evil.example/o/r https://evil.example/api/v3 False
gitlab+http://gitlab.com/o/r http://gitlab.com/api/v4 False
github+https://GHE.acme.com:8443/o/r https://ghe.acme.com:8443/api/v3 True
github+http://ghe.acme.com:8443/o/r http://ghe.acme.com:8443/api/v3 False
refusing a redirect from https to 'http://a.example/y'
https://b.example/y
https://a.example/y
"""
    check("host case, token hosts and https downgrade", seen.stdout == want, seen.stdout + seen.stderr)

finally:
    SERVER.shutdown()
    FOREIGN.shutdown()
    shutil.rmtree(HOME, ignore_errors=True)

print("\n%d checks passed, %d failed" % (PASS, len(FAILED)))
if FAILED:
    print("FAILURES: " + ", ".join(FAILED))
    sys.exit(1)
print("ALL KPM INTEGRATION TESTS PASSED")
