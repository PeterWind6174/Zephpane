#pragma once
#include "rtc_base/physical_socket_server.h"
#include <memory>
#include <sys/socket.h>

namespace zeph {
// WebRTC owns its TCP descriptors, including accepted ICE connections.
// A late write during teardown must stay an EPIPE error on this socket
// without delivering a fatal SIGPIPE or changing other threads' handlers.
class RtcSockets final : public webrtc::PhysicalSocketServer {
  static webrtc::Socket *protect(webrtc::Socket *socket) {
    std::unique_ptr<webrtc::Socket> owned(socket);
    const auto physical = dynamic_cast<webrtc::PhysicalSocket *>(socket);
    const int enabled = 1;
    if (!physical ||
        setsockopt(physical->GetSocketFD(), SOL_SOCKET, SO_NOSIGPIPE, &enabled,
                   sizeof(enabled)) != 0)
      return nullptr;
    return owned.release();
  }

public:
  webrtc::Socket *CreateSocket(int family, int type) override {
    auto *socket = PhysicalSocketServer::CreateSocket(family, type);
    return type == SOCK_STREAM ? protect(socket) : socket;
  }
  webrtc::Socket *WrapSocket(int socket) override {
    return protect(PhysicalSocketServer::WrapSocket(socket));
  }
};
} // namespace zeph
