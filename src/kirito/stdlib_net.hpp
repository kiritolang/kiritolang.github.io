#ifndef KIRITO_STDLIB_NET_HPP
#define KIRITO_STDLIB_NET_HPP

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <tuple>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef KIRITO_ENABLE_TLS
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509v3.h>
#endif

#include "fum/unordered_set.hpp"
#include "builtins.hpp"
#include "bytes.hpp"
#include "collections.hpp"
#include "deflate.hpp"
#include "native.hpp"
#include "net_compat.hpp"
#include "stdlib_gzip.hpp"   // gzipfmt::decompress — the SSOT gzip decoder (validates CRC-32 + ISIZE)
#include "stdlib_json.hpp"
#include "stdlib_random.hpp"   // secureRandomBytes (the multipart boundary)
#include "version.hpp"

// On Windows OpenSSL has no default CA store, so we read the system trust ("ROOT") store via the
// CryptoAPI. wincrypt.h must come AFTER net_compat's winsock2.h/windows.h, and it #defines some names
// that clash with OpenSSL's struct typedefs — undo those so the rest of the file sees OpenSSL's types.
#if defined(KIRITO_ENABLE_TLS) && defined(_WIN32)
#include <wincrypt.h>
#undef X509_NAME
#undef X509_EXTENSIONS
#undef PKCS7_ISSUER_AND_SERIAL
#undef PKCS7_SIGNER_INFO
#undef OCSP_REQUEST
#undef OCSP_RESPONSE
#endif

namespace kirito {

// The native-binding idiom below re-uses `vm`/`self` as bound-method lambda parameters that
// intentionally shadow the enclosing getAttr/setup `vm`/`self` (same VM, by design). Silence
// -Wshadow for these mechanical bindings; it stays active in the evaluator/parser/lexer core.
#if defined(__GNUC__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wshadow"
#endif

namespace net {
// The one message of an operation that a timeout stopped, for sockets, HTTP and HTTPS alike: the system's own
// words for the stall (EAGAIN's "Resource temporarily unavailable", or a Winsock code) would not say what happened.
inline KiritoError timedOutError(const std::string& op, double seconds) {
    return KiritoError(op + " timed out after " + floatToString(seconds) + " s");
}
// A socket call that failed. `timeout` is the limit in force (0: none, or a non-blocking socket, whose stall is
// no timeout); a stall under it is that timeout, anything else keeps the system's reason.
inline KiritoError socketError(const std::string& op, double timeout) {
    if (timeout > 0 && netcompat::lastErrorIsStall()) return timedOutError(op, timeout);
    return KiritoError(op + " failed: " + netcompat::lastError());
}

#ifdef KIRITO_ENABLE_TLS
// Whether a TLS call (its SSL_get_error code) stopped because the socket stalled, not because the peer failed.
inline bool tlsStalled(int sslError) {
    return sslError == SSL_ERROR_WANT_READ || sslError == SSL_ERROR_WANT_WRITE ||
           (sslError == SSL_ERROR_SYSCALL && netcompat::lastErrorIsStall());
}
inline void tlsSendAll(SSL* ssl, const std::string& data, double timeout) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const std::size_t chunk = std::min(data.size() - sent, netcompat::kIoChunk);
        ERR_clear_error();   // SSL_get_error reports a leftover error as the error of this write
        const int n = SSL_write(ssl, data.data() + sent, static_cast<int>(chunk));
        if (n <= 0) {
            if (timeout > 0 && tlsStalled(SSL_get_error(ssl, n))) throw timedOutError("send", timeout);
            throw KiritoError("SSL_write failed: " + netcompat::lastError());
        }
        sent += static_cast<std::size_t>(n);
    }
}
inline int tlsRead(SSL* ssl, char* buf, std::size_t n) {
    ERR_clear_error();   // SSL_get_error reports a leftover error as the error of this read
    return SSL_read(ssl, buf, static_cast<int>(std::min(n, netcompat::kIoChunk)));
}
#endif
}  // namespace net

// A socket. Wraps an OS socket handle (POSIX fd or Winsock SOCKET), closed automatically when the
// value is collected. There is no global state; you create a Socket and operate on it. The family
// (AF_INET/AF_INET6) and type (SOCK_STREAM/SOCK_DGRAM) are remembered so bind/connect/sendto resolve
// addresses in the right family and datagram vs stream semantics are correct.
class SocketVal : public NativeClass<SocketVal> {
public:
    static constexpr const char* kTypeName = "Socket";
    std::vector<std::string> inspectMembers() const override {
        return {"family: String", "type: String",
                "connect(host, port)", "bind(host, port)", "listen(backlog)", "accept() -> Socket",
                "send(data) -> Integer", "recv(n) -> Bytes", "recvall() -> Bytes",
                "sendto(data, host, port) -> Integer", "recvfrom(n) -> [Bytes, [host, port]]",
                "getsockname() -> [host, port]", "getpeername() -> [host, port]",
                "setsockopt(option, value)", "getsockopt(option) -> Integer",
                "setreuseaddr(flag)", "setnodelay(flag)", "setbroadcast(flag)", "setkeepalive(flag)",
                "setblocking(flag)", "settimeout(seconds)", "shutdown(how)",
                "starttls(serverhostname, verify) -> None", "cipher() -> String", "istls: Bool",
                "fileno() -> Integer", "close()", "detach() -> Integer"};
    }
    netcompat::socket_t fd = netcompat::kInvalidSocket;
    int family = AF_INET;
    int socktype = SOCK_STREAM;
    bool closed = false;
    double timeout = 0.0;   // settimeout() value (seconds); 0 = blocking. Bounds connect() too.
    bool blocking = true;   // setblocking(); a non-blocking socket stalls at once, which is no timeout
    std::string peerHost;   // the host last connect()ed to — starttls uses it as the default SNI/verify name.
#ifdef KIRITO_ENABLE_TLS
    // When a TLS session is active (after starttls) send/recv route through it. The Socket owns both
    // and tears them down before closing the fd. nullptr => plaintext.
    SSL* ssl_ = nullptr;
    SSL_CTX* sslCtx_ = nullptr;
#endif
    bool isTls() const {
#ifdef KIRITO_ENABLE_TLS
        return ssl_ != nullptr;
#else
        return false;
#endif
    }

    SocketVal() : SocketVal(AF_INET, SOCK_STREAM) {}
    SocketVal(int fam, int type) : family(fam), socktype(type) {
        netcompat::startup();
        fd = ::socket(fam, type, 0);
        if (!netcompat::isValid(fd))
            throw KiritoError("socket() failed: " + netcompat::lastError());
    }
    // Adopt an existing fd (accept()/fromfd()/socketpair()); the caller supplies the best-known
    // family/type. All three are required — on POSIX socket_t IS int, so a defaulted 2-arg overload
    // would be ambiguous with SocketVal(fam, type).
    SocketVal(netcompat::socket_t existing, int fam, int type)
        : fd(existing), family(fam), socktype(type), timeout(netcompat::ioTimeout(existing)) {}
    ~SocketVal() override { closeFd(); }

    void closeFd() {
#ifdef KIRITO_ENABLE_TLS
        if (ssl_) { SSL_shutdown(ssl_); SSL_free(ssl_); ssl_ = nullptr; }
        if (sslCtx_) { SSL_CTX_free(sslCtx_); sslCtx_ = nullptr; }
#endif
        if (netcompat::isValid(fd) && !closed) { netcompat::closeSocket(fd); closed = true; }
    }

#ifdef KIRITO_ENABLE_TLS
    // TLS input (only reached when isTls()): a clean peer close (SSL_ERROR_ZERO_RETURN) is EOF, anything
    // else is a hard error, also a connection that ends without the close alert: it may have been cut.
    long long tlsRecv(char* buf, std::size_t n, const char* op) {
        const int got = net::tlsRead(ssl_, buf, n);
        if (got > 0) return got;
        const int err = SSL_get_error(ssl_, got);
        if (err == SSL_ERROR_ZERO_RETURN) return 0;
        if (ioTimeout() > 0 && net::tlsStalled(err)) throw net::timedOutError(op, ioTimeout());
        return -1;
    }
    // Read to EOF over TLS, bounded by `maxBytes` (the caller passes net::kMaxRecvAll — not visible
    // from this in-class context, since the `net` namespace opens further down the header).
    std::string tlsRecvAll(std::size_t maxBytes) {
        std::string raw;
        char buf[4096];
        long long got;
        while ((got = tlsRecv(buf, sizeof(buf), "recvall")) > 0) {
            raw.append(buf, static_cast<std::size_t>(got));
            if (raw.size() > maxBytes) throw KiritoError("recvall exceeds the size limit");
        }
        if (got < 0) throw KiritoError("SSL_read failed");
        return raw;
    }
#endif
    // The limit that bounds the next call: a stall of a non-blocking socket is not a timeout.
    double ioTimeout() const { return blocking ? timeout : 0.0; }
    // The fd for a syscall, or a clean error if the socket was closed/detached — so an operation on a
    // dead socket throws "recv: socket is closed" instead of a raw EBADF or touching a stale handle.
    netcompat::socket_t fdOrThrow(const char* op) const {
        if (closed || !netcompat::isValid(fd))
            throw KiritoError(std::string(op) + ": socket is closed");
        return fd;
    }

    // `who` names the method and the parameter ("connect port") for a wrong-typed argument.
    static int64_t asInt(KiritoVM& vm, Handle h, const char* who) { return Value(vm, h).asInt(who); }
    // An Integer that the OS takes as a C int; `what` names it in the out-of-range message.
    static int asCInt(KiritoVM& vm, Handle h, const char* who, const char* what) {
        const int64_t v = asInt(vm, h, who);
        if (!std::in_range<int>(v)) throw KiritoError(std::string(what) + " out of range: " + std::to_string(v));
        return static_cast<int>(v);
    }
    static const std::string& asStr(KiritoVM& vm, Handle h, const char* who) { return Value(vm, h).asStringRef(who); }

    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override;
};

namespace net {

struct AddrInfoDel { void operator()(addrinfo* p) const { ::freeaddrinfo(p); } };
using AddrList = std::unique_ptr<addrinfo, AddrInfoDel>;

// getaddrinfo; an empty host or service means "none given". On failure returns null and sets `err`.
inline AddrList lookup(const std::string& host, const std::string& service, const addrinfo& hints, std::string& err) {
    netcompat::startup();
    // The C interface would stop at a NUL and look up a different name than the one the caller checked.
    if (host.find('\0') != std::string::npos || service.find('\0') != std::string::npos)
        throw KiritoError("a host or service name must not contain a NUL byte");
    addrinfo* res = nullptr;
    const int rc = ::getaddrinfo(host.empty() ? nullptr : host.c_str(),
                                 service.empty() ? nullptr : service.c_str(), &hints, &res);
    if (rc != 0) { err = ::gai_strerror(rc); return nullptr; }
    return AddrList(res);
}

// Resolve host:port for a given family/type into a sockaddr_storage (the first usable address).
// `passive` (for bind) sets AI_PASSIVE so an empty host means "all interfaces" (INADDR_ANY /
// in6addr_any). On failure returns false and fills `err` with the reason.
inline bool resolveAddr(const std::string& host, int port, int family, int socktype,
                        sockaddr_storage& out, socklen_t& outLen, std::string& err, bool passive = false) {
    if (host.empty() && !passive) { err = "the name is empty"; return false; }
    addrinfo hints{};
    hints.ai_family = family;
    hints.ai_socktype = socktype;
    if (passive) hints.ai_flags = AI_PASSIVE;
    const AddrList res = lookup(host, std::to_string(port), hints, err);
    if (!res) return false;
    std::memcpy(&out, res->ai_addr, res->ai_addrlen);
    outLen = static_cast<socklen_t>(res->ai_addrlen);
    return true;
}

// Format a resolved sockaddr back into a numeric (host, port) pair (IPv4 or IPv6), via getnameinfo.
inline void formatAddr(const sockaddr* sa, socklen_t len, std::string& host, int& port) {
    char hbuf[NI_MAXHOST], pbuf[NI_MAXSERV];
    if (::getnameinfo(sa, len, hbuf, sizeof(hbuf), pbuf, sizeof(pbuf),
                      NI_NUMERICHOST | NI_NUMERICSERV) == 0) {
        host = hbuf;
        port = std::atoi(pbuf);
    } else {
        host.clear();
        port = 0;
    }
}

// String <-> constant mappings for the address family / socket type (Kirito exposes these as short
// lowercase strings rather than raw AF_*/SOCK_* integers).
inline int parseFamily(const std::string& s) {
    if (s == "inet" || s == "inet4" || s == "ipv4") return AF_INET;
    if (s == "inet6" || s == "ipv6") return AF_INET6;
    throw KiritoError("unknown address family '" + s + "' (expected 'inet' or 'inet6')");
}
inline int parseType(const std::string& s) {
    if (s == "stream" || s == "tcp") return SOCK_STREAM;
    if (s == "dgram" || s == "udp") return SOCK_DGRAM;
    throw KiritoError("unknown socket type '" + s + "' (expected 'stream' or 'dgram')");
}
inline const char* familyName(int f) {
    if (f == AF_INET6) return "inet6";
#ifndef _WIN32
    // What POSIX socketpair() actually returns. Not creatable via socket()/parseFamily — a Socket
    // only ever reports it, and reporting "inet" for it was simply untrue.
    if (f == AF_UNIX) return "unix";
#endif
    return "inet";
}
inline const char* typeName(int t) { return t == SOCK_DGRAM ? "dgram" : "stream"; }

// The socket types one getaddrinfo entry stands for, among those net can create. Without a type hint Linux lists
// stream, datagram and raw entries separately, while Windows gives one entry of type 0 ("any") per address:
// that entry stands for both, so the two systems report the same list.
inline std::vector<int> creatableSocketTypes(int aiSocktype) {
    if (aiSocktype == 0) return {SOCK_STREAM, SOCK_DGRAM};
    if (aiSocktype == SOCK_STREAM || aiSocktype == SOCK_DGRAM) return {aiSocktype};
    return {};
}

// A port number of a socket call or a lookup: 0 (any) to 65535.
inline void requirePort(int64_t port) {
    if (port < 0 || port > 65535)
        throw KiritoError("port out of range: " + std::to_string(port) + " (must be 0-65535)");
}

// A numeric address of the other family than the socket's would only fail to "resolve"; say why.
inline void requireAddressFamily(const std::string& host, int family, const char* op) {
    if (host.find('\0') != std::string::npos) return;   // the lookup refuses it with its own message
    in6_addr v6{};
    in_addr v4{};
    if (family == AF_INET && ::inet_pton(AF_INET6, host.c_str(), &v6) == 1)
        throw KiritoError(std::string(op) + ": '" + host + "' is an IPv6 address, but the socket is 'inet' "
                          "(create it with net.socket(\"inet6\"))");
    if (family == AF_INET6 && ::inet_pton(AF_INET, host.c_str(), &v4) == 1)
        throw KiritoError(std::string(op) + ": '" + host + "' is an IPv4 address, but the socket is 'inet6' "
                          "(create it with net.socket(\"inet\"))");
}

// Socket options addressed by a short lowercase string (so no raw SO_*/IPPROTO_* integers leak into
// Kirito). settable+gettable int options; a few are getsockopt-only (error/type/acceptconn).
struct SockOpt { int level; int opt; };
inline bool lookupSockOpt(const std::string& name, SockOpt& out) {
    if (name == "reuseaddr") { out = {SOL_SOCKET, SO_REUSEADDR}; return true; }
    if (name == "broadcast") { out = {SOL_SOCKET, SO_BROADCAST}; return true; }
    if (name == "keepalive") { out = {SOL_SOCKET, SO_KEEPALIVE}; return true; }
    if (name == "rcvbuf")    { out = {SOL_SOCKET, SO_RCVBUF};    return true; }
    if (name == "sndbuf")    { out = {SOL_SOCKET, SO_SNDBUF};    return true; }
    if (name == "nodelay")   { out = {IPPROTO_TCP, TCP_NODELAY}; return true; }
#ifdef SO_REUSEPORT
    if (name == "reuseport") { out = {SOL_SOCKET, SO_REUSEPORT}; return true; }
#endif
    return false;
}
inline bool lookupGetSockOpt(const std::string& name, SockOpt& out) {
    if (lookupSockOpt(name, out)) return true;
    if (name == "error")      { out = {SOL_SOCKET, SO_ERROR};      return true; }
    if (name == "type")       { out = {SOL_SOCKET, SO_TYPE};       return true; }
    if (name == "acceptconn") { out = {SOL_SOCKET, SO_ACCEPTCONN}; return true; }
    return false;
}
inline const char* sockOptNames() {
    return "reuseaddr, broadcast, keepalive, rcvbuf, sndbuf, nodelay"
#ifdef SO_REUSEPORT
           ", reuseport"
#endif
        ;
}
inline std::string getSockOptNames() {
    // Built with += rather than `std::string(...) + const char*`: the move-operator+ overload trips a
    // GCC 13 -O2/-O3 -Warray-bounds false positive (char_traits::copy bounds on the SSO buffer).
    std::string names = sockOptNames();
    names += ", error, type, acceptconn";
    return names;
}


inline void sendAll(netcompat::socket_t fd, const std::string& data, double timeout) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        long long n = netcompat::sendBytes(fd, data.data() + sent, data.size() - sent);
        if (n <= 0) throw socketError("send", timeout);
        sent += static_cast<std::size_t>(n);
    }
}

// Ceiling so a hostile/garrulous peer that never closes the connection throws instead of streaming
// until the process OOMs (consistent with the 256 MiB ceiling the other resource guards use).
// Namespace-scoped so both recvAll (plain TCP) and the HTTPS SSL_read loop (net::kMaxRecvAll, only
// compiled under KIRITO_ENABLE_TLS) share the one bound.
inline constexpr std::size_t kMaxRecvAll = 256ull * 1024 * 1024;

inline std::string recvAll(netcompat::socket_t fd, double timeout, const char* op) {
    std::string out;
    char buf[4096];
    while (true) {
        long long n = netcompat::recvBytes(fd, buf, sizeof(buf));
        if (n < 0) throw socketError(op, timeout);
        if (n == 0) break;
        out.append(buf, static_cast<std::size_t>(n));
        if (out.size() > kMaxRecvAll) throw KiritoError("recvall: received data exceeds the size limit");
    }
    return out;
}

// The one rule for a timeout given by a program: seconds, where 0 means no limit.
inline double checkTimeout(double seconds, const std::string& what) {
    if (!(seconds >= 0)) throw KiritoError(what + " must be >= 0");   // also NaN
    return seconds;
}

inline std::string asciiLower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}
inline bool isAsciiAlnum(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

// The length of the scheme that `url` starts with (RFC 3986: a letter, then letters, digits, `+-.`,
// up to a colon), or 0. Anything else before a colon belongs to a path, a query or a host:port.
inline std::size_t schemeLength(const std::string& url) {
    std::size_t n = 0;
    while (n < url.size() && (isAsciiAlnum(url[n]) || url[n] == '+' || url[n] == '-' || url[n] == '.')) ++n;
    const bool startsWithLetter = !url.empty() && isAsciiAlnum(url[0]) && !(url[0] >= '0' && url[0] <= '9');
    return startsWithLetter && n < url.size() && url[n] == ':' ? n : 0;
}

// An http://host[:port]/path?query URL, taken apart for a request; `path` includes the query.
// Split an authority's `host[:port]` (no user name). An IPv6 literal is bracketed (`[::1]:8080`) and keeps its
// brackets here; the optional `:port` follows the `]`. A bare host splits on its first colon. (Without the
// bracket case the first ':' of an IPv6 address would be taken for the port separator.) A `[` without its `]`,
// or anything but `:port` after the `]`, throws naming `url`: dropping it would change the address.
inline std::pair<std::string, std::string> splitHostPort(const std::string& hostport, const std::string& url) {
    if (hostport.empty() || hostport.front() != '[') {
        const std::size_t colon = hostport.find(':');
        return {hostport.substr(0, colon), colon == std::string::npos ? "" : hostport.substr(colon + 1)};
    }
    const std::size_t rb = hostport.find(']');
    if (rb == std::string::npos) throw KiritoError("malformed IPv6 URL (missing ']'): " + url);
    if (rb + 1 < hostport.size() && hostport[rb + 1] != ':')
        throw KiritoError("malformed IPv6 URL (junk after ']'): " + url);
    return {hostport.substr(0, rb + 1), rb + 1 < hostport.size() ? hostport.substr(rb + 2) : ""};
}

struct Url {
    std::string host, path;
    int port = 80;
    bool tls = false;
};
inline Url parseUrl(const std::string& url) {
    Url u;
    // A URL must carry no raw control characters or spaces: a CR/LF in the host or path would inject into
    // the request line / Host header (header injection / request smuggling), and a space would end the
    // request target early. This matters most for a redirect `Location` (server-controlled, and re-parsed
    // here on each hop). They must be percent-encoded, so reject them outright.
    for (unsigned char ch : url)
        if (ch <= 0x20 || ch == 0x7F) throw KiritoError("URL contains a space or a control character");
    const std::size_t schemeEnd = schemeLength(url);
    const std::string scheme = asciiLower(url.substr(0, schemeEnd));
    if ((scheme != "http" && scheme != "https") || url.compare(schemeEnd, 3, "://") != 0)
        throw KiritoError("URL must start with http:// or https://");
    u.tls = scheme == "https";
    u.port = u.tls ? 443 : 80;
    const std::string rest = url.substr(schemeEnd + 3, url.find('#') - (schemeEnd + 3));   // no fragment
    const std::size_t authorityEnd = std::min(rest.find_first_of("/?"), rest.size());
    const std::string hostport = rest.substr(0, authorityEnd);
    if (hostport.find('@') != std::string::npos)
        throw KiritoError("URL contains a user name: pass it in the 'auth' option instead");
    u.path = rest.substr(authorityEnd);
    if (u.path.empty() || u.path[0] == '?') u.path.insert(0, "/");
    auto [host, portStr] = splitHostPort(hostport, url);
    u.host = host.empty() || host.front() != '[' ? host : host.substr(1, host.size() - 2);
    if (!portStr.empty()) {
        // Validate explicitly so a non-numeric/out-of-range port gives a clear error rather than a raw
        // std::stoi exception ("stoi") or silent truncation.
        if (portStr.find_first_not_of("0123456789") != std::string::npos)
            throw KiritoError("invalid port in URL '" + url + "': '" + portStr + "'");
        long pn = 0;
        for (char c : portStr) { pn = pn * 10 + (c - '0'); if (pn > 65535) break; }
        if (pn < 1 || pn > 65535) throw KiritoError("port out of range in URL '" + url + "': " + portStr);
        u.port = static_cast<int>(pn);
    }
    return u;
}
// The value for the HTTP `Host:` header: the host re-bracketed if it is an IPv6 literal, plus `:port`
// whenever the port is not the scheme default (80 http / 443 https) — strict vhost routers need both.
inline std::string hostHeader(const Url& u) {
    std::string h = u.host.find(':') != std::string::npos ? "[" + u.host + "]" : u.host;
    if (u.port != (u.tls ? 443 : 80)) h += ":" + std::to_string(u.port);
    return h;
}

// --- URL helpers (urllib.parse style) --------------------------------------------------------
// Percent-encode all but the RFC 3986 "unreserved" set (the quote default).
inline std::string percentEncode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 0xF];
        }
    }
    return out;
}
// Decode %XX escapes (and '+' as space, matching query-string decoding). Malformed escapes pass
// through literally.
inline std::string percentDecode(const std::string& s) {
    auto val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int hi = val(s[i + 1]), lo = val(s[i + 2]);
            if (hi >= 0 && lo >= 0) { out += static_cast<char>(hi * 16 + lo); i += 2; continue; }
            out += s[i];
        } else if (s[i] == '+') {
            out += ' ';
        } else {
            out += s[i];
        }
    }
    return out;
}

// A general URL split (any scheme), unlike parseUrl which is HTTP-specific.
struct UrlParts { std::string scheme, host, port, path, query, fragment; };
inline UrlParts splitUrl(const std::string& url) {
    UrlParts p;
    std::string rest = url;
    const std::size_t sc = schemeLength(url);
    if (sc != 0 && url.compare(sc, 3, "://") == 0) { p.scheme = url.substr(0, sc); rest = url.substr(sc + 3); }
    std::size_t hash = rest.find('#');
    if (hash != std::string::npos) { p.fragment = rest.substr(hash + 1); rest = rest.substr(0, hash); }
    std::size_t q = rest.find('?');
    if (q != std::string::npos) { p.query = rest.substr(q + 1); rest = rest.substr(0, q); }
    std::size_t slash = rest.find('/');
    std::string hostport = slash == std::string::npos ? rest : rest.substr(0, slash);
    p.path = slash == std::string::npos ? "" : rest.substr(slash);
    // Strip any "user:pass@" userinfo so it doesn't mangle host/port (urlsplit excludes
    // userinfo from hostname/port). The authority host is everything after the LAST '@'.
    std::size_t at = hostport.rfind('@');
    if (at != std::string::npos) hostport = hostport.substr(at + 1);
    std::tie(p.host, p.port) = splitHostPort(hostport, url);
    return p;
}

// Drop the `.` and `..` segments of an absolute path (RFC 3986 section 5.2.4).
inline std::string removeDotSegments(const std::string& path) {
    std::string out;
    for (std::size_t at = 0; at < path.size();) {       // path[at] is the '/' that starts a segment
        const std::size_t end = std::min(path.find('/', at + 1), path.size());
        const std::string segment = path.substr(at + 1, end - at - 1);
        const bool dots = segment == "." || segment == "..";
        if (segment == "..") out.erase(std::min(out.rfind('/'), out.size()));
        if (!dots) out += "/" + segment;
        else if (end == path.size()) out += "/";
        at = end;
    }
    return out;
}

// An absolute URL split around its path: scheme and authority, the path, then query and fragment.
struct UrlPath { std::string head, path, tail; };
inline UrlPath splitAtPath(const std::string& url) {
    const std::size_t scheme = schemeLength(url);
    const std::size_t authority = url.compare(scheme + 1, 2, "//") == 0 ? scheme + 3 : scheme + 1;
    const std::size_t pathAt = std::min(url.find_first_of("/?#", authority), url.size());
    const std::size_t queryAt = std::min(url.find_first_of("?#", pathAt), url.size());
    return {url.substr(0, pathAt), url.substr(pathAt, queryAt - pathAt), url.substr(queryAt)};
}

// An absolute URL without the dot segments of its path (RFC 3986 section 5.2.2 applies
// remove_dot_segments to an absolute or network-path reference too). A rootless path ("http:g")
// has no segments to resolve and is kept.
inline std::string withoutDotSegments(const std::string& url) {
    const UrlPath parts = splitAtPath(url);
    if (parts.path.empty() || parts.path[0] != '/') return url;
    return parts.head + removeDotSegments(parts.path) + parts.tail;
}

// Resolve a redirect's Location against the absolute request URL (RFC 3986 section 5.2).
inline std::string resolveUrl(const std::string& base, const std::string& loc) {
    const std::size_t scheme = schemeLength(base);
    const std::size_t pathAt = std::min(base.find_first_of("/?#", scheme + 3), base.size());
    const std::size_t queryAt = std::min(base.find_first_of("?#", pathAt), base.size());
    if (schemeLength(loc) != 0) return withoutDotSegments(loc);
    if (loc.compare(0, 2, "//") == 0) return withoutDotSegments(base.substr(0, scheme + 1) + loc);
    if (loc.empty() || loc[0] == '#') return base.substr(0, base.find('#')) + loc;
    if (loc[0] == '?') return base.substr(0, queryAt) + loc;
    const std::size_t locPathEnd = std::min(loc.find_first_of("?#"), loc.size());
    std::string path = loc.substr(0, locPathEnd);
    if (path[0] != '/') {
        const std::string basePath = base.substr(pathAt, queryAt - pathAt);
        path = (basePath.empty() ? "/" : basePath.substr(0, basePath.rfind('/') + 1)) + path;
    }
    return base.substr(0, pathAt) + removeDotSegments(path) + loc.substr(locPathEnd);
}

// Append a query string to a URL, before its fragment.
inline std::string withQuery(const std::string& url, const std::string& query) {
    if (query.empty()) return url;
    const std::size_t fragmentAt = std::min(url.find('#'), url.size());
    const bool hasQuery = url.find('?') < fragmentAt;
    return url.substr(0, fragmentAt) + (hasQuery ? "&" : "?") + query + url.substr(fragmentAt);
}

// Which credentials a redirect from `from` to `to` must NOT carry (NET-1). Mirrors requests'
// should_strip_auth: the Authorization header is dropped when the hostname changes, or when the
// port/scheme changes — EXCEPT a same-host http->https upgrade on the standard ports, which keeps it.
// A Cookie header is dropped only when the HOSTNAME changes (cookies are host-scoped, not port- or
// scheme-scoped, per RFC 6265). Pure + side-effect-free so the policy is unit-testable without a
// live server. (Ports here are already the scheme default 80/443 when the URL omitted one.)
struct RedirectScope { bool dropAuth; bool dropCookies; };
inline RedirectScope redirectScope(const Url& from, const Url& to) {
    bool hostnameChanged = asciiLower(to.host) != asciiLower(from.host);
    bool stdUpgrade = !from.tls && from.port == 80 && to.tls && to.port == 443;  // http->https, std ports
    bool stripAuth = hostnameChanged ||
                     (!stdUpgrade && (from.port != to.port || from.tls != to.tls));
    return {stripAuth, hostnameChanged};
}

// The number of bytes that a chunk's size line announces.
inline std::size_t chunkSize(std::string line) {
    line = line.substr(0, line.find(';'));                          // an extension
    line = line.substr(0, line.find_last_not_of(" \t") + 1);
    if (line.empty()) throw KiritoError("HTTP response body: malformed chunk");
    uint64_t size = 0;
    for (char c : line) {
        const int digit = hexDigitValue(c);
        if (digit < 0) throw KiritoError("HTTP response body: malformed chunk");
        size = size * 16 + static_cast<uint64_t>(digit);   // cannot wrap: it stops at the limit below
        // no response may exceed the limit, so a larger chunk can never arrive whole
        if (size > kMaxRecvAll)
            throw KiritoError("HTTP response body: chunk size '" + line + "' is beyond the 256 MiB response limit");
    }
    return static_cast<std::size_t>(size);
}

// Decode a chunked transfer-encoded body. The last chunk has size 0: a body without one was cut short.
inline std::string dechunk(const std::string& body) {
    std::string out;
    std::size_t at = 0;
    for (;;) {
        const std::size_t eol = body.find("\r\n", at);
        if (eol == std::string::npos) break;
        const std::size_t size = chunkSize(body.substr(at, eol - at));
        if (size == 0) return out;
        at = eol + 2;
        if (size + 2 > body.size() - at) break;
        if (body.compare(at + size, 2, "\r\n") != 0) throw KiritoError("HTTP response body: malformed chunk");
        out.append(body, at, size);
        at += size + 2;
    }
    throw KiritoError("HTTP response body: the connection closed before the last chunk");
}

inline std::string decodeBody(const std::string& body, const std::string& enc) {
    // Route through the SSOT validating decoders so a corrupt HTTP body is rejected exactly as
    // gzip.decompress / zlib.decompress reject it — over plain HTTP this app-layer checksum is the
    // only integrity guard, so silently trusting a CRC/Adler mismatch is a real data-corruption path.
    if (enc == "gzip" || enc == "x-gzip") return gzipfmt::decompress(body);   // verifies CRC-32 + ISIZE
    if (enc == "deflate") {
        // Content-Encoding "deflate" is officially zlib-wrapped (RFC 1950) but many servers send RAW
        // DEFLATE (RFC 1951). Distinguish by the zlib header: a zlib stream starts with CMF/FLG where
        // CMF's low nibble is 8 (deflate) and (CMF<<8 | FLG) % 31 == 0. When zlib-wrapped, validate the
        // Adler-32 trailer via zlibDecompress; the headerless-raw case is a genuine external-interop
        // fallback (RFC 1951 carries no checksum), not a self-inflicted swallow of our own errors.
        if (body.size() >= 2) {
            unsigned cmf = static_cast<unsigned char>(body[0]);
            unsigned flg = static_cast<unsigned char>(body[1]);
            if ((cmf & 0x0F) == 8 && ((cmf << 8 | flg) % 31) == 0)
                return deflate::zlibDecompress(body);   // verifies Adler-32
        }
        return deflate::inflate(body);
    }
    return body;
}

inline std::string trimmed(const std::string& s) {
    const std::size_t first = s.find_first_not_of(" \t");
    return first == std::string::npos ? "" : s.substr(first, s.find_last_not_of(" \t") + 1 - first);
}

// Undo the codings a Transfer-Encoding or Content-Encoding value lists (`gzip, deflate`), the last applied first.
// `chunked` is the framing (frameBody) and `identity` changes nothing. A coding we recognise but cannot decode
// (corrupt / truncated compressed data) is a real failure: it throws rather than hand back still-compressed
// bytes as if they were the body. A coding we do not know at all is not a failure: the body is returned as that
// coding left it, and the codings applied before it stay too.
// The codings a Transfer-Encoding or Content-Encoding value lists, in the order they were applied, lowercase.
inline std::vector<std::string> codingList(const std::string& codings) {
    std::vector<std::string> list;
    for (std::size_t at = 0; at <= codings.size();) {
        const std::size_t comma = std::min(codings.find(',', at), codings.size());
        std::string coding = asciiLower(trimmed(codings.substr(at, comma - at)));
        if (!coding.empty()) list.push_back(std::move(coding));
        at = comma + 1;
    }
    return list;
}
inline std::string undoCodings(std::string body, const std::string& codings, const char* header) {
    const std::vector<std::string> list = codingList(codings);
    for (auto coding = list.rbegin(); coding != list.rend(); ++coding) {
        if (*coding == "chunked" || *coding == "identity") continue;
        if (*coding != "gzip" && *coding != "x-gzip" && *coding != "deflate") break;
        if (body.empty()) continue;
        try {
            body = decodeBody(body, *coding);
        } catch (const std::exception& e) {
            throw KiritoError(std::string("HTTP response body: could not decode ") + header + " '" + *coding + "' (" +
                              e.what() + ")");
        }
    }
    return body;
}

// A parsed HTTP response.
struct HttpResult {
    int status = 0;
    std::string reason;
    std::vector<std::pair<std::string, std::string>> headers;  // original case, in order
    std::string body;
    std::string finalUrl;

    std::string header(const std::string& name) const {  // case-insensitive lookup
        std::string lc = asciiLower(name);
        for (const auto& [k, v] : headers) if (asciiLower(k) == lc) return v;
        return "";
    }
};

// What arrived until the peer closed the connection. `properlyClosed` is false if a TLS peer did so
// without the close alert; someone on the path may then have cut the data.
struct RawResponse {
    std::string bytes;
    bool properlyClosed = true;
};

// Parse a status line and the header lines after it. Both are text a String will hold, so they must be UTF-8, which
// is checked before any of it reaches a message: `url` names the server in that error.
inline HttpResult parseHead(const std::string& head, const std::string& url) {
    HttpResult r;
    const std::size_t statusEnd = std::min(head.find("\r\n"), head.size());
    const std::string statusLine = head.substr(0, statusEnd);
    const std::size_t code = statusLine.find(' ') + 1;
    const auto digit = [&](std::size_t i) {
        return i < statusLine.size() && statusLine[i] >= '0' && statusLine[i] <= '9';
    };
    if (statusLine.compare(0, 5, "HTTP/") != 0 || code == 0 || !digit(code) || !digit(code + 1) || !digit(code + 2) ||
        (statusLine.size() > code + 3 && statusLine[code + 3] != ' '))
        throw KiritoError("not an HTTP response");
    r.status = std::atoi(statusLine.c_str() + code);
    if (statusLine.size() > code + 3) r.reason = outsideText(statusLine.substr(code + 4), "the HTTP status line from " + url, code + 4);
    for (std::size_t at = statusEnd + 2; at < head.size();) {
        const std::size_t eol = std::min(head.find("\r\n", at), head.size());
        const std::string line = head.substr(at, eol - at);
        const std::size_t colon = line.find(':');
        if (!line.empty() && (line[0] == ' ' || line[0] == '\t') && !r.headers.empty()) {
            // An obsolete line folding continues the value above; RFC 9112 section 5.2 has a client replace the
            // fold with a space (the rest of the value would otherwise be lost).
            auto& [name, value] = r.headers.back();
            const std::string more = outsideText(trimmed(line), "the HTTP header '" + name + "' from " + url, 0);
            if (!more.empty()) value += (value.empty() ? "" : " ") + more;
        } else if (colon != std::string::npos) {
            std::string name = outsideText(line.substr(0, colon), "an HTTP header name from " + url, 0);
            std::string value = outsideText(trimmed(line.substr(colon + 1)), "the HTTP header '" + name + "' from " + url, 0);
            r.headers.emplace_back(std::move(name), std::move(value));
        }
        at = eol + 2;
    }
    return r;
}

inline std::optional<uint64_t> contentLength(const HttpResult& r) {
    std::optional<uint64_t> length;
    for (const auto& [name, value] : r.headers) {
        if (asciiLower(name) != "content-length") continue;
        const bool number = !value.empty() && value.size() <= 18 &&
                            value.find_first_not_of("0123456789") == std::string::npos;
        const uint64_t n = number ? std::strtoull(value.c_str(), nullptr, 10) : 0;
        if (!number || (length && *length != n))
            throw KiritoError("HTTP response: invalid Content-Length '" + value + "'");
        length = n;
    }
    return length;
}

// The body as its framing delimits it (RFC 9112 section 6.3). A Transfer-Encoding overrides a Content-Length: the
// body is chunked if `chunked` is the last transfer coding, and otherwise ends with the connection. A body that is
// shorter than announced was cut on the way.
inline std::string frameBody(const HttpResult& r, std::string body, bool properlyClosed) {
    const std::vector<std::string> transfer = codingList(r.header("transfer-encoding"));
    if (!transfer.empty() && transfer.back() == "chunked") return dechunk(body);
    const std::optional<uint64_t> length = transfer.empty() ? contentLength(r) : std::nullopt;
    if (length && body.size() < *length)
        throw KiritoError("HTTP response body: the connection closed after " + std::to_string(body.size()) + " of " +
                          std::to_string(*length) + " bytes");
    if (length) body.resize(static_cast<std::size_t>(*length));
    else if (!properlyClosed)
        throw KiritoError("HTTP response body: the TLS connection was cut, so the body may be incomplete");
    return body;
}

// Parse a raw HTTP/1.1 response: status line, headers, and the entity body (de-chunked and
// decompressed as the response's own headers direct). `head`: it answers a HEAD request.
inline HttpResult parseRaw(const RawResponse& raw, bool head, const std::string& url) {
    HttpResult r;
    std::size_t at = 0;
    do {   // 1xx responses (except 101, which is final) only announce the real one
        const std::size_t headEnd = raw.bytes.find("\r\n\r\n", at);
        if (headEnd == std::string::npos)
            throw KiritoError(at == raw.bytes.size() ? "HTTP response: the connection closed without one"
                                                     : "HTTP response: the connection closed within the headers");
        r = parseHead(raw.bytes.substr(at, headEnd - at), url);
        at = headEnd + 4;
    } while (r.status / 100 == 1 && r.status != 101);
    // These responses end at the blank line after the headers, whatever their headers say about a body
    // and whatever bytes follow (RFC 9112 section 6.3).
    if (head || r.status == 101 || r.status == 204 || r.status == 304) return r;
    std::string body = raw.bytes.substr(at);
    body = frameBody(r, std::move(body), raw.properlyClosed);
    body = undoCodings(std::move(body), r.header("transfer-encoding"), "Transfer-Encoding");
    r.body = undoCodings(std::move(body), r.header("content-encoding"), "Content-Encoding");
    return r;
}

// A cookie of one request and the redirects that follow it.
struct Cookie {
    std::string name, value;
    std::string host;          // the only host it is sent to
    bool secure = false;       // sent over https only
    bool fromServer = false;
    bool expired = false;      // the server deleted it
};

// Whether an Expires attribute ("Thu, 01 Jan 1970 00:00:00 GMT", in old servers "01-Jan-70") is in the
// past. A date that cannot be read is ignored, as RFC 6265 says. Section 5.1.1 reads a year below 100 as
// 19xx from 70 and 20xx below it, and ignores a year before 1601.
inline bool isPastDate(std::string date) {
    std::replace(date.begin(), date.end(), '-', ' ');
    std::istringstream in(date);
    in.imbue(std::locale::classic());
    std::tm t{};
    in >> std::get_time(&t, "%a, %d %b %Y %H:%M:%S");
    if (in.fail()) return false;
    int fullYear = t.tm_year + 1900;
    if (fullYear >= 0 && fullYear < 100) fullYear += fullYear < 70 ? 2000 : 1900;
    if (fullYear < 1601) return false;
    using namespace std::chrono;
    const sys_days day = year{fullYear} / (t.tm_mon + 1) / t.tm_mday;
    // compared in seconds: a date far ahead does not fit in the nanoseconds of the clock
    return day + hours{t.tm_hour} + minutes{t.tm_min} + seconds{t.tm_sec} <= floor<seconds>(system_clock::now());
}

// Parse a Set-Cookie header of `host`; nothing if it has no name, or a control character (RFC 6265bis
// says to ignore such a cookie: it could inject a header line when sent back).
inline std::optional<Cookie> parseSetCookie(const std::string& header, const std::string& host) {
    const auto isControl = [](char c) { return (static_cast<unsigned char>(c) < 0x20 && c != '\t') || c == 0x7F; };
    if (std::any_of(header.begin(), header.end(), isControl)) return std::nullopt;
    std::vector<std::pair<std::string, std::string>> parts;
    for (std::size_t at = 0; at <= header.size();) {
        const std::size_t end = std::min(header.find(';', at), header.size());
        const std::string part = header.substr(at, end - at);
        const std::size_t eq = part.find('=');
        parts.emplace_back(trimmed(part.substr(0, eq)), eq == std::string::npos ? "" : trimmed(part.substr(eq + 1)));
        at = end + 1;
    }
    Cookie c{parts[0].first, parts[0].second, host};
    if (c.name.empty() || header.substr(0, header.find(';')).find('=') == std::string::npos) return std::nullopt;
    c.fromServer = true;
    std::optional<bool> byMaxAge;      // Max-Age has precedence over Expires
    for (std::size_t i = 1; i < parts.size(); ++i) {
        const std::string attribute = asciiLower(parts[i].first);
        const std::string& v = parts[i].second;
        const bool negative = !v.empty() && v[0] == '-';
        if (attribute == "secure") c.secure = true;
        else if (attribute == "expires") c.expired = isPastDate(v);
        else if (attribute == "max-age" && v.size() > (negative ? 1 : 0) &&
                 v.find_first_not_of("0123456789", negative ? 1 : 0) == std::string::npos)
            byMaxAge = negative || v.find_first_not_of('0') == std::string::npos;
    }
    c.expired = byMaxAge.value_or(c.expired);
    return c;
}

inline void storeCookie(std::vector<Cookie>& jar, Cookie c) {
    for (Cookie& old : jar)
        if (old.name == c.name && old.host == c.host) { old = std::move(c); return; }
    jar.push_back(std::move(c));
}

// An RFC 9110 token: what a method or a header name may be. Anything else could split the request line.
inline bool isToken(const std::string& s) {
    static constexpr std::string_view kSymbols = "!#$%&'*+-.^_`|~";
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) {
        return isAsciiAlnum(c) || kSymbols.find(c) != std::string_view::npos;
    });
}

// Open a connected TCP socket to the URL's host:port, or throw. Family-agnostic (AF_UNSPEC): tries
// each address getaddrinfo returns, so an IPv6 host — http://[::1]:8080/ — connects as readily as IPv4.
inline netcompat::socket_t dialTcp(const Url& u, double timeout = 0.0) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;          // IPv4 or IPv6, whichever the host has
    hints.ai_socktype = SOCK_STREAM;
    std::string lookupErr;
    const AddrList res = lookup(u.host, std::to_string(u.port), hints, lookupErr);
    if (u.host.empty() || !res) throw KiritoError("could not resolve host '" + u.host + "'");
    netcompat::socket_t fd = netcompat::kInvalidSocket;
    std::string lastErr;
    bool timedOut = false;   // of the last address tried
    for (const addrinfo* ai = res.get(); ai; ai = ai->ai_next) {
        fd = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (!netcompat::isValid(fd)) { lastErr = netcompat::lastError(); timedOut = false; continue; }
        // `timeout` bounds the connect too (not just send/recv): a black-hole host would otherwise
        // hang for the OS default regardless of the request timeout.
        const auto result = netcompat::connectWithTimeout(fd, ai->ai_addr, static_cast<socklen_t>(ai->ai_addrlen), timeout);
        if (result == netcompat::ConnectResult::connected) break;
        lastErr = netcompat::lastError();
        timedOut = result == netcompat::ConnectResult::timedOut;
        netcompat::closeSocket(fd);
        fd = netcompat::kInvalidSocket;
    }
    if (!netcompat::isValid(fd) && timedOut) throw timedOutError("connect to " + u.host, timeout);
    if (!netcompat::isValid(fd))
        throw KiritoError("could not connect to " + u.host + ": " + (lastErr.empty() ? "no usable address" : lastErr));
    return fd;
}

#ifdef KIRITO_ENABLE_TLS
#ifdef _WIN32
// Populate an SSL_CTX's trust store from the Windows system "ROOT" certificate store (the same trust
// curl/browsers use). OpenSSL on Windows ships no default CA bundle, so without this every HTTPS
// verify would fail the handshake with "unable to get local issuer certificate".
inline void addWindowsRootCerts(SSL_CTX* ctx) {
    HCERTSTORE sys = CertOpenSystemStoreA(0, "ROOT");
    if (!sys) return;
    X509_STORE* store = SSL_CTX_get_cert_store(ctx);
    PCCERT_CONTEXT cert = nullptr;
    while ((cert = CertEnumCertificatesInStore(sys, cert)) != nullptr) {
        const unsigned char* der = cert->pbCertEncoded;
        X509* x = d2i_X509(nullptr, &der, static_cast<long>(cert->cbCertEncoded));
        if (x) { X509_STORE_add_cert(store, x); X509_free(x); }
    }
    CertCloseStore(sys, 0);
}
#endif

// Perform a CLIENT TLS handshake over an already-connected fd. `host` drives SNI and (when `verify`)
// hostname verification; pass an empty host to skip both (an IP-only peer with verify=False). On
// success returns the new SSL + its SSL_CTX via out-params (the caller owns and must free both); on
// failure it frees whatever it allocated and throws — it never closes `fd` (the caller owns that).
// Shared by the HTTP/HTTPS client and by Socket.starttls so the two can't drift.
inline void tlsClientHandshake(netcompat::socket_t fd, const std::string& host, bool verify, double timeout,
                               SSL*& sslOut, SSL_CTX*& ctxOut) {
    static bool inited = [] { SSL_library_init(); SSL_load_error_strings(); return true; }();
    (void)inited;
    SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) throw KiritoError("SSL_CTX_new failed");
    if (verify) {
        SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);
        SSL_CTX_set_default_verify_paths(ctx);   // Unix CA dirs + the SSL_CERT_FILE / SSL_CERT_DIR env vars
#ifdef _WIN32
        addWindowsRootCerts(ctx);                // and the Windows system trust store
#endif
    }
    SSL* ssl = SSL_new(ctx);
    SSL_set_fd(ssl, static_cast<int>(fd));
    if (!host.empty()) SSL_set_tlsext_host_name(ssl, host.c_str());  // SNI
    if (verify && !host.empty()) {
        SSL_set_hostflags(ssl, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
        SSL_set1_host(ssl, host.c_str());
    }
    ERR_clear_error();   // SSL_get_error reports a leftover error as the error of this handshake
    if (const int rc = SSL_connect(ssl); rc != 1) {
        const std::string who = "TLS handshake" + (host.empty() ? std::string() : " with " + host);
        if (timeout > 0 && tlsStalled(SSL_get_error(ssl, rc))) {
            SSL_free(ssl); SSL_CTX_free(ctx);
            throw timedOutError(who, timeout);
        }
        long vr = SSL_get_verify_result(ssl);
        unsigned long e = ERR_peek_last_error();
        std::string why;
        if (vr != X509_V_OK) why = std::string(": ") + X509_verify_cert_error_string(vr);
        if (vr == X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT || vr == X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT_LOCALLY ||
            vr == X509_V_ERR_UNABLE_TO_VERIFY_LEAF_SIGNATURE || vr == X509_V_ERR_DEPTH_ZERO_SELF_SIGNED_CERT ||
            vr == X509_V_ERR_SELF_SIGNED_CERT_IN_CHAIN)
            why += " (no trusted CA found; set the SSL_CERT_FILE env var to a CA bundle, or pass verify=False)";
        if (vr == X509_V_OK && e) { char b[256]; ERR_error_string_n(e, b, sizeof(b)); why = std::string(": ") + b; }
        SSL_free(ssl); SSL_CTX_free(ctx);
        throw KiritoError(who + " failed" + why);
    }
    if (verify && SSL_get_verify_result(ssl) != X509_V_OK) {
        SSL_shutdown(ssl); SSL_free(ssl); SSL_CTX_free(ctx);
        throw KiritoError("TLS certificate verification failed" +
                          (host.empty() ? std::string() : " for " + host) + " (pass verify=False to skip)");
    }
    sslOut = ssl; ctxOut = ctx;
}

// The TLS session of one HTTP exchange.
struct TlsSession {
    SSL* ssl = nullptr;
    SSL_CTX* ctx = nullptr;
    TlsSession(netcompat::socket_t fd, const std::string& host, bool verify, double timeout) {
        tlsClientHandshake(fd, host, verify, timeout, ssl, ctx);
    }
    ~TlsSession() { SSL_shutdown(ssl); SSL_free(ssl); SSL_CTX_free(ctx); }
    TlsSession(const TlsSession&) = delete;
    TlsSession& operator=(const TlsSession&) = delete;
};

inline RawResponse tlsExchange(netcompat::socket_t fd, const Url& u, const std::string& request, bool verify,
                               double timeout) {
    const TlsSession session(fd, u.host, verify, timeout);
    tlsSendAll(session.ssl, request, timeout);
    RawResponse raw;
    char buf[4096];
    for (;;) {
        const int n = tlsRead(session.ssl, buf, sizeof(buf));
        if (n > 0) {
            raw.bytes.append(buf, static_cast<std::size_t>(n));
            // Bound the response like the plain-TCP recvAll path, so a chatty HTTPS server can't OOM us.
            if (raw.bytes.size() > kMaxRecvAll) throw KiritoError("HTTPS response exceeds the size limit");
            continue;
        }
        const int err = SSL_get_error(session.ssl, n);
        if (timeout > 0 && tlsStalled(err)) throw timedOutError("recv", timeout);
        // Many servers just close the connection. That is fine if the framing shows a complete body, so
        // the decision is the parser's.
        raw.properlyClosed = err == SSL_ERROR_ZERO_RETURN;
        return raw;
    }
}
#endif

// Send request bytes and read the full response: over plain TCP, or over TLS (with optional peer
// verification) when built with KIRITO_ENABLE_TLS. `timeout` (seconds, 0 = none) bounds each step.
inline RawResponse httpExchange(const Url& u, const std::string& request, double timeout, bool verify) {
#ifndef KIRITO_ENABLE_TLS
    (void)verify;
    if (u.tls)
        throw KiritoError("https requires building with KIRITO_ENABLE_TLS (OpenSSL); use http:// otherwise");
#endif
    struct Connection {
        netcompat::socket_t fd;
        ~Connection() { netcompat::closeSocket(fd); }
    };
    const Connection c{dialTcp(u, timeout)};
    if (!netcompat::setIoTimeout(c.fd, timeout)) throw KiritoError("settimeout failed: " + netcompat::lastError());
#ifdef KIRITO_ENABLE_TLS
    if (u.tls) return tlsExchange(c.fd, u, request, verify, timeout);
#endif
    sendAll(c.fd, request, timeout);
    return {recvAll(c.fd, timeout, "recv")};
}

}  // namespace net

// A rich HTTP response value (requests-style). Exposes status/reason/ok/url/text/headers/cookies
// attributes, a json()/raiseforstatus()/header() method set, and Dict-style ["status"]/["body"]
// indexing for convenience.
class ResponseVal : public NativeClass<ResponseVal> {
public:
    static constexpr const char* kTypeName = "Response";
    std::vector<std::string> inspectMembers() const override {
        return {"status: Integer", "statuscode: Integer", "reason: String", "ok: Bool", "url: String", "text: String", "body: String", "content: Bytes", "headers: Dict", "cookies: Dict", "json()", "header(name, default) -> String", "raiseforstatus()"};
    }
    int status = 0;
    std::string reason, url, body;
    Handle headersH{}, cookiesH{};  // Dicts (headers in original case; cookies name->value)

    void children(std::vector<Handle>& out) const override { out.push_back(headersH); out.push_back(cookiesH); }
    std::size_t nativeBytes() const override { return reason.size() + url.size() + body.size(); }
    std::string str(StringifyCtx&) const override { return "<Response [" + std::to_string(status) + "]>"; }
    // The body as text; `content` gives its bytes as they are.
    std::string bodyText() const { return outsideText(body, "the HTTP response from " + url, 0); }
    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override;
    // Dict-style indexing for convenience: r["status"]/r["body"]/... map to the same fields as the
    // attributes, so a Response can be consumed like a Dict.
    Handle getItem(KiritoVM& vm, std::span<const Handle> keys) override {
        if (keys.size() != 1) throw KiritoError("Response indexing takes a single string key");
        const Object& k = vm.arena().deref(keys[0]);
        if (k.kind() != ValueKind::String) throw KiritoError("Response index must be a String key");
        const std::string& name = static_cast<const StrVal&>(k).value();
        if (auto value = field(vm, name)) return *value;
        throw KiritoError("Response has no field '" + name + "'");
    }
    // The value of a data attribute, the one list behind both `r.name` and `r["name"]`.
    std::optional<Handle> field(KiritoVM& vm, std::string_view name) const {
        if (name == "status" || name == "statuscode") return vm.makeInt(status);
        if (name == "reason") return vm.makeString(reason);
        if (name == "ok") return vm.makeBool(status >= 100 && status < 400);
        if (name == "url") return vm.makeString(url);
        if (name == "text" || name == "body") return vm.makeString(bodyText());
        if (name == "content") return vm.alloc(std::make_unique<BytesVal>(body));   // the raw bytes
        if (name == "headers") return headersH;
        if (name == "cookies") return cookiesH;
        return std::nullopt;
    }
};

// A persistent HTTP session: keeps a cookie jar and default headers across requests (requests.Session
// style). `headers` and `cookies` are mutable Dicts; the verb methods merge them into each request
// and fold any Set-Cookie back into the jar.
class SessionVal : public NativeClass<SessionVal> {
public:
    static constexpr const char* kTypeName = "Session";
    std::vector<std::string> inspectMembers() const override {
        return {"headers: Dict", "cookies: Dict", "get(url, options) -> Response", "post(url, options) -> Response", "put(url, options) -> Response", "delete(url, options) -> Response", "patch(url, options) -> Response", "head(url, options) -> Response", "options(url, options) -> Response", "request(method, url, options) -> Response"};
    }
    Handle headersH{}, cookiesH{};
    // By name, the jar cookies that came from a server, so that one set by a host is not sent to another
    // (the jar itself stays the documented flat name->value Dict, so `.cookies["k"]` still works).
    // A cookie the user put in the jar, also over one of these (then the values differ), is sent
    // everywhere — that is an explicit instruction, not something a server slipped us.
    std::unordered_map<std::string, net::Cookie> fromServers;
    void children(std::vector<Handle>& out) const override { out.push_back(headersH); out.push_back(cookiesH); }
    std::string str(StringifyCtx&) const override { return "<Session>"; }
    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override;
};

namespace net {

// Build a Response value from a parsed result + accumulated cookie jar.
inline Handle makeResponse(KiritoVM& vm, const HttpResult& r, Handle cookiesH) {
    RootScope rs(vm);
    Dict hd(vm);
    for (const auto& [k, v] : r.headers) hd.set(k, Value(vm, v));
    auto resp = std::make_unique<ResponseVal>();
    resp->status = r.status;
    resp->reason = r.reason;
    resp->url = r.finalUrl;
    resp->body = r.body;
    resp->headersH = rs.add(hd.handle());
    resp->cookiesH = cookiesH;
    return vm.alloc(std::move(resp));
}

}  // namespace net

using TextPairs = std::vector<std::pair<std::string, std::string>>;

// The entries of a Dict, rooted in `rs`: turning one into text can run a `_str_` that changes the Dict.
inline std::vector<std::pair<Value, Value>> rootedPairs(KiritoVM& vm, RootScope& rs, Handle dict) {
    auto pairs = Value(vm, dict).pairs();
    for (const auto& [k, v] : pairs) { rs.add(k.handle()); rs.add(v.handle()); }
    return pairs;
}

// The keys and values of a Dict as text.
inline TextPairs textPairs(KiritoVM& vm, Handle dict) {
    RootScope rs(vm);
    const auto pairs = rootedPairs(vm, rs, dict);
    TextPairs out;
    out.reserve(pairs.size());
    for (const auto& [k, v] : pairs) {
        std::string key = k.str();
        out.emplace_back(std::move(key), v.str());
    }
    return out;
}

// application/x-www-form-urlencoded (`k=v&...`, percent-encoded). The one implementation shared by the
// request body (`data=`), the query string (`params=`), and `urlencode`.
inline std::string formUrlencode(const TextPairs& pairs) {
    std::string out;
    for (const auto& [k, v] : pairs) {
        if (!out.empty()) out += "&";
        out += net::percentEncode(k) + "=" + net::percentEncode(v);
    }
    return out;
}

// A multipart/form-data body for `files`: {field: content} or {field: [filename, content]}.
struct Multipart { std::string body, boundary; };
inline Multipart encodeMultipart(KiritoVM& vm, Handle files) {
    // A field name / filename is placed inside a quoted Content-Disposition parameter, so a raw CR/LF
    // would inject part headers and a bare `"` would truncate the value — reject the former, escape
    // the latter (matches how headers/cookies are CRLF-hardened elsewhere).
    const auto parameter = [](const std::string& s, const char* what) -> std::string {
        std::string out;
        for (char c : s) {
            if (c == '\r' || c == '\n') throw KiritoError(std::string("multipart ") + what + " must not contain CR or LF");
            if (c == '"' || c == '\\') out += '\\';
            out += c;
        }
        return out;
    };
    const auto isContent = [](const Value& v) { return v.isString() || v.isBytes(); };
    RootScope rs(vm);
    std::vector<std::string> parts;
    for (const auto& [k, v] : rootedPairs(vm, rs, files)) {
        const std::string field = k.str();
        std::string filename = field;
        Value content = v;
        if (v.kind() == ValueKind::List && List(vm, v.handle()).size() == 2) {
            const auto& elems = static_cast<const ListVal&>(vm.arena().deref(v.handle())).elems;
            const Value name(vm, elems[0]);
            content = Value(vm, elems[1]);
            if (name.isString()) filename = name.asStringRef();
            else content = Value(vm, vm.none());
        }
        if (!isContent(content))
            throw KiritoError("net: option 'files' must map '" + field +
                              "' to a String, a Bytes or [filename, content]");
        // separate statements: the order of evaluation inside one expression is unspecified, and the
        // field name must be checked (and reported) before the filename that defaults to it
        const std::string quotedField = parameter(field, "field name");
        const std::string quotedFilename = parameter(filename, "filename");
        parts.push_back("Content-Disposition: form-data; name=\"" + quotedField + "\"; filename=\"" + quotedFilename +
                        "\"\r\nContent-Type: application/octet-stream\r\n\r\n" +
                        argStringOrBytes(vm, content.handle(), "files"));
    }
    // Content that held the boundary would end its part and could add form fields of its own.
    Multipart out;
    do {
        out.boundary = "kirito-" + toHexLower(secureRandomBytes(16, "multipart boundary"));
    } while (std::any_of(parts.begin(), parts.end(), [&](const std::string& part) {
        return part.find(out.boundary) != std::string::npos;
    }));
    for (const std::string& part : parts) out.body += "--" + out.boundary + "\r\n" + part + "\r\n";
    out.body += "--" + out.boundary + "--\r\n";
    return out;
}

// The `options` Dict of a request, checked and converted.
struct HttpOptions {
    TextPairs headers, params, cookies;
    std::string body, contentType;      // from data, json or files
    std::string authorization;
    // Bounds the connect and each send/recv, so a stalled or black-holed host fails cleanly while a
    // slow-but-progressing transfer is unaffected; 0 = no limit.
    double timeout = 10.0;
    bool verify = true;
    bool allowRedirects = true;
    int64_t maxRedirects = 10;
};

// The one list of option names, and what each accepts. A name or type that were ignored would hide a typo;
// in `verify` or `timeout` that is dangerous.
struct HttpOptionSpec {
    const char* name;
    const char* type;
    bool (*accepts)(const Value&);
};
inline constexpr HttpOptionSpec kHttpOptions[] = {
    {"headers", "a Dict", [](const Value& v) { return v.isDict(); }},
    {"params", "a Dict", [](const Value& v) { return v.isDict(); }},
    {"data", "a String, a Bytes or a Dict", [](const Value& v) { return v.isString() || v.isBytes() || v.isDict(); }},
    {"json", "a value that JSON can represent", [](const Value&) { return true; }},
    {"files", "a Dict", [](const Value& v) { return v.isDict(); }},
    {"auth", "[user, password] with two Strings", [](const Value& v) {
         if (v.kind() != ValueKind::List) return false;
         const List pair(v.vm(), v.handle());
         return pair.size() == 2 && (*pair.begin()).isString() && (*++pair.begin()).isString();
     }},
    {"cookies", "a Dict", [](const Value& v) { return v.isDict(); }},
    {"timeout", "a number of seconds", [](const Value& v) { return v.isNumber(); }},
    {"allowredirects", "a Bool", [](const Value& v) { return v.isBool(); }},
    {"maxredirects", "an Integer", [](const Value& v) { return v.isInt(); }},
    {"verify", "a Bool", [](const Value& v) { return v.isBool(); }},
};

inline void checkHttpOption(const Value& key, const Value& value) {
    const std::string name = key.str();
    const auto* spec = std::find_if(std::begin(kHttpOptions), std::end(kHttpOptions),
                                    [&](const HttpOptionSpec& s) { return key.isString() && name == s.name; });
    if (spec == std::end(kHttpOptions)) {
        std::string valid;
        for (const HttpOptionSpec& s : kHttpOptions) valid += (valid.empty() ? "" : ", ") + std::string(s.name);
        throw KiritoError("net: unknown option '" + name + "' (valid: " + valid + ")");
    }
    if (!value.isNone() && !spec->accepts(value))
        throw KiritoError("net: option '" + name + "' must be " + spec->type + ", got " + value.typeName());
}

// Check and convert a request's `options`: a Dict, or None. An option that is None counts as absent.
inline HttpOptions parseHttpOptions(KiritoVM& vm, Handle opts) {
    HttpOptions o;
    const Value options(vm, opts);
    if (options.isNone()) return o;
    if (!options.isDict()) throw KiritoError("net: options must be a Dict, got " + options.typeName());
    RootScope rs(vm);
    std::unordered_map<std::string, Value> given;
    for (const auto& [k, v] : rootedPairs(vm, rs, opts)) {
        checkHttpOption(k, v);
        if (!v.isNone()) given.emplace(k.str(), v);
    }
    const auto find = [&](const char* name) -> const Value* {
        const auto it = given.find(name);
        return it == given.end() ? nullptr : &it->second;
    };
    const auto pairs = [&](const char* name) {
        const Value* v = find(name);
        return v ? textPairs(vm, v->handle()) : TextPairs{};
    };
    o.headers = pairs("headers");
    o.params = pairs("params");
    o.cookies = pairs("cookies");
    if (const Value* files = find("files")) {
        Multipart m = encodeMultipart(vm, files->handle());
        o.body = std::move(m.body);
        o.contentType = "multipart/form-data; boundary=" + m.boundary;
    } else if (const Value* json = find("json")) {
        fum::unordered_set<const Object*> active;
        json::write(vm, json->handle(), o.body, active);
        o.contentType = "application/json";
    } else if (const Value* data = find("data")) {
        const bool form = data->isDict();
        o.body = form ? formUrlencode(textPairs(vm, data->handle())) : argStringOrBytes(vm, data->handle(), "data");
        o.contentType = form ? "application/x-www-form-urlencoded"
                             : data->isBytes() ? "application/octet-stream" : "text/plain";
    }
    if (const Value* auth = find("auth")) {
        const auto& pair = static_cast<const ListVal&>(vm.arena().deref(auth->handle())).elems;
        o.authorization = "Basic " + base64Encode(Value(vm, pair[0]).asStringRef() + ":" + Value(vm, pair[1]).asStringRef());
    }
    if (const Value* v = find("timeout")) o.timeout = net::checkTimeout(v->asFloat(), "net: option 'timeout'");
    if (const Value* v = find("verify")) o.verify = v->asBool();
    if (const Value* v = find("allowredirects")) o.allowRedirects = v->asBool();
    if (const Value* v = find("maxredirects")) o.maxRedirects = v->asInt();
    if (o.maxRedirects < 0) throw KiritoError("net: option 'maxredirects' must be >= 0");
    return o;
}

// The core HTTP driver: build the request, follow redirects, accumulate cookies in `cookies`, and return
// a Response.
inline Handle performRequest(KiritoVM& vm, std::string method, const std::string& url0, const HttpOptions& o,
                             std::vector<net::Cookie>& cookies) {
    if (!net::isToken(method)) throw KiritoError("invalid HTTP method '" + method + "'");

    // assembled (case-insensitively keyed) request headers, with defaults
    TextPairs hdrs;
    auto setHdr = [&](const std::string& k, const std::string& v) {
        // Reject CR/LF in a header key or value: user-supplied headers/cookies flow here and are written
        // verbatim into the request, so a CRLF would inject extra headers or smuggle a second request
        // (A18-1). Rejection (not encoding) is correct for header fields, matching http.client/requests.
        if (k.find_first_of("\r\n") != std::string::npos || v.find_first_of("\r\n") != std::string::npos)
            throw KiritoError("header contains a control character (CR/LF): '" + k + "'");
        if (!net::isToken(k)) throw KiritoError("invalid header name '" + k + "'");
        std::string lc = net::asciiLower(k);
        for (auto& h : hdrs) if (net::asciiLower(h.first) == lc) { h.second = v; return; }
        hdrs.emplace_back(k, v);
    };
    const auto dropHdr = [&](const char* name) {
        std::erase_if(hdrs, [&](const auto& h) { return net::asciiLower(h.first) == name; });
    };
    setHdr("User-Agent", std::string("kirito/") + kVersion);
    setHdr("Accept", "*/*");
    if (!o.contentType.empty()) setHdr("Content-Type", o.contentType);
    if (!o.authorization.empty()) setHdr("Authorization", o.authorization);
    for (const auto& [k, v] : o.headers) setHdr(k, v);

    for (const net::Cookie& c : cookies) {
        if ((c.name + c.value).find_first_of("\r\n") != std::string::npos)   // they go into a header (A18-1)
            throw KiritoError("cookie contains a control character (CR/LF): '" + c.name + "'");
        if (c.name.empty() || c.name.find_first_of("=;") != std::string::npos || c.value.find(';') != std::string::npos)
            throw KiritoError("invalid cookie '" + c.name + "': a name must not be empty or contain '=' or ';', " +
                              "a value must not contain ';'");
    }

    std::string url = net::withQuery(url0, formUrlencode(o.params));
    std::string body = o.body;
    for (int64_t redirect = 0;; ++redirect) {
        const net::Url u = net::parseUrl(url);
        const std::string host = net::asciiLower(u.host);
        std::string req = method + " " + u.path + " HTTP/1.1\r\nHost: " + net::hostHeader(u) + "\r\n";
        for (const auto& [k, v] : hdrs)
            if (net::asciiLower(k) != "host" && net::asciiLower(k) != "content-length") req += k + ": " + v + "\r\n";
        std::string cookieHdr;
        for (const net::Cookie& c : cookies)
            if (!c.expired && c.host == host && (u.tls || !c.secure))
                cookieHdr += (cookieHdr.empty() ? "" : "; ") + c.name + "=" + c.value;
        if (!cookieHdr.empty()) req += "Cookie: " + cookieHdr + "\r\n";
        req += "Connection: close\r\n";
        // RFC 9110: also an empty body is announced for the methods that define one
        const bool expectsBody = method == "POST" || method == "PUT" || method == "PATCH";
        if (!body.empty() || expectsBody) req += "Content-Length: " + std::to_string(body.size()) + "\r\n";
        req += "\r\n" + body;

        net::HttpResult r = net::parseRaw(net::httpExchange(u, req, o.timeout, o.verify), method == "HEAD", url);
        r.finalUrl = url;
        for (const auto& [k, v] : r.headers)
            if (net::asciiLower(k) == "set-cookie")
                if (auto c = net::parseSetCookie(v, host)) net::storeCookie(cookies, std::move(*c));

        const bool isRedirect = r.status == 301 || r.status == 302 || r.status == 303 ||
                                r.status == 307 || r.status == 308;
        const std::string loc = r.header("location");
        if (!o.allowRedirects || !isRedirect || loc.empty() || redirect >= o.maxRedirects) {
            Dict jar(vm);
            for (const net::Cookie& c : cookies)
                if (!c.expired) jar.set(c.name, Value(vm, c.value));
            return net::makeResponse(vm, r, jar.handle());
        }
        url = net::resolveUrl(url, loc);
        // A redirect must not leak credentials to a DIFFERENT origin or over a downgraded scheme
        // (NET-1: allowredirects is on by default). The policy lives in one testable place.
        const net::RedirectScope scope = net::redirectScope(u, net::parseUrl(url));
        if (scope.dropAuth) dropHdr("authorization");
        if (scope.dropCookies) dropHdr("cookie");
        // RFC 9110 15.4.4: a 303 is followed with GET, or with HEAD when the request was one
        if ((r.status == 303 && method != "HEAD") || ((r.status == 301 || r.status == 302) && method == "POST")) {
            method = "GET";
            body.clear();
            dropHdr("content-type");
        }
    }
}

inline std::vector<net::Cookie> cookiesFor(const std::string& host, const TextPairs& given) {
    std::vector<net::Cookie> out;
    for (const auto& [name, value] : given) net::storeCookie(out, {name, value, host});
    return out;
}

inline Handle netRequest(KiritoVM& vm, const std::string& method, const std::string& url, Handle opts) {
    const HttpOptions o = parseHttpOptions(vm, opts);
    std::vector<net::Cookie> cookies = cookiesFor(net::asciiLower(net::parseUrl(url).host), o.cookies);
    return performRequest(vm, method, url, o, cookies);
}

// A Session request: merge the session's default headers + the cookies scoped to this host into
// `opts`, perform the request, then fold the cookies that servers set back into the jar.
inline Handle sessionDo(KiritoVM& vm, Handle self, const std::string& method, const std::string& url, Handle opts) {
    auto& s = static_cast<SessionVal&>(vm.arena().deref(self));
    HttpOptions o = parseHttpOptions(vm, opts);
    TextPairs headers = textPairs(vm, s.headersH);          // session defaults...
    headers.insert(headers.end(), o.headers.begin(), o.headers.end());   // ...overlaid by per-call headers
    o.headers = std::move(headers);

    // Only this host's cookies travel. Without the origin check, a Session that logged in to one
    // host would hand that host's session cookie to every other host it later talked to — the same
    // leak `net::redirectScope` already refuses to allow across a redirect.
    const std::string host = net::asciiLower(net::parseUrl(url).host);
    std::vector<net::Cookie> cookies;
    for (const auto& [name, value] : textPairs(vm, s.cookiesH)) {
        const auto known = s.fromServers.find(name);
        const bool setByServer = known != s.fromServers.end() && known->second.value == value;
        if (!setByServer) net::storeCookie(cookies, {name, value, host});
        else if (known->second.host == host) net::storeCookie(cookies, {name, value, host, known->second.secure});
    }
    for (net::Cookie& c : cookiesFor(host, o.cookies)) net::storeCookie(cookies, std::move(c));

    RootScope rs(vm);
    const Handle resp = rs.add(performRequest(vm, method, url, o, cookies));
    auto& jar = static_cast<DictVal&>(vm.arena().deref(s.cookiesH));
    for (const net::Cookie& c : cookies) {
        if (!c.fromServer) continue;
        const Handle name = rs.add(vm.makeString(c.name));
        if (!c.expired) {
            jar.set(vm.arena(), name, rs.add(vm.makeString(c.value)));
            s.fromServers.insert_or_assign(c.name, c);
        } else if (const auto known = s.fromServers.find(c.name); known != s.fromServers.end() && known->second.host == c.host) {
            jar.remove(vm.arena(), name);
            s.fromServers.erase(known);
        }
    }
    return resp;
}

inline Handle SessionVal::getAttr(KiritoVM& vm, Handle self, std::string_view name) {
    if (name == "headers") return headersH;
    if (name == "cookies") return cookiesH;
    auto verb = [&](const char* nm, const char* method) {
        return makeMethod(vm, nm, {"url", "options"},
            [self, nm, method](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                return sessionDo(vm, self, method, Value(vm, a[0]).asStringRef((std::string(nm) + " url").c_str()), a.size() > 1 ? a[1] : vm.none());
            }, std::vector<Handle>{self}, 1);
    };
    if (name == "get") return verb("get", "GET");
    if (name == "post") return verb("post", "POST");
    if (name == "put") return verb("put", "PUT");
    if (name == "delete") return verb("delete", "DELETE");
    if (name == "patch") return verb("patch", "PATCH");
    if (name == "head") return verb("head", "HEAD");
    if (name == "options") return verb("options", "OPTIONS");
    if (name == "request")
        return makeMethod(vm, "request", {"method", "url", "options"},
            [self](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                // Sequenced: with both bad, `method` is the one named, whatever the compiler's argument order.
                const std::string method = Value(vm, a[0]).asStringRef("request method");
                return sessionDo(vm, self, method, Value(vm, a[1]).asStringRef("request url"), a.size() > 2 ? a[2] : vm.none());
            }, std::vector<Handle>{self}, 2);
    return Object::getAttr(vm, self, name);
}

inline Handle SocketVal::getAttr(KiritoVM& vm, Handle self, std::string_view name) {
    auto bind = [&](const char* nm, std::vector<std::string> params, NativeFn fn) {
        return makeMethod(vm, nm, std::move(params), std::move(fn), std::vector<Handle>{self});
    };
    // bind with `minArgs` leading required parameters: makeMethod refuses a call that leaves one out before the
    // impl dereferences a[0]/a[1] (socket.send() would otherwise transmit whatever a stale slot pointed at).
    auto bindReq = [&](std::string nm, std::size_t minArgs, std::vector<std::string> params, NativeFn fn) {
        return makeMethod(vm, nm, std::move(params), std::move(fn), std::vector<Handle>{self}, minArgs);
    };
    auto sock = [](KiritoVM& vm, Handle self) -> SocketVal& {
        return static_cast<SocketVal&>(vm.arena().deref(self));
    };
    // Read-only introspection attributes, like Python's socket.family / socket.type.
    if (name == "family") return vm.makeString(net::familyName(sock(vm, self).family));
    if (name == "type")   return vm.makeString(net::typeName(sock(vm, self).socktype));
    if (name == "connect")
        return bindReq("connect", 2, {"host", "port"}, [self, sock](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            auto& s = sock(vm, self);
            int64_t port = asInt(vm, a[1], "connect port");
            net::requirePort(port);
            std::string host = asStr(vm, a[0], "connect host");
            sockaddr_storage ss{}; socklen_t sl = 0; std::string err;
            net::requireAddressFamily(host, s.family, "connect");
            if (!net::resolveAddr(host, static_cast<int>(port), s.family, s.socktype, ss, sl, err))
                throw KiritoError("connect: could not resolve host '" + host + "': " + err);
            const auto result = netcompat::connectWithTimeout(s.fdOrThrow("connect"), reinterpret_cast<sockaddr*>(&ss), sl,
                                                              s.ioTimeout());
            if (result == netcompat::ConnectResult::timedOut) throw net::timedOutError("connect", s.ioTimeout());
            if (result == netcompat::ConnectResult::failed) throw net::socketError("connect", 0.0);
            s.peerHost = host;   // remembered as starttls's default SNI / verify name
            return vm.none();
        });
    if (name == "bind")
        return bindReq("bind", 2, {"host", "port"}, [self, sock](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            auto& s = sock(vm, self);
            netcompat::setSockOptInt(s.fdOrThrow("bind"), SOL_SOCKET, SO_REUSEADDR, 1);
            int64_t port = asInt(vm, a[1], "bind port");
            net::requirePort(port);
            std::string host = asStr(vm, a[0], "bind host");
            // Resolve so bind("localhost", ...) binds the loopback, not every interface; an empty host
            // means "all interfaces" (AI_PASSIVE → INADDR_ANY / in6addr_any for the socket's family).
            // Family-aware: an AF_INET6 socket binds an IPv6 address, an AF_INET socket an IPv4 one.
            sockaddr_storage ss{}; socklen_t sl = 0; std::string err;
            net::requireAddressFamily(host, s.family, "bind");
            if (!net::resolveAddr(host, static_cast<int>(port), s.family, s.socktype, ss, sl, err, /*passive=*/true))
                throw KiritoError("bind: could not resolve host '" + host + "': " + err);
            if (::bind(s.fd, reinterpret_cast<sockaddr*>(&ss), sl) != 0)
                throw KiritoError("bind failed: " + netcompat::lastError());
            return vm.none();
        });
    if (name == "listen")
        return bind("listen", {"backlog"}, [self, sock](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            int backlog = a.empty() ? 16 : asCInt(vm, a[0], "listen backlog", "listen: backlog");
            if (::listen(sock(vm, self).fdOrThrow("listen"), backlog) != 0)
                throw KiritoError("listen failed: " + netcompat::lastError());
            return vm.none();
        });
    if (name == "accept")
        return bind("accept", {}, [self, sock](KiritoVM& vm, std::span<const Handle>) -> Handle {
            auto& s = sock(vm, self);
            const netcompat::socket_t listening = s.fdOrThrow("accept");
            // Windows applies SO_RCVTIMEO to recv but not to accept, which would then wait forever: wait for a
            // pending connection up to the timeout first, on every platform alike. Only on a listening socket: on
            // any other, accept fails at once with the system's reason, which a wait would hide.
            int listens = 0;
            const bool isListening = netcompat::getSockOptInt(listening, SOL_SOCKET, SO_ACCEPTCONN, listens) && listens;
            if (const double timeout = s.ioTimeout(); timeout > 0 && isListening) {
                const int ready = netcompat::waitFor(listening, timeout, /*write=*/false);
                if (ready == 0) throw net::timedOutError("accept", timeout);
                if (ready < 0) throw net::socketError("accept", timeout);
            }
            netcompat::socket_t c = ::accept(listening, nullptr, nullptr);
            if (!netcompat::isValid(c)) throw net::socketError("accept", s.ioTimeout());
            return vm.alloc(std::make_unique<SocketVal>(c, s.family, s.socktype));  // inherit family/type
        });
    if (name == "send")
        return bindReq("send", 1, {"data"}, [self, sock](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::string data = argStringOrBytes(vm, a[0], "send");   // String or Bytes
            auto& s = sock(vm, self);
            (void)s.fdOrThrow("send");
#ifdef KIRITO_ENABLE_TLS
            if (s.ssl_) { net::tlsSendAll(s.ssl_, data, s.ioTimeout()); return vm.makeInt(static_cast<int64_t>(data.size())); }
#endif
            net::sendAll(s.fd, data, s.ioTimeout());
            return vm.makeInt(static_cast<int64_t>(data.size()));
        });
    if (name == "recv")
        return bind("recv", {"n"}, [self, sock](KiritoVM& vm, std::span<const Handle> a) -> Handle {  // param `n` matches the docs (recv([n]))
            int64_t reqN = a.empty() ? 4096 : asInt(vm, a[0], "recv n");
            if (reqN < 0) throw KiritoError("recv size must be non-negative");
            // recv(0) returns empty Bytes immediately (Python semantics). A raw ::recv(fd, buf, 0)
            // BLOCKS on Linux until data or EOF, which is a surprising hang; short-circuit it. Still
            // validate the socket isn't closed, for a consistent error.
            auto& s = sock(vm, self);
            if (reqN == 0) { (void)s.fdOrThrow("recv"); return vm.alloc(std::make_unique<BytesVal>(std::string())); }
            std::size_t n = static_cast<std::size_t>(std::min<int64_t>(reqN, 64ll * 1024 * 1024));  // cap the buffer; recv returns <= size anyway
            std::vector<char> buf(n);
            (void)s.fdOrThrow("recv");
            long long got;
#ifdef KIRITO_ENABLE_TLS
            if (s.ssl_) got = s.tlsRecv(buf.data(), n, "recv");
            else
#endif
            got = netcompat::recvBytes(s.fd, buf.data(), n);
            if (got < 0) throw net::socketError("recv", s.ioTimeout());
            // Bytes, not String: a socket carries raw bytes (binary video, gzip, ...). Decode for text.
            return vm.alloc(std::make_unique<BytesVal>(std::string(buf.data(), static_cast<std::size_t>(got))));
        });
    if (name == "recvall")
        return bind("recvall", {}, [self, sock](KiritoVM& vm, std::span<const Handle>) -> Handle {
            auto& s = sock(vm, self);
            (void)s.fdOrThrow("recvall");
#ifdef KIRITO_ENABLE_TLS
            if (s.ssl_) return vm.alloc(std::make_unique<BytesVal>(s.tlsRecvAll(net::kMaxRecvAll)));
#endif
            return vm.alloc(std::make_unique<BytesVal>(net::recvAll(s.fd, s.ioTimeout(), "recvall")));
        });
    if (name == "settimeout")
        return bindReq("settimeout", 1, {"seconds"}, [self, sock](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const double secs = net::checkTimeout(Value(vm, a[0]).asFloat("settimeout seconds"), "settimeout: seconds");
            auto& s = sock(vm, self);
            if (!netcompat::setIoTimeout(s.fdOrThrow("settimeout"), secs))
                throw KiritoError("settimeout failed: " + netcompat::lastError());
            s.timeout = secs;   // also bounds a subsequent connect() (Python semantics)
            return vm.none();
        });
    // --- datagram (UDP) I/O ---
    if (name == "sendto")
        return bindReq("sendto", 3, {"data", "host", "port"}, [self, sock](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            auto& s = sock(vm, self);
            std::string data = argStringOrBytes(vm, a[0], "sendto");   // String or Bytes
            if (data.size() > netcompat::kIoChunk) throw KiritoError("sendto: datagram too large");
            int64_t port = asInt(vm, a[2], "sendto port");
            net::requirePort(port);
            std::string host = asStr(vm, a[1], "sendto host");
            sockaddr_storage ss{}; socklen_t sl = 0; std::string err;
            net::requireAddressFamily(host, s.family, "sendto");
            if (!net::resolveAddr(host, static_cast<int>(port), s.family, s.socktype, ss, sl, err))
                throw KiritoError("sendto: could not resolve host '" + host + "': " + err);
            long long n = netcompat::sendTo(s.fdOrThrow("sendto"), data.data(), data.size(),
                                            reinterpret_cast<sockaddr*>(&ss), sl);
            if (n < 0) throw net::socketError("sendto", s.ioTimeout());
            return vm.makeInt(n);
        });
    if (name == "recvfrom")   // recvfrom([n]) -> [Bytes, [host, port]]
        return bind("recvfrom", {"n"}, [self, sock](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            int64_t reqN = a.empty() ? 65536 : asInt(vm, a[0], "recvfrom n");
            if (reqN < 0) throw KiritoError("recvfrom size must be non-negative");
            std::size_t n = static_cast<std::size_t>(std::min<int64_t>(reqN, 64ll * 1024 * 1024));
            std::vector<char> buf(n);
            sockaddr_storage ss{}; socklen_t sl = sizeof(ss);
            auto& s = sock(vm, self);
            long long got = netcompat::recvFrom(s.fdOrThrow("recvfrom"), buf.data(), n,
                                                reinterpret_cast<sockaddr*>(&ss), &sl);
            if (got < 0) throw net::socketError("recvfrom", s.ioTimeout());
            std::string host; int port;
            net::formatAddr(reinterpret_cast<sockaddr*>(&ss), sl, host, port);
            RootScope rs(vm);
            Handle data = rs.add(vm.alloc(std::make_unique<BytesVal>(std::string(buf.data(), static_cast<std::size_t>(got)))));
            List addr(vm);
            addr.push(vm.makeString(host));
            addr.push(vm.makeInt(static_cast<int64_t>(port)));
            List out(vm);
            out.push(data);
            out.push(addr);
            return out.handle();
        });
    // --- half-close / address introspection ---
    if (name == "shutdown")
        return bind("shutdown", {"how"}, [self, sock](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::string how = a.empty() ? "both" : asStr(vm, a[0], "shutdown how");
            int h;
            if (how == "read" || how == "r") h = 0;
            else if (how == "write" || how == "w") h = 1;
            else if (how == "both" || how == "rw" || how == "readwrite") h = 2;
            else throw KiritoError("shutdown: how must be 'read', 'write', or 'both' (got '" + how + "')");
            if (netcompat::shutdownSocket(sock(vm, self).fdOrThrow("shutdown"), h) != 0)
                throw KiritoError("shutdown failed: " + netcompat::lastError());
            return vm.none();
        });
    if (name == "getsockname" || name == "getpeername") {
        bool peer = (name == "getpeername");
        return bind(peer ? "getpeername" : "getsockname", {}, [self, sock, peer](KiritoVM& vm, std::span<const Handle>) -> Handle {
            auto& s = sock(vm, self);
            const char* op = peer ? "getpeername" : "getsockname";
            sockaddr_storage ss{}; socklen_t sl = sizeof(ss);
            int rc = peer ? ::getpeername(s.fdOrThrow(op), reinterpret_cast<sockaddr*>(&ss), &sl)
                          : ::getsockname(s.fdOrThrow(op), reinterpret_cast<sockaddr*>(&ss), &sl);
            if (rc != 0) throw KiritoError(std::string(op) + " failed: " + netcompat::lastError());
            std::string host; int port;
            net::formatAddr(reinterpret_cast<sockaddr*>(&ss), sl, host, port);
            List out(vm);
            out.push(vm.makeString(host));
            out.push(vm.makeInt(static_cast<int64_t>(port)));
            return out.handle();
        });
    }
    // --- socket options (string-keyed; no raw SO_*/IPPROTO_* integers leak into Kirito) ---
    if (name == "setsockopt")
        return bindReq("setsockopt", 2, {"option", "value"}, [self, sock](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::string opt = asStr(vm, a[0], "setsockopt option");
            const int val = asCInt(vm, a[1], "setsockopt value", "setsockopt: value");
            net::SockOpt so;
            if (!net::lookupSockOpt(opt, so))
                throw KiritoError("setsockopt: unknown option '" + opt + "' (valid: " + net::sockOptNames() + ")");
            if (!netcompat::setSockOptInt(sock(vm, self).fdOrThrow("setsockopt"), so.level, so.opt, val))
                throw KiritoError("setsockopt(" + opt + ") failed: " + netcompat::lastError());
            return vm.none();
        });
    if (name == "getsockopt")
        return bindReq("getsockopt", 1, {"option"}, [self, sock](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::string opt = asStr(vm, a[0], "getsockopt option");
            net::SockOpt so;
            if (!net::lookupGetSockOpt(opt, so))
                throw KiritoError("getsockopt: unknown option '" + opt + "' (valid: " + net::getSockOptNames() + ")");
            int val = 0;
            if (!netcompat::getSockOptInt(sock(vm, self).fdOrThrow("getsockopt"), so.level, so.opt, val))
                throw KiritoError("getsockopt(" + opt + ") failed: " + netcompat::lastError());
            return vm.makeInt(val);
        });
    {
        // Named boolean conveniences over setsockopt (the common toggles), so callers needn't remember
        // the option strings for the everyday cases.
        auto boolSetter = [&](const char* methodName, int level, int opt) {
            return bindReq(methodName, 1, {"flag"}, [self, sock, level, opt, methodName](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                int on = Value(vm, a[0]).asBool((std::string(methodName) + " flag").c_str()) ? 1 : 0;
                if (!netcompat::setSockOptInt(sock(vm, self).fdOrThrow(methodName), level, opt, on))
                    throw KiritoError(std::string(methodName) + " failed: " + netcompat::lastError());
                return vm.none();
            });
        };
        if (name == "setreuseaddr") return boolSetter("setreuseaddr", SOL_SOCKET, SO_REUSEADDR);
        if (name == "setbroadcast") return boolSetter("setbroadcast", SOL_SOCKET, SO_BROADCAST);
        if (name == "setkeepalive") return boolSetter("setkeepalive", SOL_SOCKET, SO_KEEPALIVE);
        if (name == "setnodelay")   return boolSetter("setnodelay",   IPPROTO_TCP, TCP_NODELAY);
    }
    if (name == "setblocking")
        return bindReq("setblocking", 1, {"flag"}, [self, sock](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            bool blocking = Value(vm, a[0]).asBool("setblocking flag");
            auto& s = sock(vm, self);
            if (!netcompat::setBlocking(s.fdOrThrow("setblocking"), blocking))
                throw KiritoError("setblocking failed: " + netcompat::lastError());
            s.blocking = blocking;
            return vm.none();
        });
    if (name == "fileno")   // the raw fd, non-destructively (cf. detach, which relinquishes ownership)
        return bind("fileno", {}, [self, sock](KiritoVM& vm, std::span<const Handle>) -> Handle {
            auto& s = sock(vm, self);
            // -1 on a closed/detached socket (Python semantics): the underlying fd is gone or recycled,
            // so handing its old number to net.fromfd would adopt an unrelated fd.
            if (s.closed || !netcompat::isValid(s.fd)) return vm.makeInt(-1);
            return vm.makeInt(static_cast<int64_t>(s.fd));
        });
    if (name == "close" || name == "_exit_")
        return bind("close", {}, [self, sock](KiritoVM& vm, std::span<const Handle>) -> Handle {
            sock(vm, self).closeFd();
            return vm.none();
        });
    // detach() -> Integer: surrender the raw fd to the caller and stop owning it (the destructor won't
    // close it). Lets an acceptor hand a connection to a worker VM via net.fromfd in one OS process.
    if (name == "detach")
        return bind("detach", {}, [self, sock](KiritoVM& vm, std::span<const Handle>) -> Handle {
            auto& s = sock(vm, self);
            if (s.isTls()) throw KiritoError("detach: cannot detach a TLS socket (the TLS session owns the fd)");
            int64_t fd = static_cast<int64_t>(s.fdOrThrow("detach"));  // detach-twice throws, not a stale fd
            s.closed = true;             // relinquish ownership: ~SocketVal must not close this fd
            s.fd = netcompat::kInvalidSocket;  // and the old number can't leak out via a second detach/fileno
            return vm.makeInt(fd);
        });
    // --- TLS: upgrade a connected stream socket to TLS (STARTTLS, or implicit TLS right after connect).
    if (name == "istls") return vm.makeBool(sock(vm, self).isTls());
    if (name == "starttls")
        return bind("starttls", {"serverhostname", "verify"}, [self, sock](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            auto& s = sock(vm, self);
            (void)s.fdOrThrow("starttls");
            if (s.socktype != SOCK_STREAM) throw KiritoError("starttls: only a stream (TCP) socket can use TLS");
            if (s.isTls()) throw KiritoError("starttls: this socket is already using TLS");
            // serverhostname (arg 0) drives SNI + certificate verification; defaults to the connect() host.
            std::string host = s.peerHost;
            if (a.size() > 0 && vm.arena().deref(a[0]).kind() != ValueKind::None)
                host = Value(vm, a[0]).asStringRef("starttls serverhostname");
            // OpenSSL would verify only the part before it
            if (host.find('\0') != std::string::npos) throw KiritoError("starttls: serverhostname contains a NUL byte");
            bool verify = a.size() > 1 ? Value(vm, a[1]).asBool("starttls verify") : true;
#ifdef KIRITO_ENABLE_TLS
            // checked before the host name, whose absence is only the consequence of never connecting
            if (!netcompat::isConnected(s.fd)) throw KiritoError("starttls: the socket is not connected");
            if (verify && host.empty())
                throw KiritoError("starttls: a serverhostname is required for certificate verification (or pass verify=False)");
            SSL* ssl = nullptr; SSL_CTX* ctx = nullptr;
            net::tlsClientHandshake(s.fd, host, verify, s.ioTimeout(), ssl, ctx);  // throws (fd left open) on any failure
            s.ssl_ = ssl; s.sslCtx_ = ctx;
            return vm.none();
#else
            (void)host; (void)verify;
            throw KiritoError("starttls: socket TLS requires building with KIRITO_ENABLE_TLS (OpenSSL); "
                              "net.tlsenabled is False in this build");
#endif
        });
    if (name == "cipher")
        return bind("cipher", {}, [self, sock](KiritoVM& vm, std::span<const Handle>) -> Handle {
            auto& s = sock(vm, self);
            (void)s.fdOrThrow("cipher");   // like every operation on a closed socket
#ifdef KIRITO_ENABLE_TLS
            if (s.ssl_) { const char* c = SSL_get_cipher(s.ssl_); if (c) return vm.makeString(c); }
#endif
            return vm.none();   // not a TLS socket (or a non-TLS build) -> None
        });
    if (name == "_enter_")
        return bind("_enter_", {}, [self](KiritoVM&, std::span<const Handle>) { return self; });
    return Object::getAttr(vm, self, name);
}

inline Handle ResponseVal::getAttr(KiritoVM& vm, Handle self, std::string_view name) {
    if (auto value = field(vm, name)) return *value;
    auto bind = [&](const char* nm, std::vector<std::string> params, NativeFn fn) {
        return makeMethod(vm, nm, std::move(params), std::move(fn), std::vector<Handle>{self});
    };
    if (name == "json")
        return bind("json", {}, [self](KiritoVM& vm, std::span<const Handle>) -> Handle {
            auto& r = static_cast<ResponseVal&>(vm.arena().deref(self));
            RootScope rs(vm);
            return json::Parser(vm, r.bodyText(), rs).parse();
        });
    if (name == "raiseforstatus")
        return bind("raiseforstatus", {}, [self](KiritoVM& vm, std::span<const Handle>) -> Handle {
            auto& r = static_cast<ResponseVal&>(vm.arena().deref(self));
            if (r.status >= 400)
                throw KiritoError("HTTP " + std::to_string(r.status) +
                                  (r.reason.empty() ? "" : " " + r.reason) + " for " + r.url);
            return self;
        });
    if (name == "header")
        return makeMethod(vm, "header", {"name", "default"}, [self](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            auto& r = static_cast<ResponseVal&>(vm.arena().deref(self));
            std::string want = net::asciiLower(Value(vm, a[0]).asStringRef("header name"));
            const DictVal& hd = static_cast<const DictVal&>(vm.arena().deref(r.headersH));
            // r.headers is an ordinary Dict the caller may have given keys of any type: those never match
            for (Handle k : hd.keys()) {
                const Object& key = vm.arena().deref(k);
                if (key.kind() == ValueKind::String && net::asciiLower(static_cast<const StrVal&>(key).value()) == want)
                    return *hd.find(vm.arena(), k);
            }
            return a.size() > 1 ? a[1] : vm.none();
        }, std::vector<Handle>{self}, 1);
    return Object::getAttr(vm, self, name);
}

class NetModule : public NativeModule {
public:
    std::string name() const override { return "net"; }
    void setup(ModuleBuilder& m) override {
        KiritoVM& vm = m.vm();
        // Whether this build has HTTPS/TLS (compiled with KIRITO_ENABLE_TLS). Lets Kirito code branch —
        // e.g. skip an https:// call, or a test — instead of hitting the "requires TLS" error.
#ifdef KIRITO_ENABLE_TLS
        m.value("tlsenabled", vm.makeBool(true));
#else
        m.value("tlsenabled", vm.makeBool(false));
#endif

        // --- socket constructors ---
        // Socket() is the historical TCP/IPv4 default; socket(family, type) is the general form and
        // tcpsocket/udpsocket are the common shortcuts. family: "inet"/"inet6"; type: "stream"/"dgram".
        m.fn("Socket", {}, "Socket", [](KiritoVM& vm, std::span<const Handle>) -> Handle {
            return vm.alloc(std::make_unique<SocketVal>());
        });
        m.fn("socket", {{"family", "String", vm.makeString("inet")}, {"type", "String", vm.makeString("stream")}}, "Socket",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                 Args args(vm, a, "socket");
                 int fam = net::parseFamily(args[0].asStringRef("socket family"));
                 int typ = net::parseType(args[1].asStringRef("socket type"));
                 return vm.alloc(std::make_unique<SocketVal>(fam, typ));
             });
        m.fn("tcpsocket", {{"family", "String", vm.makeString("inet")}}, "Socket",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                 int fam = net::parseFamily(Args(vm, a, "tcpsocket")[0].asStringRef("tcpsocket family"));
                 return vm.alloc(std::make_unique<SocketVal>(fam, SOCK_STREAM));
             });
        m.fn("udpsocket", {{"family", "String", vm.makeString("inet")}}, "Socket",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                 int fam = net::parseFamily(Args(vm, a, "udpsocket")[0].asStringRef("udpsocket family"));
                 return vm.alloc(std::make_unique<SocketVal>(fam, SOCK_DGRAM));
             });
        // socketpair(type) -> [Socket, Socket]: a connected, share-nothing pair (Python socketpair).
        // POSIX uses AF_UNIX natively; Windows emulates a stream pair over 127.0.0.1 (dgram unsupported).
        m.fn("socketpair", {{"type", "String", vm.makeString("stream")}}, "List",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                 std::string ts = Args(vm, a, "socketpair")[0].asStringRef("socketpair type");
                 int typ = net::parseType(ts);
                 netcompat::socket_t fds[2];
                 if (!netcompat::socketPair(typ, fds))
                     throw KiritoError("socketpair(" + ts + ") failed: " + netcompat::lastError());
                 RootScope rs(vm);
                 const int fam = netcompat::kSocketPairFamily;  // AF_UNIX on POSIX, AF_INET on Windows
                 Handle s0 = rs.add(vm.alloc(std::make_unique<SocketVal>(fds[0], fam, typ)));
                 Handle s1 = rs.add(vm.alloc(std::make_unique<SocketVal>(fds[1], fam, typ)));
                 List out(vm);
                 out.push(s0);
                 out.push(s1);
                 return out.handle();
             });
        // fromfd(fd[, family, type]) -> Socket: adopt an existing raw fd (e.g. one handed over by
        // socket.detach() to a worker VM). Valid only within the same OS process.
        m.fn("fromfd", {{"fd", "Integer"}, {"family", "String", vm.makeString("inet")}, {"type", "String", vm.makeString("stream")}}, "Socket",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                 Args args(vm, a, "fromfd");
                 int64_t fd = args[0].asInt("fromfd fd");
                 int fam = net::parseFamily(args[1].asStringRef("fromfd family"));
                 int typ = net::parseType(args[2].asStringRef("fromfd type"));
                 if (!std::in_range<netcompat::socket_t>(fd) || !netcompat::isValid(static_cast<netcompat::socket_t>(fd)))
                     throw KiritoError("fromfd: not a descriptor: " + std::to_string(fd));
                 return vm.alloc(std::make_unique<SocketVal>(static_cast<netcompat::socket_t>(fd), fam, typ));
             });

        // --- name resolution ---
        m.fn("gethostname", {}, "String", [](KiritoVM& vm, std::span<const Handle>) -> Handle {
            return String(vm, outsideText(netcompat::hostName(), "the host name", 0));
        });
        // gethostbyname(host) -> the first IPv4 address as a string (Python's IPv4-only semantics).
        m.fn("gethostbyname", {{"host", "String"}}, "String", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::string host = Args(vm, a, "gethostbyname")[0].asStringRef("gethostbyname host");
            sockaddr_storage ss{}; socklen_t sl = 0; std::string err;
            if (!net::resolveAddr(host, 0, AF_INET, SOCK_STREAM, ss, sl, err))
                throw KiritoError("gethostbyname: cannot resolve '" + host + "': " + err);
            std::string ip; int port;
            net::formatAddr(reinterpret_cast<sockaddr*>(&ss), sl, ip, port);
            return vm.makeString(ip);
        });
        // getaddrinfo(host[, port[, family[, type]]]) -> List of {family, type, host, port} dicts.
        m.fn("getaddrinfo", {{"host", "String"}, {"port", "", vm.none()}, {"family", "String", vm.makeString("")}, {"type", "String", vm.makeString("")}}, "List",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                 Args args(vm, a, "getaddrinfo");
                 std::string host = args[0].asStringRef("getaddrinfo host");
                 std::string portStr;
                 Value p(vm, a[1]);
                 if (p.isNone()) portStr = "";
                 else if (p.isString()) portStr = p.asStringRef("getaddrinfo port");
                 else {
                     const int64_t port = p.asInt("getaddrinfo port");
                     net::requirePort(port);
                     portStr = std::to_string(port);
                 }
                 int fam = AF_UNSPEC, typ = 0;
                 std::string fs = args[2].asStringRef("getaddrinfo family"); if (!fs.empty()) fam = net::parseFamily(fs);
                 std::string ty = args[3].asStringRef("getaddrinfo type");   if (!ty.empty()) typ = net::parseType(ty);
                 addrinfo hints{}; hints.ai_family = fam; hints.ai_socktype = typ;
                 std::string err;
                 const net::AddrList res = net::lookup(host, portStr, hints, err);
                 if (!res) throw KiritoError("getaddrinfo('" + host + "') failed: " + err);
                 RootScope rs(vm);
                 List out(vm);
                 for (const addrinfo* ai = res.get(); ai; ai = ai->ai_next) {
                     std::string ip; int port;
                     net::formatAddr(ai->ai_addr, static_cast<socklen_t>(ai->ai_addrlen), ip, port);
                     for (const int type : net::creatableSocketTypes(ai->ai_socktype)) {
                         Dict d(vm, {{"family", net::familyName(ai->ai_family)},
                                     {"type", net::typeName(type)},
                                     {"host", ip}, {"port", static_cast<int64_t>(port)}});
                         out.push(d);
                     }
                 }
                 return out.handle();
             });
        m.fn("Session", {}, "Session", [](KiritoVM& vm, std::span<const Handle>) -> Handle {
            auto s = std::make_unique<SessionVal>();
            RootScope rs(vm);
            s->headersH = rs.add(Dict(vm).handle());
            s->cookiesH = rs.add(Dict(vm).handle());
            return vm.alloc(std::move(s));
        });

        // --- HTTP client (requests-style) ---
        // request(method, url[, options]) and the per-verb shortcuts return a Response.
        m.fn("request", {{"method", "String"}, {"url", "String"}, {"options", "", vm.none()}}, "Response",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                 Args args(vm, a, "request");
                 const std::string method = args[0].asStringRef("request method");   // sequenced: first bad argument named
                 return netRequest(vm, method, args[1].asStringRef("request url"), args[2]);
             });
        auto verb = [&m](const char* fnName, const char* method) {
            m.fn(fnName, {{"url", "String"}, {"options", "", m.vm().none()}}, "Response",
                 [fnName, method](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                     Args args(vm, a, fnName);
                     return netRequest(vm, method, args[0].asStringRef((std::string(fnName) + " url").c_str()), args[1]);
                 });
        };
        verb("get", "GET");
        verb("post", "POST");
        verb("put", "PUT");
        verb("delete", "DELETE");
        verb("patch", "PATCH");
        verb("head", "HEAD");
        verb("options", "OPTIONS");

        // --- URL helpers (urllib.parse style) ---
        m.fn("quote", {{"s", "String"}}, "String", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return Value(vm, net::percentEncode(Args(vm, a, "quote")[0].asStringRef("quote s")));
        });
        m.fn("unquote", {{"s", "String"}}, "String", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const std::string quoted = Args(vm, a, "unquote")[0].asStringRef("unquote s");
            return String(vm, outsideText(net::percentDecode(quoted), "unquote('" + quoted + "')", 0));
        });
        m.fn("urlencode", {{"params", "Dict"}}, "String", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return Value(vm, formUrlencode(textPairs(vm, a[0])));
        });
        m.fn("parseqs", {{"query", "String"}}, "Dict", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::string q = Args(vm, a, "parseqs")[0].asStringRef("parseqs query");
            Dict d(vm);
            std::size_t i = 0;
            while (i < q.size()) {
                std::size_t amp = q.find('&', i);
                std::string pair = q.substr(i, amp == std::string::npos ? std::string::npos : amp - i);
                std::size_t eq = pair.find('=');
                std::string k = outsideText(net::percentDecode(eq == std::string::npos ? pair : pair.substr(0, eq)),
                                            "parseqs('" + q + "')", 0);
                std::string v = eq == std::string::npos ? "" : outsideText(net::percentDecode(pair.substr(eq + 1)),
                                                                           "parseqs('" + q + "')", 0);
                if (!k.empty()) d.set(k, Value(vm, v));
                if (amp == std::string::npos) break;
                i = amp + 1;
            }
            return d;
        });
        m.fn("urlsplit", {{"url", "String"}}, "Dict", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            net::UrlParts p = net::splitUrl(Args(vm, a, "urlsplit")[0].asStringRef("urlsplit url"));
            return Dict(vm, {{"scheme", p.scheme}, {"host", p.host}, {"port", p.port},
                             {"path", p.path}, {"query", p.query}, {"fragment", p.fragment}});
        });
    }
};

}  // namespace kirito

#if defined(__GNUC__)
#  pragma GCC diagnostic pop
#endif
#endif
