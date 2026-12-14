#include "rtc-sockets.h"
#include <cerrno>
#include <csignal>
#include <iostream>
#include <netinet/in.h>
#include <poll.h>
#include <stdexcept>
#include <unistd.h>

namespace {
using Socket = std::unique_ptr<webrtc::Socket>;
void require(bool ok, const char *reason) {
  if (!ok)
    throw std::runtime_error(reason);
}
int descriptor(webrtc::Socket *socket) {
  const auto physical = dynamic_cast<webrtc::PhysicalSocket *>(socket);
  require(physical && physical->GetSocketFD() >= 0, "invalid physical socket");
  return physical->GetSocketFD();
}
bool protectedSocket(webrtc::Socket *socket) {
  int value = 0;
  socklen_t length = sizeof(value);
  require(getsockopt(descriptor(socket), SOL_SOCKET, SO_NOSIGPIPE, &value,
                     &length) == 0,
          "could not read SIGPIPE option");
  return value != 0;
}
} // namespace

int main() try {
  // A runner may have inherited SIG_IGN. Require per-socket protection on
  // the initiating side and the descriptor returned by the accept path.
  std::signal(SIGPIPE, SIG_DFL);
  zeph::RtcSockets sockets;
  Socket listener(sockets.CreateSocket(AF_INET, SOCK_STREAM));
  Socket client(sockets.CreateSocket(AF_INET, SOCK_STREAM));
  require(listener && client && listener->Bind({"127.0.0.1", 0}) == 0 &&
              listener->Listen(1) == 0,
          "cannot bind local listener");
  const auto port = listener->GetLocalAddress().port();
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = htons(port);
  const int fd = descriptor(client.get());
  const int rc =
      ::connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address));
  require(rc == 0 || errno == EINPROGRESS, "cannot connect to loopback");
  pollfd available{descriptor(listener.get()), POLLIN, 0};
  require(::poll(&available, 1, 1500) == 1 && (available.revents & POLLIN),
          "no incoming connection");
  Socket incoming(listener->Accept(nullptr));
  const bool dial = protectedSocket(client.get());
  const bool accept = protectedSocket(incoming.get());
  std::cout << "protected dial=" << dial << " accept=" << accept << std::endl;
  require(dial && accept, "missing SIGPIPE option");
  struct sigaction handler{};
  require(!sigaction(SIGPIPE, nullptr, &handler) &&
              handler.sa_handler == SIG_DFL,
          "process-wide SIGPIPE policy changed");
  for (auto *socket : {client.get(), incoming.get()}) {
    const int side = descriptor(socket);
    require(shutdown(side, SHUT_WR) == 0, "shutdown");
    require(send(side, "x", 1, 0) == -1 && errno == EPIPE,
            "closed write must report EPIPE");
  }
  return 0;
} catch (const std::exception &error) {
  std::cerr << error.what() << '\n';
  return 1;
}
