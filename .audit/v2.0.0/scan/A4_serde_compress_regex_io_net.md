# a-io: audit of serialize, dump, json, hash, zlib/gzip, regex, io, path, sys, time, crypto, net

Every finding was reproduced with $S/bin/ki-release or ki-asan (17:37 builds) and, where a test is named, again with
build-bin/ki-release (17:45, which contains commit 65842d4). Line numbers: working tree at 17:54. Tests (complete .ki + .expected)
are in tests/; all of them FAIL on build-bin/ki-release today. The expected outputs are what the fix should give: no fixed
binary exists, so they have never been seen passing. Extra reproducers are in t/.

## HIGH

**IO-1 Out-of-bounds read in the regex parser** regex_engine.hpp:390. `regex.compile("[a-\\")` (pattern `[a-\`) -> ASan
heap-buffer-overflow in Parser::next from parseClass; release reads whatever follows. Cause: after the `\` of a range end, next() is
called without an end check. Fix: before line 390 `if (pos_ >= s_.size()) throw RegexError("trailing backslash in character class");`
Test regex_class_range_ends_in_backslash.

**IO-2 json.stringify crashes when a key's `_str_` changes the container** stdlib_json.hpp:292,303,333,351. `d.clear()` in `_str_` ->
SIGSEGV in release (null `*d.find(k)`); clearing an outer List + GC -> use-after-free. Cause: keys() is a snapshot, find() is not
checked, and nested containers are unrooted. Fix: root the container being written, and (a) Dict: copy key+value pairs rooted before
writing, (b) List: index loop over the live, rooted List with a size check on each step. Test json_key_text_mutates_container.

**IO-3 serialize/dump: the same with `_getstate_`** stdlib_serde.hpp:195 (range-for over live `elems`: use-after-free), :202 (null
`*d.find`: SIGSEGV in release). :240 iterates live `inst->attrs`; I could not make that one fail. Fix: in visit() take a rooted snapshot
of the links of a container before recursing (also keeps objects whose address is used as identity alive).
Test serialize_getstate_mutates_container.

**IO-4 Process abort on connect with a descriptor >= 1024** net_compat.hpp:170-177. 1100 open files, then `c.settimeout(2); c.connect(...)`
(or any net.get: its timeout defaults to 10) -> `*** bit out of range 0 - FD_SETSIZE on fd_set ***: terminated`, rc 134. The default
`ulimit -n` here is 1048576. Without _FORTIFY_SOURCE it is a stack overwrite. Fix: poll() on POSIX, select() on Windows only.
Test socket_connect_with_many_open_files.

**IO-5 Members of a `_setstate_` state are not restored yet: silently wrong data** stdlib_serde.hpp passes 3a-4 (:721). Cart whose
`_setstate_` sums the `amount` of its Money members (Money has `_getstate_` too): total 30 -> 0 after loads(dumps(c)), in the same VM; a Set
of such members in the state has len 0. Cause: user statefuls are restored in id order, parents before children. copy.deepcopy gives the
same 0 (owner: a-kilib). Fix: replace passes 3a, 3b, 3c and 4 by one post-order walk over links (explicit stack; skip nodes in progress, so
cycles stay as now): when a node finishes, wire it if it is a deferred container, or call its `_setstate_`. Test setstate_sees_restored_members.

**IO-6 The same for classes of a module loaded in a VM without the class** stdlib_serde.hpp:688. `bmod:Box` whose state is
`{Bytes("k"): 1, "items": 42}` loads with items 0; the same class defined in the main script loads 42. Cause: `userStateful` uses
findClass(exact) while every other pass uses findClassFuzzy, so the class counts as native and is restored before its Dict is filled.
Fix: findClassFuzzy (the walk of IO-5 removes the distinction altogether). Test setstate_of_module_class_sees_state.

**IO-7 Write errors are lost: silent data loss on a full disk** stdlib_io.hpp:134,200,224; stdlib_serialize.hpp:258; stdlib_dump.hpp:230;
stdlib_sys.hpp:198. On /dev/full `write`+`close`, `flush`, a `with` block, serialize.save and dump.save report nothing (only a write
beyond the buffer throws); sys.exit exits 0. flush() on a closed file is also silent, though the docs say operations on a closed file
throw. Fix: one FileVal::flushOrThrow / closeOrThrow (requireOpen, then check fail() after flush/close; close itself stays idempotent);
save: `f.close(); if (f.fail()) throw`. exit(): report on stderr and exit 1. Test file_write_error_is_reported.

**IO-8 serialize.save destroys the existing file when the value cannot be serialized** stdlib_serialize.hpp:256-261. Cause: the file is
truncated before dumps runs; dump.save does it in the right order. Fix: compute the text first. Test serialize_save_failure_keeps_file.

## MED

**IO-9 The subprocess timeout is not enforced** proc_compat.hpp:333 (and :195). `sys.shell("sleep 6 & echo hi", timeout = 1)` returns after
6 s, without a timeout; `setsid sleep 5 & sleep 9` takes 5 s. The docs promise that the program and those it started are killed. Cause: the
timeout covers waitpid only, the joins of the reader threads are unbounded. Fix: poll() the two output pipes and the child against one
deadline in one loop; on expiry kill the group, close the pipes and throw. Windows has the same shape (untested). Also -1 and NaN
mean "no limit" silently: throw. Test subprocess_timeout_and_environment.

**IO-10 Children inherit the parent's files, sockets and other children's pipes** proc_compat.hpp:246, stdlib_net.hpp:98,612,1193, file
streams. `ls /proc/self/fd` in a child shows the script file, open files and a listening socket. With `parallel`, a worker's `cat` with input
took 1.0 s because another worker's `sleep 1` held its stdin pipe open (t/par1.ki). Fix: pipe2(O_CLOEXEC), SOCK_CLOEXEC, accept4; in the
child close_range(3, ~0U, CLOSE_RANGE_CLOEXEC) covers fstream files (with a loop where it does not exist). Same test.

**IO-11 Children run with SIGPIPE ignored** proc_compat.hpp:277. `sys.shell("(while :; do echo y; done) 2>/dev/null | head -n 1")` never
ends; in a normal shell it does. Fix: `::signal(SIGPIPE, SIG_DFL);` before execvp. Same test.

**IO-12 HEAD and 304 responses with `Content-Encoding: gzip` throw** stdlib_net.hpp:588 ("gzip: stream too short"). Fix: decode only if the
body is not empty. Test http_client_protocol (also covers IO-13 to IO-17, IO-19).

**IO-13 Interim responses are returned as the response** stdlib_net.hpp:549. `100 Continue` + `200` -> status 100 and the real response as
the body. Fix: parseRaw skips 1xx blocks other than 101.

**IO-14 URL without a path** stdlib_net.hpp:336. `net.get("http://h:80", {"params": {"a": 1}})` and `http://h:80?a=1` -> "invalid port in URL";
`http://h?u=/x` takes `h?u=` as the host. Fragments are sent to the server, and params are appended after the fragment. Fix: end the
authority at the first of `/?#`, drop the fragment, insert params before it.

**IO-15 Request injection** stdlib_net.hpp:996. The method is copied unchecked: `net.request("GET /x HTTP/1.1\r\nX-Inj: 1\r\nFoo:", u)`
sends the extra header. A space in the URL splits the request line. Fix: the method must be an RFC 9110 token; reject a space in parseUrl.
Likewise header names with a space or `:`, and `;` in cookie values, are accepted.

**IO-16 Cookies** (a) `headers = {"Cookie": ...}` is sent to another host after a redirect (:1034), though the docs say cookies are dropped:
erase `cookie` when dropCookies. (b) `s.cookies["mine"] = ...` is sent to every host per the docs, but after one request it is tied to that
host; cookies of a single call stay in the jar (:1093): store and tag only the cookies that the responses set. (c) A bare LF in a
Set-Cookie value reaches the Cookie header of the next hop as a new line, and makes every later Session request to that host throw: drop
such cookies when folding Set-Cookie. (d) `Max-Age=0` does not delete a cookie and `Secure` is ignored (undocumented; LOW).

**IO-17 Redirect targets are resolved wrongly** stdlib_net.hpp:455. `?page=2` from `/dir/page` requests `/dir/?page=2` (RFC 3986:
`/dir/page?page=2`); `../top` is sent as `/dir/../top`; `HTTP://h/x` becomes a relative path. Fix: RFC 3986 section 5.2.

**IO-18 Constant multipart boundary** stdlib_net.hpp:888. An uploaded file that contains it ends its part and adds form fields. Fix: 16 bytes
from randcompat::fillRandom, as hex, per request. Test http_multipart_boundary.

**IO-19 A malformed chunked body is accepted** stdlib_net.hpp:491. Chunk size `zz` ends the body as if it were complete; `-5` gives "".
(A body cut short is documented as returned; a malformed one is not.) Fix: throw unless the size is 1+ hex digits.

**IO-20 settimeout(0) does not remove an earlier limit** stdlib_net.hpp:297. `settimeout(0.2); settimeout(0)`: recv still times out. Values
below 1 us become "no limit"; inf and 1e30 overflow the cast and fail or are ignored; `{"timeout": -1}` waits forever. Fix: 0 sets a zero
timeval; round up to 1 us; reject NaN/inf/negative. Test socket_timeout_zero_removes_limit.

**IO-21 An encrypted PEM asks for a pass phrase on the terminal** stdlib_crypto.hpp:112,118,454. The program blocks; a hostile "certificate"
with `Proc-Type: 4,ENCRYPTED` does this to x509parse and rsaverify. Fix: pass a callback that returns 0 to all three PEM_read calls.
Test crypto_bad_input_never_prompts (with stdin detached the prompt does not block; run t/enck.ki on a terminal to see it wait).

**IO-22 ecverify throws "verify" for a malformed signature** stdlib_crypto.hpp:173. The docs: an invalid signature returns False. Fix: after
the key-type check, treat every result but 1 as False (clear the error queue). Same test.

**IO-23 urlsplit takes a URL in the query for the URL** stdlib_net.hpp:424. `/login?next=http://evil.com/x` -> scheme `/login?next=http`, host
`evil.com`: wrong for redirect checks. Fix: a scheme is `[A-Za-z][A-Za-z0-9+.-]*` directly before `://`. Test urlsplit_url_inside_query.

**IO-24 regex.compile hangs on a 40-character pattern** regex_engine.hpp:498. `(?:(?:(?:(?:){1000}){1000}){1000}){1000}`: 10^12 steps, as empty
bodies emit nothing and the size limit never triggers (3 levels of 200/1000/1000 take 0.7 s). Fix: in compileRepeat stop the copy loops when
a copy emits no instruction. Test regex_empty_repeat_compiles_fast.

**IO-25 64-bit integers cut to 32 bits in regex** stdlib_regex.hpp:64,342,377. `m.group(4294967296)` returns group 0; `count = 2**32 + 1`
replaces once. Fix: compare/clamp as int64. Also setsockopt values, listen and fromfd. Test regex_huge_integers_are_not_truncated.

## LOW

- IO-26 NUL cuts text at the OS boundary: setenv, getenv, unsetenv, connect, bind, sendto, gethostbyname, strptime, DateTime.format.
  `"127.0.0.1\0.evil"` connects to 127.0.0.1. createprocess and path already reject it. Test nul_in_os_strings_is_rejected (format not in it).
- IO-27 proc_compat.hpp:246: if a later pipe() fails, the earlier ones leak (4 of 5 free descriptors lost; t/leak2.ki with ulimit -n 64).
- IO-28 stdlib_io.hpp:424: a failed write to standard output is ignored; `ki x.ki > /dev/full` exits 0.
- IO-29 stdlib_net.hpp:571: header values keep tabs and trailing spaces, so `Content-Encoding: gzip ` returns compressed data undecoded.
- IO-30 stdlib_time.hpp:269: DateTime.format returns "" if the result exceeds 262,143 characters.
- IO-31 inflate ignores bytes after the stream and accepts incomplete/over-subscribed code sets that zlib rejects (deflate.hpp:202);
  2 of 1500 mutated gzip/zlib streams were accepted that way, with correct data.
- IO-32 json.stringify({1: "a", "1": "b"}) writes the key "1" twice, so one value is lost on reading.
- IO-33 stdlib_serde.hpp:405: the `earlyBuilt` fixpoint is quadratic: a hostile 43/89/189 KB blob takes 0.04/0.16/0.68 s.
- IO-34 A failed host name check ends in "no trusted CA found; set SSL_CERT_FILE", which is the wrong advice.
- IO-35 Docs. regex: "The match itself is the same" [as Python] is false for repeated bodies that can be empty: `(?:|\w)+` on "A1" matches
  [0, 2], Python [0, 0]. Nesting is limited to 999 groups, not 2000. IGNORECASE covers only what String.lower does (ASCII, Latin-1,
  Latin Extended-A), so not Cyrillic. findall/sub with `a.*b|a` is quadratic over the whole text (16,000 characters: 13 s), and the work
  limit applies per match. strptime's default year is 1900.

## Found, but already fixed by 65842d4 while I worked
time.make with a month above 14 or below -9 (re-checked on build-bin/ki-release: 0 of 3000 wrong, 931 before); reading an opened directory;
`%s` and `%Z` in the local zone. I did not re-run the directory case.

## Verified correct
- hash: md5, sha1, sha256, sha384, sha512, hmac, pbkdf2, adler32, crc32, crc64: 900 random inputs incl. block boundaries = Python.
- zlib, gzip, deflate output read by Python (900); inflate of 1500 Python streams, 65 % mutated, under ASan: no wrong data, no memory error.
- json: 2500 documents (half mutated) under ASan: same accept/reject and value as Python except the documented leniencies and `-.0`.
- regex: 6000 random pattern/text pairs, 7 operations each, = Python `re` except the empty-body repeats (IO-35); 60,000 random patterns
  under ASan (IO-1 pattern shape excluded): clean.
- path: dirname, basename, splitext (1500), join (1500) = posixpath. quote, unquote, urlencode, parseqs (800), urlsplit (1500 absolute) = urllib.
- time: 3000 random make() and every field = Python datetime.
- crypto: AES-GCM 400 cases = Python cryptography, every altered tag rejected; RSA and EC signatures (4 digests) verified by openssl; OAEP
  decrypted by openssl; x509parse serial, subject and dates = openssl.
- TLS on 127.0.0.1: untrusted CA and wrong host name rejected, IP and DNS names accepted, stalled peer times out, 3 MB body intact.
- dump/serialize: 8 seeds of 11,500 mutated blobs each under ASan (2282 to 2363 accepted per seed, the rest rejected), plus 690 with --gc-threshold 1:
  no memory error. Nesting of 7990 works in the main VM and in a worker; 15,980 throws. 4000 mutated HTTP responses under ASan: clean.
- No descriptor leak in createprocess (ok, missing, bad cwd, timeout) or HTTP (ok, decode error, refused).
- Linear time: deflate, gunzip of many members, json, dump, serialize, quote, sha512, crc64, BytesIO, File.

## Not covered
Windows and 32-bit code (read only); dump of strings over 4 GiB (the u32 length would be cut: SUSPECTED, not run); IPv6 and UDP; the
descriptor leak check of a failed TLS handshake; --no-inline comparison; TSan; macOS.

## Deviation to know about
My HTTP fuzzer mutated a redirect that pointed at 127.0.0.1, and the client followed some of the damaged hosts. This caused DNS lookups of
about 30 garbage names and a few TCP connection attempts outside the machine (for example 17.0.0.1 and 12.1). Those listed all failed
to connect, so no request was sent to them; my output was cut at 1500 characters, so I cannot show the complete list. The script
(t/hf.py) now blocks such hosts.
