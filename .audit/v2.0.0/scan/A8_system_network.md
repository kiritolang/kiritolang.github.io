# Test review: io, path, sys, time, net, crypto/TLS

Interpreter: the 2.0.0 release `ki` (TLS on), run under a 2 GB memory cap. No external network: every server here runs inside
the test on 127.0.0.1, has a timeout on every socket, and ends on `/quit` or after 10 s.
New files are under `new/tests/scripts/`. Generators for the expected values are under `new/generators/`.

Passing new goldens. Each was run plain, with `--no-inline` and with `--gc-threshold 1`; all pass in all three modes,
each in well under 1 s:
time_format_matches_glibc, time_make_carries_and_limits, crypto_known_answers, crypto_and_tls_without_openssl_say_so,
http_redirect_rfc3986_examples, http_client_error_paths, socket_error_paths_on_loopback, io_file_and_bytesio_edge_cases,
sys_process_failure_messages, plus a fixed copy of http_client_protocol.

Bug goldens. They **fail now**; each `.expected` holds the correct behaviour:
native_methods_reject_surplus_arguments, path_and_sys_inputs_are_checked, multipart_field_name_crlf_error_names_field,
http_head_after_303_stays_head, http_response_header_with_non_string_keys, http_redirect_absolute_location_dot_segments.

## (a) Bugs, worst first

1. **Response.header() reads a non-String Dict key as a String (type confusion, UB).** `r.headers` is an ordinary
   mutable Dict, but `header()` does `static_cast<const StrVal&>` on every key (stdlib_net.hpp, ResponseVal::getAttr
   "header").
   Reproducer: `r = net.get(local); r.headers[3.5] = "f"; r.headers[123456789012] = "x"; r.header("missing")`.
   In the release build this throws `std::bad_alloc`, because a garbage length is read as a string size.
   Expected: keys that are not Strings never match, so the call returns None.
   Fix: `if (deref(k).kind() != ValueKind::String) continue;`.
   Golden: http_response_header_with_non_string_keys.

2. **Methods of built-in objects silently ignore surplus positional arguments.** `makeMethod`'s positional fast path
   (native.hpp:206) never compares `pos.size()` with `params.size()`. Keyword arguments are checked, and module
   functions are checked too (`time.time(1)` throws).
   Worst case: `b = io.BytesIO("abc\ndef"); b.truncate(2)` truncates at the cursor (0), so the buffer is emptied and
   no error is raised. Also `b.readline(5)`, `f.read(1, 2)`, `t.format("%Y", 1)` and `"a".upper(1)` are accepted.
   Fix: in makeMethod, throw `<name>() takes at most N argument(s)` when `pos.size() > params.size()`, with an
   explicit opt-out for the few variadic methods.
   This is cross-cutting (core), not only my area. Golden: native_methods_reject_surplus_arguments.

3. **net.getaddrinfo does not range-check the port, and labels raw-socket entries as "stream".**
   - `getaddrinfo("127.0.0.1", 70000)` answers for port 4464.
   - `getaddrinfo("127.0.0.1", -1)` fails with "Servname not supported" instead of "port out of range".
   - Without a type filter, Linux returns STREAM, DGRAM and RAW entries, and `typeName()` maps RAW to "stream". The
     result is `[stream, dgram, stream]`.

   Fix: validate 0–65535 as the Socket methods do, and drop entries whose socktype is neither SOCK_STREAM nor
   SOCK_DGRAM. Golden: path_and_sys_inputs_are_checked.

4. **path.chmod masks the mode to 12 bits.** `static_cast<unsigned>(mode) & 0xFFF` means `chmod(p, -1)` sets 07777
   (setuid + setgid + sticky) and returns True, and `chmod(p, 0o10600)` sets 0600.
   Fix: throw when the mode is outside 0..0o7777. The docs need a line for this.

5. **A HEAD request that receives a 303 continues as a GET.** performRequest switches any 303 to GET, so `net.head()`
   downloads and returns the body.
   RFC 9110 15.4.4 allows "GET or HEAD", and requests keeps HEAD.
   Fix: `r.status == 303 && method != "HEAD"`. The docs sentence on 303 should say the same.
   Golden: http_head_after_303_stays_head.

6. **Some Bool parameters accept any value by truthiness.** `sys.createprocess/shell(binary = "no")` returns Bytes,
   because `args.opt(4).truthy()` is used. `Socket.setblocking(1)` is accepted. Both are documented as Bool.
   Fix: use `asBool`.

7. **sys.unsetenv ignores failure.** `unsetenv("A=B")` and `unsetenv("")` return None and do nothing: the POSIX call
   returns EINVAL, which is ignored. `setenv` throws for the same names.
   Fix: check the return value and throw `unsetenv failed for '<name>'`.

8. **A CR/LF in a multipart field name is reported as one in the filename.** The message is built as
   `"..." + parameter(field, "field name") + "..." + parameter(filename, "filename")`. C++ does not fix the order in
   which the two calls run, and GCC runs the filename check first; the filename defaults to the field name.
   Fix: compute the two parameters in separate statements. Golden: multipart_field_name_crlf_error_names_field.

9. **path.join lets a NUL through,** although the module docs say "A path that contains a NUL character throws".
   join builds its result from the raw strings and never checks them.
   Fix: add `requireNoNulPath`, or narrow the docs.

10. **An absolute or network-path redirect Location keeps its dot segments.** For example, `Location:
    //host/x/../y` requests `/x/../y`. RFC 3986 5.2.2 applies remove_dot_segments to these references too, and
    `resolveUrl` returns them unchanged.
    The other 38 RFC 5.4 examples are resolved correctly (http_redirect_rfc3986_examples).
    Golden: http_redirect_absolute_location_dot_segments.

Smaller issues, with no golden:
- Diagnostics without the "where" that CLAUDE.md asks for: `path.getsize/remove/rename/mkdir` errors print only the
  OS text (for example "getsize: No such file or directory"), without the path.
- Diagnostics without the "why": `io.open` reports "could not open file 'p'" without a reason. `strptime` uses one
  message, "text does not match format", for every kind of failure.
- Misleading messages:
  - `sendto`/`connect` with an IPv6 literal on an inet socket says "could not resolve host '::1'".
  - starttls on an unconnected socket complains about server_hostname.
  - A chunk size of 20 hex digits says "closed before the last chunk".
  - Assigning a read-only native attribute (`s.family = …`) says "type 'Socket' has no attribute 'family'".
- Inconsistencies:
  - `Socket.cipher()` on a closed socket returns None, although the docs say every operation on a closed socket throws.
  - `BytesIO.read(None)` reads everything, while `File.read(None)` throws.
  - `BytesIO(Bytes)` is refused, while `BytesIO.write(Bytes)` is accepted.
- The naming rule (lowercase, no underscores) is broken by `s.is_tls`, the x509 keys `not_before`/`not_after`, and
  the keywords `exist_ok`, `missing_ok` and `server_hostname`. Renaming them is the maintainer's decision.
- Not a bug: after `seek` plus a write in mode "a", `tell()` reports the position from before the flush (1 instead of
  4). Python does the same; after `flush()` it is 4.

## (b) Wrong or useless existing assertions

- `http_client_protocol.ki`: `attempt()` returns the bare word "throws", so three checks ("bad chunk", "space",
  "method") would pass for any error. The fixed copy prints the message (up to the first quote), and the expected
  file now names the reason. The copy is in new/.
- `spec_crypto.ki` and `unit_crypto.ki`: AES-GCM, RSA and ECDSA are tested only by round trips and wrong-key checks.
  A wrong ciphertext format, IV handling or OAEP hash in both directions would pass. Added `crypto_known_answers.ki`:
  - GCM spec test cases 1, 2, 4, 6 (60-byte IV), 10 and 16.
  - RSA PKCS#1 v1.5 signatures that must byte-equal Python's.
  - Python-made ECDSA signatures and an RSA-OAEP ciphertext that must verify / decrypt here; a SHA-1 OAEP ciphertext
    must be refused.
  - x509 fields as `openssl x509` prints them.
- No golden read the text "process timed out", nor "failed to change directory/start". Added
  `sys_process_failure_messages.ki`.
- Time format goldens record Kirito's own output. I checked `time_format_directives.expected` against glibc (Python
  `time.strftime`); it matches. `time_format_matches_glibc.ki` extends this to 548 differential lines.
- `verify_net.ki:99` passes on the misleading "has no attribute" message (see (a), smaller issues). The outcome is
  right; the message is not.
- The arity and keyword checks in r4_io, r7_io_sys and r8_io_sys catch arity errors on purpose; I found nothing
  wrong there.

## (c) Public functions: success / failure / edges

| Area | Success | Failure | Edges |
|---|---|---|---|
| io.print/eprint/write/input/read, stream= | checked | checked | checked (bad keywords, wrong-direction streams, duck streams) → io_file_and_bytesio_edge_cases |
| io.open + modes | checked | weak (message has no reason) | gap → io_file_and_bytesio_edge_cases (every refused mode, directory, NUL, "") |
| File read/readline/readlines/iter | checked | checked | gap → new (after EOF, read(0), read(-1), read(None), CR kept) |
| File write/writelines | checked | checked | gap → new (lazy iterable, write stream, mixed list, Bytes) |
| File seek/tell | checked | weak → new (whence 3, negative, Float/Bool) | gap → new (past end, append mode, r+) |
| File close/flush, closed-file errors | checked | checked → new (all 9 operations) | write errors: file_write_error_is_reported (Linux /dev/full) |
| BytesIO | checked | checked | checked + new (seek clamp, 2**63-1 seek, gap fill, truncate extend). truncate(n): bug 2 |
| path join/dirname/basename/splitext | checked | weak (join NUL: bug 9) | checked (compared with Python os.path by hand) |
| path exists/isfile/isdir/getsize/listdir/walk | checked | weak (messages lack the path) | listdir/walk of a file give [] (documented only for a missing dir) |
| path mkdir/remove/rmtree/rename | checked | checked | weak: "", trailing "/", non-empty dir checked only in my probes |
| path.chmod | checked | gap → bug 4 (mode range) | – |
| sys getenv/setenv/unsetenv/environ | checked | weak → bug 7 | checked (NUL, "=", empty value, child sees it) |
| sys.exit | checked (spec_exit_writes_files) | checked | codes 256, -1, 2**32+2, INT64_MIN, non-Integer verified in probe |
| sys createprocess/shell | checked | gap → sys_process_failure_messages | binary: bug 6. 256 MiB cap: proc_output_cap |
| time clocks, sleep | checked | checked | NaN/inf/1e9+1 |
| time.make/datetime/DateTime arithmetic | checked | checked | gap → time_make_carries_and_limits (Python model, 2**31, 2**32, ±9999, seeded random) |
| DateTime.format | weak (self-recorded) | checked | gap → time_format_matches_glibc (548 lines vs glibc) |
| time.strptime | checked | checked (one generic message) | checked (leap days, widths, trailing text, %%) |
| net HTTP verbs/request/options | checked | checked → http_client_error_paths | checked (None option, typos, CR/LF, ports, IPv6) |
| HTTP framing/encodings | checked | gap → new (Content-Length variants, chunk errors, corrupt gzip/deflate) | new: gzip in chunks, raw deflate, two interim responses, 204 |
| Redirects | checked | – | gap → http_redirect_rfc3986_examples; HEAD+303 bug 5; dot segments bug 10 |
| Cookies (Set-Cookie attributes, Session scope) | checked | – | new: Max-Age 0/-1/abc, old Expires format, Secure, nameless |
| Response | checked | gap → new (field/index errors, raiseforstatus texts) | header() with foreign keys: bug 1 |
| Socket methods | checked | gap → socket_error_paths_on_loopback (14 OS failure paths) | checked (closed/detached, reuse after a refused connect) |
| getaddrinfo/gethostbyname/gethostname | weak | gap → new (unknown service) | bug 3 |
| starttls/is_tls/cipher | needs TLS server | partly → new (UDP, no hostname, no-OpenSSL message) | see (d) |
| URL helpers quote/unquote/urlencode/parseqs/urlsplit | checked | checked | checked (urlsplit_url_inside_query etc.) |
| crypto aes*/rsa*/ec*/x509parse | weak (round trips only) | checked | gap → crypto_known_answers. No-OpenSSL refusals → crypto_and_tls_without_openssl_say_so |

## (d) Left untested, and why

- **Need a TLS server**, which Kirito cannot be (starttls is client-only): the SSL_read/SSL_write failures,
  "TLS handshake (with h) failed", "TLS certificate verification failed (for h)", "the TLS connection was cut",
  "HTTPS recv timed out", the HTTPS size limit, `detach` on a TLS socket, "starttls: already using TLS", and
  `cipher()` with TLS active. They need a Python/`openssl s_server` harness (tests/*.py) or a C++ test with an
  in-process OpenSSL server.
- **Windows only:** the CR stripping on stdin, CreatePipe, "failed to change directory to … (error N)", setenv ""
  removing the variable, the socketpair loopback-TCP variant, and the Windows root-certificate store.
  sys_process_failure_messages is POSIX-only as written (see its header). socket_error_paths_on_loopback is written
  to hold on Windows but was checked only on Linux.
- **Only in a build without OpenSSL:** the "requires building with KIRITO_ENABLE_TLS" messages.
  crypto_and_tls_without_openssl_say_so checks them, but they are exercised only in asan-notls.
- **Resource exhaustion or internal library failure,** not reachable from a valid program: socket() failed,
  socketpair failed, setblocking/getsockopt failed, pipe/fork/poll failed, SSL_CTX_new failed, the PEM write
  failures, and the OpenSSL init/aad/final/tag/set-tag steps of aes* and rsa* (`… init`, `rsa oaep setup`).
- **DNS** ("could not resolve host", gethostbyname / bind / sendto "cannot resolve"): any unresolvable name sends a
  query to the resolver, which counts as external network. Only the NUL-in-host refusal is tested.
- **Dead code, so the UNREACHABLE label is right:** "open expected 1 or 2 arguments" (the signature rejects the call
  first), IoStream's default "stream is not writable/readable" (all three stream classes override them), and
  proc_compat "empty argument list".
- **256 MiB caps** of recvall, BytesIO and the HTTP response: too much memory for a test under the 2 GB limit.
- **Not done:** `Transfer-Encoding: gzip, chunked` (gzip as a transfer coding, not Content-Encoding). Reading the
  source, only chunked is undone, while the docs say the transfer's gzip is too. Unverified.
