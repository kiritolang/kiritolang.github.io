# Kirito documentation

Hand-authored Markdown in `pages/`, rendered by `build_docs.py` (stock Python 3, no dependencies)
into a single-page app in `site/`: one `index.html` shell plus a `data.js` carrying every rendered
page and a symbol index, loaded with `<script src>` so it runs straight from disk (`file://`, no
server). Documentation lives in these Markdown files — it is **not** scraped from source-code
comments, so the codebase stays uncluttered.

The site (dark theme) gives you:

- **Symbol cross-links** — every documented method/attribute/function/class/module is auto-anchored,
  and every inline `code` mention of one becomes a link to its definition, resolved by context
  (`xs.append` → `List.append`); a genuinely ambiguous bare name links into the search box instead.
- **A search box** (press <kbd>/</kbd>) that matches symbols first — by name, qualified name, or
  signature — and falls back to a full-text scan of the pages when a query has no symbol hits.
- **A persistent left nav + an on-this-page outline**; navigating swaps only the content area, so the
  nav keeps its scroll position. Old per-page URLs (`stdlib.html`) still resolve via redirect stubs.

## Build

```
python3 docs/build_docs.py     # writes docs/site/{index.html, data.js, *.html stubs}
```

Open `docs/site/index.html` in a browser (works straight from disk — no server needed).

## Extending the docs

Drop a new `NN-title.md` file in `pages/`. It appears in the sidebar automatically, ordered by its
numeric prefix; the first line (`# Title`) becomes its sidebar label and page title. The renderer
supports headings, lists, tables, blockquotes, links, inline `code`/**bold**/*italic*, and fenced
code blocks (use ` ```kirito ` for Kirito syntax highlighting).

Every ` ```kirito ` block is a test: it must run without an error.
`tools/scripts/test_docs_examples.py --ki PATH` runs them all, each block as its own program, all of them in one
fresh temporary working directory. Put `<!--norun (reason)-->` on the line before a block that cannot run on its
own. A block creates every file it reads: a reader may run any block alone.

Write the output of a line as `io.print(x)  # => VALUE`, on the `io.print` line itself: the runner checks that
the line prints exactly VALUE. A note may follow in parentheses after two or more spaces
(`# => 2  (floor division)`); without the parentheses it would be read as part of the value. A line that runs
several times, or a value that spans lines, is written with ` / ` between the outputs (`# => 0 / 1 / 2`). A
`# =>` anywhere else (on a line of its own, after a call that prints) fails the run, because nothing could check
it. A plain `# comment` is prose and is not checked, so use it for anything that is not the exact output (random
values, rounded floats).

## Pages

- **Introduction / Getting Started** — overview, install, command line, build.
- **C++ API** — embedding Kirito in a C++ program and extending it.
- **Language Guide / Recipes** — syntax-and-semantics reference and task-oriented snippets.
- **Built-in Functions / Types / Standard Library / Exceptions** — every built-in function, type, module,
  method, and error.
- **Packages & kpm** — installing, versioning, and publishing packages.
- **Course** — a hands-on lesson path: 16 core lessons (editor setup → capstone), 6 bonus lessons for
  specialized libraries (regex, CLI programs, tabular data, linear algebra, tensors/autograd, concurrency),
  and a performance reference.
