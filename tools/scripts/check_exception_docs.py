#!/usr/bin/env python3
"""Compare the error messages thrown in src/kirito with the ones documented in the exceptions page.

Both directions are checked:
  - every message src/ can throw is documented (or is on the reviewed ALLOWED list below);
  - every documented message still exists in src/.

Where messages come from: the first argument of KiritoError / TensorError / RegexError / DeflateError /
ProcError, the strings handed to helpers that throw (CARRIERS), the messages the compiler puts in bytecode,
the analyzer's warnings, and `throw "..."` in the Kirito modules embedded in C++ raw strings. String
literals are joined across `+` and `?:`; every run-time part becomes a wildcard.

How the page is read: in each table whose first header starts with "Message" or "Warning", every `code span`
of the first column is one message. `<text>` in it stands for any text and `…` for omitted text.

A documented and a thrown message match when one, read as a pattern, matches the other.

Usage:
    tools/scripts/check_exception_docs.py              # check, print the gaps
    tools/scripts/check_exception_docs.py --list       # print every extracted message and its origin

Exit status: 0 both directions agree, 1 there are gaps, 2 the check itself could not run.
"""
import argparse
import itertools
import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
WILD = "\x01"          # a run-time part of a message
MIN_LETTERS = 4        # fewer literal letters than this identify nothing
# Far below the real counts: fewer means the extraction broke, not that the code shrank.
MIN_CPP, MIN_KIRITO, MIN_WARNINGS, MIN_DOCUMENTED = 500, 50, 8, 300

# Exception type -> how its message reaches the program (the engines' errors are rethrown with a prefix).
ERROR_TYPES = {
    "KiritoError": "{}",
    "TensorError": "{}",
    "ProcError": "{}",
    "RegexError": WILD + ": {}",
    "DeflateError": WILD + ": {}",
}

# Helpers that throw a message they are given: name -> (index of the message argument, how it is thrown).
CARRIERS = {
    "fail": (0, "JSON parse error: {} at byte " + WILD),
    "syntaxError": (0, WILD + ": {} at position " + WILD),
    "sslError": (0, "{}" + WILD),
    "invokeOp": (4, "{}"),
    "rootedIterate": (3, "{}, got '" + WILD + "'"),
    "streamIterate": (2, "{}, got '" + WILD + "'"),
    "notIterableError": (0, "{}, got '" + WILD + "'"),
    "pathFailure": (0, "{}: '" + WILD + "': " + WILD),
}

# Throws whose message arrives from elsewhere: (file, expression) -> where it is read instead.
PASSED_ON = {
    ("runtime.hpp", "notFound"): "invokeOp, see CARRIERS",
    ("runtime.hpp", "err"): "rootedIterate and streamIterate, see CARRIERS",
    ("exceptions.hpp", 'context+", got \'"+typeName+"\'"'): "notIterableError, see CARRIERS",
    ("lexer.hpp", "err"): "decodeCookedEscape, see OUT_PARAMETERS",
    ("parser.hpp", "err"): "decodeCookedEscape, see OUT_PARAMETERS",
    ("stdlib_complex.hpp", 'std::string(nm)+": "+msg'): "the domain predicates, see PREDICATES",
    ("stdlib_gzip.hpp", 'msg.rfind("gzip:",0)==0?msg:"gzip: "+msg'): "a DeflateError",
    ("dispatcher.hpp", "locatedMessage(e,sourceFile)"): "an error the worker's evalIn threw, with its file:line:col",
}

# Variables that carry a message out of a function to a throw in another file.
OUT_PARAMETERS = {("common.hpp", "err")}

# Files with functions that return the message of a rejected argument, or nullptr for a good one.
PREDICATES = {"stdlib_complex.hpp": WILD + ": {}"}

# Messages no Kirito program can cause, each with the reason. The text uses the page's notation.
_CORRUPT_VM = "a broken VM invariant, not reachable by a program"
_CHECKED_FIRST = "every path that reaches this rejects the argument earlier with a documented message"
_UNSET_PRIMITIVE = ("a primitive is only made by its constructor or by the deserializer, which always runs "
                    "_setstate_ and drops the object when that fails")
_OPENSSL = "OpenSSL failing on arguments that were already validated, e.g. out of memory"
ALLOWED = {
    "internal error: unknown bytecode opcode": _CORRUPT_VM,
    "internal error: re-raise with no exception in flight": _CORRUPT_VM,
    "unsupported numeric operator": _CORRUPT_VM,
    "'break'/'continue' outside a loop": "the parser rejects it first ('break' outside loop)",
    "dangling backslash in string": "the lexer reports an unterminated string first",
    "_bool_ requires an active interpreter context": "an instance always knows the VM that owns it",
    "_hash_ requires an active interpreter context": "an instance always knows the VM that owns it",
    "int: base must be between 2 and 36": "fromstring checks the base first",
    "<op>: unexpected wait result": "the switch above it handles every result",
    "<op>: timed out": "no caller passes TimedOut on: Queue maps it to full/empty, Lock, Semaphore and Event "
                       "return False, Barrier reports it as broken",
    "parallel.Queue: uninitialized queue": _UNSET_PRIMITIVE,
    "parallel.Lock: uninitialized lock": _UNSET_PRIMITIVE,
    "parallel.Event: uninitialized event": _UNSET_PRIMITIVE,
    "parallel.Semaphore: uninitialized semaphore": _UNSET_PRIMITIVE,
    "parallel.Barrier: uninitialized barrier": _UNSET_PRIMITIVE,
    "parallel.spawn: could not load '<f>'": "the worker's evalIn throws first for a file that does not load",
    "parallel: invalid task handle": "a Task cannot be forged, serialized or passed to another VM, so its id is "
                                     "always one the dispatcher made",
    "internal error: module '<name>' has no native state": "only a native module's setup() sets the state, and "
                                                           "Kirito code cannot reach it",
    "process timed out": "sys catches the ProcTimeout and words it: <fn>: '<program>' timed out after <timeout> seconds",
    "pbkdf2: iterations must be >= 1": _CHECKED_FIRST,
    "empty argument list": _CHECKED_FIRST,
    "transpose of last two axes needs rank >= 2": _CHECKED_FIRST,
    "wrong number of indices for this tensor": _CHECKED_FIRST,
    "cannot index a 0-D tensor": _CHECKED_FIRST,
    "min is not defined for this dtype (it is not ordered)": _CHECKED_FIRST,
    "max is not defined for this dtype (it is not ordered)": _CHECKED_FIRST,
    "outer requires two 1-D tensors": "tensor.outer flattens its operands first",
    "write private key PEM…": _OPENSSL,
    "write public key PEM…": _OPENSSL,
    "sign…": _OPENSSL,
    "verify init…": _OPENSSL,
    "rsa init…": _OPENSSL,
    "rsa oaep setup…": _OPENSSL,
    "aesencrypt init…": _OPENSSL,
    "aesencrypt aad…": _OPENSSL,
    "aesencrypt final…": _OPENSSL,
    "aesencrypt tag…": _OPENSSL,
    "aesdecrypt init…": _OPENSSL,
    "aesdecrypt aad…": _OPENSSL,
    "aesdecrypt set tag…": _OPENSSL,
}


class CheckError(Exception):
    """The check cannot run or cannot be trusted."""


# --- reading C++ ------------------------------------------------------------------------------------------

TOKEN = re.compile(r'''
      (?P<raw>R"(?P<tag>[^(\s]*)\((?P<body>.*?)\)(?P=tag)")
    | (?P<comment>//[^\n]*|/\*.*?\*/)
    | (?P<string>"(?:\\.|[^"\\\n])*")
    | '(?:\\.|[^'\\\n])+'
    | [A-Za-z_]\w* | \d[\w.']* | :: | -> | [=!<>]= | \S
''', re.S | re.X)
ESCAPES = {"n": "\n", "t": "\t", "r": "\r", "0": "\0"}
OPEN, CLOSE = set("([{"), set(")]}")


def unescape(literal):
    def one(m):
        code = m.group(1)
        if code[0] == "x" and len(code) > 1:
            return chr(int(code[1:], 16))
        return ESCAPES.get(code, code)
    return re.sub(r"\\(x[0-9a-fA-F]+|.)", one, literal[1:-1], flags=re.S)


def tokenize(text):
    """(token, line) pairs without comments and raw strings, and the raw strings as (body, line)."""
    tokens, raws, line, at = [], [], 1, 0
    for m in TOKEN.finditer(text):
        line += text.count("\n", at, m.start())
        at = m.start()
        if m.group("raw"):
            raws.append((m.group("body"), line))
            tokens.append(('""', line))
        elif not m.group("comment"):
            tokens.append((m.group(), line))
    return tokens, raws


def split_top(tokens, separator):
    parts, depth = [[]], 0
    for t in tokens:
        if t in OPEN:
            depth += 1
        elif t in CLOSE:
            depth -= 1
        if depth == 0 and t == separator:
            parts.append([])
        else:
            parts[-1].append(t)
    return parts


def closing(tokens, start):
    """Index of the bracket that closes the one at `start`."""
    depth = 0
    for i in range(start, len(tokens)):
        if tokens[i] in OPEN:
            depth += 1
        elif tokens[i] in CLOSE:
            depth -= 1
            if depth == 0:
                return i
    raise CheckError("unbalanced brackets")


def split_conditional(tokens):
    """The two results of a top-level `c ? a : b`, or None."""
    parts = split_top(tokens, "?")
    if len(parts) == 1:
        return None
    rest = tokens[len(parts[0]) + 1:]
    depth = nested = 0
    for i, t in enumerate(rest):
        if t in OPEN:
            depth += 1
        elif t in CLOSE:
            depth -= 1
        elif depth == 0 and t == "?":
            nested += 1
        elif depth == 0 and t == ":":
            if nested == 0:
                return rest[:i], rest[i + 1:]
            nested -= 1
    raise CheckError("a conditional expression without ':'")


def texts_of(tokens):
    """Every text a C++ string expression can produce, with WILD for what is only known at run time."""
    if not tokens:
        return [""]
    branches = split_conditional(tokens)
    if branches:
        return texts_of(branches[0]) + texts_of(branches[1])
    terms = split_top(tokens, "+")
    if len(terms) > 1:
        return ["".join(combination) for combination in itertools.product(*map(texts_of, terms))]
    if all(t[0] == '"' for t in tokens):
        return ["".join(map(unescape, tokens))]
    if tokens[0] == "(" and closing(tokens, 0) == len(tokens) - 1:
        return texts_of(tokens[1:-1])
    if tokens[:4] == ["std", "::", "string", "("] and closing(tokens, 3) == len(tokens) - 1:
        inner = split_top(tokens[4:-1], ",")
        if len(inner) == 1:
            return texts_of(inner[0])
    return [WILD]


def is_specific(message):
    return len(re.findall(r"[A-Za-z]", message)) >= MIN_LETTERS


def assigned_texts(tokens, name):
    """The texts given to variable `name` anywhere in a file."""
    found = []
    for i in range(len(tokens) - 2):
        if tokens[i] == name and tokens[i + 1] == "=":
            end = next((j for j in range(i + 2, len(tokens)) if tokens[j] == ";"), len(tokens))
            found += texts_of(tokens[i + 2:end])
    return found


def callee(expression):
    """The function an expression's tokens call first, past any namespace qualifiers (tensor::axisOutOfRange)."""
    i = 0
    while i + 2 < len(expression) and expression[i + 1] == "::":
        i += 2
    return expression[i:]


def returned_texts(tokens, name):
    """The texts returned by the function `name` defined in a file."""
    for i in range(1, len(tokens) - 1):
        if tokens[i] == name and tokens[i - 1] == "string" and tokens[i + 1] == "(":
            body = closing(tokens, i + 1) + 1
            if body < len(tokens) and tokens[body] == "{":
                block = tokens[body:closing(tokens, body)]
                return [text for j, t in enumerate(block) if t == "return"
                        for text in texts_of(block[j + 1:block.index(";", j)])]
    return []


class Source:
    """The messages of src/: text -> sorted origins `file:line`."""

    def __init__(self):
        self.thrown, self.kirito, self.warnings, self.unresolved = {}, {}, {}, []

    def read(self, directory):
        files = {}
        for name in sorted(f for f in os.listdir(directory) if f.endswith(".hpp")):
            with open(os.path.join(directory, name), encoding="utf-8") as f:
                pairs, raws = tokenize(f.read())
            files[name] = ([t for t, _ in pairs], [line for _, line in pairs], raws)
        for name, (tokens, lines, raws) in files.items():
            self._read_throws(name, tokens, lines, [other for other, _, _ in files.values()])
            self._read_bytecode(name, tokens, lines)
            self._read_predicates(name, tokens, lines)
            self._read_carriers(name, tokens, lines)
            self._read_warnings(name, tokens, lines)
            for body, line in raws:
                self._read_kirito(name, body, line)

    def _add(self, table, message, origin):
        table.setdefault(re.sub(WILD + "+", WILD, message), []).append(origin)

    def _read_throws(self, name, tokens, lines, all_files):
        for i, t in enumerate(tokens):
            if t not in ERROR_TYPES or tokens[i - 1] in ("struct", "class", "explicit", "~"):
                continue
            start = i + 1
            if re.fullmatch(r"[a-z]\w*", tokens[start]):     # KiritoError name(...)
                start += 1
            if tokens[start] != "(":
                continue
            message = split_top(tokens[start + 1:closing(tokens, start)], ",")[0]
            if not message or message[0] == "const" or message[:3] == ["std", "::", "string"] and len(message) == 4:
                continue                                      # a declaration, not a throw
            if "".join(message) in ("e.what()", "e.message()", "err.message()", "std::string(e.what())"):
                continue                                      # a rethrow
            origin, expression = "%s:%d" % (name, lines[i]), "".join(message)
            texts = list(filter(is_specific, texts_of(message))) or self._resolve(message, tokens, all_files)
            if not texts and (name, expression) not in PASSED_ON and callee(message)[0] not in CARRIERS:
                self.unresolved.append((origin, expression))
            for text in texts:
                template = "{}" if text.startswith("gzip:") else ERROR_TYPES[t]
                self._add(self.thrown, template.format(text), origin)

    @staticmethod
    def _resolve(message, tokens, all_files):
        """The texts of a message held in a variable or built by a function."""
        texts, call = [], callee(message)
        if len(message) == 1:
            texts = assigned_texts(tokens, message[0])
        elif len(call) > 1 and call[1] == "(" and call[0] not in CARRIERS:
            texts = [text for other in all_files for text in returned_texts(other, call[0])]
        return list(filter(is_specific, texts))

    def _read_bytecode(self, name, tokens, lines):
        for i in range(len(tokens) - 5):
            if tokens[i:i + 5] == ["addConst", "(", "vm_", ".", "makeString"] and tokens[i + 6][0] == '"':
                self._add(self.thrown, unescape(tokens[i + 6]), "%s:%d" % (name, lines[i]))

    def _read_predicates(self, name, tokens, lines):
        for i, t in enumerate(tokens):
            if name in PREDICATES and t == "return":
                statement = tokens[i + 1:tokens.index(";", i)]
                if statement[-2:] == [":", "nullptr"]:
                    for text in filter(is_specific, texts_of(statement)):
                        self._add(self.thrown, PREDICATES[name].format(text), "%s:%d" % (name, lines[i]))

    def _read_carriers(self, name, tokens, lines):
        for i, t in enumerate(tokens[:-1]):
            if t not in CARRIERS or tokens[i + 1] != "(":
                continue
            index, template = CARRIERS[t]
            arguments = split_top(tokens[i + 2:closing(tokens, i + 1)], ",")
            if len(arguments) <= index:
                continue
            message = arguments[index]
            if len(message) == 1 and message[0][0] != '"' or message[1:] == [".", "c_str", "(", ")"]:
                texts = assigned_texts(tokens, message[0])
            else:
                texts = texts_of(message)
            for text in filter(is_specific, texts):
                self._add(self.thrown, template.format(text), "%s:%d" % (name, lines[i]))
        for variable in (v for f, v in OUT_PARAMETERS if f == name):
            for text in filter(is_specific, assigned_texts(tokens, variable)):
                self._add(self.thrown, text, name)

    def _read_warnings(self, name, tokens, lines):
        for i, t in enumerate(tokens[:-4]):
            if t == "warnings_" and tokens[i + 2] == "push_back":
                fields = split_top(tokens[i + 5:closing(tokens, i + 4)], ",")
                for text in texts_of(fields[1]):
                    self._add(self.warnings, text, "%s:%d" % (name, lines[i]))

    def _read_kirito(self, name, body, first_line):
        for m in re.finditer(r"^[ \t]*throw[ \t]+(?=[(\"'f])", body, re.M):
            expression = kirito_expression(body, m.end())
            text = kirito_text(expression)
            if is_specific(text):
                self._add(self.kirito, text, "%s:%d" % (name, first_line + body.count("\n", 0, m.start())))


# --- reading Kirito ---------------------------------------------------------------------------------------

KIRITO_TOKEN = re.compile(r'''f?"(?:\\.|[^"\\\n])*"|f?'(?:\\.|[^'\\\n])*'|\#[^\n]*|[A-Za-z_]\w*|\n|[^\s]''')


def kirito_expression(body, start):
    """The tokens of the expression at `start`, which ends at the first newline outside brackets."""
    tokens, depth = [], 0
    for m in KIRITO_TOKEN.finditer(body, start):
        t = m.group()
        if t == "\n" or t[0] == "#":
            if depth == 0:
                break
            continue
        depth += (t in OPEN) - (t in CLOSE)
        tokens.append(t)
    return tokens


def kirito_text(tokens):
    if tokens and tokens[0] == "(" and closing(tokens, 0) == len(tokens) - 1:
        tokens = tokens[1:-1]
    text = ""
    for term in split_top(tokens, "+"):
        if len(term) == 1 and term[0][0] in "\"'":
            text += unescape(term[0])
        elif len(term) == 1 and term[0][0] == "f" and term[0][-1] in "\"'":
            text += re.sub(r"\{[^{}]*\}", WILD, unescape(term[0][1:]))
        else:
            text += WILD
    return text


# --- reading the page -------------------------------------------------------------------------------------

def documented_messages(path):
    """message -> line, for every code span in the first column of the message tables."""
    found = {}
    with open(path, encoding="utf-8") as f:
        lines = f.read().split("\n")
    in_fence = in_table = False
    for number, line in enumerate(lines, 1):
        if line.lstrip().startswith("```"):
            in_fence = not in_fence
        if in_fence or not line.startswith("|"):
            in_table = False
            continue
        first = line.split("|")[1].strip()
        if re.match(r"(Message|Warning)\b", first):
            in_table = True
        elif in_table and not re.fullmatch(r"[\s:-]*", first):
            for span in re.findall(r"`([^`]+)`", first):
                found.setdefault(span, number)
    return found


def from_page_notation(text):
    return re.sub(WILD + "+", WILD, re.sub(r"<[A-Za-z_][^<>]*>|…", WILD, text))


# --- comparing --------------------------------------------------------------------------------------------

def as_regex(message):
    return re.compile(".*".join(map(re.escape, message.split(WILD))), re.S)


class Matcher:
    """Finds whether any message of a collection describes the same error as a given one."""

    def __init__(self, messages):
        self.messages = [(m, as_regex(m)) for m in messages if is_specific(m)]

    def matches(self, message):
        pattern = as_regex(message)
        return any(regex.fullmatch(message) or pattern.fullmatch(other) for other, regex in self.messages)


def shown(message):
    return message.replace(WILD, "<*>").replace("\n", "\\n")


def check(source, documented):
    """The list of problems, as printable lines."""
    problems = []
    allowed = {from_page_notation(m): m for m in ALLOWED}
    described = Matcher([from_page_notation(m) for m in documented])
    excused = Matcher(allowed)
    produced = {**source.warnings, **source.kirito, **source.thrown}

    for text, line in sorted(documented.items(), key=lambda item: item[1]):
        message = from_page_notation(text)
        if not is_specific(message):
            problems.append("page line %d: `%s` is too vague to identify a message" % (line, text))
    existing = Matcher(produced)
    for text, line in sorted(documented.items(), key=lambda item: item[1]):
        if not existing.matches(from_page_notation(text)):
            problems.append("page line %d: documented, but not in src/: `%s`" % (line, text))
    for message, origins in sorted(produced.items(), key=lambda item: item[1][0]):
        if not described.matches(message) and not excused.matches(message):
            problems.append("%s: not documented: `%s`" % (origins[0], shown(message)))
    for message, text in allowed.items():
        if not existing.matches(message):
            problems.append("ALLOWED entry no longer in src/: `%s`" % text)
        if described.matches(message):
            problems.append("ALLOWED entry is documented, remove it from the list: `%s`" % text)
    for origin, expression in source.unresolved:
        problems.append("%s: cannot tell what this throws, extend CARRIERS: %s" % (origin, expression))
    return problems


def self_check(source, documented):
    for what, count, least in (("C++ messages", len(source.thrown), MIN_CPP),
                               ("Kirito module messages", len(source.kirito), MIN_KIRITO),
                               ("analyzer warnings", len(source.warnings), MIN_WARNINGS),
                               ("documented messages", len(documented), MIN_DOCUMENTED)):
        if count < least:
            raise CheckError("only %d %s found (at least %d expected): the extraction no longer "
                             "understands its input" % (count, what, least))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--src", default=os.path.join(ROOT, "src", "kirito"), help="directory of the C++ headers")
    parser.add_argument("--page", default=os.path.join(ROOT, "docs", "pages", "12-exceptions.md"),
                        help="the exceptions page (Markdown)")
    parser.add_argument("--list", action="store_true", help="print every extracted message and stop")
    args = parser.parse_args()
    try:
        if not os.path.isdir(args.src):
            raise CheckError("no such directory: " + args.src)
        if not os.path.isfile(args.page):
            raise CheckError("no such file: " + args.page)
        source = Source()
        source.read(args.src)
        documented = documented_messages(args.page)
        self_check(source, documented)
    except (CheckError, OSError, UnicodeDecodeError) as e:
        print("check_exception_docs: " + str(e), file=sys.stderr)
        return 2

    if args.list:
        for table in (source.thrown, source.kirito, source.warnings):
            for message, origins in sorted(table.items()):
                print("%-28s %s" % (origins[0], shown(message)))
        return 0

    problems = check(source, documented)
    for line in problems:
        print(line)
    print("%d messages in src/ (%d C++, %d Kirito modules, %d warnings), %d documented, %d allowed: %d problem(s)"
          % (len(source.thrown) + len(source.kirito) + len(source.warnings), len(source.thrown),
             len(source.kirito), len(source.warnings), len(documented), len(ALLOWED), len(problems)))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
