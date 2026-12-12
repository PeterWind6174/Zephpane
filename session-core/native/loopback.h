#pragma once
// Nonblocking IPv4 loopback only. No name resolution or generic destination.
#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <span>
#include <utility>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace zeph::loopback {
#ifdef _WIN32
using Handle = SOCKET;
using Size = int;
constexpr Handle invalid = INVALID_SOCKET;
inline bool wouldBlock() { return WSAGetLastError() == WSAEWOULDBLOCK; }
#else
using Handle = int;
using Size = socklen_t;
constexpr Handle invalid = -1;
inline bool wouldBlock() {
  return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}
#endif

class Socket {
  Handle fd = invalid;
  explicit Socket(Handle h) : fd(h) {
    if (!prepare())
      close();
  }
  static sockaddr_in endpoint(uint16_t port) {
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    return addr;
  }
  bool flag(int level, int name) {
    int on = 1;
    return setsockopt(fd, level, name, reinterpret_cast<const char *>(&on),
                      sizeof(on)) == 0;
  }
  bool prepare() {
    if (!*this)
      return false;
#ifdef _WIN32
    u_long on = 1;
    if (ioctlsocket(fd, FIONBIO, &on))
      return false;
#else
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 ||
        fcntl(fd, F_SETFL, O_NONBLOCK) < 0)
      return false;
#ifdef SO_NOSIGPIPE
    if (!flag(SOL_SOCKET, SO_NOSIGPIPE))
      return false;
#endif
#endif
    flag(IPPROTO_TCP, TCP_NODELAY);
    return true;
  }
  bool open() {
    close();
#ifdef _WIN32
    fd = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0,
                    WSA_FLAG_NO_HANDLE_INHERIT);
#else
    fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#endif
    if (!prepare()) {
      close();
      return false;
    }
    return true;
  }

public:
  Socket() = default;
  ~Socket() { close(); }
  Socket(Socket &&t) noexcept : fd(std::exchange(t.fd, invalid)) {}
  Socket &operator=(Socket &&t) noexcept {
    if (this != &t) {
      close();
      fd = std::exchange(t.fd, invalid);
    }
    return *this;
  }
  explicit operator bool() const { return fd != invalid; }
  void close() {
    if (!*this)
      return;
#ifdef _WIN32
    closesocket(fd);
#else
    ::close(fd);
#endif
    fd = invalid;
  }
  bool listenAt(uint16_t port) {
    if (!open())
      return false;
#ifdef _WIN32
    if (!flag(SOL_SOCKET, SO_EXCLUSIVEADDRUSE)) {
      close();
      return false;
    }
#endif
    auto a = endpoint(port);
    if (::bind(fd, reinterpret_cast<sockaddr *>(&a), sizeof(a)) ||
        ::listen(fd, 8)) {
      close();
      return false;
    }
    return true;
  }
  uint16_t boundPort() const {
    sockaddr_in a{};
    Size n = sizeof(a);
    if (getsockname(fd, reinterpret_cast<sockaddr *>(&a), &n) ||
        a.sin_addr.s_addr != htonl(INADDR_LOOPBACK))
      return 0;
    return ntohs(a.sin_port);
  }
  Socket acceptOne() {
    sockaddr_in a{};
    Size n = sizeof(a);
    Socket other(::accept(fd, reinterpret_cast<sockaddr *>(&a), &n));
    if (a.sin_family != AF_INET || a.sin_addr.s_addr != htonl(INADDR_LOOPBACK))
      other.close();
    return other;
  }
  bool dial(uint16_t port) {
    if (!port || !open())
      return false;
    auto a = endpoint(port);
    if (!::connect(fd, reinterpret_cast<sockaddr *>(&a), sizeof(a)))
      return true;
#ifdef _WIN32
    if (wouldBlock())
      return true;
#else
    if (errno == EINPROGRESS)
      return true;
#endif
    close();
    return false;
  }
  // 0 connecting, 1 connected, -1 failed.
  int connected() const {
    if (!*this)
      return -1;
#ifdef _WIN32
    fd_set good, bad;
    FD_ZERO(&good);
    FD_ZERO(&bad);
    FD_SET(fd, &good);
    FD_SET(fd, &bad);
    timeval wait{};
    auto count = ::select(0, nullptr, &good, &bad, &wait);
    if (count <= 0)
      return count;
    if (FD_ISSET(fd, &bad))
      return -1;
#else
    pollfd watch{fd, POLLOUT, 0};
    int count = ::poll(&watch, 1, 0);
    if (count <= 0)
      return count;
    if (watch.revents & (POLLNVAL | POLLERR | POLLHUP))
      return -1;
#endif
    int error = 0;
    Size n = sizeof(error);
    return getsockopt(fd, SOL_SOCKET, SO_ERROR,
                      reinterpret_cast<char *>(&error), &n) == 0 &&
                   !error
               ? 1
               : -1;
  }
  // -2 EOF, -1 failure, 0 would block.
  int read(std::span<uint8_t> buffer) {
    auto n = ::recv(fd, reinterpret_cast<char *>(buffer.data()),
                    int(buffer.size()), 0);
    return n > 0 ? int(n) : n == 0 ? -2 : wouldBlock() ? 0 : -1;
  }
  int write(std::span<const uint8_t> buffer) {
#ifdef MSG_NOSIGNAL
    constexpr int flags = MSG_NOSIGNAL;
#else
    constexpr int flags = 0;
#endif
    auto n = ::send(fd, reinterpret_cast<const char *>(buffer.data()),
                    int(buffer.size()), flags);
    return n >= 0 ? int(n) : wouldBlock() ? 0 : -1;
  }
  bool finish() {
#ifdef _WIN32
    return ::shutdown(fd, SD_SEND) == 0;
#else
    return ::shutdown(fd, SHUT_WR) == 0;
#endif
  }
};
} // namespace zeph::loopback
