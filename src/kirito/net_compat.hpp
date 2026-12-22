#ifndef KIRITO_NET_COMPAT_HPP
#define KIRITO_NET_COMPAT_HPP

// Cross-platform sockets: thin shims over Winsock (Windows) and BSD sockets (POSIX) so the rest
// of the net module is platform-agnostic. Only the primitives the module needs are abstracted.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>

#include "wide_compat.hpp"   // the system's text for an error code (Windows)

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
// Link Winsock when building on MSVC; on MinGW pass -lws2_32.
#  ifdef _MSC_VER
#    pragma comment(lib, "ws2_32.lib")
#  endif
#else
#  include <arpa/inet.h>
#  include <fcntl.h>
#  include <netdb.h>
#  include <netinet/in.h>
#  include <netinet/tcp.h>   // TCP_NODELAY
#  include <poll.h>
#  include <sys/socket.h>
#  include <sys/time.h>
#  include <unistd.h>
#  include <cerrno>
#  include <csignal>
#  include <cstring>
#endif

namespace kirito::netcompat {

#if defined(_WIN32)
using socket_t = SOCKET;
inline constexpr socket_t kInvalidSocket = INVALID_SOCKET;
inline bool isValid(socket_t s) { return s != INVALID_SOCKET; }
inline void closeSocket(socket_t s) { ::closesocket(s); }
inline int lastErrorCode() { return ::WSAGetLastError(); }
inline void setLastErrorCode(int code) { ::WSASetLastError(code); }
inline constexpr int kConnectPending = WSAEWOULDBLOCK;
inline constexpr int kTimedOut = WSAETIMEDOUT;
inline std::string lastError() { return widecompat::systemErrorText(static_cast<DWORD>(::WSAGetLastError())); }
// True when the last socket call stalled: a send, recv or accept that SO_RCVTIMEO/SO_SNDTIMEO stopped
// (Windows reports WSAETIMEDOUT) or that a non-blocking socket could not finish at once.
inline bool lastErrorIsStall() {
    const int e = ::WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAETIMEDOUT;
}
// One-time Winsock startup, triggered the first time the net module is used.
inline bool startup() {
    static bool ok = [] {
        WSADATA d;
        return ::WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }();
    return ok;
}
#else
using socket_t = int;
inline constexpr socket_t kInvalidSocket = -1;
inline bool isValid(socket_t s) { return s >= 0; }
inline void closeSocket(socket_t s) { ::close(s); }
inline int lastErrorCode() { return errno; }
inline void setLastErrorCode(int code) { errno = code; }
inline constexpr int kConnectPending = EINPROGRESS;
inline constexpr int kTimedOut = ETIMEDOUT;
inline std::string lastError() { return std::strerror(errno); }
// True when the last socket call stalled: a send, recv or accept that SO_RCVTIMEO/SO_SNDTIMEO stopped
// or that a non-blocking socket could not finish at once. ETIMEDOUT is not one: it is TCP giving up on the
// peer, whatever the socket's timeout.
inline bool lastErrorIsStall() {
    return errno == EWOULDBLOCK || errno == EAGAIN;
}
// Ignore SIGPIPE process-wide so that writing to a peer that has closed its end returns EPIPE
// (a catchable error) instead of killing the whole process with an uncatchable signal — the
// everyday "client disconnected mid-response" case for the bundled servers. Belt-and-suspenders
// alongside MSG_NOSIGNAL below (which platforms like macOS without that flag rely on).
inline bool startup() {
    static bool once = [] { ::signal(SIGPIPE, SIG_IGN); return true; }();
    return once;
}
#endif

// MSG_NOSIGNAL keeps send() from raising SIGPIPE on a broken pipe; it is absent on some platforms
// (e.g. macOS — covered there by the SIGPIPE-ignore in startup()), so fall back to 0.
#ifndef MSG_NOSIGNAL
#  define MSG_NOSIGNAL 0
#endif

// recv/send return ssize_t on POSIX and int on Windows; normalize to long long. The length is cast to
// `int` (the Winsock signature), so clamp to a chunk first — a payload > 2 GiB would otherwise overflow
// `int` to a negative/garbage length. Both calls may transfer fewer bytes than requested; the callers
// already loop, so clamping each syscall is transparent.
inline constexpr std::size_t kIoChunk = std::size_t{1} << 24;  // 16 MiB, well within INT_MAX
inline long long sendBytes(socket_t s, const char* buf, std::size_t n) {
    if (n > kIoChunk) n = kIoChunk;
    return static_cast<long long>(::send(s, buf, static_cast<int>(n), MSG_NOSIGNAL));
}
// A datagram longer than the buffer: Winsock fills the buffer, drops the rest and fails with WSAEMSGSIZE, where POSIX
// returns the cut datagram. Report it the POSIX way, so that on every system what does not fit is lost.
inline long long cutDatagram(long long got, std::size_t n) {
#if defined(_WIN32)
    if (got == SOCKET_ERROR && ::WSAGetLastError() == WSAEMSGSIZE) return static_cast<long long>(n);
#else
    (void)n;
#endif
    return got;
}
inline long long recvBytes(socket_t s, char* buf, std::size_t n) {
    if (n > kIoChunk) n = kIoChunk;
    return cutDatagram(static_cast<long long>(::recv(s, buf, static_cast<int>(n), 0)), n);
}

// Datagram send/recv. Same int/size_t normalization as sendBytes/recvBytes; a datagram never
// partials, so the (never-triggered for real UDP) 16 MiB clamp is only an overflow guard.
inline long long sendTo(socket_t s, const char* buf, std::size_t n, const sockaddr* to, socklen_t tolen) {
    if (n > kIoChunk) n = kIoChunk;
    return static_cast<long long>(::sendto(s, buf, static_cast<int>(n), MSG_NOSIGNAL, to, tolen));
}
inline long long recvFrom(socket_t s, char* buf, std::size_t n, sockaddr* from, socklen_t* fromlen) {
    if (n > kIoChunk) n = kIoChunk;
    return cutDatagram(static_cast<long long>(::recvfrom(s, buf, static_cast<int>(n), 0, from, fromlen)), n);
}

// Whether the socket has a peer: getpeername succeeds only on a connected socket.
inline bool isConnected(socket_t s) {
    sockaddr_storage peer{};
    socklen_t len = static_cast<socklen_t>(sizeof(peer));
    return ::getpeername(s, reinterpret_cast<sockaddr*>(&peer), &len) == 0;
}

// --- socket-foundation primitives (UDP/options/half-close/blocking/pairs) -------------------------
// setsockopt/getsockopt for an int-valued option. POSIX takes `const void*`/`void*`, Winsock `const
// char*`/`char*`; the char* cast satisfies both. `socklen_t` is `int` on Windows (ws2tcpip.h).
inline bool setSockOptInt(socket_t s, int level, int opt, int val) {
    return ::setsockopt(s, level, opt, reinterpret_cast<const char*>(&val),
                        static_cast<socklen_t>(sizeof(val))) == 0;
}
inline bool getSockOptInt(socket_t s, int level, int opt, int& val) {
    socklen_t len = static_cast<socklen_t>(sizeof(val));
    return ::getsockopt(s, level, opt, reinterpret_cast<char*>(&val), &len) == 0;
}

// Half-close a socket. POSIX SHUT_RD/WR/RDWR and Winsock SD_RECEIVE/SD_SEND/SD_BOTH share the
// numeric values 0/1/2, so `how` (0=read, 1=write, 2=both) maps straight through.
inline int shutdownSocket(socket_t s, int how) { return ::shutdown(s, how); }

// Put a socket into blocking or non-blocking mode.
inline bool setBlocking(socket_t s, bool blocking) {
#if defined(_WIN32)
    u_long mode = blocking ? 0 : 1;
    return ::ioctlsocket(s, FIONBIO, &mode) == 0;
#else
    int flags = ::fcntl(s, F_GETFL, 0);
    if (flags < 0) return false;
    flags = blocking ? (flags & ~O_NONBLOCK) : (flags | O_NONBLOCK);
    return ::fcntl(s, F_SETFL, flags) == 0;
#endif
}

// A timeout (seconds >= 0, also infinity) as the milliseconds that the platform calls below take in 31
// bits. Rounded up, so that a tiny one does not become 0, which means "no limit"; at most 24 days, so that
// a huge one is a very long wait and not, after an overflow, a short one.
inline int timeoutMillis(double seconds) {
    return static_cast<int>(std::min(std::ceil(seconds * 1000.0), 2147483000.0));
}

// Bound each later send and receive; 0 removes the limit.
inline bool setIoTimeout(socket_t s, double seconds) {
#if defined(_WIN32)
    const DWORD limit = static_cast<DWORD>(timeoutMillis(seconds));
#else
    const int ms = timeoutMillis(seconds);
    const timeval limit{ms / 1000, (ms % 1000) * 1000};
#endif
    const char* p = reinterpret_cast<const char*>(&limit);
    return ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, p, sizeof(limit)) == 0 &&
           ::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, p, sizeof(limit)) == 0;
}

// The receive timeout the system holds for a socket, in seconds (0: none). An accepted socket inherits its
// listener's on some systems and not on others; reading it back keeps a Socket's notion of its timeout true.
inline double ioTimeout(socket_t s) {
#if defined(_WIN32)
    DWORD limit = 0;
#else
    timeval limit{};
#endif
    socklen_t len = static_cast<socklen_t>(sizeof(limit));
    if (::getsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&limit), &len) != 0) return 0.0;
#if defined(_WIN32)
    return static_cast<double>(limit) / 1000.0;
#else
    return static_cast<double>(limit.tv_sec) + static_cast<double>(limit.tv_usec) / 1e6;
#endif
}

// Wait until `s` is ready to read (a pending connection, data or end of stream), or with `write` until a connect in
// progress has finished, well or not: 1, or 0 when `seconds` pass, or -1 on error.
inline int waitFor(socket_t s, double seconds, bool write) {
#if defined(_WIN32)
    // A Windows fd_set is a list of handles, so it has no highest descriptor (POSIX select() does, and
    // writes out of bounds above it: hence poll() there). A failed connect is reported in `failed` only.
    fd_set ready, failed;
    FD_ZERO(&ready);
    FD_ZERO(&failed);
    FD_SET(s, &ready);
    FD_SET(s, &failed);
    const int ms = timeoutMillis(seconds);
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    const int rc = write ? ::select(0, nullptr, &ready, &failed, &tv) : ::select(0, &ready, nullptr, nullptr, &tv);
    return rc > 0 ? 1 : rc;
#else
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMillis(seconds));
    for (;;) {
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        pollfd p{s, static_cast<short>(write ? POLLOUT : POLLIN), 0};
        const int rc = ::poll(&p, 1, static_cast<int>(std::max<int64_t>(left.count(), 0)));
        if (rc >= 0 || errno != EINTR) return rc;
    }
#endif
}
inline int waitConnected(socket_t s, double seconds) { return waitFor(s, seconds, /*write=*/true); }

enum class ConnectResult { connected, failed, timedOut };

// Connect with a bounded wait. A plain blocking ::connect() to a black-hole host (silently dropped
// SYNs) hangs for the OS default (tens of seconds to minutes) regardless of any SO_*TIMEO — those
// only bound send/recv. When `seconds > 0` this connects in non-blocking mode and waits for the result.
// `timedOut` means that `seconds` passed; on `failed`, lastError() says why. Leaves the socket in blocking mode.
inline ConnectResult connectWithTimeout(socket_t s, const sockaddr* addr, socklen_t addrlen, double seconds) {
    if (seconds <= 0) return ::connect(s, addr, addrlen) == 0 ? ConnectResult::connected : ConnectResult::failed;
    if (!setBlocking(s, false)) return ConnectResult::failed;
    int error = 0;
    bool expired = false;
    if (::connect(s, addr, addrlen) != 0) {
        error = lastErrorCode();
        if (error == kConnectPending) {
            const int ready = waitConnected(s, seconds);
            expired = ready == 0;
            if (expired) error = kTimedOut;
            else if (ready < 0 || !getSockOptInt(s, SOL_SOCKET, SO_ERROR, error)) error = lastErrorCode();
        }
    }
    setBlocking(s, true);
    setLastErrorCode(error);
    if (expired) return ConnectResult::timedOut;
    return error == 0 ? ConnectResult::connected : ConnectResult::failed;
}

// A connected pair of sockets (like Python socket.socketpair). POSIX has a native socketpair() over
// AF_UNIX. Windows has none, so emulate a STREAM pair over a 127.0.0.1 loopback listener; a datagram
// pair is unsupported there (returns false → the net module throws a clear error).
//
// The family the pair ACTUALLY gets, which genuinely differs by platform — so the Socket reports what
// it is instead of claiming AF_INET everywhere.
#if defined(_WIN32)
inline constexpr int kSocketPairFamily = AF_INET;
#else
inline constexpr int kSocketPairFamily = AF_UNIX;
#endif
#if defined(_WIN32)
inline bool socketPair(int type, socket_t out[2]) {
    if (type != SOCK_STREAM) { setLastErrorCode(WSAESOCKTNOSUPPORT); return false; }
    startup();
    socket_t listener = ::socket(AF_INET, SOCK_STREAM, 0);
    if (!isValid(listener)) return false;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    int namelen = static_cast<int>(sizeof(addr));
    if (::bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::getsockname(listener, reinterpret_cast<sockaddr*>(&addr), &namelen) != 0 ||
        ::listen(listener, 1) != 0) { closeSocket(listener); return false; }
    socket_t client = ::socket(AF_INET, SOCK_STREAM, 0);
    if (!isValid(client)) { closeSocket(listener); return false; }
    if (::connect(client, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        closeSocket(listener); closeSocket(client); return false;
    }
    socket_t server = ::accept(listener, nullptr, nullptr);
    closeSocket(listener);
    if (!isValid(server)) { closeSocket(client); return false; }
    out[0] = client; out[1] = server;
    return true;
}
#else
inline bool socketPair(int type, socket_t out[2]) {
    return ::socketpair(AF_UNIX, type, 0, out) == 0;
}
#endif

// The local hostname (gethostname), or empty on failure.
inline std::string hostName() {
    startup();
    char buf[256];
    if (::gethostname(buf, sizeof(buf)) != 0) return "";
    buf[sizeof(buf) - 1] = '\0';
    return std::string(buf);
}

}  // namespace kirito::netcompat

#endif
