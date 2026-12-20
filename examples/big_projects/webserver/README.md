# Web server — an HTTP/1.1 server and tiny web framework in pure Kirito

A complete (if compact) HTTP server and a small Sinatra/Flask-style routing framework, written
entirely in Kirito (`.ki`), plus a Python harness that drives it over the network. Like the
[sqldb](../sqldb) example it doubles as a **stress test for the interpreter**: every request
round-trips through Kirito's lexer/parser/evaluator, classes, string handling, the `net` sockets,
and the `json` module — so bugs and rough edges surface quickly.

## Layout

```
lib/http.ki        buffered connection Reader, request parsing, the Response builder
lib/framework.ki   App: method+path routing (with :name params), middleware, static files
lib/app.ki         the demo application — create(static_dir) returns a configured App
server.ki          entry point: bind/listen/accept loop, dispatch, Connection: close
static/about.html  a static file to serve
test_client.py     Python harness: launches the server, tests it over HTTP
test_concurrent.py Python harness: many clients at once
test_webserver.ki  tests of the library without a server (matched against test_webserver.expected)
```

## What it does

- **Routing** by method + path, with `:name` path parameters (`/hello/:name`) and query strings
  (`?loud=1`), exposed to handlers as `req.params` and `req.query`.
- **Responses**: `Response().text(...)`, `.html(...)`, `.json(value, status)`, custom headers.
- **Middleware** run before every handler (the demo logs each request to stderr).
- **Static files** under a URL prefix, with content-type by extension and path-traversal refused.
- **Robust errors**: a missing route is `404`, a wrong method `405`, a malformed request or a bad JSON
  body `400`, and any handler exception becomes a `500`. A connection that fails (a reset, or a client
  silent for 30 seconds) ends only itself: the worker logs it to stderr and takes the next one.

The server is **concurrent**: a stateless pool of connection-worker VMs (via the `parallel` module)
serves many clients at once, each worker owning its own read-only `App` (the same `parallel`
foundation as the sqldb server, without the shared-state owner, since handlers share nothing).

## Running

```sh
cmake --preset release && cmake --build build-release --target ki    # build the interpreter first

# run the harness (launches and stops the server itself)
python3 examples/big_projects/webserver/test_client.py --ki "$PWD/build-release/ki"
python3 examples/big_projects/webserver/test_concurrent.py --ki "$PWD/build-release/ki"   # many clients

# or run it by hand and browse to http://127.0.0.1:8080/
ki --lib examples/big_projects/webserver/lib \
   examples/big_projects/webserver/server.ki 127.0.0.1 8080 \
   examples/big_projects/webserver/static
```

Demo routes: `GET /`, `GET /hello/:name[?loud=1]`, `GET /api/time`, `GET /api/add?a=&b=`,
`POST /echo` (echoes a JSON body), and `GET /static/...`. `GET /__shutdown__` stops the server.

## Three details worth copying

- **Decode complete messages, not chunks.** A `recv` can end in the middle of a UTF-8 character, so the `Reader`
  buffers latin-1 text (one character per byte) and `parse_request` decodes the whole URL and body as UTF-8.
- **`Content-Length` is a byte count.** `len(s)` counts code points, so `http.ki` measures the UTF-8 length of
  the body instead (`byte_len`).
- **Handlers are named functions.** Only a single-`return` `Function(x): return ...` can be written inside a
  call; a function with an indented body has to be bound to a name first and then registered.

## Known limitations

- One request per connection (`Connection: close`); no keep-alive, chunked encoding, or HTTPS.
- A request body must be UTF-8 text; a binary upload is answered with `400`.
- The worker pool is fixed-size (`parallel.cpucount()` workers); there is no per-request thread.
