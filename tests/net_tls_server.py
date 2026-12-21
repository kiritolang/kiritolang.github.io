#!/usr/bin/env python3
"""Minimal TLS/HTTPS server for spec_net_tls.ki. Serves a fixed `200 OK` (body "tls-ok") over TLS
using a cert/key pair passed on the command line, so the Kirito `net` client can drive a real HTTPS
handshake against a known endpoint. Bound to 127.0.0.1 only. Per-connection handshake/IO errors are
swallowed (so the TCP-readiness probe the test uses — a plain connect that never completes the TLS
handshake — doesn't take the server down).

With --modes it also serves, for tls_client_against_python_server.ki, one behaviour per extra port:
port+1 a TLS echo (the client sends "<n>\n" and n bytes, which come back), port+2 a STARTTLS greeting
(plaintext "220 ready", a command, "220 go", then TLS and "250 " + the next message), port+3 a peer that
closes at once, port+4 one that answers the ClientHello with plaintext, port+5 one that says nothing for
3 s, and port+6 the HTTPS server presenting the second certificate.

With --portfile PATH and port 0, every listener takes a port the system chooses (a guessed port can be in
use, and the ephemeral range hands ports out to client sockets), and once all of them listen the ports
are written to PATH, main port first, separated by spaces: the client waits for the file, not a port.

    Usage:  python3 net_tls_server.py <port> <certfile> <keyfile> [--modes <certfile2> <keyfile2>]
                                      [--portfile <path>]
"""
import gzip
import os
import socket
import ssl
import sys
import threading
import time

LIFETIME = 900


def handle(conn, ctx):
    try:
        tls = ctx.wrap_socket(conn, server_side=True)
    except (ssl.SSLError, OSError):
        try:
            conn.close()
        except OSError:
            pass
        return
    try:
        data = b""
        while b"\r\n\r\n" not in data:
            chunk = tls.recv(4096)
            if not chunk:
                break
            data += chunk
        # /hang: complete the handshake and read the request, then never reply — the client's SSL_read
        # must hit its recv timeout and fail loud, not silently accept a short/empty body (regression for
        # the TLS read loop swallowing SO_RCVTIMEO as a clean EOF).
        target = (data.split(b" ", 2) + [b""])[1]
        if target == b"/hang":
            time.sleep(20)
            return
        if data.startswith(b"PING"):
            tls.sendall(b"ECHO:" + data.split(b"\r\n\r\n")[0])
            tls.unwrap()
            return
        if target == b"/chunked":
            body = b"chunked-over-tls-body-0123456789"
            chunks = b"".join(b"%x\r\n" % len(body[i:i + 7]) + body[i:i + 7] + b"\r\n" for i in range(0, len(body), 7))
            tls.sendall(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n" + chunks + b"0\r\n\r\n")
            return
        if target in (b"/gzip", b"/large"):
            if target == b"/gzip":
                body, extra = gzip.compress(b"Z" * 4000 + b"the quick brown fox"), b"Content-Encoding: gzip\r\n"
            else:
                body, extra = bytes(65 + i % 26 for i in range(512 * 1024)), b""
            tls.sendall(b"HTTP/1.1 200 OK\r\n" + extra + b"Content-Length: " + str(len(body)).encode() +
                        b"\r\nConnection: close\r\n\r\n" + body)
            return
        # A body that only the end of the connection delimits: with and without the TLS close alert.
        # Without it nobody can tell the end of the body from a cut connection.
        if target in (b"/closed", b"/cut"):
            tls.sendall(b"HTTP/1.1 200 OK\r\n\r\npart")
            if target == b"/closed":
                tls.unwrap()
            return
        body = b"tls-ok"
        resp = (b"HTTP/1.1 200 OK\r\nContent-Length: " + str(len(body)).encode() +
                b"\r\nConnection: close\r\n\r\n" + body)
        tls.sendall(resp)
    except (ssl.SSLError, OSError):
        pass
    finally:
        try:
            tls.close()
        except OSError:
            pass


def read_exactly(tls, n):
    data = b""
    while len(data) < n:
        chunk = tls.recv(n - len(data))
        if not chunk:
            break
        data += chunk
    return data


def echo(conn, ctx):
    """port+1: a length line "<n>\\n", then n bytes that are sent straight back, then the close alert."""
    tls = ctx.wrap_socket(conn, server_side=True)
    line = b""
    while not line.endswith(b"\n"):
        chunk = tls.recv(1)
        if not chunk:
            return
        line += chunk
    tls.sendall(read_exactly(tls, int(line)))
    tls.unwrap()


def greeting(conn, ctx):
    """port+2: the SMTP/IMAP STARTTLS shape — plaintext first, TLS after."""
    conn.sendall(b"220 ready\r\n")
    conn.recv(256)
    conn.sendall(b"220 go\r\n")
    tls = ctx.wrap_socket(conn, server_side=True)
    tls.sendall(b"250 " + tls.recv(256))
    tls.unwrap()


def hostile(conn, mode):
    """port+3 closes at once, port+4 answers with plaintext, port+5 stays silent for 3 s."""
    if mode == 4:
        conn.sendall(b"NOT-A-TLS-HELLO AT ALL\r\n\r\n")
    elif mode == 5:
        time.sleep(3)


def serve(srv, work):
    while True:
        try:
            conn, _ = srv.accept()
        except OSError:
            break
        threading.Thread(target=guarded, args=(conn, work), daemon=True).start()


def guarded(conn, work):
    try:
        work(conn)
    except (ssl.SSLError, OSError, ValueError):
        pass
    finally:
        try:
            conn.close()
        except OSError:
            pass


def listener(port):
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", port))
    srv.listen(16)
    return srv


def context(certfile, keyfile):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(certfile, keyfile)
    return ctx


def main():
    args = sys.argv[1:]
    portfile = None
    if len(args) >= 2 and args[-2] == "--portfile":
        portfile = args[-1]
        args = args[:-2]
    modes = len(args) == 6 and args[3] == "--modes"
    if len(args) != 3 and not modes:
        sys.exit("usage: net_tls_server.py <port> <certfile> <keyfile> [--modes <certfile2> <keyfile2>] [--portfile <path>]")
    # The goldens start this server in the background and kill it when they finish. A golden that fails before
    # that point would otherwise leave it listening forever, so it ends itself after LIFETIME seconds, well past
    # the goldens' own CTest timeouts.
    lifetime = threading.Timer(LIFETIME, os._exit, args=(0,))
    lifetime.daemon = True   # never what keeps the process alive: a usage error below still exits at once
    lifetime.start()
    port = int(args[0])
    if portfile is not None and port != 0:
        sys.exit("net_tls_server.py: --portfile needs port 0 (the system chooses every port)")
    ctx = context(args[1], args[2])
    works = [lambda c: handle(c, ctx)]
    if modes:
        wrong = context(args[4], args[5])
        works += [lambda c: echo(c, ctx), lambda c: greeting(c, ctx), lambda c: hostile(c, 3),
                  lambda c: hostile(c, 4), lambda c: hostile(c, 5), lambda c: handle(c, wrong)]
    servers = [listener(0 if portfile is not None else port + i) for i in range(len(works))]
    if portfile is not None:
        with open(portfile + ".tmp", "w") as f:
            f.write(" ".join(str(srv.getsockname()[1]) for srv in servers))
        os.replace(portfile + ".tmp", portfile)
    for srv, work in zip(servers[1:], works[1:]):
        threading.Thread(target=serve, args=(srv, work), daemon=True).start()
    serve(servers[0], works[0])


if __name__ == "__main__":
    main()
