// The TLS client (net.get over HTTPS, Socket.starttls) against an OpenSSL server in this process, on 127.0.0.1 with
// ephemeral self-signed certificates: no network, no python3, no openssl command, no shell.
//
// Why C++ and not a .ki golden: Kirito has no TLS server API, so a Kirito program cannot be the server. The goldens
// tls_client_against_python_server.ki and spec_net_tls.ki use tests/net_tls_server.py, which needs python3, the openssl
// command and a POSIX shell; they are registered only where those exist. This test needs nothing but the TLS build,
// so every TLS build runs it, Windows included (sockets through netcompat). Without TLS it exits 77, which CTest
// reports as skipped, never as a pass.
//
// Covers: verify=False with a self-signed certificate; verify=True refusing an untrusted chain and a wrong host
// name, and succeeding with the certificate in SSL_CERT_FILE; chunked, gzip and large bodies; starttls before and
// after plaintext; byte-exact binary and many records; seeded random payloads; peers that abort, answer in
// plaintext or stay silent (the timeout message); net.tlsenabled. The refusals that need no server (starttls on UDP,
// on a closed socket, a non-String host name; istls and cipher() of a plain socket) are the golden
// socket_error_paths_on_loopback.ki.
#include "kirito.hpp"

#ifndef KIRITO_ENABLE_TLS
// TLS not compiled in: report SKIPPED (CTest's SKIP_RETURN_CODE), never a pass that tested nothing.
int main() { return 77; }
#else

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>

#include "../check.hpp"

using namespace kirito;
using netcompat::socket_t;

static std::string evalStr(KiritoVM& vm, const std::string& src) { return vm.stringify(vm.runSource(src)); }
static ResponseVal& evalResponse(KiritoVM& vm, const std::string& src) {
    return static_cast<ResponseVal&>(vm.arena().deref(vm.runSource(src)));
}

static void setEnv(const char* name, const std::string& value) {
#ifdef _WIN32
    ::_putenv_s(name, value.c_str());
#else
    ::setenv(name, value.c_str(), 1);
#endif
}
static void unsetEnv(const char* name) {
#ifdef _WIN32
    ::_putenv_s(name, "");
#else
    ::unsetenv(name);
#endif
}

// A listening TCP socket on an ephemeral 127.0.0.1 port; returns it, sets `port`.
static socket_t makeListener(int& port) {
    netcompat::startup();
    socket_t fd = ::socket(AF_INET, SOCK_STREAM, 0);
    netcompat::setSockOptInt(fd, SOL_SOCKET, SO_REUSEADDR, 1);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = 0;
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) return netcompat::kInvalidSocket;
    ::listen(fd, 8);
    socklen_t len = sizeof(addr);
    ::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len);
    port = ntohs(addr.sin_port);
    return fd;
}

// An ephemeral self-signed cert + key (RSA-2048), self-issued so it is its own CA — usable both as
// the server identity and, when placed in the client's trust store, as the trust anchor.
struct KeyCert { EVP_PKEY* key = nullptr; X509* cert = nullptr; };
static KeyCert makeSelfSigned(const std::string& cn, const std::string& san) {
    KeyCert kc;
    kc.key = EVP_RSA_gen(2048);
    X509* x = X509_new();
    X509_set_version(x, 2);  // v3
    ASN1_INTEGER_set(X509_get_serialNumber(x), 1);
    X509_gmtime_adj(X509_getm_notBefore(x), -3600);
    X509_gmtime_adj(X509_getm_notAfter(x), 3600 * 24);
    X509_set_pubkey(x, kc.key);
    X509_NAME* name = X509_get_subject_name(x);
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
                               reinterpret_cast<const unsigned char*>(cn.c_str()), -1, -1, 0);
    X509_set_issuer_name(x, name);  // self-signed: issuer == subject
    X509V3_CTX vctx;
    X509V3_set_ctx_nodb(&vctx);
    X509V3_set_ctx(&vctx, x, x, nullptr, nullptr, 0);
    auto addExt = [&](int nid, const char* val) {
        X509_EXTENSION* ex = X509V3_EXT_conf_nid(nullptr, &vctx, nid, val);
        if (ex) { X509_add_ext(x, ex, -1); X509_EXTENSION_free(ex); }
    };
    addExt(NID_basic_constraints, "critical,CA:TRUE");
    if (!san.empty()) addExt(NID_subject_alt_name, san.c_str());
    X509_sign(x, kc.key, EVP_sha256());
    kc.cert = x;
    return kc;
}

// Write a cert to a PEM file (for the client's SSL_CERT_FILE trust store). Returns the path.
static std::string writeCertPem(X509* cert, const std::string& tag) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string path =
        (std::filesystem::temp_directory_path() / ("kirito_tls_" + std::to_string(stamp) + "_" + tag + ".pem")).string();
    FILE* f = std::fopen(path.c_str(), "wb");
    if (f) { PEM_write_X509(f, cert); std::fclose(f); }
    return path;
}

// A server SSL_CTX presenting `kc`.
static SSL_CTX* makeServerCtx(const KeyCert& kc) {
    SSL_CTX* ctx = SSL_CTX_new(TLS_server_method());
    SSL_CTX_use_certificate(ctx, kc.cert);
    SSL_CTX_use_PrivateKey(ctx, kc.key);
    return ctx;
}

// Serve `n` sequential TLS connections: read the request headers, reply with handler(request).
static void serveTls(socket_t srv, int n, SSL_CTX* ctx, std::function<std::string(const std::string&)> handler) {
    for (int i = 0; i < n; ++i) {
        socket_t c = ::accept(srv, nullptr, nullptr);
        if (!netcompat::isValid(c)) break;
        SSL* ssl = SSL_new(ctx);
        SSL_set_fd(ssl, static_cast<int>(c));
        if (SSL_accept(ssl) == 1) {
            std::string req;
            char buf[4096];
            while (req.find("\r\n\r\n") == std::string::npos) {
                int r = SSL_read(ssl, buf, sizeof(buf));
                if (r <= 0) break;
                req.append(buf, static_cast<std::size_t>(r));
            }
            std::string resp = handler(req);
            std::size_t sent = 0;
            while (sent < resp.size()) {
                int w = SSL_write(ssl, resp.data() + sent, static_cast<int>(resp.size() - sent));
                if (w <= 0) break;
                sent += static_cast<std::size_t>(w);
            }
        }
        SSL_shutdown(ssl);
        SSL_free(ssl);
        netcompat::closeSocket(c);
    }
    netcompat::closeSocket(srv);
}

static void plainSend(socket_t c, const std::string& s) { (void)netcompat::sendBytes(c, s.data(), s.size()); }

// A realistic STARTTLS flow (SMTP/IMAP shape): plaintext greeting, read a plaintext command, plaintext
// OK, THEN upgrade to TLS and echo one encrypted line back with a "250 " prefix. Proves a client can
// speak plaintext first and only then encrypt — exactly what the `net` HTTP client can't do for you.
static void serveStartTls(socket_t srv, SSL_CTX* ctx) {
    socket_t c = ::accept(srv, nullptr, nullptr);
    if (!netcompat::isValid(c)) { netcompat::closeSocket(srv); return; }
    plainSend(c, "220 ready\r\n");
    char buf[256]; (void)netcompat::recvBytes(c, buf, sizeof(buf));   // the plaintext "STARTTLS\r\n" command
    plainSend(c, "220 go\r\n");
    SSL* ssl = SSL_new(ctx); SSL_set_fd(ssl, static_cast<int>(c));
    if (SSL_accept(ssl) == 1) {
        char b[256]; int r = SSL_read(ssl, b, sizeof(b));
        if (r > 0) {
            std::string resp = "250 " + std::string(b, static_cast<std::size_t>(r));
            (void)SSL_write(ssl, resp.data(), static_cast<int>(resp.size()));
        }
    }
    SSL_shutdown(ssl); SSL_free(ssl); netcompat::closeSocket(c); netcompat::closeSocket(srv);
}

// Adversarial accept: mode 0 accepts then immediately closes (abort the handshake); mode 1 replies
// with plaintext junk instead of a TLS ServerHello; mode 2 accepts and stalls (never responds).
static void serveHostile(socket_t srv, int mode) {
    socket_t c = ::accept(srv, nullptr, nullptr);
    if (netcompat::isValid(c)) {
        if (mode == 1) plainSend(c, "NOT-A-TLS-HELLO AT ALL\r\n\r\n");
        else if (mode == 2) std::this_thread::sleep_for(std::chrono::milliseconds(3000));
        netcompat::closeSocket(c);
    }
    netcompat::closeSocket(srv);
}

// Byte-exact TLS echo: SSL_accept, read exactly `n` bytes, write them straight back, close. Handles
// arbitrary binary (no line delimiter), so it proves send/recv over TLS are byte-transparent.
static void serveEchoN(socket_t srv, SSL_CTX* ctx, std::size_t n) {
    socket_t c = ::accept(srv, nullptr, nullptr);
    if (!netcompat::isValid(c)) { netcompat::closeSocket(srv); return; }
    SSL* ssl = SSL_new(ctx); SSL_set_fd(ssl, static_cast<int>(c));
    if (SSL_accept(ssl) == 1) {
        std::string data; char buf[8192];
        while (data.size() < n) {
            int r = SSL_read(ssl, buf, sizeof(buf));
            if (r <= 0) break;
            data.append(buf, static_cast<std::size_t>(r));
        }
        std::size_t sent = 0;
        while (sent < data.size()) {
            int w = SSL_write(ssl, data.data() + sent, static_cast<int>(data.size() - sent));
            if (w <= 0) break;
            sent += static_cast<std::size_t>(w);
        }
    }
    SSL_shutdown(ssl); SSL_free(ssl); netcompat::closeSocket(c); netcompat::closeSocket(srv);
}

static std::string httpResp(const std::string& body, const std::string& extraHeaders = "") {
    return "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) + "\r\n" + extraHeaders +
           "Connection: close\r\n\r\n" + body;
}
// A VALID gzip stream (correct CRC-32/ISIZE trailer) via the SSOT gzip encoder: the client now
// verifies the trailer on decode, so a zeroed-trailer fixture would (correctly) be rejected.
static std::string gzipWrap(const std::string& s) {
    return gzipfmt::compress(s);
}
static std::string chunkEncode(const std::string& s, std::size_t chunkSize) {
    if (chunkSize == 0) chunkSize = s.size() ? s.size() : 1;
    std::string out;
    char hex[32];
    for (std::size_t i = 0; i < s.size(); i += chunkSize) {
        std::size_t n = std::min(chunkSize, s.size() - i);
        std::snprintf(hex, sizeof(hex), "%zx", n);
        out += std::string(hex) + "\r\n" + s.substr(i, n) + "\r\n";
    }
    out += "0\r\n\r\n";
    return out;
}

static std::string urlFor(int port, const std::string& path = "/") {
    return "https://127.0.0.1:" + std::to_string(port) + path;
}

int main() {
    KiritoVM vm;
    SSL_library_init();
    SSL_load_error_strings();

    // net.tlsenabled must report True in a TLS build.
    CHECK(evalStr(vm, "import(\"net\").tlsenabled\n") == "True");

    // The good identity: covers 127.0.0.1 (via IP SAN) and localhost.
    KeyCert good = makeSelfSigned("localhost", "DNS:localhost,IP:127.0.0.1");
    std::string goodPem = writeCertPem(good.cert, "good");

    // --- verify=False: accept the self-signed cert, round-trip the body. ---
    {
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        SSL_CTX* ctx = makeServerCtx(good);
        std::thread server(serveTls, srv, 1, ctx, [](const std::string&) { return httpResp("tls-ok"); });
        ResponseVal& r = evalResponse(vm, "import(\"net\").get(\"" + urlFor(port) + "\", {\"verify\": False})\n");
        CHECK(r.status == 200);
        CHECK(r.body == "tls-ok");
        server.join();
        SSL_CTX_free(ctx);
    }

    // --- verify=True with an UNtrusted self-signed cert: the handshake must fail (throw). ---
    {
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        SSL_CTX* ctx = makeServerCtx(good);
        unsetEnv("SSL_CERT_FILE");   // ensure our cert is NOT trusted
        std::thread server(serveTls, srv, 1, ctx, [](const std::string&) { return httpResp("nope"); });
        // The chain is the failure, named as such; any other error (a refused connection, a renamed option) is not.
        CHECK_THROWS_MSG(vm.runSource("import(\"net\").get(\"" + urlFor(port) + "\", {\"verify\": True})\n"),
                         "no trusted CA found");
        server.join();
        SSL_CTX_free(ctx);
    }

    // --- verify=True with the cert placed in the trust store (SSL_CERT_FILE): must succeed, and the
    //     127.0.0.1 IP-SAN satisfies hostname verification. ---
    {
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        SSL_CTX* ctx = makeServerCtx(good);
        setEnv("SSL_CERT_FILE", goodPem);
        std::thread server(serveTls, srv, 1, ctx, [](const std::string&) { return httpResp("trusted"); });
        ResponseVal& r = evalResponse(vm, "import(\"net\").get(\"" + urlFor(port) + "\", {\"verify\": True})\n");
        CHECK(r.status == 200);
        CHECK(r.body == "trusted");
        server.join();
        SSL_CTX_free(ctx);
        unsetEnv("SSL_CERT_FILE");
    }

    // --- hostname verification: a TRUSTED cert whose SAN does NOT cover 127.0.0.1 is still rejected
    //     under verify=True (the name check fails even though the chain is trusted). ---
    {
        KeyCert wrong = makeSelfSigned("wronghost.example", "DNS:wronghost.example");
        std::string wrongPem = writeCertPem(wrong.cert, "wrong");
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        SSL_CTX* ctx = makeServerCtx(wrong);
        setEnv("SSL_CERT_FILE", wrongPem);   // trusted chain, but wrong hostname
        std::thread server(serveTls, srv, 1, ctx, [](const std::string&) { return httpResp("mismatch"); });
        // The URL names an IP, so OpenSSL checks the certificate's IP SANs and names that check.
        CHECK_THROWS_MSG(vm.runSource("import(\"net\").get(\"" + urlFor(port) + "\", {\"verify\": True})\n"),
                         "TLS handshake with 127.0.0.1 failed: IP address mismatch");
        server.join();
        SSL_CTX_free(ctx);
        unsetEnv("SSL_CERT_FILE");
        X509_free(wrong.cert);
        EVP_PKEY_free(wrong.key);
        ::remove(wrongPem.c_str());
    }

    // --- host NAME verification through starttls (the IP-SAN path is the net.get cases above): a trusted certificate
    //     for localhost passes under verify=True for serverhostname "localhost" and is refused for another name, the
    //     socket staying plain after the refusal. ---
    for (const bool matching : {true, false}) {
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        SSL_CTX* ctx = makeServerCtx(good);
        setEnv("SSL_CERT_FILE", goodPem);
        std::thread server(serveEchoN, srv, ctx, std::size_t(4));
        const std::string host = matching ? "localhost" : "otherhost.example";
        std::string prog =
            "var net = import(\"net\")\n"
            "var s = net.Socket()\ns.settimeout(5)\n"
            "s.connect(\"127.0.0.1\", " + std::to_string(port) + ")\n"
            "var out = []\n"
            "try:\n"
            "    s.starttls(serverhostname = \"" + host + "\", verify = True)\n"
            "    discard s.send(\"ping\")\n"
            "    out = [s.istls, s.recvall().decode()]\n"
            "catch as e:\n"
            "    out = [s.istls, String(e)]\n"
            "s.close()\n"
            "out\n";
        CHECK(evalStr(vm, prog) == (matching ? "[True, 'ping']"
                                             : "[False, 'TLS handshake with otherhost.example failed: hostname mismatch']"));
        server.join();
        SSL_CTX_free(ctx);
        unsetEnv("SSL_CERT_FILE");
    }

    // --- chunked transfer-encoding over TLS: the client de-chunks transparently. ---
    {
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        SSL_CTX* ctx = makeServerCtx(good);
        std::string body = "chunked-over-tls-body-0123456789";
        std::thread server(serveTls, srv, 1, ctx, [&](const std::string&) {
            return "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n" +
                   chunkEncode(body, 7);
        });
        ResponseVal& r = evalResponse(vm, "import(\"net\").get(\"" + urlFor(port) + "\", {\"verify\": False})\n");
        CHECK(r.status == 200);
        CHECK(r.body == body);
        server.join();
        SSL_CTX_free(ctx);
    }

    // --- gzip content-encoding over TLS: the client decompresses transparently. ---
    {
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        SSL_CTX* ctx = makeServerCtx(good);
        std::string body(4000, 'Z');
        body += "the quick brown fox";
        std::string gz = gzipWrap(body);
        std::thread server(serveTls, srv, 1, ctx, [&](const std::string&) {
            return "HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\nContent-Length: " +
                   std::to_string(gz.size()) + "\r\nConnection: close\r\n\r\n" + gz;
        });
        ResponseVal& r = evalResponse(vm, "import(\"net\").get(\"" + urlFor(port) + "\", {\"verify\": False})\n");
        CHECK(r.status == 200);
        CHECK(r.body == body);
        server.join();
        SSL_CTX_free(ctx);
    }

    // --- a large (~512 KiB) body round-trips over TLS (many SSL_read chunks). ---
    {
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        SSL_CTX* ctx = makeServerCtx(good);
        std::string body;
        body.reserve(512 * 1024);
        for (int i = 0; i < 512 * 1024; ++i) body += static_cast<char>('A' + (i % 26));
        std::thread server(serveTls, srv, 1, ctx, [&](const std::string&) { return httpResp(body); });
        ResponseVal& r = evalResponse(vm, "import(\"net\").get(\"" + urlFor(port) + "\", {\"verify\": False})\n");
        CHECK(r.status == 200);
        CHECK(r.body.size() == body.size());
        CHECK(r.body == body);
        server.join();
        SSL_CTX_free(ctx);
    }

    // --- socket-level TLS (STARTTLS / implicit): connect a plain Socket, upgrade with starttls,
    //     round-trip encrypted bytes, and observe istls / cipher. ---
    {
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        SSL_CTX* ctx = makeServerCtx(good);
        std::thread server(serveTls, srv, 1, ctx, [](const std::string& req) {
            return std::string("ECHO:") + req.substr(0, req.find("\r\n\r\n"));
        });
        std::string prog =
            "var net = import(\"net\")\n"
            "var s = net.Socket()\n"
            "s.settimeout(5)\n"
            "s.connect(\"127.0.0.1\", " + std::to_string(port) + ")\n"
            "var before = s.istls\n"
            "s.starttls(serverhostname = \"127.0.0.1\", verify = False)\n"
            "discard s.send(\"PING\\r\\n\\r\\n\")\n"
            "var reply = s.recvall().decode()\n"
            "var after = s.istls\n"
            "var hasCipher = len(s.cipher()) > 0\n"
            "s.close()\n"
            "[before, after, reply, hasCipher]\n";
        CHECK(evalStr(vm, prog) == "[False, True, 'ECHO:PING', True]");
        server.join();
        SSL_CTX_free(ctx);
    }

    // --- socket starttls with verify=True against the UNtrusted self-signed cert: must throw. ---
    {
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        SSL_CTX* ctx = makeServerCtx(good);
        unsetEnv("SSL_CERT_FILE");
        std::thread server(serveTls, srv, 1, ctx, [](const std::string&) { return std::string("x"); });
        std::string prog =
            "var net = import(\"net\")\n"
            "var s = net.Socket()\n"
            "s.settimeout(5)\n"
            "s.connect(\"127.0.0.1\", " + std::to_string(port) + ")\n"
            "var why = \"no error\"\n"
            "try:\n"
            "    s.starttls(serverhostname = \"127.0.0.1\", verify = True)\n"
            "catch as e:\n"
            "    why = String(e)\n"
            "var plain = s.istls\n"
            "s.close()\n"
            "[why.startswith(\"TLS handshake with 127.0.0.1 failed: \"), \"(no trusted CA found;\" in why, plain]\n";
        // The refusal names the chain, and the failed upgrade leaves the socket plain.
        CHECK(evalStr(vm, prog) == "[True, True, False]");
        server.join();
        SSL_CTX_free(ctx);
    }

    // --- TYPICAL: a realistic STARTTLS upgrade — plaintext greeting/command first, TLS afterwards
    //     (the SMTP/IMAP pattern the pure-Kirito client previously could not do). ---
    {
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        SSL_CTX* ctx = makeServerCtx(good);
        std::thread server(serveStartTls, srv, ctx);
        std::string prog =
            "var net = import(\"net\")\n"
            "var s = net.Socket()\ns.settimeout(5)\n"
            "s.connect(\"127.0.0.1\", " + std::to_string(port) + ")\n"
            "var greet = s.recv(64).decode()\n"          // plaintext, pre-TLS
            "var wasPlain = s.istls\n"
            "discard s.send(\"STARTTLS\\r\\n\")\n"
            "var go = s.recv(64).decode()\n"             // plaintext
            "s.starttls(verify = False)\n"               // upgrade in place (default host = the connect host)
            "discard s.send(\"EHLO\\r\\n\")\n"
            "var reply = s.recvall().decode()\n"         // encrypted
            "var nowTls = s.istls\n"                     // read BEFORE close() (which tears the session down)
            "s.close()\n"
            "[greet.strip(), wasPlain, go.strip(), nowTls, reply.strip()]\n";
        CHECK(evalStr(vm, prog) == "['220 ready', False, '220 go', True, '250 EHLO']");
        server.join();
        SSL_CTX_free(ctx);
    }

    // --- EDGE: default serverhostname (the connect() host) drives SNI/verify; double-starttls throws. ---
    {
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        SSL_CTX* ctx = makeServerCtx(good);
        std::thread server(serveEchoN, srv, ctx, std::size_t(2));
        std::string prog =
            "var net = import(\"net\")\n"
            "var s = net.Socket()\ns.settimeout(5)\n"
            "s.connect(\"127.0.0.1\", " + std::to_string(port) + ")\n"
            "s.starttls(verify = False)\n"               // no serverhostname arg -> uses peerHost 127.0.0.1
            "var reTLS = \"no error\"\n"
            "try:\n"
            "    s.starttls(verify = False)\n"            // already TLS -> must throw
            "catch as e:\n"
            "    reTLS = String(e)\n"
            "discard s.send(\"hi\")\n"
            "var got = s.recvall().decode()\n"
            "s.close()\n"
            "[got, reTLS]\n";
        CHECK(evalStr(vm, prog) == "['hi', 'starttls: this socket is already using TLS']");
        server.join();
        SSL_CTX_free(ctx);
    }

    // --- EDGE: byte-exact binary round-trip over TLS (all 256 byte values + a lone-0xFF, no UTF-8
    //     ballooning), plus recv(0)/empty-send. ---
    {
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        SSL_CTX* ctx = makeServerCtx(good);
        std::thread server(serveEchoN, srv, ctx, std::size_t(256));
        std::string prog =
            "var net = import(\"net\")\n"
            "var s = net.Socket()\ns.settimeout(5)\n"
            "s.connect(\"127.0.0.1\", " + std::to_string(port) + ")\n"
            "s.starttls(verify = False)\n"
            "var empty = s.recv(0)\n"                     // recv(0) short-circuits to empty Bytes even over TLS
            "discard s.send(Bytes([]))\n"                 // empty send is a no-op
            "var payload = Bytes(range(256))\n"
            "discard s.send(payload)\n"
            "var got = s.recvall()\n"
            "s.close()\n"
            "[got == payload, len(got) == 256, len(empty) == 0, type(got)]\n";
        CHECK(evalStr(vm, prog) == "[True, True, True, 'Bytes']");
        server.join();
        SSL_CTX_free(ctx);
    }

    // --- EDGE/scale: a large payload spanning many TLS records stays byte-exact. ---
    {
        std::size_t big = 256 * 400;   // 102400 bytes
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        SSL_CTX* ctx = makeServerCtx(good);
        std::thread server(serveEchoN, srv, ctx, big);
        std::string prog =
            "var net = import(\"net\")\n"
            "var s = net.Socket()\ns.settimeout(10)\n"
            "s.connect(\"127.0.0.1\", " + std::to_string(port) + ")\n"
            "s.starttls(verify = False)\n"
            "var payload = Bytes(range(256)) * 400\n"
            "discard s.send(payload)\n"
            "var got = s.recvall()\n"
            "s.close()\n"
            "got == payload and len(got) == " + std::to_string(big) + "\n";
        CHECK(evalStr(vm, prog) == "True");
        server.join();
        SSL_CTX_free(ctx);
    }

    // --- FUZZ: pseudo-random binary payloads of assorted sizes round-trip byte-exact over TLS. ---
    {
        auto bytesLiteral = [](const std::string& b) {
            std::string lit = "Bytes([";
            for (std::size_t i = 0; i < b.size(); ++i) { if (i) lit += ","; lit += std::to_string(static_cast<unsigned char>(b[i])); }
            return lit + "])";
        };
        unsigned int seed = 0x9E3779B9u;
        auto nextByte = [&]() { seed = seed * 1103515245u + 12345u; return static_cast<char>((seed >> 16) & 0xFFu); };
        for (std::size_t sz : {std::size_t(1), std::size_t(63), std::size_t(255), std::size_t(4097)}) {
            std::string payload;
            for (std::size_t i = 0; i < sz; ++i) payload += nextByte();
            int port = 0;
            const socket_t srv = makeListener(port);
            CHECK(netcompat::isValid(srv));
            SSL_CTX* ctx = makeServerCtx(good);
            std::thread server(serveEchoN, srv, ctx, sz);
            std::string prog =
                "var net = import(\"net\")\n"
                "var s = net.Socket()\ns.settimeout(5)\n"
                "s.connect(\"127.0.0.1\", " + std::to_string(port) + ")\n"
                "s.starttls(verify = False)\n"
                "var payload = " + bytesLiteral(payload) + "\n"
                "discard s.send(payload)\n"
                "var got = s.recvall()\n"
                "s.close()\n"
                "got == payload and len(got) == " + std::to_string(sz) + "\n";
            CHECK(evalStr(vm, prog) == "True");
            server.join();
            SSL_CTX_free(ctx);
        }
    }

    // --- ADVERSARIAL: verify=True but the presented cert's SAN does not cover the requested hostname
    //     (a MITM/wrong-cert scenario) -> hostname verification must reject it. ---
    {
        KeyCert other = makeSelfSigned("example.com", "DNS:example.com");  // no 127.0.0.1
        std::string otherPem = writeCertPem(other.cert, "other");
        setEnv("SSL_CERT_FILE", otherPem);   // trust the CA, so ONLY hostname check can fail
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        SSL_CTX* ctx = makeServerCtx(other);
        std::thread server(serveEchoN, srv, ctx, std::size_t(1));   // presents the cert; SSL_accept fails when the client rejects it
        std::string prog =
            "var net = import(\"net\")\n"
            "var s = net.Socket()\ns.settimeout(5)\n"
            "s.connect(\"127.0.0.1\", " + std::to_string(port) + ")\n"
            "var threw = False\n"
            "try:\n"
            "    s.starttls(serverhostname = \"127.0.0.1\", verify = True)\n"   // cert is for example.com
            "catch:\n"
            "    threw = True\n"
            "s.close()\n"
            "threw\n";
        CHECK(evalStr(vm, prog) == "True");
        server.join();
        SSL_CTX_free(ctx);
        unsetEnv("SSL_CERT_FILE");
        X509_free(other.cert); EVP_PKEY_free(other.key); ::remove(otherPem.c_str());
    }

    // --- ADVERSARIAL: the server aborts the TCP connection during the handshake -> clean throw, no crash. ---
    {
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        std::thread server(serveHostile, srv, 0);
        std::string prog =
            "var net = import(\"net\")\n"
            "var s = net.Socket()\ns.settimeout(5)\n"
            "s.connect(\"127.0.0.1\", " + std::to_string(port) + ")\n"
            "var failure = \"no error\"\n"
            "try:\n"
            "    s.starttls(verify = False)\n"
            "catch as e:\n"
            "    failure = e\n"
            "s.close()\n"
            "failure.startswith(\"TLS handshake with 127.0.0.1 failed\")\n";
        CHECK(evalStr(vm, prog) == "True");
        server.join();
    }

    // --- ADVERSARIAL: the peer speaks plaintext junk instead of a TLS ServerHello -> clean throw. ---
    {
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        std::thread server(serveHostile, srv, 1);
        std::string prog =
            "var net = import(\"net\")\n"
            "var s = net.Socket()\ns.settimeout(5)\n"
            "s.connect(\"127.0.0.1\", " + std::to_string(port) + ")\n"
            "var failure = \"no error\"\n"
            "try:\n"
            "    s.starttls(verify = False)\n"
            "catch as e:\n"
            "    failure = e\n"
            "s.close()\n"
            "failure.startswith(\"TLS handshake with 127.0.0.1 failed\")\n";
        CHECK(evalStr(vm, prog) == "True");
        server.join();
    }

    // --- ADVERSARIAL: a black-hole peer that accepts TCP and never sends a ServerHello -> a short
    //     settimeout must bound the handshake and throw, not hang forever. ---
    {
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        std::thread server(serveHostile, srv, 2);   // stalls ~3 s then closes
        const auto start = std::chrono::steady_clock::now();
        std::string prog =
            "var net = import(\"net\")\n"
            "var s = net.Socket()\ns.settimeout(0.3)\n"   // handshake must give up well under the stall
            "s.connect(\"127.0.0.1\", " + std::to_string(port) + ")\n"
            "var failure = \"no error\"\n"
            "try:\n"
            "    s.starttls(verify = False)\n"
            "catch as e:\n"
            "    failure = e\n"
            "s.close()\n"
            "failure\n";
        CHECK(evalStr(vm, prog) == "TLS handshake with 127.0.0.1 timed out after 0.3 s");
        // The peer closes after its stall anyway, so only the time shows that the timeout ended the handshake.
        CHECK(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(1500));
        server.join();
    }

    // --- a server that completes the handshake, reads the request and then stalls: the HTTPS read ends at the
    //     request timeout and names it, like a plain socket's (the handshake itself: the silent peer above). ---
    {
        int port = 0;
        const socket_t srv = makeListener(port);
        CHECK(netcompat::isValid(srv));
        SSL_CTX* ctx = makeServerCtx(good);
        std::thread server(serveTls, srv, 1, ctx, [](const std::string&) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));
            return httpResp("late");
        });
        CHECK_THROWS_MSG(vm.runSource("import(\"net\").get(\"" + urlFor(port) + "\", {\"verify\": False, \"timeout\": 0.3})\n"),
                         "recv timed out after 0.3 s");
        server.join();
        SSL_CTX_free(ctx);
    }

    X509_free(good.cert);
    EVP_PKEY_free(good.key);
    ::remove(goodPem.c_str());
    return RUN_TESTS();
}

#endif  // KIRITO_ENABLE_TLS
