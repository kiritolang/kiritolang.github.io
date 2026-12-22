# Exceptions reference

Every error Kirito can throw — what it means, why it happens, and how to fix it. This page is a
catalogue; for the *language* mechanics of handling errors (`try` / `catch` / `finally` / `throw`),
see the [Errors course lesson](#course-11-errors) and the [Language guide](#language-guide).

## The exception model

Kirito has **two** exception types, sharing one `std::exception` base so a C++ host can catch either:

```
std::exception
   └── KiritoThrow          a raw Kirito `throw <value>` — carries the thrown value
          └── KiritoError   an interpreter diagnostic — carries a message string
```

- **`KiritoError`** is what the interpreter itself throws — a lexer/parser error, a type mismatch, a
  division by zero, a stdlib domain error, and so on. It carries a **message** (the text you see) and
  a source **span** (`file:line:col`). Inside Kirito a `try`/`catch` still catches it: the runtime
  **promotes the message to a Kirito `String`** at the catch site, so `catch as e:` binds `e` to that
  string. A message that quotes outside data (a class name from corrupt serialized data, say) may hold bytes
  that are not UTF-8; in the String each of them is shown as `\xhh`.
- **`KiritoThrow`** is what a Kirito `throw <value>` produces — it carries the **live value** you threw
  (a String, an instance of your own class, anything), so a **typed catch** (`catch String as e:`,
  `catch MyError as e:`) can route on the value's actual type through the class chain.

Both unwind the VM's block stack, running any `finally` and `with`-exit handlers on the way out, and
both accumulate a **traceback** (the call chain) as they cross frames.

### What a message looks like

`ki` prints an uncaught error on stderr as `file:line:col: error: message`, after a traceback when the
error happened at run time. Lines and columns count from 1, and a column counts characters (code points), as an
editor shows them, not UTF-8 bytes; a tab is one character. Warnings use the same positions.

```
prog.ki:3:11: error: name 'foo' is not defined
```

Inside a `catch` you get the message alone. The same channel carries non-fatal **`warning:`** lines from the static analyser (unused variable,
dropped value, unreachable code, …); those are not exceptions and never stop execution — disable them
with `ki -w`.

**How to read the tables.** Each `code span` in a *Message* column is one message, word for word: `<text>`
stands for a part that varies and `…` for text left out here.
`tools/scripts/check_exception_docs.py` compares these tables with the messages in the source, in both
directions.

### Catching errors — in Kirito

<!--norun (illustrative — risky/handle/cleanup are placeholders)-->
```kirito
try:
    risky()
catch ValueError as e:        # a typed catch: matches instances of ValueError (and subclasses)
    handle(e)
catch as e:                   # a bare catch: matches ANYTHING — including an interpreter KiritoError
    io.print(f"failed: {e}")  # e is the message String of an interpreter error, or the thrown value
finally:
    cleanup()                 # always runs
```

A **bare `catch`** also catches any C++ `std::exception` that crosses the native boundary (see
[Standard C++ exceptions](#standard-c-exceptions)) — a misbehaving native module can't escape a Kirito
`try`.

**What a `try` cannot catch** is an error in its own file that is found before the file runs: every lexer,
parser and name-resolution error, and the [compiler errors](#compiler-assignment-targets-nesting) of
module-level code. Two cases are catchable, because the code is compiled while the program already runs:

- a compiler error inside a **function body** is thrown when that function is first called;
- an error in an **imported file**, of any kind, is thrown by the `import(...)` call.

> **A typed `catch T as e` matches like [`isinstance`](builtins.html#sym-isinstance)** (they share one
> mechanism). A **class value** matches instances of exactly that class and of its subclasses, by identity:
> `catch a.MyError` does not catch a `MyError` from another module, nor one from a class that was since
> redefined under the same name. A **type-name String** matches by name instead: `catch "MyError"` catches a
> `MyError` from any module, `catch "a:MyError"` only the one of module `a` (see
> [qualified names](types.html#qualified-class-names-module-class)). Write the String form when the class may
> be a different object, for example after a redefinition.

**`StopIteration`** is a built-in exception class (always in scope). A [lazy generator](types.html#lazy-generators-iter-next)
raises `throw StopIteration()` from its `_next_` to signal the end of iteration; you can `catch
StopIteration as e:` and `isinstance(e, StopIteration)` matches it like any typed exception.

### Catching errors — as a C++ embedder

```cpp
try {
    Handle r = vm.runSource(src);
    std::printf("%s\n", vm.stringify(r).c_str());
} catch (const kirito::KiritoError& e) {
    std::cerr << e.what() << "\n";          // the message; e.file, e.span and e.traceback say where
} catch (const kirito::KiritoThrow&) {
    // an uncaught Kirito `throw` escaped; runSource normally re-wraps this as a KiritoError
    // ("uncaught exception: <value>") so you rarely catch KiritoThrow directly
} catch (const std::exception& e) {
    std::cerr << "fatal: " << e.what() << "\n";   // e.g. a std::bad_alloc a native couldn't handle
}
```

`KiritoError` **is-a** `KiritoThrow`, so if you distinguish them, order `catch (KiritoError&)` **before**
`catch (KiritoThrow&)`.

## Compile-time errors (thrown before your program runs)

These come from the lexer, parser, name resolver, and compiler. Those of the lexer, the parser and the
resolver are reported before any of the file runs; those of the compiler when the enclosing module or
function is compiled (see [what a `try` cannot catch](#catching-errors-in-kirito)). Fix the source and
re-run.

### Lexer — indentation

| Message | Cause | Fix |
|---|---|---|
| `inconsistent use of tabs and spaces in indentation` | A line's indent mixes tabs and spaces so it measures differently under tab=8 vs tab=1 | Indent with only tabs or only spaces |
| `inconsistent dedent` | A dedent doesn't line up with any enclosing indentation level | Align the dedented line to an existing outer block level |

### Lexer — literals & escapes

| Message | Cause | Fix |
|---|---|---|
| `invalid numeric literal '<text>'` | A base prefix without a digit of that base (`0x`), or a letter, digit or `_` glued to a number (`1e`, `1_000`, `0x1p3`, `0b2`); `<text>` is the whole glued run (`0b2`, `0xg1`) | Write at least one digit after `0x`/`0o`/`0b`, give an exponent digits, and leave out separators |
| `unterminated string` / `unterminated f-string` / `unterminated triple-quoted string` / `unterminated triple-quoted f-string` | A literal reaches the end of the file, a single-line one hits a newline, or a raw string ends on a lone backslash | Close the quote (or use a triple-quoted form to span lines) |
| `invalid \x escape (expected hex digit)` / `invalid \x escape (expected two hex digits)` | `\x` not followed by two hex digits | Supply two hex digits, e.g. `\x41` |
| `invalid escape '\<e>'` | An unrecognized backslash escape in a cooked string | Use a valid escape (`\n \t \r \0 \\ \" \'` `\xHH`) or a raw string |

### Lexer — tokens

| Message | Cause | Fix |
|---|---|---|
| `unexpected '!' (did you mean '!=' or 'not'?)` | A bare `!` (Kirito has no `!` unary operator) | Use `not` for negation or `!=` for inequality |
| `'<bracket>' was never closed` | The source ends inside a `(`, `[` or `{`; reported at that bracket's line:column (the innermost one when several are open), not at the end of the file. A closer that does not match the open bracket is reported by the parser at the closer (`expected ')'`) | Close the bracket the message points at |
| `invalid UTF-8 in source` | A byte sequence in the source file (in a string literal, a comment, anywhere) that is not valid UTF-8 | Save the file as UTF-8 |
| `unexpected character '<c>'` | A character that starts no token (`;`, `$`, `&`, a non-ASCII letter such as `é` outside a string), shown as written; a control character (C0, DEL or C1) is shown as `\xHH` of its code point | Remove it. Identifiers use ASCII letters, digits and `_` |

### Parser — expected token / syntax

| Message | Cause | Fix |
|---|---|---|
| `expected <what>` | A required token is missing (e.g. `')' after parameters`, `':' after Function parameters`, `a parameter name`, `a newline before an indented block`, `an indented block`, `'else' in a conditional expression`) | Add the missing token the message names |
| `expected end of statement` | Extra tokens after a complete statement (`var a = b = 1`, `import io`) | Split into separate statements or remove the trailing tokens |
| `expected an expression` | An expression was required but another token appeared — also for a comma with nothing before it in a call (`f(,)`, `f(1,,)`), for `x += 1`, a unary `+`, and a bare `throw` | Provide a valid expression |
| `expected a member name after '.'` | `.` not followed by a name | Write an attribute name after the dot |
| `expected an index expression inside '[ ]'` / `expected an index or slice inside '[ ]'` | An empty subscript (`x[]`), or an empty element in one (`x[1,]`) | Put an index/slice inside the brackets |
| `chained comparison is not allowed; connect the conditions with 'and'/'or' (e.g. 'a < b and b < c')` | A second comparison operator at one level (`a < b < c`, `1 == 1 == 1`, `x in y in z`) — Kirito comparisons do not chain | Join the conditions with `and`/`or`, or parenthesize an inner comparison you really mean (`(a == b) == c`) |
| `expression nested too deeply` | Nesting reaches the parser's budget of 2000 levels, of which the statement itself takes one: 1999 nested brackets or blocks parse and 2000 do not. Every link of an operator chain counts as a level too (`1 + 1 + …` with 2000 `+`; `.f()` is two links, a member and a call) | Flatten or split the expression |

### Parser — statement-context rules

| Message | Cause | Fix |
|---|---|---|
| `'break' outside loop` | `break` with no enclosing loop in its function or class body (a class body inside a loop is outside it) | Only use `break` inside `while`/`for` |
| `'continue' outside loop` | `continue` with no enclosing loop in its function or class body | Only use `continue` inside `while`/`for` |
| `'return' outside function` | `return` at module scope or in a class body, also one inside a function | Only `return` inside a function body |
| `two starred targets in assignment` | More than one `*name` in a target list | Use at most one starred target |
| `a starred target needs at least one other target beside it` | A lone starred target: `var *a = x`, `*a = x`, `for *a in xs:`, also with a trailing comma (`var *a, = x`) | Add the other targets, or copy the iterable with `List(x)` |
| `non-default parameter '<name>' follows a default parameter` | A parameter without a default declared after one with a default | Move defaulted parameters last |
| `duplicate parameter name '<name>'` | The same parameter name declared twice in a `Function(...)` parameter list — a hard parser error (not a warning; not catchable, since it aborts before execution) | Rename or remove the duplicate parameter |
| `a type annotation must name at least one type` | An empty union annotation `[]` on a parameter or return | Name at least one type inside the brackets, or omit the annotation |
| `duplicate type '<X>' in a union annotation` | The same type repeated in a union, e.g. `[Integer, Integer]` | Remove the duplicate member |
| `an inline function cannot be comma-packed here (its trailing comma is ambiguous); use an indented block body, or wrap it in a List with [ ]` | A bare comma-pack whose element is an inline-bodied `Function(): …` — e.g. `var f = Function(): return a, b` | Use an indented block body, or wrap the function in a List `[ ]` (a call-arg / list-element comma is fine) |

### Parser — switch / try

| Message | Cause | Fix |
|---|---|---|
| `a switch can have only one 'default'` | A second `default:` arm in a switch | Keep a single `default:` arm |
| `expected 'case' or 'default' in switch body` | A switch-body statement that isn't a `case`/`default` arm | Only put `case`/`default` arms in a switch body |
| `'try' needs at least one 'catch' or a 'finally'` | A `try` with no handler and no finally | Add a `catch` or `finally` clause |

### Parser — f-strings

| Message | Cause | Fix |
|---|---|---|
| `f-string '{...}' must contain a single expression` | A field is empty (`f"{}"`) | Put exactly one expression in the braces |
| `f-string '{...}' must contain an expression` | A field holds a statement (`f"{pass}"`) | Use an expression inside the braces |
| `unmatched '{' in f-string` | An opening `{` with no matching `}` | Balance the braces (or `{{` to escape a literal brace) |
| `single '}' in f-string` | A lone `}` in f-string text | Escape it as `}}` or add the matching `{` |

A syntax error inside a field (`f"{1 2}"`) is reported with the message of that error, at its place in the
file.

### Resolver — undefined names

| Message | Cause | Fix |
|---|---|---|
| `name '<X>' is not defined` | A reference bound to no parameter, no `var`/`for`/`class`/`catch`/`with` name in an enclosing scope, no run-scope binding, and no builtin — resolved at compile time, so it is **not** catchable | Declare the name (`var`) or fix the typo before use |
| `cannot assign to '<X>': it is captured from an enclosing function (write-through closures are not allowed — return the value or pass it as an argument)` | A nested function **rebinds** a variable captured from an enclosing **function** scope (a write-through closure), also a function literal in a parameter default that assigns a parameter. Forbidden uniformly so closures stay soundly inlinable. Reading a captured variable is fine; so is mutating a captured **container** (`box[0] = …`), and assigning a module-level or class name | Return the new value, capture a container and mutate its element, or pass the accumulator as an argument |
| `unknown type '<X>' in annotation (name a real type or class, or omit the annotation to accept any value — there is no 'Any')` | A parameter or return annotation names nothing that is a built-in type (one `isinstance` accepts), in scope, or a global class (`x: len`) | Name a real type/class, or omit the annotation to accept any value |

### Compiler — assignment targets & nesting

| Message | Cause | Fix |
|---|---|---|
| `invalid assignment target` | Assigning to something that isn't a name, index, or member (`f() = 1`, `[a, b] = …`) | Assign only to a name, `x[i]`, or `x.attr` |
| `starred expression is only valid as an assignment target` | `*expr` as an element of a bare comma list that is not a target | Only star a name on the left of `=`/`var`/`for` |
| `expression too deeply nested to evaluate` | Compiler-side nesting bound exceeded | Flatten or split the nested expression |

### Compiler — switch labels

| Message | Cause | Fix |
|---|---|---|
| `a switch case label must be a constant scalar — a literal or an expression over literals (a variable or a call is not allowed)` | A `case` label that reads runtime state (`case some_var`, `case f()`, an index/member) or is not a scalar (`case [1, 2]`) | Use a literal or a constant expression over literals (`case 3 + 4`, `case -1`) |
| `duplicate switch case value <value>` | Two `case` labels fold to the same constant of the same type | Make each case value distinct |

A label whose constant expression fails (`case 1 / 0`) reports that failure (`division by zero`).

### Compiler — `InlineFunction` (the inline-or-error guarantee)

All of these fire only with inlining enabled; `--no-inline` demotes `InlineFunction` to a plain
`Function` and none of them apply.

| Message | Cause | Fix |
|---|---|---|
| `an InlineFunction literal cannot be used as a value (it must be called directly, or bound with … to a name that is never bound again) — use Function for a first-class function value` | A bare `InlineFunction(...)` literal materialized as a value — passed as an argument, returned, put in a collection, or assigned to an existing name | Bind it with `var`, call it directly, or use `Function` |
| `InlineFunction cannot be a class method (dispatch is dynamic) — use Function` | An `InlineFunction` bound as a method in a `class` body | Use `Function` for the method |
| `cannot inline InlineFunction '<name>': it is recursive (an InlineFunction must be a direct, non-recursive call — use Function for a recursive helper)` | A self- or mutually-recursive `InlineFunction` | Use `Function` for a recursive helper |
| `cannot inline InlineFunction '<name>': inlining depth limit reached — use Function` | Inlined calls nested more than 8 deep | Reduce nesting, or use `Function` |
| `cannot inline InlineFunction '<name>': the call it is inlined into has grown to more than 20000 instructions — use Function` | Helpers that call each other several times multiply the inlined code | Use `Function` for the larger helpers |
| `cannot inline InlineFunction '<name>': it is called before its declaration or after the block that declares it, where it may not be set — declare it in an enclosing block, or use Function` | A call in the declaring scope that the declaration does not certainly precede, e.g. after the `if` that holds it | Move the declaration to an enclosing block, above the call |
| `cannot bind InlineFunction '<name>': the name is bound again at line <n>, so a call could not be inlined — give one of them another name, or use Function` | The name of an `InlineFunction` is assigned, declared or used as a loop, `catch` or `with` name elsewhere in its scope, or assigned by a function | Rename one of them, or use `Function` |
| `cannot inline InlineFunction '<name>': its body cannot be inlined in this version (it uses a class, a nested function, a parameter default that reads an enclosing name, or a name that is not a parameter, local, global, or capture) — use Function` | The body declares a class or a function of its own, or a parameter default references a captured/module name | Move the class or function out of the body, give the default a literal/parameter-only value, or use `Function` |
| `<name>() takes at most <n> positional argument(s) but <m> given` / `<name>() got an unexpected keyword argument '<k>'` / `<name>() got multiple values for argument '<k>'` / `<name>() missing required argument '<k>'` | An invalid argument list at an inlined call, reported at compile time in the wording a normal `Function` call has [at run time](#arity-positional-keyword-missing) (an anonymous `InlineFunction` is named `function`) | Fix the call's arguments |

(A type-annotation violation on an inlined `InlineFunction` — `argument '<x>' must be <T>, got <G>` /
`function must return <T>, got <G>` — is thrown at run time with the **same** message as a normal
`Function` call, and is catchable; see the annotations section of the [types](types.html) docs.)

### Compiler — calls

| Message | Cause | Fix |
|---|---|---|
| `positional argument follows keyword argument` | A positional argument written after a keyword argument in a call (a compile error, for every call) | Put all positional args before keyword args |
### Static analysis warnings (NOT exceptions)

The analyzer (`analyzer.hpp`) never throws — it prints `file:line:col: warning: <msg>` to stderr and
execution continues. Disable it with `ki -w` / `--no-warn`.

| Warning | Cause |
|---|---|
| `variable '<name>' is assigned but never used` | A function-local binding never read |
| `result of expression is unused; prefix with 'discard' to ignore it intentionally` | A bare expression statement whose non-`None` value is dropped |
| `variable '<name>' is re-declared in this block` | A `var` re-declared in the same block |
| `variable '<name>' shadows an outer '<name>'; nested blocks share the enclosing scope, … (use … to rebind, or rename)` | A `var` in a nested `if`/`while`/`for`/`with`/`try` block reuses a name already bound (as a `var`, a parameter, a `for` loop variable, or a `catch`/`with ... as` name) in an enclosing block of the **same** scope — because blocks share that scope, it silently rebinds the outer binding instead of making a new local. Use `=` to rebind, or a new name. (Shadowing an *enclosing scope's* name — a different function/module — is legitimate and not flagged.) |
| `unreachable code (the block already returns/throws/breaks/continues before this)` | A statement after a terminator in the same block |
| `self-assignment of '<name>' has no effect` | `x = x` (name-to-name) |
| `duplicate keyword argument '<name>' in call` | A call passes the same keyword name twice — a run-time error when executed, flagged early |
| `variable '<name>' is read before it is declared` | A local is read above its own `var` in the same scope (a run-time `name '<name>' is not defined`). Not reported when a loop may have run the declaration before |
| `variable '<name>' is used in its own initializer (reads the unassigned new binding)` | `var x = x` where `x` is not already bound: the initializer reads the not-yet-assigned new binding (a runtime `name '<name>' is not defined`), flagged early. A re-declaration `var x = 5; var x = x`, which reads the prior value, is **not** flagged |
| `duplicate key in dict literal (an earlier entry is overwritten)` | A dict literal repeats a constant key of the same type and value; the earlier entry is silently overwritten (last wins) |
| `this call always fails: <message>` | A call to a builtin whose arguments cannot bind (`len(1, 2)`); `<message>` is the error it will throw |
| `this division always fails (the divisor is zero)` | A number literal divided (`/`, `//`, `%`) by a literal zero |
| `a function annotated to return a value can end without returning one` | A function with a return annotation that excludes `None` whose body can run off its end |
| `todo: <message>` / `todo: not yet implemented` | A `todo` statement (a deliberate reminder), with or without its message |

## Runtime errors — the core language

Everything below is a `KiritoError` (catchable by a bare `catch`) unless the type is shown in **bold**.

### Type errors — operators

| Message | Cause | Fix |
|---|---|---|
| `type '<T>' does not support the binary operator '<op>' with '<U>'` | A built-in type with no such operator for that right operand: `<T>` is the left operand's type, `<U>` the right's (`True + 1`, `None + 1`, `{1} + {2}`, `1 + None`, `1 < "x"`, `"a" - "a"`, `[1] < 1`, `(1j) < (2j)`). Sorting (`sorted`/`sort`/`min`/`max`, and the elements of two Lists being compared) orders with `<`, so two unorderable values report the operator `'<'` | Use a supported type/operator |
| `type '<T>' does not support the unary operator '-'` | Unary `-` on a type lacking it (`-[1]`, `-"a"`, `-True`) | Use a supporting type |
| `'<Class>' has no operator '<_op_>'` | An operator on an instance whose class does not define its special method (`C() + 1` without `_add_`) | Define the method the message names |
| `can only concatenate String to String, not '<T>'` | `"a" + <non-String>` | Concatenate only Strings (convert with `String(x)`) |
| `can only concatenate List to List, not '<T>'` | `[...] + <non-List>` | Concatenate only Lists |
| `can only repeat String by an Integer` / `can only repeat List by an Integer` | `"x" * "y"` / `[1] * 2.0` | Repeat by an Integer count |
| `compare() expects a number, not '<T>'` | `n.compare(other)` with non-numeric `other` | Pass a number |
| `compare() reltol and abstol must be numbers` / `compare() reltol and abstol must be non-negative, got <r> and <a>` | A non-numeric, negative or NaN tolerance to `.compare` of an Integer, Float, Complex, Matrix, ComplexMatrix or Tensor | Pass numbers ≥ 0 |

### Type errors — arguments of built-ins and methods

| Message | Cause | Fix |
|---|---|---|
| `<who> expected <Type>, got '<T>'` | An argument of the wrong type to a native function or method; `<who>` names the function and, when it takes several, the parameter (`quote s expected String, got 'Integer'`, `mkdir existok expected Bool, got 'Integer'`, `shape dimension expected Integer, got 'String'`); for a method of String or List, the method and the parameter (`find start expected Integer, got 'String'`, `split sep expected String, got 'Integer'`, `ljust width ...`, `pop index ...`, `join element ...`, `String apply result ...`) | Pass the named type |
| `<who> expects a String, got '<T>'` / `<who> expects an Integer, got '<T>'` / `<who> expects a String or Bytes, got '<T>'` | The same, for functions that take only that type (`md5 expects a String or Bytes, got 'Integer'`) | Pass the named type |

### Type errors — protocol slots (callable / iterable / subscriptable / length / membership)

| Message | Cause | Fix |
|---|---|---|
| `type '<T>' is not callable` / `'<Class>' object is not callable` | Calling a non-callable value, or an instance whose class lacks `_call_` | Call a function/class/callable object, or define `_call_` |
| `type '<T>' is not iterable` / `'<Class>' is not iterable` | A `for` loop over a non-iterable (a call that asks for the elements names itself instead: see [Iteration](#iteration-join-apply)) | Iterate a collection/string/iterator, or define `_iter_` |
| `'<Class>'._iter_ must return an iterator, got '<T>' — call iter(...) on a collection, or return an object with a _next_ method` | A user `_iter_` returned a bare List/collection instead of an iterator | Return `iter(collection)`, a native iterator (`range`/`map`/…), or a `_next_`-style iterator object |
| `type '<T>' is not indexable` / `'<Class>' object is not indexable` | `x[i]` on a non-subscriptable value | Index a List/Dict/String/etc., or define `_getitem_` |
| `type '<T>' does not support item assignment` / `'<Class>' does not support item assignment` | `x[i] = v` on a value that can't be changed by index (a String, a Bytes, a range) | Use a List/Dict, or define `_setitem_` |
| `type '<T>' takes exactly one index` | Multi-key `x[i, j]` on a type accepting one index | Pass a single index |
| `type '<T>' does not support slicing` | `x[a:b]` on a non-sliceable type | Slice a String/Bytes/List/range |
| `type '<T>' has no length` / `'<Class>' has no length` | `len(x)` on a value with no length | Use a sized type / define `_len_` |
| `type '<T>' reported a negative length <n>` | `len(x)` on a value of a C++ native type whose `length()` returned a negative number | Fix the native type's `length()` |
| `type '<T>' does not support 'in'` / `'<Class>' does not support 'in'` | `x in y` where `y` has no membership | Use a container / define `_contains_` |
| `type '<T>' has no attribute '<name>'` | Reading a member a built-in value or a class value lacks, or setting one it cannot hold. `with x:` reads `_enter_`/`_exit_` this way | Use a valid attribute |
| `cannot assign to '<name>': it is read-only on type '<T>'` | Assigning a member a native value has but does not let you set (`r.generator = …`, `s.family = …`) | Create a new value instead |

### Attributes & private members

| Message | Cause | Fix |
|---|---|---|
| `'<class>' object has no attribute '<name>'` | Missing attribute/method on an instance | Reference an existing member |
| `module '<name>' has no member '<member>'` | `m.member` for a name the module does not export | Check the spelling with `inspect(m)` |
| `cannot assign to '<member>' of module '<name>' from outside it: a module's variables are changed by its own functions` | `m.member = v` on any module | Call a function of the module that sets it (`io.setstdout` for the standard streams) |
| `_init_() should return None, got '<T>'` | A class's `_init_` returned a value; the call returns the instance, so the value would be lost | Return nothing from `_init_` |
| `cannot assign to '<member>' of class '<name>' from outside it: a class's variables are changed by its own methods` | `Class.member = v` | Call a method that sets it, or set an attribute on an instance |
| `'Super' object has no attribute '<name>'` | `self._super_().<name>` not found on the parent chain | Reference a member the parent defines |
| `cannot access private member '<_name>' of '<T>' outside its class` | Touching a `_private` member from outside the class chain | Access it only from a method of the class/subclass |

### Names

| Message | Cause | Fix |
|---|---|---|
| `name '<X>' is not defined` | A local is **read or rebound before its own `var` runs**. A name declared in a scope is that scope's binding throughout, so it never silently reads an outer variable of the same name. (A name bound nowhere is caught earlier, [by the resolver](#resolver-undefined-names)) | Move the read below the `var`, or use a different name for the local |

### Indexing & slicing

| Message | Cause | Fix |
|---|---|---|
| `<T> index <i> out of range for length <n>` | An index past either end of a List, String, Bytes or `range` (`List index 7 out of range for length 3`); `<i>` is the index as written, a negative one before it counts from the end | Index within `0..len-1` (or `-len..-1` from the end) |
| `<T> index must be Integer, not '<U>'` / `range indices must be Integers or a Slice` | Non-Integer index of a List, String or Bytes (`List index must be Integer, not 'Float'`) | Use an Integer index |
| `slice indices must be Integer or None` | Non-Integer/None slice bound | Use Integer or `None` bounds |
| `slice step cannot be zero` | `x[a:b:0]` | Use a non-zero step |
| `slice.indices: length must be non-negative` | `s.indices(n)` of a Slice with a negative `n` | Pass a length ≥ 0 |
| `list slice assignment size mismatch: <n> target(s) but <m> value(s)` | `xs[::2] = […]` where an extended-step target and the value differ in length | Match the value length to the number of slice positions (a `step == 1` slice may resize) |
| `an index can have at most one ellipsis (...)` | More than one `...` in a subscript (`t[..., ...]`) | Use a single ellipsis |
| `List.pop index <i> out of range for length <n>` / `pop from empty List` | `pop(i)` past either end, `pop()` of an empty List | Pop only in-range from a non-empty list |
| `remove: value not in List` / `index: value not in List` | `list.remove(v)`/`list.index(v)` for a value not present | Check with `in` first |

### Dict keys / Set / hashing

| Message | Cause | Fix |
|---|---|---|
| `Dict has no key '<key>'` | `d[key]` on an absent key (`<key>` is `String(key)`); the C++ `Dict::at`, `Dict::operator[]`, `Value::at` and `Value::get` say the same | Check with `in` or use `.get(k, default)` |
| `remove: Dict has no key '<key>'` | `d.remove(key)` on an absent key (`<key>` is `String(key)`) | Check with `in` first |
| `unhashable type '<T>'` | An unhashable value as a Dict/Set key, a Set membership/`add`/`remove`/`discard`/`contains` probe, or in `hash()` (a Set read throws rather than silently returning `False`) | Use a hashable (immutable) key |
| `NaN cannot be used as a Dict or Set key (it is never equal to itself)` | A `NaN` Float as a Dict key / Set element | A `NaN` key could never be looked up — use a sentinel or `None` |
| `pop from an empty Set` | `set.pop()` when empty | Pop only from a non-empty set |
| `Dict changed size during a key comparison` / `Set changed size during a value comparison` | A user `_eq_` mutated the container while it was searching for a key | Don't mutate the container from its keys' `_eq_` |
| `sort: the List was changed while it was being sorted` | The `key` function or an element's `_lt_` changed the List that `xs.sort()` is sorting. The List keeps the change and stays unsorted | Sort a copy: `sorted(xs, ...)` |
| `remove: value not in Set` | `set.remove(v)` for an absent value | Use `discard` (no-op if absent) or check first |
| `pop: Dict has no key '<key>'` | `dict.pop(k)` (no default) for an absent key (`<key>` is `String(key)`) | Pass a default, or check with `in` |
| `popitem: dictionary is empty` | `dict.popitem()` on an empty Dict | Check the Dict is non-empty |

### Arithmetic

| Message | Cause | Fix |
|---|---|---|
| `division by zero` | `/` with a zero divisor | Check the divisor |
| `integer division by zero` / `float division by zero` | `//` or `divmod` by zero | Check the divisor |
| `integer modulo by zero` / `float modulo by zero` | `%` by zero | Check the divisor |
| `zero cannot be raised to a negative power` | `0 ** -n`, also from `math.pow` and a tensor `**` (an infinite exponent is not an error: `0.0 ** -math.inf` is `inf`) | Avoid a negative exponent on zero |
| `a negative base cannot be raised to a fractional power` | `(-2) ** 0.5`, also from `math.pow` and a tensor `**` (an infinite base or exponent is not an error: `(-math.inf) ** 0.5` is `inf`) | Use the `complex` module for such powers |

### Radix builtins (`bin` / `oct` / `hex`)

| Message | Cause | Fix |
|---|---|---|
| `<name> expects an Integer` | `bin`/`oct`/`hex` given a non-Integer | Pass an Integer; a `bits` value has its own `hex()`/`bin()` methods |

### Arity — positional / keyword / missing

Every argument error is reported in one wording for every callable: a Kirito function, a built-in and a
built-in method are named as `<fn>()` (a method by its own name; a class's `_init_` called by creating an
instance by the class, `Point()`), an anonymous function as `function`.

| Message | Cause | Fix |
|---|---|---|
| `<fn>() takes at most <N> positional argument(s) but <M> given` / `function takes at most <N> positional argument(s) but <M> given` / `<fn>() takes at most <N> positional argument(s) but <M> given (counting the bound receiver)` | Too many positional args. A method's `self` is not counted, unless the function has no parameter to receive it (a plain `Function` stored as a class variable and called through an instance): then both counts include the instance | Pass at most N; give a function called through an instance a first parameter for it |
| `<fn>() got an unexpected keyword argument '<name>'` / `function got an unexpected keyword argument '<name>'` | Keyword not matching any parameter, also any keyword to a callable that takes none (`zip(a, b, x = 1)`, a Bits type `bits.u8(value = 1)`) | Use a declared parameter name, or call positionally |
| `<fn>() got multiple values for argument '<name>'` / `function got multiple values for argument '<name>'` | Same parameter given twice | Pass it once |
| `<fn>() missing required argument '<name>'` / `function missing required argument '<name>'` | Required parameter unbound, also a built-in method called without one it needs (`"a".find()`, `[].append()`, `d.get()`, `xs.apply()`, `s.union()`) | Provide the argument |
| `<fn>() takes at least <N> positional argument(s) but <M> given` | Too few positional arguments to a built-in that reads its arguments by position and does not name the missing one (`min()`, `bits.u8()`, `matrix.get()`, a native method using `requireArgs`) | Provide the arguments |
| `argument '<name>' must be <Type>, got <T>` / `argument '<name>' must be one of [<T1>, <T2>], got <T>` | Parameter annotation violated (the second form for a union) | Pass a value of an annotated type |
| `function must return <Type>, got <T>` / `function must return one of [<T1>, <T2>], got <T>` | Return annotation violated, also by running off the end (`got None`) | Return an annotated type |
| `type '<T>' is not callable with keyword arguments` | Keyword arguments to a value that is not callable (`5(x = 1)`), or to a C++ object that defines a call without keywords | Call a callable, positionally where it takes no keywords |
| `<Class>() takes no arguments (no _init_ defined)` | Instantiating a class (with args) that has no `_init_` | Define `_init_` or drop the args |

### Unpacking

| Message | Cause | Fix |
|---|---|---|
| `cannot unpack non-iterable '<T>'` | `a, b = 5`, or an instance whose class has no `_iter_` | Unpack an iterable |
| `expected <N> value(s) to unpack, got <M>` / `expected <N> value(s) to unpack, got at least <M>` | Count mismatch, no star target. A lazy iterable (a generator, `map`, …) is pulled only until it yields one value too many, so its full count is unknown | Match the target count |
| `expected at least <N> value(s) to unpack, got <M>` | Too few values for a starred unpack | Provide enough values |

### Iteration / join / apply

A call that asks for the elements of a value that cannot be iterated (a built-in such as an Integer, an instance whose
class has no `_iter_`, an output stream) reports it in its own words and ends with the value's type: `sum(5)` gives
`sum() argument is not iterable, got 'Integer'`. The same ending, `, got '<T>'`, follows each message below that asks
for an iterable, and the iterable messages of `Bytes()`, `writelines`, `math.prod` and `random`.

| Message | Cause | Fix |
|---|---|---|
| `<fn>() argument is not iterable, got '<T>'` / `<who> expects an iterable, got '<T>'` | `sum`, `min`, `max`, `sorted` / `reversed`, `all`, `any`, `join`, `extend`, `math.prod` and the Set-algebra methods | Pass an iterable |
| `List() argument must be iterable, got '<T>'` / `Set() argument must be iterable, got '<T>'` / `Dict() argument must be iterable of pairs, got '<T>'` / `Dict() items must be [key, value] pairs, got '<T>'` | The collection constructors (the last: an element of `Dict(xs)` that is not a pair) | Pass an iterable (of pairs for Dict) |
| `update expects a Dict or an iterable of [key, value] pairs, got '<T>'` / `update: each pair must have exactly 2 elements (key, value), got '<T>'` | `d.update(5)` / `d.update([5])` | Pass a Dict or an iterable of pairs |
| `'<Class>' iterator has no _next_ method` | The iterator's class lost `_next_` while it was being iterated | Keep the method |
| `String apply result expected String, got '<T>'` / `Bytes apply: result must be a byte (0..255)` | The function given to `.apply` returns the wrong element type | Return a String / a 0–255 Integer |
| `update: each pair must have exactly 2 elements (key, value)` / `Dict() items must be [key, value] pairs` | Malformed pair in Dict update/construction | Provide 2-element pairs |

### Assert & raw throw

| Message | Cause | Fix |
|---|---|---|
| `assertion failed` | `assert cond` with a falsy `cond`. With a message (`assert cond, value`) that value is thrown instead | Fix the condition or the assumption |
| `uncaught exception: <value>` | A value thrown by `throw` (or `assert`) reached the top of the program, or the C++ host. Inside Kirito you catch the value itself. If the value's `_str_` fails, `<value>` reads `<Name object> (its _str_ failed: …)` and the location is kept | Catch it, or fix the cause |

### Recursion & nesting guards

| Message | Cause | Fix |
|---|---|---|
| `maximum recursion depth exceeded` | More than 1000 nested calls (350 in a sanitizer build), or about 6 MB of native stack (whichever comes first); or the first `import` of a `.ki` module, or loading a serialized function or class, with more than half of that stack in use, because parsing needs the rest | Reduce recursion; an embedder can raise the count with `setMaxCallDepth` |
| `maximum comparison recursion depth exceeded (cyclic structure?)` | Two structures nested more than 1000 deep, or cyclic, compared with `==`/`<`/`sort`/`min`/`max` | Avoid comparing cyclic structures |
| `structure too deeply nested to stringify` | `String(x)`/print of a structure >1000 deep (a cycle is fine: it prints as `[...]`) | Flatten the structure |
| `iterator recurses too deeply (does _iter_ return iter(self) or form a cycle?)` | A cyclic iterator — e.g. `_iter_` returns `iter(self)` (or `map(f, self)`), so each pulled element re-enters iteration without bottoming out | Return an iterator over a real collection (`iter(self.items)`) or a `_next_` object, not one that iterates the same instance |
| `'<Class>' _str_ recurses too deeply (does _str_ return self or a cycle of objects?)` | A user `_str_` that keeps returning new instances instead of a String | Return a String from `_str_` |

### Resource guards (repetition / padding / range)

| Message | Cause | Fix |
|---|---|---|
| `repeated String too large` / `repeated List too large` / `repeated Bytes too large` | `*` repetition past 256 Mi elements (or bytes) | Use a smaller count |
| `replace result too large` / `join result too large` | `String.replace`/`String.join` output exceeding the 256 MiB cap (memory-amplification guard; checked before the result is built, so nothing near the cap is allocated) | Reduce the input/replacement size |
| `range too large` | A `range` of more than 33554432 (2²⁵) elements | Use a smaller range |
| `product: result too large (> <N> combinations)` / `permutations: result too large (> <N> permutations)` / `combinations: result too large (> <N> combinations)` | An `itertools` combinator whose eager result would exceed 10 million elements (e.g. `permutations(range(13))`) | Reduce the input size / narrow `r` |
| `count: result too large (> <N> elements)` / `repeat: result too large (> <N> elements)` / `cycle: result too large (> <N> elements)` | `itertools.count`, `repeat` or `cycle` would build more than 10 million elements | Ask for fewer elements |
| `itertools.count step <step> is too small to advance from <x>` | A Float `step` that adding leaves the value unchanged (`count(1e16, 1.0, 1e16 + 4)`) | Use a larger step, or Integers |
| `range step cannot be zero` | `range(a, b, 0)` | Use a non-zero step |
| `range() got multiple values for argument '<start/stop/step>'` / `range() got an unexpected keyword argument '<name>'` / `range() missing required argument 'stop'` / `range() takes at most 3 positional argument(s) but <n> given` / `range expects Integers` | A malformed `range()` call | Fix the `range` args |
| `<op> width too large` / `zfill width too large` / `format width too large` / `format precision too large` | Padding/format width or precision exceeds the cap | Use a smaller width/precision |
| `<op>: width must be non-negative, got <w>` | A negative width to `ljust`/`rjust`/`center`/`zfill` (`<op>` is the method) | Pass a width ≥ 0 (a width up to the length returns the String unchanged) |
| `<op> fill must be a single character` | Multi-char fill to a padding method | Pass one character |
| `<op> result too large` | `ljust`/`rjust`/`center` whose multi-byte fill makes the padded result exceed the cap | Use a smaller width / a single-byte fill |

### String search & format methods

| Message | Cause | Fix |
|---|---|---|
| `substring not found` | `index`/`rindex` (throwing variants) with a missing substring | Use `find`/`rfind` (return -1) or check first |
| `empty separator` | `split`/`partition`/`rpartition` with an empty `sep` | Pass a non-empty separator |
| `unmatched '{' in format string` / `single '}' in format string` | Unbalanced brace in `.format()` | Balance braces / escape with `{{` and `}}` |
| `format field must be an index` / `format index <i> out of range for <n> argument(s)` | A field of `.format()` that is no index, or one past its arguments (`<i>` as written, or the automatic index of a `{}`) | Use valid `{0}`-style indices |
| `format: argument <N> is not used` | `.format()` got a positional argument (index `N`, from 0) that no field names: `"{}".format(1, 2)` | Remove the argument or add a field for it |
| `'in <String>' requires a String, not '<T>'` | `x in <String>` with non-String `x` | Test with a String substring |
| `levenshtein expects a String or a List of Strings, got '<T>'` / `levenshtein: the List must contain only Strings, got '<T>'` | Bad arg to `.levenshtein` | Pass a String or a List of Strings |

### Format mini-spec (`format()` / f-strings)

| Message | Cause | Fix |
|---|---|---|
| `invalid format spec '<spec>'` | An unparseable format spec, such as a `.` without a precision | Fix the mini-spec syntax |
| `format type '<c>' needs an Integer` / `format type '<c>' needs a number, not '<T>'` | Value-type mismatch for the spec type, including any number type for a Bool | Match the value type to the format type |
| `format: alternate form '#' needs type b, o, x or X, not '<c>'` | `#` with `d`, `f`, `e`, `g`, `%` or no type | Drop the `#` |
| `unknown format type '<c>'` | Unrecognized presentation type char, whatever the value (`format(True, "c")` too: the type letter is checked first) | Use one of `d b o x X f e g % s` |
| `format: sign not allowed in string format specifier` / `format: alternate form '#' not allowed in string format specifier` / `format: '=' alignment not allowed in string format specifier` / `format: ',' not allowed in string format specifier` | A numbers-only option applied to a String | Drop the option for string formatting |
| `format: the 0 flag needs a number, got '<T>'` / `format: the 0 flag is not allowed with type 's'` | Sign-aware zero padding (the `0` flag without an alignment, as in `"05"`) for a value that is not a number (a String, Bool, None, List, …), or for a number shown as text with `s` | Give an alignment or an explicit fill: `format("ab", "<05")` and `format("ab", "0<5")` are `"ab000"` |
| `format: precision not allowed for integer type '<c>'` / `format: ',' not allowed with format type '<c>'` | Illegal option for integer/type combos | Remove the disallowed option |
| `format spec must be a String` | A non-String second argument to `format` | Pass a String spec |

### Converters & constructors

| Message | Cause | Fix |
|---|---|---|
| `cannot convert String to Integer: '<s>'` / `cannot convert String to Float: '<s>'` | `Integer("x")`/`Float("x")` on a non-numeric string, or a string in any base outside the signed 64-bit range (`Integer("0xFFFFFFFFFFFFFFFF")`) | Pass a parseable numeric string within range; a full-width bit pattern is `bits.u64.fromhex(...)` |
| `integer overflow: <operation> is out of the Integer range (use int.BigInt for exact, bits for wrapping arithmetic)` | An Integer result outside −2⁶³ … 2⁶³−1: `+ - * // **`, unary `-`, `abs`, `sum`, `divmod`, `enumerate`'s index, `bits.shl` of an Integer, or a C++ unsigned value above 2⁶³−1. `<operation>` is written as Kirito would read it, so a negative base of `**` is in parentheses: `(-2) ** 64` | Use `int.BigInt` for exact results of any size, or a `bits` type for wrapping arithmetic |
| `integer literal <text> is out of the Integer range (largest 9223372036854775807)` | A literal above 2⁶³−1 in any base (compile error); the smallest Integer is written `-9223372036854775808` | Use a smaller literal, `int.BigInt("…")`, or `bits.u64.fromhex("…")` |
| `cannot convert '<T>' to Integer` / `cannot convert '<T>' to Float` | Converting an unsupported type | Convert a supported type |
| `<fn>: cannot convert NaN to Integer` / `<fn>: cannot convert infinity to Integer` / `<fn>: result <x> is out of Integer range` | `Integer(x)`, `round(x)`, `math.floor(x)`, `math.ceil(x)`, a DateTime offset, … of a non-finite or huge Float (`floor: result 1e+20 is out of Integer range`) | Guard non-finite / out-of-range floats |
| `round ndigits must be an Integer` / `round expects a number` | Bad `round` args | Pass a number (and Integer ndigits) |
| `abs expects a number` | `abs()` of a non-number | Pass a number |
| `ord expects a String` / `ord expects a single character` | Bad `ord()` arg | Pass a single-char String |
| `chr expects an Integer` / `chr argument out of Unicode range` / `chr argument is a UTF-16 surrogate (not a valid scalar code point)` | Bad `chr()` code point | Pass a valid scalar code point |
| `enumerate() start must be an Integer, got <T>` / `sum start must be a number, got '<T>'` / `sum expects numbers, got '<T>'` | Bad builtin start/element types | Pass the expected types |
| `<who>() arg is an empty sequence` (min/max) | Empty `min`/`max` with no `default=` | Provide `default=` or non-empty input |
| `<who>() takes at least 1 positional argument(s) but 0 given` / `<who>() default applies only to a single iterable, not to <n> arguments` (min/max) | `min()` with no values, or `default=` beside several positional values | Pass one iterable with `default=`, or the values without it |
| `isinstance second argument must be a class, a built-in type, or a type-name String` | Bad 2nd arg to `isinstance` (a value, or `None` — write `"None"`) | Pass a type/class/type-name |
| `catch type must be a class, a built-in type, or a type-name String` | A typed `catch` whose type expression is not a type (the `None` literal, an Integer, an instance) — it would silently never match | Use a class, a built-in type, or a type-name String (or a bare `catch`) |
| `unknown type '<name>' in catch (name a built-in type or a class that exists)` / `unknown type '<name>' in isinstance (name a built-in type or a class that exists)` / `unknown type '<name>' in annotation (name a built-in type or a class that exists)` | A type-name String that names no built-in or native type and no class defined so far — a qualified `module:Class` must name that module's class exactly (a typo would never match); for an annotation, a name bound to something else (`var n = 5` then `x: n`), reported when it refuses a value. A catch reports it at its own `catch` line | Fix the name, or pass the class itself |
| `hasattr: name (2nd argument) must be a String` | Non-String name to `hasattr` | Pass a String name |
| `pow exponent must be non-negative with a modulus` / `pow modulus must be non-zero` / `pow modulus must be positive` | Bad 3-arg modular `pow` | Non-negative exponent, positive non-zero Integer modulus |
| `pow base must be Integer with 3 args` / `pow exp must be Integer with 3 args` / `pow mod must be Integer with 3 args` | A non-Integer base, exponent, or modulus in 3-arg `pow` | Use Integers for modular `pow` |

### Imports

| Message | Cause | Fix |
|---|---|---|
| `import expects a String module name` | A non-String argument to `import` | Pass the module name as a String |
| `no module named '<name>'` | Import target not found on the path | Check the name / add its dir with `--lib`/`KIRITO_PATH` |
| `cannot read module '<name>' (<path>): <reason>` | The module's file exists but could not be opened, e.g. without read permission | Make the file readable |
| `circular import detected: <a> -> <b> -> <a>` | Re-entrant import of an in-progress module | Break the import cycle |
| `maximum import nesting depth exceeded (deeply chained imports)` | More than 500 imports in progress at once | Shorten the chain |

### Bytes — encode / decode / hex / construction

| Message | Cause | Fix |
|---|---|---|
| `'in <Bytes>' requires an Integer byte or a Bytes, not '<T>'` | Wrong `in` operand for Bytes | Test an Integer byte or a Bytes |
| `can only concatenate Bytes to Bytes, not '<T>'` / `can only repeat Bytes by an Integer` | Bad `+`/`*` operand for Bytes | Use Bytes / an Integer count |
| `'<enc>' codec can't encode code point U+<hex>` | `str.encode(enc)` code point unrepresentable in the target codec | Use utf-8 or a compatible codec |
| `'utf-8' codec can't decode Bytes at byte <n>: invalid UTF-8 byte sequence` / `'<enc>' codec can't decode Bytes at byte <n>: byte <hex> is above 0x7f` | `bytes.decode(enc)` on invalid bytes; `<n>` is the offset of the first byte that cannot be decoded, `<enc>` the ascii codec as it was named | Use the correct encoding / valid data |
| `unknown encoding: '<enc>'` | Unsupported encoding name | Use utf-8 / latin-1 / ascii |
| `fromhex: odd-length hex string` / `fromhex: non-hex digit` | Bad `fromhex` input | Pass an even-length hex string |
| `Bytes() expects an iterable of Integers (0..255), an Integer, a String, or Bytes, got '<T>'` / `Bytes() list elements must be Integers` / `Bytes() element out of range (0..255)` | Bad `Bytes(x)` construction | Pass valid 0–255 Integers / supported types |
| `Bytes too large` / `negative count` | `Bytes(n)` with `n` above 256 Mi, or negative | Use a count in range |
| `Bytes(): an encoding applies only to a String, got <T>` | `Bytes(x, encoding)` where `x` is not a String | Drop the encoding, or pass a String |
| `Bytes _setstate_: cannot re-initialize an established Bytes (it is immutable once built)` | Calling the deserialization hook by hand | Leave `_setstate_` to `serialize`/`dump` |

### Class dunder / super protocol

| Message | Cause | Fix |
|---|---|---|
| `'<class>'._bool_ must return a Bool, got '<T>'` / `'<class>'._hash_ must return an Integer, got '<T>'` / `'<class>'._len_ must return an Integer, got '<T>'` / `'<class>'._len_ must return a non-negative Integer, got <n>` | A special method returns the wrong type | Return the required type |
| `unhashable type '<class>'` | Hashing an instance whose class has no `_hash_` | Define `_hash_` |
| `_super_() called in '<class>', which does not inherit from any class` | `self._super_()` where the class has no base | Only call `_super_` from a subclass |
| `base class must be a class, got <T>` | `class D(x):` where the base `x` is not a class value | Inherit from a class |

## Standard library

### bits — fixed-width types, values and bit functions

`<who>` is `bits` for a type call `T(value)` and the operators, else the function or method (`bitand`,
`u8.frombytes`, …). `<T>` and `<K>` are type names such as `u8` or `i12`.

| Message | Cause | Fix |
|---|---|---|
| `Bits: width must be between 1 and 65536, got <w>` | `bits.Bits(0)`, `bits.Bits(65537)` (also a corrupt serialized width) | Use a width from 1 to 65536 |
| `Bits: signed must be a Bool` | `bits.Bits(8, 1)` | Pass `True` or `False` |
| `<who>: <v> is out of the range of <T> (<min> to <max>); use <T>.wrap(<v>)` | `u8(300)`, `u8(1) + 256`, `bitand(u8(1), 256)`: an Integer/BigInt outside the type's range (`min`/`max` read `-2**127 to 2**127 - 1` beyond 64 bits) | Use `T.wrap(v)` to reduce it modulo 2**width, or a wider type |
| `bits: <T> expects an Integer, a BigInt or a <T>, got <type>` | `u8(True)`, `u8(1.0)`, `u8("1")` | Convert explicitly first |
| `bits: <T> cannot take a value of type <K> directly; use x.cast(<T>)` | `u8(bits.u16(1))` | `x.cast(T)` |
| `<T>() takes at least 1 positional argument(s) but 0 given` / `<T>() takes at most 1 positional argument(s) but <n> given` | `u8()` or `u8(1, 2)` | Pass one value |
| `<who>: cannot combine <T> and <K>; convert one with cast` | `u8(1) + i8(1)`, `bitand(u8(1), u16(1))` | Cast one operand to the other's type |
| `<who>: cannot use <type> as a <T> operand` | `u8(1) + 1.0`, `u8(1) + True` | Use an Integer, BigInt or Bits of the same type |
| `bits: cannot compare <T> with <type>` | `u8(1) < "a"`, `u8(1) < True` | Compare with a number |
| `bits: / is not defined, use //` | `u8(6) / 2` | Use `//` |
| `bits: division by zero` | `//` or `%` with a zero divisor | Check the divisor |
| `bits: the exponent of ** must be a non-negative Integer` | `u8(2) ** -1`, `u8(2) ** 1.0` | Pass an Integer ≥ 0 |
| `<fn>: a must be an Integer or Bits` / `<fn>: b must be an Integer or Bits` | `bitand(1.0, 2)`, `shl("1", 2)`, two BigInts | Pass Integers, or a Bits value |
| `<fn>: <parameter> must be an Integer or Bits` | `bitnot(True)`, `shr(None, 1)` | Pass an Integer or a Bits value |
| `<fn>: <parameter> must be an Integer` | A non-Integer shift count, bit index or field bound (`shl: n must be an Integer`, `bit: i must be an Integer`) | Pass an Integer |
| `<fn>: <parameter> must be a Bits` | `rotl(5, 1)`, `popcount(5)` | These take Bits values only |
| `<fn>: negative shift count` | A negative count to `shl`, `shr`, `rotl` or `rotr` (`shl: negative shift count`) | Pass a count ≥ 0 |
| `cast: expects a BitsType, got <type>` | `x.cast(8)` | Pass a type such as `bits.u8` |
| `toint: <v> does not fit in an Integer; use tobig()` | `bits.u64.wrap(-1).toint()` | Use `tobig()` |
| `<fn>: index <i> is out of range for <T> (0 to <w-1>)` | `bit`/`withbit` index outside the width | Index from 0 to width − 1 |
| `withbit: on must be a Bool` | `x.withbit(0, 1)` | Pass `True` or `False` |
| `field: lo <lo> and width <w> must satisfy lo >= 0, width >= 1, lo + width <= <width>` | A field outside the value | Choose bits inside the width |
| `<who>: order must be "little" or "big"` | `tobytes("mid")`, `frombytes(b, "LITTLE")` | Pass `"little"` or `"big"` |
| `<T>.frombytes: b must be Bytes` | `u8.frombytes("a")` | Pass Bytes |
| `<T>.frombytes: expects <n> byte(s), got <m>` | Not exactly `T.size` bytes | Pass `T.size` bytes |
| `<T>.frombytes: the padding bits of the top byte must be 0` / `… must be copies of the sign bit` | Bytes that no value of the type produces | Clear (or sign-fill) the unused high bits |
| `<T>.fromhex: s must be a String` | `u8.fromhex(5)` | Pass a String |
| `<T>.fromhex: '<s>' is not a hex number` | A prefix, sign, space or non-hex character (`"0x1"`, `"-1"`) | Pass bare hex digits |
| `<T>.fromhex: expects 1 to <n> hex digits, got <m>` | Empty, or more digits than ⌈width/4⌉ | Pass 1 to ⌈width/4⌉ digits |
| `<T>.fromhex: <s> does not fit in <w> bits` | `bits.Bits(6).fromhex("40")` | Keep the pattern below 2**width |
| `<T>.wrap: expects an Integer or a BigInt, got <type>` | `u8.wrap(1.5)` | Pass an Integer or BigInt |
| `Bits _setstate_: invalid state` / `BitsType _setstate_: invalid state` | A corrupt serialized Bits value or type | Re-serialize the value |
| `Bits _setstate_: cannot re-initialize an established Bits` / `BitsType _setstate_: cannot re-initialize an established BitsType` | Calling `_setstate_` on a value or type that exists | Values and types are immutable; make a new one |

### io — file open & modes

| Message | Cause | Fix |
|---|---|---|
| `<fn>() missing required argument '<name>'` / `<fn>() takes at most <n> positional argument(s) but <m> given` | `io.open()` or any other module function called with too few or too many arguments | Pass `open(path[, mode])` |
| `open path expected String, got '<T>'` / `open mode expected String, got '<T>'` | Non-String path/mode to `open` | Pass Strings |
| `open: embedded NUL byte in path` | A String path containing a `\0` (the OS truncates at it — a validation bypass) | Remove the NUL byte |
| `unsupported file mode '<mode>'` | Mode not `r`, `w`, `a` or `r+`, optionally followed by `b` | Use one of those |
| `could not open file '<path>': it is a directory` | `io.open`, or `save`/`load` of `serialize` and `dump`, on a directory | Open a file in it, or list it with `path.listdir` |
| `could not open file '<path>': <reason>` | `io.open`, or `save`/`load` of `serialize` and `dump`: the system could not open the path; `<reason>` is its own (`No such file or directory`, `Permission denied`) | Check the path exists / is accessible |

### io — read / write on streams

| Message | Cause | Fix |
|---|---|---|
| `I/O operation on closed file: <path>` | read/write/seek/flush after `close()` | Reopen or keep the handle open |
| `file not open for writing: <path>` / `file not open for reading: <path>` | Read/write against the wrong mode | Open with a matching mode |
| `write failed: <path>: <reason>` / `write failed: <stdout>: <reason>` / `write failed: <stderr>: <reason>` | Data could not be written (disk full, closed pipe, etc.; the reason is the system's text, e.g. `No space left on device`); raised by a write, `flush`, `close`, the end of a `with` block, or `save`, and printed to `stderr` at the end of the program | Check the device/permissions |
| `stream is not writable` / `stream is not readable` | Read/write on a one-way stream | Use a stream of the right direction |
| `stdin is not writable` / `a write stream is not readable` | Writing to stdin / reading from stdout/stderr | Direct I/O to the correct std stream |
| `'utf-8' codec can't decode file '<path>' at byte <n>: invalid UTF-8 byte sequence` / `'utf-8' codec can't decode stdin at byte <n>: invalid UTF-8 byte sequence` / `'utf-8' codec can't decode BytesIO at byte <n>: invalid UTF-8 byte sequence` | A text read (`read`, `readline`, `readlines`, iteration, `io.read`, `io.input`, a BytesIO's `getvalue`) met bytes that are not UTF-8; `<n>` counts from the start of the file or buffer, or every byte taken from standard input. A text read after a `seek` into the middle of a character lands here too. A file that cannot tell its position (a pipe) says `at byte <n> of the text read` | Open the file in binary mode (`"rb"`) and `decode` with the right encoding; read binary standard input and BytesIO content with `readbytes` |
| `<who> expects a String or Bytes, got '<T>'` | A non-String/Bytes value to `write`/`writelines`/`BytesIO.write` or a standard stream's `write` (e.g. `f.write(123)`) | Write a String or Bytes (convert with `String(x)`) |
| `writelines: argument must be iterable, got '<T>'` | A non-iterable passed to `f.writelines(...)` (e.g. `f.writelines(5)`) | Pass an iterable of Strings/Bytes |

### io — seek & BytesIO

| Message | Cause | Fix |
|---|---|---|
| `seek: whence must be 0 (set), 1 (cur), or 2 (end)` | Out-of-range `whence` | Use 0, 1, or 2 |
| `seek: resulting position is out of range` / `seek: resulting position is negative` | The target position does not fit the file system, or lies before the start of a file (a `BytesIO` goes to 0 instead) | Seek to a valid non-negative position |
| `BytesIO too large` | The in-memory buffer would pass the 256 MiB cap (the initial content, a `write`, or a `truncate` that extends after a large `seek`) | Stream to a file instead |
| `BytesIO initial must be a String or Bytes, got '<type>'` / `BytesIO() got an unexpected keyword argument '<k>'` | A bad argument to `BytesIO(...)` | Pass a String or a Bytes |

### path — pure paths & queries

| Message | Cause | Fix |
|---|---|---|
| `join expected at least one path component` | `path.join()` with zero args | Pass ≥1 component |
| `path: embedded NUL byte in path` / `join: embedded NUL byte in path` | A String path containing a `\0` (the OS truncates at it) | Remove the NUL byte |
| `getsize: '<p>': <reason>` | `getsize` on a missing/non-regular path | Ensure the file exists |
| `getcwd: <reason>` | The current directory has been removed (POSIX), so it has no path | Change to an existing directory |
| `'utf-8' codec can't decode a name in directory '<path>' at byte <n>: invalid UTF-8 byte sequence` / `'utf-8' codec can't decode a path under directory '<dir>' at byte <n>: invalid UTF-8 byte sequence` / `'utf-8' codec can't decode the current directory at byte <n>: invalid UTF-8 byte sequence` / `'utf-8' codec can't decode the path of the interpreter at byte <n>: invalid UTF-8 byte sequence` | `listdir`, `walk`, `getcwd` or `path.executable` met a name that is not UTF-8 (Linux allows any bytes but `/` and NUL in one); `<n>` counts from the start of that name or path | Rename the file, or list the directory with a tool that reads bytes |
| `'utf-16' codec can't decode <source> at unit <n>: unpaired surrogate` | Windows only: a name or path from the file system (`<source>` as in the row above), an environment variable or name (as in the `sys` rows below; `the environment` for `environ`), the system's temporary directory, or a word of the command line (`command line word <n>`, 0 being `ki` itself: `ki` prints it after `ki: ` and exits with code 2) holds a UTF-16 unit that is half of no surrogate pair, which has no UTF-8 form; `<n>` counts UTF-16 units from its start | Rename the file, or set the variable to text |
| `<source> is too long for the system (<n> units)` / `<source>: the system could not convert it to UTF-16` / `<source>: the system could not convert it to UTF-8` | Windows only: a path, variable or argument of more than 2147483647 bytes or units; the system's conversion failing on text already checked | Use shorter text |
| `gettempdir: none of these is an existing directory: <candidates>` / `fasttemp: none of these is an existing directory: <candidates>` | None of `TMPDIR`, `TMP`, `TEMP` and the platform default names an existing directory; each is listed with its value or `(not set)` | Point `TMPDIR` at an existing directory |
| `chmod: mode must be between 0 and 0o7777 (4095), got <n>` | A mode with bits beyond the permission, setuid, setgid and sticky bits, or negative | Pass a mode such as `0o644` |

### path — mutation (strict by default)

| Message | Cause | Fix |
|---|---|---|
| `mkdir: '<p>' exists and is not a directory` | `mkdir` on the path of a file | Remove the file or choose another path |
| `mkdir: '<p>' already exists (pass existok = True to ignore)` | `mkdir` on an existing dir | Pass `existok = True` |
| `remove: '<p>' does not exist (pass missingok = True to ignore)` | `remove` of an absent target | Pass `missingok = True` |
| `rmtree: '<p>' does not exist (pass missingok = True to ignore)` | `rmtree` of an absent target | Pass `missingok = True` |
| `mkdir: '<p>': <reason>` / `remove: '<p>': <reason>` / `rmtree: '<p>': <reason>` / `rename: '<src>' -> '<dst>': <reason>` | The OS operation failed (permission, parent missing, is-a-dir) | Fix permissions / use the right op |

### sys — environment & process

| Message | Cause | Fix |
|---|---|---|
| `setenv failed for '<name>': invalid name (a name must be non-empty and hold no '=')` / `unsetenv failed for '<name>': invalid name (a name must be non-empty and hold no '=')` | The OS rejected the name: `""`, or one holding `=` | Use a valid name |
| `setenv failed for '<name>': <reason>` / `unsetenv failed for '<name>': <reason>` | The OS refused for another reason, which it names (e.g. out of memory) | Act on the reason |
| `'utf-8' codec can't decode the environment variable '<name>' at byte <n>: invalid UTF-8 byte sequence` / `'utf-8' codec can't decode an environment variable's name at byte <n>: invalid UTF-8 byte sequence` | `getenv`, `environ`, `gettempdir` or `fasttemp` read a variable (or `environ` a name) that is not UTF-8; `<n>` counts from its start | Set the variable to UTF-8 text |
| `'utf-8' codec can't decode command-line argument <n> at byte <b>: invalid UTF-8 byte sequence` | An argument for the script that is not UTF-8: `ki` prints this after `ki: ` and stops with exit code 2 before the program runs (`<n>` counts from 1). An embedder's `setArgs` throws it | Pass UTF-8 arguments, or a file holding the bytes |
| `createprocess: args must be a List of Strings (the program and its arguments)` / `createprocess: args must be a non-empty List (the program and its arguments)` / `createprocess argument expected String, got '<T>'` | argv not a List / empty List / a non-String element | Pass a non-empty List of Strings |
| `failed to start '<program>': <reason>` / `failed to change directory to '<cwd>': <reason>` (the reason is the system's text) | The program or the working directory does not exist or is not accessible | Fix the command / `cwd` |
| `pipe failed: <reason>` / `fork failed: <reason>` / `poll failed: <reason>` (Windows: `CreatePipe failed`) | The OS has no resources for another child process | Run fewer children, or close files |
| `createprocess: '<program>' timed out after <timeout> seconds` / `shell: '<command>' timed out after <timeout> seconds` | The `timeout` elapsed before the child had ended and its output was closed; it was killed, with the programs it started | Raise the timeout, or redirect the output of a background program |
| `'utf-8' codec can't decode the process's stdout at byte <n>: invalid UTF-8 byte sequence` / `'utf-8' codec can't decode the process's stderr at byte <n>: invalid UTF-8 byte sequence` | `createprocess`/`shell` without `binary = True` got output that is not UTF-8 (on Windows also text in the console's code page); `<n>` counts from the start of that stream | Pass `binary = True` and `decode` the Bytes with the right encoding |
| `createprocess/shell: timeout must not be NaN` / `createprocess/shell: timeout must not be negative (0 means no limit)` | A `timeout` that is no length of time | Pass seconds, or `0` or `None` for no limit |
| `getenv: the name must not contain a NUL byte` / `setenv: the name must not contain a NUL byte` / `setenv: the value must not contain a NUL byte` / `unsetenv: the name must not contain a NUL byte` | A `\0` in the text; the OS would cut it there | Remove the NUL byte |
| `createprocess/shell: an argument must not contain a NUL byte` / `createprocess/shell: cwd must not contain a NUL byte` | An argv element or `cwd` contains an embedded `\0` (a poison-NUL injection guard) | Remove the NUL byte from the argument/path |
| `process produced more than 256 MiB of output (capture limit exceeded)` | A child's stdout/stderr exceeded the `kMaxCapture` bound — a catchable error, not a crash (the child is still drained so it can't deadlock) | Have the child write to a file, or filter/limit its output |

### time — DateTime construction & methods

| Message | Cause | Fix |
|---|---|---|
| `DateTime: epoch <secs> is out of representable range` / `DateTime: epoch <secs> is out of representable range (year <y>)` / `datetime: timestamp out of representable range` | Instant outside the representable window | Use an in-range instant |
| `datetime: cannot convert NaN to a timestamp` / `datetime: cannot convert infinity to a timestamp` | `datetime(nan)` / `datetime(inf)` | Pass a finite number |
| `make: date component out of range` | A `make(...)` field beyond ±2e9 | Use realistic calendar fields |
| `strptime: text does not match format` | Parse text/format mismatch | Fix the format string or the input |
| `add() missing required argument 'seconds'` / `sub() missing required argument 'seconds'` / `add expects a number of seconds, got '<T>'` (likewise for sub) | Bad arg to `add`/`sub` | Pass exactly one number |
| `DateTime arithmetic overflow` | `add`/`sub` moves the epoch past the 64-bit range (a non-finite delta reports `add/sub: cannot convert NaN to Integer`) | Pass a finite, in-range delta |
| `diff() missing required argument 'other'` / `diff expects a DateTime, got '<T>'` | Bad arg to `diff` | Pass a DateTime |
| `format expects a String, got '<T>'` | Non-String format to `format` | Pass a format String |
| `format width too large` / `format result too large` | A directive's width, or the whole result of `format`, exceeds 256 MiB | Use a smaller width |
| `sleep: seconds must be a finite number` / `sleep: seconds too large (maximum 1e9)` | `time.sleep(inf/nan)` or an absurdly large duration | Pass a finite, in-range number of seconds |
| `DateTime _setstate_: expected an Integer epoch` / `DateTime _setstate_: cannot re-initialize an established DateTime (it is immutable once built)` | Deserializing a corrupt DateTime, or calling `_setstate_` on an existing one | Deserialize only trusted data |

### net — TCP sockets

| Message | Cause | Fix |
|---|---|---|
| `socket() failed: <err>` | OS socket creation failed | Resource exhaustion — retry |
| `port out of range: <p> (must be 0-65535)` | A port of `connect`/`bind`/`sendto`/`getaddrinfo` out of range | Use 0–65535 |
| `<op>: '<host>' is an IPv6 address, but the socket is 'inet' (create it with net.socket("inet6"))` / `<op>: '<host>' is an IPv4 address, but the socket is 'inet6' (create it with net.socket("inet"))` | `connect`/`bind`/`sendto` with a numeric address of the other family | Create the socket with the address's family |
| `connect: could not resolve host '<host>': <err>` | DNS resolve failed (connect) | Check the hostname/DNS |
| `connect failed: <err>` | TCP connect failed | Check host/port/reachability |
| `<op> timed out after <t> s` | The socket's `settimeout` limit, or the HTTP client's `timeout`, passed before `<op>` (`connect`, `connect to <host>`, `accept`, `send`, `recv`, `recvall`, `sendto`, `recvfrom`, `TLS handshake with <host>`) could finish; the same text on every system | Raise the timeout, or check that the peer answers |
| `bind: could not resolve host '<host>': <err>` / `bind failed: <err>` | Bind address unresolvable / port in use | Use a valid, free local address |
| `listen failed: <err>` / `accept failed: <err>` | listen/accept on the socket failed (on a non-blocking socket also: no connection is waiting) | Ensure the socket is bound / listening |
| `send expects a String or Bytes, got '<T>'` / `sendto expects a String or Bytes, got '<T>'` | Non-String/Bytes to `send` | Pass String or Bytes |
| `send failed: <err>` / `recv failed: <err>` / `recvall failed: <err>` | Socket write/read failed: the connection was reset or is not connected, or a non-blocking socket had nothing to do at once (a timeout says `timed out` instead) | Reconnect; on a non-blocking socket, try again later |
| `recv size must be non-negative` | Negative `recv(n)` | Pass n ≥ 0 |
| `recvall: received data exceeds the size limit` | `recvall` accumulated past the cap | Read in bounded chunks |
| `<op>: socket is closed` | Any op (send/recv/bind/detach/fileno/…) on a closed or detached socket — a second `detach()` or a `fileno()` on a dead socket lands here too | Don't reuse a socket after `close()`/`detach()` |
| `unknown address family '<s>' (expected 'inet' or 'inet6')` | Bad `family` to `socket()`/`socketpair()` | Use `"inet"` or `"inet6"` |
| `unknown socket type '<s>' (expected 'stream' or 'dgram')` | Bad `type` to `socket()`/`socketpair()` | Use `"stream"` or `"dgram"` |
| `sendto: datagram too large` | A `sendto` payload past the datagram size limit | Send a smaller datagram |
| `sendto: could not resolve host '<host>': <err>` | DNS resolve failed for the `sendto` peer | Check the host/DNS |
| `sendto failed: <err>` / `recvfrom failed: <err>` | The UDP send/receive syscall failed | Check the socket state / peer reachability |
| `recvfrom size must be non-negative` | Negative `recvfrom(n)` | Pass n ≥ 0 |
| `shutdown: how must be 'read', 'write', or 'both' (got '<how>')` | Bad `how` to `shutdown` | Use `"read"`/`"write"`/`"both"` |
| `setsockopt: unknown option '<opt>' (valid: …)` / `getsockopt: unknown option '<opt>' (valid: …)` | An option name outside the supported set | Use a documented option name |
| `settimeout: seconds must be >= 0` | A negative or NaN `socket.settimeout()` | Pass `0` for blocking (no timeout) or a positive number of seconds |
| `listen: backlog out of range: <n>` / `setsockopt: value out of range: <n>` | An Integer that does not fit in 32 bits | Pass a smaller number |
| `fromfd: not a descriptor: <n>` | A negative or too large number to `fromfd` | Pass what `detach()` returned |
| `a host or service name must not contain a NUL byte` | A `\0` in a host name given to `connect`, `bind`, `sendto`, `gethostbyname` or `getaddrinfo` | Check where the name comes from |
| `<op> failed: <err>` / `setsockopt(<opt>) failed: <err>` / `getsockopt(<opt>) failed: <err>` | Another OS socket call failed (`shutdown`, `setblocking`, the named convenience setters) | Check the socket state / the option value |
| `socketpair(<type>) failed: <err>` | The OS could not create the connected pair; on Windows also `"dgram"`, which it does not support (`<err>` says so) | Retry; check resource limits; on Windows use `"stream"` |
| `gethostbyname: cannot resolve '<host>': <err>` | DNS lookup returned no address | Check the hostname/DNS |
| `getaddrinfo('<host>') failed: <err>` | Address resolution failed | Check the host/service arguments |

### net — URL parsing

| Message | Cause | Fix |
|---|---|---|
| `URL must start with http:// or https://` | Unsupported scheme | Prefix with `http://`/`https://` |
| `malformed IPv6 URL (missing ']'): <url>` / `malformed IPv6 URL (junk after ']'): <url>` | Malformed `[…]` host, in a request or `urlsplit` | Use `[host]:port` |
| `invalid port in URL '<url>': '<portStr>'` / `port out of range in URL '<url>': <port>` | Non-numeric / out-of-range URL port | Use a numeric port 1–65535 |
| `URL contains a user name: pass it in the 'auth' option instead` | `http://user@host/…` | `net.get(url, {"auth": [user, password]})` |
| `URL contains a space or a control character` | A raw space, CR, LF or similar in the URL or in a redirect (a request-splitting guard) | Percent-encode it (`net.quote` for a part of the URL) |
| `'utf-8' codec can't decode unquote('<s>') at byte <n>: invalid UTF-8 byte sequence` / `'utf-8' codec can't decode parseqs('<query>') at byte <n>: invalid UTF-8 byte sequence` | Percent escapes that decode to bytes that are not UTF-8 (`%FF`); `<n>` counts from the start of the decoded text (for `parseqs`, of the key or value) | Decode such escapes to Bytes yourself |

### net — HTTP client & Response

| Message | Cause | Fix |
|---|---|---|
| `net: unknown option '<name>' (valid: …)` | A key of `options` that does not exist | Fix the spelling |
| `net: option '<name>' must be <type>, got <T>` / `net: option 'timeout' must be >= 0` / `net: option 'maxredirects' must be >= 0` / `net: option 'files' must map '<field>' to a String, a Bytes or [filename, content]` / `net: options must be a Dict, got <T>` | A value of the wrong type or range | See the [table of options](stdlib.html#http-client) |
| `invalid HTTP method '<method>'` / `invalid header name '<name>'` | A method or header name that is empty or contains a space, a colon or another separator | Use letters, digits and `-` |
| `invalid cookie '<name>': a name must not be empty or contain '=' or ';', a value must not contain ';'` | Text that would change the other cookies of the request | Encode the value, for example with `net.quote` |
| `could not resolve host '<host>'` / `could not connect to <host>: <reason>` / `could not connect to <host>: no usable address` | DNS/connect failed during the exchange (a connect that the `timeout` stopped says `connect to <host> timed out after <t> s`) | Check the host/reachability |
| `header contains a control character (CR/LF): '<k>'` / `cookie contains a control character (CR/LF): '<name>'` | A request header/cookie name or value with an embedded CR or LF (a header/response-splitting injection guard) | Strip CR/LF from user-supplied header/cookie data |
| `multipart field name must not contain CR or LF` / `multipart filename must not contain CR or LF` | A `files=` field name or filename with an embedded CR/LF (a multipart header-injection guard) | Strip CR/LF from the field name/filename |
| `HTTP response: the connection closed without one` / `HTTP response: the connection closed within the headers` / `not an HTTP response` / `HTTP response: invalid Content-Length '<value>'` | The server closed the connection early, or what answers is not an HTTP server | Check host and port; retry |
| `HTTP response body: the connection closed after <n> of <m> bytes` / `HTTP response body: the connection closed before the last chunk` / `HTTP response body: the TLS connection was cut, so the body may be incomplete` | The body was cut short on the way; nothing of it is returned | Retry the request |
| `HTTP response body: malformed chunk` | Chunked encoding that cannot be read | A server defect |
| `'utf-8' codec can't decode the HTTP header '<name>' from <url> at byte <n>: invalid UTF-8 byte sequence` / `'utf-8' codec can't decode an HTTP header name from <url> at byte <n>: invalid UTF-8 byte sequence` / `'utf-8' codec can't decode the HTTP status line from <url> at byte <n>: invalid UTF-8 byte sequence` | The response's status line or a header holds bytes that are not UTF-8 (they become Strings: `reason`, `headers`, cookies, a redirect's `Location`); `<n>` counts from the start of the value, name or line | A server defect; nothing of the response is returned |
| `HTTP response body: chunk size '<hex>' is beyond the 256 MiB response limit` | A chunk larger than a whole response may be | A server defect, or a body too large for the client |
| `HTTP response body: could not decode <header> '<encoding>' (<reason>)` | The server's gzip/deflate body is damaged (`<header>` is `Content-Encoding` or `Transfer-Encoding`); `<reason>` is a [gzip/zlib message](#zlib-gzip) | Retry the request |
| `HTTP <status> for <url>` / `HTTP <status> <reason> for <url>` | `raiseforstatus()` on a ≥400 response | Handle the status yourself |
| `Response indexing takes a single string key` / `Response index must be a String key` / `Response has no field '<name>'` | Bad `resp[...]`/attribute access | Use `"status"`/`"body"` or a documented field |
| `header() missing required argument 'name'` | `header()` with no name | Pass the header name |
| `'utf-8' codec can't decode the HTTP response from <url> at byte <n>: invalid UTF-8 byte sequence` | `text`, `body` or `json()` of a response whose body (after chunked and gzip decoding) is not UTF-8 | Read `content` (Bytes) and `decode` it with the right encoding |

### net — TLS (`KIRITO_ENABLE_TLS`)

| Message | Cause | Fix |
|---|---|---|
| `TLS handshake failed<why>` / `TLS handshake with <host> failed<why>` | Handshake failed; `<why>` names the reason, such as no trusted CA, `hostname mismatch` or an expired certificate (a peer that never answers within the timeout gives `TLS handshake with <host> timed out after <t> s`, see [TCP sockets](#net-tcp-sockets)) | No trusted CA: set `SSL_CERT_FILE` or pass `verify=False`. Otherwise the certificate does not belong to this host |
| `TLS certificate verification failed (pass verify=False to skip)` / `TLS certificate verification failed for <host> (pass verify=False to skip)` | The peer cert didn't verify | Trust the CA or pass `verify=False` |
| `SSL_write failed: <err>` / `SSL_read failed` | TLS write/read error mid-request (HTTPS client, or a `starttls`'d socket's `send`/`recvall`) | Reconnect |
| `recvall exceeds the size limit` | A `starttls`'d socket's `recvall` accumulated past the cap | Read in bounded chunks |
| `https requires building with KIRITO_ENABLE_TLS (OpenSSL); use http:// otherwise` | HTTPS on a non-TLS build | Rebuild with TLS or use http:// |
| `SSL_CTX_new failed` | OpenSSL could not create the TLS context | Environment/OpenSSL problem — retry |
| `starttls: only a stream (TCP) socket can use TLS` | `socket.starttls` on a UDP/datagram socket | TLS needs a stream socket |
| `starttls: this socket is already using TLS` | `starttls` called twice on the same socket | Upgrade once |
| `starttls: serverhostname contains a NUL byte` | A `\0` in the name to verify | Check where the name comes from |
| `starttls: the socket is not connected` | `starttls` before `connect` | Connect first |
| `starttls: a serverhostname is required for certificate verification (or pass verify=False)` | `starttls(verify=True)` on a connected socket with no name to check (an accepted one, or one from `fromfd`) | Pass `serverhostname=` or `verify=False` |
| `starttls: socket TLS requires building with KIRITO_ENABLE_TLS (OpenSSL); net.tlsenabled is False in this build` | `socket.starttls` on a non-TLS build | Rebuild with TLS (never silently plaintext) |
| `detach: cannot detach a TLS socket (the TLS session owns the fd)` | `detach()` on a TLS-active socket | Close it instead; the fd is owned by the TLS session |
| `HTTPS response exceeds the size limit` | A TLS response body grew past the cap | Fetch a smaller resource / stream it |

### random — RNG construction & sampling

| Message | Cause | Fix |
|---|---|---|
| `Random: unknown generator '<name>' (expected 'xoshiro' or 'mersennetwister')` | Bad `generator=` kwarg | Use one of the two |
| `uniform expects (a, b)` / `randint expects (a, b)` / `randrange() missing required argument 'stop'` | Wrong number of arguments to a distribution (a non-number gives `uniform a expected a number, got 'String'`) | Pass the expected numeric args |
| `expovariate: lambda must be positive and finite` | λ ≤ 0 or a non-finite λ (a NaN slips past `≤`) | Pass a finite λ > 0 |
| `gauss: sigma must be non-negative` / `gauss: mu and sigma must be finite numbers` | A negative or non-finite param to `gauss`/`normalvariate` | Pass a finite `sigma ≥ 0` |
| `uniform: a and b must be finite numbers` | A NaN/inf bound to `uniform` | Pass finite bounds |
| `randint: empty range, a <a> is greater than b <b>` / `randrange: empty range, start <start>, stop <stop>, step <step>` / `randrange: step must not be zero` | A degenerate integer range | Widen the range / use a non-zero step |
| `randrange: range too large to sample` | More than 2⁶³−1 candidates | Narrow the range or use a larger step |
| `choice from empty sequence` / `choices from empty population` | Sampling an empty population | Provide items |
| `choices: k must be non-negative` / `choices: k too large` | Bad `k` for `choices` | Pass 0 ≤ k ≤ cap |
| `shuffle requires a List` | Non-List to `shuffle` | Pass a List |
| `sample expects (population, k)` / `sample: k <k> is out of range for a population of <n>` | Bad `sample` args | Use an iterable + 0 ≤ k ≤ len |
| `seed expects a value` | `Random.seed()` called with no argument | Pass a seed value |
| `Random _setstate_: expected the engine-state String` / `Random _setstate_: malformed engine state (missing kind prefix)` / `Random _setstate_: malformed xoshiro state` / `Random _setstate_: malformed mt19937 state` / `Random _setstate_: unknown generator '<kind>'` | Deserializing a corrupt/foreign Random blob | Deserialize only trusted `dump`/`serialize` output |
| `choice expects a sequence` / `choices expects a population` | Called without an argument | Pass a sequence |
| `choice expects an iterable, got '<T>'` / `choices expects an iterable population, got '<T>'` / `sample expects an iterable population, got '<T>'` | A value that is not iterable | Pass a sequence/iterable population |
| `<fn>: count must be non-negative` / `<fn>: count too large` | A negative or over-cap count to `randombytes`, `randomhex` or `randomurlsafe` | Pass `0 ≤ n ≤` 256 Mi |
| `randombelow: n must be positive` | `randombelow(n)` with `n ≤ 0` | Pass `n ≥ 1` |
| `<fn>: OS secure random source unavailable` | The kernel CSPRNG (getrandom / `/dev/urandom` / BCrypt) failed — no weak fallback is ever used | Fix the OS entropy source |

### math — domain & Integer requirements

| Message | Cause | Fix |
|---|---|---|
| `<fn> <param> expected a number, got '<T>'` | A `math` function given a Bool, String, None, … (`sqrt x expected a number, got 'Bool'`, `log base expected a number, got 'String'`) | Pass an Integer or a Float |
| `<fn>: math domain error (got <x>)` | A `math` fn outside its domain (`sqrt`(x<0), `asin`/`acos`(abs>1), `acosh`(x<1), `atanh`(abs≥1), `log`/`log2`/`log10`(x≤0), `log1p`(x≤-1), `gamma`/`lgamma` at a non-positive integer) | Restrict the argument to the domain (a `NaN` passes through) |
| `fmod: math domain error (divisor is zero)` / `fmod: math domain error (infinite dividend)` | `math.fmod(x, 0)`, or `math.fmod(inf, y)` | Use a finite dividend and a non-zero divisor |
| `log: math domain error (base must be > 0 and != 1, got <base>)` | `math.log(x, base)` with a bad base | A positive base other than 1 |
| `<fn> expects Integers` / `factorial expects an Integer` | A Float/other where `gcd`, `lcm`, `comb`, `perm`, `factorial` require an Integer | Pass Integers |
| `factorial is not defined for negatives` / `<fn>: n must be non-negative, got <n>` / `<fn>: k must be non-negative, got <k>` | A negative argument (`comb`/`perm` of `math` and `int` alike) | Pass non-negative Integers |
| `prod expects an iterable, got '<T>'` / `prod start must be a number` / `prod expects numbers` | Bad `math.prod` input | Pass an iterable of numbers |
| `<fn> result too large for Integer` | Overflow in `gcd`/`lcm`/`factorial`/`prod`/`comb`/`perm` | Use the [`int`](stdlib.html#int) module |

### complex — scalar & analytic

| Message | Cause | Fix |
|---|---|---|
| `<fn> <param> expected a Complex or a number, got '<T>'` | A non-numeric argument to a `complex` function (`exp z expected a Complex or a number, got 'String'`); a non-number operand of Complex arithmetic is `type 'Complex' does not support the binary operator …` | Pass a Complex, Integer, or Float |
| `complex numbers are not ordered (no <, <=, >, >=)` | `<`/`>`/… on a Complex | Complex is unordered; compare magnitudes explicitly |
| `complex division by zero` | `z / 0` | Use a non-zero divisor |
| `complex pow: zero to a negative or complex power` | `0j ** -1` / `0j ** 1j` | Avoid the singularity |
| `<fn>: math domain error (logarithm of zero)` / `atanh: math domain error (atanh of ±1)` / `atan: math domain error (atan of ±i)` | `complex.log`/`log10` of 0, `atanh(±1)`, or `atan(±i)` (each a pole) | Keep the argument in domain |
| `math domain error (polar requires finite modulus and angle)` | `complex.polar` with a non-finite `r`/`theta` (would drive `std::polar` to silent NaN) | Pass finite arguments (a negative finite modulus is allowed) |
| `type 'Complex' does not support the binary operator '<op>' with '<U>'` | An operator outside `+ - * / ** == !=` on a Complex (`(1j) < (2j)`) | Use a supported operator |
| `Complex _setstate_: malformed state` | Deserializing a corrupt Complex blob (the state is exactly `[re, im]`) | Deserialize only trusted data |
| `Complex _setstate_: cannot re-initialize an established Complex (it is immutable once built)` | Calling the deserialization hook by hand (`complex.i._setstate_([5, 6])`) | Leave `_setstate_` to `serialize`/`dump` |

### matrix / complex.Matrix

`<Kind>` is `Matrix` for a `matrix.Matrix` and `ComplexMatrix` for a `complex.Matrix`.

| Message | Cause | Fix |
|---|---|---|
| `<Kind> index must be Integer` / `<Kind> index <i> is out of range for axis <axis> of shape <shape>` / `<Kind> row index <i> is out of range for axis 0 of shape <shape>` / `<Kind> index needs 1 (row) or 2 (element) indices` | Bad `m[...]` index | Use `m[i]` or `m[i, j]` within bounds |
| `<Kind> element assignment needs two indices: m[i, j] = v` | Assigning with ≠2 indices | Use `m[i, j] = v` |
| `Matrix +/- requires Matrices of equal shape` / `ComplexMatrix +/- requires matrices of equal shape` / `<Kind> multiply: inner dimensions differ` | Shape/dimension mismatch | Match shapes / conform inner dims |
| `<Kind> too large: <rows> x <cols> is more than <limit> elements` | More than 16 Mi elements | Reduce the dimensions |
| `determinant requires a square <Kind>` / `inverse requires a square <Kind>` / `trace requires a square <Kind>` | A square-only op on a non-square matrix | Use a square matrix |
| `dot expects a <Kind> vector` / `cross expects a <Kind> vector` | A non-matrix operand | Pass a matrix of the same kind |
| `dot requires vectors (a 1×n or n×1 <Kind>)` / `dot requires vectors of equal length` / `cross is only defined for two 3-element vectors` | Malformed vector operands | Use conforming 1×n / n×1 vectors |
| `Matrix expects a nested list or (rows, cols)` / `Matrix expects a nested list of rows` / `Matrix rows must have equal length` | Bad constructor input: not a List, or a row that is not a List (`matrix.Matrix` and `complex.Matrix`), or rows of different lengths | Pass a rectangular nested list |
| `Matrix dimensions must be non-negative` / `<module>.zeros: dimensions must be non-negative` / `<module>.ones: dimensions must be non-negative` / `<module>.identity: dimension must be non-negative` | A negative size | Pass sizes ≥ 0 |
| `Matrix() got an unexpected keyword argument '<name>'` / `Matrix() got multiple values for argument 'rows'` / `Matrix() got multiple values for argument 'cols'` / `Matrix(rows, cols) needs both rows and cols` | A malformed `Matrix(...)` call | Use `rows=`/`cols=` once each, together |
| `type '<Kind>' does not support the binary operator '<op>' with '<U>'` | An operator past `+ - *` on a matrix (`Matrix`, `ComplexMatrix`) | Use a supported matrix operator |
| `compare expects a <Kind>` | `.compare(other)` with a non-matrix `other` | Pass a matrix of the same kind |
| `Matrix _setstate_: negative dimension` / `ComplexMatrix _setstate_: dimensions must be non-negative` / `<Kind> _setstate_: malformed state` / `<Kind> _setstate_: data size does not match shape` / `ComplexMatrix _setstate_: element must be [re, im]` | Corrupt/hostile serialized state | Deserialize only trusted data |

### tensor

The tensor engine throws **`TensorError`** (a `std::runtime_error`) internally; every `stdlib_tensor.hpp`
call site re-wraps it as a `KiritoError`, so the messages below surface as ordinary catchable errors.

| Message | Cause | Fix |
|---|---|---|
| `tensors are not broadcastable to a common shape` | Element-wise op or `broadcastto` on non-broadcastable shapes | Make shapes broadcast-compatible |
| `reshape: cannot reshape a tensor of shape <shape> (<n> elements) to <shape>` | `reshape` to an incompatible size | Preserve the element count |
| `matmul: inner dimensions differ` / `matmul requires tensors of rank >= 2` | Bad `matmul` operands | Conform dims; rank ≥ 2 |
| `permute: axes count must equal the tensor rank` / `permute: axes must be a permutation` | Bad `permute` axes | Pass a full valid permutation |
| `<op>: axis <axis> is out of range for a tensor of rank <rank>` | Any axis argument past `ndim` (reductions, `slice`, `squeeze`, `stack`, `tensordot`, …): `squeeze: axis 3 is out of range for a tensor of rank 2` | Axis within `[0, ndim)` |
| `Tensor index must be Integer` / `<Tensor or take> index <i> is out of range for axis <axis> of shape <shape>` / `too many indices for tensor` | Bad index, or `take` position | One in-range Integer per dimension |
| `Tensor assignment: value shape does not match the selected region` | Basic-index assignment (`t[:, 2:4] = m`) where the RHS tensor's shape ≠ the sliced region (a scalar broadcasts) | Match the RHS shape to the selection, or assign a scalar |
| `Tensor element assignment needs a full index (one per dimension)` | `t[i] = v` with fewer Integers than dimensions | Index every axis, or select the row with a slice (`t[i, :] = v`) |
| `cannot assign a Complex tensor into a Float tensor` | `t[...] = z` where `t` is Float and `z` Complex | Assign Float values |
| `Tensor element assignment is not allowed on a grad-tracking tensor (it would desync the autograd graph); detach() first, or rebind functionally` | In-place `t[...] = v` on a tensor that requires grad | `detach()` first, or rebind functionally |
| `cannot slice a 0-D tensor` / `item() requires a tensor with exactly one element, got <n>` | Slicing a scalar / `.item()` on a multi-element tensor | Use `.item()` on a 0-D / reduce first |
| `boolean mask must match the tensor shape` | `t[mask]` with a wrong-shaped mask | Match the mask shape |
| `tensor division by zero` / `tensor division by zero (reciprocal of 0)` / `tensor modulo by zero` / `tensor floor-division by zero` | A zero divisor | Use a non-zero divisor |
| `nograd: _exit_ without _enter_` | `_exit_` of a `nograd()` object called by hand | Use it with `with` |
| `tensor <fn>: math domain error (got <x>)` / `tensor clip: a bound is NaN` / `tensor clip: lower bound <lo> is greater than upper bound <hi>` | Out-of-domain element math | Keep elements in domain / order clip bounds |
| `Tensor dtype must be "Float" or "Complex"` | Unknown `dtype=` string | Use `"Float"` or `"Complex"` |
| `this math op is Float-only on tensors (use the complex module for complex math)` / `** is Float-only on tensors (use the complex module for complex powers)` / `pow is Float-only on tensors` / `% and // are Float-only on tensors` / `<who>: Float tensors only (this op is not defined for Complex)` | A Float-only op on a Complex tensor | Use a Float tensor / the `complex` module |
| `ordering comparisons are not defined for Complex tensors (complex is unordered)` | `<`/`>`/… on a Complex tensor | Complex is unordered — use a Float tensor |
| `backward: gradients are Float-only` / `backward: this tensor does not require grad` / `backward: the seed must be a Float Tensor` / `backward: the seed gradient shape must match the tensor` / `backward: a seed gradient is required for a non-scalar tensor` | Misuse of `.backward()` | Float leaf, `requiresgrad=True`, matching seed |
| `gradients are Float-only (a Complex tensor cannot require grad)` / `cannot serialize or dump a Tensor that requires grad; call detach() first (only gradient-free tensors are serializable)` | Grad on a Complex tensor / serializing or dumping a grad tensor | Float tensors only; `.detach()` before serializing |
| `mean of an empty tensor` / `min of an empty tensor` / `max of an empty tensor` / `median of an empty tensor` / `median of an empty axis` / `argmin/argmax of an empty tensor` / `zero-size reduction: cannot reduce over an empty axis` / `std/var: not enough elements for the given ddof` | Reduction over an empty/degenerate axis | Reduce a non-empty tensor |
| `trace requires a square 2-D tensor` / `determinant requires a square 2-D tensor` / `inverse requires a square 2-D tensor` / `matrix is singular (no inverse)` / `matrix contains a non-finite value (inf or NaN)` | Bad linear-algebra operand, here and in `matrix` and `complex.Matrix` | Square, invertible, finite matrix |
| `solve requires a square 2-D A` / `solve: A and B shapes are incompatible` / `kron requires two 2-D tensors` / `cross requires two 3-element vectors` | Malformed linalg operands | Match the required shapes |
| `tensordot: the two axis lists must have equal length` / `tensordot: contracted dimensions do not match` / `tensordot: the axis count must be non-negative` / `tensordot: axis count exceeds the tensor rank` / `tensordot: axes must be an Integer or a [a-axes, b-axes] pair` / `tensordot: axes must be an Integer or a List of Integers` | Malformed `tensordot`/`contract` axes | Give matching, in-range axes |
| `einsum needs a subscripts string and at least one tensor` / `einsum: the number of operands does not match the subscripts` / `einsum: a subscript length does not match its operand rank` / `einsum: inconsistent dimension for an index` / `einsum: output label '<c>' does not appear in any input` / `einsum: output label '<c>' appears more than once` / `einsum: contraction size overflows` / `einsum: '...' is not supported` / `einsum: invalid subscript character '<c>'` | Malformed `einsum` call | One subscript per operand, one ASCII letter per axis |
| `Tensor too large` | More than 64 Mi elements | Reduce the size |
| `Tensor too large: dimension <n> is more than <limit> elements` | A shape dimension above the element cap (64 Mi), refused as given on every platform, also beside a zero dimension | Reduce the size |
| `slice bounds out of range: start <s>, stop <e>, step <k> on an axis of length <n>` | C++ API only: `tensor::sliceAxis` given bounds that are not resolved ones (Kirito slicing clamps first, so it never sees this) | Clamp the bounds as Kirito slicing does |
| `scalarOp: unknown operator '<c>'` | C++ API only: `tensor::scalarOp` given an operator other than `+`, `-`, `*`, `/` | Pass one of the four |
| `Tensor shape dimensions must be non-negative` / `Tensor: nested list is ragged (rows differ in length)` / `Tensor: nested list is ragged or irregular` / `Tensor: too many dimensions (max 64)` / `Tensor has too many dimensions (max 64)` | Bad construction input | Use a rectangular nested list, ≤64 dims |
| `eye: n must be non-negative` / `linspace: num must be non-negative` / `arange step must be non-zero` / `arange: missing stop` / `arange: the element count is not a number (a NaN argument, or start and stop the same infinity)` / `arange() takes at most 3 positional argument(s) but <n> given` / `arange() got multiple values for argument '<start/stop/step>'` / `arange() got an unexpected keyword argument '<name>'` | Bad factory arguments | Pass valid factory args |
| `split: axis length is not divisible into that many sections` / `split: section sizes must be non-negative` / `split: section sizes must sum to the axis length` / `repeat count must be non-negative` / `searchsorted: the first tensor must be 1-D` / `take: tensor has no axes` | Bad structural-op args | Match the op's requirements |
| `<op> expects a Tensor` / `<op> expects two Tensors` / `where expects three Tensors` / `<op> needs at least one tensor` / `<op> expects a List of Tensors, got an element of type '<T>'` | A non-Tensor operand, or an empty list to `concatenate`/`stack` | Pass Tensors |
| `diag expects a 1-D or 2-D tensor` / `tril expects a 2-D tensor` / `triu expects a 2-D tensor` | Wrong rank | Reshape first |
| `type 'Tensor' does not support the binary operator '<op>' with '<U>'` | An operator outside `+ - * / % // == !=` and the comparisons on a Tensor | `.matmul` for a matrix product |
| `Tensor _setstate_: malformed state` / `Tensor _setstate_: complex element must be [re, im]` / `tensor data size does not match its shape` | A corrupt/hostile serialized tensor blob | Deserialize only trusted data |
| `cannot squeeze an axis whose size is not 1` | `squeeze` of an axis whose length is not 1 | Squeeze only size-1 axes |
| `concatenate: tensors must have the same rank` / `concatenate: shapes differ off the join axis` | Mismatched inputs to `concatenate` | Match rank and the non-join dimensions |
| `stack: all tensors must have the same shape, got <shape> and <shape>` | Tensors of different shapes (or ranks) given to `stack` | Stack tensors of one shape |
| `broadcastto: cannot broadcast to the requested shape` | `broadcastto` a shape smaller than the tensor's own | Use a broadcast-compatible shape |
| `dot requires two 1-D tensors` / `dot requires vectors of equal length` | Bad operands to tensor `dot` | Pass two equal-length 1-D tensors |

### json — parse & stringify

| Message | Cause | Fix |
|---|---|---|
| `JSON parse error: <what> at byte <n>` | Every `json.parse` error ends with where it is: `<n>` counts the bytes of the UTF-8 text from 0 | Look at that byte of the text |
| `JSON parse error: unexpected character '<c>' at byte <n>` / `JSON parse error: invalid literal at byte <n>` / `JSON parse error: invalid number at byte <n>` | `json.parse` hit a malformed token; a control character is shown as `U+00XX` | Give well-formed JSON |
| `JSON parse error: unexpected end of input at byte <n>` | The text ends where a value should start (`""`, `"  "`, `"[1,"`) | Give the whole value |
| `JSON parse error: trailing characters after JSON value at byte <n>` | Extra non-whitespace after the top-level value | Parse one value; strip trailing junk |
| `JSON parse error: nesting too deep at byte <n>` | Arrays/objects nested past 1000; `<n>` is the bracket that goes too deep | Flatten the structure |
| `JSON parse error: expected string key at byte <n>` / `JSON parse error: expected ':' at byte <n>` / `JSON parse error: expected ',' or '}' at byte <n>` / `JSON parse error: expected ',' or ']' at byte <n>` | Malformed object/array structure | Fix the separators/keys |
| `JSON parse error: unterminated string at byte <n>` / `JSON parse error: bad escape at byte <n>` / `JSON parse error: bad \u escape at byte <n>` / `JSON parse error: invalid \u escape (expected hex digits) at byte <n>` | Malformed string/escape; `<n>` is the string's opening quote, or the escape's backslash | Fix the string escaping (a lone/unpaired `\u` surrogate is not an error — it decodes to U+FFFD) |
| `cannot serialize a cyclic structure to JSON` / `structure too deeply nested to serialize to JSON` | `json.stringify` hit a cycle / >1000 depth | Break the cycle / flatten |
| `cannot serialize '<T>' to JSON` | A Set/Function/native in the graph | Convert to JSON-native types (List/Dict/scalars) |
| `cannot serialize a Dict to JSON: two keys have the text '<key>'` | A Dict whose keys differ only in type, like `{1: "a", "1": "b"}` | Use keys with distinct text |
| `json.stringify: indent must be non-negative, got <n>` | A negative `indent=` to `stringify` | Use 0 (compact) to 100 |
| `json.stringify: indent too large (maximum 100)` | A huge `indent=` to `stringify` (would overflow/OOM the pad) | Use an indent ≤ 100 |

### serialize / dump — text (KSER2) & binary (KDMP)

`serialize` (text) and `dump` (binary) share one graph walk, so most errors are common to both; `<verb>` is
`serialize` or `dump`.

| Message | Cause | Fix |
|---|---|---|
| `structure too deeply nested to <verb>` | Graph deeper than 8000 levels | Flatten the structure |
| `cannot <verb>: more than <N> values` | A graph of more than 4294967294 values (ids are 32-bit) | Split the data |
| `cannot dump: <what> is too large for the format (<n>, at most 4294967295)` | `dump` of a String or Bytes of 4 GiB or more, or a container of 2³² or more elements (the binary format stores 32-bit lengths) | Split the value, or use `serialize` |
| `cannot <verb> type '<T>' (define _getstate_/_setstate_ to make it serializable)` | A live-resource / no-`_getstate_` native — Socket, open File, Regex | Exclude it, or store what you need to rebuild it |
| `cannot <verb> type '<T>'` | A non-serializable transient kind — an Iterator (`range`/`map`/…), a Slice, or Ellipsis | Exclude it from the graph (materialize an iterator to a List first) |
| `cannot <verb> a native/built-in function '<name>' (only Kirito-defined functions are serializable; a module reconnects by import)` | A bound reference to a builtin/native function (e.g. `var f = math.sqrt`) in the graph | Serialize a Kirito `Function` wrapper, or re-`import` the module on load |
| `cannot <verb> this function: its source text was not captured (a function built through the C++ API without its source)` | A function an embedder created from a syntax tree without its source text (every function written in Kirito, also one inside an f-string, keeps its source) | Create the function from source text |
| `cannot <verb> class '<name>': its source text was not captured` | A class whose defining source wasn't recorded (the built-in `StopIteration`) | Define your own class |
| `cannot serialize '<name>': it defines _setstate_ but no _getstate_` / `cannot serialize '<name>': it defines _getstate_ but no _setstate_` | Serializing or dumping an instance of a class that defines only one of the two hooks, or a value of a C++ native type with `_getstate_` but no `_setstate_`; nothing is written | Define both |
| `cannot deserialize '<name>': it defines _getstate_ but no _setstate_` | Loading an old blob, from before `serialize`/`dump` refused it, of a class or native type with only `_getstate_` | Define `_setstate_` |
| `cannot deserialize: class '<name>' is not defined in this VM` | An instance tag names a user class that neither travels in the blob nor is defined here | Define the class first; it normally travels with the instance |
| `'utf-8' codec can't decode a String in the serialized data at byte <n>: invalid UTF-8 byte sequence` | A String in the data holds bytes that are not UTF-8 (corrupt or foreign data); `<n>` counts from the start of that String | Deserialize only `serialize`/`dump` output |
| `cannot deserialize '<name>': no class or registered deserializer in this VM` | A stateful native tag with no factory | `vm.registerDeserializer(name, …)` |
| `cannot deserialize function: <reason>` / `cannot deserialize class '<name>': <reason>` | A serialized function/class failed to compile or run again (corrupt/foreign source, or a free variable that can't be re-bound) | Deserialize only trusted `serialize`/`dump` output |
| `cannot deserialize: cyclic class-definition dependency (a base class or class-variable initializer forms a cycle)` | A blob whose classes have a definition-time cycle (impossible for validly-serialized source) | Deserialize only trusted data |
| `bad serialization header` / `bad serialization tag '<t>'` / `corrupt serialized data: <what>` / `corrupt serialized data: a Bytes record holds a character above U+00FF` / `unexpected end of serialized data` / `truncated string` / `trailing data after serialized root (corrupt or concatenated blob)` | `serialize.loads`/`load` of text that is not intact `serialize` output | Feed real `serialize.dumps` output |
| `bad dump header` / `unsupported dump version <n>` / `bad dump tag` / `corrupt dump: object count exceeds data size` / `corrupt dump data: <what>` / `truncated dump data` / `trailing data after dump root (corrupt or concatenated blob)` | `dump.loads`/`load` of bytes that are not intact `dump` output | Feed real `dump.dumps` output |
| `serialized root id out of range` / `serialized child id out of range` / `cannot deserialize: a free-variable name is not a String` / `cannot deserialize: instance attribute name is not a String` / `cannot deserialize '<name>': missing state` | A well-formed blob with inconsistent contents | Deserialize only trusted data |
| `loads expects a Bytes (or String) of dump data, got '<T>'` | `dump.loads` given the wrong type | Pass the `dumps` Bytes |
| `save: embedded NUL byte in path` / `load: embedded NUL byte in path` | A path containing a `\0` (the OS truncates at it) | Remove the NUL byte |

### regex

Compile rejections are thrown as **RegexError** inside the engine and re-wrapped as
`invalid regex: <detail>`; runtime group/replacement errors are plain `KiritoError`. A syntax error ends in
` at position <n>`, the code-point index in the pattern of the construct at fault: the bracket, the quantifier, the
escape's backslash, the group's `(`, the class's `[`, or a bad range's first endpoint (`invalid regex: nothing to
repeat at position 3` for `ab**`). The two limits on the whole pattern (`compiled pattern too large`, `too many capture
groups`) have no position.

| Message | Cause | Fix |
|---|---|---|
| `invalid regex: unbalanced ')' in pattern at position <n>` / `invalid regex: missing ) in pattern at position <n>` / `invalid regex: unterminated character class at position <n>` | Unbalanced grouping/class in the pattern | Balance the parentheses/brackets |
| `invalid regex: nothing to repeat at position <n>` / `invalid regex: bad repetition bounds {<lo>,<hi>} at position <n>` / `invalid regex: repetition count too large (max 1000) at position <n>` | A misplaced/oversized quantifier | Fix the quantifier |
| `invalid regex: pattern nested too deeply at position <n>` / `invalid regex: compiled pattern too large` | A pathological pattern | Simplify the pattern |
| `invalid regex: bad character range in class at position <n>` / `invalid regex: bad character range in class (a shorthand class cannot be a range endpoint) at position <n>` / `invalid regex: trailing backslash in pattern at position <n>` / `invalid regex: trailing backslash in character class at position <n>` / `invalid regex: incomplete \<x, u or U> escape (<2, 4 or 8> hex digits expected) at position <n>` / `invalid regex: escape value out of range (above U+10FFFF) at position <n>` / `invalid regex: escape is a UTF-16 surrogate (not a scalar code point) at position <n>` | Malformed class/escape; a shorthand (`\d \w \s` and their opposites) at either end of a range (`[\d-z]`, `[a-\d]`) | Fix the class/escape; put a literal `-` first or last (`[\d-]`) |
| `unknown regex flags <n>` | `flags` is not a sum of `IGNORECASE`, `MULTILINE` and `DOTALL` | Combine only those, each at most once |
| `invalid regex: too many capture groups (max 1000)` | A pattern with more than 1000 capturing groups | Reduce the group count / use non-capturing `(?:…)` |
| `invalid regex: duplicate group name '<name>' at position <n>` / `invalid regex: empty group name at position <n>` / `invalid regex: bad group name '<name>' at position <n>` / `invalid regex: malformed group name at position <n>` / `invalid regex: malformed named group (expected '<') at position <n>` / `invalid regex: unsupported (?...) group at position <n>` | A malformed group construct | Use a supported group form |
| `invalid regex: backreferences are not supported (they would break the linear-time guarantee) at position <n>` / `invalid regex: named backreferences are not supported at position <n>` / `invalid regex: lookahead (?= / ?!) is not supported (it would break the linear-time guarantee) at position <n>` / `invalid regex: lookbehind (?<= / ?<!) is not supported (it would break the linear-time guarantee) at position <n>` | Backrefs/lookaround (rejected by design for linear time) | Restructure without them |
| `regex match failed: regex match exceeded its complexity budget (the pattern is too expensive for this input; simplify it or reduce capture groups)` | A many-capture-group pattern over a long input (cost is O(text × program × groups)) | Simplify the pattern or reduce capture groups |
| `no such group: <n>` / `no such group: '<name>'` / `group key must be an Integer index or a String name, got '<T>'` | Bad group access on a Match | Use a valid group number/name |
| `invalid group reference <n> in replacement template` / `bad replacement: trailing backslash` / `bad replacement: expected '<' after \g` / `bad replacement: unterminated \g<...>` / `bad replacement: invalid group reference '<text>'` / `bad replacement: no group named '<name>'` | Malformed `sub` template, found before the search, whether or not anything matches | Reference an existing group; fix the `\g<…>` |
| `sub replacement must be a String or a function, got '<T>'` / `sub replacement function must return a String, got '<T>'` | Bad `sub` replacement | Pass a String template / return a String |
| `sub: count must be >= 0 (0 replaces every match), got <n>` / `split: maxsplit must be >= 0 (0 splits at every match), got <n>` | A negative `count` for `sub` or `maxsplit` for `split` | Pass `0` for every match, or a positive limit |

### zlib / gzip

Both throw **DeflateError** internally, re-wrapped with a `zlib:` / `gzip:` prefix: `<m>` below is `zlib` or
`gzip`.

| Message | Cause | Fix |
|---|---|---|
| `zlib: zlib data too short` / `zlib: unsupported zlib compression method` / `zlib: invalid zlib window size` / `zlib: zlib preset dictionary is not supported` / `zlib: invalid zlib header check` / `zlib: zlib checksum mismatch (corrupt data)` | Malformed, unsupported or corrupt zlib stream | Provide a valid zlib stream |
| `<m>: unexpected end of deflate stream` / `<m>: invalid Huffman code` / `<m>: invalid block type` / `<m>: truncated stored block` / `<m>: truncated stored block header` / `<m>: invalid stored block lengths` / `<m>: invalid length symbol` / `<m>: invalid distance symbol` / `<m>: distance too far back` / `<m>: bad dynamic lengths` / `<m>: invalid repeat` / `<m>: over-subscribed Huffman code` / `<m>: incomplete Huffman code` / `<m>: missing end-of-block code` / `<m>: too many length or distance symbols` | Corrupt/truncated DEFLATE data | Data is corrupt — re-fetch |
| `zlib: trailing data after the deflate stream` | Surplus bytes after the stream | Strip them |
| `<m>: decompressed data exceeds the size limit` | Inflate output passed the 256 MiB guard (zip bomb) | Don't decompress the hostile stream |
| `<m>: deflate: input too large (max 2 GiB)` | Compressing an input larger than 2 GiB | Split the input |
| `gzip: stream too short` / `gzip: bad magic (not a gzip stream)` / `gzip: unsupported compression method` / `gzip: reserved header flag bits are set` | Not a valid gzip stream | Provide a real `.gz` stream |
| `gzip: truncated header/stream` / `gzip: truncated stream` / `gzip: CRC-32 mismatch (corrupt stream)` / `gzip: ISIZE mismatch (corrupt or truncated stream)` | Corrupt/truncated gzip member | Data is corrupt/truncated |
| `gzip: trailing data after the last member` / `gzip: trailing data is not a valid gzip member` | Leftover bytes after the stream | Strip the trailing junk |

### hash

| Message | Cause | Fix |
|---|---|---|
| `unhashable type '<T>'` | `hash(x)` on a value with no hash (a List, or an instance lacking `_hash_`) | Pass a hashable value |
| `<fn> expects a String or Bytes, got '<T>'` | A `hash`/`zlib`/`gzip` function given something other than a `String` or `Bytes` | Pass text or binary data |
| `hmac: unknown algorithm '<algo>' (use md5/sha1/sha256/sha384/sha512)` | A bad `algo=` to `hmac` | Use `"sha256"`/`"sha512"`/… |
| `pbkdf2: iterations must be in [1, 4294967295]` / `pbkdf2: dklen must be >= 1` / `pbkdf2: dklen too large (max 1048576)` / `pbkdf2: unknown algorithm '<algo>' (use md5/sha1/sha256/sha384/sha512)` | A bad PBKDF2 parameter | iterations in [1, 2³²−1], 1 ≤ dklen ≤ 1 MiB, a known algo |

### crypto (`KIRITO_ENABLE_TLS`)

OpenSSL-gated. On a non-TLS build every function throws the first row below; branch on `crypto.enabled`.

| Message | Cause | Fix |
|---|---|---|
| `crypto.<fn> requires building with KIRITO_ENABLE_TLS (OpenSSL)` | Any `crypto` function on a non-TLS build (`crypto.enabled` is `False`) | Rebuild with `-DKIRITO_ENABLE_TLS`, or branch on `crypto.enabled` |
| `aes: key must be 16, 24 or 32 bytes (AES-128/192/256)` | A wrong-length AES key | Use a 16/24/32-byte key |
| `aesencrypt: iv must be non-empty` / `aesdecrypt: iv must be non-empty` | An empty IV | Pass a unique per-message IV (12 bytes standard) |
| `aesdecrypt: tag must be 16 bytes` | A truncated/oversized GCM tag | Pass the full 16-byte tag `aesencrypt` returned |
| `aesdecrypt: authentication failed (wrong key/iv/tag or tampered data)` | The GCM tag didn't verify — wrong key/iv/aad or tampered ciphertext | Never trust the output; discard it |
| `rsagenerate: bits must be in [512, 16384]` | An out-of-range RSA key size | Use e.g. 2048/3072/4096 |
| `crypto: unknown hash '<algo>' (use sha1/sha256/sha384/sha512)` | A bad `algo=` to `rsasign`/`rsaverify`/`ecsign`/`ecverify` | Use `"sha256"`/`"sha384"`/`"sha512"` (or `"sha1"`) |
| `<fn>: expected <family> <role> key, got <family>` (`rsasign: expected RSA private key, got EC`) | A key of the wrong family — e.g. an `ecgenerate` key passed to `rsasign`/`rsaverify` (or an RSA key to `ecsign`/`ecverify`) | Use the `rsa*` functions with `rsagenerate` keys and the `ec*` functions with `ecgenerate` keys |
| `invalid private key PEM: <reason>` / `invalid public key PEM: <reason>` / `x509parse: invalid certificate PEM: <reason>` / `ecgenerate (unknown curve '<curve>'?): <reason>` | A malformed or encrypted PEM text or unknown curve name; `<reason>` is OpenSSL's own error string | Pass a valid PEM key / curve name / certificate |
| `rsaencrypt: <reason>` / `rsadecrypt: <reason>` | OpenSSL refused the operation: a plaintext too long for the key, or a ciphertext for another key | Encrypt at most key size − 66 bytes (OAEP/SHA-256); use the matching key |
| `<what>: input too large` | A key, IV or message of 2 GiB or more | Split the input |

### int — arbitrary-precision integers

`BigInt` errors are ordinary interpreter errors (catch with a bare `catch` or `catch String as e`).

| Message | Cause | Fix |
|---|---|---|
| `fromstring: base must be between 2 and 36` | A radix outside 2..36 (`int.fromstring(s, base)`) | Use base 2–36 |
| `int: invalid integer literal '<s>'` | Non-numeric text (for the chosen base) to `BigInt`/`fromstring` | Pass valid digits |
| `BigInt expects an Integer, a String, or a BigInt, got '<T>'` | `BigInt(x)` on an unsupported type | Pass an Integer/String/BigInt |
| `<who> expects a BigInt or Integer, got '<T>'` | A Float, String, … as an argument of an `int` function | Convert it first |
| `<who> is too large to use here` | A BigInt where a 64-bit Integer is needed (a `factorial` argument, a bit count) | Use a smaller value |
| `type 'BigInt' does not support the binary operator '<op>' with '<U>'` | An operator BigInt does not define, or a right operand that is not a BigInt or an Integer (`int.big(1) + 1.5`, `int.big(1) < True`: a Bool is not a number) | Use a supported operator, or convert the operand |
| `int: number too large (exceeds size limit)` / `int: pow result too large (exceeds size limit)` / `<who>: result too large (exceeds size limit)` / `pow: exponent too large` | A BigInt operation would exceed about 33 million bits (runaway mul/pow/factorial). `factorial`, `comb` and `perm` throw before computing anything when the result is certain to be too large. `int.pow` and `**` share one power engine, so a trivial base (0, ±1) returns the exact result instead of throwing | Reduce the magnitude/exponent |
| `int.pow: negative exponent (use ** for a Float, or modpow for modular)` | A negative exponent to `int.pow` | Use `**` (Float) or `modpow` |
| `integer division by zero` / `integer modulo by zero` / `division by zero` | `//` / `%` / `/` a BigInt by zero | Guard the divisor |
| `modpow: modulus is zero` / `modpow: negative exponent` | Bad `modpow` args | Positive modulus, non-negative exponent |
| `modinv: modulus must be >= 2` / `modinv: arguments are not coprime (no inverse exists)` | No modular inverse exists | Coprime operands, modulus ≥ 2 |
| `isqrt: negative operand` | `isqrt` of a negative | Pass n ≥ 0 |
| `factorial: not defined for negatives` | A negative to `int.factorial` (`comb`/`perm`: as in `math`, above) | Pass non-negative integers |
| `int: OS secure random source unavailable (needed for primality/randomprime)` | `isprobableprime`/`randomprime` when the OS CSPRNG failed (the deterministic `isprime`/`isprimeaks` use no randomness and are unaffected) | Fix the OS entropy source |
| `isprimeaks: input too large for deterministic AKS (ring degree r exceeds maxdegree)` / `isprimeaks: maxdegree must be >= 2` | `isprimeaks` on an `n` whose required ring degree exceeds `maxdegree` (fail-fast instead of OOM), or a `maxdegree` below 2 | Use `isprime` (trial division) or `isprobableprime` for large `n`, or raise `maxdegree`; pass `maxdegree` ≥ 2 |
| `isprobableprime: rounds must be >= 1` / `randomprime: rounds must be >= 1` / `randomprime: bits must be >= 2` / `randomprime: bits too large` | A bad Miller-Rabin `rounds` or `randomprime` `bits` | rounds ≥ 1, bits ≥ 2 within the cap |
| `type 'Integer' does not support the binary operator '<op>' with 'BigInt'` | An arithmetic op with a non-BigInt **left** operand — BigInt dispatches on the left, so `3 + BigInt(2)` throws (this core-runtime message) while `BigInt(2) + 3` works | Put the BigInt on the left, or convert |
| `toint: value does not fit in a native Integer` | `.toint()` on a BigInt beyond int64 range | Keep it a BigInt / check `.bitlength()` |
| `BigInt _setstate_: cannot re-initialize an established BigInt (it is immutable once built)` | Calling the deserialization hook by hand | Leave `_setstate_` to `serialize`/`dump` |

### Standard library — Kirito-authored modules

These modules (`itertools`, `functools`, `statistics`, `base64`, `heapq`, `enum`, `arg`, `tabular`,
`semver`, …) are written in Kirito and `throw` plain Strings — caught by a bare `catch` or `catch String as
e`. (The size caps of `product`/`permutations`/`combinations` are under
[Resource guards](#resource-guards-repetition-padding-range).)

| Message | Cause | Fix |
|---|---|---|
| `itertools.count needs a stop bound (no lazy generators)` | `count()`/`count(start)` with no stop (Kirito has no lazy generators) | Pass a stop bound |
| `itertools.count step must not be zero` | `count(start, 0)` | Use a non-zero step |
| `itertools.count: start must not be NaN` / `itertools.count: step must not be NaN` / `itertools.count: stop must not be NaN` | `count(0.0, math.nan, 5.0)`: a NaN compares False with everything, so the count would end at once | Pass ordinary numbers |
| `step for islice() must be a positive integer` / `start and stop for islice() must be non-negative` | A bad `islice(xs, start, stop, step)` bound | Use a positive step and bounds ≥ 0 |
| `pop from an empty deque` / `deque index <i> out of range for length <n>` | `pop`/`popleft` of, or indexing past, a `collections.deque` | Check its length first |
| `r for permutations() must be non-negative` / `r for combinations() must be non-negative` | `permutations(xs, r)`/`combinations(xs, r)` with `r < 0` | Use `r ≥ 0` (an `r` larger than the input still yields `[]`) |
| `reduce of empty sequence with no initial value` | `functools.reduce(f, [])` without an initializer | Pass an initial value, or a non-empty sequence |
| `mean requires at least one data point` / `median requires at least one data point` / `pvariance requires at least one data point` / `pstdev requires at least one data point` | `statistics` central-tendency on an empty list | Provide data |
| `variance requires at least two data points` / `stdev requires at least two data points` / `quantiles requires at least two data points` | `statistics.variance`/`stdev`/`quantiles` on fewer than two points | Provide ≥ 2 points |
| `statistics.<fn>: the data must be numbers, got '<T>'` | A non-number (String, Bool, None, …) in the data of `mean`, `median`, `quantiles` or a variance, checked before anything is computed | Convert it with `Float(x)` first |
| `no mode for empty data` | `statistics.mode([])` | Provide data (or use `multimode`, which returns `[]`) |
| `quantiles: n must be at least 1` | `statistics.quantiles(data, n)` with `n < 1` | Use `n ≥ 1` |
| `invalid base64 character: '<ch>'` / `invalid base64: a lone trailing character (invalid length)` / `invalid base64: truncated or corrupted input` / `invalid base64: data after padding` | `base64.decode` of malformed input; `<ch>` is quoted as in a List's display, so a control character shows as an escape (`'\x0b'`) | Decode only valid base64 |
| `base64.encode: byte value out of range (0..255): <v>` | `base64.encode` of a `List` element outside 0–255 (or a non-Integer) | Pass valid byte values |
| `heappop from empty heap` / `heapreplace on empty heap` | `heapq.heappop`/`heapreplace` on an empty list | Check the heap is non-empty |
| `duplicate enum member: <name>` | Two members with the same name passed to `enum.Enum` | Use unique member names |
| `no such enum member: <name>` / `no such enum value: <value>` | `e.get(name)` / `e.nameof(value)` for an unknown name or value | Look up an existing member |
| `unknown option: --<name>` / `unknown option: -<c>` | `arg.Parser.parse` given a flag/option the parser doesn't declare | Declare the option, or drop it |
| `arg: the name 'rest' is reserved for surplus positionals` / `arg: an argument needs a name` | Declaring an argument named `"rest"` or `""` | Choose another name |
| `arg: the name 'help' is reserved for -h and --help` | A `flag` or `option` named `help` (`parse` reads `-h`/`--help` first, so it could never be set) | Choose another name |
| `arg: the name '<name>' cannot contain '=', which separates --name=value` | A `flag` or `option` whose name contains `=` (`parse` reads `--a=b` as the name `a` with the value `b`, so it could never be set) | Choose a name without `=` |
| `arg: the name '<name>' is declared twice` | Two `positional`/`option`/`flag` declarations with one name (one would shadow the other) | Give each argument its own name |
| `arg: an argument name must be a String, got <T>` / `arg: every argument must be a String, got <T>` | A declaration whose name, or a `parse` argument, is not a String | Pass Strings (`arglist` already is) |
| `csv: a row must be a List of fields, got <T>` / `csv: rows must be a List of rows, got <T>` | A String or Bytes passed to `formatrow` or `format`, whose characters would become fields | Pass a List of fields / of rows |
| `missing required argument: <<name>>` | A required positional not supplied on the command line | Supply the positional |
| `option --<name> expects an integer, got '<v>'` / `option --<name> expects a number, got '<v>'` | An option whose default is Integer/Float given an unconvertible value | Pass a value of the option's type |
| `option --<name> requires a value` / `option <token> requires a value` | A value-taking option given at the end with no value | Supply the option's value |
| `Series: index length does not match values length` | Constructing a `Series` with mismatched index/values | Match the lengths |
| `Series: non-numeric value in a numeric aggregation: <v> (type <T>)` | `sum`/`mean`/… over a Series holding a String or another non-number | Select or convert the numeric values first |
| `the truth value of a Series is ambiguous — test it explicitly (len(s) > 0, a reduction, or a specific element), not the Series itself` | `if series:`, `a and b` on Series | Reduce it to one Bool first |
| `astype: unknown dtype '<name>' (expected 'Integer', 'Float', 'Bool', or 'String')` | `Series.astype` with an unrecognized dtype name (e.g. `"int"`) | Use one of the four documented dtype names (no silent String coercion) |
| `Series: length mismatch (<a> vs <b>)` | Element-wise op between Series of different lengths | Align the Series first |
| `Series slice-assignment needs a List of length <n> (the selected positions); got …` | `s[a:b] = v` whose value length ≠ the number of selected positions | Assign a List matching the slice length |
| `DataFrame: row slice-assignment (df[a:b] = ...) is not supported; assign a column df[name] = ... or use a boolean mask` | Assigning to a `df[a:b]` row slice | Assign a column or use a boolean-mask selection |
| `DataFrame: data must be a Dict of columns or a List of rows` | `DataFrame(x)` with an unsupported shape | Pass a column-Dict or a row-List |
| `DataFrame: all columns must have the same length` / `DataFrame: row <r> has <n> fields but the frame is <k> wide` | Ragged column or row data | Make every column/row the same length |
| `DataFrame: columns= has <n> names but the rows are <k> wide` / `DataFrame: duplicate column name <name>` | A bad `columns=` list | Give one distinct name per column |
| `DataFrame: new column length must match row count` | Assigning a column of the wrong length | Match the row count |
| `DataFrame: index length <n> does not match row count <m>` | Constructing a `DataFrame` with an `index` whose length ≠ the row count | Match the index length to the rows (as `Series` requires) |
| `GroupBy.agg: unknown reduction '<name>' for column '<col>' (expected sum/mean/min/max/std/count/median)` | `GroupBy.agg` with a bad reducer name | Use a documented reducer |
| `<op>: no column <col>` | A column the table does not have: `df[col]` and `df[[...]]` (`DataFrame: no column 'nope'`), `df.column`, `df.at`, `df.sortvalues`, `df.setindex`, `df.groupby` (`DataFrame.<method>: ...`), `GroupBy.agg`; the column is shown as in a List's display | Use a name from `df.columns` |
| `boolean mask length does not match row count` | Boolean-mask selection with a wrong-length mask | Match the mask to the frame |
| `DataFrame.slice: rows <start> to <stop> are not all in a table of <n> rows` | `df.slice(start, stop)` with a negative `start` or a `stop` past the last row (it takes positions strictly; `df[start:stop]` clamps) | Pass positions from 0 to the row count |
| `Series index <i> out of range for length <n>` / `Series.iat index <i> out of range for length <n>` / `DataFrame row index <i> out of range for length <n>` / `DataFrame.iat row index <i> out of range for length <n>` / `DataFrame.iat column index <i> out of range for length <n>` / `<op> index must be Integer, not '<T>'` | A position past either end: `s[i]` (an Integer that is no label), `s.iat(i)`, `df.iloc[i]` / `df.rowat(i)` / `df.rowsat([...])`, `df.iat(row, column)`; or a position that is no Integer | Use a position from `-n` to `n - 1` |
| `Series: no label <label>` / `DataFrame.loc: no label <label>` / `DataFrame.at: no label <label>` | `s[key]` with a key that is neither a label nor an Integer position, or `df.loc[...]`/`df.at(...)` with a row label the table does not have; the label is shown as in a List's display | Look up an existing label (`s.index`, `df.index`) |
| `merge: how must be one of inner/left/right/outer, got '<how>'` | Invalid `how` to `tabular.merge` | Use inner/left/right/outer |
| `concat: every element must be a DataFrame, got <type>` | `tabular.concat` given a List holding something other than a DataFrame | Pass a List of DataFrames |
| `merge: left frame has no join column '<on>'` / `merge: right frame has no join column '<on>'` | The join column is missing from one frame | Join on a column both have |
| `readcsv: row <r> has <n> fields, expected <k>` | A CSV row with more fields than the header (no silent data loss) | Fix the row / header |
| `invalid version '<s>': need MAJOR.MINOR.PATCH` / `invalid version '<s>': non-numeric core` / `invalid version '<s>': empty prerelease identifier` / `invalid version '<s>': invalid prerelease identifier '<p>'` / `invalid version '<s>': empty build identifier` / `invalid version '<s>': invalid build identifier '<b>'` / `invalid version '<s>': <digits> does not fit an Integer` / `invalid version '<s>': numeric identifier '<digits>' has a leading zero` | A malformed version given to `semver` — a prerelease/build identifier must be non-empty and drawn from `[0-9A-Za-z-]`, each of the three numbers must fit an Integer, and a number or an all-digit prerelease identifier has no leading zero (SemVer 2.0) | Pass a valid semver, or probe with `valid()` first |
| `inc: release must be major/minor/patch, got '<release>'` | `semver.inc` with an unknown release part | Use major/minor/patch |
| `cannot copy an unserializable value: <serialize error>` | `copy.copy`/`copy.deepcopy` of a value — or a graph containing one — that can't be serialized (a live socket/file/regex handle or a native function). There is no independent copy, so it fails loudly rather than return the original aliased as a "copy" | Exclude the resource from the graph, or give the type `_getstate_`/`_setstate_` |
| `xml: the character reference '&<ref>;' names <U+XXXX>, a character XML 1.0 forbids` / `xml.tostring: <where> holds <U+XXXX>, a character XML 1.0 forbids` | `xml.parse` of a character reference to a C0 control other than tab/LF/CR, a surrogate, U+FFFE/U+FFFF or a code point beyond U+10FFFF (shown as `a code point beyond U+10FFFF`); `tostring` of an element whose text, following text or an attribute value (`<where>`) holds such a character | Leave the character out, or carry binary data encoded (base64) |

## Concurrency — the `parallel` module

`parallel` is only installed by the `ki` CLI; a bare embedded `KiritoVM` doesn't have it.

### spawn & serialization

| Message | Cause | Fix |
|---|---|---|
| `<op>: requires running under a KiritoDispatcher (…)` | `parallel` used on an embedded VM | Run under the `ki` CLI, or embed a `KiritoDispatcher` |
| `parallel.spawn: missing function argument` / `parallel.spawn: first argument must be a Kirito function (defined in a .ki file)` | Bad first arg to `spawn` | Pass a file-defined Kirito function |
| `parallel.spawn: the function must be defined in a loadable .ki file (its source is <src>)` | A function not from a `.ki` file: from `<main>` or the REPL, a bundled Kirito module (`<statistics>`), or rebuilt by `dump`/`serialize` (`<deserialized function>`) | Define it in an importable `.ki` file |
| `cannot dump type '<T>' (define _getstate_/_setstate_ to make it serializable)` | A non-serializable arg/queue item (socket, file, live regex) | Pass only serializable values |
| `parallel: worker thrown: <err>` | The spawned task threw in its worker VM; when its file no longer loads there, `<err>` starts with `file:line:col: ` | Fix the worker function |
| `parallel.spawn: cannot read source file '<f>' (the spawned function must be defined in a loadable .ki file)` / `parallel.spawn: could not locate the spawned function in '<f>'` | The worker can't re-load the fn's source | Keep the `.ki` file on the lib path; don't relocate the fn |
| `parallel.spawn: cannot spawn from a module's top level (a worker re-loading the file would fork-bomb) — …` | `spawn` reached while a file is being loaded rather than run: by `import`, or by the worker of an earlier `spawn` | Guard `spawn` calls with `if argmain:` |
| `parallel.spawn: '<f>' has changed since the function was loaded` | The file was edited while the program ran, and another function is at that place | Restart the program |
| `parallel: no OS randomness available` | `parallel` is used where the OS random source is missing | Provide `getrandom` or `/dev/urandom` (a sandbox can hide both) |
| `parallel.spawn: could not start a worker thread: <reason>` | The OS refused another thread | Run fewer workers |
| `parallel: the dispatcher is shutting down` | `spawn`/enqueue after shutdown began | Don't spawn during shutdown |
| `parallel: corrupt spawn arguments` | The serialized spawn-argument blob is malformed | Pass only serializable args |

### blocking primitives (Queue / Lock / Event / Semaphore / Barrier)

| Message | Cause | Fix |
|---|---|---|
| `<op>: queue is closed` | put/get on a closed Queue | Don't use a closed Queue |
| `parallel: operation aborted (Barrier.abort() or the end of the program)` | The barrier was aborted, or the main program ended while the worker was waiting | Let it end the worker; do not retry |
| `<op>: lock is not reentrant (already held by this worker)` | Re-acquiring a held Lock | Don't re-enter the lock |
| `<op>: barrier is broken` | Waiting on a broken Barrier | Recreate the Barrier |
| `parallel: timeout must be a number or None` | A bad `timeout` | Pass a number or None |
| `parallel.Queue: put to a full queue` / `parallel.Queue: get from an empty queue` | Non-blocking put/get with no room/item | Block, or check `full`/`empty` first |
| `parallel.Semaphore: too many permits` | `release()` would raise the count above the largest Integer | Start with fewer permits |
| `parallel.Lock: release of an unlocked lock` | `release()`, or leaving `with l:`, when nobody holds the lock | Only release what you hold; don't release inside `with l:` |
| `parallel.Queue: maxsize must be >= 0` / `parallel.Semaphore: value must be >= 0` / `parallel.Barrier: parties must be >= 1` | A bad constructor argument (also from C++ `createSemaphore` / `createBarrier`) | Pass a valid initial value |
| `parallel: timeout must be >= 0 (use None to wait forever)` | A negative `timeout=` to `Queue.get`/`put`, `Lock`/`Semaphore.acquire`, `Event`/`Barrier.wait` (or NaN, also from the C++ primitives) — usually a computed duration that went negative | Pass `0` to poll once, a positive number to bound the wait, or `None` to block |
| `<op>: a timeout needs block = True` | `Queue.put`/`get`, `Lock`/`Semaphore.acquire` with `block = False` and a `timeout`, which a call that does not wait would ignore | Drop the `timeout`, or pass `block = True` |
| `parallel.<Type>: cannot rebind (unknown id: not an object of this run)` | A primitive loaded from a blob of another run, or `_setstate_` called with an unknown id | Construct it in this program and pass it to `spawn` |
| `Queue.put: missing item` / `Queue.putnowait: missing item` | `put`/`putnowait` called with no item argument | Pass the item to enqueue |

## Kirito `throw` and `assert`

A Kirito `throw <value>` throws a **`KiritoThrow`** carrying the live value; `assert cond[, value]`
lowers to the same when `cond` is falsy (the value is `"assertion failed"` unless you give one). `throw`
always takes a value: to pass a caught exception on, throw it again (`throw e`). A typed `catch T as e:`
routes on the value's class chain; a bare `catch as e:` catches anything. If one reaches the top level
uncaught, it is re-wrapped as `uncaught exception: <value>` (see the CLI table below).

## Embedding & extending — errors you can only hit from C++

Everything above surfaces from *Kirito* code. This section covers the throws you reach **only from the
C++ side** — driving a `KiritoVM`, holding `Handle`s/`Value`s, or writing a `NativeFunction`/
`NativeClass`. They are all `KiritoError` (so they're catchable in Kirito as a String and, on the C++
side, as `kirito::KiritoError` — or `std::exception`). See the [C++ API](cpp-api.html) for the types.

### Handle lifetime — the dangling handle

A `Handle` is a `{slot, generation}` reference into the VM's arena. Dereferencing one that no longer
names a live object throws — this is the guard that turns a use-after-free into a clean, catchable
error. It comes from `ObjectArena::at()` (via the `dangling()` helper).

| Message | Cause | Fix |
|---|---|---|
| `dangling handle (stale generation)` | The object was **swept by GC** (the slot was reused / its generation bumped) while you still held the handle — the classic *unrooted handle across an allocation*. The reserved sentinel `Handle{}` (generation 0) also lands here. | **Root** anything you hold across a call that can allocate: a stack-scoped `RootScope`, or a `PinnedHandle` for a value stored in a long-lived C++ object. See the C++ API's *rooting rule*. |
| `dangling handle (slot out of range)` | The handle's slot is outside this arena — e.g. a handle from a **different `KiritoVM`**, or a fabricated/default one. | Never mix handles between VMs (each VM owns its arena); only deref handles this VM produced. |

The arena's ABA guard (a slot is retired once its generation would wrap past 2³²) means a stale handle
can **never** silently re-validate against a recycled object — you always get this throw, not wrong data.

Because the collector is **generational** (frequent cheap minor collections over the young generation,
plus a rarer full major — see the [C++ API](cpp-api.html)), a mis-rooted handle is typically reclaimed
*sooner* than it would be under a single whole-heap collector, so this diagnostic tends to surface
quickly during development. The fix is unchanged: root it with `RootScope` / `PinnedHandle`. Rooting is
identical for both collectors, and the non-moving design means a rooted `Handle` is **never**
invalidated by promotion — only by actually becoming unreachable.

### Native functions — argument helpers (`native.hpp`)

When you write a `NativeFunction`/`NativeClass` method, the argument helpers throw `KiritoError` on
misuse — these become ordinary catchable Kirito errors at the call site.

| Message | Cause |
|---|---|
| `<who>() takes at least <N> positional argument(s) but <M> given` | `requireArgs(args, N, "who")` / `Args::require(N)` — too few positionals |
| `<who> expects a String, got '<T>'` / `<who> expects an Integer, got '<T>'` / `<who> expects <want>, got '<T>'` | an `argString`/`argInt`/`argStringOrBytes` accessor got the wrong kind, or a native module called `throwArgExpects(who, want, got)` |
| `<name>() got an unexpected keyword argument '<k>'` | a signatured native/`makeMethod` received a keyword it doesn't declare |
| `<name>() got multiple values for argument '<k>'` | the same parameter was passed positionally **and** by keyword |
| `slice indices must be Integer or None` / `slice step cannot be zero` | a custom `slice()` slot given non-Integer bounds / a zero step |
| `alias target '<x>' not registered` | `ModuleBuilder::alias("new", "x")` where `x` was never registered |
| `<fn> missing argument <N>` | `Args[N]` (the C++ positional accessor) reaching past the arguments actually passed |

### The `Value` API — typed reads

The `Value` wrapper's typed accessors throw a `KiritoError` when the underlying value is the wrong kind,
so a native that peeks-then-wraps fails loudly instead of reading garbage.

| Message | Cause | Fix |
|---|---|---|
| `<who> expected <Type>, got '<actual>'` | `arg.asInt("who")` / `.asString(...)` / `.asDict()` … on a value of another kind | Peek first (`arg.isInt()`, `arg.isDict()`) before the typed read, or accept the type mismatch as the error |
| `unhashable type '<T>'` | using a non-hashable `Value` as a Dict key / Set element / `.hash()` target from C++ | Only hash hashable kinds |
| `uninitialised Value (no VM)` | calling a method on a default-constructed `Value{}` (no bound VM) | Construct values as `Value(vm, …)`; never operate on a `Value{}` |
| `empty PinnedHandle (no VM)` | `value()` or `vm()` of a `PinnedHandle` that holds nothing: default-constructed, `reset()` or moved from | Check `pinned()` first |
| `<who>: expected a scope (global(), newScope or newModuleScope), got '<T>'` | `evalIn(src, scope)` or `newScope(parent)` given a handle of another kind (`who` is `evalIn` or `newScope`) | Pass `vm.global()` or a handle that `newScope` / `newModuleScope` returned |
| `Dict has no key '<k>'` / `List index <i> out of range for length <n>` / `String index <i> out of range for length <n>` / `pop from empty list` | `Dict::at(k)` (every overload, as Kirito's `d[k]`), `List::at(i)`, `String::at(i)`, `List::pop()` (the C++ throwing accessors) with nothing there | Check with `.contains(k)` / `.size()` first |
| `<operation>: the Value belongs to another KiritoVM` | a `Value` of one VM combined with a `Value` of another: an operator, `equals`, `contains`, `setAttr`, `call({...})`, `Value(vm, value)`, or a `List` / `Dict` / `Set` constructor, insertion or lookup (`operation` names it, e.g. `Value::operator+`, `Dict::set`) | Keep each VM's values to that VM; move data between VMs as plain C++ data or `dumpfmt` bytes |
| `AuxRoots: slot <i> is out of range for <N> slots` | `roots[i]` of an `AuxRoots<N>` with `i >= N` | Declare as many slots as you index |
| `<operation>: the Handle is empty or stale` | a C++ API call that stores or passes on a `Handle` given a `Handle{}` or one whose object was collected: `List::push` / `List::set`, `Dict::set`, `Set::add`, `Value::setAttr`, a `List` / `Dict` / `Set` constructor, `Value::call({...})`, `registerGlobal`, `registerClass`, `ModuleBuilder::value` (`operation` names it) | Root the handle across every allocation until it is stored ([the rooting rule](cpp-api.html#the-rooting-rule)); never store `Handle{}` |
| `popAuxRoots: no auxiliary root region is registered` / `popAuxRootsTo: mark <m> is above the <n> registered auxiliary root regions` | `vm.popAuxRoots()` with nothing pushed, or `vm.popAuxRootsTo(mark)` with a mark above `vm.auxRootMark()` | Pop only what you pushed; take the mark with `auxRootMark()` |
| `NativeFunction '<name>': the C++ callable is empty` | a `NativeFunction` built from an empty (default-constructed or moved-from) `std::function` | Pass a callable |
| `NativeFunction '<name>': parameter '<p>' is declared twice` | a signature (`std::vector<NativeParam>`) that names a parameter twice | Give each parameter its own name |
| `setGcThreshold: the threshold must be from 1 to <max>, got <n>` | `vm.setGcThreshold(n)` (or the dispatcher's, for `n` other than 0) with `n` 0 or above `KiritoVM::maxGcThreshold()` (`SIZE_MAX / 8`) | Pass a count of allocations from 1 to the maximum |
| `setMaxCallDepth: the limit must be at least 1, got 0` / `setMaxStackBytes: the limit must be at least 1, got 0` | `vm.setMaxCallDepth(0)` or `vm.setMaxStackBytes(0)`: a limit of 0 would refuse every call (the dispatcher's `setMaxCallDepth(0)` means the default instead) | Pass a positive limit |
| `module '<name>': its registered factory returned a value of type '<T>', not a module` / `module '<name>': its registered factory returned an empty or stale Handle` | importing a module whose `registerModule` factory returned something other than a `ModuleValue` | Return `vm.alloc(std::make_unique<ModuleValue>(name))` filled with members, or use `install<T>()` |
| `utf8Encode: U+<hex> is not a Unicode scalar value (above U+10FFFF or a surrogate)` | `utf8Encode(cp, out)` given a code point with no UTF-8 form; also `upper()` / `lower()` of a String of zlib's or gzip's String form, the only Strings whose bytes are not checked | Pass a scalar value (0 to 0x10FFFF, without 0xD800 to 0xDFFF) |
| `'utf-8' codec can't decode the bytes of a new String at byte <n>: invalid UTF-8 byte sequence` | `vm.makeString(bytes)`, `Value(vm, text)`, `String(vm, text)`, a string in a `List` / `Dict` / `Set` initializer or a `call({...})`, or a `StrVal` allocated directly, given bytes that are not UTF-8; `<n>` is the first byte that starts no character. Nothing is allocated | Pass UTF-8; keep other bytes in a `Bytes` |

### The shared limits behind the guards

The resource and depth guards in the sections above surface identically to a C++ embedder. Two facts
worth knowing when you embed:

- **One 256 MiB ceiling.** The repetition/padding cap (`kMaxRepeat`, also bounding `String.replace`/
  `join` output), the inflate/zip-bomb cap (`kMaxInflateOut`), the network `recvall` cap
  (`kMaxRecvAll`), the in-memory `BytesIO` buffer, and the external-process output capture
  (`kMaxCapture`, for `sys.shell`/`createprocess`) all share the same 256 MiB bound — a single number to
  reason about for untrusted input.
- **Depth guards shrink under sanitizers.** The parser, VM call-depth, equality, and serde depth limits
  are lower under an ASan/TSan build (`KIRITO_SANITIZER_BUILD`), because instrumented native frames are
  larger. So a deeply-nested input that runs under `release` may hit a guard under `asan` — expected,
  not a regression.
- **`serialize`/`dump` `loads` is a trust boundary.** Deserializing rebuilds arbitrary **registered**
  classes and runs their `_setstate_` — like Python's `pickle`, it is **not safe on hostile bytes**.
  The format is bounds-checked against OOM/overflow, but only ever `loads()` data you produced or trust.

## The native boundary — how a C++ exception becomes catchable

The per-`Proto` interpreter loop (`bytecode_vm.hpp`) wraps native calls in a three-arm handler.
Order matters: `KiritoError` **is-a** `KiritoThrow`, so it is caught first.

| What crosses the boundary | Caught by | Catchable in Kirito? | What the user sees |
|---|---|---|---|
| A native/stdlib `KiritoError` (the normal diagnostic) | `catch (KiritoError&)` | Yes — routed to the innermost `try`; the value is the message as a **Kirito String** | `e.what()`, e.g. `List index 7 out of range for length 3` |
| A Kirito `throw <value>` | `catch (KiritoThrow&)` | Yes — routed on the live value, so a **typed** `catch T as e` can match by class chain | the thrown value itself |
| Any *other* C++ `std::exception` (an escaped `std::bad_alloc`, `std::out_of_range`, …) | `catch (const std::exception&)` | Yes, as a **Kirito String** = `e.what()` — by a bare `catch` or `catch String` | raw `e.what()`, e.g. `std::bad_alloc`, `stoi` |
| An engine subtype (`TensorError`/`RegexError`/`DeflateError`/`ProcError`) | Re-wrapped as a `KiritoError` in the stdlib glue *before* the boundary | Yes — behaves like the first row | the engine's `.what()`, sometimes prefixed (`invalid regex: …`, `zlib: …`) |

## Standard C++ exceptions

Each is ultimately caught by the boundary `catch (const std::exception&)` (→ a catchable Kirito
String) unless re-wrapped as a `KiritoError` sooner.

| Exception (`.what()`) | Cause | Fix |
|---|---|---|
| **std::bad_alloc** `std::bad_alloc` | An allocation the resource guards didn't bound exhausts memory (huge native structure, deep native recursion) | Reduce the size; rely on the guarded paths (`range`/repetition/`Tensor too large` caps) |
| **std::length_error** | A container grown past its implementation max | Cap the size before building; use the guarded builders |
| **std::out_of_range** `stoi` / `basic_string::at` | `stoi`/`stod`/`.at()` overflow inside a native that didn't wrap it. The standard library's own number parsing reports the messages of the tables above instead | Pass in-range input |
| **std::system_error** | The OS refuses to create a thread/lock (resource limit) in `parallel`/`proc_compat` | Lower the concurrency/worker count; retry under less load |
| **std::filesystem_error** `filesystem error: <op>: <path>` | A `path`/`io` op fails at the OS layer in a way not pre-checked (permission, race) | Check permissions/existence; use `existok`/`missingok` |
| **std::bad_variant_access** | An internal `std::variant` accessed on the wrong alternative | internal invariant — not user-triggerable |

## Top-level CLI handling & exit codes

From `main.cpp`. The `parallel` dispatcher stringifies worker `std::exception`s into data first, so
cross-VM errors arrive on the main VM as values, not live throws.

| Scenario | Output | Exit code |
|---|---|---|
| Uncaught `KiritoError` escapes | The call-chain traceback, then `<file>:<line>:<col>: error: <what()>` to stderr (`<file>` prefers the imported module) | `1` |
| Uncaught `std::exception` escapes | `<file>: error: <what()>` to stderr (deliberately avoids `std::terminate`) | `1` |
| Uncaught Kirito `throw <value>` reaches the top | The call-chain traceback, then `<file>:<line>:<col>: error: uncaught exception: <value>` | `1` |
| The same errors inside the **REPL** | `error: <what()> (line <L>:<C>)` / `error: <what()>`; the loop continues | REPL always `0` on exit |
| CLI usage problem | `ki: unknown option '<arg>'` / `ki: --lib needs a directory` (also for an empty one) / `ki: --gc-threshold needs a positive number, got '<text>'` / `ki: KIRITO_GC_THRESHOLD needs a positive number, got '<text>'` / `ki: --gc-threshold is at most <max>, got '<text>'` / `ki: KIRITO_GC_THRESHOLD is at most <max>, got '<text>'` / `ki: KIRITO_HASH_SEED needs a decimal or 0x hex number from 0 to 18446744073709551615, got '<text>'` | `2` |
| An argument for the script is not UTF-8 | `ki: 'utf-8' codec can't decode command-line argument <n> at byte <b>: invalid UTF-8 byte sequence` | `2` |
| Script file cannot be opened, or is a directory | `ki: cannot open '<file>': it is a directory` / `ki: cannot open '<file>': <reason>` (the system's reason, e.g. `No such file or directory`) | `1` |
| Data still buffered at the end of the program, or at `sys.exit`, cannot be written | `error: write failed: <path>: <reason>` to stderr | `1` |
| Successful run | — | `0` |

