#!/usr/bin/env python3
"""Extract every fenced ```kirito block in docs/pages/*.md and run each through `ki`, asserting
no crash. This is the "documentation as executable tests" idea from Python's doctest culture: docs
that used to rot silently now fail the CI when a bumped stdlib signature or dropped built-in
breaks an example.

A block is EXCLUDED (not executed) if it is preceded by an HTML comment naming a directive that
says "this snippet is not runnable on its own":

    <!--norun-->                      generic skeleton (has `...` placeholders, no side-effect)
    <!--norun (reason)-->             same, with a human-readable reason

Blocks are otherwise concatenated with a small preamble that pre-imports `io` (docs commonly use
`io.print` without an explicit import for brevity) and executed as one program per block. Every block of one run
has the same fresh temporary directory as its working directory, removed at the end, so a block that writes a file
never writes into the caller's directory. A reader may run any block alone, so a block creates every file it reads.

Documented output is checked too. A line that is an `io.print(...)` call followed by a `# => VALUE` comment must
print VALUE: the printed text equals VALUE, or VALUE is the printed text followed by two or more spaces and a
note in parentheses (`# => 2  (floor division)`). The parentheses are what make it a note: without them a wrong
value such as `# => 1  2` for a line printing `1` would pass as `1` plus a note. A line that runs more than once
prints its outputs joined by ` / ` (`# => 0 / 1 / 2`), as does a value that spans lines (its trailing blank
lines left out). The printed text is compared as is, trailing spaces included. A commented line that never runs
fails. A `# =>` anywhere else (on its own line, after another statement) fails too: it would read as verified
while nothing checks it. Plain comments (`# a note`) are prose and are not checked.

Usage:
    tools/scripts/test_docs_examples.py                 # uses `ki` from PATH
    tools/scripts/test_docs_examples.py --ki PATH       # or a specific binary
    tools/scripts/test_docs_examples.py --timeout 60    # seconds per block (default 30)

Exit status: 0 iff every block passed or was skipped, 1 if any failed, 2 if no pages or no ki were found.
"""
import argparse
import glob
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))

# Only unindented (column-0) fences are tested. Indented fences appear inside list items and are
# almost always illustrative fragments (a one-line example next to a bullet); they don't stand on
# their own as runnable programs, and their closers are indented too, which makes them ambiguous
# to lex with a simple regex.
# A directive is the one comment on the line right above the fence: `.*?` alone could stretch from an earlier comment
# across prose to a later `-->`, so a `<!--norun-->` paragraphs away would have skipped a block that must run.
FENCE_RE = re.compile(
    r"(?:(?P<pre><!--(?:(?!-->).)*-->)[ \t]*\n)?"
    r"^```(?P<lang>kirito|ki)\s*\n(?P<body>.*?)^```",
    re.DOTALL | re.MULTILINE,
)


def extract_blocks(md_text):
    """Yield (line_no, body, skip_reason) tuples for every kirito/ki fence in `md_text`."""
    for m in FENCE_RE.finditer(md_text):
        pre = (m.group("pre") or "").strip()
        line = md_text[:m.start()].count("\n") + 1
        skip = None
        if pre:
            inner = pre[len("<!--"):-len("-->")].strip()
            if inner.startswith("norun"):
                skip = inner
        yield (line, m.group("body"), skip)


# Docs habitually use these modules without spelling out the `import(...)` for brevity — mirror
# what a reader would do at the REPL. The doc snippets that DO include their own imports are fine:
# Kirito allows re-importing (module cache dedups), and the `-w` flag silences the re-declaration
# warning so the run is clean.
PREAMBLE = "\n".join([
    "var io      = import(\"io\")",
    "var math    = import(\"math\")",
    "var random  = import(\"random\")",
    "var path    = import(\"path\")",
    "var sys     = import(\"sys\")",
    "var re      = import(\"regex\")",
    "var regex   = import(\"regex\")",
    "var json    = import(\"json\")",
    "var hash    = import(\"hash\")",
    "var complex = import(\"complex\")",
    "var matrix  = import(\"matrix\")",
    "var tensor  = import(\"tensor\")",
    "var time    = import(\"time\")",
    "",
])


# A checked print writes through this stream: the text still reaches whatever `io.stdout` is at that moment
# (an example may capture it), and a copy tagged with the line's id goes to the original stderr, which no
# example rebinds. \x02 id \x03 text \x04 cannot occur in documented output.
CHECK_STREAM = "\n".join([
    "class DocCheckStream:",
    "    var _init_ = Function(self, id): self.id = id",
    "    var write = Function(self, text):",
    "        io.stdout.write(text)",
    "        io.originalstderr.write(\"\\x02\" + String(self.id) + \"\\x03\" + text + \"\\x04\")",
    "    var flush = Function(self): io.stdout.flush()",
    "",
])
CHECK_RECORD = re.compile(r"\x02(\d+)\x03(.*?)\x04", re.DOTALL)
CHECKED_PRINT = re.compile(r"^(?P<indent>[ \t]*)io\.print\(")
ARROW_COMMENT = re.compile(r"^\s*#\s*=>\s?(?P<value>.*)$")
# A `# =>` outside a string literal: a documented output, which must be checked or reported, never ignored.
ARROW_ANYWHERE = re.compile(r"#\s*=>")


def call_end(line, open_paren):
    """Index of the `)` that closes the `(` at `open_paren`, skipping string literals; None if unclosed."""
    depth, i, quote = 0, open_paren, None
    while i < len(line):
        c = line[i]
        if quote:
            if c == "\\":
                i += 1
            elif c == quote:
                quote = None
        elif c in "\"'":
            quote = c
        elif c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return None


def has_arrow_comment(line):
    """Whether the line carries a `# =>` comment (outside string literals)."""
    i, quote = 0, None
    while i < len(line):
        c = line[i]
        if quote:
            if c == "\\":
                i += 1
            elif c == quote:
                quote = None
        elif c in "\"'":
            quote = c
        elif c == "#":
            return ARROW_ANYWHERE.match(line, i) is not None
        i += 1
    return False


def instrument(body):
    """Route every `io.print(...)  # => VALUE` line through a DocCheckStream.

    Returns (source, checks, problems): checks maps an id to (line number in the block, VALUE); problems lists
    commented prints that cannot be checked (the call spans lines or already names a stream)."""
    out, checks, problems = [], {}, []
    for number, line in enumerate(body.split("\n"), 1):
        m = CHECKED_PRINT.match(line)
        end = call_end(line, m.end() - 1) if m else None
        comment = ARROW_COMMENT.match(line[end + 1:]) if end is not None else None
        if not comment:
            if m and end is None and "# =>" in line:
                problems.append("line %d: a checked io.print must fit on its line" % number)
            elif has_arrow_comment(line):
                # A documented output this script cannot check would read as verified while nothing checks it.
                problems.append("line %d: `# =>` documents output, but only `io.print(...)  # => VALUE` is checked; "
                                "write it that way or make the comment prose" % number)
            out.append(line)
            continue
        args = line[m.end():end]
        if re.search(r"\bstream\s*=", args):
            problems.append("line %d: a checked io.print cannot name its own stream" % number)
            out.append(line)
            continue
        check_id = len(checks)
        checks[check_id] = (number, comment.group("value").rstrip())
        separator = ", " if args.strip() else ""
        out.append(line[:end] + separator + "stream = DocCheckStream(%d)" % check_id + line[end:])
    return "\n".join(out), checks, problems


def printed_outputs(stderr):
    """id -> the texts its line printed, one per run (each without its final newline)."""
    pending, done = {}, {}
    for check_id, text in CHECK_RECORD.findall(stderr):
        buf = pending.get(int(check_id), "") + text
        *complete, buf = buf.split("\n")
        pending[int(check_id)] = buf
        done.setdefault(int(check_id), []).extend(complete)
    return done


NOTE = re.compile(r" {2,}\(.*\)")


def matches(printed, documented):
    """The documented VALUE is the printed text, optionally followed by two or more spaces and a `(note)`."""
    if documented == printed:
        return True
    return (printed.strip() != "" and documented.startswith(printed)
            and NOTE.fullmatch(documented, len(printed)) is not None)


def output_problems(checks, stderr):
    outputs = printed_outputs(stderr)
    problems = []
    for check_id, (number, documented) in sorted(checks.items()):
        runs = outputs.get(check_id)
        if not runs:
            problems.append("line %d: documented `# => %s`, but the line never printed" % (number, documented))
            continue
        # A value that ends in a newline (a file's text, say) leaves a blank last line; docs leave it out.
        while len(runs) > 1 and runs[-1].strip() == "":
            runs = runs[:-1]
        # Only a Windows line end is dropped: a stray trailing space is a difference the reader cannot see.
        printed = " / ".join(r.removesuffix("\r") for r in runs)
        if not matches(printed, documented):
            problems.append("line %d: documented `# => %s`, printed `%s`" % (number, documented, printed))
    return problems


def run_block(ki, body, timeout, cwd):
    """Run `body` under `ki` in `cwd`; return (rc, combined stdout+stderr without check records, output problems)."""
    source, checks, problems = instrument(body)
    with tempfile.NamedTemporaryFile(mode="w", suffix=".ki", delete=False, encoding="utf-8") as f:
        f.write(PREAMBLE)
        f.write(CHECK_STREAM)
        f.write(source)
        tmp = f.name
    try:
        # -w silences the "re-declared in this block" warning when a snippet re-imports something
        # we've already pre-loaded — those warnings are noise, not failures.
        # An example that calls io.input gets its line from here: inheriting our stdin would make the result
        # depend on how this script was started (an open terminal or pipe blocks it until the timeout).
        try:
            p = subprocess.run([ki, "-w", tmp], capture_output=True, timeout=timeout, input=b"Ada\n", cwd=cwd)
        except subprocess.TimeoutExpired:
            return None, "no result within %d s" % timeout, problems
        stderr = p.stderr.decode(errors="replace")
        if p.returncode == 0:
            problems += output_problems(checks, stderr)
        return p.returncode, (p.stdout.decode(errors="replace") + CHECK_RECORD.sub("", stderr)), problems
    finally:
        os.unlink(tmp)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ki", default="ki", help="path to the ki interpreter")
    ap.add_argument("--pages", default=os.path.join(ROOT, "docs", "pages"),
                    help="docs/pages directory to scan")
    ap.add_argument("--timeout", type=int, default=30, help="seconds per block (default 30)")
    args = ap.parse_args()
    if args.timeout <= 0:
        ap.error("--timeout must be a positive number of seconds")
    ki = shutil.which(args.ki)
    if ki is None:
        print("ki not found: " + args.ki, file=sys.stderr)
        return 2
    # The blocks run in a temporary directory, so a relative --ki must be resolved against ours first.
    ki = os.path.abspath(ki)

    pages = sorted(glob.glob(os.path.join(args.pages, "*.md")))
    if not pages:
        print("no pages found under " + args.pages, file=sys.stderr)
        return 2

    with tempfile.TemporaryDirectory(prefix="kirito-docs-") as cwd:
        return run_pages(ki, pages, args.timeout, cwd)


def run_pages(ki, pages, timeout, cwd):
    total = 0
    ran = 0
    skipped = 0
    checked = 0
    failed = []
    for page in pages:
        rel = os.path.relpath(page, ROOT)
        with open(page, encoding="utf-8") as f:
            md = f.read()
        for line, body, skip in extract_blocks(md):
            total += 1
            if skip is not None:
                skipped += 1
                continue
            rc, out, problems = run_block(ki, body, timeout, cwd)
            ran += 1
            checked += len(instrument(body)[1])
            if rc != 0:
                failed.append((rel, line))
                print("  FAIL  %s:%d  (%s)" % (rel, line, "timed out" if rc is None else "exit %d" % rc))
                for tail in out.strip().splitlines()[-8:]:
                    print("        " + tail)
            elif problems:
                failed.append((rel, line))
                print("  FAIL  %s:%d  (documented output)" % (rel, line))
                for problem in problems:
                    print("        " + problem)
    print()
    print("%d fenced blocks total (%d ran, %d skipped by <!--norun-->, %d failed); %d documented outputs checked"
          % (total, ran, skipped, len(failed), checked))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
