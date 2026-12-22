# Coverage cross-check (plan part C2)

Input: `never-executed.txt` from `tools/scripts/coverage.sh` (gcov over the `script_`/`error_` CTest suites):
1225 entries, 94.8% of 23452 lines run. The list holds three kinds of entries, told apart here from the
`.gcov` files of that run:

- 582 lines no instantiation executed (gcov `#####` on the summary line);
- 487 entries of a template instantiation that did not run a line another instantiation ran (the same
  line is listed once per instantiation);
- 156 gcov artifacts: exception-only cleanup blocks (`=====`) and lambda openers whose bodies ran.

A large part of the never-executed lines were run by the goldens all along: `sys.exit` ends with `std::_Exit`,
which skips libgcov's `atexit` dump, so every line that only a program ending in `sys.exit` ran (the whole TLS
client in `spec_net_tls`, `sys.exit` itself) was listed. Fixed in this change: the `coverage` preset defines
`KIRITO_GCOV_DUMP` and `sys.exit` calls `__gcov_dump()` before `_Exit`. The child side of a fork (before
`exec`) can never be recorded and stays listed.

Statuses: `test NAME` (a golden or error case that executes it, new or extended in this change unless said),
`unreachable: reason`, `C++ API only`, `platform: ...`, `reachable but impractical` (a test would need minutes or
gigabytes), `artifact` (see above). Line ranges with an instantiation in parentheses refer to that instantiation
only. A second measurement after these tests, with the counter fix, ran 22884 of 23457 lines (97.6%); the 573 left
are the rows here that are not `test`. A third measurement on the final 2.0.0 code (after the test review, the C++ API work, the UTF-8 and zlib
changes; 2026-12-22) ran 23401 of 23997 lines (97.5%). Of the 596 lines not run, 41 were changed after the second
measurement; their rows are marked `(2026-12-22)` in the file sections (two got new goldens); the rest are rows
already recorded here.

## src/kirito/stdlib_net.hpp

| lines | what | status |
|---|---|---|
| 61-69 | tlsSendAll (HTTPS request and Socket.send over TLS) | test spec_net_tls (case 7 adds Socket.send over TLS; the HTTPS cases already ran it but sys.exit hid the counters) |
| 66 | SSL_write failure | unreachable: the peer would have to fail the write mid-record; not provokable deterministically (OS/TLS-level failure) |
| 70-72 | tlsRead | test spec_net_tls (sys.exit hid the counters; see the coverage.sh fix) |
| 121 | socket() failed | test net_socket_fails_when_descriptors_run_out (builds without a sanitizer: under descriptor exhaustion UBSan misreports an invalid vptr) |
| 141-144 | SocketVal::tlsRecv (Socket.recv over TLS) | test spec_net_tls (case 7) |
| 148-157 | SocketVal::tlsRecvAll, close alert and cut stream | test spec_net_tls (cases 7, 8) |
| 154 | recvall over TLS exceeds 256 MiB | unreachable in a test: needs a 256 MiB TLS stream (bounded-resource guard) |
| 158,305,428,447,471,521,906,1056,1080 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 223-224 | formatAddr: getnameinfo fails | unreachable: getnameinfo with NI_NUMERICHOST and NI_NUMERICSERV on an address the kernel or getaddrinfo produced does not fail |
| 403 | https URL [v6]:port | test net_text_forms_and_refused_socket_options |
| 714 | TLS body cut without close alert | test spec_net_tls (case 5; sys.exit hid the counters) |
| 874-913 | tlsClientHandshake (all branches but the SSL_CTX_new failure) | test spec_net_tls (cases 1-6; sys.exit hid the counters) |
| 879 | SSL_CTX_new failed | unreachable: OpenSSL allocation failure |
| 903 | handshake failure with verify result OK and an OpenSSL error | test spec_net_tls (evaluated on every failed handshake; the body, a failure with verify result OK such as a peer that aborts the handshake, is not provoked deterministically) |
| 907-910 | verify result not OK after a successful SSL_connect | unreachable: with SSL_VERIFY_PEER a failed verification already fails SSL_connect (defensive second check) |
| 919-922 | TlsSession | test spec_net_tls (sys.exit hid the counters) |
| 927-949 | tlsExchange incl. timeout and close-alert detection | test spec_net_tls (cases 1, 4, 5; sys.exit hid the counters) |
| 937 | HTTPS response over 256 MiB | unreachable in a test: needs a 256 MiB response (bounded-resource guard) |
| 988 | Response.children (GC trace) | test net_text_forms_and_refused_socket_options (allocation churn while a Response is live) |
| 989 | str(Response) | test net_text_forms_and_refused_socket_options |
| 1025-1026 | Session.children, str(Session) | test net_text_forms_and_refused_socket_options |
| 1109 | files entry [non-String name, content] | test net_text_forms_and_refused_socket_options |
| 1391-1392 | Session.request | test net_text_forms_and_refused_socket_options |
| 1447 | bind: could not resolve host | test net_text_forms_and_refused_socket_options |
| 1513 | settimeout failed | test net_text_forms_and_refused_socket_options (fromfd on a descriptor that is not a socket) |
| 1529 | sendto: could not resolve host | test net_text_forms_and_refused_socket_options |
| 1607 | getsockopt failed | test net_text_forms_and_refused_socket_options (TCP option on a UDP socket) |
| 1617 | setnodelay (boolean setter) failed | test net_text_forms_and_refused_socket_options |
| 1630 | setblocking failed | unreachable: fcntl(F_GETFL/F_SETFL) does not fail on an open descriptor, and a closed socket is rejected before (fdOrThrow) |
| 1677-1680 | Socket.starttls success | test spec_net_tls (cases 6-8) |
| 1764,1771,1776,1783,1801,1827,1871 | opener line of a lambda whose body ran | artifact: the body is executed (its lines are counted); gcov puts the lambda's unused function-pointer thunk on this line |
| 1788 | socketpair failed | reachable only under descriptor exhaustion; covered in kind by net_socket_fails_when_descriptors_run_out (socket), not tested separately |
| 1853-1854 | getaddrinfo result Dict | artifact: executed by labx_net/verify_net/spec_net_primitives (only the exception-cleanup block of this multi-line initializer is attributed to these lines) |
| (2026-12-22) | SSL_write timeout and failure on send | unreachable: the peer would have to stall or fail mid-record; not provokable deterministically (OS/TLS-level) |

## src/kirito/stdlib_tensor.hpp

| lines | what | status |
|---|---|---|
| 175 | str of the grad-mode flag (tensor._grad) | test tensor_complex_operations_and_empty_reductions |
| 472-474 | mean of a whole Complex tensor, and of an empty one | test tensor_complex_operations_and_empty_reductions |
| 550 | mathForward after the switch | unreachable: the switch covers every MathOp |
| 567 | gradient of sign | test tensor_complex_operations_and_empty_reductions |
| 586 | mathDeriv after the switch | unreachable: the switch covers every MathOp |
| 774 | tensordot axes pair whose element is neither Integer nor List | test tensor_complex_operations_and_empty_reductions |
| 775,918 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 868-875 (Complex instantiation) | basicIndex<Complex> | test tensor_complex_operations_and_empty_reductions |
| 973 | cmp default | unreachable: called only with the six comparison operators |
| 1155-1159 | concatenate with a Complex part | test tensor_complex_operations_and_empty_reductions |
| 1201-1224 (Complex instantiation) | repeatAlong<Complex> | test tensor_complex_operations_and_empty_reductions |
| 1226-1243 (Complex instantiation) | tileAlong<Complex> | test tensor_complex_operations_and_empty_reductions |
| 1701 | Complex tensor / tensor | test tensor_complex_operations_and_empty_reductions |
| 1746-1748 | Complex basic indexing (row and scalar) | test tensor_complex_operations_and_empty_reductions |
| 1762-1766 | Complex tensor indexed by a mask | test tensor_complex_operations_and_empty_reductions |
| 1914,2403,2449,2465,2532,2556,2572,2680,2687 | opener line of a lambda whose body ran | artifact: the body is executed (its lines are counted); gcov puts the lambda's unused function-pointer thunk on this line |
| 2011-2013 | dot with a Complex operand | test tensor_complex_operations_and_empty_reductions |
| 2328-2336 | static table of the unary math methods | artifact: the table is built on the first math method (line 2337 is counted); these lines carry only the initializer list's cleanup blocks |
| 2344 | Tensor unknown attribute | test core_rare_paths_of_natives_and_classes |
| 2352 | str of nograd() | test tensor_complex_operations_and_empty_reductions |
| 2368 | nograd() unknown attribute | test core_rare_paths_of_natives_and_classes |
| 2459-2460,2483-2484 | full/eye with requiresgrad (Float accepted, Complex refused) | test tensor_complex_operations_and_empty_reductions |
| 2550 | tensordot axes neither Integer nor List | test tensor_complex_operations_and_empty_reductions |

## src/kirito/runtime.hpp

| lines | what | status |
|---|---|---|
| 241,253,281,284,705 | numeric comparison/arithmetic switch defaults | unreachable: applyBinaryOp answers ==, != and in/not in before numericBinary; every other BinOp has a case |
| 309,330 | Integer/Float unary operator other than - | unreachable: UnOp is {Neg, Not} and applyUnaryOp answers `not` itself |
| 457 | Slice unknown attribute | test core_rare_paths_of_natives_and_classes |
| 1310,1380,2862-2867,2988,3009,3020,3182,3457,4527 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 1704 | ljust/rjust/center result too large (multi-byte fill) | test core_rare_paths_of_natives_and_classes |
| 1922 | native _init_ | test core_rare_paths_of_natives_and_classes |
| 2013,2030 | _bool_/_hash_ without an active VM | C++ API only: an instance outliving every VM (embedding) |
| 2033 | _hash_ missing in InstanceValue::hash | unreachable: InstanceValue::hashable() is false without _hash_, and callers check it first |
| 2126 | _call_ that is not a Kirito function, with keyword arguments | test core_rare_paths_of_natives_and_classes |
| 2458-2460 (attributed lambda of a parameter default) | a user throw from a parameter default | test errors_raised_by_truth_tests_and_parameter_defaults |
| 2862-2867 | error attribution while a frozen module is imported | C++ API only: the frozen modules shipped with ki do not fail at import; a frozen module an embedder registers could |
| 3020 (two instantiations) | sortedKeys lambda closing brace | artifact: the exception cleanup of the returned vector (exception-only block) |
| 3049-3050 | inspect of a class with a base | test core_rare_paths_of_natives_and_classes |
| 3468-3475 | range equals a List | C++ API only: kiEquals answers range==List (rangeEqualsList) and ValueKind::Array is reported by no object |
| 3619-3621,3626-3628 | filter truthy, str, equals, eager iterate | test builtin_objects_truth_text_identity_and_eager_iteration |
| 3666-3668,3675-3677 | zip truthy, str, equals, eager iterate | test builtin_objects_truth_text_identity_and_eager_iteration |
| 3719-3721,3726-3728 | enumerate truthy, str, equals, eager iterate | test builtin_objects_truth_text_identity_and_eager_iteration |
| 3749-3750,3755-3757 | iter() object str, equals, eager iterate | test builtin_objects_truth_text_identity_and_eager_iteration |
| 3834,4252,4314 | opener line of a lambda whose body ran | artifact: the body is executed (its lines are counted); gcov puts the lambda's unused function-pointer thunk on this line |
| 4194 | sum: non-number after a native numeric | test core_rare_paths_of_natives_and_classes |
| 4527 | uncaught value whose _str_ fails | test source_forms_and_their_diagnostics |
| (2026-12-22) | lambda closer of the padding repeat helper | artifact |
| (2026-12-22) | registerModule factory returning a stale Handle or a non-module | C++ API only (test_api_native) |

## src/kirito/tensor.hpp

| lines | what | status |
|---|---|---|
| 181-185 (Complex instantiations) | mapUnary for negate and conj of a Complex tensor | test tensor_complex_operations_and_empty_reductions |
| 189-214 (Complex instantiations) | elementwise add/sub/mul/div/broadcastTo of Complex tensors, broadcast and same shape | test tensor_complex_operations_and_empty_reductions |
| 199-214 (double, logical op) | broadcast path of logicaland/logicalor/logicalxor | test tensor_complex_operations_and_empty_reductions |
| 219-223,236 (Complex instantiations) | div, negate of Complex tensors | test tensor_complex_operations_and_empty_reductions |
| 233 | scalarOp after the switch | unreachable: op is always one of + - * / |
| 259-263 (Complex instantiation) | batched matmul with broadcasting, Complex | test tensor_complex_operations_and_empty_reductions |
| 275-278 (Complex instantiation) | dot<Complex> | test tensor_complex_operations_and_empty_reductions |
| 329-355 (Complex, prod lambda) | reduceAxis of a Complex tensor (prod along an axis) | test tensor_complex_operations_and_empty_reductions |
| 338 (ptp max, Complex mean) | empty-axis reduction without an identity throws | test tensor_complex_operations_and_empty_reductions |
| 338 (sum, prod, all/any, sumTo instantiations) | empty-axis throw where an identity is passed | unreachable: those callers always pass an identity, so `!identity` is false |
| 338 (ptp min lambda) | empty-axis throw of the min half of ptp | unreachable: the max half over the same axis throws first |
| 493 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 498-517,521-523 (Complex instantiations) | sliceAxis/flip of a Complex tensor | test tensor_complex_operations_and_empty_reductions |
| 528-555 (Complex instantiation) | concatenate<Complex> | test tensor_complex_operations_and_empty_reductions |
| 559-575 (Complex instantiation) | takeAxis0<Complex> | test tensor_complex_operations_and_empty_reductions |

## src/kirito/stdlib_int.hpp

| lines | what | status |
|---|---|---|
| 74,87,192,197,219,274,370,424,596 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 454 | OS random source unavailable | unreachable: getrandom/BCryptGenRandom do not fail on a working system (see rand_compat) |
| 572-578 | ModBig arithmetic (AKS ring for n beyond 64 bits) | reachable but impractical: isprimeaks of a value past 2^64 that survives steps 1-4 needs r > 4225 and minutes of polynomial arithmetic; the same template code (aksPolyMul, aksCongruenceHolds) runs with ModU64 in the AKS goldens |
| 583-596,600-618 (ModBig instantiations) | aksPolyMul<ModBig>, aksCongruenceHolds<ModBig> | reachable but impractical: as above |
| 637-641 | isprime beyond 64 bits: even value, trial division to a factor | test int_isprime_above_64_bits_by_trial_division |
| 643 | isprime beyond 64 bits reports a prime | reachable but impractical: a prime above 2^64 needs about 2^31 BigInt trial divisions (the documented O(sqrt n) cost) |
| 644 | end of isPrimeExact | artifact: the closing line of the block of line 643 |
| 670-672 | isprimeaks with the ModBig ring | reachable but impractical: as for 572-578 |
| 849-850 | BigIntVal::binary == and != | unreachable: applyBinaryOp answers ==/!= through kiEquals |
| 855,857 | BigIntVal::binary default (in/not in) | unreachable: in/not in go through contains |
| 862 | BigInt unary other than - | unreachable: UnOp is {Neg, Not}; applyUnaryOp answers `not` |
| 938 | BigInt._setstate_ on an established BigInt | test core_rare_paths_of_natives_and_classes |
| 943 | BigInt unknown attribute | test core_rare_paths_of_natives_and_classes |
| 975,1050,1057,1065 | opener line of a lambda whose body ran | artifact: the body is executed (its lines are counted); gcov puts the lambda's unused function-pointer thunk on this line |

## src/kirito/native.hpp

| lines | what | status |
|---|---|---|
| 95,197 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 162 | ~NativeModule | artifact: base-class destructor variant (modules are destroyed as their concrete type) |
| 173-174 (RegexCache, TensorGradFlag, NoGradContext) | kind/typeName of internal native types | test native_types_default_truth_text_and_identity |
| 175 | NativeClass::truthy default | test native_types_default_truth_text_and_identity |
| 175 (instantiations not overriding truthy) | NativeClass::truthy for Socket, Session, Regex, Match, RegexCache, TensorGradFlag, NoGradContext, Lock, Event, Semaphore, Barrier, Queue, Task, Random, DateTime, Matrix, ComplexMatrix, BitsType, StdStream, BytesIO, File, Response | test native_types_default_truth_text_and_identity (Response: net_text_forms_and_refused_socket_options) |
| 175 (Bits, BigInt, Bytes, Tensor, Complex) | NativeClass::truthy where the type overrides truthy | unreachable: the override is always called (dead template instantiation) |
| 176-177 (Socket, Lock, Event, Semaphore, Barrier, Queue, Task, RegexCache, Random) | NativeClass::str default "<Type>" | test native_types_default_truth_text_and_identity |
| 176-177 (Regex, Match, Bits, BitsType, BigInt, DateTime, Bytes, Session, Response, NoGradContext, TensorGradFlag, Tensor, ComplexMatrix, Complex, Matrix, StdStream, BytesIO) | NativeClass::str where the type overrides str | unreachable: the override is always called (dead template instantiation) |
| 179 (Response, Barrier, Semaphore, Event, Lock, Task, RegexCache, Regex, Socket, Session, NoGradContext, TensorGradFlag) | NativeClass::equals (identity) | test native_types_default_truth_text_and_identity |
| 179 (BitsType, Bits, BigInt, DateTime, Bytes, Tensor, ComplexMatrix, Complex, Matrix) | NativeClass::equals where the type overrides equals | unreachable: the override is always called (dead template instantiation) |

## src/kirito/stdlib_io.hpp

| lines | what | status |
|---|---|---|
| 49 | ~IoStream | artifact: base-class destructor variant |
| 50-52 | IoStream base streamWrite/streamRead/streamReadLine | unreachable: FileVal, BytesIO and StdStream, the only IoStreams, override all three |
| 124-137 | read(n) of a file that cannot seek | test io_stdin_and_file_streams_read_eagerly (a pipe as /dev/stdin of a child) |
| 150,487 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 183-190 | FileVal eager iterate | test io_stdin_and_file_streams_read_eagerly (writelines of a file) |
| 311 | BytesIO() default constructor | unreachable: BytesIO's signature default ("") always fills the argument, so the factory never sees an empty list |
| 461-473 | stdin read(n) | test io_stdin_and_file_streams_read_eagerly |
| 492-497,501 | stdin lazy line iterator | test io_stdin_and_file_streams_read_eagerly |
| 507-511 | stdin eager iterate | test io_stdin_and_file_streams_read_eagerly (writelines of io.stdin) |
| 640,701 | opener line of a lambda whose body ran | artifact: the body is executed (its lines are counted); gcov puts the lambda's unused function-pointer thunk on this line |
| (2026-12-22) | File.readbytes | test file_readbytes_reads_raw_bytes_in_either_mode |
| (2026-12-22) | File::streamReadBytes (the virtual override) | unreachable: no Kirito path calls streamReadBytes on a File; File.readbytes reads directly, and io.stdin rebound to a File dispatches to the File method |
| (2026-12-22) | IoStream::streamReadBytes default "stream is not readable" | unreachable: every concrete stream overrides it; an output stream refuses earlier with "a write stream is not readable" (test file_readbytes_reads_raw_bytes_in_either_mode) |

## src/kirito/stdlib_serde.hpp

| lines | what | status |
|---|---|---|
| 87 | closureCapture: scope chain ends without the global scope | unreachable: every Kirito scope chain ends at the global environment (returned at line 81) |
| 113-114 | a function without source text | C++ API only: functions compiled from an AST without source (embedding). A function defined in an f-string does keep its source (test serialize_class_initializer_dependencies): the message and the exceptions page are stale, see decisions |
| 136-137 | a class without source text | C++ API only: a class compiled without source (embedding) |
| 175 | opener line of a lambda whose body ran | artifact: the body is executed (its lines are counted); gcov puts the lambda's unused function-pointer thunk on this line |
| 373 | allocShell of a class node not built yet | test serialize_class_initializer_dependencies (fresh VM, tier-2 build) |
| 496 | eager frontier through a List | test serialize_class_initializer_dependencies |
| 525-532,618-619 | tier-2 build of classes whose helpers name each other | test serialize_class_initializer_dependencies |
| 540-546 | bindEagerHelpers | test serialize_class_initializer_dependencies (fresh VM) |
| 602-603 | class variable holding an instance of a class not built yet | test serialize_class_initializer_dependencies (fresh VM) |
| 620-622 | cyclic class-definition dependency | test serialize_class_initializer_dependencies (edited blob) |
| (2026-12-22) | a graph of more than 2^32 - 2 values | reachable but impractical (gigabytes) |
| (2026-12-22) | a stored source that is not a function literal | test deserialized_function_source_must_be_a_function_literal |

## src/kirito/parser.hpp

| lines | what | status |
|---|---|---|
| 206 | switch with no case and no default | unreachable: the lexer emits an Indent only before a real token, and the body loop accepts only case/default there, so a switch body always has one |
| 532 | a second comparison through `not in` | test source_forms_and_their_diagnostics |
| 718 | postfix loop: final else break | unreachable: the loop breaks at line 635 unless the token is (, [ or ., and those three have their own branches |
| 897-903 | inline-body assert | test core_rare_paths_of_natives_and_classes |
| 964-965 | expected an expression | test source_forms_and_their_diagnostics |
| 1041-1042 | parse error inside an f-string field, re-anchored | test source_forms_and_their_diagnostics |
| 1041-1042 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 1044 | f-string field with two statements | test source_forms_and_their_diagnostics |
| 1285 | captureSource trailing-whitespace trim | unreachable: contentEnd ends the text at the end of the last real token, which never ends in whitespace (defensive) |

## src/kirito/stdlib_complex.hpp

| lines | what | status |
|---|---|---|
| 75 | Complex equals a non-number | test core_rare_paths_of_natives_and_classes |
| 147-148 | ComplexVal::binary == and != | unreachable: applyBinaryOp answers ==/!= through kiEquals |
| 156 | Complex unary other than - | unreachable: UnOp is {Neg, Not}; applyUnaryOp answers `not` |
| 288 | ComplexMatrix product past the element cap | test matrix_product_past_the_element_cap |
| 326-327 | TensorError in a ComplexMatrix operator | test matrix_product_past_the_element_cap |
| 326-327 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 523 | Complex unknown attribute | test core_rare_paths_of_natives_and_classes |
| 610,620 | opener line of a lambda whose body ran | artifact: the body is executed (its lines are counted); gcov puts the lambda's unused function-pointer thunk on this line |

## src/kirito/stdlib_crypto.hpp

| lines | what | status |
|---|---|---|
| 81 | unknown hash name | test unit_crypto (section added) |
| 101,107 | PEM write of a generated key fails | unreachable: OpenSSL writing a freshly generated key to a memory BIO does not fail (allocation failure only) |
| 129-131 | key type name of a family other than RSA/EC | test unit_crypto (Ed25519 key of RFC 8410) |
| 155,158,161,171 | DigestSign/DigestVerify init or sign fails | unreachable: the key is parsed and its family checked first, and the digest is one of four OpenSSL always has; only an OpenSSL internal failure remains |
| 182,186 | RSA-OAEP context setup fails | unreachable: the key is a parsed RSA key (checked before); OpenSSL internal failure only |
| 229,275,323,341,355,371,385,401,418,432,450 | opener line of a lambda whose body ran | artifact: the body is executed (its lines are counted); gcov puts the lambda's unused function-pointer thunk on this line |
| 247,250,254,258,263 | AES-GCM encrypt step fails | unreachable: key and iv lengths are validated before; OpenSSL internal failure only |
| 297,300,304,309 | AES-GCM decrypt step fails (before the tag check) | unreachable: key, iv and tag lengths are validated before; OpenSSL internal failure only |

## src/kirito/bytecode_vm.hpp

| lines | what | status |
|---|---|---|
| 37-41 | for-loop cursor object: kind, typeName, truthy, str, equals | unreachable: internal object on the VM stack, never exposed to user code |
| 139 | AssignVar into an enclosing slot that did not cross to a worker | unreachable: a closure that assigns an enclosing function's variable is rejected by the resolver (no write-through closures); only LoadVar can meet a missing slot |
| 149-151,153 | AssignName (name-based rebind) | test core_rare_paths_of_natives_and_classes (a function in a parameter default rebinds a module variable) |
| 152 | AssignName: name not defined | unreachable: the resolver rejects a name bound nowhere, and a lexically bound name lives in an environment of the chain |
| 593-596 | unknown opcode | unreachable: VM invariant (the compiler emits only known opcodes; a loaded blob carries source, not bytecode) |
| 600 | ip ran off the end of a Proto | unreachable: every Proto ends in Return (compiler invariant) |
| 666-668 (located lambdas #4-#6) | an error raised while a jump tests truth (if not / and / or) | test errors_raised_by_truth_tests_and_parameter_defaults |

## src/kirito/analyzer.hpp

| lines | what | status |
|---|---|---|
| 272 | a discarded call of a function annotated only `-> None` is not a warning | test cli_import_paths_hash_seed_and_warnings |
| 329-332 | warning: variable used in its own initializer | test cli_import_paths_hash_seed_and_warnings |
| 418 | analyzer's action for a name inside a target list | test assignment_targets_in_a_value_list_everywhere |
| 418 | opener line of a lambda whose body ran | artifact: the body is executed (its lines are counted); gcov puts the lambda's unused function-pointer thunk on this line |
| 542 | warning: duplicate constant key in a dict literal | test cli_import_paths_hash_seed_and_warnings |
| 587 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |

## src/kirito/stdlib_bits.hpp

| lines | what | status |
|---|---|---|
| 272 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 325 | Bits compared with a fractional Float equal to its floor | test core_rare_paths_of_natives_and_classes |
| 603-604 | BitsVal::binary == and != | unreachable: applyBinaryOp answers ==/!= through kiEquals before any native binary() |
| 623 | BitsVal::binary default (in/not in) | unreachable: in/not in go through contains |
| 636 | Bits unary other than - | unreachable: UnOp is {Neg, Not}; applyUnaryOp answers `not` |
| 790 | opener line of a lambda whose body ran | artifact: the body is executed (its lines are counted); gcov puts the lambda's unused function-pointer thunk on this line |
| (2026-12-22) | BitsType::callKw without keywords | C++ API only: a Kirito call without keywords reaches call() directly |

## src/kirito/collections.hpp

| lines | what | status |
|---|---|---|
| 84,348,564 | gcMarkAllCards of List, Dict, Set | unreachable: nothing calls gcMarkAllCards (dead interface method; see decisions) |
| 109-115 | ListVal::equals on two Lists | C++ API only: Kirito `==` compares two Lists in kiEquals; only Object::equals from C++ (or another container's equals) gets here |
| 188 (EntryIndex::find from drop) | drop finds no entry | unreachable: drop removes an entry the caller just located (invariant) |
| 302,308,504 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 331-342 | DictVal::equals on two Dicts | C++ API only: Kirito `==` compares two Dicts in kiEquals |

## src/kirito/compiler.hpp

| lines | what | status |
|---|---|---|
| 92 | constant key of None | test source_forms_and_their_diagnostics (case None) |
| 113 | malformed constant format spec deferred to run time | test core_rare_paths_of_natives_and_classes |
| 113,582 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 687 | case label `...` cannot be folded | test source_forms_and_their_diagnostics |
| 1368 | break/continue outside a loop | unreachable: the parser rejects break/continue outside a loop first |

## src/kirito/stdlib_regex.hpp

| lines | what | status |
|---|---|---|
| 154-155 (runGuarded of the scanning functions) | complexity budget exceeded in findall/sub | test regex_findall_and_sub_stop_at_the_complexity_budget |
| 181 | end of a scanning helper (exception-only block) | artifact: exception cleanup (now also run by regex_findall_and_sub_stop_at_the_complexity_budget) |
| 181 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 228 | replacement escape of another character (\. \-) | test core_rare_paths_of_natives_and_classes |
| 436,472 | opener line of a lambda whose body ran | artifact: the body is executed (its lines are counted); gcov puts the lambda's unused function-pointer thunk on this line |

## src/kirito/tensor_kernels.hpp

| lines | what | status |
|---|---|---|
| 38-45 (Complex instantiations) | mapUnaryContig (negate), ewiseBinaryContig (div) for Complex | test tensor_complex_operations_and_empty_reductions |
| 69-75 (Complex, prod lambda) | reduceStrided of a Complex tensor | test tensor_complex_operations_and_empty_reductions |
| 73 (sum, prod, all/any, sumTo instantiations) | reduceStrided seeded on the first element | unreachable: these callers always pass an identity |
| 80-83 (Complex instantiation) | dotContig<Complex> | test tensor_complex_operations_and_empty_reductions |
| 116-126 (Complex instantiation) | gatherStrided<Complex> (take along axis 1) | test tensor_complex_operations_and_empty_reductions |

## src/kirito/value.hpp

| lines | what | status |
|---|---|---|
| 104-111 (instantiations) | toHandle lambda for nullptr_t, bool, double, Handle | C++ API only: as above |
| 106,108,109,111 | Anything::toHandle for Handle, double, bool, None | C++ API only: the variant constructor of Value/Dict initializers (only the int64 and string forms are used inside the interpreter) |
| 334 | Value without a VM | C++ API only: a default-constructed Value used by an embedder |
| 780 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 895 | Args::at past the arguments | unreachable: natives index only the arguments their signature guarantees (the signature check runs first) |
| (2026-12-22) | a Value of another KiritoVM | C++ API only (test_api_value) |

## main.cpp

| lines | what | status |
|---|---|---|
| 134-135 | REPL reports an error and goes on | test repl_reports_errors_and_goes_on |
| 134-138,328-331 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 136-138,328-331 | a std::exception (not a Kirito error) escaping the REPL or the script | reachable but impractical: only through memory exhaustion (std::bad_alloc from a native); not provoked by a test, for machine safety |
| 201 | --lib=DIR (joined form) | test cli_import_paths_hash_seed_and_warnings |
| (2026-12-22) | a KIRITO_*/HOME variable that cannot be read as text ends ki with code 2 | platform: Windows only (an unpaired surrogate in a UTF-16 value); on POSIX ki reads its own variables as bytes |

## src/kirito/ast.hpp

| lines | what | status |
|---|---|---|
| 41,66,227,250 | deleting destructors of ExprVisitor, Expr, StmtVisitor, Stmt | artifact: the base-class destructor variant of an abstract class; objects are always destroyed through their concrete type |
| 466-469,479 (walkAssignTarget, reference instantiations) | a tuple inside a target list, a non-target element | unreachable: the parser accepts no nested tuple target and rejects any other element as "invalid assignment target" |
| 470-478 (walkAssignTarget, reference instantiations: resolver, analyzer, capture scan, inliner) | starred, index and member targets inside a target list | test assignment_targets_in_a_value_list_everywhere |
| 470-472 (walkAssignTarget, top-level instantiations of resolver and analyzer) | a bare starred target | unreachable: the parser rejects `*x = ...` outside a target list ("invalid assignment target") |

## src/kirito/builtins.hpp

| lines | what | status |
|---|---|---|
| 32,168,431 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 233-237 | Ellipsis truthy, equals, hashable, hash | test builtin_objects_truth_text_identity_and_eager_iteration |
| 249 | Slice truthy | test builtin_objects_truth_text_identity_and_eager_iteration |
| 250-257 | SliceVal::equals | C++ API only: Kirito `==` compares two Slices in kiEquals itself; only Object::equals called from C++ (or a container's equals, itself C++-only) gets here |
| (2026-12-22) | utf8Encode of a value above U+10FFFF or a surrogate | C++ API only (test_api_helpers): every Kirito caller passes a scalar value already validated |

## src/kirito/lexer.hpp

| lines | what | status |
|---|---|---|
| 68 | UTF-8 byte order mark | test source_forms_and_their_diagnostics |
| 73-74 | CR and CRLF line ends | test source_forms_and_their_diagnostics |
| 80 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 465,469-470 | unexpected character (printable and raw byte) | test source_forms_and_their_diagnostics |

## src/kirito/proc_compat.hpp

| lines | what | status |
|---|---|---|
| 322-325,393-406 | child side of fork: close-on-exec sweep, setpgid, dup2, chdir, execvp, fail() | executed in the forked child, which execs or _exit(127)s before libgcov writes its counters, so gcov cannot record it; exercised by sys_proc, sys_proc_adversarial, subprocess_timeout_and_environment (a bad cwd and a missing program report the child's failure) |
| 327-329 | close-on-exec sweep without close_range | platform: Linux before 5.11 (close_range missing); this kernel has it |
| 443-444 | waiting for a child that closed its output, with a time limit | test sys_process_that_closes_its_output_before_exiting |
| 450 | exit status neither exited nor signalled | unreachable: waitpid without WUNTRACED/WCONTINUED reports only exit or signal |

## src/kirito/stdlib_random.hpp

| lines | what | status |
|---|---|---|
| 32,404 | OS random source unavailable | unreachable: see rand_compat (getrandom does not fail here) |
| 34 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 98 | Random argument is not a number | test core_rare_paths_of_natives_and_classes |
| 363,376,381,386,395 | opener line of a lambda whose body ran | artifact: the body is executed (its lines are counted); gcov puts the lambda's unused function-pointer thunk on this line |

## src/kirito/vm.hpp

| lines | what | status |
|---|---|---|
| 111-114 | builtinSlot: an embedder-added global | C++ API only: registerGlobal after the builtin index was built |
| 352 | setMaxCallDepth | C++ API only (the CLI does not expose it) |
| 372 | libPaths() | test: its caller dispatcher.hpp:744 forwards lib paths to workers (ran in the second measurement) |
| 515 | activeVM() | C++ API only: the null fallback when an instance has no owner VM (instances made by a VM always have one) |
| (2026-12-22) | setGcThreshold range check, the scope-kind check of evalIn, AuxRoots slot bound | C++ API only (test_api_vm, test_api_roots) |

## src/kirito/arena.hpp

| lines | what | status |
|---|---|---|
| 201 | freeSlot: a slot whose generation counter wrapped is retired | unreachable: needs 2^32 reuses of one arena slot (documented in the code) |
| 208 | dangling handle | unreachable: a VM invariant (every handle the VM hands out is live); a debug guard against use-after-free |
| 227 | KIRITO_HASH_SEED | test cli_import_paths_hash_seed_and_warnings |

## src/kirito/class_value.hpp

| lines | what | status |
|---|---|---|
| 49-51 | binOpMethod for in/not in | unreachable: in/not in dispatch through _contains_; binOpMethod is never asked for them |
| 82 | ClassValue::equals | test builtin_objects_truth_text_identity_and_eager_iteration |
| 197-199 | Super truthy, str, equals | test builtin_objects_truth_text_identity_and_eager_iteration |

## src/kirito/common.hpp

| lines | what | status |
|---|---|---|
| 79-80,85-86,88 | binOpSymbol for ==, !=, in, not in and the fall-through | unreachable: the symbol is only used by Object::binary's "does not support" error, which ==, != (kiEquals) and in/not in (contains) never reach; the switch is exhaustive |
| 158 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 259-260 | firstInvalidUtf8: 4-byte lead, stray or 0xF8+ lead byte | test bytes_decode_utf8_agrees_with_python |
| (2026-12-22) | closing brace of readUtf8Chars (four instantiations) | artifact: exception-only cleanup blocks; the bodies ran |

## src/kirito/object.hpp

| lines | what | status |
|---|---|---|
| 77,160 | ~LazyIterator, ~Object | artifact: base-class destructor variant of an abstract class |
| 195 | Object::hash default (unhashable) | unreachable: callers ask hashable() first and throw unhashableError themselves |
| 220-221 | Object::gcMarkCard/gcMarkAllCards defaults | unreachable: the card-aware write barrier is called only by List/Dict/Set, which override gcMarkCard; nothing calls gcMarkAllCards |

## src/kirito/regex_engine.hpp

| lines | what | status |
|---|---|---|
| 87,740 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 597 | assertHolds after the switch | unreachable: the switch covers every assertion kind |
| 722 | epsilon op in a thread list | unreachable: epsilon ops are followed when threads are added, never stored (invariant stated in the code) |

## src/kirito/stdlib_matrix.hpp

| lines | what | status |
|---|---|---|
| 111 | Matrix product past the element cap | test matrix_product_past_the_element_cap |
| 134-136 | TensorError in a Matrix operator | test matrix_product_past_the_element_cap (result past the 64M tensor cap) |
| 134-136 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |

## src/kirito/stdlib_time.hpp

| lines | what | status |
|---|---|---|
| 189 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 335 | setEpoch out of range | unreachable: gmtimeCompat rejects the same year range first (with the year in the message) |
| 445 | DateTime unknown attribute | test core_rare_paths_of_natives_and_classes |

## src/kirito/bytes.hpp

| lines | what | status |
|---|---|---|
| 64,170,364 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 292 | Bytes._setstate_ on an established Bytes | test core_rare_paths_of_natives_and_classes |

## src/kirito/cli_paths.hpp

| lines | what | status |
|---|---|---|
| 22-23 | KIRITO_PATH with empty entries | test cli_import_paths_hash_seed_and_warnings |
| 53-58 | package sub-directories of ~/.kirito/packages | test cli_import_paths_hash_seed_and_warnings |

## src/kirito/deflate.hpp

| lines | what | status |
|---|---|---|
| 94 | deflate input over 2 GiB | unreachable in a test: needs a 2 GiB input (bounded-resource guard) |
| 375 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |

## src/kirito/environment.hpp

| lines | what | status |
|---|---|---|
| 28-32 | EnvValue kind, typeName, truthy, str, equals | unreachable: an environment is internal (never a value a program can hold) |
| 51-54,154-161 | EnvValue::assignLocal, envAssign | test core_rare_paths_of_natives_and_classes (AssignName from a parameter default) |

## src/kirito/function.hpp

| lines | what | status |
|---|---|---|
| 64 | NativeFunction truthy | test builtin_objects_truth_text_identity_and_eager_iteration |
| 167-168 | KiFunction truthy, str | test builtin_objects_truth_text_identity_and_eager_iteration |
| (2026-12-22) | NativeFunction duplicate parameter; NativeFunction::callKw | C++ API only (test_api_native) |

## src/kirito/locals.hpp

| lines | what | status |
|---|---|---|
| 226,357,455 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 306,310-314,333-335,341-343 | free names inside a set literal, f-string, value list, starred target, try/catch/finally, switch | test serialize_function_captures_names_in_every_construct |

## src/kirito/net_compat.hpp

| lines | what | status |
|---|---|---|
| 81-82 | lastErrorIsWouldBlock | test spec_net_tls (case 4, a TLS read that times out; sys.exit hid the counters) |
| 202 | waitConnected: poll interrupted (EINTR), retried | unreachable deterministically: needs a signal during poll |

## src/kirito/rand_compat.hpp

| lines | what | status |
|---|---|---|
| 51-52 | getrandom fails (EINTR retry, ENOSYS) | platform: an interrupted or missing getrandom (Linux < 3.17); not provokable on this kernel |
| 67-80 | /dev/urandom fallback | platform: Unix without getrandom/getentropy, or Linux < 3.17 |

## src/kirito/stdlib_dump.hpp

| lines | what | status |
|---|---|---|
| 148,208-209 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |
| 208-209 | a std::exception other than a Kirito error while loading a dump | unreachable: decode bounds every allocation by the input size and reports with KiritoError (rethrown at line 205); only std::bad_alloc remains |
| (2026-12-22) | a length or count past 32 bits | reachable but impractical: needs a 4 GiB String or Bytes, or 2^32 elements |

## src/kirito/stdlib_json.hpp

| lines | what | status |
|---|---|---|
| 211-212 | number token with no digit | test core_rare_paths_of_natives_and_classes |
| 211-212 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |

## src/kirito/stdlib_path.hpp

| lines | what | status |
|---|---|---|
| 225,227-229 | fasttemp without /dev/shm | platform: Unix without /dev/shm (macOS, BSD) and Windows; Linux has it |
| 239,256,271,294 | opener line of a lambda whose body ran | artifact: the body is executed (its lines are counted); gcov puts the lambda's unused function-pointer thunk on this line |
| (2026-12-22) | closing brace of the locked block in tempDirectoryCandidates | artifact |

## src/kirito/stdlib_sys.hpp

| lines | what | status |
|---|---|---|
| 203-215 | sys.exit (code, None, message) | test spec_exit_writes_files, lost_output_fails_the_exit, cov_system (they ran it, but std::_Exit skipped libgcov's atexit dump; fixed: a coverage build now calls __gcov_dump first) |
| 236,253 | opener line of a lambda whose body ran | artifact: the body is executed (its lines are counted); gcov puts the lambda's unused function-pointer thunk on this line |

## src/kirito/dispatcher.hpp

| lines | what | status |
|---|---|---|
| 742-748,773,808-813 | lib paths, settings and errors forwarded to workers | test (ran in the second measurement, after `sys.exit` dumped its counters and the infra goldens landed) |
| 64 | `~Waitable` | artifact: virtual destructor |
| 134-135,217,247 | waits without a deadline | test parallel_spawn_finds_functions_in_every_construct |
| 398-407,434-436,450-453,475-476 | `findFunctionBySpan` through switch, conditional, slice and multi-value constructs | test parallel_spawn_finds_functions_in_every_construct |
| 520 | corrupt spawn arguments | unreachable: the arguments are serialized by the same process just before |
| 611-614 | worker thread cannot start | unreachable from a program: an OS refusal (`std::system_error`) that cannot be provoked safely |
| 681 | no OS randomness | unreachable from a program: the OS random source fails |
| 820-825 | a worker ends with a C++ exception that is neither a Kirito error nor a thrown value | reachable but impractical: memory exhaustion (`std::bad_alloc`) in a worker |

## src/kirito/exceptions.hpp

| lines | what | status |
|---|---|---|
| 46,62 | what() of ThrownValue and KiritoError | unreachable from a program: what() is the std::exception interface for C++ callers; the CLI prints message()/str() (C++ API only) |

## src/kirito/hashing.hpp

| lines | what | status |
|---|---|---|
| 306 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |

## src/kirito/module.hpp

| lines | what | status |
|---|---|---|
| 22 | Module truthy | test builtin_objects_truth_text_identity_and_eager_iteration |

## src/kirito/stdlib_gzip.hpp

| lines | what | status |
|---|---|---|
| 34 | closing brace or handler of an exception-only block (gcov `=====`) | artifact: exception-cleanup block; it runs only when an exception unwinds through after the local is built (a Kirito error thrown later in that function, otherwise only std::bad_alloc) |

## src/kirito/stdlib_hash.hpp

| lines | what | status |
|---|---|---|
| 53,66 | opener line of a lambda whose body ran | artifact: the body is executed (its lines are counted); gcov puts the lambda's unused function-pointer thunk on this line |

## src/kirito/stdlib_math.hpp

| lines | what | status |
|---|---|---|
| 265 | comb/perm result too large | test core_rare_paths_of_natives_and_classes |

## src/kirito/stdlib_parallel.hpp

| lines | what | status |
|---|---|---|
| 40-42 | a VM without a dispatcher | C++ API only (test_cpp_surface: a bare embedded VM) |
| 100-103 | `<op>: timed out`, unexpected wait result | unreachable: no caller passes these results (check_exception_docs ALLOWED) |
| 198,310,363,419,476 | missing member of Queue, Lock, Event, Semaphore, Barrier | test parallel_spawn_finds_functions_in_every_construct |
| 351,391 | Event.wait / Semaphore.acquire end in a shutdown | reachable only while the dispatcher shuts down, a race at program end |
| 506,527,536 | lambda openers | artifact: the bodies ran |
| 566 | spawn of a function without a source file | C++ API only: every function of a Kirito program has its file |

## src/kirito/stdlib_serialize.hpp

| lines | what | status |
|---|---|---|
| 44 | tagLetter after the switch | unreachable: the switch covers every serde tag |

## src/kirito/env_compat.hpp

| lines | what | status |
|---|---|---|
| (2026-12-22) | closing brace of the environment listing | artifact |
